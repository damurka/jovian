// Finding R, Python and Stata (themisto/runtimes.hpp), on made-up machines:
// each platform's rules are tested on every platform, and nothing here
// touches the real one.
#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "themisto/runtimes.hpp"

using namespace themisto;

namespace
{
    using Strings = std::vector<std::string>;

    struct Fake
    {
        std::string platform = "linux";
        std::map<std::string, std::string> env;
        // "command first-argument" (Python: the command alone, or "py -3") -> what it prints
        std::map<std::string, Strings> programs;
        std::map<std::string, Strings> dirs;
        std::set<std::string> files;
        std::map<std::string, std::string> texts;
        std::map<std::string, std::string> links;
        // "HKLM\key" -> its subkeys; "HKLM\key|value" -> its text
        std::map<std::string, Strings> keys;
        std::map<std::string, std::string> values;

        std::mutex mutex;
        Strings ran;

        Machine machine()
        {
            Machine m;
            m.platform = platform;
            m.env = [this](const std::string& name) { return env.count(name) ? env[name] : std::string(); };
            m.run = [this](const std::string& command, const Strings& args) {
                std::lock_guard<std::mutex> lock(mutex); // Pythons are asked at the same time
                std::string key = command;
                for (const std::string& arg : args)
                {
                    if (arg == "-c") break;
                    key += " " + arg;
                }
                ran.push_back(key);
                return programs.count(key) ? programs[key] : Strings();
            };
            m.listDir = [this](const std::string& dir) { return dirs.count(dir) ? dirs[dir] : Strings(); };
            m.exists = [this](const std::string& path) { return files.count(path) > 0; };
            m.readFile = [this](const std::string& path) { return texts.count(path) ? std::optional(texts[path]) : std::nullopt; };
            m.realpath = [this](const std::string& path) { return links.count(path) ? links[path] : path; };
            m.registryKeys = [this](const std::string& hive, const std::string& key) { return keys.count(hive + "\\" + key) ? keys[hive + "\\" + key] : Strings(); };
            m.registryValue = [this](const std::string& hive, const std::string& key, const std::string& value) {
                const std::string name = hive + "\\" + key + "|" + value;
                return values.count(name) ? values[name] : std::string();
            };
            return m;
        }

        Strings homes(RuntimeKind kind)
        {
            Strings result;
            for (const Installation& installation : listInstallations(kind, machine())) result.push_back(installation.home);
            return result;
        }

        std::string home(RuntimeKind kind)
        {
            const auto installation = defaultInstallation(kind, machine());
            return installation ? installation->home : "";
        }
    };

    const std::string kUninstall = R"(SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall)";
}

TEST(RuntimesTest, ComparesVersions)
{
    EXPECT_GT(compareVersions("4.10.1", "4.9.3"), 0);
    EXPECT_GT(compareVersions("4.6.0", "4.6"), 0);
    EXPECT_EQ(compareVersions("4.6.0", "4.6.0"), 0);
    EXPECT_LT(compareVersions("4.3-arm64", "4.5-arm64"), 0);
}

// ---- R ----

TEST(RuntimesTest, RHomeIsTakenAsGivenAndNothingIsRun)
{
    Fake fake;
    fake.env["R_HOME"] = "/opt/R";
    fake.programs["R RHOME"] = { "/usr/lib/R" };
    fake.files = { "/usr/lib/R/library/base" };
    EXPECT_EQ(fake.home(RuntimeKind::R), "/opt/R");
    EXPECT_TRUE(fake.ran.empty());
}

TEST(RuntimesTest, AsksTheRThatIsOnPath)
{
    Fake fake;
    fake.programs["R RHOME"] = { "WARNING: ignoring environment value of R_HOME", "/usr/lib/R" };
    fake.files = { "/usr/lib/R/library/base" };
    EXPECT_EQ(fake.home(RuntimeKind::R), "/usr/lib/R");
}

TEST(RuntimesTest, ReadsWhatRsInstallerRecordedAndSkipsWhatIsGone)
{
    Fake fake;
    fake.platform = "win32";
    fake.values[R"(HKLM\SOFTWARE\R-core\R|InstallPath)"] = R"(D:\R\R-4.1.0)"; // uninstalled since
    fake.keys[R"(HKLM\SOFTWARE\R-core\R)"] = { "4.4.1", "4.5.0" };
    fake.values[R"(HKLM\SOFTWARE\R-core\R\4.4.1|InstallPath)"] = R"(D:\R\R-4.4.1)";
    fake.values[R"(HKLM\SOFTWARE\R-core\R\4.5.0|InstallPath)"] = R"(D:\R\R-4.5.0)";
    fake.files = { R"(D:\R\R-4.4.1\library\base)", R"(D:\R\R-4.5.0\library\base)" };
    EXPECT_EQ(fake.homes(RuntimeKind::R), (Strings{ R"(D:\R\R-4.4.1)", R"(D:\R\R-4.5.0)" }));
}

TEST(RuntimesTest, FindsRInTheUsualPlacesTheNewestFirst)
{
    Fake windows;
    windows.platform = "win32";
    windows.env["ProgramFiles"] = R"(C:\Program Files)";
    windows.dirs[R"(C:\Program Files\R)"] = { "R-4.9.3", "R-4.10.1", "Rtools" };
    windows.files = { R"(C:\Program Files\R\R-4.9.3\library\base)", R"(C:\Program Files\R\R-4.10.1\library\base)" };
    EXPECT_EQ(windows.homes(RuntimeKind::R), (Strings{ R"(C:\Program Files\R\R-4.10.1)", R"(C:\Program Files\R\R-4.9.3)" }));

    Fake linux;
    linux.dirs["/opt/R"] = { "4.5.2", "4.6.0" };
    linux.files = { "/opt/R/4.6.0/lib/R/library/base", "/usr/lib/R/library/base" };
    EXPECT_EQ(linux.homes(RuntimeKind::R), (Strings{ "/opt/R/4.6.0/lib/R", "/usr/lib/R" }));

    Fake mac;
    const std::string framework = "/Library/Frameworks/R.framework";
    mac.platform = "darwin";
    mac.dirs[framework + "/Versions"] = { "4.3-arm64", "4.5-arm64", "Current" };
    for (const char* dir : { "/Resources", "/Versions/4.3-arm64/Resources", "/Versions/4.5-arm64/Resources" }) mac.files.insert(framework + dir + "/library/base");
    mac.links[framework + "/Resources"] = framework + "/Versions/4.5-arm64/Resources";
    EXPECT_EQ(mac.homes(RuntimeKind::R), (Strings{ framework + "/Resources", framework + "/Versions/4.3-arm64/Resources" }));
}

TEST(RuntimesTest, AnRReachedTwoWaysIsListedOnceWithItsOwnVersion)
{
    Fake fake;
    fake.platform = "win32";
    fake.env["ProgramFiles"] = R"(C:\Program Files)";
    fake.programs["R RHOME"] = { R"(C:\PROGRA~1\R\R-46~1.0)" };
    fake.dirs[R"(C:\Program Files\R)"] = { "R-4.6.0" };
    fake.files = { R"(C:\PROGRA~1\R\R-46~1.0\library\base)", R"(C:\Program Files\R\R-4.6.0\library\base)" };
    fake.links[R"(C:\PROGRA~1\R\R-46~1.0)"] = R"(c:\program files\R\R-4.6.0)";
    fake.texts[R"(C:\PROGRA~1\R\R-46~1.0\library\base\DESCRIPTION)"] = "Package: base\r\nVersion: 4.6.0\r\nPriority: base\r\n";
    const auto found = listInstallations(RuntimeKind::R, fake.machine());
    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(found[0].version, "4.6.0");
    EXPECT_EQ(found[0].label, "R 4.6.0");
    EXPECT_EQ(found[0].source, "path");
}

TEST(RuntimesTest, WithNothingInstalledNothingIsFound)
{
    for (const char* platform : { "win32", "darwin", "linux" })
    {
        Fake fake;
        fake.platform = platform;
        for (RuntimeKind kind : { RuntimeKind::R, RuntimeKind::Python, RuntimeKind::Stata })
        {
            EXPECT_EQ(fake.home(kind), "");
            EXPECT_TRUE(findRuntimes(kind, "", "", fake.machine())["chosen"].is_null());
        }
        EXPECT_EQ(findArk(fake.machine()), "");
    }
}

// ---- Python ----

TEST(RuntimesTest, PythonsBasePrefixIsItsHomeNotAVenvs)
{
    Fake fake;
    fake.programs["python3"] = { "/usr|3.12.1|/work/venv/bin/python3|1|/work/venv" };
    fake.files = { "/usr" };
    const auto python = defaultInstallation(RuntimeKind::Python, fake.machine());
    ASSERT_TRUE(python);
    EXPECT_EQ(python->home, "/usr");
    EXPECT_EQ(python->version, "3.12.1");
    EXPECT_EQ(pythonOnPath(fake.machine())->prefix, "/work/venv");
}

TEST(RuntimesTest, TheLaunchersDefaultComesFirstThenPathThenTheOthersItKnows)
{
    Fake fake;
    fake.platform = "win32";
    fake.programs["py -3"] = { R"(C:\Py312|3.12.10|C:\Py312\python.exe|1|C:\Py312)" };
    fake.programs["python"] = { R"(C:\Py314|3.14.5|C:\Py314\python.exe|1|C:\Py314)" };
    fake.programs["py -0p"] = { R"(-V:3.12[-64] *   C:\Py312\python.exe)", R"(-V:3.11[-64]     C:\Py311\python.exe)", R"(-3.10-64 *  C:\Py310\python.exe)" };
    fake.programs[R"(C:\Py312\python.exe)"] = fake.programs["py -3"];
    fake.programs[R"(C:\Py311\python.exe)"] = { R"(C:\Py311|3.11.9|C:\Py311\python.exe|1|C:\Py311)" };
    fake.programs[R"(C:\Py310\python.exe)"] = { R"(C:\Py310|3.10.4|C:\Py310\python.exe|1|C:\Py310)" };
    fake.files = { R"(C:\Py310)", R"(C:\Py311)", R"(C:\Py312)", R"(C:\Py314)" };
    EXPECT_EQ(fake.homes(RuntimeKind::Python), (Strings{ R"(C:\Py312)", R"(C:\Py314)", R"(C:\Py311)", R"(C:\Py310)" }));
}

TEST(RuntimesTest, FindsPyenvAndCondaPythonsOutsidePath)
{
    Fake fake;
    fake.env = { { "HOME", "/home/me" }, { "CONDA_PREFIX", "/srv/conda" } };
    fake.dirs = { { "/home/me/.pyenv/versions", { "3.11.4" } }, { "/home/me/miniconda3/envs", { "stats" } } };
    for (const char* prefix : { "/home/me/.pyenv/versions/3.11.4", "/home/me/miniconda3", "/home/me/miniconda3/envs/stats", "/srv/conda" })
    {
        const std::string home = prefix;
        fake.files.insert({ home, home + "/bin/python3" });
        fake.programs[home + "/bin/python3"] = { home + "|3.11.4|" + home + "/bin/python3|1|" + home };
    }
    EXPECT_EQ(fake.homes(RuntimeKind::Python),
              (Strings{ "/home/me/.pyenv/versions/3.11.4", "/home/me/miniconda3", "/home/me/miniconda3/envs/stats", "/srv/conda" }));
}

TEST(RuntimesTest, APythonWithoutItsLibraryIsListedButNotPreferredAndTheStoresAliasIsSkipped)
{
    Fake fake;
    fake.platform = "win32";
    fake.programs["python3"] = { R"(C:\Store|3.13.0|C:\Users\me\AppData\Local\Microsoft\WindowsApps\python3.exe|1|C:\Store)" };
    fake.programs["python"] = { R"(C:\Static|3.12.0|C:\Static\python.exe|0|C:\Static)" };
    fake.programs["py -0p"] = { R"(-V:3.11 *   C:\Py311\python.exe)" };
    fake.programs[R"(C:\Py311\python.exe)"] = { R"(C:\Py311|3.11.9|C:\Py311\python.exe|1|C:\Py311)" };
    fake.files = { R"(C:\Store)", R"(C:\Static)", R"(C:\Py311)" };
    const auto found = listInstallations(RuntimeKind::Python, fake.machine());
    ASSERT_EQ(found.size(), 2u);
    EXPECT_EQ(found[0].home, R"(C:\Static)");
    EXPECT_FALSE(found[0].usable);
    EXPECT_NE(found[0].problem.find("shared library"), std::string::npos);
    EXPECT_EQ(fake.home(RuntimeKind::Python), R"(C:\Py311)");
}

TEST(RuntimesTest, PythonHomeIsAskedThroughItsInterpreterOrListedAsItIs)
{
    Fake fake;
    fake.env["PYTHONHOME"] = "/opt/python";
    EXPECT_EQ(fake.homes(RuntimeKind::Python), Strings{}); // not there
    fake.files = { "/opt/python" };
    EXPECT_EQ(fake.homes(RuntimeKind::Python), Strings{ "/opt/python" });
    fake.files.insert("/opt/python/bin/python3");
    fake.programs["/opt/python/bin/python3"] = { "/opt/python|3.13.1|/opt/python/bin/python3|1|/opt/python" };
    EXPECT_EQ(listInstallations(RuntimeKind::Python, fake.machine())[0].version, "3.13.1");
}

// ---- Stata ----

TEST(RuntimesTest, StatasComeLicensedFirstThenNewestThenStataNow)
{
    Fake fake;
    fake.platform = "win32";
    fake.env["ProgramFiles"] = R"(C:\Program Files (x86))"; // a 32-bit process
    fake.env["ProgramW6432"] = R"(C:\Program Files)";
    fake.dirs[R"(C:\Program Files)"] = { "Stata16", "Stata17", "Stata18", "StataNow18", "StataNow19", "Statistics" };
    for (const char* name : { "Stata17", "Stata18", "StataNow18" })
    {
        fake.files.insert(R"(C:\Program Files\)" + std::string(name) + R"(\stata.lic)");
        fake.files.insert(R"(C:\Program Files\)" + std::string(name) + R"(\se-64.dll)");
    }
    fake.files.insert(R"(C:\Program Files\StataNow18\mp-64.dll)");
    fake.files.insert(R"(C:\Program Files\StataNow19\mp-64.dll)");
    fake.files.insert(R"(C:\Program Files\Statistics\mp-64.dll)");
    const auto found = listInstallations(RuntimeKind::Stata, fake.machine());
    Strings labels;
    for (const Installation& stata : found) labels.push_back(stata.label);
    ASSERT_EQ(labels, (Strings{ "StataNow 18", "Stata 18", "Stata 17", "StataNow 19" })); // Stata 16 has no library
    EXPECT_EQ(found[0].editions, (Strings{ "mp", "se" }));
    EXPECT_FALSE(found[3].usable);
    EXPECT_NE(found[3].problem.find("licence"), std::string::npos);
}

TEST(RuntimesTest, FindsAStataItsInstallerPutElsewhereOnce)
{
    Fake fake;
    fake.platform = "win32";
    fake.keys["HKLM\\" + kUninstall] = { "{A}", "{B}", "{C}" };
    fake.values["HKLM\\" + kUninstall + "\\{A}|DisplayName"] = "Stata Tools for Excel";
    fake.values["HKLM\\" + kUninstall + "\\{A}|InstallLocation"] = R"(D:\Tools)";
    fake.values["HKLM\\" + kUninstall + "\\{B}|DisplayName"] = "StataNow19";
    fake.values["HKLM\\" + kUninstall + "\\{B}|InstallLocation"] = R"(D:\Apps\S19\)";
    fake.values["HKLM\\" + kUninstall + "\\{C}|DisplayName"] = "Stata18";
    fake.values["HKLM\\" + kUninstall + "\\{C}|InstallLocation"] = R"(C:\Program Files\Stata18\)";
    fake.dirs[R"(C:\Program Files)"] = { "Stata18" };
    fake.files = { R"(D:\Tools\mp-64.dll)", R"(D:\Apps\S19\mp-64.dll)", R"(D:\Apps\S19\stata.lic)", R"(C:\Program Files\Stata18\se-64.dll)" };
    const auto found = listInstallations(RuntimeKind::Stata, fake.machine());
    ASSERT_EQ(found.size(), 2u);
    EXPECT_EQ(found[0].home, R"(D:\Apps\S19)");
    EXPECT_EQ(found[0].label, "StataNow 19");
    EXPECT_EQ(found[1].source, "folder");
}

TEST(RuntimesTest, FindsStataOnMacAndLinux)
{
    Fake mac;
    mac.platform = "darwin";
    mac.dirs["/Applications"] = { "Safari.app", "Stata 18" };
    mac.files = { "/Applications/Stata 18/StataSE.app/Contents/MacOS/libstata-se.dylib" };
    EXPECT_EQ(mac.home(RuntimeKind::Stata), "/Applications/Stata 18");

    Fake linux;
    linux.env["PATH"] = "/usr/bin:/data/stata19/";
    linux.dirs["/usr/local"] = { "bin", "stata17" };
    linux.files = { "/usr/local/stata17/libstata.so", "/data/stata19/libstata-mp.so", "/data/stata19/stata.lic" };
    EXPECT_EQ(linux.homes(RuntimeKind::Stata), (Strings{ "/data/stata19", "/usr/local/stata17" }));
}

// ---- What a client is told ----

TEST(RuntimesTest, ChoosesTheFirstThatIsNewEnoughElseTheFirstSayingSo)
{
    Fake fake;
    fake.programs["R RHOME"] = { "/usr/lib/R" };
    fake.dirs["/opt/R"] = { "4.5.0" };
    fake.files = { "/usr/lib/R/library/base", "/opt/R/4.5.0/lib/R/library/base" };
    fake.texts["/usr/lib/R/library/base/DESCRIPTION"] = "Version: 4.0.2\n";
    fake.texts["/opt/R/4.5.0/lib/R/library/base/DESCRIPTION"] = "Version: 4.5.0\n";

    auto found = findRuntimes(RuntimeKind::R, "", "4.1.0", fake.machine());
    EXPECT_EQ(found["installations"].size(), 2u);
    EXPECT_EQ(found["chosen"]["version"], "4.5.0");
    EXPECT_EQ(found["chosen"]["meetsMinimum"], true);

    found = findRuntimes(RuntimeKind::R, "", "5.0", fake.machine());
    EXPECT_EQ(found["chosen"]["version"], "4.0.2");
    EXPECT_EQ(found["chosen"]["meetsMinimum"], false);

    // the user's own choice stands even when it is too old, and is nothing when it is no R
    found = findRuntimes(RuntimeKind::R, "/usr/lib/R", "4.1.0", fake.machine());
    EXPECT_EQ(found["chosen"]["source"], "setting");
    EXPECT_EQ(found["chosen"]["meetsMinimum"], false);
    EXPECT_TRUE(findRuntimes(RuntimeKind::R, "/tmp", "", fake.machine())["chosen"].is_null());
}

TEST(RuntimesTest, AChosenPythonMayBeItsFolderOrItsInterpreter)
{
    Fake fake;
    fake.files = { "/srv/venv/bin/python", "/usr" };
    fake.programs["/srv/venv/bin/python"] = { "/usr|3.12.1|/srv/venv/bin/python|1|/srv/venv" };
    for (const char* chosen : { "/srv/venv", "/srv/venv/", "/srv/venv/bin/python" })
    {
        const auto python = installationAt(RuntimeKind::Python, chosen, fake.machine());
        ASSERT_TRUE(python) << chosen;
        EXPECT_EQ(python->home, "/usr");
    }
}

TEST(RuntimesTest, FindsPositronsArkForThisCpu)
{
    Fake fake;
    fake.platform = "win32";
    fake.env["LOCALAPPDATA"] = R"(C:\Local)";
    fake.env["PATH"] = R"(C:\bin)";
    const std::string dir = R"(C:\Local\Programs\Positron\resources\app\extensions\positron-r\resources\ark)";
    fake.files = { R"(C:\bin\ark.exe)" };
    EXPECT_EQ(findArk(fake.machine()), R"(C:\bin\ark.exe)");
    fake.dirs[dir] = { "windows-arm64", "windows-x64" };
    fake.files.insert({ dir + R"(\windows-arm64\ark.exe)", dir + R"(\windows-x64\ark.exe)" });
    EXPECT_EQ(findArk(fake.machine()), dir + R"(\windows-x64\ark.exe)");
    fake.env["ARK_PATH"] = R"(D:\ark.exe)";
    EXPECT_EQ(findArk(fake.machine()), R"(D:\ark.exe)");
}
