// The real computer, for runtimes.hpp: its files, programs and registry.
#include "runtimes.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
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

#include "kernelspecs.hpp"

namespace themisto
{
    namespace fs = std::filesystem;

    namespace
    {
        using Clock = std::chrono::steady_clock;
        constexpr std::chrono::seconds kProgramTimeout{ 10 };

#ifdef _WIN32
        // An argument as a program's own parsing of the command line reads it back.
        std::string quoted(const std::string& argument)
        {
            std::string result = "\"";
            std::size_t backslashes = 0;
            for (char c : argument)
            {
                if (c == '\\')
                {
                    ++backslashes;
                    continue;
                }
                result.append(c == '"' ? 2 * backslashes + 1 : backslashes, '\\');
                backslashes = 0;
                result += c;
            }
            return result.append(2 * backslashes, '\\') + "\"";
        }

        // What `executable` prints when it ends well, else nothing.
        std::string outputOf(const fs::path& executable, const std::vector<std::string>& args)
        {
            std::string command = quoted(executable.string());
            for (const std::string& arg : args) command += " " + quoted(arg);

            SECURITY_ATTRIBUTES inheritable{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
            HANDLE readEnd = nullptr, writeEnd = nullptr;
            if (!CreatePipe(&readEnd, &writeEnd, &inheritable, 1 << 16)) return "";
            SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
            HANDLE nothing = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable, OPEN_EXISTING, 0, nullptr);

            // Only these two handles, not whatever else this process has open for a kernel it is starting.
            HANDLE handles[] = { writeEnd, nothing };
            SIZE_T size = 0;
            InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
            std::string attributes(size, '\0');
            STARTUPINFOEXA startup{};
            startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
            InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size);
            UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr);
            startup.StartupInfo.cb = sizeof(startup);
            startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
            startup.StartupInfo.hStdInput = nothing;
            startup.StartupInfo.hStdOutput = writeEnd;
            startup.StartupInfo.hStdError = nothing;

            PROCESS_INFORMATION process{};
            const BOOL started = CreateProcessA(executable.string().c_str(), command.data(), nullptr, nullptr, TRUE,
                                                CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo, &process);
            DeleteProcThreadAttributeList(startup.lpAttributeList);
            CloseHandle(writeEnd);
            CloseHandle(nothing);
            std::string output;
            DWORD code = 1;
            if (started)
            {
                auto drain = [&] {
                    char buffer[4096];
                    DWORD waiting = 0, got = 0;
                    while (PeekNamedPipe(readEnd, nullptr, 0, nullptr, &waiting, nullptr) && waiting > 0 &&
                           ReadFile(readEnd, buffer, sizeof(buffer), &got, nullptr))
                    {
                        output.append(buffer, got);
                    }
                };
                const auto deadline = Clock::now() + kProgramTimeout;
                while (WaitForSingleObject(process.hProcess, 10) == WAIT_TIMEOUT)
                {
                    drain();
                    if (Clock::now() < deadline) continue;
                    TerminateProcess(process.hProcess, 1);
                    WaitForSingleObject(process.hProcess, 1000);
                    break;
                }
                drain();
                GetExitCodeProcess(process.hProcess, &code);
                CloseHandle(process.hThread);
                CloseHandle(process.hProcess);
            }
            CloseHandle(readEnd);
            return code == 0 ? output : "";
        }

        HKEY hiveNamed(const std::string& hive) { return hive == "HKLM" ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER; }

        std::vector<std::string> registryKeys(const std::string& hive, const std::string& key)
        {
            std::vector<std::string> names;
            HKEY opened = nullptr;
            if (RegOpenKeyExA(hiveNamed(hive), key.c_str(), 0, KEY_READ, &opened) != ERROR_SUCCESS) return names;
            for (DWORD index = 0;; ++index)
            {
                char name[1024];
                DWORD size = sizeof(name);
                if (RegEnumKeyExA(opened, index, name, &size, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
                names.emplace_back(name, size);
            }
            RegCloseKey(opened);
            return names;
        }

        std::string registryValue(const std::string& hive, const std::string& key, const std::string& value)
        {
            char text[4096] = {};
            DWORD size = sizeof(text);
            const auto result = RegGetValueA(hiveNamed(hive), key.c_str(), value.c_str(), RRF_RT_REG_SZ, nullptr, text, &size);
            return result == ERROR_SUCCESS ? text : "";
        }
#else
        std::string outputOf(const fs::path& executable, const std::vector<std::string>& args)
        {
            // One at a time up to here: a program another thread started in between would inherit the pipe, and
            // this one's output would seem not to end until that one did.
            static std::mutex starting;
            std::unique_lock<std::mutex> lock(starting);
            int ends[2];
            if (pipe(ends) != 0) return "";
            fcntl(ends[0], F_SETFD, FD_CLOEXEC);
            fcntl(ends[1], F_SETFD, FD_CLOEXEC);
            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init(&actions);
            posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
            posix_spawn_file_actions_adddup2(&actions, ends[1], 1);
            posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);

            const std::string path = executable.string();
            std::vector<char*> argv = { const_cast<char*>(path.c_str()) };
            for (const std::string& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
            argv.push_back(nullptr);
            pid_t pid = 0;
            const bool started = posix_spawn(&pid, path.c_str(), &actions, nullptr, argv.data(), environ) == 0;
            posix_spawn_file_actions_destroy(&actions);
            close(ends[1]);
            lock.unlock();

            std::string output;
            int status = -1;
            if (started)
            {
                const auto deadline = Clock::now() + kProgramTimeout;
                bool ended = false;
                while (!ended)
                {
                    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
                    pollfd waiting{ ends[0], POLLIN, 0 };
                    char buffer[4096];
                    if (left <= 0 || poll(&waiting, 1, static_cast<int>(left)) <= 0) break;
                    const ssize_t got = read(ends[0], buffer, sizeof(buffer));
                    if (got > 0) output.append(buffer, static_cast<std::size_t>(got));
                    else ended = true;
                }
                if (!ended) kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
            }
            close(ends[0]);
            return started && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? output : "";
        }
#endif

        std::vector<std::string> run(const std::string& command, const std::vector<std::string>& args)
        {
#ifdef _WIN32
            // a program, not a script of that name (pyenv's python.bat), which can't be started like one
            const bool bare = command.find_first_of("/\\") == std::string::npos;
            const auto executable = findOnPath(bare ? command + ".exe" : command);
#else
            const auto executable = findOnPath(command);
#endif
            std::vector<std::string> lines;
            if (!executable) return lines;
            std::stringstream output(outputOf(*executable, args));
            for (std::string line; std::getline(output, line);)
            {
                const std::size_t first = line.find_first_not_of(" \t\r");
                if (first != std::string::npos) lines.push_back(line.substr(first, line.find_last_not_of(" \t\r") - first + 1));
            }
            return lines;
        }

        Machine makeThisMachine()
        {
            Machine machine;
#ifdef _WIN32
            machine.platform = "win32";
            machine.registryKeys = registryKeys;
            machine.registryValue = registryValue;
#else
#ifdef __APPLE__
            machine.platform = "darwin";
#else
            machine.platform = "linux";
#endif
            machine.registryKeys = [](const std::string&, const std::string&) { return std::vector<std::string>(); };
            machine.registryValue = [](const std::string&, const std::string&, const std::string&) { return std::string(); };
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
            machine.arm64 = true;
#endif
            machine.env = [](const std::string& name) {
                const char* value = std::getenv(name.c_str());
                return std::string(value ? value : "");
            };
            machine.run = run;
            machine.listDir = [](const std::string& dir) {
                std::vector<std::string> names;
                std::error_code ec;
                for (fs::directory_iterator entry(dir, ec), end; !ec && entry != end; entry.increment(ec)) names.push_back(entry->path().filename().string());
                std::sort(names.begin(), names.end());
                return names;
            };
            machine.exists = [](const std::string& path) {
                std::error_code ec;
                return fs::exists(path, ec);
            };
            machine.readFile = [](const std::string& path) -> std::optional<std::string> {
                std::ifstream file(path, std::ios::binary);
                if (!file) return std::nullopt;
                return std::string(std::istreambuf_iterator<char>(file), {});
            };
            machine.realpath = [](const std::string& path) {
                std::error_code ec;
                const fs::path real = fs::canonical(path, ec);
                return ec ? path : real.string();
            };
            return machine;
        }
    }

    const Machine& thisMachine()
    {
        static const Machine machine = makeThisMachine();
        return machine;
    }
}
