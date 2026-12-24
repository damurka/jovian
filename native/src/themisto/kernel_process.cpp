#include "kernel_process.hpp"
#include "adrastea/system.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <vector>
#include <algorithm>
#include <condition_variable>
#include <mutex>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#else
#include <cerrno>
#include <poll.h>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <functional>
#include <future>
#include <thread>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif
#endif

namespace themisto
{
    namespace
    {
        // Failing here, with the path in the message, beats the kernel
        // silently starting somewhere else (POSIX chdir failure) or a
        // generic "CreateProcess failed" (Windows) for a typo'd directory.
        void validateWorkingDirectory(const std::string& dir)
        {
            if (dir.empty())
            {
                return;
            }
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec))
            {
                throw std::runtime_error("workingDirectory does not exist or is not a directory: " + dir);
            }
        }
    }

    namespace
    {
#ifndef _WIN32
        // A program we start gets our standard streams and nothing else. With the sockets it would get too, a connection
        // we close stays open for as long as it lives, and so does our port once we have ended.
        // (Called between fork() and exec(), where little else than system calls may be used.)
        // How many files this program could have open when it was started: what the ones it starts get
        rlimit s_filesBefore{};

        void closeOnExec()
        {
#if defined(__linux__) && defined(SYS_close_range)
            constexpr unsigned closeRangeCloexec = 4; // CLOSE_RANGE_CLOEXEC: Linux 5.11
            if (syscall(SYS_close_range, 3u, ~0u, closeRangeCloexec) == 0) return;
#endif
            const long most = sysconf(_SC_OPEN_MAX);
            const int end = most < 0 ? 65536 : static_cast<int>(std::min(most, 65536L));
            for (int fd = 3; fd < end; ++fd) fcntl(fd, F_SETFD, FD_CLOEXEC);
        }

        // What our kernels tell by that we are gone (adrastea::endWithSupervisor()): the end of a pipe they read from.
        // The other end is only ours, and stays open for as long as we live. -1 when there is none to be had.
        int parentPipe()
        {
            static const int reading = [] {
                int ends[2];
                if (pipe(ends) != 0) return -1;
                for (int& end : ends)
                {
                    const int moved = fcntl(end, F_DUPFD_CLOEXEC, 10); // (never the number of a standard stream)
                    close(end);
                    end = moved;
                }
                return ends[1] < 0 ? -1 : ends[0];
            }();
            return reading;
        }
#endif

#ifdef __linux__
        // "Ends when its parent does" (PR_SET_PDEATHSIG) means the thread that forked it, and the ones that serve requests
        // come and go: kernels are started by one that stays.
        class SpawningThread
        {
        public:
            static void run(const std::function<void()>& start)
            {
                static SpawningThread& thread = *new SpawningThread; // (never destroyed: it has to be the last to go)
                std::packaged_task<void()> task(start);
                auto done = task.get_future();
                {
                    std::lock_guard<std::mutex> lock(thread.m_mutex);
                    thread.m_tasks.push_back(&task);
                }
                thread.m_changed.notify_one();
                done.get(); // throws what `start` threw
            }

        private:
            SpawningThread()
            {
                std::thread([this] {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    for (;;)
                    {
                        m_changed.wait(lock, [this] { return !m_tasks.empty(); });
                        std::packaged_task<void()> task = std::move(*m_tasks.front());
                        m_tasks.erase(m_tasks.begin());
                        lock.unlock();
                        task();
                        lock.lock();
                    }
                }).detach();
            }

            std::mutex m_mutex;
            std::condition_variable m_changed;
            std::vector<std::packaged_task<void()>*> m_tasks;
        };
#endif

        std::string quoteArg(const std::string& value)
        {
            // Minimal Windows-style quoting -- arguments here are always
            // filesystem paths or generated keys/ids, never user-controlled
            // shell metacharacters, so this doesn't need to be exhaustive.
            std::string quoted = "\"";
            for (char c : value)
            {
                if (c == '"')
                {
                    quoted += '\\';
                }
                quoted += c;
            }
            quoted += "\"";
            return quoted;
        }

        std::vector<std::pair<std::string, std::string>> toArgPairs(const KernelProcessOptions& options)
        {
            return {
                { "--r-home", options.rHome },
                { "--r-path", options.rPath },
                { "--r-libs", options.rLibs },
                { "--pandoc-path", options.pandocPath },
                { "--python-home", options.pythonHome },
                { "--python-path", options.pythonPath },
                { "--venv-path", options.venvPath },
                { "--stata-home", options.stataHome },
                { "--stata-edition", options.stataEdition },
                { "--registration-ip", options.registrationIp },
                { "--registration-port", options.registrationPort },
                { "--registration-id", options.registrationId },
                { "--key", options.key },
            };
        }

        // The kernel's command-line arguments (after the executable): the
        // explicit ones when given (a kernel that is not one of ours, e.g.
        // Ark), else Adrastea's own flags for the options that are set.
        std::vector<std::string> commandArguments(const KernelProcessOptions& options)
        {
            if (!options.explicitArgs.empty())
            {
                return options.explicitArgs;
            }
            std::vector<std::string> args;
            for (const auto& [flag, value] : toArgPairs(options))
            {
                if (value.empty()) continue;
                args.push_back(flag);
                args.push_back(value);
            }
            return args;
        }

#ifdef _WIN32
        // This process's environment with `extra` set on top, as a
        // CreateProcessA environment block ("NAME=value\0...\0"), or empty
        // (inherit unchanged) when there is nothing extra.
        std::vector<char> environmentBlock(const std::map<std::string, std::string>& extra)
        {
            std::vector<char> block;
            if (extra.empty()) return block;
            auto upper = [](std::string text) {
                for (auto& c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                return text;
            };
            // Windows names are case-insensitive: drop inherited ones overridden.
            std::map<std::string, std::string> byName;
            if (LPCH strings = GetEnvironmentStringsA())
            {
                for (LPCH entry = strings; *entry; entry += std::strlen(entry) + 1)
                {
                    std::string text = entry;
                    std::size_t eq = text.find('=', 1); // "=C:=C:\" entries start with '='
                    if (eq == std::string::npos) continue;
                    byName[upper(text.substr(0, eq))] = text;
                }
                FreeEnvironmentStringsA(strings);
            }
            for (const auto& [name, value] : extra)
            {
                byName[upper(name)] = name + "=" + value;
            }
            for (const auto& [key, text] : byName)
            {
                block.insert(block.end(), text.begin(), text.end());
                block.push_back('\0');
            }
            block.push_back('\0');
            return block;
        }
#endif

        // One job object shared by every kernel this supervisor process
        // ever spawns, created lazily on first use. JOB_OBJECT_LIMIT_KILL_
        // ON_JOB_CLOSE means the OS itself force-kills every process still
        // assigned to this job the moment the job's last handle closes --
        // which happens automatically when *this* process (the only thing
        // holding that handle) exits, by any means: a clean stopAll(),
        // the process.once('exit') fallback in session-manager.ts, a crash,
        // or Task Manager "End Task". That's the actual fix for a real,
        // reported bug: orphaned elara.exe processes surviving even
        // a full VS Code close. Everything upstream of this (Session.kill()
        // only closing a local WebSocket, the exit handler only killing
        // *this* process) was cooperative cleanup that depended on code
        // actually running before exit -- fragile by construction, since
        // Windows does not kill child processes when their parent dies
        // unless something explicitly arranges it. A job object is that
        // arrangement, enforced by the OS, not by any cleanup code path
        // actually executing.
        //
        // Windows-only (Job Objects): its one call site, in start()'s
        // CreateProcess branch below, is already inside an #ifdef _WIN32
        // block, but this definition wasn't -- HANDLE and friends don't
        // exist on POSIX, so the whole file failed to even compile there.
#ifdef _WIN32
        HANDLE getKernelJobObject()
        {
            static HANDLE job = []() -> HANDLE {
                HANDLE h = CreateJobObjectA(nullptr, nullptr);
                if (!h)
                {
                    return nullptr;
                }
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
                info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                if (!SetInformationJobObject(h, JobObjectExtendedLimitInformation, &info, sizeof(info)))
                {
                    CloseHandle(h);
                    return nullptr;
                }
                return h;
            }();
            return job;
        }
#endif
    }

    namespace
    {
        // Was hardcoded to "elara" until Carpo became a second real,
        // spawnable kernel type -- a Python session's own output was then
        // confusingly relayed under an "[elara]" prefix (confirmed directly
        // via a real end-to-end supervisor run). Derived from the actual
        // spawned executable's filename instead, stripping a Windows
        // ".exe" suffix so both platforms print the same bare name.
        std::string outputPumpLabel(const std::string& kernelExePath)
        {
            std::size_t slash = kernelExePath.find_last_of("/\\");
            std::string name = slash == std::string::npos ? kernelExePath : kernelExePath.substr(slash + 1);
            const std::string exeSuffix = ".exe";
            if (name.size() > exeSuffix.size() &&
                name.compare(name.size() - exeSuffix.size(), exeSuffix.size(), exeSuffix) == 0)
            {
                name.resize(name.size() - exeSuffix.size());
            }
            return name.empty() ? "kernel" : name;
        }
    }

#ifndef _WIN32
    void raiseFileLimit()
    {
        rlimit files{};
        if (getrlimit(RLIMIT_NOFILE, &files) != 0) return;
        s_filesBefore = files;
#ifdef __APPLE__
        constexpr rlim_t enough = 10240; // (OPEN_MAX: it refuses more)
#else
        constexpr rlim_t enough = 65536;
#endif
        files.rlim_cur = std::max(files.rlim_cur, files.rlim_max == RLIM_INFINITY ? enough : std::min(files.rlim_max, enough));
        setrlimit(RLIMIT_NOFILE, &files);
    }
#endif

#ifdef __linux__
    namespace
    {
        // How many more threads and processes the container (its cgroup) may have; none said: a great many.
        long long threadsLeft()
        {
            std::string line, group;
            std::ifstream groups("/proc/self/cgroup");
            while (std::getline(groups, line))
            {
                if (line.starts_with("0::")) group = line.substr(3);
            }
            const std::filesystem::path folder = "/sys/fs/cgroup" + (group == "/" ? std::string() : group);
            long long most = 0, now = 0;
            if (!(std::ifstream(folder / "pids.max") >> most) || !(std::ifstream(folder / "pids.current") >> now)) return 1'000'000;
            return most - now;
        }
    }
#endif

    void needRoom()
    {
#ifndef _WIN32
        rlimit files{};
        if (getrlimit(RLIMIT_NOFILE, &files) != 0 || files.rlim_cur == RLIM_INFINITY) return;
        const int next = dup(STDERR_FILENO); // (the lowest number that is free)
        const bool few = next < 0 ? errno == EMFILE : static_cast<rlim_t>(next) + 60 > files.rlim_cur;
        if (next >= 0) close(next);
        if (few) throw std::runtime_error("too many files are open for another session (at most " + std::to_string(files.rlim_cur) + ", see ulimit -n)");
#ifdef __linux__
        // (a kernel has a dozen threads, and its session some more here)
        if (threadsLeft() < 16) throw std::runtime_error("too many processes and threads are running for another session (the container's limit, --pids-limit)");
#endif
#endif
    }

    KernelProcess::KernelProcess(const KernelProcessOptions& options) : m_options(options)
    {
        // Absolute, because a relative kernel path would stop resolving the
        // moment the child changes into m_options.workingDirectory (POSIX
        // chdir()s before execv()).
        if (!m_options.kernelExePath.empty())
        {
            std::error_code ec;
            auto absolute = std::filesystem::absolute(m_options.kernelExePath, ec);
            if (!ec)
            {
                m_options.kernelExePath = absolute.string();
            }
        }
    }

    KernelProcess::~KernelProcess()
    {
        kill();
#ifdef _WIN32
        if (m_interruptEvent)
        {
            CloseHandle(static_cast<HANDLE>(m_interruptEvent));
            m_interruptEvent = nullptr;
        }
#endif
    }

    // Reads lines from the kernel's stdout/stderr (redirected into one pipe
    // by start()) and relays them to the supervisor's own stderr, prefixed
    // for attribution -- without this there is no visibility at all into
    // why a spawned kernel failed to reach registration (R startup errors,
    // package load failures, etc. would otherwise vanish into a pipe no one
    // reads).
    void KernelProcess::startOutputPump(void* readHandle)
    {
        m_running = true;
        std::string label = outputPumpLabel(m_options.kernelExePath);
        // The pump reads until the pipe's end of file (the kernel ended and nothing else holds its end), or,
        // once kill() clears m_running, until what is already in the pipe is read: it never blocks in a read
        // that only a child of the kernel's could end. A line is written as soon as it is complete.
        auto say = [this, label](const std::string& line) {
            std::cerr << "[" << label << "] " << line << std::endl;
            std::lock_guard<std::mutex> lock(m_pumpMutex);
            m_lastOutput += line.substr(0, kLastOutput) + "\n";
            if (m_lastOutput.size() > 2 * kLastOutput) m_lastOutput.erase(0, m_lastOutput.find('\n', m_lastOutput.size() - kLastOutput) + 1);
        };
        auto relay = [say](std::string& carry) {
            std::size_t pos;
            while ((pos = carry.find('\n')) != std::string::npos)
            {
                say(carry.substr(0, pos));
                carry.erase(0, pos + 1);
            }
        };
        auto ended = [this]() {
            std::lock_guard<std::mutex> lock(m_pumpMutex);
            m_pumpExited = true;
            m_pumpEnded.notify_all();
        };
        {
            std::lock_guard<std::mutex> lock(m_pumpMutex);
            m_pumpExited = false;
            m_lastOutput.clear();
        }
#ifdef _WIN32
        HANDLE handle = static_cast<HANDLE>(readHandle);
        m_outputThread = std::thread([this, handle, say, relay, ended]() {
            char buffer[4096];
            std::string carry;
            for (;;)
            {
                DWORD available = 0;
                if (!PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr)) break; // end of file
                if (available > 0)
                {
                    DWORD bytesRead = 0;
                    if (!ReadFile(handle, buffer, sizeof(buffer), &bytesRead, nullptr) || bytesRead == 0) break;
                    carry.append(buffer, bytesRead);
                    relay(carry);
                    continue;
                }
                if (!m_running) break;
                Sleep(10);
            }
            if (!carry.empty()) say(carry);
            CloseHandle(handle);
            ended();
        });
#else
        int fd = static_cast<int>(reinterpret_cast<intptr_t>(readHandle));
        m_outputThread = std::thread([this, fd, say, relay, ended]() {
            char buffer[4096];
            std::string carry;
            for (;;)
            {
                pollfd item{ fd, POLLIN, 0 };
                int ready = poll(&item, 1, m_running ? 250 : 0);
                if (ready > 0)
                {
                    ssize_t bytesRead = read(fd, buffer, sizeof(buffer));
                    if (bytesRead <= 0) break; // end of file, or an error
                    carry.append(buffer, static_cast<std::size_t>(bytesRead));
                    relay(carry);
                    continue;
                }
                if (ready < 0 && errno != EINTR) break;
                if (!m_running) break;
            }
            if (!carry.empty()) say(carry);
            close(fd);
            ended();
        });
#endif
    }

    std::string KernelProcess::lastOutput()
    {
        std::unique_lock<std::mutex> lock(m_pumpMutex);
        m_pumpEnded.wait_for(lock, std::chrono::milliseconds(500), [this] { return m_pumpExited; });
        std::string text = m_lastOutput;
        while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) text.pop_back();
        return text;
    }

    // The last of the kernel's output is relayed, not dropped: the pump is given a moment to reach the pipe's end
    // of file (the kernel's end closed with it), and told to stop only if that does not come -- a child of the
    // kernel's that inherited the pipe (R's system(), say) keeps it open for as long as it lives.
    void KernelProcess::endOutputPump()
    {
        if (!m_outputThread.joinable()) return;
        {
            std::unique_lock<std::mutex> lock(m_pumpMutex);
            m_pumpEnded.wait_for(lock, std::chrono::seconds(1), [this] { return m_pumpExited; });
        }
        m_running = false;
        m_outputThread.join();
    }

#ifdef _WIN32
    void KernelProcess::start()
    {
        validateWorkingDirectory(m_options.workingDirectory);
        std::ostringstream cmd;
        cmd << quoteArg(m_options.kernelExePath);
        for (const auto& arg : commandArguments(m_options))
        {
            cmd << " " << quoteArg(arg);
        }
        std::string commandLine = cmd.str();

        // A kernel interrupted by signal waits on an event it inherits, named
        // in JPY_INTERRUPT_EVENT (jupyter_client's win_interrupt.py): an
        // auto-reset one, so a set interrupts once.
        std::map<std::string, std::string> extraEnv = m_options.extraEnv;
        if (m_options.interruptBySignal && !m_interruptEvent)
        {
            SECURITY_ATTRIBUTES eventAttrs{};
            eventAttrs.nLength = sizeof(eventAttrs);
            eventAttrs.bInheritHandle = TRUE;
            m_interruptEvent = CreateEventA(&eventAttrs, FALSE, FALSE, nullptr);
        }
        if (m_interruptEvent)
        {
            extraEnv["JPY_INTERRUPT_EVENT"] = std::to_string(reinterpret_cast<std::uintptr_t>(m_interruptEvent));
        }
        std::vector<char> environment = environmentBlock(extraEnv);

        SECURITY_ATTRIBUTES pipeAttrs{};
        pipeAttrs.nLength = sizeof(pipeAttrs);
        pipeAttrs.bInheritHandle = TRUE;

        HANDLE readHandle = nullptr;
        HANDLE writeHandle = nullptr;
        if (!CreatePipe(&readHandle, &writeHandle, &pipeAttrs, 0))
        {
            throw std::runtime_error("Failed to create output pipe for elara process");
        }
        // The write end must not be inherited by the *supervisor* itself
        // (only by the child, via STARTUPINFOA below) -- otherwise the pipe
        // never sees EOF after the child exits, since the supervisor would
        // still be holding its own copy of the write handle open.
        SetHandleInformation(readHandle, HANDLE_FLAG_INHERIT, 0);

        // Plain bInheritHandles=TRUE doesn't just hand the child hStdOutput/
        // hStdError -- it inherits *every* currently-inheritable handle in
        // this process (any other open pipe end, ZMQ-internal handles,
        // etc). If the child ends up with an extra copy of writeHandle (or
        // anything else backing this pipe) through that side door, this
        // process's ReadFile() in startOutputPump() never sees EOF even
        // after the child exits, since some handle to the write end is
        // still open somewhere -- found via test/session_registry_test.cpp
        // as an intermittent post-test hang with the kernel process already
        // gone. PROC_THREAD_ATTRIBUTE_HANDLE_LIST restricts inheritance to
        // exactly the one handle the child actually needs.
        SIZE_T attrListSize = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attrListSize);
        std::vector<char> attrListBuffer(attrListSize);
        auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrListBuffer.data());
        if (!InitializeProcThreadAttributeList(attrList, 1, 0, &attrListSize))
        {
            CloseHandle(writeHandle);
            CloseHandle(readHandle);
            throw std::runtime_error("Failed to initialize process attribute list for elara process");
        }
        std::vector<HANDLE> inheritList{ writeHandle };
        if (m_interruptEvent)
        {
            inheritList.push_back(static_cast<HANDLE>(m_interruptEvent));
        }
        if (!UpdateProcThreadAttribute(
                attrList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                inheritList.data(), inheritList.size() * sizeof(HANDLE), nullptr, nullptr))
        {
            DeleteProcThreadAttributeList(attrList);
            CloseHandle(writeHandle);
            CloseHandle(readHandle);
            throw std::runtime_error("Failed to set inherited handle list for elara process");
        }

        STARTUPINFOEXA startupInfo{};
        startupInfo.StartupInfo.cb = sizeof(startupInfo);
        startupInfo.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startupInfo.StartupInfo.hStdOutput = writeHandle;
        startupInfo.StartupInfo.hStdError = writeHandle;
        startupInfo.StartupInfo.hStdInput = nullptr;
        startupInfo.lpAttributeList = attrList;
        PROCESS_INFORMATION processInfo{};

        // CREATE_NO_WINDOW: the supervisor itself may be spawned headlessly
        // (e.g. from VS Code's Shared Process, same reasoning that led
        // session-manager.ts to avoid inheriting stdio for the addon-based
        // child) -- kernel processes should never pop a console window.
        // bInheritHandles=TRUE is still required for the handle list above
        // to take effect; EXTENDED_STARTUPINFO_PRESENT is what makes
        // CreateProcess honor lpAttributeList at all.
        BOOL ok = CreateProcessA(
            nullptr,
            commandLine.data(),
            nullptr,
            nullptr,
            TRUE,
            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
            environment.empty() ? nullptr : environment.data(),
            m_options.workingDirectory.empty() ? nullptr : m_options.workingDirectory.c_str(),
            &startupInfo.StartupInfo,
            &processInfo);

        DeleteProcThreadAttributeList(attrList);

        // This process's copy of the write end must be closed regardless of
        // outcome -- on success the child owns the handle it inherited; on
        // failure there's nothing to write to it for.
        CloseHandle(writeHandle);

        if (!ok)
        {
            CloseHandle(readHandle);
            throw std::runtime_error("Failed to spawn elara process (CreateProcess failed)");
        }

        m_processHandle = processInfo.hProcess;
        m_processId = processInfo.dwProcessId;
        CloseHandle(processInfo.hThread);

        // Best-effort: if this fails (e.g. a pre-Windows-8 host with no
        // nested-job support, vanishingly unlikely on any real target here),
        // the kernel still runs fine standalone -- it just loses the
        // guaranteed-cleanup-on-supervisor-death property, no worse than
        // before this existed.
        if (HANDLE job = getKernelJobObject())
        {
            AssignProcessToJobObject(job, static_cast<HANDLE>(m_processHandle));
        }
        // A job of its own inside that one. It lasts for as long as a process is in it: the handle is not kept.
        if (m_options.memoryLimitBytes > 0)
        {
            HANDLE limited = CreateJobObjectA(nullptr, nullptr);
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
            info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_JOB_MEMORY;
            info.JobMemoryLimit = static_cast<SIZE_T>(m_options.memoryLimitBytes);
            const bool set = limited && SetInformationJobObject(limited, JobObjectExtendedLimitInformation, &info, sizeof(info)) &&
                             AssignProcessToJobObject(limited, static_cast<HANDLE>(m_processHandle));
            if (limited) CloseHandle(limited);
            if (!set)
            {
                startOutputPump(readHandle);
                kill();
                throw std::runtime_error("the kernel's memory could not be limited");
            }
        }

        startOutputPump(readHandle);
    }

    bool KernelProcess::isAlive() const
    {
        if (!m_processHandle)
        {
            return false;
        }
        DWORD exitCode = 0;
        if (!GetExitCodeProcess(static_cast<HANDLE>(m_processHandle), &exitCode))
        {
            return false;
        }
        return exitCode == STILL_ACTIVE;
    }

    bool KernelProcess::interrupt()
    {
        return m_interruptEvent && isAlive() && SetEvent(static_cast<HANDLE>(m_interruptEvent));
    }

    void KernelProcess::terminate()
    {
        if (m_processHandle) TerminateProcess(static_cast<HANDLE>(m_processHandle), 1);
    }

    void KernelProcess::kill()
    {
        if (m_processHandle)
        {
            TerminateProcess(static_cast<HANDLE>(m_processHandle), 1);
            CloseHandle(static_cast<HANDLE>(m_processHandle));
            m_processHandle = nullptr;
        }
        endOutputPump();
    }

    std::string KernelProcess::describeStatus() const
    {
        if (!m_processHandle)
        {
            return "process was never started or has already been cleaned up";
        }
        DWORD exitCode = 0;
        if (!GetExitCodeProcess(static_cast<HANDLE>(m_processHandle), &exitCode))
        {
            return "unable to query process exit code (GetExitCodeProcess failed)";
        }
        if (exitCode == STILL_ACTIVE)
        {
            return "process is still running -- likely hung or blocked rather than crashed";
        }

        std::ostringstream oss;
        oss << "process exited with code 0x" << std::hex << exitCode;
        switch (exitCode)
        {
        case 0xC0000005:
            oss << " (STATUS_ACCESS_VIOLATION -- a native crash, e.g. in a compiled R package)";
            break;
        case 0xC00000FD:
            oss << " (STATUS_STACK_OVERFLOW)";
            break;
        case 0xC0000409:
            oss << " (STATUS_STACK_BUFFER_OVERRUN)";
            break;
        case 0xC0000135:
            oss << " (STATUS_DLL_NOT_FOUND -- a required DLL is missing)";
            break;
        case 0xC000007B:
            oss << " (STATUS_INVALID_IMAGE_FORMAT -- likely a 32/64-bit or ABI mismatch in a loaded DLL)";
            break;
        case 0xC0000142:
            oss << " (STATUS_DLL_INIT_FAILED)";
            break;
        default:
            break;
        }
        return oss.str();
    }

    std::int64_t KernelProcess::pid() const
    {
        return static_cast<std::int64_t>(m_processId);
    }

    std::optional<std::uint64_t> KernelProcess::memoryUsageBytes() const
    {
        if (!m_processHandle)
        {
            return std::nullopt;
        }
        PROCESS_MEMORY_COUNTERS counters{};
        counters.cb = sizeof(counters);
        if (!K32GetProcessMemoryInfo(static_cast<HANDLE>(m_processHandle), &counters, sizeof(counters)))
        {
            return std::nullopt;
        }
        // WorkingSetSize (not PrivateUsage/PagefileUsage): the same "how
        // much physical memory is this process actually using right now"
        // number Task Manager's default "Memory" column shows.
        return static_cast<std::uint64_t>(counters.WorkingSetSize);
    }
#else
    void KernelProcess::start()
    {
        validateWorkingDirectory(m_options.workingDirectory);
#ifdef __linux__
        SpawningThread::run([this] { spawn(); });
#else
        spawn();
#endif
    }

    void KernelProcess::spawn()
    {
#ifdef __linux__
        const pid_t supervisor = getpid();
#endif
        std::vector<std::string> argStorage = { m_options.kernelExePath };
        for (const auto& arg : commandArguments(m_options))
        {
            argStorage.push_back(arg);
        }

        std::vector<char*> argv;
        argv.reserve(argStorage.size() + 1);
        for (auto& arg : argStorage)
        {
            argv.push_back(arg.data());
        }
        argv.push_back(nullptr);

        int pipeFds[2];
        if (pipe(pipeFds) != 0)
        {
            throw std::runtime_error("Failed to create output pipe for elara process");
        }

        // The "self-pipe trick": fork() succeeding only means the OS made a
        // new process, not that it's actually running this executable --
        // execv() itself runs in the child, and if it fails there (e.g. a
        // nonexistent path), that failure previously vanished into a
        // process that just exits with code 127 moments later, with no way
        // for the parent to distinguish that synchronously from "started
        // fine and exited almost immediately for some other reason" (unlike
        // the Windows branch above, where CreateProcess's own return value
        // reports this directly). FD_CLOEXEC on the write end means a
        // successful execv() closes it automatically; the parent's
        // blocking read() then returns 0 (EOF, nothing was ever written).
        // If execv() fails instead, it returns, and the child writes errno
        // before exiting -- the parent's read() then returns that errno.
        int execStatusFds[2];
        if (pipe(execStatusFds) != 0)
        {
            close(pipeFds[0]);
            close(pipeFds[1]);
            throw std::runtime_error("Failed to create exec-status pipe for elara process");
        }
        fcntl(execStatusFds[1], F_SETFD, FD_CLOEXEC);

        // Only our own kernels know of the pipe. Others may know Jupyter's way (ipykernel does): they look now and then
        // whether the process with this id is still their parent.
        const bool own = m_options.explicitArgs.empty();
        const int untilWeEnd = own ? parentPipe() : -1;
        const std::string pipeNumber = std::to_string(untilWeEnd);
        const std::string ourPid = std::to_string(getpid());

        pid_t pid = fork();
        if (pid < 0)
        {
            close(pipeFds[0]);
            close(pipeFds[1]);
            close(execStatusFds[0]);
            close(execStatusFds[1]);
            throw std::runtime_error("Failed to fork elara process");
        }
        if (pid == 0)
        {
            // Away from our terminal and our process group: code that asks the terminal for a password would stop us
            // too (a background job's SIGTTOU goes to the whole group), and one that signals its group end us.
            setsid();
#ifdef __linux__
            // Ends with us, however we end, as the job object sees to on Windows. (We may have ended already.)
            prctl(PR_SET_PDEATHSIG, SIGKILL);
            if (getppid() != supervisor) _exit(127);
            // When there is no memory left, the system ends the process this makes the likeliest: a kernel (the
            // largest), not the server with everyone's sessions.
            if (const int score = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC); score >= 0)
            {
                const ssize_t ignored = write(score, "500", 3); // (refused when it is higher already)
                (void)ignored;
                close(score);
            }
#endif
            closeOnExec();
            if (untilWeEnd >= 0)
            {
                fcntl(untilWeEnd, F_SETFD, 0);
                setenv(adrastea::kParentPipe, pipeNumber.c_str(), 1);
            }
            if (!own) setenv("JPY_PARENT_PID", ourPid.c_str(), 1);
            if (s_filesBefore.rlim_cur > 0) setrlimit(RLIMIT_NOFILE, &s_filesBefore);
            // Nobody types into a kernel's standard input; the programs that users' code starts would read ours.
            if (const int nothing = open("/dev/null", O_RDONLY); nothing > STDIN_FILENO)
            {
                dup2(nothing, STDIN_FILENO);
                close(nothing);
            }
            dup2(pipeFds[1], STDOUT_FILENO);
            dup2(pipeFds[1], STDERR_FILENO);

            // Real, reproduced CI failure this fixes: elara dlopen()s
            // libR.so by its full path directly (r_dynlib.cpp), which needs
            // no LD_LIBRARY_PATH entry for that one call -- but R's own base
            // packages (utils.so, methods.so, ...) are themselves shared
            // objects with libR.so as a plain, unqualified NEEDED entry,
            // loaded later via R's own dyn.load(). Resolving that bare name
            // needs LD_LIBRARY_PATH/DYLD_LIBRARY_PATH to find it, and that
            // has to be set here, in the child, before exec() -- NOT inside
            // elara's own main() (a first attempt at that lived in
            // elara::Server::setupEnvironment(), engine.cpp, and didn't
            // work): the dynamic linker builds its search path once, at
            // process startup, before main() runs, so a setenv() from
            // within an already-running process has no effect on it.
            // Setting it here, between fork() and exec(), means the *new*
            // process image's own linker startup sees it from the start.
            // Without this, every one of R's own base packages fails to
            // load, R limps on with none of its default packages (utils/
            // methods/stats/...), and hera's own .Call()s into those
            // missing packages then fail or (confirmed: a real segfault on
            // macOS, from an unrelated bug this also happened to mask)
            // crash outright instead of failing cleanly.
            // Python (carpo) sessions are exposed to the exact same class of
            // bug, pre-emptively: py_dynlib.cpp dlopen()s libpythonX.Y.so by
            // its full path directly too, but Python's own C-extension
            // modules (including several of the standard library's own --
            // _socket, _ssl, _json, ... -- not just third-party ones) are
            // themselves shared objects with libpythonX.Y.so as a plain,
            // unqualified NEEDED entry, loaded later via Python's own import
            // machinery. Not yet confirmed to fail the same way R's base
            // packages did (this hasn't been exercised on Linux/macOS CI as
            // of this fix), but the mechanism is identical enough, and the
            // cost of being wrong (found the hard way, again, on some future
            // CI run or user's machine) high enough, to apply the same fix
            // proactively rather than wait for a second reproduction.
            std::vector<std::string> libDirs;
            if (!m_options.rHome.empty())
            {
                libDirs.push_back(m_options.rHome + "/lib");
            }
            if (!m_options.pythonHome.empty())
            {
                libDirs.push_back(m_options.pythonHome + "/lib");
            }

            if (!libDirs.empty())
            {
                std::string combined;
                for (const auto& dir : libDirs)
                {
                    if (!combined.empty()) combined += ":";
                    combined += dir;
                }

#ifdef __APPLE__
                const char* ldPathVar = "DYLD_LIBRARY_PATH";
#else
                const char* ldPathVar = "LD_LIBRARY_PATH";
#endif
                const char* existingLdPath = getenv(ldPathVar);
                std::string newLdPath = existingLdPath && *existingLdPath
                    ? combined + ":" + existingLdPath
                    : combined;
                setenv(ldPathVar, newLdPath.c_str(), 1);
            }

            if (!m_options.workingDirectory.empty() && chdir(m_options.workingDirectory.c_str()) != 0)
            {
                // Reported through the same exec-status pipe as an execv
                // failure (the parent already checked the directory exists,
                // so this is e.g. a permissions problem).
                int chdirErrno = errno;
                ssize_t ignored = write(execStatusFds[1], &chdirErrno, sizeof(chdirErrno));
                (void)ignored;
                _exit(127);
            }

#ifndef __APPLE__ // (which has no such limit, and refuses this one)
            if (m_options.memoryLimitBytes > 0)
            {
                // Its heap and what it maps for itself (Linux 4.7 and newer).
                rlimit limit{};
                limit.rlim_cur = limit.rlim_max = static_cast<rlim_t>(m_options.memoryLimitBytes);
                if (setrlimit(RLIMIT_DATA, &limit) != 0)
                {
                    int limitErrno = errno;
                    ssize_t ignored = write(execStatusFds[1], &limitErrno, sizeof(limitErrno));
                    (void)ignored;
                    _exit(127);
                }
            }
#endif
            for (const auto& [name, value] : m_options.extraEnv)
            {
                setenv(name.c_str(), value.c_str(), 1);
            }
            execv(m_options.kernelExePath.c_str(), argv.data());
            int execErrno = errno;
            // Best-effort: if this write is ever short/interrupted, the
            // parent's read() below still detects *some* failure (it gets
            // 0 < n < sizeof(int) bytes, still != 0), just possibly without
            // a decodable errno -- still strictly better than reporting
            // success.
            const ssize_t ignored = write(execStatusFds[1], &execErrno, sizeof(execErrno));
            (void)ignored;
            _exit(127);
        }

        close(pipeFds[1]);
        close(execStatusFds[1]);

        int execErrno = 0;
        ssize_t bytesRead = read(execStatusFds[0], &execErrno, sizeof(execErrno));
        close(execStatusFds[0]);
        if (bytesRead > 0)
        {
            close(pipeFds[0]);
            waitpid(pid, nullptr, 0); // reap the child so it doesn't linger as a zombie
            throw std::runtime_error("Failed to spawn elara process (execv failed: " + std::string(std::strerror(execErrno)) + ")");
        }

        m_processId = pid;
        m_stdoutFd = pipeFds[0];
        startOutputPump(reinterpret_cast<void*>(static_cast<intptr_t>(m_stdoutFd)));
    }

    pid_t KernelProcess::waitpidCached(int options) const
    {
        std::lock_guard<std::mutex> lock(m_reapMutex);
        if (m_reaped)
        {
            return m_processId;
        }
        int status = 0;
        pid_t result = waitpid(m_processId, &status, options);
        if (result == m_processId)
        {
            m_reaped = true;
            m_exitStatus = status;
        }
        return result;
    }

    bool KernelProcess::isAlive() const
    {
        if (m_processId <= 0)
        {
            return false;
        }
        return waitpidCached(WNOHANG) == 0;
    }

    bool KernelProcess::signalIfAlive(int signal)
    {
        std::lock_guard<std::mutex> lock(m_reapMutex);
        return m_processId > 0 && !m_reaped && ::kill(m_processId, signal) == 0;
    }

    bool KernelProcess::interrupt()
    {
        return m_options.interruptBySignal && isAlive() && signalIfAlive(SIGINT);
    }

    void KernelProcess::terminate()
    {
        signalIfAlive(SIGKILL);
    }

    void KernelProcess::kill()
    {
        if (m_processId > 0)
        {
            if (signalIfAlive(SIGKILL)) waitpidCached(0);
            m_processId = -1;
        }
        endOutputPump();
    }

    std::string KernelProcess::describeStatus() const
    {
        if (m_processId <= 0)
        {
            return "process was never started or has already been cleaned up";
        }
        pid_t result = waitpidCached(WNOHANG); // (not WUNTRACED: a kernel that is only suspended has not ended)
        if (result == 0)
        {
            return "process is still running -- likely hung or blocked rather than crashed";
        }
        if (result < 0)
        {
            return "unable to query process status (waitpid failed)";
        }
        int status = m_exitStatus;
        std::ostringstream oss;
        if (WIFEXITED(status))
        {
            oss << "process exited with code " << WEXITSTATUS(status);
        }
        else if (WIFSIGNALED(status))
        {
            oss << "process terminated by signal " << WTERMSIG(status);
            if (WTERMSIG(status) == SIGSEGV)
            {
                oss << " (SIGSEGV -- a native crash, e.g. in a compiled R package)";
            }
            else if (WTERMSIG(status) == SIGABRT)
            {
                oss << " (SIGABRT)";
            }
            else if (WTERMSIG(status) == SIGKILL)
            {
                oss << " (SIGKILL -- often by the system, when memory ran out)";
            }
        }
        else
        {
            oss << "process status unknown (raw status " << status << ")";
        }
        return oss.str();
    }

    std::int64_t KernelProcess::pid() const
    {
        return static_cast<std::int64_t>(m_processId > 0 ? m_processId : 0);
    }

    std::optional<std::uint64_t> KernelProcess::memoryUsageBytes() const
    {
        if (m_processId <= 0)
        {
            return std::nullopt;
        }
        // /proc/<pid>/status's VmRSS -- Linux only; on macOS this path
        // simply doesn't exist (no /proc filesystem), so the ifstream below
        // fails to open and this naturally, honestly returns nullopt there
        // too, without needing a separate macOS-specific implementation
        // (Mach task_info/libproc) this codebase has no way to verify
        // without a real Mac to test against.
        std::ifstream status("/proc/" + std::to_string(m_processId) + "/status");
        if (!status.is_open())
        {
            return std::nullopt;
        }
        std::string line;
        while (std::getline(status, line))
        {
            if (line.compare(0, 6, "VmRSS:") != 0) continue;
            std::size_t pos = 6;
            while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) ++pos;
            std::size_t end = pos;
            while (end < line.size() && std::isdigit(static_cast<unsigned char>(line[end]))) ++end;
            if (end == pos) return std::nullopt;
            // VmRSS is reported in kB.
            return static_cast<std::uint64_t>(std::stoull(line.substr(pos, end - pos))) * 1024;
        }
        return std::nullopt;
    }
#endif
}
