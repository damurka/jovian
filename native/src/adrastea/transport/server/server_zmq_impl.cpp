#include <iostream>

#include "handshaking.hpp"
#include "server_zmq_impl.hpp"
#include "../common/middleware_impl.hpp"
#include "../common/signals.hpp"
#include "../common/zmq_serializer.hpp"

namespace adrastea
{
    ServerZmqImpl::ServerZmqImpl(zmq::context_t& context,
        const configuration& initial_config,
        KernelConfiguration kernel_config,
        json::error_handler_t eh,
        internal_listener listener)
        : m_shell(context, zmq::socket_type::router)
        , m_controller(context, zmq::socket_type::router)
        , m_stdin(context, zmq::socket_type::router)
        , m_publisherPub(context, zmq::socket_type::push) // to the publisher thread's PULL (publisher.cpp): never drops
        , m_publisherController(context, zmq::socket_type::req)
        , m_heartbeatController(context, zmq::socket_type::req)
        , p_auth(makeAuthentication(kernel_config.m_signatureScheme, kernel_config.m_key))
        , m_publisher(context,
            std::bind(&ServerZmqImpl::serializeIopub, this, std::placeholders::_1),
            kernel_config.m_transport, kernel_config.m_ip, kernel_config.m_iopubPort)
        , m_heartbeat(context, kernel_config.m_transport, kernel_config.m_ip, kernel_config.m_hbPort)
        , m_iopubThread()
        , m_hbThread()
        , m_messenger(std::move(listener))
        , m_errorHandler(eh)
        , m_requestStop(false)
    {
        initSocket(m_shell, kernel_config.m_transport, kernel_config.m_ip, kernel_config.m_shellPort);
        initSocket(m_controller, kernel_config.m_transport, kernel_config.m_ip, kernel_config.m_controlPort);
        initSocket(m_stdin, kernel_config.m_transport, kernel_config.m_ip, kernel_config.m_stdinPort);
        m_publisherPub.set(zmq::sockopt::linger, getSocketLinger());
        m_publisherPub.set(zmq::sockopt::sndhwm, 0); // never drop output (see publisher.cpp)
        m_publisherPub.connect(getPublisherEndPoint());

        m_publisherController.set(zmq::sockopt::linger, getSocketLinger());
        m_publisherController.connect(getControllerEndPoint("publisher"));
        m_heartbeatController.set(zmq::sockopt::linger, getSocketLinger());
        m_heartbeatController.connect(getControllerEndPoint("heartbeat"));

        if (std::holds_alternative<RegistrationConfiguration>(initial_config))
        {
            updateConfig(kernel_config);
            adrastea::sendConnectionInfo
            (
                context,
                std::get<RegistrationConfiguration>(initial_config),
                kernel_config,
                *p_auth,
                m_errorHandler
            );
        }
    }

    ServerZmqImpl::~ServerZmqImpl()
    {
        {
            std::lock_guard<std::mutex> lock(m_watchMutex);
            m_watchQuit = true;
            m_watching = false;
        }
        m_watchCv.notify_all();
        if (m_watchThread.joinable())
        {
            m_watchThread.join();
        }
        {
            std::lock_guard<std::mutex> lock(m_busyMutex);
            m_busyQuit = true;
        }
        m_busyCv.notify_all();
        if (m_busyThread.joinable())
        {
            m_busyThread.join();
        }
    }

    void ServerZmqImpl::setInterruptHandler(listener handler)
    {
        m_interruptHandler = std::move(handler);
    }

    void ServerZmqImpl::setBusyShellHandler(busy_filter accepts, listener handler)
    {
        m_busyShellFilter = std::move(accepts);
        m_busyShellHandler = std::move(handler);
    }

    void ServerZmqImpl::answerBusyRequests()
    {
        for (;;)
        {
            Message msg;
            {
                std::unique_lock<std::mutex> lock(m_busyMutex);
                m_busyCv.wait(lock, [this] { return m_busyQuit || !m_busyQueue.empty(); });
                if (m_busyQuit)
                {
                    return;
                }
                msg = std::move(m_busyQueue.front());
                m_busyQueue.pop_front();
            }
            try
            {
                m_busyShellHandler(std::move(msg));
            }
            catch (std::exception& e)
            {
                std::cerr << e.what() << std::endl;
            }
        }
    }

    void ServerZmqImpl::beginExecution()
    {
        std::lock_guard<std::mutex> lock(m_watchMutex);
        if (!m_watchThread.joinable())
        {
            SignalsLater signals;
            m_watchThread = std::thread(&ServerZmqImpl::watchControl, this);
        }
        m_watching = true;
        m_watchCv.notify_all();
    }

    void ServerZmqImpl::endExecution()
    {
        {
            std::lock_guard<std::mutex> lock(m_watchMutex);
            m_watching = false;
        }
        // The watcher holds m_controlMutex for the whole of one poll
        // iteration and re-checks m_watching under it, so once this returns
        // it can no longer touch the control socket -- the polling thread
        // has it to itself again.
        std::lock_guard<std::recursive_mutex> sync(m_controlMutex);
    }

    bool ServerZmqImpl::isWatching()
    {
        std::lock_guard<std::mutex> lock(m_watchMutex);
        return m_watching && !m_watchQuit;
    }

    void ServerZmqImpl::watchControl()
    {
        for (;;)
        {
            {
                std::unique_lock<std::mutex> lock(m_watchMutex);
                m_watchCv.wait(lock, [this] { return m_watching || m_watchQuit; });
                if (m_watchQuit)
                {
                    return;
                }
            }
            {
                std::lock_guard<std::recursive_mutex> control(m_controlMutex);
                if (isWatching())
                {
                    pollControlOnce();
                    pollShellOnce();
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    void ServerZmqImpl::pollShellOnce()
    {
        if (!m_busyShellHandler)
        {
            return;
        }
        try
        {
            zmq::multipart_t wire_msg;
            if (!wire_msg.recv(m_shell, ZMQ_DONTWAIT))
            {
                return;
            }
            Message msg = ZmqSerializer::deserialize(wire_msg, *p_auth);
            const std::string msg_type = msg.header().value("msg_type", "");
            // Once anything had to wait, everything behind it waits too:
            // replies to one client stay in the order it asked.
            if (m_deferredShell.empty() && m_busyShellFilter && m_busyShellFilter(msg_type))
            {
                {
                    std::lock_guard<std::mutex> lock(m_busyMutex);
                    if (!m_busyThread.joinable())
                    {
                        SignalsLater signals;
                        m_busyThread = std::thread(&ServerZmqImpl::answerBusyRequests, this);
                    }
                    m_busyQueue.push_back(std::move(msg));
                }
                m_busyCv.notify_one();
            }
            else
            {
                m_deferredShell.push_back(std::move(msg));
            }
        }
        catch (std::exception& e)
        {
            std::cerr << e.what() << std::endl;
        }
    }

    void ServerZmqImpl::pollControlOnce()
    {
        try
        {
            zmq::multipart_t wire_msg;
            if (!wire_msg.recv(m_controller, ZMQ_DONTWAIT))
            {
                return;
            }
            Message msg = ZmqSerializer::deserialize(wire_msg, *p_auth);
            const std::string msg_type = msg.header().value("msg_type", "");
            // Answered now, on this thread, while the code runs: an interrupt, and a debug request (the debugger's
            // client talks to a running -- or stopped at a breakpoint -- cell: see Interpreter::debugRequest()).
            // The rest waits for the code to finish.
            if (m_interruptHandler && (msg_type == "interrupt_request" || msg_type == "debug_request"))
            {
                m_interruptHandler(std::move(msg));
            }
            else
            {
                m_deferredControl.push_back(std::move(msg));
            }
        }
        catch (std::exception& e)
        {
            std::cerr << e.what() << std::endl;
        }
    }

    void ServerZmqImpl::startPublisherThread()
    {
        SignalsLater signals;
        m_iopubThread = Thread(&Publisher::run, &m_publisher);
    }

    void ServerZmqImpl::startHeartbeatThread()
    {
        SignalsLater signals;
        m_hbThread = Thread(&Heartbeat::run, &m_heartbeat);
    }

    void ServerZmqImpl::stopChannels()
    {
        SignalsLater signals;
        zmq::message_t stop_msg("stop", 4);
        zmq::message_t response;

        // Wait for publisher answer
        m_publisherController.send(stop_msg, zmq::send_flags::none);
        (void)m_publisherController.recv(response);

        // Wait for heartbeat answer
        m_heartbeatController.send(stop_msg, zmq::send_flags::none);
        (void)m_heartbeatController.recv(response);
    }

    void ServerZmqImpl::setRequestStop(bool stop)
    {
        m_requestStop = stop;
    }

    bool ServerZmqImpl::isStopped() const
    {
        return m_requestStop;
    }

    auto ServerZmqImpl::pollChannels(long timeout) -> std::optional<message_channel>
    {
        SignalsLater signals;
        // Held for the whole poll: a busy-shell reply still being sent from
        // the busy thread (sendShell()) must not use the shell socket at the
        // same time. That is why callers poll with a bounded timeout.
        std::lock_guard<std::recursive_mutex> control(m_controlMutex);

        // Messages the watcher set aside during an execution, control first.
        if (!m_deferredControl.empty())
        {
            Message msg = std::move(m_deferredControl.front());
            m_deferredControl.pop_front();
            return { std::make_pair(std::move(msg), channel::CONTROL) };
        }
        if (!m_requestStop && !m_deferredShell.empty())
        {
            Message msg = std::move(m_deferredShell.front());
            m_deferredShell.pop_front();
            return { std::make_pair(std::move(msg), channel::SHELL) };
        }

        zmq::pollitem_t items[]
            = { { m_controller, 0, ZMQ_POLLIN, 0 }, { m_shell, 0, ZMQ_POLLIN, 0 } };

        zmq::poll(&items[0], 2, std::chrono::milliseconds(timeout));

        try
        {
            if (items[0].revents & ZMQ_POLLIN)
            {
                zmq::multipart_t wire_msg;
                wire_msg.recv(m_controller);
                Message msg = ZmqSerializer::deserialize(wire_msg, *p_auth);
                return { std::make_pair(std::move(msg), channel::CONTROL) };
            }

            if (!m_requestStop && (items[1].revents & ZMQ_POLLIN))
            {
                zmq::multipart_t wire_msg;
                wire_msg.recv(m_shell);
                Message msg = ZmqSerializer::deserialize(wire_msg, *p_auth);
                return { std::make_pair(std::move(msg), channel::SHELL) };
            }
        }
        catch (std::exception& e)
        {
            std::cerr << e.what() << std::endl;
        }

        return std::nullopt;
    }

    ControlMessenger& ServerZmqImpl::getControlMessenger()
    {
        return m_messenger;
    }

    void ServerZmqImpl::sendShell(Message message)
    {
        zmq::multipart_t wire_msg = ZmqSerializer::serialize(std::move(message), *p_auth, m_errorHandler);
        SignalsLater signals;
        std::lock_guard<std::recursive_mutex> control(m_controlMutex);
        wire_msg.send(m_shell);
    }

    void ServerZmqImpl::sendControl(Message message)
    {
        zmq::multipart_t wire_msg = ZmqSerializer::serialize(std::move(message), *p_auth, m_errorHandler);
        SignalsLater signals;
        std::lock_guard<std::recursive_mutex> control(m_controlMutex);
        wire_msg.send(m_controller);
    }

    std::optional<Message> ServerZmqImpl::sendStdin(Message message)
    {
        zmq::multipart_t wire_msg = ZmqSerializer::serialize(std::move(message), *p_auth, m_errorHandler);
        SignalsLater signals(true); // (the user may interrupt a cell that asks for input)
        wire_msg.send(m_stdin);
        zmq::multipart_t wire_reply;
        // Block until a response to the input request is received.
        wire_reply.recv(m_stdin);
        try
        {
            return ZmqSerializer::deserialize(wire_reply, *p_auth);
        }
        catch (std::exception& e)
        {
            std::cerr << e.what() << std::endl;
        }
        return std::nullopt;
    }

    void ServerZmqImpl::publish(PubMessage message, channel)
    {
        // (a status is not output: interrupting what prints must not wait for room)
        if (message.header().value("msg_type", "") != "status") m_publisher.waitForRoom();
        zmq::multipart_t wire_msg = ZmqSerializer::serializeIopub(std::move(message), *p_auth, m_errorHandler);
        std::size_t bytes = 0;
        for (const zmq::message_t& part : wire_msg) bytes += part.size();
        SignalsLater signals;
        std::lock_guard<std::mutex> lock(m_publishMutex);
        m_publisher.published(bytes);
        // Without waiting: the queue to the publisher thread is unbounded, so this can only be refused once that
        // thread's end is gone (the kernel is shutting down), and a message with nobody to take it is dropped
        // rather than blocking the thread that published it, for good.
        wire_msg.send(m_publisherPub, static_cast<int>(zmq::send_flags::dontwait));
    }

    void ServerZmqImpl::abortQueue(const listener& l, long polling_interval)
    {
        SignalsLater signals;
        // What the watcher already read and set aside is queued too.
        for (;;)
        {
            Message deferred;
            {
                std::lock_guard<std::recursive_mutex> control(m_controlMutex);
                if (m_deferredShell.empty())
                {
                    break;
                }
                deferred = std::move(m_deferredShell.front());
                m_deferredShell.pop_front();
            }
            l(std::move(deferred));
        }

        while (true)
        {
            zmq::multipart_t wire_msg;
            bool msg = false;
            {
                std::lock_guard<std::recursive_mutex> control(m_controlMutex);
                msg = wire_msg.recv(m_shell, ZMQ_NOBLOCK);
            }
            if (!msg)
            {
                return;
            }

            try
            {
                Message msg = ZmqSerializer::deserialize(wire_msg, *p_auth);
                l(std::move(msg));
            }
            catch (std::exception& e)
            {
                std::cerr << e.what() << std::endl;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(polling_interval));
        }
    }

    void ServerZmqImpl::updateConfig(KernelConfiguration& config) const
    {
        config.m_controlPort = getSocketPort(m_controller);
        config.m_shellPort = getSocketPort(m_shell);
        config.m_stdinPort = getSocketPort(m_stdin);
        config.m_iopubPort = m_publisher.getPort();
        config.m_hbPort = m_heartbeat.getPort();
    }

    zmq::multipart_t ServerZmqImpl::serializeIopub(PubMessage&& msg)
    {
        return ZmqSerializer::serializeIopub(std::move(msg), *p_auth, m_errorHandler);
    }
}
