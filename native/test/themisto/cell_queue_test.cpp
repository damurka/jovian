// The execution queue and the history (native/src/themisto/cell_queue.hpp), with a kernel that is only what the test
// says it answered.

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "adrastea/middleware.hpp"
#include "themisto/cell_queue.hpp"

using namespace themisto;
using namespace std::chrono_literals;
using adrastea::json;

namespace
{
    RelayedMessage message(const std::string& type, const std::string& parent, json content, const std::string& channel = "iopub")
    {
        return { channel, type, std::make_shared<const adrastea::Message>(
            adrastea::Message::guid_list{}, adrastea::makeHeader(type, "kernel", "s"), json{ { "msg_id", parent } }, json::object(), std::move(content),
            adrastea::buffer_sequence()) };
    }

    struct Fixture : ::testing::Test
    {
        std::mutex mutex;
        std::condition_variable changed;
        std::vector<std::string> sent;
        std::vector<std::string> interrupts;
        std::vector<std::pair<SessionHub::SubscriberId, json>> told;
        std::map<std::string, std::string> refused; // by id: why it can't be sent
        std::unique_ptr<CellQueue> queue;

        // (before start(), which uses it: what it returns has to be known there)
        template <class F>
        auto note(F f)
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto result = f();
            changed.notify_all();
            return result;
        }

        void start(std::size_t size = 100, CellQueue::Timing timing = { 60ms, 80ms })
        {
            CellQueue::Outside outside;
            outside.send = [this](const CellQueue::Cell& cell, const std::function<bool()>&) {
                if (cell.id == "throws") throw std::runtime_error("thrown");
                return note([&] { sent.push_back(cell.id); return refused[cell.id]; });
            };
            outside.interrupt = [this](const std::string& id, const std::function<bool()>&) { note([&] { interrupts.push_back(id); return 0; }); };
            outside.tell = [this](SessionHub::SubscriberId client, const json& frame) { note([&] { told.emplace_back(client, frame); return 0; }); };
            queue = std::make_unique<CellQueue>(std::move(outside), size, timing);
        }
        void SetUp() override { start(); }
        void TearDown() override { queue.reset(); }

        bool until(const std::function<bool()>& condition, std::chrono::milliseconds atMost = 3s)
        {
            std::unique_lock<std::mutex> lock(mutex);
            return changed.wait_for(lock, atMost, condition);
        }
        bool untilTold(std::size_t count) { return until([&] { return told.size() >= count; }); }
        bool untilSent(std::size_t count) { return until([&] { return sent.size() >= count; }); }
        std::size_t count(const auto& list) { std::lock_guard<std::mutex> lock(mutex); return list.size(); }
        json frame(std::size_t i) { std::lock_guard<std::mutex> lock(mutex); return told.at(i).second; }

        std::string add(const std::string& id, json options = json::object(), SessionHub::SubscriberId client = 1)
        {
            return queue->add(CellQueue::Cell::read(id, "code of " + id, std::move(options), client));
        }
        void busy(const std::string& id) { queue->see(message("status", id, { { "execution_state", "busy" } })); }
        void idle(const std::string& id) { queue->see(message("status", id, { { "execution_state", "idle" } })); }
        void reply(const std::string& id, json content = { { "status", "ok" }, { "execution_count", 1 } })
        {
            queue->see(message("execute_reply", id, std::move(content), "shell"));
        }
        void finish(const std::string& id) { reply(id); idle(id); }
    };
    using CellQueueTest = Fixture;
}

TEST_F(CellQueueTest, OneAtATimeAndEachIsToldOfToItsOwnClient)
{
    EXPECT_EQ(add("a", json::object(), 1), "");
    EXPECT_EQ(add("b", json::object(), 2), "");
    EXPECT_EQ(count(sent), 1u);
    EXPECT_TRUE(queue->busy());
    finish("a");
    ASSERT_TRUE(untilSent(2));
    finish("b");
    ASSERT_TRUE(untilTold(2));
    EXPECT_EQ(told[0].first, 1u);
    EXPECT_EQ(told[1].first, 2u);
    EXPECT_EQ(told[0].second, (json{ { "type", "executed" }, { "id", "a" }, { "status", "ok" }, { "executionCount", 1 } }));
    EXPECT_FALSE(queue->busy());
}

TEST_F(CellQueueTest, FinishesOnTheReplyAndTheIdleWhicheverComesFirst)
{
    start(100, { 5s, 5s });
    add("a");
    reply("a");
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(count(told), 0u);
    idle("a");
    ASSERT_TRUE(untilTold(1));
    add("b");
    idle("b");
    reply("b");
    EXPECT_TRUE(untilTold(2));
}

TEST_F(CellQueueTest, AKernelThatNeverSaysItIsIdleIsWaitedForUntilItIsQuiet)
{
    // (far apart: a busy machine can take 100 ms longer than asked over a sleep)
    start(100, { 1s, 5s });
    add("a");
    const auto begin = std::chrono::steady_clock::now();
    reply("a");
    for (int i = 0; i < 4; ++i)
    {
        std::this_thread::sleep_for(300ms);
        queue->see(message("stream", "a", { { "text", "x" } }));
    }
    EXPECT_EQ(count(told), 0u);
    ASSERT_TRUE(untilTold(1));
    EXPECT_GE(std::chrono::steady_clock::now() - begin, 2100ms);
}

TEST_F(CellQueueTest, AFailureSaysWhatTheErrorSaid)
{
    add("a", { { "stopOnError", false } });
    add("b");
    queue->see(message("error", "a", { { "ename", "simpleError" }, { "evalue", "no" } }));
    reply("a", { { "status", "error" }, { "ename", "E" }, { "evalue", "other" }, { "execution_count", 3 } });
    idle("a");
    ASSERT_TRUE(untilTold(1));
    EXPECT_EQ(frame(0)["status"], "error");
    EXPECT_EQ(frame(0)["error"], "no");
    EXPECT_EQ(frame(0)["executionCount"], 3);
    EXPECT_TRUE(untilSent(2)) << "what is behind it goes on";
}

TEST_F(CellQueueTest, CancellingTakesOutWhatWaitsAndInterruptsWhatRuns)
{
    add("a");
    add("b");
    add("c");
    EXPECT_FALSE(queue->cancel("none"));
    EXPECT_TRUE(queue->cancel("b"));
    ASSERT_TRUE(untilTold(1));
    EXPECT_EQ(frame(0)["id"], "b");
    EXPECT_EQ(frame(0)["status"], "cancelled");

    // the kernel hasn't begun on it: an interrupt now would hit something else
    EXPECT_TRUE(queue->cancel("a"));
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(count(interrupts), 0u);
    busy("a");
    ASSERT_TRUE(until([&] { return interrupts.size() == 1; }));
    reply("a", { { "status", "error" }, { "evalue", "interrupted" } });
    idle("a");
    ASSERT_TRUE(untilTold(2));
    EXPECT_EQ(frame(1)["status"], "cancelled");
    EXPECT_TRUE(untilSent(2));
    EXPECT_EQ(sent.back(), "c");
    // it has answered: too late
    reply("c");
    EXPECT_FALSE(queue->cancel("c"));
    idle("c");
}

TEST_F(CellQueueTest, NoCellGetsLongerThanTheLongest)
{
    start(100, { 60ms, 80ms, 100ms });
    add("a", { { "timeout", 60'000 }, { "interruptOnTimeout", false } });
    busy("a");
    ASSERT_TRUE(until([&] { return interrupts.size() == 1; }));
    reply("a", { { "status", "error" } });
    idle("a");
    ASSERT_TRUE(untilTold(1));
    EXPECT_EQ(frame(0)["status"], "timeout");
}

TEST_F(CellQueueTest, StopOnErrorTakesWhatWaitsAlongUnrun)
{
    add("a", { { "stopOnError", true } });
    add("b", json::object(), 2);
    std::string error;
    auto turn = queue->reserve(error);
    ASSERT_TRUE(turn);
    add("c");
    reply("a", { { "status", "error" }, { "evalue", "no" } });
    idle("a");
    ASSERT_TRUE(untilTold(3));
    EXPECT_EQ(frame(1)["id"], "b");
    EXPECT_EQ(told[1].first, 2u);
    EXPECT_EQ(frame(1)["status"], "aborted");
    EXPECT_EQ(frame(2)["id"], "c");
    EXPECT_NE(turn->wait({}).find("stopOnError"), std::string::npos);
    EXPECT_EQ(count(sent), 1u);
}

TEST_F(CellQueueTest, StopOnErrorLeavesAQuestionThatOnlyLooks)
{
    add("a", { { "stopOnError", true } });
    add("b");
    std::string error;
    auto turn = queue->reserve(error, true);
    ASSERT_TRUE(turn);
    reply("a", { { "status", "error" }, { "evalue", "no" } });
    idle("a");
    ASSERT_TRUE(untilTold(2));
    EXPECT_EQ(frame(1)["id"], "b");
    EXPECT_EQ(frame(1)["status"], "aborted");
    EXPECT_EQ(turn->wait({}), "");
    // and what comes after it has its turn
    add("c");
    turn.reset();
    ASSERT_TRUE(untilSent(2));
}

TEST_F(CellQueueTest, AnAbortedReplyIsNotFollowedByAnIdle)
{
    start(100, { 5s, 5s });
    add("a");
    reply("a", { { "status", "aborted" } });
    ASSERT_TRUE(untilTold(1));
    EXPECT_EQ(frame(0)["status"], "aborted");
}

TEST_F(CellQueueTest, ATimeoutCountsFromWhenTheKernelStartsOnItAndInterruptsBeforeTheNext)
{
    start(100, { 60ms, 5s });
    add("a", { { "timeout", 60 } });
    add("b");
    std::this_thread::sleep_for(150ms); // still behind another client's cell
    EXPECT_EQ(count(told), 0u);
    busy("a");
    ASSERT_TRUE(until([&] { return interrupts.size() == 1; }));
    EXPECT_EQ(frame(0)["status"], "timeout");
    EXPECT_EQ(frame(0)["error"], "Execution timed out after 60ms (the kernel was interrupted)");
    // the end of the one that timed out is not the answer to the interrupt
    reply("a", { { "status", "error" } });
    idle("a");
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(count(sent), 1u);
    queue->see(message("interrupt_reply", interrupts[0], { { "status", "ok" } }, "control"));
    EXPECT_TRUE(untilSent(2));
    EXPECT_EQ(count(told), 1u) << "told once";
}

TEST_F(CellQueueTest, AnInterruptThatIsNotAnsweredIsNotWaitedForForever)
{
    add("a", { { "timeout", 20 } });
    add("b");
    busy("a");
    EXPECT_TRUE(untilSent(2));
}

TEST_F(CellQueueTest, WithoutInterruptOnTimeoutTheKernelIsLeftAlone)
{
    add("a", { { "timeout", 20 }, { "interruptOnTimeout", false } });
    add("b");
    busy("a");
    ASSERT_TRUE(untilSent(2));
    EXPECT_EQ(frame(0)["error"], "Execution timed out after 20ms");
    EXPECT_EQ(count(interrupts), 0u);
}

TEST_F(CellQueueTest, APersonAskedForInputMayTakeAsLongAsTheyLike)
{
    add("a", { { "timeout", 80 } });
    busy("a");
    queue->see(message("input_request", "a", { { "prompt", "?" } }, "stdin"));
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(count(told), 0u);
    finish("a");
    ASSERT_TRUE(untilTold(1));
    EXPECT_EQ(frame(0)["status"], "ok");
}

TEST_F(CellQueueTest, FullAndBadOptionsAreRefused)
{
    start(1);
    EXPECT_EQ(add("a"), "");
    EXPECT_EQ(add("b"), "");
    EXPECT_EQ(add("c"), "Execution queue is full");
    std::string error;
    EXPECT_FALSE(queue->reserve(error));
    EXPECT_EQ(error, "Execution queue is full");
    EXPECT_THROW(CellQueue::Cell::read("x", "", { { "timeout", "soon" } }, 1), std::exception);
    EXPECT_THROW(CellQueue::Cell::read("x", "", { { "storeHistory", "yes" } }, 1), std::exception);
}

TEST_F(CellQueueTest, OneThatCannotBeSentIsToldAndTheNextGoes)
{
    note([&] { refused["b"] = "session not found"; return 0; });
    add("a");
    add("b");
    add("c");
    finish("a");
    ASSERT_TRUE(untilSent(3));
    ASSERT_TRUE(untilTold(2));
    EXPECT_EQ(frame(1)["status"], "failed");
    EXPECT_EQ(frame(1)["error"], "session not found");
    finish("c");
    add("throws");
    add("d");
    ASSERT_TRUE(untilSent(4));
    EXPECT_EQ(frame(3)["error"], "thrown");
}

TEST_F(CellQueueTest, ATurnComesInOrderAndHoldsUpWhatIsBehindIt)
{
    add("a");
    std::string error;
    auto turn = queue->reserve(error);
    add("b");
    EXPECT_EQ(turn->wait([] { return true; }), "The request was cancelled");
    finish("a");
    EXPECT_EQ(turn->wait({}), "");
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(count(sent), 1u);
    turn.reset();
    EXPECT_TRUE(untilSent(2));
}

TEST_F(CellQueueTest, ATurnGivenUpBeforeItCameHoldsUpNothing)
{
    add("a");
    std::string error;
    auto turn = queue->reserve(error);
    add("b");
    turn.reset();
    finish("a");
    EXPECT_TRUE(untilSent(2));
}

TEST_F(CellQueueTest, ARestartEmptiesItAndADeadKernelRefuses)
{
    add("a");
    add("b");
    std::string error;
    auto turn = queue->reserve(error);
    queue->onEvent(SessionEvent::KernelRestarting);
    EXPECT_EQ(turn->wait({}), "The kernel was restarted");
    EXPECT_FALSE(queue->busy());
    queue->onEvent(SessionEvent::KernelRestarted);
    EXPECT_EQ(add("c"), "");
    EXPECT_EQ(count(sent), 2u);
    queue->onEvent(SessionEvent::KernelExited);
    EXPECT_NE(add("d"), "");
    queue->onEvent(SessionEvent::KernelRestarting);
    EXPECT_EQ(add("e"), "");
    queue->onEvent(SessionEvent::Stopped);
    EXPECT_EQ(add("f"), "the session was stopped");
}

// ---- the hub, telling ----

TEST(SessionHubTell, ToTheClientElseToWhoIsThereElseToTheNext)
{
    SessionHub hub;
    std::vector<std::string> first;
    std::vector<std::string> second;
    auto listening = [](std::vector<std::string>& to) {
        Subscriber s;
        s.onTold = [&to](const Frame& frame) { to.push_back(*frame.data); };
        return s;
    };
    const auto a = hub.subscribe(listening(first));
    const auto b = hub.subscribe(listening(second));
    hub.tell(a, 1);
    EXPECT_EQ(first, std::vector<std::string>{ "1" });
    EXPECT_TRUE(second.empty());
    hub.unsubscribe(a);
    hub.tell(a, 2);
    EXPECT_EQ(second, std::vector<std::string>{ "2" });
    hub.answer(a, [] { return textFrame("3"); });
    EXPECT_EQ(second.size(), 1u) << "an answer is for whoever asked alone";
    hub.unsubscribe(b);
    hub.tell(b, 4);
    std::vector<std::string> third;
    hub.subscribe(listening(third));
    EXPECT_EQ(third, std::vector<std::string>{ "4" });
}

// ---- the history ----

TEST(ExecutionHistory, KeepsWhatWasRunAndWhatCameOfIt)
{
    ExecutionHistory history;
    EXPECT_EQ(history.toJson(), "[]");
    history.see(message("stream", "x", { { "text", "of nothing known" } }));
    history.see(message("execute_input", "a", { { "code", "print(42)" }, { "execution_count", 1 } }));
    history.see(message("stream", "a", { { "name", "stdout" }, { "text", "42\n" } }));
    history.see(message("input_request", "a", { { "prompt", "?" } }, "stdin"));
    history.see(message("execute_input", "b", { { "code", "x" }, { "execution_count", 2 } }));
    history.see(message("execute_reply", "a", { { "status", "ok" } }, "shell"));

    const json entries = json::parse(history.toJson());
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0]["code"], "print(42)");
    EXPECT_EQ(entries[0]["executionCount"], 1);
    EXPECT_GT(entries[0]["time"].get<long long>(), 0);
    EXPECT_FALSE(entries[0].contains("truncated"));
    ASSERT_EQ(entries[0]["messages"].size(), 2u);
    EXPECT_EQ(entries[0]["messages"][0]["msg_type"], "stream");
    EXPECT_EQ(entries[0]["messages"][0]["content"]["text"], "42\n");
    EXPECT_EQ(entries[0]["messages"][1]["msg_type"], "execute_reply");
    EXPECT_TRUE(entries[1]["messages"].empty());
}

TEST(ExecutionHistory, KeepsTheNewestOfALotOfOutputAndOfALotOfCells)
{
    ExecutionHistory history;
    history.see(message("execute_input", "a", { { "code", "flood" } }));
    history.see(message("execute_result", "a", { { "data", { { "text/plain", "kept" } } } }));
    for (int i = 0; i < 100; ++i) history.see(message("stream", "a", { { "text", std::string(10'000, 'x') + std::to_string(i) } }));
    json entry = json::parse(history.toJson())[0];
    EXPECT_EQ(entry["truncated"], true);
    EXPECT_EQ(entry["messages"][0]["msg_type"], "execute_result");
    EXPECT_TRUE(entry["messages"].back()["content"]["text"].get<std::string>().ends_with("x99"));
    EXPECT_LT(history.toJson().size(), 520'000u);

    history.see(message("stream", "a", { { "text", std::string(600'000, 'y') } }));
    entry = json::parse(history.toJson())[0];
    EXPECT_EQ(entry["messages"].size(), 2u) << "the last is kept, however large";

    for (int i = 0; i < 250; ++i) history.see(message("execute_input", "c" + std::to_string(i), { { "code", std::to_string(i) } }));
    const json entries = json::parse(history.toJson());
    ASSERT_EQ(entries.size(), 200u);
    EXPECT_EQ(entries[0]["code"], "50");
}
