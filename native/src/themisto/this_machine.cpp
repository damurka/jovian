// The real computer, for runtimes.hpp: its files, programs and registry.
#include "runtimes.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "kernelspecs.hpp"
#include "program.hpp"

namespace themisto
{
    namespace fs = std::filesystem;

    namespace
    {
#ifdef _WIN32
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
            std::stringstream output;
            ProgramOptions options;
            options.onOutput = [&](const std::string& piece) { output << piece; };
            if (runProgram(*executable, args, options).code != 0) return lines;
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
