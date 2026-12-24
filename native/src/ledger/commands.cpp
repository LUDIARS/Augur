// Domain: test-lifecycle
#include "app/command.hpp"
#include "contracts/summary.hpp"
#include "ledger/execution.hpp"
#include "ledger/fields.hpp"
#include "ledger/operations.hpp"
#include "model/records.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_parse.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <limits>

namespace augur {

namespace {

using zod::Json;

// どのコマンドも、Augur の設定を読んでから、知らない旗を断る
Expected<AugurConfig> begin(const Invocation& invocation, const Io& io,
                            std::initializer_list<std::string_view> allowed) {
    AUGUR_TRY(AugurConfig config, load_config(io.home));
    AUGUR_TRY([[maybe_unused]] const Done checked, invocation.args.allow_only(allowed));
    return config;
}

std::string count(const Json& value, const char* key) { return stringify(value.at(key)); }

Expected<int> list(const Invocation& invocation, const Io& io) {
    const Args& args = invocation.args;
    AUGUR_TRY(
        [[maybe_unused]] const AugurConfig config,
        begin(invocation, io,
              {"--repo", "--domain", "--kind", "--status", "--business", "--program", "--json"}));
    const auto domain = args.value("--domain");
    AUGUR_TRY(const TestRecords records,
              operations::list_tests(repo_argument(invocation, io),
                                     {domain, args.value("--kind"), args.value("--status")}));
    Json selected = Json::array();
    std::string text;
    for (const TestRecord& record : records) {
        const Json& domains = record.at("domains");
        if (domain && ((args.has("--business") && !includes(domains.at("business"), *domain)) ||
                       (args.has("--program") && !includes(domains.at("program"), *domain))))
            continue;
        text += text_at(record, "id") + " " + pad_end(text_at(record, "status"), 9) + " " +
                pad_end(text_at(record, "kind"), 10) + " " + text_at(record, "name") + "\n";
        selected.push_back(record);
    }
    emit(invocation, io, selected, text);
    return 0;
}

Expected<int> lint(const Invocation& invocation, const Io& io) {
    AUGUR_TRY([[maybe_unused]] const AugurConfig config,
              begin(invocation, io, {"--repo", "--json"}));
    const std::vector<std::string> errors = lint_registry(repo_argument(invocation, io));
    std::string text = "test registry is valid\n";
    if (!errors.empty()) {
        text.clear();
        for (const std::string& error : errors) text += error + "\n";
    }
    emit(invocation, io, Json{{"valid", errors.empty()}, {"errors", errors}}, text);
    return errors.empty() ? 0 : 1;
}

Expected<int> show(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const AugurConfig config, begin(invocation, io, {"--repo", "--json"}));
    AUGUR_TRY(const std::string id, require_positional(invocation, 0, "testId"));
    AUGUR_TRY(const TestRecords records, load_registry(repo_argument(invocation, io)));
    const auto test = std::find_if(records.begin(), records.end(),
                                   [&](const TestRecord& record) { return record.at("id") == id; });
    if (test == records.end()) return Unexpected(failed("test not found: " + id, 1));
    RunQuery query;
    query.repository = text_at(*test, "repository");
    AUGUR_TRY(const std::vector<RunRecord> runs, operations::list_runs(config, query));
    Json recent = Json::array();
    for (const RunRecord& run : runs)
        if (recent.size() < 10 && includes(run.at("bundle").at("testIds"), id))
            recent.push_back(run);
    emit(invocation, io, Json{{"test", *test}, {"recentRuns", recent}},
         id + " " + text_at(*test, "name") + "\n" + text_at(*test, "file") +
             "\nrecent runs: " + std::to_string(recent.size()) + "\n");
    return 0;
}

Expected<int> run(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const AugurConfig config, begin(invocation, io,
                                              {"--repo", "--bundle", "--head", "--bus", "--cached",
                                               "--no-promote", "--for-revisor", "--json"}));
    const Args& args = invocation.args;
    RunInput input;
    AUGUR_TRY(const std::string bundle, args.require("--bundle"));
    if (args.values("--bundle").size() > 1)
        return Unexpected(usage("--bundle was given more than once"));
    AUGUR_TRY(input.bundle, parse_bundle(bundle));
    input.repo_path = repo_argument(invocation, io);
    input.head = args.value("--head");
    input.bus = args.value("--bus");
    input.cached = args.has("--cached");
    input.promote = !args.has("--no-promote");
    input.for_revisor = args.has("--for-revisor");
    const auto finished = operations::run(config, input);
    if (!finished) {
        constexpr int empty_bundle = 3;
        if (finished.error().exit_code != empty_bundle) return Unexpected(finished.error());
        io.out(args.has("--json")
                   ? stringify({{"empty", true}, {"message", finished.error().message}}) + "\n"
                   : "No registered tests selected.\n");
        return input.for_revisor ? 0 : empty_bundle;
    }
    const RunRecord& record = finished.value();
    const std::string& status = text_at(record, "status");
    std::string text = "Augur test run — " + status + "\n";
    for (const Json& result : record.at("results"))
        text += std::string("  ") + status_symbol(text_at(result, "status")) + " " +
                text_at(result, "testId") + " " + count(result, "durationMs") + "ms\n";
    emit(invocation, io, record, text + "run: " + text_at(record, "runId") + "\n");
    if (status == "error") return 2;
    return input.for_revisor && status == "failed" ? 1 : 0;
}

// exec-plan・ingest・seal は誤りも機械が読める形で返す。呼び出すのは人ではなく Revisor なので、
// --json があれば標準出力に { error: { code, message, details } } を出す。終了コードは、
// 契約違反と頼み方の誤りが 1、思いがけない失敗 (internal) が 2
Expected<int> reporting(const Invocation& invocation, const Io& io,
                        const std::function<Contracted<int>()>& command) {
    const auto code = command();
    if (code) return code.value();
    const ContractError& error = code.error();
    if (invocation.args.has("--json")) {
        Json body{{"code", error.code}, {"message", error.message}};
        body["details"] = error.details;
        Json reply = Json::object();
        reply["error"] = std::move(body);
        io.out(stringify(reply) + "\n");
    }
    io.err("error: " + error.code + ": " + error.message + "\n");
    return error.exit_code();
}

BasicUnexpected<ContractError> usage_fault(std::string message) {
    return contract_error("usage", std::move(message));
}

Contracted<std::string> required_flag(const Invocation& invocation, const std::string& name) {
    auto value = invocation.args.value(name);
    if (!value) return usage_fault(name + " is required");
    return std::move(*value);
}

// label のファイルを JSON として読む
Contracted<Json> input_file(const std::string& path, const std::string& label) {
    auto raw = read_json(path);
    if (!raw)
        return usage_fault("cannot read " + label + " file " + path + ": " + raw.error().message);
    return std::move(raw).value();
}

Contracted<Json> checked_file(const std::string& path, const std::string& label,
                              const zod::Schema& schema) {
    AUGUR_TRY(const Json raw, input_file(path, label));
    zod::Result parsed = zod::safe_parse(schema, &raw);
    if (!parsed.success())
        return usage_fault(label + " file " + path +
                           " is malformed: " + zod::error_message(parsed.issues));
    return std::move(*parsed.data);
}

Contracted<Json> policy_file(const std::string& path) {
    AUGUR_TRY(const Json raw, input_file(path, "policy"));
    const Json* schema = member(raw, "schema");
    if (schema != nullptr && schema->is_string() &&
        text_at(raw, "schema").starts_with("revisor.test-policy/") &&
        *schema != test_policy_schema_name)
        return contract_error("schema_unsupported",
                              "host policy schema " + text_at(raw, "schema") + " is not supported",
                              {{"supported", Json::array({test_policy_schema_name})}});
    zod::Result parsed = zod::safe_parse(*test_policy_schema(), &raw);
    if (!parsed.success())
        return usage_fault("policy file " + path +
                           " is malformed: " + zod::error_message(parsed.issues));
    return std::move(*parsed.data);
}

// base 側の台帳はゆるく読む。読めない行は、その 1 件が「変わった」と数えられるだけ
Contracted<std::vector<Json>> json_lines(const std::string& path) {
    const auto text = read_text(path);
    if (!text) return usage_fault("cannot read base ledger " + path + ": " + text.error().message);
    std::vector<Json> lines;
    for (std::string& line : lapilli::text::split(text.value(), '\n')) {
        if (line.ends_with('\r')) line.pop_back();
        if (lapilli::text::js_trim(line).empty()) continue;
        if (auto value = js_parse(line)) lines.push_back(std::move(*value));
    }
    return lines;
}

// 文字列の JSON 配列のファイル (--changed-anchors・--changed-paths)。旗が無ければ空
Contracted<std::optional<std::vector<std::string>>> string_list(const Invocation& invocation,
                                                                const std::string& flag) {
    const auto path = invocation.args.value(flag);
    if (!path) return std::optional<std::vector<std::string>>();
    const std::string label = flag.substr(2);
    AUGUR_TRY(const Json raw, input_file(*path, label));
    if (!raw.is_array() ||
        !std::all_of(raw.begin(), raw.end(), [](const Json& item) { return item.is_string(); }))
        return usage_fault(label + " file " + *path +
                           " is malformed: expected a JSON array of strings");
    return std::optional(raw.get<std::vector<std::string>>());
}

// Number(text): JS が文字列を数にするときの読み方。読めなければ NaN
double js_number(const std::string& text) {
    const std::string value = lapilli::text::js_trim(text);
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    if (value.empty()) return 0;
    const auto digits_of = [&](std::size_t from, int base) {
        double out = 0;
        if (from == value.size()) return nan;
        for (std::size_t at = from; at < value.size(); ++at) {
            const char c = value[at];
            const int digit = c >= '0' && c <= '9'   ? c - '0'
                              : c >= 'a' && c <= 'f' ? c - 'a' + 10
                              : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                     : 99;
            if (digit >= base) return nan;
            out = out * base + digit;
        }
        return out;
    };
    if (value.size() > 1 && value[0] == '0') {
        const char kind = value[1];
        if (kind == 'x' || kind == 'X') return digits_of(2, 16);
        if (kind == 'o' || kind == 'O') return digits_of(2, 8);
        if (kind == 'b' || kind == 'B') return digits_of(2, 2);
    }
    std::size_t at = value[0] == '+' || value[0] == '-' ? 1 : 0;
    if (value.substr(at) == "Infinity")
        return value[0] == '-' ? -std::numeric_limits<double>::infinity()
                               : std::numeric_limits<double>::infinity();
    const auto digits = [&] {
        const std::size_t start = at;
        while (at < value.size() && value[at] >= '0' && value[at] <= '9') ++at;
        return at - start;
    };
    std::size_t mantissa = digits();
    if (at < value.size() && value[at] == '.') {
        ++at;
        mantissa += digits();
    }
    if (mantissa == 0) return nan;
    if (at < value.size() && (value[at] == 'e' || value[at] == 'E')) {
        ++at;
        if (at < value.size() && (value[at] == '+' || value[at] == '-')) ++at;
        if (digits() == 0) return nan;
    }
    return at == value.size() ? std::strtod(value.c_str(), nullptr) : nan;
}

Expected<int> exec_plan(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(
        const AugurConfig config,
        begin(invocation, io,
              {"--repo", "--bundle", "--subject", "--policy", "--base-ledger", "--base-config",
               "--changed-anchors", "--changed-paths", "--bus", "--plan-schema", "--json"}));
    return reporting(invocation, io, [&]() -> Contracted<int> {
        const Args& args = invocation.args;
        ExecPlanInput input;
        input.bundles = args.values("--bundle");
        if (input.bundles.empty()) return usage_fault("--bundle is required");
        AUGUR_TRY(const std::string subject, required_flag(invocation, "--subject"));
        input.repo_path = repo_argument(invocation, io);
        AUGUR_TRY(input.subject, checked_file(subject, "subject", *run_subject_schema()));
        if (const auto path = args.value("--policy")) {
            AUGUR_TRY(input.policy, policy_file(*path));
        }
        if (const auto path = args.value("--base-ledger")) {
            AUGUR_TRY(input.base_ledger, json_lines(*path));
        }
        if (const auto path = args.value("--base-config")) {
            AUGUR_TRY(input.base_config, input_file(*path, "base config"));
        }
        AUGUR_TRY(input.changed_anchors, string_list(invocation, "--changed-anchors"));
        AUGUR_TRY(input.changed_paths, string_list(invocation, "--changed-paths"));
        input.bus = args.value("--bus");
        if (const auto schema = args.value("--plan-schema")) input.plan_schema = js_number(*schema);
        AUGUR_TRY(const std::optional<ExecutionPlan> plan, operations::exec_plan(config, input));
        if (!plan) {
            io.out(stringify({{"empty", true}, {"message", "test bundle is empty"}}) + "\n");
            return 3;
        }
        io.out(stringify(*plan, 2) + "\n");
        return 0;
    });
}

Expected<int> ingest(const Invocation& invocation, const Io& io) {
    AUGUR_TRY([[maybe_unused]] const AugurConfig config,
              begin(invocation, io, {"--plan", "--outcome", "--json"}));
    return reporting(invocation, io, [&]() -> Contracted<int> {
        AUGUR_TRY(const std::string plan, required_flag(invocation, "--plan"));
        AUGUR_TRY(const std::string outcome, required_flag(invocation, "--outcome"));
        AUGUR_TRY(const Json result, operations::ingest(plan, outcome));
        io.out(stringify(result, 2) + "\n");
        return 0;
    });
}

Expected<int> seal(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const AugurConfig config,
              begin(invocation, io, {"--plan", "--outcomes", "--repo", "--json"}));
    return reporting(invocation, io, [&]() -> Contracted<int> {
        AUGUR_TRY(const std::string plan, required_flag(invocation, "--plan"));
        AUGUR_TRY(const std::string outcomes, required_flag(invocation, "--outcomes"));
        AUGUR_TRY(const RunRecord record,
                  operations::seal(config, plan, outcomes, repo_argument(invocation, io)));
        io.out(stringify(record, 2) + "\n");
        return 0;
    });
}

Expected<int> report(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const AugurConfig config, begin(invocation, io, {"--json", "--markdown"}));
    const bool markdown = invocation.args.has("--markdown");
    if (markdown && invocation.args.has("--json"))
        return Unexpected(usage("--json and --markdown are mutually exclusive"));
    AUGUR_TRY(const std::string id, require_positional(invocation, 0, "runId"));
    AUGUR_TRY(const Report found, operations::report(config, id));
    emit(invocation, io, found, markdown ? report_markdown(found) : report_text(found));
    return 0;
}

Expected<int> verdict(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const AugurConfig config,
              begin(invocation, io, {"--accept", "--reject", "--by", "--note", "--json"}));
    const Args& args = invocation.args;
    const bool accept = args.has("--accept");
    if (accept == args.has("--reject"))
        return Unexpected(usage("exactly one of --accept or --reject is required"));
    AUGUR_TRY(const std::string by, args.require("--by"));
    AUGUR_TRY(const std::string id, require_positional(invocation, 0, "runId"));
    const std::string decision = accept ? "accept" : "reject";
    Json value{{"decision", decision}, {"by", by}, {"at", to_iso(now())}};
    if (const auto note = args.value("--note")) value["note"] = *note;
    AUGUR_TRY(const RunRecord judged, operations::verdict(config, id, value));
    emit(invocation, io, judged, "verdict: " + decision + " by " + by + "\n");
    return 0;
}

Expected<int> runs(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const AugurConfig config,
              begin(invocation, io, {"--repo", "--head", "--since", "--status", "--json"}));
    const Args& args = invocation.args;
    RunQuery query;
    query.repository = args.value("--repo"); // ここだけは場所ではなく "owner/name"
    query.head_sha = args.value("--head");
    query.since = args.value("--since");
    query.status = args.value("--status");
    if (query.status && *query.status != "passed" && *query.status != "failed" &&
        *query.status != "error")
        return Unexpected(usage("invalid run status: " + *query.status));
    AUGUR_TRY(const std::vector<RunRecord> found, operations::list_runs(config, query));
    std::string text;
    for (const RunRecord& run : found)
        text += text_at(run, "runId") + " " + pad_end(text_at(run, "status"), 6) + " " +
                text_at(run, "repository") + " " + text_at(run, "headSha") + "\n";
    emit(invocation, io, Json(found), text);
    return 0;
}

Expected<int> flag(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const AugurConfig config, begin(invocation, io, {"--pr", "--revisor-url", "--json"}));
    AUGUR_TRY(const std::string pull_request, invocation.args.require("--pr"));
    AUGUR_TRY(const std::string id, require_positional(invocation, 0, "runId"));
    AUGUR_TRY(const Json result,
              operations::flag(config, id, pull_request, invocation.args.value("--revisor-url")));
    const std::string& outcome = text_at(result, "outcome");
    const Json* detail = member(result, "detail");
    emit(invocation, io, result,
         "revisor flag: " + outcome +
             (detail == nullptr ? "" : " — " + detail->get<std::string>()) + "\n");
    if (outcome == "ok" || outcome == "not_supported") return 0;
    return outcome == "rejected" ? 1 : 2;
}

Expected<int> evidence(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const AugurConfig config, begin(invocation, io, {"--repo", "--dry-run", "--json"}));
    AUGUR_TRY(const std::string id, require_positional(invocation, 0, "runId"));
    const bool dry_run = invocation.args.has("--dry-run");
    AUGUR_TRY(const Json result,
              operations::evidence(config, id, repo_argument(invocation, io), dry_run));
    const Json &unresolved = result.at("unresolvedUxRefs"), &failures = result.at("failed");
    std::string text = "evidence: " + count(result, "registered") + " registered, " +
                       count(result, "skipped") + " already registered, " +
                       std::to_string(unresolved.size()) + " unresolved";
    for (std::size_t i = 0; i < unresolved.size(); ++i)
        text += (i == 0 ? " (" : ", ") + unresolved[i].get<std::string>();
    text += (unresolved.empty() ? "" : ")");
    text += ", " + std::to_string(failures.size()) + " failed";
    if (dry_run) { // 送るはずだった中身。Node 版は、それ以外のとき末尾で改行しない
        text += "\n";
        for (const Json& item : result.at("planned")) text += stringify(item.at("body")) + "\n";
        if (result.at("planned").empty()) text += "\n";
    }
    emit(invocation, io, result, text);
    return failures.empty() ? 0 : 1;
}

Expected<int> sweep(const Invocation& invocation, const Io& io) {
    AUGUR_TRY([[maybe_unused]] const AugurConfig config,
              begin(invocation, io, {"--repo", "--now", "--apply", "--json"}));
    const bool apply = invocation.args.has("--apply");
    AUGUR_TRY(const Json result, operations::sweep(repo_argument(invocation, io),
                                                   invocation.args.value("--now"), apply));
    const Json& changes = result.at("changes");
    std::string text =
        (apply ? "Applied " : "Proposed ") + std::to_string(changes.size()) + " transition(s).\n";
    for (const Json& change : changes)
        text += text_at(change, "id") + ": " + text_at(change, "from") + " -> " +
                text_at(change, "to") + " (" + text_at(change, "reason") + ")\n";
    emit(invocation, io, result, text);
    return 0;
}

Expected<int> revive(const Invocation& invocation, const Io& io) {
    AUGUR_TRY([[maybe_unused]] const AugurConfig config,
              begin(invocation, io, {"--repo", "--json"}));
    AUGUR_TRY(const std::string id, require_positional(invocation, 0, "testId"));
    AUGUR_TRY(const TestRecord test, operations::revive(repo_argument(invocation, io), id));
    emit(invocation, io, test, "revived " + id + "\n");
    return 0;
}

Expected<int> prune(const Invocation& invocation, const Io& io) {
    AUGUR_TRY([[maybe_unused]] const AugurConfig config,
              begin(invocation, io, {"--repo", "--apply", "--json"}));
    const bool apply = invocation.args.has("--apply");
    AUGUR_TRY(const Json result, operations::prune(repo_argument(invocation, io), apply));
    const Json& files = result.at("files");
    std::string text = (apply ? "Deleted " : "Would delete ") + std::to_string(files.size()) +
                       " file(s)" + (files.empty() ? "" : ":") + "\n";
    for (const Json& file : files) text += file.get<std::string>() + "\n";
    emit(invocation, io, result, text);
    return 0;
}

// 記録のリポに TS/JS の契約があれば、契約のまとめを作れる Node 版に任せる。
// 記録が見つからないときの誤りは、こちらで出す
bool reports_script_contracts(const Invocation& invocation, const Io& io) {
    if (invocation.args.positionals.empty()) return false;
    const auto config = load_config(io.home);
    // 記録の置き場所がまだ無ければ、作らずに帰る
    if (!config || !file_exists(resolve_path(config->data_dir, "runs.sqlite"))) return false;
    const auto run = operations::find_run(config.value(), invocation.args.positionals[0]);
    return run && has_script_contracts(text_at(run.value(), "repoPath"));
}

constexpr std::array commands{
    Command{"tests list", list},
    Command{"tests lint", lint},
    Command{"tests show", show},
    Command{"tests run", run},
    Command{"tests exec-plan", exec_plan},
    Command{"tests ingest", ingest},
    Command{"tests seal", seal},
    Command{"tests report", report, reports_script_contracts},
    Command{"tests verdict", verdict},
    Command{"tests runs", runs},
    Command{"tests flag", flag, reports_script_contracts},
    Command{"tests evidence", evidence},
    Command{"tests sweep", sweep},
    Command{"tests revive", revive},
    Command{"tests prune", prune},
};

} // namespace

std::span<const Command> ledger_commands() { return commands; }

} // namespace augur
