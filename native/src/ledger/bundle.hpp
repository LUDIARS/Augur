// Domain: test-lifecycle
#pragma once
// 動かすテストの選び方 (src/tests/bundle.ts)。
#include "ledger/registry.hpp"
#include "support/error.hpp"

#include <optional>
#include <string>
#include <vector>

namespace augur {

struct BundleRequest {
    std::string kind; //"all"、"domain"、"ids"、"pr"
    std::optional<std::string> selector;
};

struct Bundle {
    BundleRequest request;
    TestRecords tests; // 番号の順
    zod::Json reason;  // 番号 → 選んだ理由

    [[nodiscard]] std::vector<std::string> test_ids() const;
};

// "all"、"domain:<名前>"、"ids:<a,b>"、"pr"、"pr:<base>"。違えば exit_code 1
Expected<BundleRequest> parse_bundle(const std::string& value);
// anchors は pr のときに、変わった所とその呼び出し元
Bundle select_bundle(const TestRecords& records, const BundleRequest& request,
                     const std::vector<std::string>& anchors = {});

} // namespace augur
