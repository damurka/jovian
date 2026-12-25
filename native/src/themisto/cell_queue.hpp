#ifndef THEMISTO_CELL_QUEUE_HPP
#define THEMISTO_CELL_QUEUE_HPP

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "history_store.hpp"
#include "session_hub.hpp"

namespace themisto
{
    // What a session's clients have asked it to run, one at a time, whoever asked: the next goes to the kernel only
    // when the one before is finished. So a client need not wait, time, interrupt or count anything itself: it sends
    // all it has, and is told once how each ended (an "executed" frame, see site/pages/protocol.md).
    //
    // An execution is finished once the kernel has replied *and* said it is idle: the two come on different channels,
    // and only what comes before the idle is all of its output.
    class CellQueue
    {
    public:
        struct Cell
        {
            std::string id;
            std::string code;
            // As in the client's "execute" frame. What the queue itself goes by is read from them once (read()).
            adrastea::json options = adrastea::json::object();
            SessionHub::SubscriberId client = 0;
            std::chrono::milliseconds timeout{ 0 }; // from when the kernel starts on it; 0: none
            bool interruptOnTimeout = true;
            bool stopOnError = false;

            // Throws when an option isn't of its type.
            static Cell read(std::string id, std::string code, adrastea::json options, SessionHub::SubscriberId client);
        };

        // How it reaches the kernel and the clients. Called without any lock of the queue's.
        struct Outside
        {
            // Sends a cell; what went wrong, or "". May wait for a restart to finish, but not once `giveUp()`.
            std::function<std::string(const Cell&, const std::function<bool()>& giveUp)> send;
            // Interrupts the kernel; its interrupt_reply has this parent.
            std::function<void(const std::string& msgId, const std::function<bool()>& giveUp)> interrupt;
            std::function<void(SessionHub::SubscriberId, const adrastea::json&)> tell;
        };

        struct Timing
        {
            // For a kernel that doesn't say it is idle, counted from its last message about the cell.
            std::chrono::milliseconds idleWait{ 2000 };
            // For one that doesn't answer an interrupt.
            std::chrono::milliseconds interruptWait{ 5000 };
            // No cell is given longer than this, whatever its client asks for; 0: there is no limit.
            std::chrono::milliseconds longest{ 0 };
        };

        static constexpr std::size_t kDefaultSize = 100;

        explicit CellQueue(Outside outside, std::size_t maxSize = kDefaultSize) : CellQueue(std::move(outside), maxSize, Timing()) {}
        CellQueue(Outside outside, std::size_t maxSize, Timing timing);
        ~CellQueue();

        // Runs it in its turn; or why it won't be. May send it at once, on this thread.
        std::string add(Cell cell);

        // One that waits is taken out, unrun; one that runs is interrupted, once it has begun. Its client is told that it
        // was "cancelled". False when it is neither.
        bool cancel(const std::string& id);

        // A place in the queue for something else that the kernel is asked: what is behind it waits until the turn is
        // destroyed.
        class Turn
        {
        public:
            Turn(CellQueue& queue, std::uint64_t number) : m_queue(queue), m_number(number) {}
            ~Turn();
            Turn(const Turn&) = delete;
            Turn& operator=(const Turn&) = delete;
            // Until it comes; or why it never will.
            std::string wait(const std::function<bool()>& cancelled);

        private:
            CellQueue& m_queue;
            std::uint64_t m_number;
        };
        // Null, and why, when there is no place. `onlyLooks`: it changes nothing, so a cell that fails with stopOnError
        // doesn't take it along.
        std::unique_ptr<Turn> reserve(std::string& error, bool onlyLooks = false);

        // Anything running or waiting.
        bool busy() const;
        bool full() const;

        // From the hub, under its lock: these only take note.
        void see(const RelayedMessage& message);
        void onEvent(SessionEvent event);

        // Nothing is sent any more, and its thread has ended once this returns. Not to be called by what it calls.
        void close();

    private:
        using Clock = std::chrono::steady_clock;

        struct Item
        {
            std::optional<Cell> cell; // else a turn
            std::uint64_t number = 0;
            bool onlyLooks = false; // of a turn: see reserve()
        };
        struct Running
        {
            Item item;
            std::optional<Clock::time_point> deadline;
            bool timed = false; // the timeout has begun, or is off
            bool cancelled = false;
            std::optional<adrastea::json> reply;
            std::optional<std::string> error; // what its error message said
            bool idle = false;
            bool finished = false;
            // Set once it timed out: the next one waits for the answer to this interrupt.
            std::string interrupt;
        };

        // Sends what is next, if nothing runs.
        void pump();
        // What to do about the one running, now that something has changed; true when something was done.
        bool settle(std::unique_lock<std::mutex>& lock);
        void work();
        std::string refusal() const;
        // Whether nobody waits for that one any more.
        std::function<bool()> gaveUp(std::uint64_t number);

        const Outside m_outside;
        const std::size_t m_maxSize;
        const Timing m_timing;

        mutable std::mutex m_mutex;
        std::condition_variable m_changed; // for the thread
        std::condition_variable m_turned;  // for whoever waits for a turn
        std::deque<Item> m_waiting;
        std::optional<Running> m_running;
        // Turns that will not come, and why.
        std::vector<std::pair<std::uint64_t, std::string>> m_lost;
        std::uint64_t m_next = 1;
        std::uint64_t m_changes = 0;
        bool m_dead = false;   // the kernel is
        bool m_closed = false; // this is
        std::thread m_worker;
    };

    // What the cells of a session were and what came of them, for a client that wasn't there: the last ones, whoever
    // ran them, kept across restarts.
    class ExecutionHistory
    {
    public:
        // From the hub, under its lock.
        void see(const RelayedMessage& message);

        // [{"id", "code", "executionCount", "time", "messages": [as the clients were sent them, ...], "truncated"?}, ...], as JSON text.
        std::string toJson() const;

        // Writes it down too, from now on, as `about` (HistoryStore's first line) and the executions as they end.
        void keepIn(std::shared_ptr<HistoryStore> store, const std::string& sessionId, const adrastea::json& about);
        // What isn't written down yet, now: the kernel or the session has ended.
        void save();

        static constexpr std::size_t kMaxEntries = 200;
        // Of printed text in each: the newest is kept.
        static constexpr std::size_t kMaxStreamBytes = 500'000;
        // A file longer than this is written anew.
        static constexpr std::size_t kMaxStoredBytes = 64u << 20;

    private:
        struct Item
        {
            Frame frame;
            std::size_t streamBytes = 0;
        };
        struct Entry
        {
            std::string id;
            adrastea::json about;
            std::deque<Item> messages;
            std::size_t streamBytes = 0;
            bool replied = false;
            bool idle = false;
            bool unsaved = true;
        };
        static std::string toJson(const Entry& entry);
        void saveLocked();

        mutable std::mutex m_mutex;
        std::deque<Entry> m_entries;

        std::shared_ptr<HistoryStore> m_store;
        std::string m_sessionId;
        std::string m_firstLine; // what the file starts with, whenever it is written anew
        bool m_begun = false;    // there is a file
        std::size_t m_linesWritten = 0;
        std::size_t m_bytesWritten = 0;
    };
}

#endif
