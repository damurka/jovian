#include "library_use.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <utility>

namespace themisto
{
    namespace
    {
#ifdef _WIN32
        constexpr char kSeparator = ';';
#else
        constexpr char kSeparator = ':';
#endif
    }

    std::string libraryKey(const std::string& path)
    {
        if (path.empty()) return "";
        std::error_code ec;
        std::string key = std::filesystem::absolute(path, ec).lexically_normal().make_preferred().string();
        while (key.size() > 1 && (key.back() == '/' || key.back() == '\\')) key.pop_back();
#ifdef _WIN32
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(c < 0x80 ? std::tolower(c) : c); });
#endif
        return key;
    }

    std::vector<std::string> splitPathList(const std::string& list)
    {
        std::vector<std::string> paths;
        for (std::size_t from = 0; from <= list.size();)
        {
            const std::size_t end = std::min(list.find(kSeparator, from), list.size());
            if (end > from) paths.push_back(list.substr(from, end - from));
            from = end + 1;
        }
        return paths;
    }

    std::string joinPathList(const std::vector<std::string>& paths)
    {
        std::string list;
        for (const std::string& path : paths)
        {
            if (!list.empty()) list += kSeparator;
            list += path;
        }
        return list;
    }

    // Called with the lock held.
    LibraryUse::Lease LibraryUse::count(std::map<std::string, int>& counts, const std::string& library)
    {
        ++counts[library];
        return Lease(this, [this, &counts, library](void*) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (--counts[library] == 0) counts.erase(library);
            }
            m_changed.notify_all();
        });
    }

    LibraryUse::Lease LibraryUse::hold(const std::string& library)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return count(m_held, library);
    }

    LibraryUse::Lease LibraryUse::start(const std::string& library, const std::function<void()>& onWait, const std::function<bool()>& cancelled)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        for (bool waited = false; m_held.contains(library);)
        {
            if (cancelled && cancelled()) return nullptr;
            if (!std::exchange(waited, true) && onWait) onWait();
            m_changed.wait_for(lock, std::chrono::milliseconds(200));
        }
        return count(m_starting, library);
    }

    bool LibraryUse::held(const std::string& library) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_held.contains(library);
    }

    int LibraryUse::starting(const std::string& library) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto found = m_starting.find(library);
        return found == m_starting.end() ? 0 : found->second;
    }
}
