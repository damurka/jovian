#include "kernelspecs.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace themisto
{
    namespace fs = std::filesystem;
    using adrastea::json;

    namespace
    {
#ifdef _WIN32
        constexpr char kPathSeparator = ';';
#else
        constexpr char kPathSeparator = ':';
#endif

        std::string env(const char* name)
        {
            const char* value = std::getenv(name);
            return value ? value : "";
        }

        std::vector<std::string> split(const std::string& text, char separator)
        {
            std::vector<std::string> parts;
            std::stringstream stream(text);
            for (std::string part; std::getline(stream, part, separator);)
            {
                if (!part.empty()) parts.push_back(part);
            }
            return parts;
        }

        std::string lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        bool isFile(const fs::path& path)
        {
            std::error_code ec;
            return fs::is_regular_file(path, ec);
        }

        bool isDirectory(const fs::path& path)
        {
            std::error_code ec;
            return fs::is_directory(path, ec);
        }

        // The lines a program prints (its errors are not wanted). `executable` is a full path: never a bare
        // name, which the shell would also look for in the current directory.
        std::vector<std::string> linesOf(const fs::path& executable, const std::string& arguments)
        {
#ifdef _WIN32
            const std::string command = "\"\"" + executable.string() + "\" " + arguments + " 2>nul\"";
            FILE* pipe = _popen(command.c_str(), "r");
#else
            const std::string command = "'" + executable.string() + "' " + arguments + " 2>/dev/null";
            FILE* pipe = popen(command.c_str(), "r");
#endif
            if (!pipe) return {};
            std::string output;
            char buffer[512];
            while (std::fgets(buffer, sizeof(buffer), pipe)) output += buffer;
#ifdef _WIN32
            _pclose(pipe);
#else
            pclose(pipe);
#endif
            output.erase(std::remove(output.begin(), output.end(), '\r'), output.end());
            return split(output, '\n');
        }

        // The R to run: $R_HOME, the one on PATH, or (Windows) the one its installer recorded.
        std::string findRHome()
        {
            if (const std::string fromEnv = env("R_HOME"); !fromEnv.empty()) return fromEnv;
#ifdef _WIN32
            if (auto executable = findOnPath("R.exe"))
            {
                // <home>/bin/R.exe or <home>/bin/x64/R.exe
                fs::path bin = executable->parent_path();
                if (lower(bin.filename().string()) == "x64") bin = bin.parent_path();
                if (isFile(bin / "x64" / "R.dll")) return bin.parent_path().string();
            }
            for (HKEY hive : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER })
            {
                char home[MAX_PATH * 4] = {};
                DWORD size = sizeof(home);
                if (RegGetValueA(hive, "SOFTWARE\\R-core\\R", "InstallPath", RRF_RT_REG_SZ, nullptr, home, &size) == ERROR_SUCCESS &&
                    isFile(fs::path(home) / "bin" / "x64" / "R.dll"))
                {
                    return home;
                }
            }
            return "";
#else
            auto executable = findOnPath("R");
            if (!executable) return "";
            auto lines = linesOf(*executable, "RHOME");
            return !lines.empty() && isDirectory(lines.front()) ? lines.front() : "";
#endif
        }

        std::string findStataHome()
        {
            const std::string fromEnv = env("STATA_HOME");
            return isDirectory(fromEnv) ? fromEnv : "";
        }
    }

    std::optional<fs::path> findOnPath(const std::string& command)
    {
        const fs::path given(command);
        if (given.is_absolute()) return isFile(given) ? std::optional(given) : std::nullopt;
        if (command.find_first_of("/\\") != std::string::npos) return std::nullopt;
        std::vector<std::string> extensions = { "" };
#ifdef _WIN32
        const std::string pathext = env("PATHEXT");
        for (const std::string& extension : split(pathext.empty() ? ".COM;.EXE;.BAT;.CMD" : pathext, ';')) extensions.push_back(extension);
#endif
        for (const std::string& dir : split(env("PATH"), kPathSeparator))
        {
            if (!fs::path(dir).is_absolute()) continue;
            for (const std::string& extension : extensions)
            {
                fs::path candidate = fs::path(dir) / (command + extension);
                if (isFile(candidate)) return candidate;
            }
        }
        return std::nullopt;
    }

    std::vector<fs::path> jupyterKernelDirs(const std::string& pythonPrefix)
    {
        std::vector<std::string> data = split(env("JUPYTER_PATH"), kPathSeparator);
        const std::string prefixShare = pythonPrefix.empty() ? "" : (fs::path(pythonPrefix) / "share" / "jupyter").string();
#ifdef _WIN32
        if (!env("APPDATA").empty()) data.push_back((fs::path(env("APPDATA")) / "jupyter").string());
        if (!prefixShare.empty()) data.push_back(prefixShare);
        if (!env("PROGRAMDATA").empty()) data.push_back((fs::path(env("PROGRAMDATA")) / "jupyter").string());
#else
        const std::string home = env("HOME");
#ifdef __APPLE__
        if (!home.empty()) data.push_back(home + "/Library/Jupyter");
#else
        if (!env("XDG_DATA_HOME").empty()) data.push_back(env("XDG_DATA_HOME") + "/jupyter");
        else if (!home.empty()) data.push_back(home + "/.local/share/jupyter");
#endif
        if (!prefixShare.empty()) data.push_back(prefixShare);
        data.push_back("/usr/local/share/jupyter");
        data.push_back("/usr/share/jupyter");
#endif
        std::vector<fs::path> dirs;
        for (const std::string& dir : data)
        {
            fs::path kernels = fs::path(dir) / "kernels";
            if (std::find(dirs.begin(), dirs.end(), kernels) == dirs.end()) dirs.push_back(kernels);
        }
        return dirs;
    }

    std::vector<KernelSpec> readKernelSpecs(const std::vector<fs::path>& dirs)
    {
        std::vector<KernelSpec> specs;
        std::set<std::string> seen;
        for (const fs::path& dir : dirs)
        {
            std::error_code ec;
            for (const auto& entry : fs::directory_iterator(dir, ec))
            {
                try
                {
                    KernelSpec spec;
                    spec.name = entry.path().filename().string();
                    spec.resourceDir = entry.path();
                    if (seen.count(lower(spec.name))) continue;

                    std::ifstream file(entry.path() / "kernel.json", std::ios::binary);
                    if (!file) continue;
                    const json content = json::parse(file);
                    spec.argv = content.at("argv").get<std::vector<std::string>>();
                    if (spec.argv.empty()) continue;
                    seen.insert(lower(spec.name));

                    const std::string placeholder = "{resource_dir}";
                    const std::string resourceDir = spec.resourceDir.string();
                    for (std::string& arg : spec.argv)
                    {
                        for (std::size_t at = arg.find(placeholder); at != std::string::npos; at = arg.find(placeholder, at + resourceDir.size()))
                        {
                            arg.replace(at, placeholder.size(), resourceDir);
                        }
                    }
                    spec.displayName = content.value("display_name", spec.name);
                    spec.language = content.value("language", "");
                    spec.interruptMode = content.value("interrupt_mode", "") == "message" ? "message" : "signal";
                    if (content.contains("metadata") && content["metadata"].is_object()) spec.metadata = content["metadata"];
                    if (content.contains("env") && content["env"].is_object())
                    {
                        for (const auto& [name, value] : content["env"].items())
                        {
                            if (value.is_string()) spec.env[name] = value.get<std::string>();
                        }
                    }
                    if (auto executable = findOnPath(spec.argv.front()))
                    {
                        spec.argv.front() = executable->string();
                    }
                    else
                    {
                        spec.usable = false;
                        spec.problem = "its command, " + spec.argv.front() + ", was not found";
                    }
                    specs.push_back(std::move(spec));
                }
                catch (const std::exception& e)
                {
                    std::cerr << "[themisto] kernelspec skipped: " << e.what() << std::endl;
                }
            }
        }
        return specs;
    }

    KernelSpecs::KernelSpecs(std::vector<std::string> jovianKernels) : m_jovianKernels(std::move(jovianKernels)) {}

    void KernelSpecs::probe()
    {
        if (m_probed) return;
        m_probed = true;

        // The first Python that answers (Windows' python3.exe may only be a link to the Store): its installation
        // (base_prefix, for the Python kernel) and its environment (prefix, for the kernelspecs installed in it).
        std::string pythonHome = env("PYTHONHOME");
        for (const char* name : { "python3", "python" })
        {
            auto executable = findOnPath(name);
            if (!executable) continue;
            auto lines = linesOf(*executable, "-c \"import sys;print(sys.base_prefix);print(sys.prefix)\"");
            if (lines.size() < 2 || !isDirectory(lines[0])) continue;
            if (pythonHome.empty()) pythonHome = lines[0];
            m_pythonPrefix = lines[1];
            break;
        }

        for (const std::string& type : m_jovianKernels)
        {
            const std::string home = type == "r" ? findRHome() : type == "python" ? pythonHome : type == "stata" ? findStataHome() : "";
            if (!home.empty()) m_homes[type] = home;
        }
    }

    std::vector<KernelSpec> KernelSpecs::list()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        probe();
        std::vector<KernelSpec> specs;
        auto jovian = [&](const char* type, const char* name, const char* displayName, const char* language) {
            auto home = m_homes.find(type);
            if (home == m_homes.end()) return;
            KernelSpec spec;
            spec.name = name;
            spec.displayName = displayName;
            spec.language = language;
            spec.kernelType = type;
            spec.interruptMode = "message";
            spec.home = home->second;
            specs.push_back(std::move(spec));
        };
        jovian("r", "jovian-r", "R (Jovian)", "R");
        jovian("python", "jovian-python", "Python (Jovian)", "python");
        jovian("stata", "jovian-stata", "Stata (Jovian)", "stata");
        for (KernelSpec& spec : readKernelSpecs(jupyterKernelDirs(m_pythonPrefix)))
        {
            const bool taken = std::any_of(specs.begin(), specs.end(), [&](const KernelSpec& other) { return other.name == spec.name; });
            if (!taken) specs.push_back(std::move(spec));
        }
        return specs;
    }

    std::optional<KernelSpec> KernelSpecs::find(const std::string& name)
    {
        for (KernelSpec& spec : list())
        {
            if (spec.name == name) return std::move(spec);
        }
        return std::nullopt;
    }

    std::string KernelSpecs::defaultName(const std::vector<KernelSpec>& specs) const
    {
        std::string first;
        for (const KernelSpec& spec : specs)
        {
            if (!spec.usable) continue;
            if (spec.name == "python3") return spec.name;
            if (first.empty()) first = spec.name;
        }
        return first;
    }
}
