#include "ws_relay.hpp"

#include "access.hpp"
#include "client_connection.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <regex>
#include <stdexcept>

#include "adrastea/middleware.hpp"

namespace themisto
{
    namespace
    {
        std::string extractSessionId(const std::string& uri)
        {
            static const std::regex pattern(R"(^/sessions/([^/]+)/messages/?$)");
            std::smatch match;
            const std::string path = access::pathOf(uri);
            if (std::regex_match(path, match, pattern))
            {
                return match[1];
            }
            return std::string();
        }

        // Per-connection state: ixwebsocket registers one onMessageCallback
        // per connection (fired for every Open/Message/Close/Error event on
        // it), so the session this connection is bound to needs to persist
        // across those calls rather than being re-resolved each time.
        struct ConnectionState
        {
            // Counted in Activity::openConnections() (only accepted ones).
            bool counted = false;
            std::unique_ptr<ClientConnection> client;
        };
    }

    WsRelay::WsRelay(SessionRegistry& registry, std::string token, Activity& activity, std::size_t maxQueuedBytes)
        : m_registry(registry), m_token(std::move(token)), m_activity(activity), m_maxQueuedBytes(maxQueuedBytes) {}

    WsRelay::~WsRelay()
    {
        stop();
    }

    int WsRelay::start()
    {
        // Not port 0: unlike cpp-httplib's bind_to_any_port() (used in
        // http_api.cpp), ix::SocketServer::getPort() just echoes back
        // whatever port its constructor was given -- it doesn't query the
        // OS for the real ephemeral port after an OS-assigned (0) bind. Pick
        // one explicitly instead, the same way ZMQ ports are already picked
        // elsewhere in this codebase (see findFreePort() usage in
        // elara.cpp/engine.cpp).
        // Another process can take it before it is bound here: then another is tried.
        int port = 0;
        for (int attempt = 1;; ++attempt)
        {
            port = std::stoi(adrastea::findFreePort());
            m_server = std::make_unique<ix::WebSocketServer>(port, "127.0.0.1");
            const auto bound = m_server->listen();
            if (bound.first) break;
            if (attempt == 20) throw std::runtime_error("Failed to bind WebSocket server: " + bound.second);
        }
        // No compression: the client is on this machine, so there is no network to spare, and deflating a large
        // message cost far more than sending it (a 4 MB page of numbers: 650 ms of the 740 ms the request took).
        m_server->disablePerMessageDeflate();

        m_server->setOnConnectionCallback(
            [this](std::weak_ptr<ix::WebSocket> weakWebSocket, std::shared_ptr<ix::ConnectionState>) {
                auto webSocket = weakWebSocket.lock();
                if (!webSocket)
                {
                    return;
                }

                auto state = std::make_shared<ConnectionState>();

                webSocket->setOnMessageCallback(
                    [this, weakWebSocket, state](const ix::WebSocketMessagePtr& msg) {
                        if (msg->type == ix::WebSocketMessageType::Open)
                        {
                            // The same rule as the HTTP API (access.hpp).
                            // ixwebsocket has no hook before the upgrade,
                            // so a refused connection is closed at once and
                            // never bound to a session.
                            auto header = [&](const char* name) {
                                for (const auto& [key, value] : msg->openInfo.headers)
                                {
                                    if (key.size() == std::strlen(name) &&
                                        std::equal(key.begin(), key.end(), name, [](char a, char b) {
                                            return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                                        }))
                                    {
                                        return value;
                                    }
                                }
                                return std::string();
                            };
                            auto verdict = access::check(header("Origin"), header("Authorization"), msg->openInfo.uri, m_token);
                            if (verdict != access::Verdict::Allowed)
                            {
                                if (auto ws = weakWebSocket.lock())
                                {
                                    ws->close(verdict == access::Verdict::FromBrowser ? 4403 : 4401,
                                        verdict == access::Verdict::FromBrowser ? "requests from web pages are not accepted"
                                                                                : "missing or wrong access token");
                                }
                                return;
                            }

                            state->counted = true;
                            m_activity.connectionOpened();
                            Outbox::Transport transport;
                            transport.send = [weakWebSocket](const std::string& data, bool binary) {
                                auto ws = weakWebSocket.lock();
                                if (!ws) return;
                                // sendUtf8Text(), which does not check the text again: every frame pushed is
                                // JSON this process wrote (valid UTF-8, or dump() would have thrown) around
                                // content the serializer has checked. send() reads all of it once more, and
                                // closes the connection if it finds fault.
                                if (binary) ws->sendBinary(data);
                                else ws->sendUtf8Text(data);
                            };
                            transport.buffered = [weakWebSocket]() -> std::size_t {
                                auto ws = weakWebSocket.lock();
                                return ws ? ws->bufferedAmount() : 0;
                            };
                            transport.close = [weakWebSocket](int code, const std::string& reason) {
                                if (auto ws = weakWebSocket.lock()) ws->close(static_cast<uint16_t>(code), reason);
                            };
                            state->client = std::make_unique<ClientConnection>(
                                m_registry, extractSessionId(msg->openInfo.uri), ClientConnection::Protocol::Native,
                                std::move(transport), m_maxQueuedBytes);
                        }
                        else if (msg->type == ix::WebSocketMessageType::Message)
                        {
                            m_activity.touch();
                            if (state->client) state->client->receive(msg->str, msg->binary);
                        }
                        else if (msg->type == ix::WebSocketMessageType::Close)
                        {
                            if (state->counted)
                            {
                                state->counted = false;
                                m_activity.connectionClosed();
                            }
                            state->client.reset();
                        }
                    });
            });

        m_server->start();
        return port;
    }

    void WsRelay::stop()
    {
        if (m_server)
        {
            m_server->stop();
        }
    }
}
