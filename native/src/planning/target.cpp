// Domain: test-planning-engine
#include "planning/target.hpp"

namespace augur::planning {

using zod::Json;

std::string js_text(double value) { return lapilli::json::number_to_js_string(value); }

std::optional<std::string> text_at(const Json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end()) return std::nullopt;
    return found->get<std::string>();
}

std::optional<double> number_at(const Json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end()) return std::nullopt;
    return lapilli::json::js_number_value(*found);
}

ExperienceTarget ExperienceTarget::from(const Json& value) {
    return {.metric = value.at("metric").get<std::string>(),
            .threshold = lapilli::json::js_number_value(value.at("threshold")),
            .unit = value.at("unit").get<std::string>(),
            .percentile = number_at(value, "percentile"),
            .scope = text_at(value, "scope")};
}

Json ExperienceTarget::to_json() const {
    Json out{{"metric", metric}, {"threshold", threshold}, {"unit", unit}};
    if (percentile) out["percentile"] = *percentile;
    if (scope) out["scope"] = *scope;
    return out;
}

std::string ExperienceTarget::describe() const {
    return metric + (percentile ? " p" + js_text(*percentile) : "") + " <= " + js_text(threshold) +
           unit + (scope ? " on " + *scope : "");
}

} // namespace augur::planning
