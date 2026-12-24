// Domain: target-catalog
#pragma once
// 体験の目標と、それを確かめるテストの型 (spec/data/experience-goal-catalog.md の写し)。
#include "planning/target.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace augur::planning {

struct KeyResult {
    std::string id; //"KR-C01a"
    ExperienceTarget target;
    std::string note;
};

struct TestPattern {
    std::string id; //"TP-C01-1"
    std::string kind;
    std::string title;
    std::string draft; // Given/When/Then
    std::vector<std::string> verifies_key_results;
};

struct CatalogEntry {
    std::string id; //"EG-C01"
    std::string quality;
    std::string domain; // common・web・game
    std::string feel;
    std::string objective;
    std::vector<KeyResult> key_results;
    std::vector<TestPattern> patterns;
    std::vector<std::string> typical_exemptions;
};

const std::vector<CatalogEntry>& common_entries();
const std::vector<CatalogEntry>& web_entries();
const std::vector<CatalogEntry>& game_entries();
// common、web、game の順
const std::vector<const CatalogEntry*>& all_entries();
// 無ければ nullptr ("custom")
const CatalogEntry* entry_for_quality(std::string_view quality);

} // namespace augur::planning
