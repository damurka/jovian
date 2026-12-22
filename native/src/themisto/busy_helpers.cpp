#include "busy_helpers.hpp"

#include <functional>
#include <iostream>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include "kernel_calls.hpp"
#include "session_registry.hpp"

namespace themisto
{
    namespace
    {
        using namespace std::chrono_literals;
        using Clock = std::chrono::steady_clock;

        constexpr auto kWarmAfter = 1s;
        constexpr auto kAnswerTimeout = 30s;
        // A helper nobody asks anything stops after this long.
        constexpr auto kIdle = 10min;

        KernelWait answerWait()
        {
            KernelWait wait;
            wait.timeout = kAnswerTimeout;
            return wait;
        }

        void publishReply(SessionHub& hub, const std::string& sessionId, const json& header, json content, SessionHub::SubscriberId client)
        {
            std::string type = header.value("msg_type", "");
            type.replace(type.rfind("_request"), std::string::npos, "_reply");
            hub.expectReply(header.value("msg_id", ""), client);
            hub.publish({ "shell", type, std::make_shared<const adrastea::Message>(
                adrastea::Message::guid_list{}, adrastea::makeHeader(type, "themisto", sessionId), header,
                json::object(), std::move(content), adrastea::buffer_sequence()) });
        }

        void addAll(std::vector<std::string>& list, const std::vector<std::string>& more)
        {
            std::set<std::string> there(list.begin(), list.end());
            for (const std::string& item : more)
            {
                if (there.insert(item).second) list.push_back(item);
            }
        }
    }

    // ---- RunningCells ----

    void RunningCells::started(const std::string& msgId, RCodeFacts facts)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_running[msgId] = std::move(facts);
    }

    void RunningCells::finished(const std::string& msgId, std::optional<RSessionState> state)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_running.erase(msgId);
        m_unlimited.erase(msgId);
        if (state) m_state = std::move(*state);
    }

    bool RunningCells::any() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return !m_running.empty();
    }

    bool RunningCells::isRunning(const std::string& msgId) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_running.contains(msgId);
    }

    void RunningCells::setUnlimited(const std::string& msgId)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_unlimited.insert(msgId);
    }

    bool RunningCells::isUnlimited(const std::string& msgId) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_unlimited.contains(msgId);
    }

    RSessionState RunningCells::state() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        RSessionState state = m_state;
        for (const auto& [id, facts] : m_running)
        {
            addAll(state.packages, facts.packages);
            addAll(state.globals, facts.defines);
        }
        return state;
    }

    void sayBusy(SessionHub& hub, const std::string& sessionId, const json& header, const json& content, SessionHub::SubscriberId client)
    {
        json reply = { { "status", "ok" }, { "metadata", { { kKernelBusy, true } } } };
        if (header.value("msg_type", "") == "complete_request")
        {
            const json cursor = content.value("cursor_pos", json(0));
            reply["matches"] = json::array();
            reply["cursor_start"] = cursor;
            reply["cursor_end"] = cursor;
        }
        else
        {
            reply["found"] = false;
            reply["data"] = json::object();
        }
        publishReply(hub, sessionId, header, std::move(reply), client);
    }

    // One helper R process, and the thread that asks it, one thing at a time: attaching packages and asking must not mix.
    class BusyHelpers::Helper
    {
    public:
        Helper(SessionRegistry& registry, SessionOptions options)
            : m_registry(registry), m_options(std::move(options)), m_library(libraryOf(m_options)), m_thread([this] { work(); })
        {
        }

        ~Helper()
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_stopping = true;
            }
            m_changed.notify_all();
            m_thread.join();
            stopProcess();
        }

        const std::string& library() const { return m_library; }

        void enqueue(std::function<void()> job)
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_jobs.push_back(std::move(job));
            }
            m_changed.notify_all();
        }

        void stopProcess()
        {
            std::string id;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                id = std::exchange(m_sessionId, "");
            }
            if (!id.empty()) m_registry.stopSession(id);
        }

        // On the helper's own thread: the process running, with these packages attached. Its session's id.
        std::string prepare(const RSessionState& state)
        {
            std::string id;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                id = m_sessionId;
            }
            auto session = id.empty() ? nullptr : m_registry.getSession(id);
            if (!session || session->status != SessionStatus::Ready)
            {
                if (session) stopProcess(); // it crashed
                m_attached.clear();
                std::string error;
                id = m_registry.createSession(m_options, error);
                if (id.empty()) throw std::runtime_error(error);
                std::lock_guard<std::mutex> lock(m_mutex);
                m_sessionId = id;
            }
            session.reset();
            std::vector<std::string> missing;
            for (const std::string& package : state.packages)
            {
                if (!m_attached.contains(package)) missing.push_back(package);
            }
            if (!missing.empty())
            {
                executeAndWait(m_registry, id, attachCode(missing), { { "silent", true } }, answerWait());
                m_attached.insert(missing.begin(), missing.end());
            }
            return id;
        }

        json ask(const std::string& type, const json& content, const RSessionState& state)
        {
            json reply = requestAndWait(m_registry, prepare(state), type, content, answerWait());
            if (reply.value("status", "ok") != "ok") throw std::runtime_error(reply.value("evalue", "it reported an error"));
            return reply;
        }

    private:
        void work()
        {
            for (;;)
            {
                std::function<void()> job;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    if (!m_changed.wait_for(lock, kIdle, [this] { return m_stopping || !m_jobs.empty(); }))
                    {
                        lock.unlock();
                        stopProcess();
                        continue;
                    }
                    if (m_stopping) return;
                    job = std::move(m_jobs.front());
                    m_jobs.pop_front();
                }
                try
                {
                    job();
                }
                catch (const std::exception& e)
                {
                    if (!m_registry.stopping()) std::cerr << "[themisto] the helper R process: " << e.what() << std::endl;
                }
            }
        }

        SessionRegistry& m_registry;
        const SessionOptions m_options;
        const std::string m_library;
        std::mutex m_mutex;
        std::condition_variable m_changed;
        std::deque<std::function<void()>> m_jobs;
        bool m_stopping = false;
        std::string m_sessionId;
        std::set<std::string> m_attached; // the thread's own
        std::thread m_thread;             // last: it uses the others
    };

    // ---- BusyHelpers ----

    BusyHelpers::BusyHelpers(SessionRegistry& registry) : m_registry(registry) {}

    BusyHelpers::~BusyHelpers()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = true;
        }
        m_changed.notify_all();
        if (m_warmer.joinable()) m_warmer.join();
        m_warm.clear();
        m_helpers.clear();
    }

    std::shared_ptr<BusyHelpers::Helper> BusyHelpers::helperFor(const Session& session)
    {
        SessionOptions options;
        options.kernelType = "r";
        options.rHome = session.options.rHome;
        options.rPath = session.options.rPath;
        options.rLibs = session.options.rLibs;
        options.pandocPath = session.options.pandocPath;
        options.role = SessionRole::Helper;
        const std::string key = options.rHome + "\n" + options.rPath + "\n" + options.rLibs;
        std::lock_guard<std::mutex> lock(m_mutex);
        auto& helper = m_helpers[key];
        if (!helper) helper = std::make_shared<Helper>(m_registry, options);
        return helper;
    }

    void BusyHelpers::cellStarted(const Session& session, const std::string& msgId)
    {
        Warm warm{ Clock::now() + kWarmAfter, session.cells, msgId, helperFor(session) };
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_warmer.joinable()) m_warmer = std::thread([this] { warmLoop(); });
            m_warm.push_back(std::move(warm));
        }
        m_changed.notify_all();
    }

    void BusyHelpers::warmLoop()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        while (!m_stopping)
        {
            if (m_warm.empty())
            {
                m_changed.wait(lock);
                continue;
            }
            if (const auto at = m_warm.front().at; Clock::now() < at)
            {
                m_changed.wait_until(lock, at);
                continue;
            }
            const Warm warm = std::move(m_warm.front());
            m_warm.pop_front();
            if (!warm.cells->isRunning(warm.msgId)) continue;
            // (a raw pointer: the job is the helper's own)
            warm.helper->enqueue([helper = warm.helper.get(), cells = warm.cells] {
                if (cells->any()) helper->prepare(cells->state());
            });
        }
    }

    void BusyHelpers::answer(const Session& session, json header, json content, SessionHub::SubscriberId client, bool waitForCell)
    {
        auto helper = helperFor(session);
        helper->enqueue([this, helper = helper.get(), id = session.id, hub = session.hub, cells = session.cells,
                         header = std::move(header), content = std::move(content), client, waitForCell]() mutable {
            const std::string type = header.value("msg_type", "");
            const bool completing = type == "complete_request";
            if (cells->any())
            {
                try
                {
                    const RSessionState state = cells->state();
                    json reply = helper->ask(type, content, state);
                    if (completing || reply.value("found", false))
                    {
                        if (completing)
                        {
                            const std::string code = content.value("code", "");
                            std::vector<std::string> names = state.globals;
                            addAll(names, analyzeR(code).defines);
                            reply = withNames(std::move(reply), code, content.value("cursor_pos", std::size_t(0)), names);
                        }
                        if (!reply["metadata"].is_object()) reply["metadata"] = json::object();
                        reply["metadata"][kAnsweredBy] = "helper";
                        publishReply(*hub, id, header, std::move(reply), client);
                        return;
                    }
                }
                catch (const std::exception& e)
                {
                    if (m_registry.stopping()) return;
                    std::cerr << "[themisto] the helper R process could not answer for a busy session: " << e.what() << std::endl;
                }
            }
            if (!waitForCell && cells->any()) sayBusy(*hub, id, header, content, client);
            else m_registry.passOn(id, std::move(header), std::move(content), client);
        });
    }

    void BusyHelpers::stopOn(const std::string& library)
    {
        std::vector<std::shared_ptr<Helper>> helpers;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& [key, helper] : m_helpers)
            {
                if (helper->library() == library) helpers.push_back(helper);
            }
        }
        for (const auto& helper : helpers) helper->stopProcess();
    }
}
