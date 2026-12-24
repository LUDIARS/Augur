// Domain: target-catalog
// 目録が Node 版 (data/catalog.json) と同じで、仕様書と入力の形に合っているか。
#include "planning/catalog.hpp"
#include "planning/schema.hpp"
#include "support/files.hpp"

#include "lapilli/test/check.hpp"

#include <algorithm>
#include <string>

using augur::planning::CatalogEntry;
using augur::zod::Json;

namespace {
Json to_json(const CatalogEntry& entry) {
    Json key_results = Json::array(), patterns = Json::array();
    for (const auto& item : entry.key_results)
        key_results.push_back(
            Json{{"id", item.id}, {"target", item.target.to_json()}, {"note", item.note}});
    for (const auto& item : entry.patterns)
        patterns.push_back(Json{{"id", item.id},
                                {"kind", item.kind},
                                {"title", item.title},
                                {"draft", item.draft},
                                {"verifiesKeyResults", item.verifies_key_results}});
    return Json{{"id", entry.id},
                {"quality", entry.quality},
                {"domain", entry.domain},
                {"feel", entry.feel},
                {"objective", entry.objective},
                {"keyResults", key_results},
                {"patterns", patterns},
                {"typicalExemptions", entry.typical_exemptions}};
}
} // namespace

LAPILLI_TEST("Node 版の目録と、キーの順まで同じ") {
    Json entries = Json::array();
    for (const CatalogEntry* entry : augur::planning::all_entries())
        entries.push_back(to_json(*entry));
    const Json exported =
        augur::read_json(AUGUR_ROOT "/native/tests/planning/data/catalog.json").value();
    LAPILLI_CHECK(lapilli::json::stringify(entries) == lapilli::json::stringify(exported));
}

LAPILLI_TEST("custom のほかの質が、ちょうど 1 度ずつある") {
    std::vector<std::string> covered;
    for (const CatalogEntry* entry : augur::planning::all_entries())
        covered.push_back(entry->quality);
    const auto qualities = augur::planning::experience_qualities();
    std::vector<std::string> expected(qualities.begin(), qualities.end());
    std::erase(expected, "custom");
    std::sort(covered.begin(), covered.end());
    std::sort(expected.begin(), expected.end());
    LAPILLI_CHECK(covered == expected);
    LAPILLI_CHECK(augur::planning::entry_for_quality("custom") == nullptr);
}

LAPILLI_TEST("番号は仕様書にあり、型はその項目の結果を指す") {
    const std::string spec =
        augur::read_text(AUGUR_ROOT "/spec/data/experience-goal-catalog.md").value();
    for (const CatalogEntry* entry : augur::planning::all_entries()) {
        LAPILLI_CHECK(spec.contains(entry->id));
        for (const auto& item : entry->key_results) LAPILLI_CHECK(spec.contains(item.id));
        for (const auto& pattern : entry->patterns) {
            LAPILLI_CHECK(spec.contains(pattern.id));
            LAPILLI_CHECK(!pattern.verifies_key_results.empty());
            for (const std::string& id : pattern.verifies_key_results)
                LAPILLI_CHECK(std::any_of(entry->key_results.begin(), entry->key_results.end(),
                                          [&](const auto& item) { return item.id == id; }));
        }
    }
}
