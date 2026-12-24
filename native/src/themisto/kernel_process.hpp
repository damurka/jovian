#ifndef THEMISTO_KERNEL_PROCESS_HPP
#define THEMISTO_KERNEL_PROCESS_HPP

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace themisto
{
    struct KernelProcessOptions
    {
        std::string kernelExePath;
        std::string rHome;
        std::string rPath;
        std::string rLibs;
        std::string pandocPath;
        // Carpo (Python) equivalents of the R fields above -- only one set
        // is ever non-empty for a given process (SessionRegistry only fills
        // in the fields matching SessionOptions::kernelType), but both live
        // on this one struct rather than a variant: toArgPairs()
        // (kernel_process.cpp) already skips empty values when building
        // argv, so passing both unconditionally costs nothing and avoids
        // needing a kernel-type switch here too.
        std::string pythonHome;
        std::string pythonPath;
        std::string venvPath;
        // Callisto (Stata).
        std::string stataHome;
        std::string stataEdition;
        // Directory the kernel process starts in (empty = inherit the
        // supervisor's). Validated before spawning -- see KernelProcess::start().
        std::string workingDirectory;
        // The arguments to pass instead of Adrastea's own flags (above and
        // below), for a kernel that is not one of ours (Ark). Empty: ours.
        std::vector<std::string> explicitArgs;
        // Environment variables the kernel gets on top of the supervisor's.
        std::map<std::string, std::string> extraEnv;
        // A Jupyter kernel interrupted by signal (its kernelspec's
        // interrupt_mode): on Windows it gets an inherited event to wait on,
        // named in JPY_INTERRUPT_EVENT, which interrupt() sets -- as
        // jupyter_client does; on POSIX interrupt() sends SIGINT.
        bool interruptBySignal = false;
        std::string registrationIp;
        std::string registrationPort;
        // What the kernel registers as (--registration-id); the registration listener accepts only that
        std::string registrationId;
        std::string key;
        // Of memory, for the process and those it starts (on Linux, for each of them); 0: no limit. Asking for more
        // fails, as on a computer without it: R says "cannot allocate vector of size ...". Not on macOS.
        std::uint64_t memoryLimitBytes = 0;
    };

    // Spawns/owns one `elara` child process. Deliberately minimal --
    // the supervisor never talks to the kernel through this class after
    // spawning it; all runtime traffic (execute, interrupt, shutdown) goes
    // over the ZMQ ClientZmq connection established once the kernel
    // registers (see session_registry.cpp). This class only covers what
    // process supervision needs: start, liveness, and a last-resort kill.
    class KernelProcess
    {
    public:
        explicit KernelProcess(const KernelProcessOptions& options);
        ~KernelProcess();

        KernelProcess(const KernelProcess&) = delete;
        KernelProcess& operator=(const KernelProcess&) = delete;

        void start();
        bool isAlive() const;
        void kill();
        // Ends the process at once, from any thread that keeps kill() from being called meanwhile.
        void terminate();
        // Interrupts a kernel started with interruptBySignal (see above);
        // false when it wasn't, or the process is gone.
        bool interrupt();

        // Diagnostic description for when a kernel is declared dead via
        // heartbeat timeout (see SessionRegistry's kernel-status listener):
        // distinguishes a genuine process exit (with its exit code, decoded
        // for common native-crash codes where recognized) from a kernel
        // that's still running but simply didn't answer heartbeat pings in
        // time -- these look identical from the "no more pongs" signal
        // alone, but call for very different debugging (a real crash vs. a
        // hang/deadlock/long blocking call).
        std::string describeStatus() const;

        // 0 before start() (or after the process id itself becomes
        // meaningless to report, e.g. never started) -- a real PID is
        // always positive on both Windows and POSIX, so 0 is an
        // unambiguous "not available" sentinel.
        std::int64_t pid() const;

        // The last lines the kernel wrote to its stdout and stderr (at most a few thousand characters), for telling
        // why it ended.
        std::string lastOutput();

        // Current resident/working-set memory, in bytes -- nullopt if it
        // couldn't be determined (process not running, or platform support
        // isn't implemented; see kernel_process.cpp's per-platform
        // comments). A best-effort diagnostic for tools like the
        // playground, not something any other part of this codebase
        // depends on for correctness.
        std::optional<std::uint64_t> memoryUsageBytes() const;

    private:
        void startOutputPump(void* readHandle);
        void endOutputPump();

#ifndef _WIN32
        void spawn();
        // Wraps waitpid(m_processId, ...), caching the result the first
        // time it successfully reaps the child. POSIX only allows a
        // zombie's exit status to be retrieved once -- isAlive(),
        // describeStatus() and kill() can each be called, in any order,
        // including after one another, and all need that same answer.
        // Same tri-state contract as waitpid() itself: m_processId (a
        // positive reap, whether just now or previously cached), 0 (still
        // running -- only possible with WNOHANG and no cached reap yet),
        // or -1 (error).
        // From any thread; the answer is there as soon as m_reaped is set.
        pid_t waitpidCached(int options) const;
        // Only while the process has not been waited for: its id may be another's afterwards.
        bool signalIfAlive(int signal);
#endif

        KernelProcessOptions m_options;
        std::thread m_outputThread;
        // Cleared by kill(): the pump then takes what is in the pipe and ends, instead of waiting for an end of
        // file that a child of the kernel's (one that inherited the pipe) may never give.
        std::atomic<bool> m_running{ false };
        std::mutex m_pumpMutex;
        std::condition_variable m_pumpEnded;
        bool m_pumpExited = false;
        static constexpr std::size_t kLastOutput = 1500;
        std::string m_lastOutput; // (under m_pumpMutex)

#ifdef _WIN32
        void* m_processHandle = nullptr;
        unsigned long m_processId = 0;
        // interruptBySignal: the event the kernel waits on (JPY_INTERRUPT_EVENT).
        void* m_interruptEvent = nullptr;
#else
        int m_processId = -1;
        int m_stdoutFd = -1;
        mutable std::mutex m_reapMutex; // for the two below
        mutable bool m_reaped = false;
        mutable int m_exitStatus = 0;
#endif
    };

#ifndef _WIN32
    // Many systems let a program have 1024 files open unless it asks for more, and each session takes about twenty.
    // (The programs we start get what we were given.)
    void raiseFileLimit();
#endif

    // Throws when hardly any more files can be opened: ZeroMQ ends the program when it can't open one.
    void needRoom();
}

#endif
