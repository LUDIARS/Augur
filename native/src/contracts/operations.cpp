// Domain: contract-observation
#include "contracts/operations.hpp"

#include "config/augur_config.hpp"
#include "contracts/inject_project.hpp"
#include "contracts/log_lines.hpp"
#include "contracts/paths.hpp"
#include "contracts/project.hpp"
#include "support/files.hpp"

#include <utility>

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
