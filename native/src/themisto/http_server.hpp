#ifndef THEMISTO_HTTP_SERVER_HPP
#define THEMISTO_HTTP_SERVER_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>

#include <httplib.h>

#include "adrastea/json.hpp"

namespace themisto
{
    // How long a WebSocket's other side has to answer our Close: one that is gone, or stuck, never does.
    constexpr std::chrono::seconds kCloseAnswerTime{ 5 };

    // Whether what a handler threw says that the request's JSON was not what it should have been: no JSON, or a field of
    // another type. (316 is about text of our own that is not UTF-8.)
    inline bool isWrongJson(const std::exception& error)
    {
        const auto* json = dynamic_cast<const nlohmann::json::exception*>(&error);
        return json && json->id != 316;
    }

    // The library's server, whose WebSockets can also be ended from another thread than the one that reads them (the
    // library's own close() waits for the answer by reading, and its read waits for five minutes).
    class HttpServer final : public httplib::Server
    {
    public:
        struct Connection
        {
            explicit Connection(socket_t socket) : socket(socket) {}
            // Whoever is reading it gets an end. Only while the request is being answered: the socket's number is
            // another connection's afterwards.
            void end()
            {
                ended = true;
                httplib::detail::shutdown_socket(socket);
            }

            const socket_t socket;
            std::atomic<bool> ended{ false };
        };

        // That of the request this thread is answering.
        static std::shared_ptr<Connection> connection() { return s_connection; }

    private:
        // A connection as the library uses it, which also looks whether it was ended: on Windows a shutdown() here does
        // not wake a thread that waits for the other side, to send something or to take it.
        class Stream final : public httplib::Stream
        {
        public:
            Stream(httplib::Stream& stream, const Connection& connection, std::chrono::microseconds readTimeout, std::chrono::microseconds writeTimeout)
                : m_stream(stream), m_connection(connection), m_readTimeout(readTimeout), m_writeTimeout(writeTimeout) {}

            bool is_readable() const override { return m_stream.is_readable(); }
            bool wait_readable() const override { return m_stream.wait_readable(); }
            bool wait_writable() const override { return m_stream.wait_writable(); }
            bool is_peer_alive() const override { return m_stream.is_peer_alive(); }
            void get_remote_ip_and_port(std::string& ip, int& port) const override { m_stream.get_remote_ip_and_port(ip, port); }
            void get_local_ip_and_port(std::string& ip, int& port) const override { m_stream.get_local_ip_and_port(ip, port); }
            socket_t socket() const override { return m_stream.socket(); }
            time_t duration() const override { return m_stream.duration(); }
            void set_read_timeout(time_t seconds, time_t microseconds = 0) override
            {
                m_stream.set_read_timeout(seconds, microseconds);
                m_readTimeout = std::chrono::seconds(seconds) + std::chrono::microseconds(microseconds);
            }

            ssize_t read(char* data, size_t size) override
            {
                if (!m_stream.is_readable()) // nothing left of what was read before
                {
                    const bool ready = wait(m_readTimeout, httplib::detail::select_read);
                    if (m_connection.ended) return failed(httplib::Error::ConnectionClosed, 0);
                    if (!ready) return failed(httplib::Error::Timeout, -1);
                }
                const ssize_t count = m_stream.read(data, size);
                error_ = m_stream.get_error();
                return count;
            }

            ssize_t write(const char* data, size_t size) override
            {
                return wait(m_writeTimeout, httplib::detail::select_write) && !m_connection.ended ? m_stream.write(data, size) : -1;
            }

        private:
            // Until the socket is ready (or broken, which using it will tell), or the connection was ended.
            bool wait(std::chrono::microseconds timeout, ssize_t (*select)(socket_t, time_t, time_t)) const
            {
                const auto until = std::chrono::steady_clock::now() + timeout;
                while (!m_connection.ended)
                {
                    const auto left = std::chrono::duration_cast<std::chrono::microseconds>(until - std::chrono::steady_clock::now());
                    if (left.count() <= 0) return false;
                    const auto part = (std::min)(left, std::chrono::microseconds(999'999));
                    if (select(m_connection.socket, 0, static_cast<time_t>(part.count())) != 0) return true;
                }
                return false;
            }

            ssize_t failed(httplib::Error error, ssize_t result)
            {
                error_ = error;
                return result;
            }

            httplib::Stream& m_stream;
            const Connection& m_connection;
            std::chrono::microseconds m_readTimeout;
            const std::chrono::microseconds m_writeTimeout;
        };

        // As in the library, but for the connection and its stream. (SSLServer does the same.)
        bool process_and_close_socket(socket_t socket) override
        {
            const auto connection = std::make_shared<Connection>(socket);
            s_connection = connection;
            const auto readTimeout = std::chrono::seconds(read_timeout_sec_) + std::chrono::microseconds(read_timeout_usec_);
            const auto writeTimeout = std::chrono::seconds(write_timeout_sec_) + std::chrono::microseconds(write_timeout_usec_);
            std::string remoteAddress, localAddress;
            int remotePort = 0, localPort = 0;
            httplib::detail::get_remote_ip_and_port(socket, remoteAddress, remotePort);
            httplib::detail::get_local_ip_and_port(socket, localAddress, localPort);
            bool upgraded = false;
            const bool result = httplib::detail::process_server_socket(
                svr_sock_, socket, keep_alive_max_count_, keep_alive_timeout_sec_, read_timeout_sec_, read_timeout_usec_, write_timeout_sec_,
                write_timeout_usec_, [&](httplib::Stream& plain, bool closeConnection, bool& connectionClosed) {
                    Stream stream(plain, *connection, readTimeout, writeTimeout);
                    return process_request(stream, remoteAddress, remotePort, localAddress, localPort, closeConnection, connectionClosed, nullptr,
                                           &upgraded);
                });
            s_connection.reset();
            httplib::detail::shutdown_socket(socket);
            httplib::detail::close_socket(socket);
            return result;
        }

        static inline thread_local std::shared_ptr<Connection> s_connection;
    };
}

#endif
