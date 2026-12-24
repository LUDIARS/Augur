// Domain: test-lifecycle
#include "authoring/elegantia.hpp"

#include "authoring/patterns.hpp"
#include "support/collate.hpp"
#include "support/js_parse.hpp"

#include "lapilli/text.hpp"

#include <algorithm>

namespace augur::authoring {

namespace {

const zod::Schema& answer_schema() {
    using namespace zod;
    static const SchemaPtr instance = [] {
        const auto name = string()->min(1);
        const auto budget = object({{"metric", name},
                                    {"threshold", number()},
                                    {"unit", name},
                                    {"percentile", optional(number())},
                                    {"scope", optional(string())}})
                                ->passthrough();
        const auto item = object({{"id", name},
                                  {"title", optional(string())},
                                  {"augur", optional(nullable(budget))}})
                              ->passthrough();
        return SchemaPtr(object({{"items", array(item)}})->passthrough());
    }();
    return *instance;
}

} // namespace

ElegantiaSource fetch_antipatterns(const Expected<std::string>& base_url, const HttpGet& get) {
    if (!base_url) return {"unresolved", base_url.error().message, std::nullopt, {}};
    std::string base = *base_url;
    while (base.ends_with('/')) base.pop_back();
    const std::string url = base + "/api/antipatterns";
    const auto broken = [&](const char* status, const std::string& why) {
        return ElegantiaSource{status, "GET " + url + " " + why, *base_url, {}};
    };
    const HttpAnswer answer = get(url, std::chrono::seconds(3), true);
    if (!answer.status) return broken("unreachable", "failed: " + answer.error.value_or(""));
    if (*answer.status < 200 || *answer.status > 299)
        return broken("unreachable", "returned HTTP " + std::to_string(*answer.status));
    if (answer.error) return broken("invalid", "returned invalid JSON: " + *answer.error);
    // Response#json は先頭の BOM を捨ててから読む
    std::string_view body = answer.body;
    if (body.starts_with("\xEF\xBB\xBF")) body.remove_prefix(3);
    std::string why;
    const auto value = js_parse(lapilli::text::sanitize_utf8(body), &why);
    if (!value) return broken("invalid", "returned invalid JSON: " + why);
    const zod::Result parsed = zod::safe_parse(answer_schema(), &*value);
    if (!parsed.success())
        return broken("invalid",
                      "broke the antipattern contract: " + zod::error_message(parsed.issues));
    ElegantiaSource out{"ok", std::nullopt, *base_url,
                        parsed.data->at("items").get<std::vector<Json>>()};
    std::stable_sort(out.items.begin(), out.items.end(), [](const Json& left, const Json& right) {
        return locale_compare(text_of(left, "id"), text_of(right, "id")) < 0;
    });
    return out;
}

} // namespace augur::authoring
