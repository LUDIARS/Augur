// Domain: contract-observation
// 観測を読む所と集計
// (test/contracts/{events,aggregate,acceptance,log-lines,collect-streaming}.test.ts)
#include "contracts/aggregate.hpp"
#include "contracts/log_lines.hpp"
#include "contracts/report.hpp"
#include "contracts/summary.hpp"
#include "project_folder.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"

#include "lapilli/json.hpp"
#include "lapilli/test/check.hpp"
#include "lapilli/text.hpp"

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace contracts = augur::contracts;
using lapilli::Json;

contracts::ContractsManifest manifest(double sample = 1) {
    contracts::ContractsManifest out;
    out.contracts = {
        {"C-1", "C-1 covered one", "alpha", "src/a.ts", "contracts/a.contract.ts", sample},
        {"C-2", "C-2 violated one", "beta", "src/b.ts", "contracts/b.contract.ts", 1},
        {"C-3", "C-3 uncovered one", "gamma", "src/c.ts", "contracts/c.contract.ts", 1}};
    return out;
}
const contracts::ActiveMarkers markers{{"C-1", "m1"}, {"C-2", "m2"}, {"C-3", "m3"}};

std::string observed(const std::string& contract, const std::string& id, const std::string& at) {
    return Json{{"msg", "contract observed"},
                {"ctx", {{"contract", contract}, {"id", id}, {"phase", "ok"}, {"observed_at", at}}}}
        .dump();
}
std::string violated(const std::string& at, const std::string& phase, const std::string& reason) {
    return Json{{"msg", "contract violated"},
                {"ctx",
                 {{"contract", "C-2"},
                  {"id", "m2"},
                  {"phase", phase},
                  {"reason", reason},
                  {"observed_at", at},
                  {"where", "src/b.ts:88"}}}}
        .dump();
}
const std::vector<std::string> lines{
    observed("C-1", "m1", "2026-09-05T00:00:00.000Z"),
    observed("C-1", "m1", "2026-09-05T00:00:05.000Z"),
    observed("C-2", "m2", "2026-09-05T00:00:01.000Z"),
    violated("2026-09-05T00:00:02.000Z", "post", "registry shrank"),
    violated("2026-09-05T00:00:03.000Z", "pre", "unknown kind"),
};

Json aggregate(const std::vector<std::string>& input, const contracts::ContractWindow& window = {},
               const contracts::ActiveMarkers& active = markers) {
    contracts::ContractAccumulator accumulator(manifest(), active, window);
    for (const std::string& line : input)
        if (const auto event = contracts::normalize_contract_event(line)) accumulator.add(*event);
    return accumulator.finish();
}

std::vector<std::string> read_lines(const std::string& folder) {
    std::vector<std::string> out;
    const auto read = contracts::for_each_log_line(
        folder, [&](std::string_view line) { out.emplace_back(line); });
    LAPILLI_CHECK(static_cast<bool>(read));
    return out;
}

} // namespace

LAPILLI_TEST("集計は Node 版の正解データと 1 バイトも違わない") {
    const Json summary = aggregate(lines, {"2026-09-05T00:00:00.000Z", std::nullopt});
    std::string golden =
        augur::read_text(std::string(AUGUR_ROOT) + "/test/contracts/golden/aggregate.json").value();
    std::erase(golden, '\r');
    LAPILLI_CHECK_EQ(lapilli::json::stringify(summary, 2) + "\n", golden);
}

LAPILLI_TEST("今の印から来ていない観測は証拠にしない") {
    const Json summary = aggregate(lines, {}, {{"C-1", "other"}, {"C-2", "m2"}});
    LAPILLI_CHECK_EQ(summary.at("diagnostics").at("foreign").get<int>(), 2);
    LAPILLI_CHECK_EQ(summary.at("contracts").at(0).at("uncoveredReason").get<std::string>(),
                     std::string("not-called"));
    LAPILLI_CHECK_EQ(summary.at("contracts").at(2).at("uncoveredReason").get<std::string>(),
                     std::string("not-injected"));
    // 印の無い契約と、番号の無い観測を合わせない
    const Json nameless =
        aggregate({R"({"msg":"contract observed","ctx":{"contract":"C-3"}})"}, {}, {});
    LAPILLI_CHECK_EQ(nameless.at("totals").at("covered").get<int>(), 0);
}

LAPILLI_TEST("理由は新しい順に 3 件。同じ時刻なら後の行、時刻の無いものは最後") {
    const Json entry = aggregate({violated("2026-09-05T00:00:02Z", "post", "tie-1"),
                                  violated("bad", "post", "undated"),
                                  violated("2026-09-05T00:00:02Z", "post", "tie-2"),
                                  violated("2026-09-05T00:00:01Z", "post", "old")})
                           .at("contracts")
                           .at(1);
    std::string order;
    for (const Json& reason : entry.at("latestReasons"))
        order += reason.at("reason").get<std::string>() + ",";
    LAPILLI_CHECK_EQ(order, std::string("tie-2,tie-1,old,"));
    LAPILLI_CHECK_EQ(entry.at("calls").get<int>(), 4);
}

LAPILLI_TEST("時差の無い時刻は、読む機械で意味が変わるので受けない") {
    const auto at = [](const Json& value) {
        return contracts::normalize_contract_timestamp(value).value_or("-");
    };
    LAPILLI_CHECK_EQ(at("2026-01-06T09:00:00+09:00"), std::string("2026-01-06T00:00:00.000Z"));
    LAPILLI_CHECK_EQ(at(0), std::string("1970-01-01T00:00:00.000Z"));
    LAPILLI_CHECK_EQ(at(-62167219200001.0), std::string("-000001-12-31T23:59:59.999Z"));
    LAPILLI_CHECK_EQ(at(8.64e15), std::string("+275760-09-13T00:00:00.000Z"));
    for (const Json& bad : {Json("2026-01-06T09:00:00"), Json("09/05/2026"), Json("2026-01-06"),
                            Json(8.64e15 + 1), Json(true), Json()})
        LAPILLI_CHECK_EQ(at(bad), std::string("-"));
}

LAPILLI_TEST("受け入れの報告は covered だけを満たしたとみなし、間引いた契約は断る") {
    const Json report = contracts::to_acceptance_report(aggregate(lines)).value();
    LAPILLI_CHECK(report.at(0).at("met").get<bool>());
    LAPILLI_CHECK(!report.at(1).at("met").get<bool>());
    LAPILLI_CHECK_EQ(
        report.at(1).at("note").get<std::string>(),
        std::string("violated: calls 3, observed 1, violations 2 [pre=1 post=1]; latest "
                    "pre: unknown kind (src/b.ts:88) | post: registry shrank "
                    "(src/b.ts:88)"));
    const auto sampled = contracts::to_acceptance_report(
        contracts::ContractAccumulator(manifest(0.5), markers, {}).finish());
    LAPILLI_CHECK_EQ(sampled.error().message,
                     std::string("--acceptance needs sample 1 for every contract; sampled: C-1 "
                                 "(sample 0.5)"));
}

LAPILLI_TEST("ログは名前の順。空の行、ほかのファイル、下のフォルダは読まない") {
    const ProjectFolder folder;
    folder.write("b.jsonl", "second\r\n \t\r\nlast");
    folder.write("a.jsonl", "first\n\n");
    folder.write("ignored.log", "never\n");
    folder.write("directory.jsonl/x.jsonl", "never\n");
    folder.write("archive/contracts-2026-10-12.jsonl", "never\n");
    LAPILLI_CHECK(read_lines(folder.path) ==
                  (std::vector<std::string>{"first", "second\r", "last"}));
    LAPILLI_CHECK(read_lines(folder.path + "/missing").empty());
    LAPILLI_CHECK(read_lines(folder.path + "/a.jsonl").empty());
}

LAPILLI_TEST("読み込みの塊の境目をまたぐ文字も化けない") {
    const ProjectFolder folder;
    const std::string first = std::string(65535, 'a') + "猫🐈";
    const std::string second = std::string(65528, 'b') + "\r";
    folder.write("utf8.jsonl", first + "\n" + second + "\n末尾");
    LAPILLI_CHECK(read_lines(folder.path) == (std::vector<std::string>{first, second, "末尾"}));
}

LAPILLI_TEST("1 行の上限は UTF-16 で数え、超えたら報告ごと断る") {
    const ProjectFolder folder;
    const std::string limit(contracts::max_log_line_length, 'x');
    folder.write("long.jsonl", limit + "\n");
    LAPILLI_CHECK_EQ(read_lines(folder.path).front().size(), limit.size());
    // UTF-8 では 3 倍のバイト数でも、数は上限ちょうど
    std::string wide;
    for (std::size_t i = 0; i < contracts::max_log_line_length; ++i) wide += "猫";
    folder.write("long.jsonl", wide + "\n");
    LAPILLI_CHECK_EQ(read_lines(folder.path).size(), std::size_t{1});
    for (const std::string& line : {limit + "x", limit + "x\n", wide + "x", wide + wide}) {
        folder.write("long.jsonl", "valid\n" + line);
        const auto read = contracts::for_each_log_line(folder.path, [](std::string_view) {});
        LAPILLI_CHECK_EQ(read.error().message,
                         "contract log line exceeds 8388608 UTF-16 code units: " +
                             augur::resolve_path(folder.path, "long.jsonl"));
    }
}

LAPILLI_TEST("範囲より前に書き終えたファイルは開かない") {
    const ProjectFolder folder;
    folder.write("new.jsonl", "new\n");
    folder.write("old.jsonl", "old\n");
    const auto path = augur::to_path(augur::resolve_path(folder.path, "old.jsonl"));
    std::filesystem::last_write_time(
        path, std::filesystem::file_time_type::clock::now() - std::chrono::hours(2));
    const auto read = [&](std::optional<std::chrono::seconds> before) {
        std::string out;
        const auto since =
            before ? std::optional(augur::to_iso(augur::now() - *before)) : std::nullopt;
        LAPILLI_CHECK(static_cast<bool>(contracts::for_each_log_line(
            folder.path, [&](std::string_view line) { out += line; }, since)));
        return out;
    };
    LAPILLI_CHECK_EQ(read(std::nullopt), std::string("newold"));
    LAPILLI_CHECK_EQ(read(std::chrono::minutes(60)), std::string("new"));
    // 時計のずれのぶん、1 分までは読む
    LAPILLI_CHECK_EQ(read(std::chrono::hours(2) - std::chrono::seconds(30)), std::string("newold"));
}

LAPILLI_TEST("テストの報告に載せるまとめ。契約の無いリポと読めないリポは空") {
    const ProjectFolder project;
    const auto summary = [&] {
        return augur::contracts_for_run(project.path, "2026-01-01T00:00:00Z",
                                        "2026-01-02T00:00:00Z");
    };
    LAPILLI_CHECK(!summary());
    const Json entry{{"id", "C-1"},
                     {"criterion", "x"},
                     {"symbol", "f"},
                     {"file", "src/f.cpp"},
                     {"module", "contracts/f.hpp"}};
    project.write("augur.contracts.json", Json{{"version", 1}, {"contracts", {entry}}}.dump());
    LAPILLI_CHECK_EQ(augur::contract_summary_line(summary().value()),
                     std::string("summary: covered=0 violated=0 uncovered=1 (events matched=0 "
                                 "foreign=0 out-of-window=0 undated=0)"));
    project.write("augur.contracts.json", "{");
    LAPILLI_CHECK(!summary());
}
