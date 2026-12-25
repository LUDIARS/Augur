// Domain: contract-observation
#include "contracts/operations.hpp"

#include "config/augur_config.hpp"
#include "contracts/inject_project.hpp"
#include "contracts/log_lines.hpp"
#include "contracts/paths.hpp"
#include "contracts/project.hpp"
#include "contracts/summary.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/parallel.hpp"

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <system_error>
#include <utility>
#include <vector>

namespace augur::contracts {

Expected<ContractsManifest> require_contracts_manifest(const std::string& project_dir) {
    AUGUR_TRY(std::optional<ContractsManifest> manifest, load_contracts_manifest(project_dir));
    if (!manifest) return Unexpected(usage(manifest_path(project_dir) + " not found"));
    return std::move(*manifest);
}

std::string resolve_logs_dir(const std::string& project_dir,
                             const std::optional<std::string>& explicit_dir) {
    if (explicit_dir) return resolve_path(*explicit_dir);
    if (const std::string configured = environment("VESTIGIUM_LOGS_DIR"); !configured.empty())
        return resolve_path(configured);
    return resolve_path(resolve_path(project_dir), "logs");
}

Expected<ContractCollection> unrecorded_contracts(const std::string& project_dir,
                                                  const std::string& logs_dir,
                                                  const ContractWindow& window) {
    AUGUR_TRY(const ContractsManifest manifest, require_contracts_manifest(project_dir));
    AUGUR_TRY(const ActiveMarkers markers, active_contract_markers(project_dir));
    zod::Json entries = zod::Json::array();
    for (const ContractEntry& contract : manifest.contracts) {
        const auto marker = markers.find(contract.id);
        entries.push_back(
            {{"id", contract.id},
             {"criterion", contract.criterion},
             {"symbol", contract.symbol},
             {"file", contract.file},
             {"sample", contract.sample},
             {"markerId", marker == markers.end() ? zod::Json() : zod::Json(marker->second)},
             {"state", "unrecorded"}});
    }
    const auto or_null = [](const std::optional<std::string>& value) {
        return value ? zod::Json(*value) : zod::Json();
    };
    return ContractCollection{
        logs_dir,
        {{"window", {{"since", or_null(window.since)}, {"until", or_null(window.until)}}},
         {"totals", nullptr},
         {"diagnostics", nullptr},
         {"contracts", std::move(entries)}}};
}

Expected<ContractCollection> collect_contract_summary(const std::string& project_dir,
                                                      const std::optional<std::string>& logs_dir,
                                                      const ContractWindow& window) {
    AUGUR_TRY(const ContractsManifest manifest, require_contracts_manifest(project_dir));
    const std::string logs = resolve_logs_dir(project_dir, logs_dir);
    AUGUR_TRY(ActiveMarkers markers, active_contract_markers(project_dir));
    ContractAccumulator accumulator(manifest, std::move(markers), window);
    AUGUR_TRY([[maybe_unused]] const Done read,
              for_each_log_line(
                  logs,
                  [&](std::string_view line) {
                      if (const auto event = normalize_contract_event(line))
                          accumulator.add(*event);
                  },
                  window.since));
    return ContractCollection{logs, accumulator.finish()};
}

namespace {

// 宣言と、今のソースにある印
struct Declared {
    ContractsManifest manifest;
    ActiveMarkers markers;
};
Expected<Declared> read_declared(const std::string& project_dir, bool acceptance) {
    AUGUR_TRY(std::optional<ContractsManifest> manifest,
              because(load_contracts_manifest(project_dir), "manifest-invalid"));
    if (!manifest)
        return Unexpected(
            because(usage(manifest_path(project_dir) + " not found"), "manifest-missing"));
    // C++ 以外の印は Node 版でしか読めない。無いものとして数えない
    if (has_script_contracts(project_dir))
        return Unexpected(
            because(usage("the repository has contracts outside C++; use `augur contracts report`"),
                    "script-contracts"));
    if (acceptance && std::any_of(manifest->contracts.begin(), manifest->contracts.end(),
                                  [](const ContractEntry& entry) { return entry.sample < 1; }))
        return Unexpected(
            because(usage("acceptance needs sample 1 for every contract"), "sampling-refused"));
    AUGUR_TRY(ActiveMarkers markers,
              because(active_contract_markers(project_dir), "manifest-invalid"));
    return Declared{std::move(*manifest), std::move(markers)};
}

// 1 つの記録を読んで数え、単位を終える
Expected<ContractAccumulator> count_log(const std::string& logs_dir, const std::string& name,
                                        ContractAccumulator empty, Step& step) {
    std::size_t lines = 0;
    AUGUR_TRY([[maybe_unused]] const Done read,
              step.guard(because(read_log_file(
                                     logs_dir, name,
                                     [&](std::string_view line) {
                                         ++lines;
                                         if (const auto event = normalize_contract_event(line))
                                             empty.add(*event);
                                     },
                                     step.stop()),
                                 "log-unreadable", true)));
    step.done({{"file", name},
               {"lines", lines},
               {"events", empty.events()},
               {"undated", empty.undated()}});
    return empty;
}

// 名前の順に並べた、記録ごとの数
Expected<std::vector<ContractAccumulator>> count_logs(const std::string& logs_dir,
                                                      const ContractWindow& window,
                                                      const ContractAccumulator& empty,
                                                      Step& step) {
    std::error_code ignored;
    if (!std::filesystem::is_directory(to_path(logs_dir), ignored))
        return Unexpected(
            because(failed("contract log directory not found: " + logs_dir), "logs-missing"));
    AUGUR_TRY(const LogFiles files,
              because(list_log_files(logs_dir, window.since), "log-unreadable", true));
    constexpr std::size_t most = 200;
    if (files.names.size() > most)
        return Unexpected(
            because(failed(std::to_string(files.names.size()) + " logs to read; at most " +
                           std::to_string(most) + ". Pass a later `since`"),
                    "unit-limit"));
    std::vector<ContractAccumulator> counted(files.names.size(), empty);
    std::optional<Error> problem;
    std::mutex mutex;
    in_parallel(files.names.size(), 4, [&](std::size_t at) {
        const std::string& name = files.names[at];
        Step one = step.plan({.name = "log", .key = sha256_hex(name).substr(0, 24)});
        auto count = one.start() ? count_log(logs_dir, name, empty, one)
                                 : Expected<ContractAccumulator>(Unexpected(one.not_started()));
        if (count) {
            counted[at] = std::move(count).value();
            return true;
        }
        const std::scoped_lock lock(mutex);
        if (!problem) problem = count.error();
        return false; // 1 つでも読めなければ、数は使えない
    });
    if (problem) return Unexpected(std::move(*problem));
    step.done({{"files", files.names.size()}, {"skipped", files.skipped}});
    return counted;
}

} // namespace

Expected<ContractCollection> collect_contracts_in_steps(const std::string& project_dir,
                                                        const std::string& logs_dir,
                                                        const ContractWindow& window,
                                                        bool acceptance, const Step& root,
                                                        std::optional<Step>& summary) {
    Step reading = root.begin({.name = "manifest"});
    Step logs = root.plan({.name = "logs", .after = reading.unit()});
    summary.emplace(root.plan({.name = "summary", .after = logs.unit()}));
    AUGUR_TRY(const Declared declared, reading.guard(read_declared(project_dir, acceptance)));
    reading.done(
        {{"contracts", declared.manifest.contracts.size()}, {"injected", declared.markers.size()}});
    if (!logs.start()) return Unexpected(logs.not_started());
    ContractAccumulator total(declared.manifest, declared.markers, window);
    AUGUR_TRY(const std::vector<ContractAccumulator> counted,
              logs.guard(count_logs(logs_dir, window, total, logs)));
    for (const ContractAccumulator& one : counted) total.append(one);
    return ContractCollection{logs_dir, total.finish()};
}

Expected<RuntimeTarget> resolve_runtime_target(const std::string& home,
                                               const std::string& project_dir,
                                               const std::optional<std::string>& path) {
    AUGUR_TRY(const ContractsManifest manifest, require_contracts_manifest(project_dir));
    const std::optional<std::string>& given = path ? path : manifest.runtime_file;
    if (!given)
        return Unexpected(
            usage("no runtime file: set augur.contracts.json#runtimeFile or pass "
                  "--path <repo-relative file>"));
    if (!is_repo_relative_path(*given))
        return Unexpected(usage("--path must be repository-relative: " + *given));
    const std::string runtime_file = normalize_repo_path(*given);
    const std::optional<std::string> name = runtime_template_file(runtime_file);
    if (!name)
        return Unexpected(
            usage("runtime file must end in .ts, .mts, .mjs, .js, .hpp, .hh, .hxx or "
                  ".h: " +
                  runtime_file));
    AUGUR_TRY(std::string runtime_template,
              read_text(resolve_path(home, "templates/contract-runtime/" + *name)));
    return RuntimeTarget{project_dir, runtime_file, std::move(runtime_template)};
}

Expected<RuntimeInspection> inspect_runtime(const RuntimeTarget& target) {
    AUGUR_TRY(const std::optional<std::string> existing,
              read_project_file(target.project_dir, target.runtime_file));
    return inspect_contract_runtime(existing, target.runtime_template);
}

Expected<Done> write_runtime(const RuntimeTarget& target) {
    return write_runtime_copy(target.project_dir, target.runtime_file,
                              render_contract_runtime(target.runtime_template));
}

} // namespace augur::contracts
