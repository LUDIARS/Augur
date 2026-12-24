// Domain: test-lifecycle
#include "fixtures.hpp"
#include "ledger/execution.hpp"
#include "ledger/execution_ingest.hpp"
#include "ledger/execution_plan.hpp"
#include "ledger/fields.hpp"
#include "ledger/operations.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_text.hpp"

#include "lapilli/test/check.hpp"

#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using augur::text_at;
using augur::testing::record;
using augur::zod::Json;

namespace {

const std::string head(40, 'a'), tree(40, 'c');

// setup・cleanup と、履歴の違うテストを持つ version 2 のリポ
struct Workspace {
    std::string root = augur::from_path(std::filesystem::temp_directory_path() /
                                        ("augur-execution-" + augur::run_id(augur::now())));
    std::string repo = root + "/repo", out = root + "/out";
    augur::AugurConfig config;
    int stored = 0;

    Workspace() {
        config.data_dir = root + "/data";
        config.buses.set("local", augur::BusConfig{});
        // 決まった時刻の結果を封印しても、古いと言って捨てられないようにする
        config.retention_days = 1e6;
        for (const std::string& folder : {repo + "/.augur", repo + "/.git", repo + "/test", out})
            std::filesystem::create_directories(augur::to_path(folder));
        write(repo + "/test/command.txt", "");
        write(repo + "/.git/HEAD", head + "\n");
        write(repo + "/.augur/tests.config.json",
              R"({"version":2,"repository":"Example/Repo","runners":{"command":{}}})");
        add("start db", {{"role", "setup"}});
        add("stop db", {{"role", "cleanup"}, {"cleanupOf", id("start db")}});
        add("stable", {{"requires", Json::array({id("start db")})}});
        for (const char* name : {"failing", "fresh", "flaky"}) add(name, {});
    }
    ~Workspace() { std::filesystem::remove_all(augur::to_path(root)); }

    static std::string id(const std::string& name) {
        return augur::test_id("Example/Repo", "test/command.txt", name);
    }
    static void write(const std::string& path, std::string_view text) {
        LAPILLI_CHECK(static_cast<bool>(augur::write_text(path, text)));
    }
    void add(const std::string& name, augur::testing::Fields fields) const {
        augur::TestRecord test = record(fields);
        test["name"] = name;
        test["id"] = id(name);
        test["file"] = "test/command.txt";
        test["runner"] = "command";
        test["command"] = Json::array({"true"});
        LAPILLI_CHECK(static_cast<bool>(augur::upsert_test(repo, test)));
    }
    // 1 回の実行。呼ぶたびに新しくなる
    void ran(const std::vector<std::pair<std::string, std::string>>& statuses, double ms = 40) {
        const std::string at =
            augur::to_iso(augur::now() - std::chrono::minutes(60) + std::chrono::seconds(++stored));
        Json results = Json::array();
        for (const auto& [name, status] : statuses)
            results.push_back({{"testId", id(name)}, {"status", status}, {"durationMs", ms}});
        auto store = augur::RunStore::open(config).value();
        LAPILLI_CHECK(static_cast<bool>(
            store.put({{"runId", "r-" + std::to_string(stored)},
                       {"repository", "Example/Repo"},
                       {"repoPath", repo},
                       {"headSha", "abc"},
                       {"branch", nullptr},
                       {"bundle",
                        {{"kind", "all"},
                         {"selector", nullptr},
                         {"testIds", Json::array()},
                         {"reason", Json::object()}}},
                       {"bus", "local"},
                       {"startedAt", at},
                       {"finishedAt", at},
                       {"durationMs", 1},
                       {"results", results},
                       {"summary",
                        {{"total", 0}, {"passed", 0}, {"failed", 0}, {"skipped", 0}, {"error", 0}}},
                       {"status", "passed"}})));
    }
    // base が今と同じ (実行宣言は変わっていない) ときの計画
    Json plan() const {
        augur::ExecPlanInput input;
        input.repo_path = repo;
        input.bundles = {"all"};
        input.subject = {
            {"prHeadSha", head}, {"baseSha", std::string(40, 'b')}, {"treeHash", tree}};
        const augur::TestRecords ledger = augur::read_validated_registry(repo).value();
        std::vector<Json> base(ledger.begin(), ledger.end());
        input.base_ledger = std::move(base);
        input.base_config = augur::read_json(repo + "/.augur/tests.config.json").value();
        auto built = augur::operations::exec_plan(config, input);
        LAPILLI_CHECK(static_cast<bool>(built));
        LAPILLI_CHECK(built.value().has_value());
        return *built.value();
    }
    // ノードの結果。既定は、何も出さずに 0 で終わったもの
    augur::LoadedOutcome outcome(const Json& plan, const Json& node, Json fields = Json::object(),
                                 std::string_view printed = "") const {
        const std::string name = text_at(node, "nodeId") + ".log";
        write(out + "/" + name, printed);
        const Json log{
            {"file", name}, {"sha256", augur::sha256_hex(printed)}, {"size", printed.size()}};
        Json value{{"schema", augur::node_outcome_schema_name},
                   {"executionPlanId", plan.at("executionPlanId")},
                   {"planDigest", plan.at("planDigest")},
                   {"nodeId", node.at("nodeId")},
                   {"nodeRunId", "nr-" + text_at(node, "nodeId")},
                   {"generation", 3},
                   {"termination", "exited"},
                   {"exitCode", 0},
                   {"startedAt", "2026-01-10T00:00:05.000Z"},
                   {"finishedAt", "2026-01-10T00:00:07.500Z"},
                   {"treeHashAtStart", tree},
                   {"treeHashAtEnd", tree},
                   {"stdout", log},
                   {"stderr", log}};
        value.update(fields);
        return {value, out};
    }
    void report(const augur::LoadedOutcome& loaded, const std::string& file) const {
        write(out + "/" + file, augur::stringify(loaded.outcome));
    }
};

const Json& node_of(const Json& plan, const std::string& test) {
    for (const Json& node : plan.at("nodes"))
        if (augur::includes(node.at("testIds"), Workspace::id(test))) return node;
    return plan.at("nodes").at(0);
}

std::vector<std::string> order_of(const Json& plan) {
    std::vector<std::string> names;
    for (const Json& node : plan.at("nodes"))
        names.push_back(
            text_at(plan.at("tests").at(node.at("testIds").at(0).get<std::string>()), "name"));
    return names;
}

augur::HistorySample sample(const char* status, double ms = 0) { return {status, ms}; }

} // namespace

// 正解は Node 版の canonicalJson と digestOf に同じ値を渡したもの
LAPILLI_TEST("canonical_json はキーを UTF-16 の順に並べ、空白を入れない") {
    const Json value =
        augur::js_parse(
            R"({"z":1,"a":[true,null,{"é":1.5,"e":1.0,"\uffff":"x","😀":"y"}],"":-0,"big":1e21,"text":"a\"b\n\u2028"})")
            .value();
    LAPILLI_CHECK_EQ(
        augur::canonical_json(value),
        std::string(
            "{\"\":0,\"a\":[true,null,{\"e\":1,\"é\":1.5,\"😀\":\"y\",\"\xef\xbf\xbf\":\"x\"}],"
            "\"big\":1e+21,\"text\":\"a\\\"b\\n\xe2\x80\xa8\",\"z\":1}"));
    LAPILLI_CHECK_EQ(
        augur::digest_of(value),
        std::string("9994939114ca47d0dd6ec5da3e0bed18b4c3c53868125cc7fb2e19ae44ff5bec"));
}

LAPILLI_TEST("計画の digest は、番号と作った時刻と digest そのものを含まない") {
    Json plan{{"schema", "x"}, {"nodes", Json::array()}};
    const std::string digest = augur::plan_digest_of(plan);
    plan["executionPlanId"] = "xp_1";
    plan["createdAt"] = "2026-01-01T00:00:00.000Z";
    plan["planDigest"] = digest;
    LAPILLI_CHECK_EQ(augur::plan_digest_of(plan), digest);
    plan["nodes"].push_back(1);
    LAPILLI_CHECK(augur::plan_digest_of(plan) != digest);
}

LAPILLI_TEST("計画の番号は xp_、秒までの時刻、4 桁の 16 進") {
    augur::Millis at{0};
    LAPILLI_CHECK(augur::parse_iso("2026-03-04T05:06:07.890Z", at));
    const std::string id = augur::execution_plan_id(at);
    LAPILLI_CHECK_EQ(id.substr(0, 19), std::string("xp_20260304T050607_"));
    LAPILLI_CHECK_EQ(id.size(), std::size_t{23});
    LAPILLI_CHECK(id.find_first_not_of("0123456789abcdef", 19) == std::string::npos);
}

LAPILLI_TEST("bus は、最初に出てくる形の正しい bus: のタグ") {
    LAPILLI_CHECK(!augur::tagged_bus(record()).has_value());
    LAPILLI_CHECK_EQ(
        augur::tagged_bus(record({{"tags", {"slow", "bus:", "bus:a b", "bus:win-1.x", "bus:y"}}}))
            .value(),
        std::string("win-1.x"));
    LAPILLI_CHECK(
        !augur::tagged_bus(record({{"tags", Json::array({"bus:" + std::string(65, 'a')})}})));
}

LAPILLI_TEST("予測可能性は、直近の結果・回数・ぶれ・変更との近さで決まる") {
    augur::PredictabilityContext context;
    const auto assess = [&](const std::vector<augur::HistorySample>& samples,
                            const augur::TestRecord& test = record()) {
        return augur::assess_predictability(test, samples, context);
    };
    const std::vector<augur::HistorySample> steady{
        sample("passed", 30), sample("passed", 0),  sample("passed", 10), sample("passed", 50),
        sample("passed", 20), sample("passed", 40), sample("passed", 900)};
    // 0 は数えず、新しい 5 件 (30・10・50・20・40) の中央値
    LAPILLI_CHECK_EQ(
        augur::stringify(assess(steady)),
        std::string(
            R"({"class":"stable","passRate":1,"samples":7,"flips":0,"lastStatus":"passed","proximity":"unknown","expectedMs":30})"));
    LAPILLI_CHECK_EQ(
        augur::stringify(assess({})),
        std::string(
            R"({"class":"unknown","passRate":null,"samples":0,"flips":0,"lastStatus":null,"proximity":"unknown","expectedMs":null})"));
    // 偶数個なら、まんなかの 2 つの平均
    LAPILLI_CHECK_EQ(assess({sample("passed", 10), sample("passed", 31)}).at("expectedMs"),
                     Json(20.5));
    LAPILLI_CHECK_EQ(text_at(assess({sample("passed"), sample("passed")}), "class"),
                     std::string("unknown"));
    LAPILLI_CHECK_EQ(
        text_at(assess({sample("error"), sample("passed"), sample("passed")}), "class"),
        std::string("failing"));
    // 直近は通っているが、通る・落ちるが 2 回入れ替わっている
    const Json flaky =
        assess({sample("passed"), sample("failed"), sample("passed"), sample("passed")});
    LAPILLI_CHECK_EQ(text_at(flaky, "class"), std::string("volatile"));
    LAPILLI_CHECK_EQ(flaky.at("flips"), Json(2));
    LAPILLI_CHECK_EQ(flaky.at("passRate"), Json(0.75));
    // 入れ替わりは 1 回でも、通った割合が 0.9 に届かない
    LAPILLI_CHECK_EQ(
        text_at(assess({sample("passed"), sample("passed"), sample("passed"), sample("failed")}),
                "class"),
        std::string("volatile"));
    LAPILLI_CHECK_EQ(text_at(assess(steady, record({{"status", "candidate"}})), "class"),
                     std::string("unknown"));

    context.changed_anchors = std::set<std::string>{"anchor-a"};
    LAPILLI_CHECK_EQ(text_at(assess(steady), "class"), std::string("exposed"));
    LAPILLI_CHECK_EQ(text_at(assess(steady), "proximity"), std::string("changed"));
    context.changed_anchors = std::set<std::string>{"elsewhere"};
    LAPILLI_CHECK_EQ(text_at(assess(steady), "class"), std::string("stable"));
    LAPILLI_CHECK_EQ(text_at(assess(steady), "proximity"), std::string("unrelated"));
    context.changed_paths = std::set<std::string>{"test/example.test.ts"};
    LAPILLI_CHECK_EQ(text_at(assess(steady), "class"), std::string("unknown"));
    context.changed_paths.reset();
    context.declaration_changed = true;
    LAPILLI_CHECK_EQ(text_at(assess(steady), "class"), std::string("unknown"));
}

LAPILLI_TEST("読めないものから先に始め、setup は待つものの前、cleanup は最後") {
    Workspace space;
    for (int run = 0; run < 4; ++run)
        space.ran({{"stable", "passed"},
                   {"start db", "passed"},
                   {"stop db", "passed"},
                   {"failing", run == 3 ? "failed" : "passed"},
                   {"flaky", run % 2 == 0 ? "failed" : "passed"}});
    const Json plan = space.plan();
    LAPILLI_CHECK(order_of(plan) == (std::vector<std::string>{"failing", "fresh", "flaky",
                                                              "start db", "stable", "stop db"}));
    const Json& classes = plan.at("predictability");
    LAPILLI_CHECK_EQ(text_at(classes.at(Workspace::id("failing")), "class"),
                     std::string("failing"));
    LAPILLI_CHECK_EQ(text_at(classes.at(Workspace::id("fresh")), "class"), std::string("unknown"));
    LAPILLI_CHECK_EQ(text_at(classes.at(Workspace::id("flaky")), "class"), std::string("volatile"));
    LAPILLI_CHECK_EQ(text_at(classes.at(Workspace::id("stable")), "class"), std::string("stable"));

    const Json &setup = node_of(plan, "start db"), &stable = node_of(plan, "stable"),
               &cleanup = node_of(plan, "stop db");
    LAPILLI_CHECK_EQ(stable.at("requires"), Json::array({setup.at("nodeId")}));
    LAPILLI_CHECK_EQ(cleanup.at("cleanupOf"), setup.at("nodeId"));
    LAPILLI_CHECK_EQ(text_at(setup, "role"), std::string("setup"));
    LAPILLI_CHECK_EQ(stable.at("cost").at("expectedMs"), Json(40));
    LAPILLI_CHECK_EQ(text_at(stable.at("cost"), "expectedMsSource"), std::string("history"));
    LAPILLI_CHECK_EQ(text_at(node_of(plan, "fresh").at("cost"), "expectedMsSource"),
                     std::string("default"));
    // setup と cleanup は必須ではない
    LAPILLI_CHECK_EQ(plan.at("requiredTestIds").size(), std::size_t{4});
    LAPILLI_CHECK_EQ(plan.at("reason").at(Workspace::id("start db")),
                     Json("requires:" + Workspace::id("stable")));
    LAPILLI_CHECK_EQ(plan.at("reason").at(Workspace::id("stop db")),
                     Json("cleanup-of:" + Workspace::id("start db")));

    // 書き出した計画は、読み戻して同じものだと確かめられる。書き換えれば通らない
    LAPILLI_CHECK_EQ(augur::plan_digest_of(plan), text_at(plan, "planDigest"));
    Workspace::write(space.root + "/plan.json", augur::stringify(plan, 2));
    LAPILLI_CHECK(augur::read_plan_file(space.root + "/plan.json").value() == plan);
    Json edited = plan;
    edited["requiredTestIds"] = Json::array();
    Workspace::write(space.root + "/plan.json", augur::stringify(edited));
    LAPILLI_CHECK_EQ(augur::read_plan_file(space.root + "/plan.json").error().code,
                     std::string("plan_digest_mismatch"));
}

LAPILLI_TEST("base が無ければ、どの実行宣言も変わったと扱う") {
    Workspace space;
    for (int run = 0; run < 4; ++run) space.ran({{"fresh", "passed"}});
    augur::ExecPlanInput input;
    input.repo_path = space.repo;
    input.bundles = {"ids:" + Workspace::id("fresh")};
    input.subject = {{"prHeadSha", head}, {"baseSha", head}, {"treeHash", tree}};
    const Json plan = *augur::operations::exec_plan(space.config, input).value();
    LAPILLI_CHECK_EQ(plan.at("nodes").at(0).at("declarationChanged"), Json(true));
    LAPILLI_CHECK_EQ(text_at(plan.at("nodes").at(0), "predictability"), std::string("unknown"));

    input.subject["prHeadSha"] = std::string(40, 'd');
    LAPILLI_CHECK_EQ(augur::operations::exec_plan(space.config, input).error().code,
                     std::string("subject_head_mismatch"));
    input.plan_schema = 2;
    const auto unsupported = augur::operations::exec_plan(space.config, input).error();
    LAPILLI_CHECK_EQ(unsupported.code, std::string("schema_unsupported"));
    LAPILLI_CHECK_EQ(unsupported.exit_code(), 1);
}

LAPILLI_TEST("ノードの結果は、runner の出力がそう言うときだけ passed になる") {
    Workspace space;
    const Json plan = space.plan();
    const Json& node = node_of(plan, "stable");
    const auto results = [&](Json fields) {
        return augur::ingest_outcome(plan, space.outcome(plan, node, std::move(fields)));
    };
    // command の runner は時間を出さないので、ノード全体の時間 (2.5 秒) を使う
    LAPILLI_CHECK_EQ(augur::stringify(results(Json::object()).value().at(0)),
                     R"({"testId":")" + Workspace::id("stable") +
                         R"(","status":"passed","durationMs":2500,"nodeId":")" +
                         text_at(node, "nodeId") + "\"}");
    LAPILLI_CHECK_EQ(text_at(results({{"exitCode", 2}}).value().at(0), "status"),
                     std::string("failed"));
    const Json blocked =
        results({{"termination", "not_started"}, {"blockedBy", {"n-1"}}}).value().at(0);
    LAPILLI_CHECK_EQ(text_at(blocked, "status"), std::string("not_run"));
    LAPILLI_CHECK_EQ(blocked.at("durationMs"), Json(0));
    LAPILLI_CHECK_EQ(blocked.at("blockedBy"), Json::array({"n-1"}));
    LAPILLI_CHECK_EQ(text_at(results({{"termination", "timed_out"}}).value().at(0), "reason"),
                     std::string("timed_out"));
    // 試したツリーが計画のものでなければ、0 で終わっていても error
    const Json moved = results({{"treeHashAtEnd", std::string(40, 'd')}}).value().at(0);
    LAPILLI_CHECK_EQ(text_at(moved, "status"), std::string("error"));
    LAPILLI_CHECK_EQ(text_at(moved, "reason"), std::string("tree_changed"));
    LAPILLI_CHECK_EQ(results({{"exitCode", nullptr}}).error().code, std::string("outcome_invalid"));
    LAPILLI_CHECK_EQ(results({{"planDigest", std::string(64, '0')}}).error().code,
                     std::string("plan_digest_mismatch"));
    LAPILLI_CHECK_EQ(results({{"nodeId", "n-000000000000"}}).error().code,
                     std::string("node_unknown"));
    // 記録された大きさと hash に合わないログは読まない
    augur::LoadedOutcome tampered = space.outcome(plan, node);
    Workspace::write(space.out + "/" + text_at(tampered.outcome.at("stdout"), "file"), "edited");
    LAPILLI_CHECK_EQ(augur::ingest_outcome(plan, tampered).error().code,
                     std::string("outcome_invalid"));
}

LAPILLI_TEST("封印は必須のテストが全部 passed のときだけ passed") {
    const Json required{"a", "b"};
    const auto status = [&](const char* a, const char* b) {
        return augur::sealed_status(required, {{{"testId", "a"}, {"status", a}},
                                               {{"testId", "b"}, {"status", b}},
                                               {{"testId", "setup"}, {"status", "failed"}}});
    };
    LAPILLI_CHECK_EQ(status("passed", "passed"), std::string("passed"));
    LAPILLI_CHECK_EQ(status("passed", "failed"), std::string("failed"));
    LAPILLI_CHECK_EQ(status("failed", "error"), std::string("failed"));
    for (const char* other : {"error", "skipped", "not_run", "cancelled"})
        LAPILLI_CHECK_EQ(status("passed", other), std::string("error"));
    LAPILLI_CHECK_EQ(augur::sealed_status(required, {}), std::string("error"));
    LAPILLI_CHECK_EQ(augur::sealed_status(Json::array(), {}), std::string("error"));
}

LAPILLI_TEST("seal は全ノードの結果から 1 件の記録を作り、保存する") {
    Workspace space;
    const Json plan = space.plan();
    Workspace::write(space.root + "/plan.json", augur::stringify(plan));
    // 2 つのノードだけが報告した。残りは not_run になる
    space.report(space.outcome(plan, node_of(plan, "start db"),
                               {{"startedAt", "2026-01-10T00:00:01.000Z"},
                                {"finishedAt", "2026-01-10T00:00:02.000Z"}}),
                 "b.json");
    space.report(space.outcome(plan, node_of(plan, "stable"),
                               {{"startedAt", "2026-01-10T00:00:03.000Z"},
                                {"finishedAt", "2026-01-10T00:00:09.250Z"}}),
                 "a.json");
    Workspace::write(space.out + "/notes.json", R"({"schema":"notes/1"})");
    const Json sealed =
        augur::operations::seal(space.config, space.root + "/plan.json", space.out, space.repo)
            .value();
    LAPILLI_CHECK_EQ(text_at(sealed, "status"), std::string("error"));
    LAPILLI_CHECK_EQ(text_at(sealed, "startedAt"), std::string("2026-01-10T00:00:01.000Z"));
    LAPILLI_CHECK_EQ(text_at(sealed, "finishedAt"), std::string("2026-01-10T00:00:09.250Z"));
    LAPILLI_CHECK_EQ(sealed.at("durationMs"), Json(8250));
    LAPILLI_CHECK_EQ(text_at(sealed, "bus"), std::string("execution-plan"));
    LAPILLI_CHECK_EQ(text_at(sealed, "headSha"), head);
    LAPILLI_CHECK_EQ(
        augur::stringify(sealed.at("summary")),
        std::string(
            R"({"total":6,"passed":2,"failed":0,"skipped":0,"error":0,"notRun":4,"cancelled":0})"));
    LAPILLI_CHECK_EQ(sealed.at("plan").at("generation"), Json(3));
    LAPILLI_CHECK_EQ(sealed.at("plan").at("planDigest"), plan.at("planDigest"));
    // ノードは計画の順。報告の無いものは missing
    LAPILLI_CHECK_EQ(sealed.at("nodes").size(), plan.at("nodes").size());
    LAPILLI_CHECK_EQ(augur::stringify(sealed.at("nodes").at(0)),
                     R"({"nodeId":")" + text_at(plan.at("nodes").at(0), "nodeId") +
                         R"(","nodeRunId":null,"termination":"missing","durationMs":0})");
    for (const Json& node : sealed.at("nodes"))
        if (node.at("nodeId") == node_of(plan, "stable").at("nodeId")) {
            LAPILLI_CHECK_EQ(node.at("durationMs"), Json(6250));
            LAPILLI_CHECK_EQ(text_at(node, "termination"), std::string("exited"));
        }
    LAPILLI_CHECK_EQ(text_at(sealed.at("results").at(0), "reason"), std::string("missing_outcome"));

    const auto store = augur::RunStore::open(space.config).value();
    LAPILLI_CHECK(store.get(text_at(sealed, "runId")).value().value() == sealed);

    // 同じノードの結果が 2 つあれば封印しない
    space.report(space.outcome(plan, node_of(plan, "stable")), "c.json");
    LAPILLI_CHECK_EQ(
        augur::operations::seal(space.config, space.root + "/plan.json", space.out, space.repo)
            .error()
            .code,
        std::string("outcome_duplicate"));
}
