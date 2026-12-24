// Domain: test-planning-engine
// 旗から依頼を組み立てるところ (test/cli/plan.test.ts から)。git は身代わり。
#include "planning/request.hpp"

#include "lapilli/test/check.hpp"

#include <string>
#include <vector>

using augur::planning::GatherIo;
using augur::planning::GitResult;
using augur::zod::Json;

namespace {

struct Fixture {
    std::vector<std::string> warnings;
    std::string input;
    std::vector<std::vector<std::string>> calls;
    GitResult diff{true, "diff --git a/x b/x\n+added\n", ""}, names{true, "src/a.ts\r\nb.ts\n", ""};

    augur::Expected<Json> build(const std::vector<std::string>& argv) {
        const GatherIo io{
            .cwd = "/nonexistent",
            .warn = [this](const std::string& message) { warnings.push_back(message); },
            .read_stdin = [this]() -> const std::string& { return input; },
            .git =
                [this](const std::vector<std::string>& args, const std::string&) {
                    calls.push_back(args);
                    return args[1] == "--name-only" ? names : diff;
                }};
        return augur::planning::build_request(augur::parse_args(argv).value(), io);
    }
};

} // namespace

LAPILLI_TEST("差分とファイル名を git から集める") {
    Fixture fixture;
    const Json change = fixture.build({"plan", " x ", "--base", "main"}).value().at("change");
    LAPILLI_CHECK_EQ(lapilli::json::stringify(change),
                     std::string(R"({"diff":"diff --git a/x b/x\n+added\n",)"
                                 R"("changedFiles":["src/a.ts","b.ts"]})"));
    LAPILLI_CHECK(fixture.calls[0] == std::vector<std::string>({"diff", "--no-ext-diff", "main"}));
}

LAPILLI_TEST("--no-git なら git を呼ばない") {
    Fixture fixture;
    LAPILLI_CHECK(!fixture.build({"plan", "x", "--no-git"}).value().contains("change"));
    LAPILLI_CHECK(fixture.calls.empty());
}

LAPILLI_TEST("git の失敗では止まらない") {
    Fixture fixture;
    fixture.names.ok = false;
    LAPILLI_CHECK(!fixture.build({"plan", "x"}).value().at("change").contains("changedFiles"));
    LAPILLI_CHECK_EQ(fixture.warnings.at(0),
                     std::string("git diff --name-only HEAD failed; changed file list is empty"));
    fixture.diff = {false, "", " not a repository\n"};
    LAPILLI_CHECK(!fixture.build({"plan", "x"}).value().contains("change"));
    LAPILLI_CHECK_EQ(fixture.warnings.at(1),
                     std::string("git diff HEAD failed; planning without change signals: "
                                 "not a repository"));
}

LAPILLI_TEST("失敗の記録は標準入力からも読める") {
    Fixture fixture;
    fixture.input = "expected [] to equal [1]";
    const Json request =
        fixture.build({"plan", "x", "--no-git", "--failure-log", "-", "--failure-exit", "1"})
            .value();
    LAPILLI_CHECK_EQ(lapilli::json::stringify(request.at("failure")),
                     std::string(R"({"exitCode":1,"stdout":"expected [] to equal [1]"})"));
}

LAPILLI_TEST("--request は、集める旗と一緒に使えない") {
    Fixture fixture;
    fixture.input = R"({"objective":{"kind":"security","description":"x"}})";
    LAPILLI_CHECK(fixture.build({"plan", "--request", "-"}).value().at("objective").at("kind") ==
                  "security");
    const auto refused = fixture.build({"plan", "--request", "-", "--base", "main"});
    LAPILLI_CHECK_EQ(refused.error().message,
                     std::string("--base cannot be combined with --request"));
    LAPILLI_CHECK_EQ(refused.error().exit_code, 1);
}
