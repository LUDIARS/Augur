// Domain: test-lifecycle
#include "ledger/bundle.hpp"

#include "ledger/fields.hpp"
#include "support/collate.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <set>

namespace augur {

std::vector<std::string> Bundle::test_ids() const {
    std::vector<std::string> ids;
    for (const TestRecord& test : tests) ids.push_back(text_at(test, "id"));
    return ids;
}

Expected<BundleRequest> parse_bundle(const std::string& value) {
    if (value == "all") return BundleRequest{"all", std::nullopt};
    const std::size_t colon = value.find(':');
    BundleRequest request{value.substr(0, colon), std::nullopt};
    if (colon != std::string::npos) request.selector = value.substr(colon + 1);
    if (request.kind != "pr" && request.kind != "domain" && request.kind != "ids")
        return Unexpected(usage("invalid bundle: " + value));
    if (request.kind != "pr" && request.selector.value_or("").empty())
        return Unexpected(usage(request.kind + " bundle requires a selector"));
    return request;
}

Bundle select_bundle(const TestRecords& records, const BundleRequest& request,
                     const std::vector<std::string>& anchors) {
    const std::string selector = request.selector.value_or("");
    const std::set<std::string> impacted(anchors.begin(), anchors.end());
    std::set<std::string> ids;
    if (request.kind == "ids")
        for (const std::string& id : lapilli::text::split(selector, ','))
            ids.insert(lapilli::text::js_trim(id));

    // 選んだ理由。選ばないなら空
    const auto reason_for = [&](const TestRecord& record) -> std::string {
        if (request.kind == "ids") return ids.contains(text_at(record, "id")) ? "explicit" : "";
        const std::string& status = text_at(record, "status");
        if (status != "active" && status != "probation") return "";
        if (request.kind == "all") return "all";
        if (request.kind == "domain") {
            const zod::Json& domains = record.at("domains");
            const bool owned = includes(domains.at("business"), selector) ||
                               includes(domains.at("program"), selector);
            return owned ? "domain:" + selector : "";
        }
        std::set<std::string, lapilli::text::JsLess> hit;
        for (const zod::Json& anchor : record.at("anchors"))
            if (impacted.contains(anchor.get<std::string>())) hit.insert(anchor.get<std::string>());
        if (!hit.empty()) return "anchor:" + *hit.begin();
        return record.at("always").get<bool>() ? "always" : "";
    };

    Bundle bundle{request, {}, zod::Json::object()};
    for (const TestRecord& record : records)
        if (!reason_for(record).empty()) bundle.tests.push_back(record);
    std::stable_sort(bundle.tests.begin(), bundle.tests.end(),
                     [](const TestRecord& left, const TestRecord& right) {
                         return locale_compare(text_at(left, "id"), text_at(right, "id")) < 0;
                     });
    for (const TestRecord& record : bundle.tests)
        bundle.reason[text_at(record, "id")] = reason_for(record);
    return bundle;
}

} // namespace augur
