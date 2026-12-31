// Domain: contract-proof
#pragma once
// 式を並べて解く。答えは式の全文を鍵にして残す
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace augur::prove {

enum class Verdict { holds, fails, unknown };

struct Answer {
    Verdict verdict = Verdict::unknown;
    std::map<std::string, std::string> example; // 反例。引数の名前 → ビット列の 10 進 (bool は 0・1)
    bool from_cache = false;
};

struct Solver {
    unsigned jobs = 1;
    unsigned timeout_ms = 5000;
    std::string cache; // 空なら残さない
};

std::vector<Answer> solve(const std::vector<std::string>& questions, const Solver& how);

using Range = std::pair<long long, long long>;
// name が取りうる最小と最大。分からなければ空
std::optional<Range> range_of(const std::string& smt, const std::string& name, bool is_signed, unsigned timeout_ms);

} // namespace augur::prove
