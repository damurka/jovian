#include "runtimes.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <future>
#include <regex>
#include <set>
#include <sstream>

namespace themisto
{
    using adrastea::json;

    namespace
    {
        using Strings = std::vector<std::string>;

        std::string lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        Strings split(const std::string& text, char separator)
        {
            Strings parts;
            std::stringstream stream(text);
            for (std::string part; std::getline(stream, part, separator);)
            {
                if (!part.empty()) parts.push_back(part);
            }
            return parts;
        }

        std::string withoutTrailingSlashes(std::string path)
        {
            while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) path.pop_back();
            return path;
        }

        bool matches(const std::string& text, const char* pattern)
        {
            return std::regex_search(text, std::regex(pattern, std::regex::icase));
        }

        // Paths by the rules of the machine looked at, which in the tests is not the one running.
        class Search
        {
        public:
            explicit Search(const Machine& machine) : m(machine), windows(machine.platform == "win32"), mac(machine.platform == "darwin") {}

            std::string join(std::string path, std::initializer_list<std::string> parts) const
            {
                for (const std::string& part : parts)
                {
                    path = withoutTrailingSlashes(std::move(path));
                    if (path != "/") path += windows ? '\\' : '/';
                    path += part;
                }
                return path;
            }

            static std::string baseName(const std::string& given)
            {
                const std::string path = withoutTrailingSlashes(given);
                return path.substr(path.find_last_of("/\\") + 1); // (npos + 1 is 0)
            }

            Strings onPath() const { return split(m.env("PATH"), windows ? ';' : ':'); }

            // The same folder reached two ways (C:\PROGRA~1\R\R-46~1.0 from `R RHOME`, C:\Program Files\R\R-4.6.0
            // from the folder scan) is one installation.
            std::string key(const std::string& dir) const
            {
                std::string real = withoutTrailingSlashes(m.realpath(dir));
                if (!windows) return real;
                std::replace(real.begin(), real.end(), '/', '\\');
                return lower(real);
            }

            // The entries of `parent` matching `pattern`, as full paths, the newest version first.
            Strings newestIn(const std::string& parent, const char* pattern) const
            {
                Strings names;
                for (const std::string& name : m.listDir(parent))
                {
                    if (matches(name, pattern)) names.push_back(name);
                }
                auto version = [](const std::string& name) { return name.substr(std::min(name.find_first_of("0123456789"), name.size())); };
                std::stable_sort(names.begin(), names.end(), [&](const std::string& a, const std::string& b) {
                    return compareVersions(version(a), version(b)) > 0;
                });
                for (std::string& name : names) name = join(parent, { name });
                return names;
            }

            const Machine& m;
            const bool windows;
            const bool mac;
        };

        // `found` without the ones whose home was there already, by whatever spelling.
        std::vector<Installation> unique(const Search& search, std::vector<Installation> found)
        {
            std::set<std::string> seen;
            std::vector<Installation> result;
            for (Installation& installation : found)
            {
                if (seen.insert(search.key(installation.home)).second) result.push_back(std::move(installation));
            }
            return result;
        }

        // ---- R ----

        // A folder counts only with R's base package in it: a registry entry may be stale, a folder left over.
        bool isRHome(const Search& search, const std::string& dir)
        {
            return !dir.empty() && search.m.exists(search.join(dir, { "library", "base" }));
        }

        Installation describeR(const Search& search, const std::string& home, const std::string& source)
        {
            Installation r;
            r.home = home;
            r.source = source;
            std::stringstream description(search.m.readFile(search.join(home, { "library", "base", "DESCRIPTION" })).value_or(""));
            for (std::string line; std::getline(description, line);)
            {
                if (!line.starts_with("Version:")) continue;
                std::stringstream(line.substr(8)) >> r.version;
                break;
            }
            r.label = r.version.empty() ? "R" : "R " + r.version;
            return r;
        }

        Strings usualRHomes(const Search& search)
        {
            const Machine& m = search.m;
            Strings homes;
            auto add = [&homes](const Strings& more) { homes.insert(homes.end(), more.begin(), more.end()); };
            if (search.windows)
            {
                const std::string local = m.env("LOCALAPPDATA");
                std::set<std::string> seen;
                for (const std::string& root : { m.env("ProgramW6432"), m.env("ProgramFiles"), local.empty() ? "" : search.join(local, { "Programs" }) })
                {
                    if (!root.empty() && seen.insert(root).second) add(search.newestIn(search.join(root, { "R" }), "^R-\\d"));
                }
                return homes;
            }
            if (search.mac)
            {
                homes.push_back("/Library/Frameworks/R.framework/Resources");
                // Every version installed side by side (rig keeps them all)
                for (const std::string& version : search.newestIn("/Library/Frameworks/R.framework/Versions", "^\\d")) homes.push_back(version + "/Resources");
                add({ "/opt/homebrew/lib/R", "/usr/local/lib/R" });
                for (const char* prefix : { "/opt/homebrew", "/usr/local" })
                {
                    for (const std::string& keg : search.newestIn(std::string(prefix) + "/Cellar/r", "^\\d")) homes.push_back(keg + "/lib/R");
                }
                return homes;
            }
            // rig and Posit's builds: /opt/R/<version>/lib/R
            for (const std::string& version : search.newestIn("/opt/R", "^\\d")) homes.push_back(version + "/lib/R");
            add({ "/usr/lib/R", "/usr/local/lib/R", "/usr/lib64/R" });
            return homes;
        }

        // $R_HOME, what `R RHOME` prints (R on PATH), on Windows the folders R's installer recorded (the default
        // one, then each version's), then the usual places, the newest first.
        std::vector<Installation> listR(const Search& search)
        {
            const Machine& m = search.m;
            std::vector<Installation> found;
            auto consider = [&](const std::string& home, const char* source) {
                if (isRHome(search, home)) found.push_back(describeR(search, home, source));
            };
            consider(m.env("R_HOME"), "env");
            if (const Strings answer = m.run("R", { "RHOME" }); !answer.empty()) consider(answer.back(), "path");
            if (search.windows)
            {
                const std::string key = "SOFTWARE\\R-core\\R";
                for (const char* hive : { "HKLM", "HKCU" })
                {
                    consider(m.registryValue(hive, key, "InstallPath"), "registry");
                    for (const std::string& version : m.registryKeys(hive, key)) consider(m.registryValue(hive, key + "\\" + version, "InstallPath"), "registry");
                }
            }
            for (const std::string& home : usualRHomes(search)) consider(home, "folder");
            return unique(search, std::move(found));
        }

        // ---- Python ----

        // What each Python is asked, one line: its base prefix (not sys.prefix, which in a virtual environment is
        // the environment, with no libpython to load), its version, its interpreter, whether the prefix has
        // Python's shared library -- what the Python kernel loads: python3XY.dll on Windows, libpython3.X.so /
        // .dylib in lib/, lib64/ or lib/<arch>-linux-gnu/ elsewhere -- and its environment.
        const char* const kPythonScript =
            "import glob, os, sys; "
            "v = sys.version_info; "
            "p = sys.base_prefix; "
            "n = 'python%d%d.dll' % (v[0], v[1]) if os.name == 'nt' else 'libpython%d.%d*' % (v[0], v[1]); "
            "d = [p] if os.name == 'nt' else [os.path.join(p, 'lib'), os.path.join(p, 'lib64')] + glob.glob(os.path.join(p, 'lib', '*-linux-gnu')); "
            "s = '|'.join([p, '%d.%d.%d' % (v[0], v[1], v[2]), sys.executable, '1' if any(glob.glob(os.path.join(x, n)) for x in d) else '0', sys.prefix]); "
            // UTF-8, whatever the console's encoding: a user's name is often in the path
            "sys.stdout.buffer.write(s.encode('utf-8', 'replace'))";

        std::optional<Installation> askPython(const Search& search, const std::string& command, Strings args, const char* source)
        {
            args.insert(args.end(), { "-c", kPythonScript });
            const Strings answer = search.m.run(command, args);
            if (answer.empty()) return std::nullopt;
            Strings fields;
            std::stringstream line(answer.back());
            for (std::string field; std::getline(line, field, '|');) fields.push_back(field);
            fields.resize(5);
            if (fields[0].empty()) return std::nullopt;
            Installation python;
            python.home = fields[0];
            python.version = fields[1];
            python.executable = fields[2];
            python.prefix = fields[4];
            python.source = source;
            python.label = python.version.empty() ? "Python" : "Python " + python.version;
            if (fields[3] == "0")
            {
                python.usable = false;
                python.problem = "it has no shared library (libpython / python3XY.dll), which the Python kernel loads; the python.org installers include it";
            }
            return python;
        }

        // Windows' "App execution alias" python.exe only offers to install Python from the Store.
        bool isStoreAlias(const std::string& executable)
        {
            return matches(executable, "[\\\\/]WindowsApps[\\\\/]");
        }

        // The interpreters a path may mean: itself when it looks like one, those in the installation folder.
        Strings interpretersIn(const Search& search, const std::string& path)
        {
            if (search.windows)
            {
                if (matches(path, "\\.exe$")) return { path };
                return { search.join(path, { "python.exe" }), search.join(path, { "Scripts", "python.exe" }) };
            }
            Strings interpreters = { search.join(path, { "bin", "python3" }), search.join(path, { "bin", "python" }), search.join(path, { "python3" }) };
            // (/opt/python may be either)
            if (matches(Search::baseName(path), "^python(\\d+(\\.\\d+)?)?$")) interpreters.insert(interpreters.begin(), path);
            return interpreters;
        }

        // Pythons that are often not on PATH: pyenv's, conda's base and environments, python.org's on macOS.
        Strings otherInterpreters(const Search& search)
        {
            const Machine& m = search.m;
            Strings prefixes;
            auto addChildren = [&](const std::string& dir) {
                for (const std::string& name : m.listDir(dir)) prefixes.push_back(search.join(dir, { name }));
            };
            const std::string profile = m.env("USERPROFILE");
            if (const std::string home = profile.empty() ? m.env("HOME") : profile; !home.empty())
            {
                std::string pyenv = m.env("PYENV_ROOT");
                if (pyenv.empty()) pyenv = search.windows ? search.join(home, { ".pyenv", "pyenv-win" }) : search.join(home, { ".pyenv" });
                addChildren(search.join(pyenv, { "versions" }));
                for (const char* conda : { "miniconda3", "anaconda3", "miniforge3", "mambaforge" })
                {
                    prefixes.push_back(search.join(home, { conda }));
                    addChildren(search.join(home, { conda, "envs" }));
                }
            }
            if (const std::string conda = m.env("CONDA_PREFIX"); !conda.empty()) prefixes.push_back(conda);
            if (search.mac)
            {
                for (const std::string& version : search.newestIn("/Library/Frameworks/Python.framework/Versions", "^\\d")) prefixes.push_back(version);
            }
            Strings interpreters;
            for (const std::string& prefix : prefixes)
            {
                const std::string interpreter = search.windows ? search.join(prefix, { "python.exe" }) : search.join(prefix, { "bin", "python3" });
                if (m.exists(interpreter)) interpreters.push_back(interpreter);
            }
            return interpreters;
        }

        // $PYTHONHOME; on Windows the `py` launcher's default (the one the user chose there); python3 / python on
        // PATH; those outside PATH; then on Windows every other one the launcher knows. All are asked at once.
        std::vector<Installation> listPython(const Search& search)
        {
            const Machine& m = search.m;
            std::vector<Installation> found;
            if (const std::string home = m.env("PYTHONHOME"); !home.empty())
            {
                std::optional<Installation> answer;
                for (const std::string& interpreter : interpretersIn(search, home))
                {
                    if (!answer && m.exists(interpreter)) answer = askPython(search, interpreter, {}, "env");
                }
                if (!answer)
                {
                    answer.emplace();
                    answer->home = home;
                    answer->label = "Python";
                    answer->source = "env";
                }
                found.push_back(*answer);
            }

            std::vector<std::future<std::optional<Installation>>> asked;
            auto ask = [&](const std::string& command, const Strings& args, const char* source) {
                asked.push_back(std::async(std::launch::async, [&search, command, args, source] { return askPython(search, command, args, source); }));
            };
            if (search.windows) ask("py", { "-3" }, "launcher");
            ask("python3", {}, "path");
            ask("python", {}, "path");
            for (const std::string& interpreter : otherInterpreters(search)) ask(interpreter, {}, "folder");
            if (search.windows)
            {
                // " -V:3.12[-64] *   C:\...\python.exe"; older launchers " -3.12-64 *  ..."
                const std::regex listed("^-(?:V:)?[\\d.]+\\S*\\s+(?:\\*\\s+)?(.+\\.exe)$", std::regex::icase);
                for (const std::string& line : m.run("py", { "-0p" }))
                {
                    std::smatch match;
                    if (std::regex_match(line, match, listed)) ask(match[1], {}, "launcher");
                }
            }
            for (auto& answer : asked)
            {
                if (auto python = answer.get()) found.push_back(std::move(*python));
            }
            std::erase_if(found, [&](const Installation& python) { return !m.exists(python.home) || isStoreAlias(python.executable); });
            return unique(search, std::move(found));
        }

        // ---- Stata ----

        const char* const kStataName = "^stata\\s*(now)?\\s*\\d*$";

        // Each edition's shared library in a Stata folder, in the order callisto tries them
        // (native/src/callisto/stata/stata_dynlib.cpp).
        std::vector<std::pair<std::string, std::string>> stataLibraries(const Search& search)
        {
            if (search.windows) return { { "mp", "mp-64.dll" }, { "se", "se-64.dll" }, { "be", "be-64.dll" } };
            if (search.mac)
            {
                return { { "mp", "StataMP.app/Contents/MacOS/libstata-mp.dylib" },
                         { "se", "StataSE.app/Contents/MacOS/libstata-se.dylib" },
                         { "be", "StataBE.app/Contents/MacOS/libstata-be.dylib" } };
            }
            return { { "mp", "libstata-mp.so" }, { "se", "libstata-se.so" }, { "be", "libstata.so" } };
        }

        bool isStataNow(const std::string& name) { return matches(name, "^stata\\s*now"); }

        // `name` ("StataNow19") carries the version and the kind.
        Installation describeStata(const Search& search, const std::string& dir, const std::string& name, const std::string& source)
        {
            Installation stata;
            stata.home = withoutTrailingSlashes(dir);
            stata.source = source;
            if (std::smatch match; std::regex_search(name, match, std::regex("(\\d+)\\D*$")))
            {
                stata.version = match[1];
                stata.version.erase(0, std::min(stata.version.find_first_not_of('0'), stata.version.size()));
            }
            stata.label = std::string(isStataNow(name) ? "StataNow" : "Stata") + (stata.version.empty() ? "" : " " + stata.version);
            for (const auto& [edition, file] : stataLibraries(search))
            {
                if (search.m.exists(search.join(stata.home, { file }))) stata.editions.push_back(edition);
            }
            stata.licensed = search.m.exists(search.join(stata.home, { "stata.lic" }));
            if (stata.editions.empty()) stata.problem = "it has no Stata shared library (Stata 17 or newer has one)";
            else if (!stata.licensed) stata.problem = "it has no licence (stata.lic); Stata will not start without one";
            stata.usable = stata.problem.empty();
            return stata;
        }

        // $STATA_HOME, the usual places, on Windows where Stata's installer says it is, and PATH (often how a
        // Linux one is set up). Only with Stata's shared library (17 and newer). The licensed first, then the
        // newest, then StataNow before Stata.
        std::vector<Installation> listStata(const Search& search)
        {
            const Machine& m = search.m;
            std::vector<Installation> found;
            auto consider = [&](const std::string& dir, const std::string& name, const char* source) {
                Installation stata = describeStata(search, dir, name, source);
                if (!stata.editions.empty()) found.push_back(std::move(stata));
            };
            if (const std::string home = m.env("STATA_HOME"); !home.empty()) consider(home, Search::baseName(home), "env");

            const Strings roots = search.windows ? Strings{ m.env("ProgramW6432"), m.env("ProgramFiles"), "C:\\Program Files" }
                                : search.mac     ? Strings{ "/Applications" }
                                                 : Strings{ "/usr/local", "/opt" };
            std::set<std::string> seen;
            for (const std::string& root : roots)
            {
                if (root.empty() || !seen.insert(root).second) continue;
                for (const std::string& name : m.listDir(root))
                {
                    if (matches(name, kStataName)) consider(search.join(root, { name }), name, "folder");
                }
            }
            if (search.windows)
            {
                const std::string uninstall = "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
                for (const char* hive : { "HKLM", "HKCU" })
                {
                    for (const std::string& entry : m.registryKeys(hive, uninstall))
                    {
                        const std::string key = uninstall + "\\" + entry;
                        const std::string name = m.registryValue(hive, key, "DisplayName");
                        if (!matches(name, kStataName)) continue;
                        if (const std::string dir = m.registryValue(hive, key, "InstallLocation"); !dir.empty()) consider(dir, name, "registry");
                    }
                }
            }
            for (const std::string& dir : search.onPath()) consider(dir, Search::baseName(dir), "path");

            found = unique(search, std::move(found));
            std::stable_sort(found.begin(), found.end(), [](const Installation& a, const Installation& b) {
                if (a.licensed != b.licensed) return a.licensed;
                if (const int newer = compareVersions(a.version, b.version); newer != 0) return newer > 0;
                return isStataNow(a.label) && !isStataNow(b.label);
            });
            return found;
        }
    }

    int compareVersions(const std::string& a, const std::string& b)
    {
        auto numbers = [](const std::string& version) {
            std::vector<long> parts;
            std::string text = version;
            std::replace_if(text.begin(), text.end(), [](char c) { return c == '-' || c == '_'; }, '.');
            std::stringstream stream(text);
            for (std::string part; std::getline(stream, part, '.');)
            {
                char* end = nullptr;
                const long value = std::strtol(part.c_str(), &end, 10);
                parts.push_back(end == part.c_str() ? -1 : value); // what is no number sorts first
            }
            return parts;
        };
        std::vector<long> x = numbers(a), y = numbers(b);
        const std::size_t size = std::max(x.size(), y.size());
        x.resize(size, -1);
        y.resize(size, -1);
        return x < y ? -1 : x > y ? 1 : 0;
    }

    std::optional<RuntimeKind> runtimeKind(const std::string& name)
    {
        if (name == "r") return RuntimeKind::R;
        if (name == "python") return RuntimeKind::Python;
        if (name == "stata") return RuntimeKind::Stata;
        return std::nullopt;
    }

    json toJson(RuntimeKind kind, const Installation& installation)
    {
        json result = { { "home", installation.home }, { "label", installation.label }, { "source", installation.source }, { "usable", installation.usable } };
        for (const auto& [name, value] : { std::pair{ "version", installation.version }, std::pair{ "problem", installation.problem },
                                           std::pair{ "executable", installation.executable } })
        {
            if (!value.empty()) result[name] = value;
        }
        if (kind == RuntimeKind::Stata)
        {
            result["editions"] = installation.editions;
            result["licensed"] = installation.licensed;
        }
        return result;
    }

    std::vector<Installation> listInstallations(RuntimeKind kind, const Machine& machine)
    {
        const Search search(machine);
        return kind == RuntimeKind::R ? listR(search) : kind == RuntimeKind::Python ? listPython(search) : listStata(search);
    }

    std::optional<Installation> defaultInstallation(RuntimeKind kind, const Machine& machine)
    {
        const char* variable = kind == RuntimeKind::R ? "R_HOME" : kind == RuntimeKind::Python ? "PYTHONHOME" : "STATA_HOME";
        if (const std::string given = machine.env(variable); !given.empty())
        {
            Installation installation;
            installation.home = given;
            installation.label = given;
            installation.source = "env";
            return installation;
        }
        std::vector<Installation> found = listInstallations(kind, machine);
        if (found.empty()) return std::nullopt;
        auto usable = std::find_if(found.begin(), found.end(), [](const Installation& installation) { return installation.usable; });
        return usable == found.end() ? found.front() : *usable;
    }

    std::optional<Installation> pythonOnPath(const Machine& machine)
    {
        const Search search(machine);
        for (const char* name : { "python3", "python" })
        {
            auto python = askPython(search, name, {}, "path");
            if (python && machine.exists(python->home) && !isStoreAlias(python->executable)) return python;
        }
        return std::nullopt;
    }

    std::optional<Installation> installationAt(RuntimeKind kind, const std::string& home, const Machine& machine)
    {
        const Search search(machine);
        if (kind == RuntimeKind::R) return isRHome(search, home) ? std::optional(describeR(search, home, "setting")) : std::nullopt;
        if (kind == RuntimeKind::Python)
        {
            for (const std::string& interpreter : interpretersIn(search, home))
            {
                if (!machine.exists(interpreter)) continue;
                auto python = askPython(search, interpreter, {}, "setting");
                if (python && !isStoreAlias(python->executable)) return python;
            }
            return std::nullopt;
        }
        Installation stata = describeStata(search, home, Search::baseName(home), "setting");
        return stata.editions.empty() ? std::nullopt : std::optional(std::move(stata));
    }

    json findRuntimes(RuntimeKind kind, const std::string& home, const std::string& minVersion, const Machine& machine)
    {
        auto meets = [&](const Installation& installation) {
            return minVersion.empty() || installation.version.empty() || compareVersions(installation.version, minVersion) >= 0;
        };
        auto withMinimum = [&](const Installation& installation) {
            json result = toJson(kind, installation);
            result["meetsMinimum"] = meets(installation);
            return result;
        };
        json result = { { "kind", kind == RuntimeKind::R ? "r" : kind == RuntimeKind::Python ? "python" : "stata" }, { "chosen", nullptr } };
        if (!home.empty())
        {
            // the user's choice, even when it is too old or can't be used: the caller says so, rather than take another
            if (auto chosen = installationAt(kind, home, machine)) result["chosen"] = withMinimum(*chosen);
            return result;
        }
        const std::vector<Installation> found = listInstallations(kind, machine);
        json list = json::array();
        for (const Installation& installation : found) list.push_back(toJson(kind, installation));
        result["installations"] = std::move(list);
        if (!found.empty())
        {
            auto good = std::find_if(found.begin(), found.end(), [&](const Installation& installation) { return installation.usable && meets(installation); });
            result["chosen"] = withMinimum(good == found.end() ? found.front() : *good);
        }
        return result;
    }

    std::string findArk(const Machine& machine)
    {
        if (const std::string given = machine.env("ARK_PATH"); !given.empty()) return given;
        const Search search(machine);
        const std::string exe = search.windows ? "ark.exe" : "ark";
        Strings positrons;
        if (search.windows)
        {
            if (const std::string local = machine.env("LOCALAPPDATA"); !local.empty()) positrons.push_back(search.join(local, { "Programs", "Positron" }));
            for (const char* name : { "ProgramW6432", "ProgramFiles" })
            {
                if (const std::string root = machine.env(name); !root.empty()) positrons.push_back(search.join(root, { "Positron" }));
            }
        }
        else if (search.mac) positrons = { "/Applications/Positron.app/Contents/Resources" };
        else positrons = { "/usr/share/positron", "/usr/lib/positron", "/opt/positron" };

        const std::string arch = machine.arm64 ? "arm64" : "x64";
        for (const std::string& positron : positrons)
        {
            const std::string dir = search.join(positron, { "resources", "app", "extensions", "positron-r", "resources", "ark" });
            Strings candidates = { search.join(dir, { exe }) };
            // Newer Positron: a folder per platform (windows-x64, darwin-universal, linux-arm64 ...), this CPU's first
            Strings platforms = machine.listDir(dir);
            std::stable_partition(platforms.begin(), platforms.end(), [&](const std::string& name) { return name.ends_with(arch); });
            for (const std::string& platform : platforms) candidates.push_back(search.join(dir, { platform, exe }));
            for (const std::string& candidate : candidates)
            {
                if (machine.exists(candidate)) return candidate;
            }
        }
        for (const std::string& dir : search.onPath())
        {
            if (const std::string candidate = search.join(dir, { exe }); machine.exists(candidate)) return candidate;
        }
        return "";
    }
}
