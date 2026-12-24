#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdint>
#include <string>
#include <stdexcept>
#include <random>
#include <cerrno>

#include "zmq_addon.hpp"
#include "middleware_impl.hpp"

namespace adrastea
{
    std::string getControllerEndPoint(const std::string& channel)
    {
        return "inproc://" + channel + "_controller";
    }

    std::string getPublisherEndPoint()
    {
        return "inproc://publisher";
    }

    std::string getEndPoint(const std::string& transport,
        const std::string& ip,
        const std::string& port)
    {
        char sep = (transport == "tcp") ? ':' : '-';
        return transport + "://" + ip + sep + port;
    }

    int getSocketLinger()
    {
        return 1000;
    }

    std::string findFreePortImpl(zmq::socket_t& socket,
        const std::string& transport,
        const std::string& ip,
        std::size_t max_tries,
        int start,
        int stop)
    {
        std::random_device r;
        std::default_random_engine generator(r());
        std::uniform_int_distribution<int> distribution(start, stop);
        std::size_t tries(0);
        std::string rd_port;

        do
        {
            rd_port = std::to_string(distribution(generator));
        } while (++tries <= max_tries && zmq_bind(socket, getEndPoint(transport, ip, rd_port).c_str()) != 0);

        if (tries > max_tries)
        {
            rd_port = "";
        }

        return rd_port;
    }

    void initSocket(zmq::socket_t& socket,
        const std::string& transport,
        const std::string& ip,
        const std::string& port)
    {
        socket.set(zmq::sockopt::linger, getSocketLinger());

        if (!port.empty())
        {
            // A port that was given is one somebody else chose and already knows (a Jupyter connection file: the
            // launcher dials it): this socket is bound to it or the start fails. Binding another instead left a
            // kernel that said "ready" on a channel nobody could reach.
            try
            {
                socket.bind(getEndPoint(transport, ip, port));
            }
            catch (const zmq::error_t& e)
            {
                throw std::runtime_error("cannot bind " + getEndPoint(transport, ip, port) + ": " + e.what()
                    + " (the port was chosen by whoever started this process, and something else has it)");
            }
        }
        else
        {
            // No port given: this socket takes a free one itself and keeps it (no probe, so nothing can take it
            // in between); whoever needs it asks for it afterwards (getSocketPort()). Jovian's kernels and its
            // supervisor start this way, and report the ports they are bound to.
            if (findFreePortImpl(socket, transport, ip, 100, 49152, 65536).empty())
            {
                throw std::runtime_error("no free port found on " + ip);
            }
        }
    }

    void initSocket(zmq::socket_t& socket, const std::string& end_point)
    {
        socket.set(zmq::sockopt::linger, getSocketLinger());
        socket.bind(end_point);
    }

    std::string getSocketPort(const zmq::socket_t& socket)
    {
        std::string end_point = socket.get(zmq::sockopt::last_endpoint, 32);
        return end_point.substr(end_point.find_last_of(":") + 1);
    }

    std::string findFreePort(std::size_t max_tries, int start, int stop)
    {
        // Bound, but not listening: a ZeroMQ socket here for a moment would be met by a client that already waits for
        // its kernel on that port, and a ZeroMQ client that met one of the wrong kind never tries that port again.
#ifdef _WIN32
        static const int started = [] {
            WSADATA data;
            return WSAStartup(MAKEWORD(2, 2), &data);
        }();
        (void)started;
        using Handle = SOCKET;
        const auto close = [](Handle handle) { closesocket(handle); };
#else
        using Handle = int;
        const auto close = [](Handle handle) { ::close(handle); };
#endif
        std::random_device random;
        std::uniform_int_distribution<int> distribution(start, std::min(stop, 65535));
        for (std::size_t tries = 0; tries < max_tries; ++tries)
        {
            const int port = distribution(random);
            const Handle handle = ::socket(AF_INET, SOCK_STREAM, 0);
            if (handle == static_cast<Handle>(-1)) continue;
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_port = htons(static_cast<std::uint16_t>(port));
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            const bool free = ::bind(handle, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
            close(handle);
            if (free) return std::to_string(port);
        }
        throw std::runtime_error("no free port found on 127.0.0.1");
    }
}
