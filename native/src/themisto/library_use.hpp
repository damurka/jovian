#ifndef THEMISTO_LIBRARY_USE_HPP
#define THEMISTO_LIBRARY_USE_HPP

#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace themisto
{
    // An R library or Python environment in one form, to compare (Windows
    // paths are case-insensitive, with either slash); "" for "".
    std::string libraryKey(const std::string& path);
    // The entries of a list like PATH, without the empty ones; and the other way round.
    std::vector<std::string> splitPathList(const std::string& list);
    std::string joinPathList(const std::vector<std::string>& paths);

    // Keeps sessions being started and installs apart: an R session doesn't
    // start on a library, nor a Python one on an environment, while an install
    // replaces packages in it; and an install that holds it first and looks at
    // who uses it afterwards sees a session being started, or that session
    // waits: never missed. Libraries are named by their libraryKey().
    class LibraryUse
    {
    public:
        // Lasts until it is dropped.
        using Lease = std::shared_ptr<void>;

        // New sessions on it wait from now on.
        Lease hold(const std::string& library);
        // A session is being started on it, once nothing holds it. Nothing when cancelled.
        Lease start(const std::string& library, const std::function<void()>& onWait, const std::function<bool()>& cancelled);
        bool held(const std::string& library) const;
        // How many are.
        int starting(const std::string& library) const;

    private:
        Lease count(std::map<std::string, int>& counts, const std::string& library);

        mutable std::mutex m_mutex;
        std::condition_variable m_changed;
        std::map<std::string, int> m_held;
        std::map<std::string, int> m_starting;
    };
}

#endif
