// Domain: test-lifecycle
#include "authoring/quota.hpp"

#include "authoring/patterns.hpp"
#include "authoring/targets.hpp"
#include "support/collate.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>

namespace augur::authoring {

namespace {

// 応答時間の番人は Web/API のサービスに必ず要るので、上限では落とさない
// (spec/feature/experience-driven-constraints.md)
constexpr std::string_view mandatory_prefix = "guardrail:latency:";

std::vector<std::string> seats_of(const Json& item) {
    const std::vector<std::string> business = domains_of(item).business;
    return business.empty() ? std::vector<std::string>{"(unowned)"} : sorted_unique(business);
}

std::string last_failure(const TestRecord& test) {
    return text_of(test, test.contains("lastFailedAt") ? "lastFailedAt" : "createdAt");
}

struct Seats {
    std::map<std::string, double> used, planned;

    void take(const std::vector<std::string>& domains) {
        for (const std::string& domain : domains) {
            used[domain] += 1;
            planned[domain] += 1;
        }
    }
    void release(const TestRecord& test) {
        for (const std::string& domain : seats_of(test))
            used[domain] = std::max(0.0, used[domain] - 1);
    }
};

const TestRecord* oldest_probation(const std::vector<const TestRecord*>& relevant,
                                   const std::vector<std::string>& domains,
                                   const std::set<std::string>& replaced, bool must_cover_all) {
    const TestRecord* oldest = nullptr;
    for (const TestRecord* test : relevant) {
        if (test->at("status") != "probation" || replaced.contains(text_of(*test, "id"))) continue;
        const std::vector<std::string> own = seats_of(*test);
        const auto covers = [&](const std::string& domain) { return contains(own, domain); };
        if (must_cover_all ? !std::all_of(domains.begin(), domains.end(), covers)
                           : std::none_of(domains.begin(), domains.end(), covers))
            continue;
        if (oldest == nullptr) {
            oldest = test;
            continue;
        }
        const int age = locale_compare(last_failure(*test), last_failure(*oldest));
        if (age < 0 ||
            (age == 0 && locale_compare(text_of(*test, "id"), text_of(*oldest, "id")) < 0))
            oldest = test;
    }
    return oldest;
}

void sort_by_key(std::vector<Json>& targets) {
    std::stable_sort(targets.begin(), targets.end(), [](const Json& left, const Json& right) {
        return locale_compare(text_of(left, "key"), text_of(right, "key")) < 0;
    });
}

} // namespace

void sort_by_target_key(std::vector<Json>& dropped) {
    std::stable_sort(dropped.begin(), dropped.end(), [](const Json& left, const Json& right) {
        return locale_compare(text_of(left.at("target"), "key"),
                              text_of(right.at("target"), "key")) < 0;
    });
}

QuotaResult apply_quota(std::vector<Json> targets, const TestRecords& registry,
                        const TestsConfig& config) {
    std::vector<const TestRecord*> relevant;
    std::map<std::string, double> initial;
    std::vector<std::string> names;
    for (const TestRecord& test : registry)
        if (test.at("status") == "active" || test.at("status") == "probation") {
            relevant.push_back(&test);
            for (const std::string& domain : seats_of(test)) {
                initial[domain] += 1;
                names.push_back(domain);
            }
        }
    for (const Json& target : targets)
        for (const std::string& domain : seats_of(target)) names.push_back(domain);

    Seats seats{initial, {}};
    std::set<std::string> replaced;
    QuotaResult out;
    std::stable_sort(targets.begin(), targets.end(), [](const Json& left, const Json& right) {
        const int a = priority_rank(text_of(left, "priority")),
                  b = priority_rank(text_of(right, "priority"));
        return a != b ? a < b : locale_compare(text_of(left, "key"), text_of(right, "key")) < 0;
    });
    for (Json& target : targets) {
        const std::vector<std::string> domains = seats_of(target);
        std::vector<std::string> overflowing;
        if (!text_of(target, "key").starts_with(mandatory_prefix))
            for (const std::string& domain : domains)
                if (seats.used[domain] + 1 > config.quota.for_domain(domain))
                    overflowing.push_back(domain);
        if (!overflowing.empty()) {
            // 障害の再現は、入れ替える相手がいなくても入れる
            const bool incident = target.at("priority") == "critical" &&
                                  target.at("kind") == "regression" &&
                                  target.at("brief").contains("incident");
            const TestRecord* replacement =
                oldest_probation(relevant, overflowing, replaced, !incident);
            if (replacement != nullptr) {
                replaced.insert(text_of(*replacement, "id"));
                seats.release(*replacement);
                target["replaces"] = replacement->at("id");
            } else if (!incident) {
                out.dropped.push_back({{"target", std::move(target)}, {"reason", "quota"}});
                continue;
            }
        }
        seats.take(domains);
        out.targets.push_back(std::move(target));
    }

    Json quota = Json::object();
    for (const std::string& domain : sorted_unique(names))
        quota[domain] = {{"max", config.quota.for_domain(domain)},
                         {"active", initial[domain]},
                         {"planned", seats.planned[domain]}};
    out.quota = reorder_keys(quota);
    sort_by_key(out.targets);
    sort_by_target_key(out.dropped);
    return out;
}

} // namespace augur::authoring
