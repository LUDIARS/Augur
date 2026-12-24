// Domain: native-foundation
#include "support/ids.hpp"

#include "lapilli/test/check.hpp"

#include <algorithm>
#include <string>

using augur::Millis;

LAPILLI_TEST("sha1 と sha256") {
    LAPILLI_CHECK_EQ(augur::sha1_hex("abc"),
                     std::string("a9993e364706816aba3e25717850c26c9cd0d89d"));
    LAPILLI_CHECK_EQ(
        augur::sha256_hex("abc"),
        std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
}

LAPILLI_TEST("時刻は toISOString と Date.parse に合う") {
    LAPILLI_CHECK_EQ(augur::to_iso(Millis(0)), std::string("1970-01-01T00:00:00.000Z"));
    LAPILLI_CHECK_EQ(augur::to_iso(Millis(1709251199007)), std::string("2024-02-29T23:59:59.007Z"));
    LAPILLI_CHECK_EQ(augur::to_iso(Millis(-1)), std::string("1969-12-31T23:59:59.999Z"));
    Millis at{0};
    for (const auto& [text, expected] : {std::pair{"2024-02-29T23:59:59.007Z", 1709251199007},
                                         {"2026-01-06T09:00:00+09:00", 1767657600000},
                                         {"2026-01-06", 1767657600000},
                                         {"2026-01-06T00:00:00.1239Z", 1767657600123},
                                         {"2026-02-30T00:00:00Z", 1772409600000}}) {
        LAPILLI_CHECK(augur::parse_iso(text, at));
        LAPILLI_CHECK_EQ(at.count(), static_cast<Millis::rep>(expected));
    }
    for (const char* bad :
         {"", "yesterday", "2026-13-01", "2026-01-01T00", "2026-01-01T00:00:00Zx", "2026-01-32"})
        LAPILLI_CHECK(!augur::parse_iso(bad, at));
}

LAPILLI_TEST("番号の形") {
    const std::string run = augur::run_id(Millis(1709251199007)),
                      plan = augur::plan_id(Millis(1709251199007));
    LAPILLI_CHECK_EQ(run.substr(0, 20), std::string("r-20240229235959007-"));
    LAPILLI_CHECK_EQ(run.size(), std::size_t{28});
    // Node 版の createPlanId(new Date(1709251199007)) の時刻の部分
    LAPILLI_CHECK_EQ(plan.substr(0, 15), std::string("plan_01HQVMZ00Z"));
    LAPILLI_CHECK_EQ(plan.size(), std::size_t{31});
    LAPILLI_CHECK(plan != augur::plan_id(Millis(1709251199007)));
}
