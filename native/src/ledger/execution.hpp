// Domain: test-lifecycle
#pragma once
// Augur (計画と解釈) と Revisor (起動) の間の契約: 実行計画・ノードの結果・ホストの方針・誤りの符号
// (src/tests/execution/types.ts と canonical.ts)。正は spec/interface/execution-plan.md
#include "support/error.hpp"

#include <string>
#include <utility>

namespace augur {

inline constexpr const char* execution_plan_schema_name = "augur.execution-plan/1";
inline constexpr const char* node_outcome_schema_name = "revisor.node-outcome/1";
inline constexpr const char* test_policy_schema_name = "revisor.test-policy/1";
inline constexpr const char* ordering_policy = "least-predictable-first/1";

// 呼び出し側が直せる契約違反 (ExecutionContractError)。code は spec の §8
struct ContractError {
    std::string code;
    std::string message;
    zod::Json details = zod::Json::object();
    // internal だけが 2、ほかは 1
    [[nodiscard]] int exit_code() const { return code == "internal" ? 2 : 1; }
};
template <class T>
using Contracted = BasicExpected<T, ContractError>;

inline BasicUnexpected<ContractError> contract_error(std::string code, std::string message,
                                                     zod::Json details = zod::Json::object()) {
    return BasicUnexpected(ContractError{std::move(code), std::move(message), std::move(details)});
}

// 契約の外で起きた失敗の読み替え。Node 版は投げられた Error の message をそのまま載せる
template <class T>
Contracted<T> or_internal(Expected<T> result) {
    if (!result) return contract_error("internal", issue_list(result.error()));
    return std::move(result).value();
}
// 台帳と設定の誤りは呼び出し側が直すもの (exit 1) で、内部エラーではない (ledgerStep)
template <class T>
Contracted<T> or_ledger_fault(Expected<T> result) {
    if (!result) return contract_error("ledger_invalid", issue_list(result.error()));
    return std::move(result).value();
}

zod::SchemaPtr execution_plan_schema();
// 知らない項目は捨てずに残す。知らない termination も通し、解釈のときに error にする
zod::SchemaPtr node_outcome_schema();
zod::SchemaPtr test_policy_schema();

// String(value): JSON から来た値を JS が文字列にするときの形。nullptr は undefined
std::string js_string(const zod::Json* value);
// キーを UTF-16 の符号単位の昇順に並べ、空白を入れない JSON
std::string canonical_json(const zod::Json& value);
// canonical_json の SHA-256 (16 進)
std::string digest_of(const zod::Json& value);

} // namespace augur
