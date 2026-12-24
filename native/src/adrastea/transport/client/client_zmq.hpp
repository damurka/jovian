#ifndef ADRASTEA_CLIENT_ZMQ_HPP
#define ADRASTEA_CLIENT_ZMQ_HPP

#include <chrono>
#include <optional>

#include "adrastea/adrastea.hpp"
#include "adrastea/json.hpp"
#include "adrastea/context.hpp"
#include "adrastea/kernel_configuration.hpp"
#include "adrastea/message.hpp"
#include "heartbeat_status.hpp"

namespace adrastea
{
    class ClientZmqImpl;

    class ADRASTEA_API ClientZmq
    {
    public:

        using listener = std::function<void(Message)>;
        using iopub_listener = std::function<void(PubMessage)>;
        using kernel_status_listener = std::function<void(bool)>;

        explicit ClientZmq(std::unique_ptr<ClientZmqImpl> impl);
        ~ClientZmq();

        void connect();
        void start();
        // Whether the kernel has confirmed this client's output subscription (iopub_welcome) within `timeout`
        bool waitForIopubWelcome(std::chrono::milliseconds timeout);

        // Waits until the kernel can ask this client for input. A kernel that asks before that (R's readline(), Python's
        // input()) is not told that nobody heard it, and waits forever. False when `giveUp` says so, or in the end.
        bool waitForStdin(std::chrono::milliseconds timeout, const std::function<bool()>& giveUp);
        void stopChannels();

        void sendOnShell(Message msg);
        void sendOnControl(Message msg);
        void sendOnStdin(Message msg);

        // APIs for receiving on a specified channel
        std::optional<Message> receiveOnShell(bool blocking = true);
        std::optional<Message> receiveOnControl(bool blocking = true);
        std::optional<Message> receiveOnStdin(bool blocking = true);

        // Before start(): of printed text that comes in larger pieces than this only the beginning and the end are kept (0: all)
        void shortenStreams(std::size_t mostBytes);
        std::size_t iopubQueueSize() const;
        std::optional<PubMessage> popIopubMessage();

        // APIs for receiving on all channels
        void registerShellListener(const listener& l);
        void registerControlListener(const listener& l);
        void registerStdinListener(const listener& l);
        void registerIopubListener(const iopub_listener& l);
        void registerKernelStatusListener(const kernel_status_listener& l);

        // Latest heartbeat round trip and how many pings in a row were missed.
        HeartbeatStatus heartbeatStatus() const;

        void waitForMessage();

        // Returns once a message may be waiting on any channel (to be read
        // with the non-blocking receives and popIopubMessage()), or after
        // `timeout`.
        void waitForActivity(std::chrono::milliseconds timeout);

    private:

        std::unique_ptr<ClientZmqImpl> p_clientImpl;
    };

    ADRASTEA_API
    std::unique_ptr<ClientZmq> makeClientZmq(Context& context,
            const KernelConfiguration& config,
            json::error_handler_t eh = json::error_handler_t::replace);
}

#endif
