// Domain: test-lifecycle
#pragma once
// 実行記録の報告 (src/tests/report.ts)。
#include "ledger/registry.hpp"
#include "ledger/run_store.hpp"

#include <optional>
#include <string>

namespace augur {

// 実行記録に、動かしたテストの台帳の行 (tests) と契約のまとめ (contracts) を足したもの
using Report = zod::Json;

Report create_report(const RunRecord& run, const TestRecords& records,
                     const std::optional<zod::Json>& contracts);
std::string report_text(const Report& report);
std::string report_markdown(const Report& report);

// ✔ ✘ – !
const char* status_symbol(const std::string& status);
// String#padEnd
std::string pad_end(std::string text, std::size_t width);

} // namespace augur
