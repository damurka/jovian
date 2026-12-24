#include "warm_kernels.hpp"

#include <algorithm>
#include <iostream>
#include <vector>

#include "adrastea/guid.hpp"

namespace themisto
{
    using namespace std::chrono_literals;
    namespace fs = std::filesystem;

    WarmKernels::WarmKernels(SessionRegistry& registry, std::size_t count)
        : m_registry(registry), m_count(count), m_folder(fs::temp_directory_path() / ("jovian-warm-" + adrastea::newGuid().toString()))
    {
        fs::create_directories(m_folder);
        m_worker = std::thread([this] { work(); });
    }

    WarmKernels::~WarmKernels()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = true;
            m_drop = true;
        }
        m_changed.notify_all();
        m_worker.join();
        std::error_code ec;
        fs::remove(m_folder, ec); // (empty, or it stays)
    }

    WarmKernels::Kind WarmKernels::kindOf(const SessionOptions& options) const
    {
        Kind kind{ "", options };
        SessionOptions& own = kind.options;
        own.role = SessionRole::Warm;
        own.owner.clear();
        own.kernelName.clear();
        std::error_code ec;
        const fs::path folder = own.workingDirectory.empty() ? fs::current_path(ec) : fs::path(own.workingDirectory);
        const bool profile = own.kernelType == "r" && (fs::exists(folder / ".Rprofile", ec) || fs::exists(folder / ".Renviron", ec));
        own.workingDirectory = profile ? folder.string() : m_folder.string();
        kind.key = json::array({ own.kernelType, own.rHome, own.rPath, own.rLibs, own.pandocPath, own.pythonHome, own.pythonPath, own.venvPath,
                                 own.workingDirectory, own.queueSize, own.limits.memoryMb, own.limits.runningSeconds })
                       .dump(-1, ' ', false, json::error_handler_t::replace);
        return kind;
    }

    std::string WarmKernels::take(const SessionOptions& options, const std::function<bool()>& cancelled)
    {
        if (options.kernelType != "r" && options.kernelType != "python") return "";
        const Kind kind = kindOf(options);
        std::vector<std::string> dead;
        std::string taken;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wanted.push_front(kind);
            if (m_wanted.size() > m_count) m_wanted.pop_back();
            m_notBefore = Clock::now() + kDelay;
            m_changed.notify_all();
            while (taken.empty() && !m_stopping)
            {
                const auto found = std::find_if(m_kernels.begin(), m_kernels.end(), [&](const Kernel& kernel) { return kernel.key == kind.key; });
                if (found != m_kernels.end())
                {
                    taken = found->id;
                    m_kernels.erase(found);
                    const auto session = m_registry.getSession(taken);
                    if (session && session->status == SessionStatus::Ready) break;
                    std::cerr << "[themisto] a warm kernel (" << taken << ") has ended by itself" << std::endl;
                    dead.push_back(std::exchange(taken, ""));
                }
                // One that is on its way is there sooner than another that is started behind it.
                else if (m_starting.key == kind.key && !m_drop && !(cancelled && cancelled())) m_changed.wait_for(lock, 50ms);
                else break;
            }
        }
        if (!taken.empty() && !m_registry.handOver(taken, options, cancelled)) dead.push_back(std::exchange(taken, ""));
        for (const std::string& id : dead) m_registry.inBackground([this, id] { m_registry.stopSession(id); });
        return taken;
    }

    void WarmKernels::stopOn(const std::string& library)
    {
        std::vector<std::string> gone;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            std::erase_if(m_kernels, [&](const Kernel& kernel) {
                if (kernel.library != library) return false;
                gone.push_back(kernel.id);
                return true;
            });
            // Not only gone, but not counted as starting any more (LibraryUse) either.
            if (!m_starting.key.empty() && m_starting.library == library)
            {
                m_drop = true;
                m_changed.wait(lock, [&] { return m_starting.key.empty() || m_starting.library != library; });
            }
        }
        for (const std::string& id : gone) m_registry.stopSession(id);
        m_changed.notify_all();
    }

    void WarmKernels::work()
    {
        // At first, and until something else is asked for: R as it is found when a session names none.
        SessionOptions first;
        if (m_registry.resolve(first) && !first.rHome.empty())
        {
            const Kind kind = kindOf(first);
            std::lock_guard<std::mutex> lock(m_mutex);
            while (m_wanted.size() < m_count) m_wanted.push_back(kind);
        }

        std::unique_lock<std::mutex> lock(m_mutex);
        while (!m_stopping && !m_registry.stopping())
        {
            // Those nobody would get any more make room.
            std::vector<std::string> surplus;
            std::erase_if(m_kernels, [&](const Kernel& kernel) {
                const auto alike = [&](const auto& other) { return other.key == kernel.key; };
                const auto have = std::count_if(m_kernels.begin(), m_kernels.end(), alike);
                if (have <= std::count_if(m_wanted.begin(), m_wanted.end(), alike)) return false;
                if (std::any_of(surplus.begin(), surplus.end(), [&](const std::string& id) { return id == kernel.id; })) return false;
                surplus.push_back(kernel.id);
                return true;
            });
            if (!surplus.empty())
            {
                lock.unlock();
                for (const std::string& id : surplus) m_registry.stopSession(id);
                lock.lock();
                continue;
            }

            const auto missing = std::find_if(m_wanted.begin(), m_wanted.end(), [&](const Kind& kind) {
                const auto alike = [&](const auto& other) { return other.key == kind.key; };
                const std::string library = libraryOf(kind.options);
                return std::count_if(m_kernels.begin(), m_kernels.end(), alike) < std::count_if(m_wanted.begin(), m_wanted.end(), alike) &&
                       (library.empty() || !m_registry.libraryUse().held(library));
            });
            if (missing == m_wanted.end() || Clock::now() < m_notBefore)
            {
                m_changed.wait_for(lock, missing == m_wanted.end() ? std::chrono::milliseconds(1000)
                                                                   : std::chrono::ceil<std::chrono::milliseconds>(m_notBefore - Clock::now()));
                continue;
            }

            const Kind kind = *missing;
            m_starting = { kind.key, libraryOf(kind.options), "" };
            m_drop = false;
            lock.unlock();
            std::string error;
            std::string id = m_registry.createSession(kind.options, error, [this] { return m_drop.load(); });
            // The first thing a kernel runs takes it far longer than the next (Python loads what it needs for it only
            // then: 150 ms, and up to a second on a Mac). So it is what a session will be given it with, now.
            if (!m_drop && !id.empty() && !m_registry.handOver(id, kind.options, [this] { return m_drop.load(); }))
            {
                m_registry.stopSession(id);
                id.clear();
                error = "it did not run its first code";
            }
            if (m_drop && !id.empty())
            {
                m_registry.stopSession(id);
                id.clear();
            }
            lock.lock();
            if (!id.empty()) m_kernels.push_back({ m_starting.key, m_starting.library, id });
            else if (!m_drop && !m_registry.stopping())
            {
                // It would fail for a session too, which is told why; not tried again until one is asked for.
                std::cerr << "[themisto] no kernel could be started ahead: " << error << std::endl;
                std::erase_if(m_wanted, [&](const Kind& other) { return other.key == kind.key; });
            }
            m_starting = {};
            m_changed.notify_all();
        }
    }
}
