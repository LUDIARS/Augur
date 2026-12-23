#include "contracts/summary.hpp"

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

// 集計はこれから。それまでは「契約の無いリポ」として振る舞う
std::optional<zod::Json> contracts_for_run(const std::string&, const std::string&,
                                           const std::string&) {
    return std::nullopt;
}
std::string contract_phase_breakdown(const zod::Json&) { return {}; }
std::string contract_latest_text(const zod::Json&) { return {}; }
std::string contract_summary_line(const zod::Json&) { return {}; }

} // namespace augur
