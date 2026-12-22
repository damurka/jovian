#ifndef THEMISTO_WS_RELAY_HPP
#define THEMISTO_WS_RELAY_HPP

#include <memory>
#include <string>

#include <ixwebsocket/IXWebSocketServer.h>

#include "activity.hpp"
#include "outbox.hpp"
#include "session_registry.hpp"

namespace themisto
{
    // The WebSocket side of the locked-down local supervisor: sessions at
    // /sessions/<id>/messages, any number of clients each, on a port of its
    // own on 127.0.0.1. What is said on a connection is ClientConnection's.
    // (With the options that open Themisto to other clients, HttpApi serves
    // the same path on the one HTTP port instead, and this is not started.)
    class WsRelay
    {
    public:
        // `token`: what every connection must present, as ?token= or an
        // Authorization header (see access.hpp); empty turns the check off.
        WsRelay(SessionRegistry& registry, std::string token, Activity& activity,
                std::size_t maxQueuedBytes = Outbox::kDefaultMaxQueued);
        ~WsRelay();

        WsRelay(const WsRelay&) = delete;
        WsRelay& operator=(const WsRelay&) = delete;

        // Binds to an OS-assigned port on 127.0.0.1 and starts serving.
        // Returns the bound port.
        int start();
        void stop();

    private:
        SessionRegistry& m_registry;
        std::string m_token;
        Activity& m_activity;
        const std::size_t m_maxQueuedBytes;
        std::unique_ptr<ix::WebSocketServer> m_server;
    };
}

#endif
