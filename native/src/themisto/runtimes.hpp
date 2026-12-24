#ifndef THEMISTO_RUNTIMES_HPP
#define THEMISTO_RUNTIMES_HPP

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "adrastea/json.hpp"

namespace themisto
{
    // Finding the R, Python and Stata installed on this computer: the one
    // place it is done, for every client (lib/session/runtimes.ts asks
    // `themisto --find`, others GET /runtimes/<kind>).

    enum class RuntimeKind
    {
        R,
        Python,
        Stata
    };
    // "r", "python" or "stata".
    std::optional<RuntimeKind> runtimeKind(const std::string& name);

    struct Installation
    {
        // What to pass as rHome / pythonHome / stataHome.
        std::string home;
        std::string version; // "4.6.0"; "" when it could not be told
        std::string label;   // "R 4.6.0", for people
        // "setting" (the caller's choice), "env", "path", "registry", "launcher" (Windows' py) or "folder"
        std::string source;
        // Whether Jovian's kernel can run it; `problem` says why not.
        bool usable = true;
        std::string problem;
        // Python: its interpreter, and that one's environment (sys.prefix: a venv's own).
        std::string executable;
        std::string prefix;
        // Stata: the editions installed there, in the order they are tried, and whether there is a licence.
        std::vector<std::string> editions;
        bool licensed = false;
    };
    adrastea::json toJson(RuntimeKind kind, const Installation& installation);

    // What the search looks at: this computer, or a made-up one in the tests
    // (which is why paths are text here: each platform's rules can be tested on any).
    struct Machine
    {
        std::string platform; // "win32", "darwin" or "linux"
        bool arm64 = false;
        // "" when it is not set.
        std::function<std::string(const std::string& name)> env;
        // The non-empty lines a program prints, trimmed; none when it is not there, fails, or takes over 10 s.
        // `command`: a full path, or a name on PATH.
        std::function<std::vector<std::string>(const std::string& command, const std::vector<std::string>& args)> run;
        std::function<std::vector<std::string>(const std::string& dir)> listDir;
        std::function<bool(const std::string& path)> exists;
        std::function<std::optional<std::string>(const std::string& path)> readFile;
        // The one true spelling of a path (long names, links followed).
        std::function<std::string(const std::string& path)> realpath;
        // Windows' registry, `hive` being "HKLM" or "HKCU".
        std::function<std::vector<std::string>(const std::string& hive, const std::string& key)> registryKeys;
        std::function<std::string(const std::string& hive, const std::string& key, const std::string& value)> registryValue;
    };
    const Machine& thisMachine();

    // Every installation, each once, the one a session gets by default first (Python: the first usable one).
    std::vector<Installation> listInstallations(RuntimeKind kind, const Machine& machine = thisMachine());

    // What a session gets when no home is given: $R_HOME / $PYTHONHOME /
    // $STATA_HOME taken as it is, else the first usable one of listInstallations(), else the first.
    std::optional<Installation> defaultInstallation(RuntimeKind kind, const Machine& machine = thisMachine());

    // The Python that `python3` or `python` runs, whose environment (`prefix`) may be an active venv.
    std::optional<Installation> pythonOnPath(const Machine& machine = thisMachine());

    // The installation at a path the user chose (for Python, its folder or its interpreter), if that is one.
    std::optional<Installation> installationAt(RuntimeKind kind, const std::string& home, const Machine& machine = thisMachine());

    // The ark executable (Posit's R kernel): $ARK_PATH, Positron's, or the one on PATH; "" when there is none.
    std::string findArk(const Machine& machine = thisMachine());

    // The answer to a client: {"kind", "installations", "chosen"}. `chosen`
    // is the one at `home` when that is given (and `installations` is left
    // out), else the first usable one that is at least `minVersion`, else the
    // first; null when there is none. Its `meetsMinimum` says whether it is new enough.
    adrastea::json findRuntimes(RuntimeKind kind, const std::string& home, const std::string& minVersion, const Machine& machine = thisMachine());

    // <0, 0 or >0. "4.10.1" is newer than "4.9.3".
    int compareVersions(const std::string& a, const std::string& b);
}

#endif
