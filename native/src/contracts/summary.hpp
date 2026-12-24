// Domain: contract-observation
#pragma once
// 契約の観測のまとめのうち、テストの報告 (tests report / flag) が使う部分。
#include "support/error.hpp"

#include <optional>
#include <string>

namespace augur {

// C++ 以外のファイルの契約があるか。あれば、契約に触れるコマンドは丸ごと Node
// 版へ渡す。宣言が無い・読めないなら false
bool has_script_contracts(const std::string& project_dir);

//[since, until] に観測された契約のまとめ (ContractsSummary と同じ JSON)。
// 宣言の無いリポと、読めなかったときは空 (報告は読み物なので、契約の都合で失敗させない)
std::optional<zod::Json> contracts_for_run(const std::string& project_dir, const std::string& since,
                                           const std::string& until);

// まとめの 1 件ごとの文 (acceptance.ts) と最後の行 (report-format.ts)
std::string contract_phase_breakdown(const zod::Json& entry);
std::string contract_latest_text(const zod::Json& entry);
std::string contract_summary_line(const zod::Json& summary);

} // namespace augur
