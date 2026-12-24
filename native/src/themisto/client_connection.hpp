#ifndef THEMISTO_CLIENT_CONNECTION_HPP
#define THEMISTO_CLIENT_CONNECTION_HPP

#include <atomic>
#include <memory>
#include <string>

#include "outbox.hpp"
#include "session_registry.hpp"

namespace themisto
{
    // One WebSocket client of one session, whatever server its socket came
    // through (WsRelay's, or HttpApi's on the HTTP port) and whichever of the
    // two protocols it speaks. Attached to the session's hub from
    // construction to destruction.
    class ClientConnection
    {
    public:
        enum class Protocol
        {
            Native,  // Themisto's own: site/pages/protocol.md, section 3
            Jupyter  // a Jupyter Server's /api/kernels/<id>/channels
        };

        // Closes the connection at once (code 1008) when there is no such session.
        ClientConnection(SessionRegistry& registry, std::string sessionId, Protocol protocol, Outbox::Transport transport,
                         std::size_t maxQueuedBytes);
        ~ClientConnection();

        ClientConnection(const ClientConnection&) = delete;
        ClientConnection& operator=(const ClientConnection&) = delete;

        // A message from the client.
        void receive(const std::string& data, bool binary);

    private:
        void receiveNative(const std::string& data);
        // {"type":"ask","id","what","args","timeout"}: answered with {"type":"answer","id","result"} or {..., "error", "name"}.
        void receiveAsk(const std::string& id, const json& frame);
        void receiveJupyter(const std::string& data, bool binary);
        void onNativeEvent(SessionEvent event, const std::string& detail);
        void onJupyterEvent(SessionEvent event);

        SessionRegistry& m_registry;
        const std::string m_sessionId;
        const Protocol m_protocol;
        std::shared_ptr<Outbox> m_outbox;
        std::shared_ptr<SessionHub> m_hub;
        SessionHub::SubscriberId m_subscriber = 0;
        // For what is still being asked of the kernel for it.
        std::shared_ptr<std::atomic<bool>> m_gone = std::make_shared<std::atomic<bool>>(false);
    };
}

#endif
