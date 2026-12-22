#ifndef THEMISTO_BUSY_HELPERS_HPP
#define THEMISTO_BUSY_HELPERS_HPP

#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <optional>
#include <string>
#include <thread>

#include "adrastea/json.hpp"

#include "r_code.hpp"
#include "session_hub.hpp"

namespace themisto
{
    class Session;
    class SessionRegistry;

    // The cells a session is running (or has waiting in the kernel), whoever sent them.
    class RunningCells
    {
    public:
        void started(const std::string& msgId, RCodeFacts facts);
        // `state`: what an R kernel said of itself at the end.
        void finished(const std::string& msgId, std::optional<RSessionState> state);
        bool any() const;
        bool isRunning(const std::string& msgId) const;
        // One that may run as long as it likes, whatever the session's limit: an app.
        void setUnlimited(const std::string& msgId);
        bool isUnlimited(const std::string& msgId) const;
        // What the session has attached and defined: as it last said, and what the cells now running do, read from their code.
        RSessionState state() const;

    private:
        mutable std::mutex m_mutex;
        std::map<std::string, RCodeFacts> m_running;
        std::set<std::string> m_unlimited;
        RSessionState m_state;
    };

    // Metadata of a complete/inspect reply: "helper" when a helper R process answered it ...
    inline constexpr const char* kAnsweredBy = "jovian/answered-by";
    // ... and true when it was not answered, because a cell is running and the client did not want to wait.
    inline constexpr const char* kKernelBusy = "jovian/busy";

    // Answers a complete_request or inspect_request with nothing found, as the session is busy.
    void sayBusy(SessionHub& hub, const std::string& sessionId, const adrastea::json& header, const adrastea::json& content, SessionHub::SubscriberId client);

    // Answers completion and inspection for R sessions that are busy.
    //
    // R's interpreter runs one thing at a time and cannot be called from another
    // thread, so an R kernel answers these only after the cell it is running
    // (Python's answers them meanwhile). For the question that matters most
    // while code runs, "what is this function?", the answer does not depend on
    // the busy session's state, only on which packages it has attached. So a
    // second, idle R process (one for each R installation and libraries, started
    // on first need and shared by the sessions on them) attaches the same
    // packages and answers instead. It cannot see the objects the busy session
    // made: completion adds their names, from the last time the session finished
    // a cell, and inspecting one waits for the cell.
    class BusyHelpers
    {
    public:
        explicit BusyHelpers(SessionRegistry& registry);
        ~BusyHelpers();

        // An R cell was sent: a helper is made ready if it is still running after a second.
        void cellStarted(const Session& session, const std::string& msgId);
        // Answers a complete_request or inspect_request (`header`, `content`) of `client`, from a helper if it can;
        // else passes it on to the session's kernel, or with `waitForCell` false says that the kernel is busy.
        void answer(const Session& session, adrastea::json header, adrastea::json content, SessionHub::SubscriberId client, bool waitForCell);
        // Stops the helpers on this library (they have its packages loaded); they start again when next needed.
        void stopOn(const std::string& library);

    private:
        class Helper;
        std::shared_ptr<Helper> helperFor(const Session& session);
        void warmLoop();

        struct Warm
        {
            std::chrono::steady_clock::time_point at;
            std::shared_ptr<RunningCells> cells;
            std::string msgId;
            std::shared_ptr<Helper> helper;
        };

        SessionRegistry& m_registry;
        std::mutex m_mutex;
        std::condition_variable m_changed;
        bool m_stopping = false;
        std::map<std::string, std::shared_ptr<Helper>> m_helpers;
        std::deque<Warm> m_warm; // by time
        std::thread m_warmer;
    };
}

#endif
