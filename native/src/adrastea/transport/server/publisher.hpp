#ifndef ADRASTEA_PUBLISHER_HPP
#define ADRASTEA_PUBLISHER_HPP

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <string>

#include "zmq.hpp"
#include "zmq_addon.hpp"

#include "adrastea/message.hpp"

namespace adrastea
{
    class Publisher
    {
    public:

        Publisher(zmq::context_t& context,
            std::function<zmq::multipart_t(PubMessage&&)> serialize_iopub_msg_cb,
            const std::string& transport,
            const std::string& ip,
            const std::string& port);

        ~Publisher();

        std::string getPort() const;

        void run();

        // What prints has to wait, as it does for a terminal, while this much of what was published is not sent yet: endless
        // output would fill the memory. Not for a reader that takes nothing at all, though: for kStuck at most.
        static constexpr std::size_t kMaxWaitingBytes = 64u << 20;
        static constexpr std::chrono::seconds kStuck{ 10 };
        void waitForRoom();
        void published(std::size_t bytes);

    private:

        // To everyone who is subscribed. Returns false when run() was told to stop meanwhile.
        bool send(zmq::multipart_t& message);
        void answerStop();
        void sent(std::size_t bytes);

        PubMessage createPubMessage(const std::string& topic);

        std::mutex m_roomMutex;
        std::condition_variable m_room;
        std::size_t m_waitingBytes = 0;
        std::chrono::steady_clock::time_point m_lastSent;

        zmq::socket_t m_publisher;
        zmq::socket_t m_listener;
        zmq::socket_t m_controller;

        std::function<zmq::multipart_t(PubMessage&&)> m_serializeIopubMsgCb;
    };
}

#endif
