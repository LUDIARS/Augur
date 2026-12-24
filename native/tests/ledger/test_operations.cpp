// Domain: test-lifecycle
#include "fixtures.hpp"
#include "ledger/fields.hpp"
#include "ledger/operations.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_text.hpp"

#include "lapilli/test/check.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace operations = augur::operations;
using augur::testing::record;
using augur::zod::Json;

namespace {
// 台帳 3 件と実行記録 1 件を持つリポ
struct Workspace {
    std::string root = augur::from_path(std::filesystem::temp_directory_path() /
                                        ("augur-operations-" + augur::run_id(augur::now())));
    std::string repo = root + "/repo";
    augur::AugurConfig config;

    Workspace() {
        config.data_dir = root + "/data";
        config.repositories.set("Example/Repo", repo);
        for (const char* folder : {"/.augur", "/test", "/spec/domains"})
            std::filesystem::create_directories(augur::to_path(repo + folder));
        write("/test/example.test.ts", "");
        write(
            "/.augur/tests.config.json",
            R"({"repository":"Example/Repo","quota":{"domains":{"billing":{"priority":"low"}}}})");
        write("/spec/domains/feature.domain.json",
              R"({"name":"feature","description":"主な機能"})");
        write("/spec/domains/broken.domain.json", "{");
        add("one", {{"passStreak", 2}, {"lastRunAt", "2026-01-02T00:00:00.000Z"}});
        add("two", {{"status", "retired"},
                    {"domains", {{"business", {"feature", "billing"}}, {"program", {"b", "a"}}}}});
        add("three", {{"domains", {{"business", Json::array()}, {"program", {"shared:tools"}}}}});
    }
    ~Workspace() { std::filesystem::remove_all(augur::to_path(root)); }

    void write(const std::string& path, std::string_view text) const {
        LAPILLI_CHECK(static_cast<bool>(augur::write_text(repo + path, text)));
    }
    void add(const std::string& name, augur::testing::Fields fields) const {
        augur::TestRecord test = record(fields);
        test["name"] = name;
        test["id"] = augur::test_id("Example/Repo", "test/example.test.ts", name);
        LAPILLI_CHECK(static_cast<bool>(augur::upsert_test(repo, test)));
    }
    // 台帳の 1 件目だけを動かした記録
    std::string store_run() const {
        const std::string at = augur::to_iso(augur::now());
        const std::string id = augur::test_id("Example/Repo", "test/example.test.ts", "one");
        const Json run{
            {"runId", "r-1"},
            {"repository", "Example/Repo"},
            {"repoPath", repo},
            {"headSha", "abc"},
            {"branch", nullptr},
            {"bundle",
             {{"kind", "all"},
              {"selector", nullptr},
              {"testIds", Json::array({id})},
              {"reason", {{id, "all"}}}}},
            {"bus", "local"},
            {"startedAt", at},
            {"finishedAt", at},
            {"durationMs", 1},
            {"results", Json::array()},
            {"summary", {{"total", 0}, {"passed", 0}, {"failed", 0}, {"skipped", 0}, {"error", 0}}},
            {"status", "passed"}};
        auto store = augur::RunStore::open(config).value();
        LAPILLI_CHECK(static_cast<bool>(store.put(run)));
        return at;
    }
};
} // namespace

// 正解は、同じリポで Node 版の catalog() を動かしたもの
LAPILLI_TEST("catalog は業務ドメインごとに、テスト・枠・最後の実行を並べる") {
    const Workspace space;
    const std::string at = space.store_run();
    Json catalog = operations::catalog(space.config, space.repo).value();
    LAPILLI_CHECK_EQ(augur::text_at(catalog, "repository"), std::string("Example/Repo"));
    LAPILLI_CHECK(augur::text_at(catalog, "generatedAt") >= at);
    const std::string
        one =
            R"({"id":"t-4b981ea07938","name":"one","kind":"assurance","status":"active","runtime":false,"always":false,"file":"test/example.test.ts","lastRunAt":"2026-01-02T00:00:00.000Z","passStreak":2})",
        two =
            R"({"id":"t-2b39696965ed","name":"two","kind":"assurance","status":"retired","runtime":false,"always":false,"file":"test/example.test.ts","passStreak":0})",
        three =
            R"({"id":"t-531ac1662e78","name":"three","kind":"assurance","status":"active","runtime":false,"always":false,"file":"test/example.test.ts","passStreak":0})";
    const Json& domains = catalog.at("domains");
    LAPILLI_CHECK_EQ(
        augur::stringify(domains.at(0)),
        R"json({"business":"(unowned)","quota":{"max":12,"active":1,"probation":0,"retired":0},"programDomains":["shared:tools"],"tests":[)json" +
            three + "]}");
    LAPILLI_CHECK_EQ(
        augur::stringify(domains.at(1)),
        R"({"business":"billing","quota":{"max":6,"active":0,"probation":0,"retired":1},"programDomains":["a","b"],"tests":[)" +
            two + "]}");
    LAPILLI_CHECK_EQ(
        augur::stringify(domains.at(2)),
        R"({"business":"feature","description":"主な機能","quota":{"max":12,"active":1,"probation":0,"retired":1},"programDomains":["a","b","domain-logic/example"],"tests":[)" +
            two + "," + one + R"(],"lastRun":{"runId":"r-1","at":")" + at +
            R"(","status":"passed"}})");
}

LAPILLI_TEST("リポは場所でも、設定にある名前でも指せる") {
    const Workspace space;
    LAPILLI_CHECK_EQ(operations::resolve_repository(space.config, "Example/Repo", {}).value(),
                     space.repo);
    LAPILLI_CHECK_EQ(
        operations::resolve_repository(space.config, "Example/Repo", "/x/../y").value(),
        augur::resolve_path("/y"));
    LAPILLI_CHECK_EQ(operations::resolve_repository(space.config, "a/b", {}).error().message,
                     std::string("repository is not configured: a/b"));
    LAPILLI_CHECK_EQ(operations::resolve_repository(space.config, {}, {}).error().message,
                     std::string("repository or repoPath is required"));
}
