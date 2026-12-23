#include "app/command.hpp"
#include "contracts/summary.hpp"
#include "ledger/fields.hpp"
#include "ledger/operations.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_text.hpp"

#include <array>
#include <initializer_list>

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
