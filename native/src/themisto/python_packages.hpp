#ifndef THEMISTO_PYTHON_PACKAGES_HPP
#define THEMISTO_PYTHON_PACKAGES_HPP

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "installs.hpp"

namespace themisto
{
    // Installs Python packages into a virtual environment, with pip, in a
    // process of its own: never in a session's kernel, which may have the very
    // packages being replaced loaded. The environment is the caller's: one per
    // application and Python version, made by ensurePythonEnvironment().

    // What one run of the install script (python_packages.cpp) said.
    struct PythonInstallRun
    {
        std::string failure;
        std::string offline;
        std::optional<json> result; // {previousVersion, version, changed, offline}
        // planOnly: the packages pip would install that are installed already.
        std::optional<std::vector<std::string>> replacing;
        // What else it printed (pip's output), for an error without a reason.
        std::vector<std::string> other;
        int code = -1;
        bool timedOut = false;
    };
    // Runs the install script with an environment's python and `args`.
    using PythonInstallRunner = std::function<PythonInstallRun(const std::filesystem::path& python, const json& args, std::chrono::milliseconds timeout, const InstallReport& report)>;
    PythonInstallRun runPythonInstallScript(const std::filesystem::path& python, const json& args, std::chrono::milliseconds timeout, const InstallReport& report);

    // The python inside a virtual environment.
    std::filesystem::path venvPython(const std::filesystem::path& venv);
    // The `home` a pyvenv.cfg records: the folder of the python it was made from; "" for none.
    std::string venvHome(const std::string& cfg);
    // The arguments the install script reads, from a request (its app folder looked into).
    json pythonInstallArgs(const json& request);

    // Makes the virtual environment `request.venv` with the Python whose
    // interpreter is `request.python` when it is missing, or makes it again when
    // it was made from another (a venv only works with the python it came from).
    // Making it again empties it: with `sessions` given it first waits while they
    // use it, and new sessions on it wait until it is made.
    void ensurePythonEnvironment(const LibrarySessions* sessions, const json& request, const InstallReport& report);

    // Installs what `request` asks for into the virtual environment
    // `request.venv` (or the one whose python is `request.python`): appDir (its
    // requirements.txt, else the dependencies in its pyproject.toml), name and
    // minVersion, requirements, index (besides PyPI), update (`name` to the
    // newest there is), timeoutMs (30 minutes), whenInUse. Every requirement
    // already met means nothing is downloaded. Gives {previousVersion, version,
    // changed, offline}. Throws CallError with pip's explanation, or named
    // kPythonPackagesOffline when the index can't be reached and what is
    // installed won't do.
    //
    // With `sessions` given: one install at a time per environment, across
    // processes; and when pip would replace packages already installed, it first
    // waits while they use the environment, or defers (on Windows a loaded
    // compiled module can't be replaced), and new sessions on it wait for it.
    json ensurePythonPackages(const LibrarySessions* sessions, const json& request, const InstallReport& report,
                              const PythonInstallRunner& run = runPythonInstallScript);
}

#endif
