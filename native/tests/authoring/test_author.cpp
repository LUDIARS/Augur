// Domain: test-lifecycle
// 計画からテストを作る所 (test/tests/author/*.test.ts)。Claude は node の小さな身代わり
#include "authoring/operations.hpp"
#include "authoring/patterns.hpp"
#include "fixtures.hpp"

#include "lapilli/test/check.hpp"

#include <filesystem>

using namespace augur;
using namespace augur::authoring;
using fixtures::json;
using fixtures::Repo;
using fixtures::target;

namespace {

const std::string body = R"(describe("Assurance: calculate", () => { test("x", () => {}); });)";

// どんな依頼にも response を返す Claude と、書いたテストが status になる実行
struct Stand {
    Repo repo;
    std::string status = "passed";
    int runs = 0;

    explicit Stand(const std::string& response, const std::vector<Json>& targets) {
        repo.write("../claude.mjs",
                   "process.stdin.resume(); process.stdin.on('end', () => "
                   "process.stdout.write(" +
                       lapilli::json::stringify(Json(response)) + "));\n");
        fixtures::save_plan(repo, targets);
    }
    Expected<Json> author(AuthorInput input) {
        repo.config.authoring_model = "claude-test";
        input.plan_id = fixtures::plan_number;
        input.repo_path = repo.path;
        Operations operations{
            repo.config, repo.plans, fixtures::offline(), {}, fixtures::fixed_time};
        operations.authoring.claude.command = "node";
        operations.authoring.claude.prefix_args = {repo.root + "/claude.mjs"};
        operations.authoring.run = [this](const RunInput& run, const Step&) -> Expected<RunRecord> {
            ++runs;
            LAPILLI_CHECK(!run.promote && run.bundle.kind == "ids");
            return Json{{"runId", "r-1"},
                        {"status", status},
                        {"summary", {{"total", 1}}},
                        {"results", {{{"testId", *run.bundle.selector}, {"status", status}}}}};
        };
        return operations.author(input);
    }
    Json author() {
        AuthorInput input;
        input.author = "claude-cli";
        return author(input).value();
    }
};

ClaudeRequest request(const std::string& runner = "vitest", bool existing = false) {
    ClaudeRequest out;
    out.file = "test/generated.test.ts";
    out.runner = runner;
    out.brief = target("x").at("brief");
    out.existing_file = existing;
    return out;
}
std::string refusal(const std::string& text, const ClaudeRequest& to = request()) {
    const auto result = validate_body(text, to);
    return result ? "" : result.error().message;
}

} // namespace

LAPILLI_TEST("session は依頼文を返すだけで、何も書かない") {
    Stand stand("", {target("assurance:anchor-a")});
    const Json result = stand.author(AuthorInput{}).value();
    LAPILLI_CHECK_EQ(result.at("briefs").size(), std::size_t{1});
    LAPILLI_CHECK(result.at("authored").empty());
    LAPILLI_CHECK(!file_exists(stand.repo.path + "/test/generated.test.ts"));
    LAPILLI_CHECK_EQ(stand.runs, 0);
}

LAPILLI_TEST("before は番号だけを受ける。git は呼ばない") {
    Stand stand("", {});
    AuthorInput input;
    input.before = "--force";
    LAPILLI_CHECK_EQ(stand.author(input).error().message,
                     std::string("before must be a 7-64 character hexadecimal SHA"));
}

LAPILLI_TEST("通ったテストは目印つきで書かれ、active になる") {
    Stand stand(Json{{"body", body}}.dump(), {target("assurance:anchor-a")});
    const Json result = stand.author();
    LAPILLI_CHECK(result.at("failed").empty());
    LAPILLI_CHECK(result.at("authored").at(0).at("status") == "active");
    const std::string id = result.at("authored").at(0).at("id").get<std::string>();
    LAPILLI_CHECK_EQ(
        stand.repo.read("test/generated.test.ts"),
        "// @augur test:" + id + " plan:" + fixtures::plan_number + "\n" + body + "\n");
}

LAPILLI_TEST("落ちたテストは candidate のまま") {
    Stand stand(Json{{"body", body}}.dump(), {target("assurance:anchor-a")});
    stand.status = "failed";
    const Json result = stand.author();
    LAPILLI_CHECK(result.at("failed").at(0).at("reason") == "new test did not pass");
    LAPILLI_CHECK(load_registry(stand.repo.path).value().at(0).at("status") == "candidate");
}

LAPILLI_TEST("依頼に反する返事は、ファイルにも台帳にも書かない") {
    Stand stand("{\"body\":\"test('network', () => {})\"}", {target("assurance:anchor-a")});
    const Json result = stand.author();
    LAPILLI_CHECK(result.at("failed").at(0).at("reason") ==
                  "Claude body contains forbidden term: network");
    LAPILLI_CHECK(result.at("dropped").at(0).at("reason") == "author_failed");
    LAPILLI_CHECK(!file_exists(stand.repo.path + "/test/generated.test.ts"));
    LAPILLI_CHECK(load_registry(stand.repo.path).value().empty());
    LAPILLI_CHECK_EQ(stand.runs, 0);
}

#ifndef _WIN32 // シンボリックリンクを作る権限が、いつもあるとは限らない
LAPILLI_TEST("リポの外を指すリンクには書かない") {
    Stand stand(Json{{"body", body}}.dump(), {target("assurance:anchor-a")});
    stand.repo.write("../outside.ts", "outside\n");
    std::filesystem::create_symlink("../../outside.ts",
                                    to_path(stand.repo.path + "/test/generated.test.ts"));
    const Json result = stand.author();
    LAPILLI_CHECK(result.at("failed").at(0).at("reason") == "unsafe repository path");
    LAPILLI_CHECK_EQ(stand.repo.read("../outside.ts"), std::string("outside\n"));
}
#endif

LAPILLI_TEST("CLI が無ければ、残りも試さずに止まる") {
    Stand stand("", {target("a"), target("b", "test/b.test.ts")});
    ClaudeOptions missing;
    missing.command = "augur-no-such-claude";
    ClaudeRequest ask = request();
    ask.model = "claude-test";
    const Error error = generate_with_claude(ask, missing).error();
    LAPILLI_CHECK_EQ(error.message, std::string("claude CLI not found: augur-no-such-claude"));
    LAPILLI_CHECK_EQ(error.exit_code, 2);
}

LAPILLI_TEST("本文が名乗るファイル") {
    const std::string wrong = "Claude body names an unplanned file: ";
    LAPILLI_CHECK_EQ(refusal("// file: test/other.ts\n" + body), wrong + "test/other.ts");
    LAPILLI_CHECK_EQ(refusal(body + "\n#PATH :\n src/x.ts"), wrong + "src/x.ts");
    LAPILLI_CHECK_EQ(refusal("--- a/test/generated.test.ts\n+++ b/no.ts\n" + body),
                     wrong + "no.ts");
    LAPILLI_CHECK_EQ(refusal("+++ a/\n" + body), wrong + "a/");
    LAPILLI_CHECK_EQ(refusal("file: ./test/generated.test.ts\n--- /dev/null\n" + body), "");
    LAPILLI_CHECK_EQ(refusal("const file: x = 1;\n" + body), "");
}

LAPILLI_TEST("runner が読める形か") {
    const auto readable = [](const char* runner, const std::string& text) {
        return refusal(text, request(runner)).empty();
    };
    LAPILLI_CHECK(readable("vitest", "it ('a')") && !readable("vitest", "submit('a')"));
    LAPILLI_CHECK(readable("cargo", "# [ test ]") && !readable("cargo", "[test]"));
    LAPILLI_CHECK(readable("gtest", "TEST_P(A, B)") && !readable("gtest", "TEST_X(A, B)"));
    LAPILLI_CHECK(readable("unity", "[ UnityTest ]") && !readable("unity", "[Tests]"));
    LAPILLI_CHECK(readable("command", "echo"));
    LAPILLI_CHECK_EQ(refusal(body, request("vitest", true)), "");
    LAPILLI_CHECK_EQ(refusal("test('a')", request("vitest", true)),
                     "an existing Vitest file may only receive a describe block");
}

LAPILLI_TEST("計画からの登録: 目印か題名のあるファイルだけ") {
    Repo repo;
    const std::vector<Json> targets{
        target("header", "test/header.test.ts"), target("title", "test/title.test.ts"),
        target("neither", "test/example.test.ts"), target("missing", "test/missing.test.ts")};
    fixtures::save_plan(repo, targets);
    repo.write(
        "test/header.test.ts",
        "// @augur test:" + test_id("Example/Repo", "test/header.test.ts", "Assurance: calculate") +
            "\n// @augur ux: scenario:2, scenario:1\n");
    repo.write("test/title.test.ts", "describe('Assurance: calculate')");
    const Operations operations{
        repo.config, repo.plans, fixtures::offline(), {}, fixtures::fixed_time};
    const Json result = operations.register_from_plan(repo.path, fixtures::plan_number).value();
    LAPILLI_CHECK_EQ(result.at("registered").size(), std::size_t{2});
    LAPILLI_CHECK(result.at("registered").at(0).at("uxRefs") == Json({"scenario:1", "scenario:2"}));
    LAPILLI_CHECK_EQ(fixtures::column(result.at("unmatched"), "reason"),
                     (std::vector<std::string>{"no matching @augur header or title",
                                               "planned file does not exist"}));
}
