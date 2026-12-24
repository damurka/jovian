#include "program.hpp"

#include <algorithm>
#include <mutex>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace themisto
{
    namespace fs = std::filesystem;

    namespace
    {
        using Clock = std::chrono::steady_clock;

        bool stopWanted(const ProgramOptions& options) { return options.cancelled && options.cancelled(); }

#ifdef _WIN32
        // The text in the system's own encoding, as a path has it.
        std::wstring wide(const std::string& text) { return fs::path(text).wstring(); }

        // An argument as a program's own parsing of the command line reads it back.
        std::wstring quoted(const std::wstring& argument)
        {
            if (!argument.empty() && argument.find_first_of(L" \t\r\n\"") == std::wstring::npos) return argument;
            std::wstring result = L"\"";
            std::size_t backslashes = 0;
            for (wchar_t c : argument)
            {
                if (c == L'\\')
                {
                    ++backslashes;
                    continue;
                }
                result.append(c == L'"' ? 2 * backslashes + 1 : backslashes, L'\\');
                backslashes = 0;
                result += c;
            }
            return result.append(2 * backslashes, L'\\') + L"\"";
        }

        // This process's environment with `added` in it, as CreateProcess takes it.
        std::wstring environmentWith(const std::map<std::string, std::string>& added)
        {
            std::wstring block;
            auto replaced = [&](const std::wstring& entry) {
                return std::any_of(added.begin(), added.end(), [&](const auto& pair) {
                    const std::wstring name = wide(pair.first) + L"=";
                    return _wcsnicmp(entry.c_str(), name.c_str(), name.size()) == 0;
                });
            };
            wchar_t* const environment = GetEnvironmentStringsW();
            for (const wchar_t* entry = environment; entry && *entry; entry += wcslen(entry) + 1)
            {
                if (!replaced(entry)) (block += entry) += L'\0';
            }
            if (environment) FreeEnvironmentStringsW(environment);
            for (const auto& [name, value] : added) (block += wide(name) + L"=" + wide(value)) += L'\0';
            return block + L'\0';
        }
#endif
    }

#ifdef _WIN32
    ProgramResult runProgram(const fs::path& executable, const std::vector<std::string>& args, const ProgramOptions& options)
    {
        ProgramResult result;
        std::wstring command = quoted(executable.wstring());
        for (const std::string& arg : args) command += L" " + quoted(wide(arg));
        std::wstring environment = options.env.empty() ? std::wstring() : environmentWith(options.env);

        SECURITY_ATTRIBUTES inheritable{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
        HANDLE readEnd = nullptr, writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &inheritable, 1 << 16)) return result;
        SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
        HANDLE nothing = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable, OPEN_EXISTING, 0, nullptr);

        // Only these two handles, not whatever else this process has open for a kernel it is starting.
        HANDLE handles[] = { writeEnd, nothing };
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::string attributes(size, '\0');
        STARTUPINFOEXW startup{};
        startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size);
        UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr);
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = nothing;
        startup.StartupInfo.hStdOutput = writeEnd;
        startup.StartupInfo.hStdError = options.withErrors ? writeEnd : nothing;

        PROCESS_INFORMATION process{};
        result.started = CreateProcessW(executable.wstring().c_str(), command.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
                                        environment.empty() ? nullptr : environment.data(), nullptr, &startup.StartupInfo, &process);
        DeleteProcThreadAttributeList(startup.lpAttributeList);
        CloseHandle(writeEnd);
        CloseHandle(nothing);
        if (result.started)
        {
            auto drain = [&] {
                char buffer[4096];
                DWORD waiting = 0, got = 0;
                while (PeekNamedPipe(readEnd, nullptr, 0, nullptr, &waiting, nullptr) && waiting > 0 &&
                       ReadFile(readEnd, buffer, sizeof(buffer), &got, nullptr))
                {
                    if (options.onOutput) options.onOutput(std::string(buffer, got));
                }
            };
            const auto deadline = Clock::now() + options.timeout;
            bool stopped = false;
            while (!stopped && WaitForSingleObject(process.hProcess, 10) == WAIT_TIMEOUT)
            {
                drain();
                result.timedOut = Clock::now() >= deadline;
                stopped = result.timedOut || stopWanted(options);
            }
            if (stopped)
            {
                TerminateProcess(process.hProcess, 1);
                WaitForSingleObject(process.hProcess, 1000);
            }
            drain();
            DWORD code = 1;
            if (!stopped && GetExitCodeProcess(process.hProcess, &code)) result.code = static_cast<int>(code);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
        CloseHandle(readEnd);
        return result;
    }
#else
    ProgramResult runProgram(const fs::path& executable, const std::vector<std::string>& args, const ProgramOptions& options)
    {
        ProgramResult result;
        // One at a time up to the start: a program another thread started in between would inherit the pipe, and
        // this one's output would seem not to end until that one did.
        static std::mutex starting;
        std::unique_lock<std::mutex> lock(starting);
        int ends[2];
        if (pipe(ends) != 0) return result;
        fcntl(ends[0], F_SETFD, FD_CLOEXEC);
        fcntl(ends[1], F_SETFD, FD_CLOEXEC);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, ends[1], 1);
        if (options.withErrors) posix_spawn_file_actions_adddup2(&actions, ends[1], 2);
        else posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);

        // None of our sockets, as for kernels (kernel_process.cpp): an install can take minutes.
        const posix_spawnattr_t* how = nullptr;
#if defined(__APPLE__)
        posix_spawnattr_t attributes;
        posix_spawnattr_init(&attributes);
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);
        how = &attributes;
#elif defined(__GLIBC__)
#if __GLIBC_PREREQ(2, 34)
        posix_spawn_file_actions_addclosefrom_np(&actions, 3);
#endif
#endif

        const std::string path = executable.string();
        std::vector<char*> argv = { const_cast<char*>(path.c_str()) };
        for (const std::string& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
        argv.push_back(nullptr);

        std::vector<std::string> added;
        for (const auto& [name, value] : options.env) added.push_back(name + "=" + value);
        std::vector<char*> envp;
        for (char** entry = environ; *entry; ++entry)
        {
            const std::string text = *entry;
            if (!options.env.contains(text.substr(0, text.find('=')))) envp.push_back(*entry);
        }
        for (std::string& entry : added) envp.push_back(entry.data());
        envp.push_back(nullptr);

        pid_t pid = 0;
        result.started = posix_spawn(&pid, path.c_str(), &actions, how, argv.data(), envp.data()) == 0;
        posix_spawn_file_actions_destroy(&actions);
#ifdef __APPLE__
        posix_spawnattr_destroy(&attributes);
#endif
        close(ends[1]);
        lock.unlock();

        if (result.started)
        {
            const auto deadline = Clock::now() + options.timeout;
            bool ended = false, stopped = false;
            while (!ended && !stopped)
            {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
                result.timedOut = left <= 0;
                stopped = result.timedOut || stopWanted(options);
                pollfd waiting{ ends[0], POLLIN, 0 };
                if (stopped || poll(&waiting, 1, static_cast<int>(std::min<long long>(left, 100))) <= 0) continue;
                char buffer[4096];
                const ssize_t got = read(ends[0], buffer, sizeof(buffer));
                if (got <= 0) ended = true;
                else if (options.onOutput) options.onOutput(std::string(buffer, static_cast<std::size_t>(got)));
            }
            if (stopped) kill(pid, SIGKILL);
            int status = -1;
            waitpid(pid, &status, 0);
            if (!stopped && WIFEXITED(status)) result.code = WEXITSTATUS(status);
        }
        close(ends[0]);
        return result;
    }
#endif
}
