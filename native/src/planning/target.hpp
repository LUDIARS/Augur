// Domain: test-planning-engine
#pragma once
// 測る値の上限。頼み手が書いたものと、目録の既定値の両方に使う。
#include "support/zod.hpp"

#include <optional>
#include <string>

namespace augur::planning {

struct ExperienceTarget {
    std::string metric;
    double threshold = 0;
    std::string unit;
    std::optional<double> percentile;
    std::optional<std::string> scope;

    // schema を通した JSON から
    static ExperienceTarget from(const zod::Json& value);
    [[nodiscard]] zod::Json to_json() const;
    //"api_latency p95 <= 100ms on /search"
    [[nodiscard]] std::string describe() const;
};

// `${n}`
std::string js_text(double value);
// 省ける項目。無ければ空
std::optional<std::string> text_at(const zod::Json& object, const char* key);
std::optional<double> number_at(const zod::Json& object, const char* key);

} // namespace augur::planning
