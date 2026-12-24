// What Themisto needs to serve more than one local client, without a kernel or
// a socket: the clients of a session (session_hub.hpp), installed kernels
// (kernelspecs.hpp), who may connect (auth.hpp) and files (contents.hpp).
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "themisto/access.hpp"
#include "themisto/auth.hpp"
#include "themisto/contents.hpp"
#include "themisto/iso_time.hpp"
#include "themisto/kernelspecs.hpp"
#include "themisto/session_hub.hpp"

using namespace themisto;
using adrastea::json;
namespace fs = std::filesystem;

namespace
{
    RelayedMessage message(const std::string& channel, const std::string& type, const std::string& parent, json content = json::object(),
                           adrastea::buffer_sequence buffers = {})
    {
        return RelayedMessage(channel, "", std::make_shared<adrastea::PubMessage>(
            "", adrastea::makeHeader(type, "kernel", "s"), json{ { "msg_id", parent } }, json::object(), std::move(content), std::move(buffers)));
    }

    // A client that notes the type of all it is sent.
    struct Client
    {
        std::vector<std::string> got;
        Attached attached;
        Subscriber subscriber()
        {
            Subscriber s;
            s.onAttached = [this](const Attached& a) { attached = a; };
            s.onMessage = [this](const RelayedMessage& m) { got.push_back(m.type()); };
            s.onEvent = [this](SessionEvent event, const std::string&) { got.push_back("event " + std::to_string(int(event))); };
            return s;
        }
    };
    using Types = std::vector<std::string>;

    class FolderTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            m_folder = fs::temp_directory_path() / ("themisto-test-" + access::newToken().substr(0, 12));
            m_root = m_folder / "root";
            fs::create_directories(m_root);
        }
        void TearDown() override
        {
            std::error_code ec;
            fs::remove_all(m_folder, ec);
        }
        static void write(const fs::path& path, const std::string& text)
        {
            fs::create_directories(path.parent_path());
            std::ofstream(path, std::ios::binary) << text;
        }
        static std::string read(const fs::path& path)
        {
            std::ifstream file(path, std::ios::binary);
            return { std::istreambuf_iterator<char>(file), {} };
        }
        template <typename Call>
        static int statusOf(Call call)
        {
            try { call(); return 200; }
            catch (const ApiError& e) { return e.status(); }
        }
        fs::path m_folder;
        fs::path m_root;
    };
    using ContentsTest = FolderTest;
    using KernelSpecsTest = FolderTest;
}

// ---- SessionHub ----

TEST(SessionHubTest, OutputGoesToEveryClientAndAReplyToTheOneThatAsked)
{
    SessionHub hub;
    Client a, b;
    hub.subscribe(a.subscriber());
    const auto idB = hub.subscribe(b.subscriber());
    hub.expectReply("request-b", idB);
    hub.publish(message("iopub", "stream", "request-b"));
    hub.publish(message("stdin", "input_request", "request-b"));
    hub.publish(message("shell", "execute_reply", "request-b"));
    EXPECT_EQ(a.got, Types({ "stream" }));
    EXPECT_EQ(b.got, Types({ "stream", "input_request", "execute_reply" }));
}

TEST(SessionHubTest, TheReplyToAClientThatLeftGoesToWhoeverIsThere)
{
    SessionHub hub;
    Client a, b;
    const auto idA = hub.subscribe(a.subscriber());
    hub.subscribe(b.subscriber());
    hub.expectReply("r", idA);
    hub.unsubscribe(idA);
    hub.publish(message("shell", "execute_reply", "r"));
    EXPECT_TRUE(a.got.empty());
    EXPECT_EQ(b.got, Types({ "execute_reply" }));
}

TEST(SessionHubTest, WhatNobodySawIsReplayedOnceInOrder)
{
    SessionHub hub;
    Client first, second, third;
    hub.unsubscribe(hub.subscribe(first.subscriber()));
    hub.publish(message("iopub", "stream", "r"));
    hub.publish(message("shell", "execute_reply", "r"));
    EXPECT_TRUE(first.got.empty());
    hub.subscribe(second.subscriber());
    EXPECT_EQ(second.attached.replayed, 2u);
    EXPECT_EQ(second.attached.dropped, 0u);
    EXPECT_EQ(second.got, Types({ "stream", "execute_reply" }));
    hub.subscribe(third.subscriber());
    EXPECT_EQ(third.attached.replayed, 0u);
    EXPECT_TRUE(third.got.empty());
}

TEST(SessionHubTest, TheReplayBufferIsBoundedAndSaysWhatItLost)
{
    SessionHub hub(10'000);
    Client first, second;
    hub.unsubscribe(hub.subscribe(first.subscriber()));
    for (int i = 0; i < 20; ++i) hub.publish(message("iopub", "stream", "r", { { "text", std::string(1000, 'x') } }));
    hub.publish(message("iopub", "status", "r", { { "execution_state", "idle" } }));
    hub.subscribe(second.subscriber());
    EXPECT_GT(second.attached.dropped, 0u);
    EXPECT_EQ(second.attached.replayed + second.attached.dropped, 21u);
    ASSERT_FALSE(second.got.empty());
    EXPECT_EQ(second.got.back(), "status"); // the newest are kept
}

TEST(SessionHubTest, ThemistosOwnRequestsAreAnsweredToItAlone)
{
    SessionHub hub;
    Client before;
    hub.unsubscribe(hub.subscribe(before.subscriber())); // from here on, what nobody sees is kept
    Types heard;
    hub.listen("own", { [&](const RelayedMessage& m) { heard.push_back(m.type()); },
                        [&](SessionEvent event, const std::string&) { heard.push_back("event " + std::to_string(int(event))); } });
    hub.publish(message("iopub", "stream", "own"));
    hub.publish(message("shell", "execute_reply", "own"));
    Client a;
    hub.subscribe(a.subscriber());
    EXPECT_TRUE(a.got.empty()) << "not kept for a client yet to come";
    hub.publish(message("iopub", "stream", "own"));
    hub.publish(message("shell", "execute_reply", "own"));
    hub.notify(SessionEvent::KernelRestarting, "");
    EXPECT_EQ(a.got, Types({ "stream", "event " + std::to_string(int(SessionEvent::KernelRestarting)) }));
    hub.unlisten("own");
    hub.publish(message("shell", "execute_reply", "own"));
    EXPECT_EQ(heard, Types({ "stream", "execute_reply", "stream", "execute_reply", "event " + std::to_string(int(SessionEvent::KernelRestarting)) }));
}

TEST(SessionHubTest, AReplyCanBeChangedOnItsWay)
{
    SessionHub hub;
    json got;
    Subscriber s;
    s.onMessage = [&](const RelayedMessage& m) { got = m.content(); };
    const auto id = hub.subscribe(std::move(s));
    int asked = 0;
    hub.expectReply("r", id, [&](const RelayedMessage&) -> std::optional<json> { ++asked; return json{ { "changed", true } }; });
    hub.publish(message("iopub", "stream", "r"));
    EXPECT_EQ(asked, 0);
    hub.publish(message("shell", "execute_reply", "r"));
    EXPECT_EQ(got, json({ { "changed", true } }));
    hub.expectReply("s", id, [&](const RelayedMessage&) -> std::optional<json> { ++asked; return std::nullopt; });
    hub.publish(message("shell", "execute_reply", "s"));
    EXPECT_EQ(asked, 2);
    EXPECT_FALSE(got.contains("changed"));
}

TEST(SessionHubTest, KnowsWhetherTheKernelIsBusy)
{
    SessionHub hub;
    EXPECT_EQ(hub.executionState(), "starting");
    hub.publish(message("iopub", "status", "r", { { "execution_state", "busy" } }));
    EXPECT_EQ(hub.executionState(), "busy");
    hub.notify(SessionEvent::KernelExited, "crashed");
    EXPECT_EQ(hub.executionState(), "dead");
}

TEST(SessionHubTest, JupyterFormCarriesBuffersInBinary)
{
    const auto plain = message("iopub", "stream", "r", { { "name", "stdout" }, { "text", "hi" } });
    ASSERT_FALSE(plain.jupyter().binary);
    const json parsed = json::parse(*plain.jupyter().data);
    EXPECT_EQ(parsed["channel"], "iopub");
    EXPECT_EQ(parsed["header"]["msg_type"], "stream");
    EXPECT_EQ(parsed["parent_header"]["msg_id"], "r");
    EXPECT_EQ(parsed["content"]["text"], "hi");

    const auto withBuffers = message("iopub", "comm_msg", "r", json::object(), { { 'a', 'b' }, { 'c' } });
    ASSERT_TRUE(withBuffers.jupyter().binary);
    const std::string& data = *withBuffers.jupyter().data;
    auto number = [&](std::size_t at) {
        std::size_t value = 0;
        for (int i = 0; i < 4; ++i) value = value << 8 | static_cast<unsigned char>(data[at + i]);
        return value;
    };
    ASSERT_EQ(number(0), 3u);
    EXPECT_EQ(json::parse(data.substr(number(4), number(8) - number(4)))["header"]["msg_type"], "comm_msg");
    EXPECT_EQ(data.substr(number(8), number(12) - number(8)), "ab");
    EXPECT_EQ(data.substr(number(12)), "c");
}

// ---- kernelspecs ----

TEST_F(KernelSpecsTest, ReadsKernelJsonAndSkipsWhatIsBroken)
{
    const std::string exe = (m_folder / "kernel.exe").string();
    write(exe, "");
    fs::permissions(exe, fs::perms::owner_all);
    write(m_root / "one/kernel.json", json{ { "argv", { exe, "-f", "{connection_file}", "{resource_dir}/x" } }, { "display_name", "One" },
                                            { "language", "R" }, { "env", { { "A", "1" } } }, { "interrupt_mode", "message" } }.dump());
    write(m_root / "broken/kernel.json", "{ not json");
    write(m_root / "empty/readme.txt", "");
    write(m_root / "gone/kernel.json", json{ { "argv", { "no-such-program-here", "{connection_file}" } }, { "display_name", "Gone" }, { "language", "x" } }.dump());
    write(m_folder / "later/one/kernel.json", json{ { "argv", { exe } }, { "display_name", "Another one" }, { "language", "R" } }.dump());

    const auto specs = readKernelSpecs({ m_root, m_folder / "missing", m_folder / "later" });
    ASSERT_EQ(specs.size(), 2u);
    for (const KernelSpec& spec : specs)
    {
        if (spec.name == "gone")
        {
            EXPECT_FALSE(spec.usable);
            EXPECT_NE(spec.problem, "");
            continue;
        }
        EXPECT_EQ(spec.name, "one");
        EXPECT_EQ(spec.displayName, "One"); // the first folder's
        EXPECT_TRUE(spec.usable) << spec.problem;
        EXPECT_EQ(spec.interruptMode, "message");
        EXPECT_EQ(spec.env.at("A"), "1");
        ASSERT_EQ(spec.argv.size(), 4u);
        EXPECT_EQ(spec.argv[2], "{connection_file}"); // filled in at launch
        EXPECT_EQ(spec.argv[3].find("{resource_dir}"), std::string::npos);
    }
}

// ---- auth ----

TEST(AuthTest, PasswordsAreKeptAsSaltedHashes)
{
    const std::string hash = hashPassword("correct horse");
    EXPECT_EQ(hash.find("correct"), std::string::npos);
    EXPECT_NE(hash, hashPassword("correct horse"));
    EXPECT_TRUE(passwordMatches("correct horse", hash));
    EXPECT_FALSE(passwordMatches("correct horsE", hash));
    EXPECT_FALSE(passwordMatches("", hash));
    EXPECT_FALSE(passwordMatches("x", "scrypt$1$1$1$00$00"));
    EXPECT_FALSE(passwordMatches("", ""));
    EXPECT_THROW(PasswordAuthenticator("correct horse"), std::invalid_argument);

    PasswordAuthenticator password(hash);
    EXPECT_TRUE(password.fromLogin("correct horse"));
    EXPECT_FALSE(password.fromToken("correct horse")); // only on the login page, where guesses are limited
}

TEST(AuthTest, TokensComeAsBearerOrInJupytersForm)
{
    EXPECT_EQ(access::bearerToken("Bearer abc").value_or("-"), "abc");
    EXPECT_EQ(access::bearerToken("token abc").value_or("-"), "abc");
    EXPECT_FALSE(access::bearerToken("Basic abc"));
}

TEST(AuthTest, OnlyAllowedPagesMayConnect)
{
    const OriginPolicy none;
    EXPECT_FALSE(none.any());
    EXPECT_FALSE(none.allows("http://localhost:1", "localhost:1"));

    const OriginPolicy self({ "self" });
    EXPECT_TRUE(self.allows("http://localhost:80", "localhost"));
    EXPECT_TRUE(self.allows("https://Lab.example.com", "lab.example.com")); // behind a proxy that does HTTPS
    EXPECT_FALSE(self.allows("http://localhost:2", "localhost:1"));
    EXPECT_FALSE(self.allows("null", "localhost:1"));
    EXPECT_FALSE(self.allows("http://localhost:1.evil.com", "localhost:1"));

    const OriginPolicy one({ "https://app.example.com/" });
    EXPECT_TRUE(one.trusts("https://app.example.com", "other"));
    EXPECT_FALSE(one.allows("http://app.example.com", "other"));
    EXPECT_FALSE(one.allows("https://app.example.com.evil.com", "other"));

    const OriginPolicy any({ "*" });
    EXPECT_TRUE(any.allows("https://evil.com", "x"));
    EXPECT_FALSE(any.trusts("https://evil.com", "x")); // so a login's cookie doesn't count there
    EXPECT_THROW(OriginPolicy({ "app.example.com" }), std::invalid_argument);
}

TEST(AuthTest, WrongPasswordsAreLimitedPerAddress)
{
    LoginLimiter limiter;
    const auto now = LoginLimiter::Clock::now();
    for (std::size_t i = 0; i < LoginLimiter::kMaxFailures; ++i)
    {
        EXPECT_FALSE(limiter.blocked("a", now));
        limiter.failed("a", now);
    }
    EXPECT_TRUE(limiter.blocked("a", now));
    EXPECT_FALSE(limiter.blocked("b", now));
    EXPECT_FALSE(limiter.blocked("a", now + std::chrono::seconds(61)));
}

TEST(AuthTest, ALoginGoesOnOnlyWithinThisServer)
{
    EXPECT_EQ(localRedirect("/user/ada/lab", "/user/ada/"), "/user/ada/lab");
    for (const char* elsewhere : { "https://evil.com", "//evil.com", "/\\evil.com", "/other", "", "/user/ada/\r\nSet-Cookie: x" })
    {
        EXPECT_EQ(localRedirect(elsewhere, "/user/ada/"), "/user/ada/") << elsewhere;
    }
    EXPECT_EQ(localRedirect("//evil.com", "/"), "/");
    EXPECT_EQ(localRedirect("/\\evil.com", "/"), "/");
}

TEST(AuthTest, CookiesAreFoundByTheirWholeName)
{
    EXPECT_EQ(cookieValue("a=1; themisto-80=x; b=2", "themisto-80").value_or("-"), "x");
    EXPECT_FALSE(cookieValue("not-themisto-80=x", "themisto-80"));
    EXPECT_FALSE(cookieValue("", "a"));
    LoginSessions logins;
    const std::string cookie = logins.add({ { "ada" }, "" });
    ASSERT_TRUE(logins.find(cookie));
    EXPECT_EQ(logins.find(cookie)->identity.name, "ada");
    EXPECT_FALSE(logins.find(cookie + "0"));
    EXPECT_EQ(percentDecode(percentEncode("a b/%é")), "a b/%é");
    EXPECT_EQ(escapePath("/user/ada@x.org/a b%/"), "/user/ada@x.org/a%20b%25/");
    EXPECT_EQ(percentDecode(escapePath("/user/zoë/")), "/user/zoë/");
}

TEST(IsoTimeTest, IsWhatJupyterWrites)
{
    EXPECT_EQ(isoTime(std::chrono::sys_days(std::chrono::year(2026) / 1 / 31) + std::chrono::milliseconds(3'723'004)), "2026-01-31T01:02:03.004000Z");
}

// ---- contents ----

TEST_F(ContentsTest, ListsReadsAndWritesFiles)
{
    write(m_root / "a.txt", "h\xc3\xa9");
    write(m_root / "b.bin", std::string("\xff\x00\x01", 3));
    write(m_root / ".hidden", "");
    write(m_root / "sub/n.ipynb", R"({"cells":[],"metadata":{},"nbformat":4,"nbformat_minor":5})");
    const Contents contents(m_root);

    const json list = contents.get("", true);
    EXPECT_EQ(list["type"], "directory");
    EXPECT_EQ(list["content"].size(), 3u);
    EXPECT_EQ(contents.get("a.txt", true)["content"], "h\xc3\xa9");
    EXPECT_EQ(contents.get("a.txt", true)["format"], "text");
    EXPECT_EQ(contents.get("b.bin", true)["format"], "base64");
    EXPECT_EQ(contents.get("b.bin", true)["content"], "/wAB");
    EXPECT_EQ(contents.get("sub/n.ipynb", true)["type"], "notebook");
    EXPECT_EQ(contents.get("sub/n.ipynb", true)["content"]["nbformat"], 4);
    EXPECT_EQ(contents.get("sub/n.ipynb", true, "file")["format"], "text");
    EXPECT_TRUE(contents.get("a.txt", false)["content"].is_null());
    EXPECT_EQ(statusOf([&] { contents.get("none", true); }), 404);
    EXPECT_EQ(statusOf([&] { contents.get("b.bin", true, "file", "text"); }), 400);

    bool created = false;
    contents.save("new.bin", { { "type", "file" }, { "format", "base64" }, { "content", "/wAB" } }, created);
    EXPECT_TRUE(created);
    EXPECT_EQ(read(m_root / "new.bin"), std::string("\xff\x00\x01", 3));
    contents.save("new.bin", { { "type", "file" }, { "format", "text" }, { "content", "x" } }, created);
    EXPECT_FALSE(created);
    EXPECT_EQ(read(m_root / "new.bin"), "x");
    for (const auto& [chunk, text] : { std::pair{ 1, "one " }, std::pair{ 2, "two " }, std::pair{ -1, "end" } })
    {
        contents.save("big.txt", { { "type", "file" }, { "format", "text" }, { "content", text }, { "chunk", chunk } }, created);
    }
    EXPECT_EQ(read(m_root / "big.txt"), "one two end");
    // no temporary file stays behind
    for (const auto& entry : fs::directory_iterator(m_root)) EXPECT_FALSE(entry.path().filename().string().starts_with(".~"));
}

TEST_F(ContentsTest, CreatesRenamesCopiesAndDeletes)
{
    const Contents contents(m_root);
    EXPECT_EQ(contents.create("", { { "type", "notebook" } })["path"], "Untitled.ipynb");
    EXPECT_EQ(contents.create("", { { "type", "notebook" } })["path"], "Untitled1.ipynb");
    EXPECT_EQ(contents.create("", { { "type", "directory" } })["path"], "Untitled Folder");
    EXPECT_EQ(contents.create("Untitled Folder", { { "ext", ".R" } })["path"], "Untitled Folder/untitled.R");
    EXPECT_EQ(contents.create("", { { "copy_from", "Untitled.ipynb" } })["path"], "Untitled-Copy.ipynb");
    EXPECT_EQ(statusOf([&] { contents.remove("Untitled Folder"); }), 400); // not empty
    EXPECT_EQ(contents.rename("Untitled Folder/untitled.R", "a.R")["path"], "a.R");
    EXPECT_EQ(statusOf([&] { contents.rename("a.R", "Untitled.ipynb"); }), 409);
    contents.remove("Untitled Folder");
    contents.remove("a.R");
    EXPECT_FALSE(fs::exists(m_root / "a.R"));
    EXPECT_EQ(statusOf([&] { contents.remove(""); }), 400);
}

TEST_F(ContentsTest, ACheckpointBringsTheFileBack)
{
    write(m_root / "a.txt", "old");
    const Contents contents(m_root);
    EXPECT_TRUE(contents.checkpoints("a.txt").empty());
    EXPECT_EQ(contents.createCheckpoint("a.txt")["id"], "checkpoint");
    write(m_root / "a.txt", "new");
    contents.rename("a.txt", "b.txt");
    ASSERT_EQ(contents.checkpoints("b.txt").size(), 1u);
    contents.restoreCheckpoint("b.txt");
    EXPECT_EQ(read(m_root / "b.txt"), "old");
    contents.removeCheckpoint("b.txt");
    EXPECT_EQ(statusOf([&] { contents.restoreCheckpoint("b.txt"); }), 404);
}

TEST_F(ContentsTest, NothingOutsideTheFolderIsReachable)
{
    write(m_folder / "secret.txt", "secret");
    write(m_folder / "root-beside/secret.txt", "secret");
    const Contents contents(m_root);
    std::vector<std::string> ways = { "../secret.txt", "a/../../secret.txt", "../root-beside/secret.txt", (m_folder / "secret.txt").generic_string() };
#ifdef _WIN32
    ways.insert(ways.end(), { "..\\secret.txt", "C:/Windows/win.ini", "C:\\Windows\\win.ini", "\\\\localhost\\c$\\Windows\\win.ini" });
#endif
    bool created = false;
    for (const std::string& way : ways)
    {
        EXPECT_NE(statusOf([&] { contents.get(way, true); }), 200) << way;
        EXPECT_NE(statusOf([&] { contents.file(way); }), 200) << way;
        EXPECT_NE(statusOf([&] { contents.save(way, { { "content", "changed" } }, created); }), 200) << way;
        EXPECT_NE(statusOf([&] { contents.remove(way); }), 200) << way;
    }
    EXPECT_EQ(read(m_folder / "secret.txt"), "secret");

    std::error_code ec;
    fs::create_directory_symlink(m_folder / "root-beside", m_root / "link", ec);
    if (ec) GTEST_SKIP() << "links can't be made here: " << ec.message();
    EXPECT_EQ(statusOf([&] { contents.get("link/secret.txt", true); }), 404);
    EXPECT_EQ(statusOf([&] { contents.save("link/new.txt", { { "content", "x" } }, created); }), 404);
}
