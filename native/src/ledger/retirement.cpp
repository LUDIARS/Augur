// Domain: test-lifecycle
#include "ledger/retirement.hpp"

#include "ledger/fields.hpp"
#include "support/ids.hpp"

#include <algorithm>
#include <chrono>

namespace augur {

namespace {

Expected<Millis> read_time(const std::string& value, const std::string& field) {
    Millis at{0};
    if (!parse_iso(value, at)) return Unexpected(failed(field + " must be an ISO timestamp"));
    return at;
}

} // namespace

Expected<Retirement> evaluate_retirement(TestRecords records, const TestsConfig& config,
                                         const std::string& now) {
    AUGUR_TRY(const Millis today, read_time(now, "now"));
    const TestsConfig::Retirement& policy = config.retirement;
    Retirement out{std::move(records), {}};
    for (TestRecord& record : out.records) {
        const std::string id = text_at(record, "id"), status = text_at(record, "status"),
                          kind = text_at(record, "kind");
        if (status == "candidate" || status == "retired") continue;
        if ((record.at("always").get<bool>() && policy.exempt_always) ||
            std::find(policy.exempt_kinds.begin(), policy.exempt_kinds.end(), kind) !=
                policy.exempt_kinds.end())
            continue;
        AUGUR_TRY(const Millis since,
                  read_time(text_at(record,
                                    record.contains("lastFailedAt") ? "lastFailedAt" : "createdAt"),
                            id));
        const double days =
            std::chrono::duration<double, std::milli>(today - since).count() / 86'400'000.0;
        const double streak = record.at("passStreak").get<double>();
        const auto move_to = [&](const char* to, const char* reason) {
            out.changes.push_back({id, status, to, reason});
            record["status"] = to;
        };
        if (status == "probation" && streak == 0) {
            move_to("active", "failed during probation");
        } else if (status == "active") {
            const bool settled = text_at(record.at("origin"), "type") != "incident" ||
                                 days >= policy.incident_horizon_days;
            if (settled && days >= policy.probation_after_days &&
                streak >= policy.probation_after_passes)
                move_to("probation", "failure-free probation threshold");
        } else if (days >= policy.retire_after_days) {
            move_to("retired", "failure-free retirement threshold");
            record["retiredAt"] = now;
            record["retiredReason"] = "inactive";
        }
    }
    return out;
}

} // namespace augur
