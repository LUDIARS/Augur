// Domain: contract-observation
#include "contracts/inject_command.hpp"

#include "contracts/inject_project.hpp"
#include "contracts/report.hpp"
#include "contracts/summary.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/js_text.hpp"

#include "lapilli/json.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace augur::contracts {

namespace {

using zod::Json;

constexpr std::string_view usage_text =
    "usage: inject-logs.ts <scan|apply|check|remove> (--project <dir> | --fleet <file.json>)\n"
    "                      [--json] [--dry-run] [--strict] [--rule <name>]...\n"
    "                      [--diff-base <ref> | --analysis <file>] [--include-existing]\n";

struct Options {
    InjectAction action = InjectAction::scan;
    std::optional<std::string> project, fleet;
    bool json = false, dry_run = false, strict = false;
    ContractSelection selection;
    std::vector<std::string> rules;
};

Unexpected refuse(const std::string& message) { return Unexpected(failed(message)); }

Expected<Options> read_options(const std::vector<std::string>& argv) {
    Options out;
    const std::string action = argv.empty() ? "(none)" : argv.front();
    if (action == "scan")
        out.action = InjectAction::scan;
    else if (action == "apply")
        out.action = InjectAction::apply;
    else if (action == "check")
        out.action = InjectAction::check;
    else if (action == "remove")
        out.action = InjectAction::remove;
    else
        return refuse("unknown command: " + action);

    for (std::size_t i = 1; i < argv.size(); ++i) {
        const std::string& flag = argv[i];
        const auto next = [&]() -> std::optional<std::string> {
            return ++i < argv.size() ? std::optional(argv[i]) : std::nullopt;
        };
        const auto value = [&](const std::string& what) -> Expected<std::string> {
            std::optional<std::string> given = next();
            if (!given || given->starts_with("--")) return refuse(flag + " requires a " + what);
            return std::move(*given);
        };
        if (flag == "--project") {
            out.project = next();
        } else if (flag == "--fleet") {
            out.fleet = next();
        } else if (flag == "--json") {
            out.json = true;
        } else if (flag == "--dry-run") {
            out.dry_run = true;
        } else if (flag == "--strict") {
            out.strict = true;
        } else if (flag == "--diff-base") {
            AUGUR_TRY(out.selection.diff_base, value("ref"));
        } else if (flag == "--analysis") {
            AUGUR_TRY(out.selection.analysis_file, value("file"));
        } else if (flag == "--include-existing") {
            out.selection.include_existing = true;
        } else if (flag == "--rule") {
            const std::string rule = next().value_or("(none)");
            if (std::find(inject_rules.begin(), inject_rules.end(), rule) == inject_rules.end())
                return refuse(
                    "unknown rule: " + rule + " (expected one of " +
                    lapilli::text::js_join({inject_rules.begin(), inject_rules.end()}, ", ") + ")");
            out.rules.push_back(rule);
        } else {
            return refuse("unknown option: " + flag);
        }
    }
    if (out.project.has_value() == out.fleet.has_value())
        return refuse("exactly one of --project / --fleet is required");
    if (out.selection.diff_base && out.selection.analysis_file)
        return refuse("--diff-base and --analysis cannot be combined");
    return out;
}

Expected<std::vector<std::string>> project_folders(const Options& options, const Io& io) {
    if (options.project) return std::vector{resolve_path(io.cwd, *options.project)};
    return load_fleet(resolve_path(io.cwd, *options.fleet));
}

std::string text_of(const Json& value) { return value.get<std::string>(); }
std::string number_of(const Json& value) { return stringify(value); }

std::string project_text(const Json& result, const Options& options) {
    std::string out =
        "# " + text_of(result.at("service")) + " (" + text_of(result.at("project")) + ")\n";
    std::vector<Json> points = result.at("points").get<std::vector<Json>>();
    std::stable_sort(points.begin(), points.end(), [](const Json& a, const Json& b) {
        const int order = locale_compare(text_of(a.at("file")), text_of(b.at("file")));
        return order != 0 ? order < 0
                          : a.at("line").get<std::size_t>() < b.at("line").get<std::size_t>();
    });
    for (const Json& point : points)
        out += pad_end(text_of(point.at("state")), 8) + " " +
               pad_end(text_of(point.at("rule")), 14) + " " + text_of(point.at("file")) + ":" +
               number_of(point.at("line")) + "  " + text_of(point.at("anchor")) + "\n";
    if (const std::size_t changed = result.at("filesChanged").size(); changed > 0)
        out += std::string(options.action == InjectAction::remove ? "cleaned " : "updated ") +
               std::to_string(changed) + " file(s)" +
               (options.dry_run ? " (dry-run, not written)" : "") + "\n";
    const Json& summary = result.at("summary");
    return out + "summary: applied=" + number_of(summary.at("applied")) +
           " pending=" + number_of(summary.at("pending")) +
           " orphaned=" + number_of(summary.at("orphaned")) +
           " unresolved=" + number_of(summary.at("unresolved")) +
           " stale-module=" + number_of(summary.at("staleModule")) + "\n";
}

bool drifted(const Json& result) {
    const Json& summary = result.at("summary");
    return std::any_of(summary.begin(), summary.end(), [&](const Json& count) {
        return &count != &summary.at("applied") && count.get<std::size_t>() > 0;
    });
}

} // namespace

Expected<int> run_inject_command(const Invocation& invocation, const Io& io) {
    const auto options = read_options(invocation.argv);
    if (!options) {
        io.err("error: " + options.error().message + "\n\n" + std::string(usage_text));
        return 2;
    }
    const auto folders = project_folders(*options, io);
    // fleet の中身の誤りも 2 で終わる
    if (!folders) return Unexpected(failed(folders.error().message));

    const bool writes =
        (options->action == InjectAction::apply || options->action == InjectAction::remove) &&
        !options->dry_run;
    Json results = Json::array();
    bool any_failed = false;
    for (const std::string& folder : *folders) {
        const auto run = [&]() -> Expected<Json> {
            AUGUR_TRY(const std::vector<ContractTarget> targets,
                      load_contract_targets(io.home, folder, options->selection));
            return run_inject(folder, options->action, targets,
                              {.write = writes, .rules = options->rules});
        }();
        if (run) {
            results.push_back(*run);
        } else {
            any_failed = true;
            io.err("error: " + folder + ": " + run.error().message + "\n");
        }
    }

    if (!options->json) {
        for (const Json& result : results) io.out(project_text(result, *options));
    } else if (options->fleet) {
        io.out(stringify(results, 2) + "\n");
    } else {
        // 失敗したときの "undefined" も Node 版の出力 (console.log(undefined))
        io.out((results.empty() ? "undefined" : stringify(results.front(), 2)) + "\n");
    }
    if (any_failed) return 1;
    return options->action == InjectAction::check && options->strict &&
                   std::any_of(results.begin(), results.end(), drifted)
               ? 1
               : 0;
}

bool inject_needs_node(const Invocation& invocation, const Io& io) {
    const auto options = read_options(invocation.argv);
    if (!options) return false;
    const auto folders = project_folders(*options, io);
    if (!folders) return false;
    return std::any_of(folders->begin(), folders->end(), [](const std::string& folder) {
        return has_script_contracts(folder) || injects_scripts(folder);
    });
}

} // namespace augur::contracts
