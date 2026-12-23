#include "app/command.hpp"
#include "ledger/fields.hpp"
#include "ledger/operations.hpp"
#include "ledger/registry.hpp"
#include "ledger/run_store.hpp"
#include "model/records.hpp"
#include "support/js_text.hpp"

#include <algorithm>
#include <array>

namespace augur {

namespace {

using zod::Json;

// String#padEnd (ASCII の語だけに使う)
std::string pad(std::string text, std::size_t width) {
    if (text.size() < width) text.resize(width, ' ');
    return text;
}

Expected<int> list(const Invocation& invocation, const Io& io) {
    const Args& args = invocation.args;
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              args.allow_only({"--repo", "--domain", "--kind", "--status", "--business",
                               "--program", "--json"}));
    AUGUR_TRY([[maybe_unused]] const AugurConfig config, load_config(io.home));
    const auto domain = args.value("--domain"), kind = args.value("--kind"),
               status = args.value("--status");
    if (kind) {
        AUGUR_TRY([[maybe_unused]] const Json checked,
                  parse_with(*zod::enum_(test_kinds()), Json(*kind)));
    }
    if (status) {
        AUGUR_TRY([[maybe_unused]] const Json checked,
                  parse_with(*zod::enum_(test_statuses()), Json(*status)));
    }
    AUGUR_TRY(const TestRecords records, load_registry(repo_argument(invocation, io)));
    Json selected = Json::array();
    std::string text;
    for (const TestRecord& record : records) {
        if (domain) {
            const bool business = includes(record.at("domains").at("business"), *domain),
                       program = includes(record.at("domains").at("program"), *domain);
            if (!business && !program) continue;
            if ((args.has("--business") && !business) || (args.has("--program") && !program))
                continue;
        }
        if ((kind && record.at("kind") != *kind) || (status && record.at("status") != *status))
            continue;
        text += record.at("id").get<std::string>() + " " +
                pad(record.at("status").get<std::string>(), 9) + " " +
                pad(record.at("kind").get<std::string>(), 10) + " " +
                record.at("name").get<std::string>() + "\n";
        selected.push_back(record);
    }
    emit(invocation, io, selected, text);
    return 0;
}

Expected<int> lint(const Invocation& invocation, const Io& io) {
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              invocation.args.allow_only({"--repo", "--json"}));
    AUGUR_TRY([[maybe_unused]] const AugurConfig config, load_config(io.home));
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
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              invocation.args.allow_only({"--repo", "--json"}));
    AUGUR_TRY(const std::string id, require_positional(invocation, 0, "testId"));
    AUGUR_TRY(const AugurConfig config, load_config(io.home));
    AUGUR_TRY(const TestRecords records, load_registry(repo_argument(invocation, io)));
    const auto test = std::find_if(records.begin(), records.end(),
                                   [&](const TestRecord& record) { return record.at("id") == id; });
    if (test == records.end()) return Unexpected(failed("test not found: " + id, 1));
    AUGUR_TRY(const RunStore store, RunStore::open(config));
    RunQuery query;
    query.repository = test->at("repository").get<std::string>();
    AUGUR_TRY(const std::vector<RunRecord> runs, store.list(query));
    Json recent = Json::array();
    for (const RunRecord& run : runs)
        if (recent.size() < 10 && includes(run.at("bundle").at("testIds"), id))
            recent.push_back(run);
    emit(invocation, io, Json{{"test", *test}, {"recentRuns", recent}},
         id + " " + test->at("name").get<std::string>() + "\n" +
             test->at("file").get<std::string>() +
             "\nrecent runs: " + std::to_string(recent.size()) + "\n");
    return 0;
}

const char* symbol(const std::string& status) {
    return status == "passed" ? "✔" : status == "failed" ? "✘" : status == "skipped" ? "–" : "!";
}

Expected<int> run(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const AugurConfig config, load_config(io.home));
    const Args& args = invocation.args;
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              args.allow_only({"--repo", "--bundle", "--head", "--bus", "--cached", "--no-promote",
                               "--for-revisor", "--json"}));
    RunInput input;
    AUGUR_TRY(input.bundle, args.require("--bundle"));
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
        text += std::string("  ") + symbol(text_at(result, "status")) + " " +
                text_at(result, "testId") + " " + stringify(result.at("durationMs")) + "ms\n";
    emit(invocation, io, record, text + "run: " + text_at(record, "runId") + "\n");
    if (status == "error") return 2;
    return input.for_revisor && status == "failed" ? 1 : 0;
}

constexpr std::array commands{
    Command{"tests list", list},
    Command{"tests lint", lint},
    Command{"tests show", show},
    Command{"tests run", run},
};

} // namespace

std::span<const Command> ledger_commands() { return commands; }

} // namespace augur
