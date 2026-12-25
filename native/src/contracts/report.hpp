// Domain: contract-observation
#pragma once
// まとめの見せ方 (src/contracts/{acceptance,report-format}.ts)。summary は ContractAccumulator
// が作った JSON
#include "support/error.hpp"

#include <string>

namespace augur::contracts {

std::string format_contracts_text(const zod::Json& summary);
std::string format_contracts_markdown(const zod::Json& summary);
// 受け入れの報告 [{criterion, met, note}]。met は covered だけ (unrecorded も false)。
// 間引いて観測した契約 (sample < 1) があれば、呼ばれなかったのか見分けられないので断る
Expected<zod::Json> to_acceptance_report(const zod::Json& summary);

// String#padEnd
std::string pad_end(std::string text, std::size_t width);

} // namespace augur::contracts
