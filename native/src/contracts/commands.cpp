// Domain: contract-observation
#include "app/command.hpp"
#include "contracts/inject_command.hpp"
#include "contracts/operations.hpp"
#include "contracts/paths.hpp"
#include "contracts/report.hpp"
#include "contracts/summary.hpp"
#include "support/files.hpp"
#include "support/js_text.hpp"

#include "lapilli/json.hpp"

#include <array>
#include <filesystem>
#include <system_error>

namespace augur {

namespace {

using zod::Json;

// 出力の project と「… not found」の文に出すので、渡されたまま持つ (--project
// が無ければ作業フォルダ)
std::string project_argument(const Invocation& invocation, const Io& io) {
    return invocation.args.value("--project").value_or(io.cwd);
}

bool names_scripts(const Invocation& invocation, const Io& io) {
    return has_script_contracts(project_argument(invocation, io));
}

Expected<int> lint(const Invocation& invocation, const Io& io) {
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              invocation.args.allow_only({"--project", "--json", "--help"}));
    const std::string project = project_argument(invocation, io);
    AUGUR_TRY(const contracts::ContractsManifest manifest,
              contracts::require_contracts_manifest(project));
    AUGUR_TRY(const std::vector<contracts::LintFinding> findings,
              contracts::lint_contracts(project, manifest));
    Json listed = Json::array();
    std::string text;
    for (const contracts::LintFinding& finding : findings) {
        listed.push_back({{"contractId", finding.contract_id},
                          {"code", finding.code},
                          {"file", finding.file},
                          {"symbol", finding.symbol},
                          {"message", finding.message}});
        text += contracts::pad_end(finding.code, 13) + " " +
                contracts::pad_end(finding.contract_id, 8) + " " + finding.file + "  " +
                finding.message + "\n";
    }
    text += "summary: contracts=" + std::to_string(manifest.contracts.size()) +
            " findings=" + std::to_string(findings.size()) + "\n";
    emit(invocation, io,
         {{"project", project},
          {"contracts", manifest.contracts.size()},
          {"findings", std::move(listed)}},
         text);
    return findings.empty() ? 0 : 1;
}

//--since か --all のどちらかが要る。下限が無いと、前の作業の違反が今回の判定に混ざる。
Expected<contracts::ContractWindow> window_argument(const Args& args) {
    const auto since = args.value("--since");
    const bool all = args.has("--all");
    if (!since && !all) return Unexpected(usage("one of --since <iso> or --all is required"));
    if (since && all) return Unexpected(usage("--since and --all are mutually exclusive"));
    if (all) {
        if (args.has("--acceptance"))
            return Unexpected(
                usage("--acceptance cannot be combined with --all; pass --since <iso>"));
        return contracts::ContractWindow{};
    }
    auto parsed = contracts::normalize_contract_timestamp(Json(*since));
    if (!parsed) return Unexpected(usage("--since is not an ISO 8601 instant: " + *since));
    return contracts::ContractWindow{std::move(parsed), std::nullopt};
}

Expected<int> report(const Invocation& invocation, const Io& io) {
    const Args& args = invocation.args;
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              args.allow_only({"--project", "--logs", "--since", "--all", "--acceptance", "--json",
                               "--markdown", "--help"}));
    const std::string project = project_argument(invocation, io);
    AUGUR_TRY([[maybe_unused]] const contracts::ContractsManifest manifest,
              contracts::require_contracts_manifest(project));
    AUGUR_TRY(const contracts::ContractWindow window, window_argument(args));
    const bool json = args.has("--json"), markdown = args.has("--markdown"),
               acceptance = args.has("--acceptance");
    if (json && markdown) return Unexpected(usage("--json and --markdown are mutually exclusive"));
    if (acceptance && markdown)
        return Unexpected(
            usage("--acceptance produces JSON; --markdown cannot be combined with it"));

    const std::string logs = contracts::resolve_logs_dir(project, args.value("--logs"));
    std::error_code ignored;
    const bool recorded = std::filesystem::is_directory(to_path(logs), ignored);
    if (!recorded) io.err("warning: contract log directory not found: " + logs + "\n");
    AUGUR_TRY(const contracts::ContractCollection collected,
              recorded ? contracts::collect_contract_summary(project, logs, window)
                       : contracts::unrecorded_contracts(project, logs, window));
    const Json& summary = collected.summary;
    if (const std::size_t undated =
            recorded ? summary.at("diagnostics").at("undated").get<std::size_t>() : 0;
        undated > 0)
        io.err("warning: " + std::to_string(undated) +
               " contract event(s) had no readable timestamp\n");
    if (acceptance) {
        AUGUR_TRY(const Json items, contracts::to_acceptance_report(summary));
        io.out(stringify(items, 2) + "\n");
    } else if (json) {
        Json out{{"project", project}, {"logs", collected.logs_dir}};
        out.update(summary);
        io.out(stringify(out, 2) + "\n");
    } else {
        io.out(markdown ? contracts::format_contracts_markdown(summary)
                        : contracts::format_contracts_text(summary));
    }
    return 0;
}

Expected<contracts::RuntimeTarget> runtime_target(const Invocation& invocation, const Io& io) {
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              invocation.args.allow_only({"--project", "--path", "--json", "--help"}));
    return contracts::resolve_runtime_target(io.home, project_argument(invocation, io),
                                             invocation.args.value("--path"));
}

Expected<int> runtime_sync(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const contracts::RuntimeTarget target, runtime_target(invocation, io));
    AUGUR_TRY(const contracts::RuntimeInspection before, contracts::inspect_runtime(target));
    const bool stale = before.state != "current";
    if (stale) {
        AUGUR_TRY([[maybe_unused]] const Done written, contracts::write_runtime(target));
    }
    emit(invocation, io,
         {{"project", target.project_dir},
          {"runtimeFile", target.runtime_file},
          {"previous", before.state},
          {"written", stale}},
         (stale ? "wrote (was " + before.state + ")" : "up to date") + ": " + target.runtime_file +
             "\n");
    return 0;
}

Expected<int> runtime_check(const Invocation& invocation, const Io& io) {
    AUGUR_TRY(const contracts::RuntimeTarget target, runtime_target(invocation, io));
    AUGUR_TRY(const contracts::RuntimeInspection inspection, contracts::inspect_runtime(target));
    const bool current = inspection.state == "current";
    Json out{{"project", target.project_dir},
             {"runtimeFile", target.runtime_file},
             {"state", inspection.state}};
    if (current) {
        out["version"] = contracts::runtime_template_version;
        out["sha256"] = inspection.sha256;
    } else {
        out["message"] = inspection.message;
    }
    emit(invocation, io, out,
         inspection.state + ": " + target.runtime_file +
             (current ? " (template version " +
                            std::to_string(contracts::runtime_template_version) + ")"
                      : "  " + inspection.message) +
             "\n");
    return current ? 0 : 1;
}

// runtime は雛形を写して sha を比べるだけなので、TS の契約を持つリポでもこちらで動く
constexpr std::array commands{
    Command{"contracts lint", lint, names_scripts},
    Command{"contracts report", report, names_scripts},
    Command{"contracts runtime sync", runtime_sync},
    Command{"contracts runtime check", runtime_check},
    Command{"inject", contracts::run_inject_command, contracts::inject_needs_node},
};

} // namespace

std::span<const Command> contracts_commands() { return commands; }

} // namespace augur
