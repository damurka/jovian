#ifndef THEMISTO_WARM_KERNELS_HPP
#define THEMISTO_WARM_KERNELS_HPP

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "session_registry.hpp"

namespace themisto
{
    // R and Python kernels started before anybody asks (--warm-kernels N), so that a new session gets one at once
    // instead of waiting for it to start.
    //
    // Kept are kernels like the last N that were asked for, whatever they were (at first, N of the default R): one is
    // only given to a session that would have started it the same way, the options and limits alike. The one thing that
    // may differ is the working directory, which it is moved to; but R reads .Rprofile and .Renviron from the one it
    // starts in, so a folder with either only gets kernels that were started there.
    //
    // They are sessions of Themisto's own (SessionRole::Warm) until then: not listed, not counted.
    class WarmKernels
    {
    public:
        WarmKernels(SessionRegistry& registry, std::size_t count);
        ~WarmKernels();

        // One for a session with these options (its kernel's name resolved), which it then is; "" when there is none.
        std::string take(const SessionOptions& options, const std::function<bool()>& cancelled);

        // Ends those on that library (a libraryKey()), and has none start on it while it is held: an install is about
        // to replace packages there.
        void stopOn(const std::string& library);

        // How long after the last session was asked for the next is started: it takes a processor, and new sessions wait
        // for its start.
        static constexpr std::chrono::milliseconds kDelay{ 1000 };

    private:
        using Clock = std::chrono::steady_clock;
        struct Kind
        {
            std::string key;
            SessionOptions options;
        };
        struct Kernel
        {
            std::string key;
            std::string library;
            std::string id;
        };
        // What a kernel for these options is started with, and the text that tells it from others.
        Kind kindOf(const SessionOptions& options) const;
        void work();

        SessionRegistry& m_registry;
        const std::size_t m_count;
        std::filesystem::path m_folder; // an empty one, for them to start in

        std::mutex m_mutex;
        std::condition_variable m_changed;
        std::deque<Kind> m_wanted; // the last asked for first
        std::deque<Kernel> m_kernels;
        Kernel m_starting;               // the one being started, if its key isn't empty
        std::atomic<bool> m_drop{ false }; // it is not wanted any more
        Clock::time_point m_notBefore = Clock::now();
        bool m_stopping = false;
        std::thread m_worker;
    };
}

#endif
