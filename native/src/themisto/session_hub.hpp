#ifndef THEMISTO_SESSION_HUB_HPP
#define THEMISTO_SESSION_HUB_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "adrastea/message.hpp"

namespace themisto
{
    // One WebSocket message, ready to send. Shared, not copied: several
    // clients may be sent the same 10 MB output.
    struct Frame
    {
        std::shared_ptr<const std::string> data;
        bool binary = false;

        std::size_t size() const { return data ? data->size() : 0; }
    };

    Frame textFrame(std::string text);

    // A message from the kernel on its way to the clients. Each protocol's
    // form of it is written on first use and then shared by every client that
    // speaks that protocol, so a session with only one kind never pays for
    // the other. Rendered only under the hub's lock.
    class RelayedMessage
    {
    public:
        // `channel`: "iopub", "shell", "control" or "stdin".
        RelayedMessage(std::string channel, std::string topic, std::shared_ptr<const adrastea::MessageBase> message);

        const std::string& channel() const { return m_channel; }
        std::string type() const { return m_message->header().value("msg_type", ""); }
        // The msg_id of the request it answers or belongs to.
        std::string parentId() const;
        const adrastea::json& content() const { return m_message->content(); }

        // Themisto's own: {"type":"message","channel","topic","msg_type","parent_msg_id","content"}.
        const Frame& native() const;
        // Jupyter Server's: {"channel","header","parent_header","metadata","content","buffers"}, in the binary
        // form when the message has buffers.
        const Frame& jupyter() const;

        // The same message, saying something else.
        RelayedMessage withNewContent(adrastea::json content) const;

    private:
        std::string withContent(const adrastea::json& envelope) const;

        std::string m_channel;
        std::string m_topic;
        std::shared_ptr<const adrastea::MessageBase> m_message;
        mutable Frame m_native;
        mutable Frame m_jupyter;
    };

    enum class SessionEvent
    {
        KernelExited,     // on its own; `detail` says how
        KernelRestarting, // asked for: the old kernel has ended, a new one is about to start under the same id
        KernelRestarted,  // ... and has
        Stopped           // the session is gone: nothing more will come
    };

    // What a client is told when it attaches.
    struct Attached
    {
        // Messages the kernel sent while no client was attached: replayed right after this ...
        std::size_t replayed = 0;
        // ... and those that did not fit in the replay buffer, lost.
        std::size_t dropped = 0;
    };

    // Called with the hub's lock held, on whatever thread has something to
    // say: they may only queue (Outbox::push), never send or call the hub.
    struct Subscriber
    {
        std::function<void(const Attached&)> onAttached;
        std::function<void(const RelayedMessage&)> onMessage;
        std::function<void(SessionEvent, const std::string& detail)> onEvent;
        // What Themisto itself has to say (tell()); not given: isn't told.
        std::function<void(const Frame&)> onTold = {};
    };

    // Themisto itself, waiting for what comes of one request of its own. Called as a Subscriber is.
    struct Listener
    {
        std::function<void(const RelayedMessage&)> onMessage;
        std::function<void(SessionEvent, const std::string& detail)> onEvent;
        // How the execution it listens to ended (tell()): given, no client is told.
        std::function<void(const adrastea::json&)> onTold = {};
    };

    // The clients of one session, any number of them. It outlives the kernel
    // process: a restart hands it to the new one, so nobody is disconnected.
    //
    // As in Jupyter, output (iopub) goes to every client, and what answers a
    // request (a reply; an input_request, which asks whoever ran the code)
    // only to the client that made it -- or, when that one is gone, to all
    // who are there, since one of them may be the same user reconnected.
    //
    // With nobody attached, messages are kept, the oldest dropped beyond
    // `replayBytes`, and given to the next client.
    class SessionHub
    {
    public:
        using SubscriberId = std::uint64_t;
        static constexpr std::size_t kDefaultReplayBytes = 64u << 20;

        explicit SessionHub(std::size_t replayBytes = kDefaultReplayBytes) : m_replayBytes(replayBytes) {}

        SubscriberId subscribe(Subscriber subscriber);
        // Once this returns, the subscriber is not being called and will not be.
        void unsubscribe(SubscriberId id);
        std::size_t subscriberCount() const;

        // Looks at a request's reply before the client gets it; what it returns replaces its content. Called without
        // the hub's lock.
        using OnReply = std::function<std::optional<adrastea::json>(const RelayedMessage&)>;

        // Before sending a request: its reply is for this client (0: for everyone).
        void expectReply(const std::string& msgId, SubscriberId id, OnReply onReply = {});

        // Before sending a request of Themisto's own: its reply is for the listener alone, its output for the clients
        // too (but not kept for one that is yet to come). Once unlisten() returns, the listener is not called any more.
        void listen(const std::string& msgId, Listener listener);
        void unlisten(const std::string& msgId);

        // Something that sees every message and event before any client does. Before the first of them; it stays.
        void watch(Listener watcher) { m_watchers.push_back(std::move(watcher)); }

        // Tells a client something, in its place among what the kernel says: how an execution ended. As with a reply,
        // when that client is gone, whoever is there is told, or the next to come.
        void tell(SubscriberId client, const adrastea::json& frame);
        // The same for that client alone, the frame made while nothing else can be said.
        void answer(SubscriberId client, const std::function<Frame()>& make);

        void publish(const RelayedMessage& message);
        void notify(SessionEvent event, const std::string& detail);

        // "starting", "idle", "busy", "dead": the kernel's last status message.
        std::string executionState() const;
        std::chrono::system_clock::time_point lastActivity() const;

        // The request the kernel has been busy with the longest (an interrupt is one too, beside what it interrupts),
        // by its id, and since when.
        struct Work
        {
            std::string id;
            std::chrono::steady_clock::time_point since;
        };
        std::optional<Work> work() const;

    private:
        // Kept for the next client: a message, or something it is told.
        struct Kept
        {
            std::optional<RelayedMessage> message;
            Frame told;
            std::size_t size() const { return message ? message->native().size() : told.size(); }
        };
        void remember(Kept kept);

        mutable std::mutex m_mutex;
        std::map<SubscriberId, Subscriber> m_subscribers;
        SubscriberId m_nextId = 1;
        struct Request
        {
            SubscriberId client = 0;
            OnReply onReply;
        };
        std::unordered_map<std::string, Request> m_requests;
        std::unordered_map<std::string, Listener> m_listeners;
        std::vector<Listener> m_watchers;

        // Only once a client has been: nothing before the first is missed by anyone.
        bool m_hadSubscriber = false;
        std::size_t m_replayBytes;
        std::size_t m_backlogBytes = 0;
        std::size_t m_backlogDropped = 0;
        std::deque<Kept> m_backlog;
        // Set while the kernel is dead, for a client that attaches after it died.
        bool m_exited = false;
        std::string m_exitReason;

        std::string m_executionState = "starting";
        std::map<std::string, std::chrono::steady_clock::time_point> m_work;
        std::chrono::system_clock::time_point m_lastActivity = std::chrono::system_clock::now();
    };
}

#endif
