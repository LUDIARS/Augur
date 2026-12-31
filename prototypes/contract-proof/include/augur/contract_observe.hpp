// Domain: contract-observation
#pragma once
// Lorica の契約を、Augur の観測の記録 (contracts.jsonl) につなぐ。
// 条件の判定は Lorica、記録と日ごとの入れ替えは今の実行時 (augur::detail) が受け持つ。
//
// 契約ファイル:
//   inline constexpr auto area = [](auto on) {
//       return std::move(on).pre(…, "…").post(…, "…"); };
// 差し込んだ形:
//   int area(int w, int h) { return augur::observe_contract(spec, contract::area,
//       [&](auto&&...) -> int { 元の本体 }, w, h); }
#include <augur/contract_runtime.hpp>
#include <lorica/contract_overlay.hpp>

namespace augur {

template <class Contract, class Body, class... Args>
decltype(auto) observe_contract(const ContractSpec& spec, const Contract& contract, Body&& body, Args&... args) {
    const detail::Context context{{"contract", spec.contractId}, {"id", spec.id}, {"where", spec.where},
                                  {"observed_at", detail::iso_time(detail::now_ms())}};
    bool clean = true;
    const auto record = [&](const lorica::contracts::contract_violation& violation) {
        const char* phase = violation.kind() == lorica::contracts::assertion_kind::pre ? "pre" : "post";
        const bool threw = violation.mode() == lorica::contracts::detection_mode::evaluation_exception;
        if (!threw || violation.kind() == lorica::contracts::assertion_kind::post) clean = false; // 今の実行時と同じ
        const std::string reason = threw ? std::string(phase) + " predicate threw" : violation.comment();
        detail::record(threw ? "contract predicate threw" : "contract violated", detail::with(context, phase, &reason));
    };
    const auto observed = contract(LORICA_CONTRACT_WITH(observe, std::ref(body))).on_violation(record);
    const auto finish = [&] {
        if (clean && detail::sampled_in(spec.sample)) detail::record("contract observed", detail::with(context, "ok"));
    };
    if constexpr (std::is_void_v<decltype(observed(args...))>) {
        observed(args...);
        finish();
    } else if constexpr (std::is_reference_v<decltype(observed(args...))>) {
        auto&& result = observed(args...);
        finish();
        return static_cast<decltype(result)>(result);
    } else {
        auto result = observed(args...);
        finish();
        return result;
    }
}

} // namespace augur
