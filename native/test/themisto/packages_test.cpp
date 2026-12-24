// Installing packages: the library lock, who uses a library, and the steps of an R and a Python install, with the R
// session and pip replaced by what they would print.
#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "adrastea/guid.hpp"

#include "themisto/library_lock.hpp"
#include "themisto/program.hpp"
#include "themisto/python_packages.hpp"
#include "themisto/r_packages.hpp"

using namespace themisto;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using Names = std::vector<std::string>;

namespace
{
    int ownPid()
    {
#ifdef _WIN32
        return _getpid();
#else
        return static_cast<int>(getpid());
#endif
    }

    class PackagesTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            m_library = fs::temp_directory_path() / ("jovian-packages-" + adrastea::newGuid().toString());
            fs::create_directories(m_library);
            m_report.output = [this](const std::string& line) { m_lines.push_back(line); };
            m_report.progress = [this](const json& progress) { m_phases.push_back(progress.value("phase", "")); };
        }
        void TearDown() override
        {
            std::error_code ec;
            fs::remove_all(m_library, ec);
        }

        fs::path lockFile() const { return m_library / kLibraryLockFile; }
        void writeLock(const json& holder) const { std::ofstream(lockFile(), std::ios::binary) << holder.dump(); }
        std::size_t filesInLibrary() const { return static_cast<std::size_t>(std::distance(fs::directory_iterator(m_library), fs::directory_iterator())); }

        // Whether a session that wants to start now would have to wait.
        bool held() { return !m_use.start(libraryKey(m_library.string()), {}, [] { return true; }); }

        // Sessions on the library: who uses it, the first time it is asked, the second, ...; the last answer stays.
        LibrarySessions sessions(std::vector<Names> answers)
        {
            m_using = std::move(answers);
            return { m_use, [this](const std::string& library, const Names& packages) {
                EXPECT_EQ(library, libraryKey(m_library.string()));
                m_steps.push_back(held() ? "ask, held" : "ask");
                m_askedAbout = packages;
                const Names now = m_using.empty() ? Names() : m_using.front();
                if (m_using.size() > 1) m_using.erase(m_using.begin());
                return now;
            } };
        }

        fs::path m_library;
        LibraryUse m_use;
        std::vector<Names> m_using;
        Names m_steps, m_askedAbout, m_lines, m_phases;
        InstallReport m_report;
    };

    template <typename Call>
    CallError failureOf(Call call)
    {
        try { call(); }
        catch (const CallError& e) { return e; }
        ADD_FAILURE() << "it did not fail";
        return CallError(0, "");
    }
}

// ---- LibraryUse ----

TEST(LibraryUseTest, SessionsAndInstallsSeeEachOther)
{
    LibraryUse use;
    auto starting = use.start("lib", {}, {});
    EXPECT_EQ(use.starting("lib"), 1);
    starting.reset();
    EXPECT_EQ(use.starting("lib"), 0);

    auto hold = use.hold("lib");
    std::atomic<bool> waited = false, started = false;
    std::thread session([&] {
        auto lease = use.start("lib", [&] { waited = true; }, {});
        started = true;
    });
    EXPECT_NE(use.start("another", {}, {}), nullptr);
    std::this_thread::sleep_for(100ms);
    EXPECT_TRUE(waited);
    EXPECT_FALSE(started);
    hold.reset();
    session.join();
    EXPECT_TRUE(started);
}

TEST(LibraryUseTest, PathsAreComparedInOneForm)
{
    EXPECT_EQ(libraryKey(""), "");
    EXPECT_EQ(libraryKey("some/lib/"), libraryKey("some/other/../lib"));
#ifdef _WIN32
    EXPECT_EQ(libraryKey("C:\\Libs\\R"), libraryKey("c:/libs/r/"));
#endif
    EXPECT_EQ(splitPathList(joinPathList({ "a", "b" })), Names({ "a", "b" }));
    EXPECT_EQ(splitPathList(""), Names());
}

// ---- LibraryLock ----

using LibraryLockTest = PackagesTest;

TEST_F(LibraryLockTest, TheSecondWaitsForTheFirst)
{
    LibraryLock::Waiting waiting;
    waiting.lookEvery = 100ms;
    // shorter than it is held: a live install refreshes its lock, and is not taken for a crashed one
    waiting.stale = 400ms;
    auto first = LibraryLock::take(m_library, waiting);
    ASSERT_TRUE(first);
    EXPECT_TRUE(fs::exists(lockFile()));
    std::atomic<bool> waited = false, second = false;
    std::thread other([&] {
        LibraryLock::Waiting theirs = waiting;
        theirs.onWait = [&] { waited = true; };
        auto lock = LibraryLock::take(m_library, theirs);
        second = true;
    });
    std::this_thread::sleep_for(1300ms);
    EXPECT_TRUE(waited);
    EXPECT_FALSE(second);
    first.reset();
    other.join();
    EXPECT_TRUE(second);
    EXPECT_FALSE(fs::exists(lockFile()));
}

TEST_F(LibraryLockTest, OneNotRefreshedIsTakenOver)
{
    // its pid is a running process: it went to another
    writeLock({ { "pid", ownPid() }, { "token", "someone-else" } });
    fs::last_write_time(lockFile(), fs::file_time_type::clock::now() - 10min);
    bool waited = false;
    LibraryLock::Waiting waiting;
    waiting.onWait = [&] { waited = true; };
    auto lock = LibraryLock::take(m_library, waiting);
    EXPECT_FALSE(waited);
    lock.reset();
    EXPECT_EQ(filesInLibrary(), 0u) << "nothing left beside it";
}

TEST_F(LibraryLockTest, OneOfAProcessThatIsGoneIsTakenOver)
{
    writeLock({ { "pid", (1 << 22) + 7 } }); // above the usual pid range
    bool waited = false;
    LibraryLock::Waiting waiting;
    waiting.onWait = [&] { waited = true; };
    EXPECT_TRUE(LibraryLock::take(m_library, waiting));
    EXPECT_FALSE(waited);
}

TEST_F(LibraryLockTest, GivingBackLeavesALockThatIsAnothers)
{
    auto lock = LibraryLock::take(m_library, {});
    writeLock({ { "pid", ownPid() }, { "token", "the-new-holder" } }); // as if this one had looked dead
    lock.reset();
    EXPECT_TRUE(fs::exists(lockFile()));
}

TEST_F(LibraryLockTest, WaitingCanBeCancelled)
{
    auto lock = LibraryLock::take(m_library, {});
    LibraryLock::Waiting waiting;
    waiting.cancelled = [] { return true; };
    EXPECT_FALSE(LibraryLock::take(m_library, waiting));
}

// ---- programs ----

TEST(LineReaderTest, GivesWholeLinesWhateverThePieces)
{
    Names got;
    LineReader lines([&](const std::string& line) { got.push_back(line); });
    lines.add("one\r\ntw");
    lines.add("o\n\nthree");
    EXPECT_EQ(got, Names({ "one", "two", "" }));
    lines.finish();
    lines.finish();
    EXPECT_EQ(got, Names({ "one", "two", "", "three" }));
}

TEST(RunProgramTest, GivesOutputExitCodeAndEnvironment)
{
#ifdef _WIN32
    const fs::path shell = std::getenv("ComSpec");
    const Names say = { "/c", "echo %JOVIAN_TEST_VALUE%& exit 3" }, wait = { "/c", "ping -n 30 127.0.0.1 >nul" };
#else
    const fs::path shell = "/bin/sh";
    const Names say = { "-c", "echo $JOVIAN_TEST_VALUE; exit 3" }, wait = { "-c", "exec sleep 30" };
#endif
    ProgramOptions options;
    options.env = { { "JOVIAN_TEST_VALUE", "gr\xc3\xbc\xc3\x9f" "e" } };
    std::string output;
    options.onOutput = [&](const std::string& piece) { output += piece; };
    const auto said = runProgram(shell, say, options);
    EXPECT_TRUE(said.started);
    EXPECT_EQ(said.code, 3);
#ifndef _WIN32 // cmd writes in the console's own code page
    EXPECT_EQ(trimmed(output), "gr\xc3\xbc\xc3\x9f" "e");
#else
    EXPECT_TRUE(output.starts_with("gr")) << output;
#endif

    options.timeout = 200ms;
    EXPECT_TRUE(runProgram(shell, wait, options).timedOut);
    options.timeout = 20s;
    options.cancelled = [] { return true; };
    const auto stopped = runProgram(shell, wait, options);
    EXPECT_FALSE(stopped.timedOut);
    EXPECT_EQ(stopped.code, -1);
    EXPECT_FALSE(runProgram(fs::path("no") / "such" / "program", {}, {}).started);
}

// ---- how far an R install has got ----

namespace
{
    std::vector<json> follow(const std::vector<std::pair<std::string, bool>>& lines)
    {
        std::vector<json> statuses;
        RInstallProgress progress([&](const json& status) { statuses.push_back(status); });
        for (const auto& [line, fromScript] : lines) progress.line(line, fromScript);
        return statuses;
    }
    json installing(int done, int total, const char* current) { return { { "phase", "installing" }, { "done", done }, { "total", total }, { "current", current } }; }
    json downloading(int total) { return { { "phase", "downloading" }, { "done", 0 }, { "total", total } }; }
    std::string quoted(const std::string& name) { return "\xe2\x80\x98" + name + "\xe2\x80\x99"; }
}

TEST(RInstallProgressTest, WindowsBinaries)
{
    const std::string unpacked = " successfully unpacked and MD5 sums checked";
    EXPECT_EQ(follow({ { "Checking the repositories", true }, { "Installing cli, glue, rlang", true },
                       { "package " + quoted("cli") + unpacked, false }, { "package " + quoted("glue") + unpacked, false },
                       { "package " + quoted("glue") + unpacked, false }, // said twice: counted once
                       { "package " + quoted("rlang") + unpacked, false } }),
              std::vector<json>({ { { "phase", "checking" } }, downloading(3), installing(1, 3, "cli"), installing(2, 3, "glue"), installing(3, 3, "rlang") }));
}

TEST(RInstallProgressTest, SourceBuilds)
{
    EXPECT_EQ(follow({ { "Installing data.table, sf", true }, { "* installing *source* package " + quoted("data.table") + " ...", false },
                       { "gcc -I\"/usr/share/R/include\" -c assign.c -o assign.o", false }, { "* DONE (data.table)", false },
                       { "begin installing package " + quoted("sf"), false }, { "* DONE (sf)", false } }),
              std::vector<json>({ downloading(2), installing(0, 2, "data.table"), installing(1, 2, "data.table"), installing(1, 2, "sf"), installing(2, 2, "sf") }));
}

TEST(RInstallProgressTest, RetriesKeepTheCount)
{
    EXPECT_EQ(follow({ { "Installing a, b", true }, { "package 'a' successfully unpacked and MD5 sums checked", false },
                       { "Some downloads did not finish: trying again", true }, { "Content type 'application/zip' length 1024 bytes", false } }),
              std::vector<json>({ downloading(2), installing(1, 2, "a"), { { "phase", "retrying" }, { "done", 1 }, { "total", 2 } } }));
    EXPECT_TRUE(follow({ { "Installing packages into the library", false } }).empty()) << "a line of R's is not the script's";
}

// ---- an R install ----

class REnsureTest : public PackagesTest
{
protected:
    // A packages session that answers .jv.pkg.ensure() with these lines (in two pieces, a line split across them).
    json ensure(std::vector<Names> users, const std::string& plan, const std::string& install, json request)
    {
        request["libraries"] = { m_library.string() };
        const RInstallHost host{
            sessions(std::move(users)),
            [=, this](const std::string& code, const KernelWait& wait) {
                m_code = code;
                const bool planning = code.find("plan_only = TRUE") != std::string::npos;
                m_steps.push_back(std::string(planning ? "plan" : "install") + (held() ? ", held" : ""));
                EXPECT_TRUE(fs::exists(lockFile()));
                const std::string text = planning ? plan : install;
                wait.onText(text.substr(0, text.size() / 2));
                wait.onTick();
                wait.onText(text.substr(text.size() / 2));
                return json{ { "status", "ok" } };
            },
            [this](const std::string&) { m_steps.push_back("stop helpers"); }
        };
        struct After
        {
            REnsureTest& test;
            ~After()
            {
                EXPECT_FALSE(test.held()) << "given back, however it ends";
                EXPECT_FALSE(fs::exists(test.lockFile()));
            }
        } after{ *this };
        return ensureRPackage(host, request, m_report);
    }
    std::string m_code;
};

TEST_F(REnsureTest, NothingToInstallIsOneCall)
{
    fs::create_directories(m_library / "00LOCK-cli"); // left by an install that stopped half way
    const json result = ensure({ { "app" } }, "JOVIAN_PKG_RESULT: 1.8.1 1.8.1 - online\n", "", { { "name", "glue" }, { "repos", { "https://x.example" } } });
    EXPECT_EQ(result, json({ { "previousVersion", "1.8.1" }, { "version", "1.8.1" }, { "installed", json::array() }, { "offline", false } }));
    EXPECT_EQ(m_steps, Names({ "plan" }));
    EXPECT_EQ(filesInLibrary(), 0u);
    EXPECT_TRUE(m_code.starts_with("base::as.environment(\"tools:jovian\")$.jv.pkg.ensure(\"glue\", min_version = \"\", update = FALSE, optional = TRUE, repos = c(\"https://x.example\")")) << m_code;
}

TEST_F(REnsureTest, ReplacingWaitsForTheSessionsThenHoldsNewOnesBack)
{
    const json result = ensure({ { "app" }, {} }, "JOVIAN_PKG_PLAN: glue,cli glue\n",
        "JOVIAN_PKG: Installing glue, cli\npackage 'glue' successfully unpacked and MD5 sums checked\nJOVIAN_PKG_RESULT: 1.7.0 1.8.1 glue,cli online",
        { { "name", "glue" }, { "update", true } });
    EXPECT_EQ(result["installed"], json({ "glue", "cli" }));
    // held before who uses it is asked (a session starting in between is seen, or waits), and for the install
    EXPECT_EQ(m_steps, Names({ "plan", "ask, held", "ask, held", "stop helpers", "install, held" }));
    EXPECT_EQ(m_askedAbout, Names({ "glue" })) << "what would be replaced, not the whole install";
    EXPECT_EQ(m_phases, Names({ "waiting", "downloading", "installing" }));
    EXPECT_EQ(m_lines, Names({ "Waiting for 1 session using glue to end before replacing it", "Installing glue, cli" }));
}

TEST_F(REnsureTest, DeferInstallsNothingAndProceedAsksNoOne)
{
    const std::string plan = "JOVIAN_PKG_PLAN: glue,cli glue\n", done = "JOVIAN_PKG_RESULT: 1.7.0 1.8.1 glue,cli online\n";
    const CallError error = failureOf([&] { ensure({ { "app" } }, plan, done, { { "name", "glue" }, { "whenInUse", "defer" } }); });
    EXPECT_EQ(error.name, kPackagesInUse);
    EXPECT_EQ(error.sessions, Names({ "app" }));
    EXPECT_STREQ(error.what(), "glue can't be replaced while 1 session uses it");
    EXPECT_EQ(m_steps, Names({ "plan", "ask, held" }));

    m_steps.clear();
    ensure({ { "app" } }, plan, done, { { "name", "glue" }, { "whenInUse", "proceed" } });
    EXPECT_EQ(m_steps, Names({ "install" }));
}

TEST_F(REnsureTest, InstallingWhatIsMissingWaitsForNoOne)
{
    const json result = ensure({ { "app" } }, "JOVIAN_PKG_PLAN: glue -\n", "JOVIAN_PKG_RESULT: NA 1.8.1 glue online\n", { { "name", "glue" } });
    EXPECT_FALSE(result.contains("previousVersion"));
    EXPECT_EQ(m_steps, Names({ "plan", "install" }));
}

TEST_F(REnsureTest, FailuresSayWhy)
{
    const CallError offline = failureOf([&] { ensure({}, "JOVIAN_PKG_OFFLINE: Could not reach https://x.example.\n", "", { { "name", "glue" } }); });
    EXPECT_EQ(offline.name, kRPackagesOffline);
    EXPECT_STREQ(offline.what(), "Could not reach https://x.example.");
    EXPECT_STREQ(failureOf([&] { ensure({}, "JOVIAN_PKG_PLAN: glue -\n", "JOVIAN_PKG_ERROR: Could not install glue.\n", { { "name", "glue" } }); }).what(), "Could not install glue.");
    EXPECT_STREQ(failureOf([&] { ensure({}, "JOVIAN_PKG_PLAN: glue -\n", "gcc ...\nError in x: no\nmore\n", { { "name", "glue" } }); }).what(),
                 "Installing glue failed: Error in x: no | more");
}

TEST_F(REnsureTest, WaitingEndsWhenNobodyWaitsForIt)
{
    m_report.cancelled = [this] { return !m_steps.empty() && m_steps.back() == "ask, held"; };
    EXPECT_EQ(failureOf([&] { ensure({ { "app" } }, "JOVIAN_PKG_PLAN: glue glue\n", "", { { "name", "glue" } }); }).name, kCancelled);
    EXPECT_EQ(m_steps, Names({ "plan", "ask, held" }));
}

// ---- a Python install ----

TEST(PythonPackagesTest, TheHomeAnEnvironmentWasMadeFrom)
{
    EXPECT_EQ(venvHome("home = C:\\Python312\r\ninclude-system-site-packages = false\r\n"), "C:\\Python312");
    EXPECT_EQ(venvHome("version = 3.12.1\n"), "");
}

class PythonEnsureTest : public PackagesTest
{
protected:
    json ensure(std::vector<Names> users, const PythonInstallRun& plan, const PythonInstallRun& install, json request)
    {
        request["venv"] = m_library.string();
        const LibrarySessions host = sessions(std::move(users));
        return ensurePythonPackages(&host, request, m_report, [&](const fs::path& python, const json& args, std::chrono::milliseconds, const InstallReport&) {
            EXPECT_EQ(python, venvPython(m_library));
            const bool planning = args.value("planOnly", false);
            m_steps.push_back(std::string(planning ? "plan" : "install") + (held() ? ", held" : ""));
            return planning ? plan : install;
        });
    }
    static PythonInstallRun planOf(Names replacing)
    {
        PythonInstallRun run;
        run.code = 0;
        run.replacing = std::move(replacing);
        return run;
    }
    static PythonInstallRun done()
    {
        PythonInstallRun run;
        run.code = 0;
        run.result = { { "version", "1.17.0" }, { "changed", true }, { "offline", false } };
        return run;
    }
};

TEST_F(PythonEnsureTest, TheScriptsArguments)
{
    EXPECT_EQ(pythonInstallArgs({ { "requirements", { "shiny>=1.0" } }, { "name", "mypkg" }, { "minVersion", "1.2" }, { "index", "https://me.example/simple" }, { "update", true } }),
              json({ { "requirements", { "shiny>=1.0" } }, { "package", { { "name", "mypkg" }, { "version", "1.2" } } }, { "index", "https://me.example/simple" }, { "update", true } }));
    std::ofstream(m_library / "pyproject.toml") << "[project]\n";
    const json app = { { "appDir", m_library.string() } };
    EXPECT_EQ(pythonInstallArgs(app)["pyproject"], (m_library / "pyproject.toml").string());
    std::ofstream(m_library / "requirements.txt") << "six\n";
    EXPECT_EQ(pythonInstallArgs(app)["requirementsFile"], (m_library / "requirements.txt").string());
    EXPECT_FALSE(pythonInstallArgs(app).contains("pyproject"));
}

TEST_F(PythonEnsureTest, NothingToInstallIsOneRun)
{
    EXPECT_EQ(ensure({ { "notebook" } }, done(), {}, { { "name", "six" } }), *done().result);
    EXPECT_EQ(m_steps, Names({ "ask, held", "plan" }));
    EXPECT_FALSE(fs::exists(lockFile()));
}

TEST_F(PythonEnsureTest, ReplacingWaitsForTheSessionsThenHoldsNewOnesBack)
{
    EXPECT_EQ(ensure({ { "notebook" }, { "notebook" }, {} }, planOf({ "six" }), done(), { { "name", "six" }, { "update", true } }), *done().result);
    EXPECT_EQ(m_steps, Names({ "ask, held", "plan", "ask, held", "ask, held", "install, held" }));
    EXPECT_EQ(m_lines, Names({ "Waiting for 1 session using the environment to end before replacing six" }));
    EXPECT_FALSE(held());
}

TEST_F(PythonEnsureTest, WhoIsWaitedFor)
{
    // only what is missing: no one
    ensure({ { "notebook" } }, planOf({}), done(), { { "requirements", { "plotly" } } });
    EXPECT_EQ(m_steps, Names({ "ask, held", "plan", "install" }));
    // no session on the environment: no plan, new sessions held for the whole install
    m_steps.clear();
    ensure({}, {}, done(), { { "requirements", { "plotly" } } });
    EXPECT_EQ(m_steps, Names({ "ask, held", "install, held" }));
    m_steps.clear();
    ensure({ { "notebook" } }, {}, done(), { { "name", "six" }, { "whenInUse", "proceed" } });
    EXPECT_EQ(m_steps, Names({ "install" }));
    m_steps.clear();
    const CallError error = failureOf([&] { ensure({ { "notebook" } }, planOf({ "six" }), done(), { { "name", "six" }, { "whenInUse", "defer" } }); });
    EXPECT_EQ(error.name, kPackagesInUse);
    EXPECT_EQ(error.sessions, Names({ "notebook" }));
    EXPECT_EQ(m_steps, Names({ "ask, held", "plan", "ask, held" }));
}

TEST_F(PythonEnsureTest, FailuresSayWhy)
{
    PythonInstallRun offline;
    offline.offline = "Could not reach the Python package index to install six.";
    offline.code = 1;
    // the plan (a session on the environment) and the install (none) end the same way
    EXPECT_EQ(failureOf([&] { ensure({ { "notebook" } }, offline, {}, { { "name", "six" } }); }).name, kPythonPackagesOffline);
    EXPECT_EQ(failureOf([&] { ensure({}, {}, offline, { { "name", "six" } }); }).name, kPythonPackagesOffline);
    PythonInstallRun failed;
    failed.code = 2;
    failed.other = { "a", "b" };
    EXPECT_STREQ(failureOf([&] { ensure({}, {}, failed, { { "name", "six" } }); }).what(), "Installing Python packages failed (python exited with code 2): a | b");
    failed.timedOut = true;
    EXPECT_STREQ(failureOf([&] { ensure({}, {}, failed, { { "name", "six" }, { "timeoutMs", 120'000 } }); }).what(), "Installing Python packages took longer than 2 minutes and was stopped.");
}

TEST_F(PythonEnsureTest, AnEnvironmentMadeFromThisPythonIsLeftAlone)
{
    const fs::path python = m_library / "base" / "python.exe";
    std::ofstream(m_library / "pyvenv.cfg") << "home = " << python.parent_path().string() << "\n";
    fs::create_directories(venvPython(m_library).parent_path());
    std::ofstream(venvPython(m_library)) << "";
    const LibrarySessions host = sessions({ { "notebook" } });
    ensurePythonEnvironment(&host, { { "python", python.string() }, { "venv", m_library.string() } }, m_report);
    EXPECT_TRUE(m_steps.empty());
    EXPECT_TRUE(m_lines.empty());
}
