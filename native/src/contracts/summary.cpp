// Domain: contract-observation
#include "contracts/summary.hpp"

#include "contracts/operations.hpp"
#include "contracts/paths.hpp"
#include "contracts/project.hpp"

#include <algorithm>

namespace augur {

bool has_script_contracts(const std::string& project_dir) {
    const auto manifest = contracts::load_contracts_manifest(project_dir);
    if (!manifest || !manifest.value()) return false;
    const auto& entries = manifest.value()->contracts;
    // 条件の側だけが TS でも、読むには TypeScript の構文解析が要る
    return std::any_of(entries.begin(), entries.end(), [](const contracts::ContractEntry& entry) {
        return !contracts::is_cpp_path(entry.file) || !contracts::is_cpp_path(entry.module);
    });
}

std::optional<zod::Json> contracts_for_run(const std::string& project_dir, const std::string& since,
                                           const std::string& until) {
    // TS の契約は、呼び出し側が先に Node 版へ渡している。ここで数えると「差し込まれていない」になる
    if (has_script_contracts(project_dir)) return std::nullopt;
    auto collected = contracts::collect_contract_summary(project_dir, std::nullopt, {since, until});
    if (!collected) return std::nullopt;
    return std::move(collected).value().summary;
}

} // namespace augur
