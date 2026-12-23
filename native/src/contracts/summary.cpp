#include "contracts/summary.hpp"

namespace augur {

// contracts の担当が実装する (native/README.md の分担)。それまでは「契約の無いリポ」として振る舞う
bool has_script_contracts(const std::string&) { return false; }
std::optional<zod::Json> contracts_for_run(const std::string&, const std::string&,
                                           const std::string&) {
    return std::nullopt;
}
std::string contract_phase_breakdown(const zod::Json&) { return {}; }
std::string contract_latest_text(const zod::Json&) { return {}; }
std::string contract_summary_line(const zod::Json&) { return {}; }

} // namespace augur
