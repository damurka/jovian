#include <string>

#include "../common/middleware_impl.hpp"
#include "publisher.hpp"

namespace adrastea
{
    Publisher::Publisher(zmq::context_t& context,
        std::function<zmq::multipart_t(PubMessage&&)> serialize_iopub_msg_cb,
        const std::string& transport,
        const std::string& ip,
        const std::string& port)
        : m_publisher(context, zmq::socket_type::xpub)
        // PULL, not SUB: what the kernel's threads publish reaches this thread through an inproc hop, and a PUB
        // drops everything until the SUB's subscription has reached it, which happens asynchronously -- the first
        // messages of a request handled within a millisecond of the kernel registering (status: busy,
        // execute_input) were lost that way. A PUSH queues until the PULL reads: nothing is dropped, ever.
        , m_listener(context, zmq::socket_type::pull)
        , m_controller(context, zmq::socket_type::rep)
        , m_serializeIopubMsgCb(std::move(serialize_iopub_msg_cb))
    {
        // Nothing on the IOPub path is dropped: by default a PUB/XPUB does so, silently, with 1000 messages queued for a
        // reader that has fallen behind -- measured losing a few of 100 000 messages at ~45 000/s. This one says that it
        // has no room instead (send()); the listener below and the kernel-side PUSH (server_zmq_impl.cpp) queue what
        // comes meanwhile, up to waitForRoom()'s limit.
        m_publisher.set(zmq::sockopt::sndhwm, 200);
        m_publisher.set(zmq::sockopt::xpub_nodrop, true);
        m_listener.set(zmq::sockopt::rcvhwm, 0);
        initSocket(m_publisher, transport, ip, port);
        // Set xpub_verbose option to 1 to pass all subscription messages (not only unique ones).
        m_publisher.set(zmq::sockopt::xpub_verbose, 1);
        m_listener.bind(getPublisherEndPoint());
        m_controller.set(zmq::sockopt::linger, getSocketLinger());
        m_controller.bind(getControllerEndPoint("publisher"));
    }

    Publisher::~Publisher()
    {
    }

    PubMessage Publisher::createPubMessage(const std::string& topic)
    {
        json header = adrastea::makeHeader("iopub_welcome", "", "");
        json content = json::object();
        content["subscription"] = topic;

        return PubMessage("",
            std::move(header),
            json::object(),
            json::object(),
            std::move(content),
            buffer_sequence());
    }

    std::string Publisher::getPort() const
    {
        return getSocketPort(m_publisher);
    }

    void Publisher::waitForRoom()
    {
        std::unique_lock<std::mutex> lock(m_roomMutex);
        while (m_waitingBytes > kMaxWaitingBytes && std::chrono::steady_clock::now() - m_lastSent < kStuck)
        {
            m_room.wait_for(lock, std::chrono::milliseconds(100));
        }
    }

    void Publisher::published(std::size_t bytes)
    {
        std::lock_guard<std::mutex> lock(m_roomMutex);
        if (m_waitingBytes == 0) m_lastSent = std::chrono::steady_clock::now(); // (nobody was late until now)
        m_waitingBytes += bytes;
    }

    void Publisher::sent(std::size_t bytes)
    {
        {
            std::lock_guard<std::mutex> lock(m_roomMutex);
            m_waitingBytes -= bytes;
            m_lastSent = std::chrono::steady_clock::now();
        }
        m_room.notify_all();
    }

    void Publisher::answerStop()
    {
        zmq::multipart_t wire_msg;
        wire_msg.recv(m_controller);
        wire_msg.send(m_controller);
    }

    bool Publisher::send(zmq::multipart_t& message)
    {
        const auto began = std::chrono::steady_clock::now();
        while (!message.empty())
        {
            const zmq::send_flags more = message.size() > 1 ? zmq::send_flags::sndmore : zmq::send_flags::none;
            if (m_publisher.send(*message.begin(), more | zmq::send_flags::dontwait))
            {
                message.pop();
                continue;
            }
            // One of the subscribers has no room. If it takes nothing at all, the others are not to wait for it for ever:
            // from then on everything is queued for it.
            if (std::chrono::steady_clock::now() - began > kStuck) m_publisher.set(zmq::sockopt::sndhwm, 0);
            zmq::pollitem_t stop = { m_controller, 0, ZMQ_POLLIN, 0 };
            zmq::poll(&stop, 1, std::chrono::milliseconds(1));
            if (stop.revents & ZMQ_POLLIN) return false;
        }
        return true;
    }

    void Publisher::run()
    {
        zmq::pollitem_t items[] = {
            { m_listener, 0, ZMQ_POLLIN, 0 },
            { m_controller, 0, ZMQ_POLLIN, 0 },
            { m_publisher, 0, ZMQ_POLLIN, 0 }
        };

        while (true)
        {
            zmq::poll(&items[0], 3, std::chrono::milliseconds(-1));

            if (items[0].revents & ZMQ_POLLIN)
            {
                zmq::multipart_t wire_msg;
                wire_msg.recv(m_listener);
                std::size_t bytes = 0;
                for (const zmq::message_t& part : wire_msg) bytes += part.size();
                if (!send(wire_msg))
                {
                    answerStop();
                    break;
                }
                sent(bytes);
            }

            if (items[1].revents & ZMQ_POLLIN)
            {
                answerStop();
                break;
            }

            if (items[2].revents & ZMQ_POLLIN)
            {
                // Received event: Single frame
                // Either `1{subscription-topic}` for subscription
                // or `0{subscription-topic}` for unsubscription
                zmq::multipart_t wire_msg;
                wire_msg.recv(m_publisher);

                // Received event should be a single frame
                if (wire_msg.size() != 1)
                {
                    throw std::runtime_error("ERROR: Received message on XPUB is not a single frame");
                }

                zmq::message_t frame = wire_msg.pop();

                //  Event is one byte 0 = unsub or 1 = sub, followed by topic
                uint8_t* event = (uint8_t*)frame.data();
                // If subscription (unsubscription is ignored)
                if (event[0] == 1)
                {
                    std::string topic((char*)(event + 1), frame.size() - 1);
                    if (m_serializeIopubMsgCb)
                    {
                        // Construct the `iopub_welcome` message
                        PubMessage p_msg = createPubMessage(topic);
                        zmq::multipart_t iopub_welcome_wire_msg = m_serializeIopubMsgCb(std::move(p_msg));
                        // Send the `iopub_welcome` message
                        if (!send(iopub_welcome_wire_msg))
                        {
                            answerStop();
                            break;
                        }
                    }
                    else
                    {
                        throw std::runtime_error("ERROR: IOPUB serialization callback not set");
                    }
                }
            }
        }
    }
}
