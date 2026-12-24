// Domain: test-lifecycle
#include "fixtures.hpp"
#include "ledger/bundle.hpp"
#include "ledger/fields.hpp"
#include "ledger/retirement.hpp"
#include "support/js_text.hpp"

#include "lapilli/test/check.hpp"

#include <string>
#include <vector>

using augur::testing::Fields;
using augur::testing::record;
using augur::zod::Json;

namespace {
using Ids = std::vector<std::string>;

augur::TestRecords ledger() {
    return {
        record({{"id", "t-b"}, {"anchors", {"changed"}}}),
        record({{"id", "t-a"}, {"anchors", Json::array()}, {"always", true}}),
        record({{"id", "t-c"},
                {"anchors", {"other"}},
                {"domains", {{"business", {"payments"}}, {"program", {"application/payments"}}}}}),
        record({{"id", "t-d"}, {"status", "retired"}, {"anchors", {"changed"}}})};
}

// 1 件だけの台帳を now の時点で見直した後の状態
std::string status_at(const std::string& now, Fields fields) {
    augur::TestsConfig config;
    config.retirement.exempt_kinds = {"guardrail"};
    const auto result = augur::evaluate_retirement({record(fields)}, config, now).value();
    return augur::text_at(result.records.at(0), "status");
}
} // namespace

LAPILLI_TEST("pr の束は、変わった所に触れるものと always だけを、番号の順に理由つきで選ぶ") {
    const auto bundle = augur::select_bundle(ledger(), {"pr", "main"}, {"changed"});
    LAPILLI_CHECK(bundle.test_ids() == (Ids{"t-a", "t-b"}));
    LAPILLI_CHECK_EQ(augur::stringify(bundle.reason),
                     std::string(R"({"t-a":"always","t-b":"anchor:changed"})"));
}

LAPILLI_TEST("domain は 2 つの層のどちらでも選び、ids は状態を見ない") {
    LAPILLI_CHECK(augur::select_bundle(ledger(), {"domain", "application/payments"}).test_ids() ==
                  (Ids{"t-c"}));
    LAPILLI_CHECK(augur::select_bundle(ledger(), {"domain", "payments"}).test_ids() ==
                  (Ids{"t-c"}));
    LAPILLI_CHECK(augur::select_bundle(ledger(), {"ids", "t-d, t-a"}).test_ids() ==
                  (Ids{"t-a", "t-d"}));
}

LAPILLI_TEST("束の書き方の誤り") {
    LAPILLI_CHECK(augur::parse_bundle("pr").has_value());
    LAPILLI_CHECK_EQ(augur::parse_bundle("all:x").error().message,
                     std::string("invalid bundle: all:x"));
    LAPILLI_CHECK_EQ(augur::parse_bundle("ids:").error().message,
                     std::string("ids bundle requires a selector"));
}

LAPILLI_TEST("日数と連続合格の両方がそろったときだけ probation に移る") {
    const std::string now = "2026-04-02T00:00:00.000Z";
    LAPILLI_CHECK_EQ(status_at(now, {{"passStreak", 30}}), std::string("probation"));
    LAPILLI_CHECK_EQ(status_at(now, {{"passStreak", 29}}), std::string("active"));
    LAPILLI_CHECK_EQ(
        status_at(now, {{"createdAt", "2026-02-01T00:00:00.000Z"}, {"passStreak", 30}}),
        std::string("active"));
}

LAPILLI_TEST("probation は、期限を過ぎれば退役し、落ちれば active に戻る") {
    const std::string now = "2026-07-01T00:00:00.000Z";
    augur::TestsConfig config;
    const auto result = augur::evaluate_retirement(
                            {record({{"status", "probation"}, {"passStreak", 40}})}, config, now)
                            .value();
    LAPILLI_CHECK_EQ(augur::text_at(result.records.at(0), "retiredAt"), now);
    LAPILLI_CHECK_EQ(augur::text_at(result.records.at(0), "retiredReason"),
                     std::string("inactive"));
    LAPILLI_CHECK(result.changes.at(0).from == "probation" && result.changes.at(0).to == "retired");
    LAPILLI_CHECK_EQ(status_at(now, {{"status", "probation"}, {"passStreak", 0}}),
                     std::string("active"));
}

LAPILLI_TEST("事故から生まれたものは長く残し、guardrail と always は退かせない") {
    const Json incident{{"type", "incident"}, {"ref", "INC-1"}};
    LAPILLI_CHECK_EQ(
        status_at("2026-10-01T00:00:00.000Z", {{"origin", incident}, {"passStreak", 100}}),
        std::string("active"));
    LAPILLI_CHECK_EQ(
        status_at("2027-01-02T00:00:00.000Z", {{"origin", incident}, {"passStreak", 100}}),
        std::string("probation"));
    const std::string late = "2028-01-01T00:00:00.000Z";
    LAPILLI_CHECK_EQ(status_at(late, {{"kind", "guardrail"}, {"passStreak", 500}}),
                     std::string("active"));
    LAPILLI_CHECK_EQ(status_at(late, {{"always", true}, {"passStreak", 500}}),
                     std::string("active"));
}
