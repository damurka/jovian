#include "client_connection.hpp"

#include <cstdint>
#include <stdexcept>
#include <thread>

#include "session_asks.hpp"

namespace themisto
{
    namespace
    {
        std::uint32_t readUint32(const std::string& data, std::size_t at)
        {
            std::uint32_t value = 0;
            for (std::size_t i = 0; i < 4; ++i)
            {
                value = (value << 8) | static_cast<unsigned char>(data.at(at + i));
            }
            return value;
        }

        // Jupyter's binary message (see session_hub.cpp's withBuffers()): the JSON text, and its buffers.
        std::string splitBuffers(const std::string& data, adrastea::buffer_sequence& buffers)
        {
            const std::size_t parts = readUint32(data, 0);
            if (parts == 0 || parts > data.size() / 4) throw std::runtime_error("a malformed binary message");
            auto start = [&](std::size_t part) { return part == parts ? data.size() : std::size_t(readUint32(data, 4 * (part + 1))); };
            std::string text;
            for (std::size_t part = 0; part < parts; ++part)
            {
                const std::size_t from = start(part);
                const std::size_t to = start(part + 1);
                if (from > to || to > data.size()) throw std::runtime_error("a malformed binary message");
                if (part == 0) text = data.substr(from, to - from);
                else buffers.emplace_back(data.begin() + from, data.begin() + to);
            }
            return text;
        }

        // A kernel status the supervisor reports itself: the kernel that would have sent it is dead or restarting.
        Frame statusFrame(const std::string& sessionId, const std::string& state)
        {
            const json header = adrastea::makeHeader("status", "themisto", sessionId);
            return textFrame(json{
                { "channel", "iopub" },
                { "header", header },
                { "msg_id", header.at("msg_id") },
                { "msg_type", "status" },
                { "parent_header", json::object() },
                { "metadata", json::object() },
                { "content", { { "execution_state", state } } },
                { "buffers", json::array() }
            }.dump());
        }

        constexpr int kNormalClosure = 1000;
        constexpr int kPolicyViolation = 1008;
    }

    ClientConnection::ClientConnection(SessionRegistry& registry, std::string sessionId, Protocol protocol,
                                       Outbox::Transport transport, std::size_t maxQueuedBytes)
        : m_registry(registry), m_sessionId(std::move(sessionId)), m_protocol(protocol)
    {
        const bool native = protocol == Protocol::Native;
        m_outbox = Outbox::start(std::move(transport), native, maxQueuedBytes);
        auto session = registry.getSession(m_sessionId);
        if (!session)
        {
            m_outbox->finish(kPolicyViolation, "unknown session");
            return;
        }
        m_hub = session->hub;

        Subscriber subscriber;
        if (native)
        {
            subscriber.onAttached = [this](const Attached& attached) {
                json ready = { { "type", "ready" } };
                if (attached.replayed + attached.dropped > 0)
                {
                    ready["replayed"] = attached.replayed;
                    ready["dropped"] = attached.dropped;
                }
                m_outbox->push(textFrame(ready.dump()));
            };
            subscriber.onMessage = [this](const RelayedMessage& message) { m_outbox->push(message.native()); };
            subscriber.onEvent = [this](SessionEvent event, const std::string& detail) { onNativeEvent(event, detail); };
            subscriber.onTold = [this](const Frame& frame) { m_outbox->push(frame); };
        }
        else
        {
            subscriber.onMessage = [this](const RelayedMessage& message) { m_outbox->push(message.jupyter()); };
            subscriber.onEvent = [this](SessionEvent event, const std::string&) { onJupyterEvent(event); };
        }
        m_subscriber = m_hub->subscribe(std::move(subscriber));
    }

    ClientConnection::~ClientConnection()
    {
        *m_gone = true;
        // first: once it returns, nothing calls this object any more
        if (m_hub) m_hub->unsubscribe(m_subscriber);
        m_outbox->abandon();
    }

    void ClientConnection::onNativeEvent(SessionEvent event, const std::string& detail)
    {
        switch (event)
        {
        case SessionEvent::KernelExited:
            m_outbox->push(textFrame(json{ { "type", "kernelExit" }, { "reason", detail } }.dump()));
            break;
        case SessionEvent::KernelRestarting:
            break;
        case SessionEvent::KernelRestarted:
            m_outbox->push(textFrame(json{ { "type", "kernelRestarted" } }.dump()));
            break;
        case SessionEvent::Stopped:
            m_outbox->push(textFrame(json{ { "type", "kernelExit" }, { "reason", detail } }.dump()));
            // No reason (the frame has it): ixwebsocket hangs up at once only when the client answers with the same one,
            // and most, Node's among them, answer with the code alone. It would wait 300 ms.
            m_outbox->finish(kNormalClosure, "");
            break;
        }
    }

    void ClientConnection::onJupyterEvent(SessionEvent event)
    {
        // the new kernel reports its own first status
        if (event == SessionEvent::KernelRestarted) return;
        m_outbox->push(statusFrame(m_sessionId, event == SessionEvent::KernelRestarting ? "restarting" : "dead"));
        if (event == SessionEvent::Stopped) m_outbox->finish(kNormalClosure, "kernel shut down");
    }

    void ClientConnection::receive(const std::string& data, bool binary)
    {
        if (!m_hub) return;
        if (m_protocol == Protocol::Native) receiveNative(data);
        else receiveJupyter(data, binary);
    }

    void ClientConnection::receiveNative(const std::string& data)
    {
        // A frame with an id has a caller waiting for the reply: when it can't be sent, that caller is told so,
        // since no reply will ever come.
        std::string type;
        std::string id;
        auto refuse = [&](const std::string& error) {
            m_outbox->push(textFrame(json{ { "type", "requestError" }, { "id", id }, { "error", error } }.dump()));
        };
        try
        {
            json frame = adrastea::parseJson(data);
            type = frame.value("type", "");
            id = frame.value("id", "");
            if (type == "execute")
            {
                // In its turn (CellQueue): an "executed" frame says how it ended.
                auto session = m_registry.getSession(m_sessionId);
                const std::string problem = session && session->queue
                    ? session->queue->add(CellQueue::Cell::read(id, frame.value("code", ""), frame.value("options", json::object()), m_subscriber))
                    : "session not found";
                if (!problem.empty()) refuse(problem);
            }
            else if (type == "ask") receiveAsk(id, frame);
            else if (type == "inputReply")
            {
                m_registry.sendInputReply(m_sessionId, frame.value("value", ""));
            }
            else if (type == "request")
            {
                // Any Jupyter request that has a plain request/reply (or
                // comm) shape: complete/inspect/is_complete/kernel_info/
                // history/comm_* on shell, interrupt on control. The reply
                // comes back as an ordinary "message" frame whose
                // parent_msg_id is `id`; a request that can't even be sent
                // is reported straight away instead of leaving the caller
                // waiting for a reply that will never exist.
                std::string error;
                if (!m_registry.sendRequest(m_sessionId, frame.value("channel", "shell"), frame.value("msgType", ""), id,
                                            frame.value("content", json::object()), error, m_subscriber,
                                            // false: complete/inspect say so, rather than wait, when a cell is running
                                            frame.value("waitForCell", true)))
                {
                    refuse(error);
                }
            }
        }
        catch (const std::exception& e)
        {
            // Malformed frame: not worth the connection. One that got as far
            // as naming itself (a field of the wrong type) is answered; the
            // rest is ignored.
            if (!id.empty()) refuse("invalid " + type + " frame: " + e.what());
        }
    }

    void ClientConnection::receiveAsk(const std::string& id, const json& frame)
    {
        const auto answer = [hub = m_hub, client = m_subscriber, id](const std::function<std::string()>& result) {
            // {"type":"answer","id":...,"result":<JSON text as it is>}
            hub->answer(client, [&] {
                std::string text = json{ { "type", "answer" }, { "id", id } }.dump();
                text.back() = ',';
                return textFrame(text + "\"result\":" + result() + "}");
            });
        };
        const auto fail = [hub = m_hub, client = m_subscriber, id](const std::string& error, const std::string& name) {
            hub->answer(client, [&] {
                return textFrame(json{ { "type", "answer" }, { "id", id }, { "error", error }, { "name", name } }.dump(-1, ' ', false, json::error_handler_t::replace));
            });
        };
        try
        {
            Ask ask;
            ask.sessionId = m_sessionId;
            ask.what = frame.value("what", "");
            ask.args = frame.value("args", json::object());
            ask.id = id;
            ask.client = m_subscriber;
            if (frame.contains("timeout")) ask.timeoutMs = frame["timeout"].get<long long>();
            ask.cancelled = [gone = m_gone] { return gone->load(); };
            const bool atOnce = ask.what == "history";
            auto result = prepare(m_registry, std::move(ask));
            // The history is what has been said up to its answer, neither more nor less: read as it is given.
            if (atOnce) return answer(result);
            m_registry.inBackground([result = std::move(result), answer, fail] {
                try
                {
                    const std::string text = result();
                    answer([&] { return text; });
                }
                catch (const CallError& e)
                {
                    fail(e.what(), e.name);
                }
                catch (const std::exception& e)
                {
                    fail(e.what(), "Error");
                }
            });
        }
        catch (const CallError& e)
        {
            fail(e.what(), e.name);
        }
        catch (const std::exception& e)
        {
            fail(e.what(), "Error");
        }
    }

    void ClientConnection::receiveJupyter(const std::string& data, bool binary)
    {
        try
        {
            KernelRequest request;
            json message = adrastea::parseJson(binary ? splitBuffers(data, request.buffers) : data);
            request.channel = message.value("channel", "shell");
            request.header = message.at("header");
            request.parentHeader = message.value("parent_header", json::object());
            request.metadata = message.value("metadata", json::object());
            request.content = message.value("content", json::object());

            const std::string type = request.header.value("msg_type", "");
            if (type == "shutdown_request")
            {
                // The supervisor's to do, or it would take the kernel's exit for a crash. On a thread of its
                // own: it closes (or waits for) this very connection.
                const bool restart = request.content.value("restart", false);
                std::thread([&registry = m_registry, id = m_sessionId, restart]() {
                    std::string error;
                    if (restart) registry.restartSession(id, error);
                    else registry.stopSession(id);
                }).detach();
                return;
            }
            m_registry.sendMessage(m_sessionId, std::move(request), m_subscriber);
        }
        catch (const std::exception&)
        {
            // Malformed: ignored, as a Jupyter Server does.
        }
    }
}
