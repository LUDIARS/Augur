// Domain: contract-observation
#pragma once
// weaver の JSONL の 1 行を契約の観測に直す (src/contracts/events.ts)。
//   実行時の contract() が書く 3
//   種類の文だけを証拠にする。ほかの行、壊れた行、書きかけの行は読み飛ばす
#include "support/zod.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace augur::contracts {

struct ContractEvent {
    enum class Kind { observed, violated, predicate_threw } kind = Kind::observed;
    std::string contract_id;
    std::optional<std::string> marker_id; // 書いた印の番号 (ctx.id)
    std::string phase;                    // pre・post・postThrow・invariant・predicate・ok
    std::optional<std::string> reason;
    std::optional<std::string> observed_at; // UTC の ISO 8601。時刻が読めなければ空
    std::optional<std::string> where;
};

std::optional<ContractEvent> normalize_contract_event(std::string_view line);
// 時差つきの ISO 8601 か、1970 年からのミリ秒。ほかの書き方は、読む機械で意味が変わるので受けない
std::optional<std::string> normalize_contract_timestamp(const zod::Json& value);

} // namespace augur::contracts
