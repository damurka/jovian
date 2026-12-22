#ifndef THEMISTO_LIBRARY_LOCK_HPP
#define THEMISTO_LIBRARY_LOCK_HPP

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace themisto
{
    // The lock file in a library (or an environment) while a process installs into it.
    inline constexpr const char* kLibraryLockFile = ".jovian-install.lock";

    // One install at a time into a library, across processes: two applications
    // can run at once, and R locks the whole library while it unpacks a Windows
    // package, so the second failed half way ("failed to lock directory ... 00LOCK").
    //
    // The lock file holds its owner's pid and a token of its own, and the owner
    // refreshes it while it holds it, however long that is. A lock is a crashed
    // install's, and taken over, when its process is gone or it has not been
    // refreshed for `stale` (its pid went to another process). Taking over is one
    // rename, so of several waiters one does it, and none removes the lock
    // another has just taken; and giving the library back removes the lock only
    // while it is still this owner's. (Jovian up to 0.2.11 wrote the same file
    // from Node: the two respect each other's.)
    class LibraryLock
    {
    public:
        struct Waiting
        {
            std::function<void()> onWait; // called once, when someone else has the library
            std::function<bool()> cancelled;
            std::chrono::milliseconds stale{ 2 * 60'000 };
            std::chrono::milliseconds lookEvery{ 2000 };
        };
        // Waits until the library is this caller's; nothing when it was cancelled. Throws when the lock can't be written.
        static std::unique_ptr<LibraryLock> take(const std::filesystem::path& library, const Waiting& waiting);
        ~LibraryLock();

        LibraryLock(const LibraryLock&) = delete;
        LibraryLock& operator=(const LibraryLock&) = delete;

    private:
        LibraryLock(std::filesystem::path file, std::string token, std::chrono::milliseconds beat);

        std::filesystem::path m_file;
        std::string m_token;
        std::mutex m_mutex;
        std::condition_variable m_given;
        bool m_done = false;
        std::thread m_heart;
    };
}

#endif
