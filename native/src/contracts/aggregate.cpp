// Domain: contract-observation
#include "contracts/aggregate.hpp"

#include <algorithm>
#include <numeric>
#include <string_view>
#include <utility>

namespace augur::contracts {

namespace {

using zod::Json;
using Kind = ContractEvent::Kind;

constexpr std::array<std::string_view, 5> phases{"pre", "post", "postThrow", "invariant",
                                                 "predicate"};
constexpr std::size_t latest_reasons = 3;

Json or_null(const std::optional<std::string>& value) { return value ? Json(*value) : Json(); }

} // namespace

ContractAccumulator::ContractAccumulator(const ContractsManifest& manifest, ActiveMarkers markers,
                                         ContractWindow window)
    : contracts_(manifest.contracts), markers_(std::move(markers)), window_(std::move(window)) {
    for (const ContractEntry& contract : contracts_) buckets_[contract.id];
}

void ContractAccumulator::add(const ContractEvent& event) {
    const std::size_t index = events_++;
    const auto bucket = buckets_.find(event.contract_id);
    const auto marker = markers_.find(event.contract_id);
    // 印の無い契約は、番号の無い観測とも合わせない
    if (bucket == buckets_.end() || marker == markers_.end() || event.marker_id != marker->second) {
        ++foreign_;
        return;
    }
    if (!event.observed_at) {
        ++undated_;
        // いつの観測か言えないものは、範囲を切った報告の証拠にならない
        if (window_.since || window_.until) return;
    } else if ((window_.since && *event.observed_at < *window_.since) ||
               (window_.until && *event.observed_at > *window_.until)) {
        ++out_of_window_;
        return;
    }
    ++matched_;
    accumulate(bucket->second, event, index);
}

// 新しい順。同じ時刻なら後の行が先、時刻の無いものは最後
bool ContractAccumulator::newer(const Reason& left, const Reason& right) {
    if (left.event.observed_at == right.event.observed_at) return left.index > right.index;
    if (!left.event.observed_at) return false;
    if (!right.event.observed_at) return true;
    return *left.event.observed_at > *right.event.observed_at;
}

void ContractAccumulator::accumulate(Bucket& bucket, const ContractEvent& event,
                                     std::size_t index) {
    if (event.kind == Kind::observed) {
        ++bucket.observed;
    } else {
        // 違反なのに段が ok なら、事後条件の失敗に数える
        const std::string phase = event.kind == Kind::predicate_threw ? "predicate"
                                  : event.phase == "ok"               ? "post"
                                                                      : event.phase;
        const auto at = std::find(phases.begin(), phases.end(), phase) - phases.begin();
        ++bucket.violations.at(static_cast<std::size_t>(at));
        bucket.reasons.push_back({event, index});
        keep_latest(bucket);
    }
    widen(bucket, event.observed_at);
}

void ContractAccumulator::keep_latest(Bucket& bucket) {
    std::sort(bucket.reasons.begin(), bucket.reasons.end(), newer);
    if (bucket.reasons.size() > latest_reasons)
        bucket.reasons.erase(bucket.reasons.begin() + latest_reasons, bucket.reasons.end());
}

void ContractAccumulator::widen(Bucket& bucket, const std::optional<std::string>& seen) {
    if (!seen) return;
    if (!bucket.first_seen || *seen < *bucket.first_seen) bucket.first_seen = seen;
    if (!bucket.last_seen || *seen > *bucket.last_seen) bucket.last_seen = seen;
}

void ContractAccumulator::append(const ContractAccumulator& later) {
    for (const auto& [id, added] : later.buckets_) {
        Bucket& bucket = buckets_[id];
        bucket.observed += added.observed;
        for (std::size_t i = 0; i < bucket.violations.size(); ++i)
            bucket.violations.at(i) += added.violations.at(i);
        for (Reason reason : added.reasons) {
            reason.index += events_;
            bucket.reasons.push_back(std::move(reason));
        }
        keep_latest(bucket);
        widen(bucket, added.first_seen);
        widen(bucket, added.last_seen);
    }
    events_ += later.events_;
    matched_ += later.matched_;
    foreign_ += later.foreign_;
    out_of_window_ += later.out_of_window_;
    undated_ += later.undated_;
}

Json ContractAccumulator::summarize(const ContractEntry& contract) const {
    const Bucket& bucket = buckets_.at(contract.id);
    const auto marker = markers_.find(contract.id);
    const double violated =
        std::accumulate(bucket.violations.begin(), bucket.violations.end(), 0.0);
    const std::string state = violated > 0          ? "violated"
                              : bucket.observed > 0 ? "covered"
                                                    : "uncovered";
    Json violations = Json::object();
    for (std::size_t i = 0; i < phases.size(); ++i)
        violations[std::string(phases.at(i))] = bucket.violations.at(i);
    Json reasons = Json::array();
    for (const Reason& reason : bucket.reasons)
        reasons.push_back({
            {"phase",
             reason.event.kind == Kind::predicate_threw ? "predicate" : reason.event.phase},
            {"reason", reason.event.reason.value_or("(no reason reported)")},
            {"observedAt", or_null(reason.event.observed_at)},
            {"where", or_null(reason.event.where)},
        });
    Json uncovered;
    if (state == "uncovered") uncovered = marker == markers_.end() ? "not-injected" : "not-called";
    return {
        {"id", contract.id},
        {"criterion", contract.criterion},
        {"symbol", contract.symbol},
        {"file", contract.file},
        {"sample", contract.sample},
        {"markerId", marker == markers_.end() ? Json() : Json(marker->second)},
        {"state", state},
        {"calls", bucket.observed + violated},
        {"observed", bucket.observed},
        {"violations", std::move(violations)},
        {"violationTotal", violated},
        {"latestReasons", std::move(reasons)},
        {"firstSeen", or_null(bucket.first_seen)},
        {"lastSeen", or_null(bucket.last_seen)},
        {"uncoveredReason", std::move(uncovered)},
    };
}

Json ContractAccumulator::finish() const {
    Json contracts = Json::array();
    std::map<std::string, std::size_t> totals;
    for (const ContractEntry& contract : contracts_) {
        contracts.push_back(summarize(contract));
        ++totals[contracts.back().at("state").get<std::string>()];
    }
    return {
        {"window", {{"since", or_null(window_.since)}, {"until", or_null(window_.until)}}},
        {"totals",
         {{"covered", totals["covered"]},
          {"violated", totals["violated"]},
          {"uncovered", totals["uncovered"]}}},
        {"diagnostics",
         {{"events", events_},
          {"matched", matched_},
          {"foreign", foreign_},
          {"outOfWindow", out_of_window_},
          {"undated", undated_}}},
        {"contracts", std::move(contracts)},
    };
}

} // namespace augur::contracts
