#include "python_packages.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>

#include "library_lock.hpp"
#include "program.hpp"

namespace themisto
{
    namespace fs = std::filesystem;
    using namespace std::chrono_literals;

    namespace
    {
        // Installs what a Python app needs into the virtual environment it runs in, with pip. Run by the environment's
        // python (`python -c`: no file is written) with one argument, a JSON string holding {requirements,
        // requirementsFile, pyproject, package, index, update}.
        //
        // Every requirement already met means nothing is downloaded (unless `update`), so it is cheap to run before
        // every launch and works offline once set up. Otherwise pip installs what is missing or too old; with `update`,
        // the app's package is also brought up to its newest version (its dependencies only as far as it needs: pip's
        // only-if-needed strategy).
        //
        // Talks back on stdout: `JOVIAN_PY: <progress>`, `JOVIAN_PY_ERROR: <why>`, `JOVIAN_PY_OFFLINE: <why>` (the index
        // could not be reached and what is installed won't do) and, on success, `JOVIAN_PY_RESULT: <json>` with
        // {previous, version, changed, offline}; with planOnly, `JOVIAN_PY_PLAN: <json>` with {install, replace}.
        const char* const kInstallScript = R"PY(
import json, os, subprocess, sys
import importlib.metadata as md
from pip._vendor.packaging.requirements import Requirement

def say(*parts):
    print("JOVIAN_PY: " + " ".join(str(p) for p in parts), flush=True)

def fail(msg, kind="ERROR"):
    print("JOVIAN_PY_" + kind + ": " + " ".join(str(msg).split()), flush=True)
    sys.exit(1)

args = json.loads(sys.argv[1])
reqs = list(args.get("requirements") or [])
opaque = False

req_file = args.get("requirementsFile")
if req_file:
    for line in open(req_file, encoding="utf-8"):
        line = line.split(" #")[0].strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("-"):
            opaque = True
        else:
            reqs.append(line)

pyproject = args.get("pyproject")
if pyproject:
    try:
        import tomllib
    except ImportError:
        fail("Reading pyproject.toml needs Python 3.11 or newer: use requirements.txt for this app, or a newer Python.")
    with open(pyproject, "rb") as f:
        reqs.extend(tomllib.load(f).get("project", {}).get("dependencies", []))

pkg = args.get("package")
pkg_req = None
if pkg:
    pkg_req = pkg["name"] + (">=" + pkg["version"] if pkg.get("version") else "")
    reqs.append(pkg_req)

def version_of(name):
    try:
        return md.version(name)
    except md.PackageNotFoundError:
        return None

def unmet(requirements):
    missing = []
    for text in requirements:
        try:
            req = Requirement(text)
        except Exception:
            missing.append(text)
            continue
        if req.marker is not None and not req.marker.evaluate():
            continue
        have = version_of(req.name)
        if have is None or (req.specifier and not req.specifier.contains(have, prereleases=True)):
            missing.append(text)
    return missing

previous = version_of(pkg["name"]) if pkg else None
update = bool(args.get("update"))
todo = unmet(reqs)
if not todo and not opaque and not update:
    print("JOVIAN_PY_RESULT: " + json.dumps({"previous": previous, "version": previous, "changed": False, "offline": False}), flush=True)
    sys.exit(0)

if args.get("planOnly"):
    # what pip would install, and which of those are installed already (would be replaced): pip's own resolver, without
    # installing (pip 22.2 or newer); else, when it can't say (older pip, offline), every unmet requirement installed already
    names = list(todo) + ([pkg_req] if update and pkg_req and pkg_req not in todo else [])
    cmd = [sys.executable, "-m", "pip", "install", "--dry-run", "--quiet", "--report", "-", "--disable-pip-version-check", "--no-input",
        "--timeout", "30", "--retries", "2", "--upgrade-strategy", "only-if-needed"] + (["--upgrade"] if update and pkg_req else [])
    if args.get("index"):
        cmd += ["--extra-index-url", args["index"]]
    say("Checking what " + ", ".join(names + (["-r " + os.path.basename(req_file)] if opaque else [])) + " would install")
    proc = subprocess.run(cmd + names + (["-r", req_file] if opaque else []), capture_output=True, text=True, encoding="utf-8", errors="replace")
    try:
        install = [item["metadata"]["name"] for item in json.loads(proc.stdout).get("install", [])]
    except Exception:
        install = []
        for text in names:
            try:
                install.append(Requirement(text).name)
            except Exception:
                pass
    replace = [name for name in install if version_of(name) is not None]
    print("JOVIAN_PY_PLAN: " + json.dumps({"install": install, "replace": replace}), flush=True)
    sys.exit(0)

NETWORK = ("NewConnectionError", "Failed to establish a new connection", "getaddrinfo failed", "Name or service not known",
    "Temporary failure in name resolution", "Could not fetch URL", "ConnectTimeoutError", "ReadTimeoutError", "No route to host", "ProxyError")

def pip(extra, label):
    cmd = [sys.executable, "-m", "pip", "install", "--disable-pip-version-check", "--no-input", "--timeout", "30", "--retries", "2", "--upgrade-strategy", "only-if-needed"]
    if args.get("index"):
        cmd += ["--extra-index-url", args["index"]]
    say(label)
    proc = subprocess.run(cmd + extra, capture_output=True, text=True, encoding="utf-8", errors="replace")
    out = (proc.stdout or "") + (proc.stderr or "")
    return proc.returncode, out

changed = False
problems = []
network = False
unreached = False
if todo or opaque:
    # a requirements file with options (-r, -e, --index-url...) is handed to pip whole
    extra = list(todo) + (["-r", req_file] if opaque else [])
    code, out = pip(extra, "Installing " + ", ".join(todo + (["-r " + os.path.basename(req_file)] if opaque else [])))
    changed = changed or "Successfully installed" in out
    if code != 0:
        network = network or any(n in out for n in NETWORK)
        problems.append(out.strip().splitlines()[-1] if out.strip() else "pip exited with code %d" % code)
if update and pkg_req and not problems:
    code, out = pip(["--upgrade", pkg_req], "Checking for " + pkg["name"] + " updates")
    changed = changed or "Successfully installed" in out
    # pip keeps what is installed, and exits 0, when it can't reach the index for an upgrade
    unreached = code == 0 and any(n in out for n in NETWORK)
    if code != 0:
        network = network or any(n in out for n in NETWORK)
        problems.append(out.strip().splitlines()[-1] if out.strip() else "pip exited with code %d" % code)

still = unmet(reqs)
version = version_of(pkg["name"]) if pkg else None
if not still and (not problems or network):
    print("JOVIAN_PY_RESULT: " + json.dumps({"previous": previous, "version": version, "changed": changed, "offline": bool(problems) or unreached}), flush=True)
    sys.exit(0)
if network:
    fail("Could not reach the Python package index to install " + ", ".join(still or todo) + ".", "OFFLINE")
fail("Could not install " + ", ".join(still or todo) + ". " + " ".join(problems))
)PY";

        std::optional<std::string> after(const std::string& line, const char* prefix)
        {
            return line.starts_with(prefix) ? std::optional(line.substr(std::string(prefix).size())) : std::nullopt;
        }

        // A run's result, or the error it ended with.
        json resultOf(const PythonInstallRun& run, std::chrono::milliseconds timeout)
        {
            if (run.timedOut)
            {
                throw CallError(504, "Installing Python packages took longer than " + std::to_string((timeout.count() + 30'000) / 60'000) + " minutes and was stopped.");
            }
            if (!run.offline.empty()) throw CallError(503, run.offline, kPythonPackagesOffline);
            if (run.code == 0 && run.result) return *run.result;
            const std::string why = lastLines(run.other);
            throw CallError(500, !run.failure.empty() ? run.failure
                : "Installing Python packages failed (python exited with code " + std::to_string(run.code) + ")" + (why.empty() ? "" : ": " + why));
        }

        bool samePath(const std::string& a, const std::string& b)
        {
            auto normal = [](const std::string& path) {
                std::string result;
                for (char c : path)
                {
                    if (c == '\\') c = '/';
                    if (c == '/' && result.ends_with('/')) continue;
#if defined(_WIN32) || defined(__APPLE__)
                    if (static_cast<unsigned char>(c) < 0x80) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
#endif
                    result += c;
                }
                if (result.ends_with('/')) result.pop_back();
                return result;
            };
            return normal(a) == normal(b);
        }

        enum class Environment { Ready, Missing, Other };

        // Whether the environment is there for this Python, missing, or made from another one.
        Environment stateOf(const fs::path& python, const fs::path& venv)
        {
            std::ifstream file(venv / "pyvenv.cfg", std::ios::binary);
            const std::string home = venvHome({ std::istreambuf_iterator<char>(file), {} });
            if (home.empty()) return Environment::Missing;
            std::error_code ec;
            return fs::exists(venvPython(venv), ec) && samePath(home, python.parent_path().string()) ? Environment::Ready : Environment::Other;
        }
    }

    fs::path venvPython(const fs::path& venv)
    {
#ifdef _WIN32
        return venv / "Scripts" / "python.exe";
#else
        return venv / "bin" / "python";
#endif
    }

    std::string venvHome(const std::string& cfg)
    {
        std::string home;
        LineReader lines([&](const std::string& line) {
            const std::size_t equals = line.find('=');
            if (home.empty() && equals != std::string::npos && trimmed(line.substr(0, equals)) == "home") home = trimmed(line.substr(equals + 1));
        });
        lines.add(cfg);
        lines.finish();
        return home;
    }

    json pythonInstallArgs(const json& request)
    {
        json args = { { "requirements", request.value("requirements", json::array()) }, { "update", request.value("update", false) } };
        if (const std::string app = request.value("appDir", ""); !app.empty())
        {
            // requirements.txt wins: an app with both lists its runtime needs there
            std::error_code ec;
            if (const fs::path file = fs::path(app) / "requirements.txt"; fs::exists(file, ec)) args["requirementsFile"] = file.string();
            else if (const fs::path project = fs::path(app) / "pyproject.toml"; fs::exists(project, ec)) args["pyproject"] = project.string();
        }
        if (const std::string name = request.value("name", ""); !name.empty())
        {
            args["package"] = { { "name", name } };
            if (request.contains("minVersion")) args["package"]["version"] = request["minVersion"];
        }
        if (request.contains("index")) args["index"] = request["index"];
        return args;
    }

    PythonInstallRun runPythonInstallScript(const fs::path& python, const json& args, std::chrono::milliseconds timeout, const InstallReport& report)
    {
        PythonInstallRun run;
        LineReader lines([&](const std::string& line) {
            if (auto text = after(line, "JOVIAN_PY_ERROR: ")) run.failure = *text;
            else if (auto text = after(line, "JOVIAN_PY_OFFLINE: ")) run.offline = *text;
            else if (auto text = after(line, "JOVIAN_PY_PLAN: ")) run.replacing = json::parse(*text).value("replace", std::vector<std::string>());
            else if (auto text = after(line, "JOVIAN_PY_RESULT: "))
            {
                const json said = json::parse(*text);
                json result = { { "changed", said.value("changed", false) }, { "offline", said.value("offline", false) } };
                if (said.contains("previous") && said["previous"].is_string()) result["previousVersion"] = said["previous"];
                if (said.contains("version") && said["version"].is_string()) result["version"] = said["version"];
                run.result = std::move(result);
            }
            else if (auto text = after(line, "JOVIAN_PY: ")) report.output(*text);
            else if (const std::string plain = trimmed(line); !plain.empty()) keepLine(run.other, plain);
        });
        ProgramOptions options;
        options.env = { { "PYTHONNOUSERSITE", "1" }, { "PIP_DISABLE_PIP_VERSION_CHECK", "1" }, { "PYTHONIOENCODING", "utf-8" } };
        options.timeout = timeout;
        options.withErrors = true;
        options.onOutput = [&](const std::string& piece) { lines.add(piece); };
        options.cancelled = report.cancelled;
        const ProgramResult ended = runProgram(python, { "-c", kInstallScript, args.dump(-1, ' ', false, json::error_handler_t::replace) }, options);
        lines.finish();
        if (!ended.started) throw CallError(500, "Could not start " + python.string());
        if (!ended.timedOut && ended.code == -1 && report.cancelled()) throw CallError(503, "The install was cancelled", kCancelled);
        run.code = ended.code;
        run.timedOut = ended.timedOut;
        return run;
    }

    void ensurePythonEnvironment(const LibrarySessions* sessions, const json& request, const InstallReport& report)
    {
        const std::string python = request.value("python", ""), venv = request.value("venv", "");
        const Environment state = stateOf(python, venv);
        if (state == Environment::Ready) return;
        const bool again = state == Environment::Other;

        LibraryUse::Lease held;
        if (sessions && again)
        {
            held = holdWhenUnused(*sessions, libraryKey(venv), {}, false, report, [&](std::size_t users) {
                report.output("Waiting for " + sessionCount(users) + " using " + venv + " to end before re-creating it for " + python);
            });
        }
        else if (sessions) held = sessions->use.hold(libraryKey(venv));

        report.output(again ? "Re-creating " + venv + " for " + python : "Creating " + venv);
        fs::create_directories(fs::path(venv).parent_path());
        std::vector<std::string> args = { "-m", "venv" };
        if (again) args.push_back("--clear");
        args.push_back(venv);
        std::string last;
        LineReader lines([&](const std::string& line) { if (!trimmed(line).empty()) last = trimmed(line); });
        ProgramOptions options;
        options.timeout = 5min;
        options.withErrors = true;
        options.onOutput = [&](const std::string& piece) { lines.add(piece); };
        options.cancelled = [&] { report.cancelled(); return false; }; // half an environment is no use: it is finished
        const ProgramResult made = runProgram(python, args, options);
        lines.finish();
        if (made.code != 0)
        {
            throw CallError(500, "Could not create a Python virtual environment with " + python + (last.empty() ? "" : ": " + last) + " (on Debian/Ubuntu, install python3-venv).");
        }
    }

    json ensurePythonPackages(const LibrarySessions* sessions, const json& request, const InstallReport& report, const PythonInstallRunner& run)
    {
        const std::chrono::milliseconds timeout(request.value("timeoutMs", 30ll * 60'000));
        const std::string venv = request.value("venv", "");
        const fs::path python = venv.empty() ? fs::path(request.value("python", "")) : venvPython(venv);
        const std::string whenInUse = request.value("whenInUse", "wait");
        json args = pythonInstallArgs(request);
        // what is being replaced is finished, whoever still waits for it
        InstallReport toTheEnd = report;
        toTheEnd.cancelled = [&] { report.cancelled(); return false; };
        if (!sessions) return resultOf(run(python, args, timeout, toTheEnd), timeout);

        LibraryLock::Waiting waiting;
        waiting.cancelled = report.cancelled;
        waiting.onWait = [&] { report.output("Waiting for another process to finish installing Python packages into the environment"); };
        const auto lock = LibraryLock::take(venv, waiting);
        if (!lock) throw CallError(503, "The install was cancelled", kCancelled);

        LibraryUse::Lease held; // new sessions wait from when it is, until the end
        if (whenInUse != "proceed")
        {
            const std::string key = libraryKey(venv);
            held = sessions->use.hold(key);
            if (!sessions->usingIt(key, {}).empty())
            {
                held.reset();
                json planArgs = args;
                planArgs["planOnly"] = true;
                const PythonInstallRun plan = run(python, planArgs, timeout, report);
                // nothing to install, or why it can't be: the same outcome as the install itself
                if (plan.result || !plan.failure.empty() || !plan.offline.empty() || plan.timedOut || !plan.replacing) return resultOf(plan, timeout);
                if (!plan.replacing->empty())
                {
                    held = holdWhenUnused(*sessions, key, *plan.replacing, whenInUse == "defer", report, [&](std::size_t users) {
                        report.output("Waiting for " + sessionCount(users) + " using the environment to end before replacing " + listed(*plan.replacing));
                    });
                }
            }
            // else no session uses the environment: pip's plan (seconds, on the network) would find no one to wait for,
            // and new sessions stay held for the whole install, whatever it replaces
        }
        return resultOf(run(python, args, timeout, toTheEnd), timeout);
    }
}
