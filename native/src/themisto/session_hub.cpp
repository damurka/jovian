#include "session_hub.hpp"

#include <algorithm>

namespace themisto
{
    using adrastea::json;

    namespace
    {
        void appendUint32(std::string& out, std::uint32_t value)
        {
            for (int shift = 24; shift >= 0; shift -= 8)
            {
                out += static_cast<char>((value >> shift) & 0xff);
            }
        }

        // Jupyter's binary WebSocket message: the number of parts, each one's offset (32-bit, big-endian), then
        // the parts: the JSON, and the buffers.
        std::string withBuffers(const std::string& text, const adrastea::buffer_sequence& buffers)
        {
            const std::uint32_t parts = static_cast<std::uint32_t>(buffers.size() + 1);
            std::size_t offset = 4u * (parts + 1u);
            std::string out;
            appendUint32(out, parts);
            appendUint32(out, static_cast<std::uint32_t>(offset));
            offset += text.size();
            for (const auto& buffer : buffers)
            {
                appendUint32(out, static_cast<std::uint32_t>(offset));
                offset += buffer.size();
            }
            out.reserve(offset);
            out += text;
            for (const auto& buffer : buffers)
            {
                out.append(buffer.data(), buffer.size());
            }
            return out;
        }
    }

    Frame textFrame(std::string text)
    {
        return { std::make_shared<const std::string>(std::move(text)), false };
    }

    RelayedMessage::RelayedMessage(std::string channel, std::string topic, std::shared_ptr<const adrastea::MessageBase> message)
        : m_channel(std::move(channel)), m_topic(std::move(topic)), m_message(std::move(message))
    {
    }

    std::string RelayedMessage::parentId() const
    {
        const json& parent = m_message->parentHeader();
        return parent.is_object() ? parent.value("msg_id", "") : std::string();
    }

    // The envelope with the message's content added. A large message's content is the text the kernel sent, put
    // in as it is (MessageBase::contentText()): parsing 10 MB to write the same 10 MB again was two thirds of
    // what a large output or reply cost here.
    std::string RelayedMessage::withContent(const json& envelope) const
    {
        const std::string* contentText = m_message->contentText();
        if (contentText == nullptr)
        {
            json whole = envelope;
            whole["content"] = m_message->content();
            return whole.dump();
        }
        std::string head = envelope.dump();
        head.pop_back(); // the closing brace: the content goes before it
        std::string text;
        text.reserve(head.size() + contentText->size() + 16);
        text += head;
        text += ",\"content\":";
        text += *contentText;
        text += '}';
        return text;
    }

    const Frame& RelayedMessage::native() const
    {
        if (!m_native.data)
        {
            // Field names are snake_case (msg_type/parent_msg_id) because the TypeScript client's
            // MessageParser.parse() (lib/messaging/message-parser.ts) reads this envelope as it is.
            m_native = textFrame(withContent({
                { "type", "message" },
                { "channel", m_channel },
                { "topic", m_topic },
                { "msg_type", type() },
                { "parent_msg_id", parentId() }
            }));
        }
        return m_native;
    }

    const Frame& RelayedMessage::jupyter() const
    {
        if (!m_jupyter.data)
        {
            const json& header = m_message->header();
            const json& parent = m_message->parentHeader();
            const json& metadata = m_message->metadata();
            std::string text = withContent({
                { "channel", m_channel },
                { "header", header },
                { "msg_id", header.value("msg_id", "") },
                { "msg_type", type() },
                { "parent_header", parent.is_object() ? parent : json::object() },
                { "metadata", metadata.is_object() ? metadata : json::object() },
                { "buffers", json::array() }
            });
            const auto& buffers = m_message->buffers();
            m_jupyter = buffers.empty()
                ? textFrame(std::move(text))
                : Frame{ std::make_shared<const std::string>(withBuffers(text, buffers)), true };
        }
        return m_jupyter;
    }

    RelayedMessage RelayedMessage::withNewContent(json content) const
    {
        return { m_channel, m_topic, std::make_shared<const adrastea::Message>(
            adrastea::Message::guid_list{}, m_message->header(), m_message->parentHeader(), m_message->metadata(), std::move(content), m_message->buffers()) };
    }

    SessionHub::SubscriberId SessionHub::subscribe(Subscriber subscriber)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (subscriber.onAttached)
        {
            const auto messages = std::count_if(m_backlog.begin(), m_backlog.end(), [](const Kept& kept) { return kept.message.has_value(); });
            subscriber.onAttached({ static_cast<std::size_t>(messages), m_backlogDropped });
        }
        for (const Kept& kept : m_backlog)
        {
            if (kept.message && subscriber.onMessage) subscriber.onMessage(*kept.message);
            if (!kept.message && subscriber.onTold) subscriber.onTold(kept.told);
        }
        m_backlog.clear();
        m_backlogBytes = 0;
        m_backlogDropped = 0;
        if (m_exited && subscriber.onEvent)
        {
            subscriber.onEvent(SessionEvent::KernelExited, m_exitReason);
        }
        m_hadSubscriber = true;
        const SubscriberId id = m_nextId++;
        m_subscribers.emplace(id, std::move(subscriber));
        return id;
    }

    void SessionHub::unsubscribe(SubscriberId id)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_subscribers.erase(id);
    }

    std::size_t SessionHub::subscriberCount() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_subscribers.size();
    }

    void SessionHub::expectReply(const std::string& msgId, SubscriberId id, OnReply onReply)
    {
        if (msgId.empty() || (id == 0 && !onReply)) return;
        std::lock_guard<std::mutex> lock(m_mutex);
        m_requests[msgId] = { id, std::move(onReply) };
    }

    void SessionHub::listen(const std::string& msgId, Listener listener)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_listeners[msgId] = std::move(listener);
    }

    void SessionHub::unlisten(const std::string& msgId)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_listeners.erase(msgId);
    }

    void SessionHub::tell(SubscriberId client, const json& frame)
    {
        const Frame text = textFrame(frame.dump(-1, ' ', false, json::error_handler_t::replace));
        std::lock_guard<std::mutex> lock(m_mutex);
        if (const auto listener = m_listeners.find(frame.is_object() ? frame.value("id", "") : ""); listener != m_listeners.end() && listener->second.onTold)
        {
            listener->second.onTold(frame);
            return;
        }
        if (auto one = m_subscribers.find(client); one != m_subscribers.end())
        {
            if (one->second.onTold) one->second.onTold(text);
            return;
        }
        for (auto& [id, subscriber] : m_subscribers)
        {
            if (subscriber.onTold) subscriber.onTold(text);
        }
        if (m_subscribers.empty()) remember({ std::nullopt, text });
    }

    void SessionHub::answer(SubscriberId client, const std::function<Frame()>& make)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto one = m_subscribers.find(client);
        if (one != m_subscribers.end() && one->second.onTold) one->second.onTold(make());
    }

    void SessionHub::remember(Kept kept)
    {
        if (!m_hadSubscriber || m_replayBytes == 0) return;
        m_backlogBytes += kept.size();
        m_backlog.push_back(std::move(kept));
        while (m_backlogBytes > m_replayBytes && !m_backlog.empty())
        {
            m_backlogBytes -= m_backlog.front().size();
            if (m_backlog.front().message) ++m_backlogDropped;
            m_backlog.pop_front();
        }
    }

    void SessionHub::publish(const RelayedMessage& original)
    {
        const std::string type = original.type();
        const std::string parentId = original.parentId();
        const bool isReply = original.channel() != "iopub" && type.ends_with("_reply");
        OnReply onReply;
        if (isReply)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (auto request = m_requests.find(parentId); request != m_requests.end()) onReply = std::move(request->second.onReply);
        }
        std::optional<RelayedMessage> changed;
        if (onReply)
        {
            if (auto content = onReply(original)) changed = original.withNewContent(std::move(*content));
        }
        const RelayedMessage& message = changed ? *changed : original;

        std::lock_guard<std::mutex> lock(m_mutex);
        m_lastActivity = std::chrono::system_clock::now();
        if (type == "status")
        {
            m_executionState = message.content().value("execution_state", m_executionState);
            if (m_executionState == "busy") m_work.emplace(parentId, std::chrono::steady_clock::now());
            else m_work.erase(parentId);
        }
        for (const Listener& watcher : m_watchers) watcher.onMessage(message);

        SubscriberId requester = 0;
        if (message.channel() != "iopub")
        {
            if (auto request = m_requests.find(parentId); request != m_requests.end())
            {
                requester = request->second.client;
                if (isReply) m_requests.erase(request);
            }
        }

        const auto listener = m_listeners.find(parentId);
        if (listener != m_listeners.end())
        {
            listener->second.onMessage(message);
            if (message.channel() != "iopub") return;
        }

        if (m_subscribers.empty())
        {
            if (listener == m_listeners.end()) remember({ message, {} });
            return;
        }
        if (auto one = m_subscribers.find(requester); one != m_subscribers.end())
        {
            if (one->second.onMessage) one->second.onMessage(message);
            return;
        }
        for (auto& [id, subscriber] : m_subscribers)
        {
            if (subscriber.onMessage) subscriber.onMessage(message);
        }
    }

    void SessionHub::notify(SessionEvent event, const std::string& detail)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_lastActivity = std::chrono::system_clock::now();
        if (event != SessionEvent::KernelRestarted)
        {
            const bool restarting = event == SessionEvent::KernelRestarting;
            m_exited = !restarting;
            m_exitReason = restarting ? std::string() : detail;
            m_executionState = restarting ? "restarting" : "dead";
            m_work.clear();
            m_requests.clear(); // the kernel that would have answered them is gone
        }
        for (const Listener& watcher : m_watchers) watcher.onEvent(event, detail);
        for (auto& [id, subscriber] : m_subscribers)
        {
            if (subscriber.onEvent) subscriber.onEvent(event, detail);
        }
        for (auto& [msgId, listener] : m_listeners)
        {
            listener.onEvent(event, detail);
        }
    }

    std::string SessionHub::executionState() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_executionState;
    }

    std::optional<SessionHub::Work> SessionHub::work() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto oldest = std::min_element(m_work.begin(), m_work.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        if (oldest == m_work.end()) return std::nullopt;
        return Work{ oldest->first, oldest->second };
    }

    std::chrono::system_clock::time_point SessionHub::lastActivity() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_lastActivity;
    }
}
