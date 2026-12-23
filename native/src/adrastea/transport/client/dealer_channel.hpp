#ifndef ADRASTEA_DEALER_CHANNEL_HPP
#define ADRASTEA_DEALER_CHANNEL_HPP

#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

#include "zmq.hpp"
#include "zmq_addon.hpp"

namespace adrastea
{

    class DealerChannel
    {
    public:

        // `identity`, when non-empty, is set as this DEALER socket's own
        // ZMQ_ROUTING_ID before connecting -- otherwise ZMQ auto-assigns a
        // random one per socket. Needed so a kernel-side ROUTER can be
        // addressed later using an identity CAPTURED from a DIFFERENT
        // channel's incoming message (see ClientZmqImpl's constructor
        // comment: KernelCore::sendStdin() reuses the identity it captured
        // from the execute_request that arrived on shell to address the
        // input_request it sends on stdin -- that only resolves to a real
        // connected peer if the stdin DEALER presents that same identity).
        DealerChannel(zmq::context_t& context,
            const std::string& transport,
            const std::string& ip,
            const std::string& port,
            const std::string& identity = "",
            // for waitUntilConnected()
            bool watchConnection = false);

        ~DealerChannel();

        // Whether the other side has taken this connection, so that it can address this socket. Each channel connects by
        // itself, and tries again by itself while the kernel does not listen yet: that one is there says nothing of
        // another. `giveUp` is asked now and then. By one thread, and once it said yes not again.
        bool waitUntilConnected(std::chrono::milliseconds timeout, const std::function<bool()>& giveUp);

        void sendMessage(zmq::multipart_t& message);
        std::optional<zmq::multipart_t> receiveMessage(bool blocking);

        zmq::socket_t& getSocket();

        // For waiting on this channel from another thread without using its
        // socket there (see ClientZmqImpl::waitForActivity()): the OS handle
        // that becomes readable when the socket's state may have changed,
        // and whether a message is waiting now.
        zmq::fd_t pollHandle();
        bool hasMessage();

    private:

        zmq::socket_t m_socket;
        std::string m_dealerEndPoint;
        std::mutex m_mutex;
        std::optional<zmq::socket_t> m_connections; // what m_socket's monitor says
    };
}

#endif
