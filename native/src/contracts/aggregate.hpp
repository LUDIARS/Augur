// Domain: contract-observation
#pragma once
// 契約の観測を、契約ごとの判定の材料にまとめる (src/contracts/aggregate.ts)。
//   数えるのは、今のソースが名乗っている印から来た観測だけ。ほかのリポの同じ名前の契約や、
//   もう無い印の観測を証拠にしない。同じ入力からは、いつも同じバイト列になる
#include "contracts/events.hpp"
#include "contracts/manifest.hpp"

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace augur::contracts {

// 両端を含む。どちらも空なら全部
struct ContractWindow {
    std::optional<std::string> since, until; // UTC の ISO 8601
};

using ActiveMarkers = std::map<std::string, std::string>; // 契約の番号 → 印の番号

// 1 件ずつ足していく。観測の履歴は持たない
class ContractAccumulator {
public:
    ContractAccumulator(const ContractsManifest& manifest, ActiveMarkers markers,
                        ContractWindow window);
    void add(const ContractEvent& event);
    // 同じ宣言で別に数えた分を、後に続けて足したのと同じにする
    void append(const ContractAccumulator& later);
    [[nodiscard]] std::size_t events() const { return events_; }
    [[nodiscard]] std::size_t undated() const { return undated_; }
    // ContractsSummary と同じ JSON
    [[nodiscard]] zod::Json finish() const;

private:
    struct Reason {
        ContractEvent event;
        std::size_t index = 0;
    };
    struct Bucket {
        double observed = 0;
        std::array<double, 5> violations{}; // 段の並びは aggregate.cpp の phases
        std::vector<Reason> reasons;        // 新しい順に 3 件まで
        std::optional<std::string> first_seen, last_seen;
    };
    static void widen(Bucket& bucket, const std::optional<std::string>& seen);
    static void keep_latest(Bucket& bucket);
    static bool newer(const Reason& left, const Reason& right);
    static void accumulate(Bucket& bucket, const ContractEvent& event, std::size_t index);
    [[nodiscard]] zod::Json summarize(const ContractEntry& contract) const;

    std::vector<ContractEntry> contracts_;
    ActiveMarkers markers_;
    ContractWindow window_;
    std::map<std::string, Bucket> buckets_;
    std::size_t events_ = 0, matched_ = 0, foreign_ = 0, out_of_window_ = 0, undated_ = 0;
};

} // namespace augur::contracts
