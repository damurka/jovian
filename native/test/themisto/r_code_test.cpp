// Reading R code (r_code.hpp), and what a busy session is known by (RunningCells in busy_helpers.hpp).
#include <gtest/gtest.h>

#include "themisto/busy_helpers.hpp"
#include "themisto/r_code.hpp"

using namespace themisto;
using adrastea::json;
using Names = std::vector<std::string>;

namespace
{
    Names defines(const std::string& code) { return analyzeR(code).defines; }
    Names packages(const std::string& code) { return analyzeR(code).packages; }
    json replyWith(const json& answer) { return { { "status", "ok" }, { "user_expressions", { { kRStateKey, answer } } } }; }
}

TEST(AnalyzeRTest, EveryAssignmentForm)
{
    EXPECT_EQ(defines("a <- 1\nb <<- 2\nc = 3\n4 -> d\n5 ->> e"), Names({ "a", "b", "c", "d", "e" }));
}

TEST(AnalyzeRTest, FunctionArgumentsLoopVariablesAndAssign)
{
    EXPECT_EQ(defines("f <- function(x, y = 2, ...) x + y"), Names({ "f", "x", "y" }));
    EXPECT_EQ(defines("for (row in 1:10) print(row)"), Names({ "row" }));
    EXPECT_EQ(defines("assign(\"made_up\", 1)"), Names({ "made_up" }));
}

TEST(AnalyzeRTest, AnEqualsInsideACallNamesAnArgument)
{
    EXPECT_EQ(defines("mean(x = 1:3)\nd[i = 1]"), Names());
    EXPECT_EQ(defines("{ inside = 1 }"), Names({ "inside" }));
}

TEST(AnalyzeRTest, NotMembersNorKeywords)
{
    EXPECT_EQ(defines("obj$field <- 1\nobj@slot <- 2\npkg::name <- 3\npkg:::hidden <- 4"), Names());
    EXPECT_EQ(defines("TRUE <- 1"), Names());
}

TEST(AnalyzeRTest, QuotedAndNonAsciiNames)
{
    EXPECT_EQ(defines("`my var` <- 1\n\"quoted\" <- 2"), Names({ "my var", "quoted" }));
    EXPECT_EQ(defines("gr\xc3\xb6\xc3\x9f" "e <- 1\n\xe5\xb9\xb4 <- 2"), Names({ "gr\xc3\xb6\xc3\x9f" "e", "\xe5\xb9\xb4" }));
}

TEST(AnalyzeRTest, IgnoresCommentsAndStringsThatLookLikeCode)
{
    EXPECT_EQ(defines("# not <- 1\nx <- \"y <- 2\"\nr\"(z <- 3)\"\nr\"--(w <- 4)--\""), Names({ "x" }));
}

TEST(AnalyzeRTest, ListsEachNameOnceAndSurvivesUnfinishedCode)
{
    EXPECT_EQ(defines("a <- 1\na <- 2\nb <- f(a"), Names({ "a", "b" }));
    EXPECT_EQ(defines("x <- \"unterminated"), Names({ "x" }));
    EXPECT_EQ(defines("y <- r\"(unterminated"), Names({ "y" }));
    EXPECT_EQ(defines("z <- '\\"), Names({ "z" }));
    EXPECT_EQ(defines("\xf0\x9f"), Names({})); // half a character
}

TEST(AnalyzeRTest, PackagesTheCodeAttaches)
{
    EXPECT_EQ(packages("library(purrr)\nrequire(\"dplyr\")\nlibrary(package = ggplot2)\nlibrary(purrr)"), Names({ "purrr", "dplyr", "ggplot2" }));
    EXPECT_EQ(packages("# library(nope)\nx <- \"library(nope)\"\nobj$library(nope)"), Names());
}

TEST(RStateTest, IsReadFromTheReply)
{
    const auto state = stateFromReply(replyWith({ { "status", "ok" }, { "data", { { "text/plain",
        R"({"search":[".GlobalEnv","package:purrr","package:stats","Autoloads","package:base"],"globals":["my_data"],"loaded":["rlang"]} )" } } } }));
    ASSERT_TRUE(state);
    EXPECT_EQ(state->packages, Names({ "purrr", "stats", "base" }));
    EXPECT_EQ(state->globals, Names({ "my_data" }));
    EXPECT_EQ(state->loaded, Names({ "rlang" }));
}

TEST(RStateTest, IsNotThereWhenTheKernelDidNotSay)
{
    EXPECT_FALSE(stateFromReply({ { "status", "ok" } }));
    EXPECT_FALSE(stateFromReply(replyWith({ { "status", "error" }, { "ename", "Error" } })));
    EXPECT_FALSE(stateFromReply(replyWith({ { "status", "ok" }, { "data", { { "text/plain", "not json" } } } })));
}

TEST(AttachCodeTest, AttachesQuietlyAndLeavesNoVariable)
{
    const std::string code = attachCode({ "purrr", "my\"pkg" });
    EXPECT_NE(code.find("c(\"purrr\", \"my\\\"pkg\")"), std::string::npos) << code;
    EXPECT_NE(code.find("try(suppressPackageStartupMessages(library(.jovian_p, character.only = TRUE))"), std::string::npos);
    EXPECT_TRUE(code.ends_with("rm(.jovian_p)"));
}

TEST(WithNamesTest, AddsWhatMatchesOnce)
{
    const json reply = { { "matches", { "walk", "walk2" } }, { "cursor_start", 0 }, { "cursor_end", 3 } };
    EXPECT_EQ(withNames(reply, "wal", 3, { "wallet", "x", "walk" })["matches"], json({ "walk", "walk2", "wallet" }));
    // nothing for an empty token
    EXPECT_EQ(withNames({ { "matches", json::array() }, { "cursor_start", 4 } }, "f(x ", 4, { "a" })["matches"], json::array());
    // the cursor counts code points
    EXPECT_EQ(withNames({ { "matches", json::array() }, { "cursor_start", 3 } }, "\xf0\x9f\x98\x80; ab", 5, { "abc" })["matches"], json({ "abc" }));
}

TEST(RunningCellsTest, KnowsTheStateLastSaidAndWhatRunsNow)
{
    RunningCells cells;
    EXPECT_FALSE(cells.any());
    cells.started("1", analyzeR("library(purrr)\na <- 1"));
    EXPECT_TRUE(cells.any());
    EXPECT_EQ(cells.state().packages, Names({ "purrr" }));
    cells.finished("1", RSessionState{ { "stats", "purrr" }, { "a" }, {} });
    EXPECT_FALSE(cells.isRunning("1"));
    cells.started("2", analyzeR("library(dplyr)\nlibrary(stats)\nb <- 2"));
    cells.started("3", analyzeR(""));
    cells.finished("3", std::nullopt); // a question: what is known stays
    EXPECT_EQ(cells.state().packages, Names({ "stats", "purrr", "dplyr" }));
    EXPECT_EQ(cells.state().globals, Names({ "a", "b" }));
    EXPECT_TRUE(cells.any());
}
