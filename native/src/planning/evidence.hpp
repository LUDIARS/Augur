// Domain: test-planning-engine
#pragma once
// 計画の根拠。提案・直し方・危険はどれも、ここで振った番号を指す。
#include "planning/facts.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace augur::planning {

struct Evidence {
    zod::Json list = zod::Json::array(); // {id, type, file?, detail}
    std::string objective;
    std::optional<std::string> diff;
    std::vector<std::string> changed_files; // Facts::changed_files と同じ並び
    std::optional<std::string> failure_log;
    std::optional<std::string> stack_trace;
    std::vector<std::string> runtime; // Facts::runtime と同じ並び
    std::vector<std::string> budgets; // Facts::budgets と同じ並び
    std::map<const Exemption*, std::string> exemptions;
    std::map<std::size_t, std::string> violations; // Facts::runtime の位置から
    std::vector<std::string> focused_domains;      // Facts::focused_domains と同じ並び
    std::vector<std::string> anatomia_domains;     // Facts::anatomia_domains と同じ並び

    [[nodiscard]] std::vector<std::string> change() const; // 差分と、変わったファイル
    [[nodiscard]] std::vector<std::string> failure() const; // 失敗の記録と、呼び出しの跡
};

// 並びは決まっている: 目的、プロジェクト、重点、領域、変更、失敗、網羅、測定、上限、免除、超過
Evidence extract_evidence(const Facts& facts);

//"ev-001" の数字の部分
std::string padded(std::size_t number);
//"bug_fix" → "bug fix"
std::string spaced(std::string text);

} // namespace augur::planning
