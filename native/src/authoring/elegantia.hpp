// Domain: test-lifecycle
#pragma once
// Elegantia の一覧 (GET /api/antipatterns) を読む (src/tests/latency/elegantia.ts)。
// 読めなかったことも結果として返し、計画に残す。
#include "authoring/http.hpp"
#include "support/error.hpp"

#include <optional>
#include <string>
#include <vector>

namespace augur::authoring {

struct ElegantiaSource {
    std::string status; // ok・unresolved・unreachable・invalid・not_queried
    std::optional<std::string> detail, base_url;
    std::vector<zod::Json> items; // ok のときだけ。id の順
};

ElegantiaSource fetch_antipatterns(const Expected<std::string>& base_url,
                                   const HttpGet& get = http_get);

} // namespace augur::authoring
