// Domain: target-catalog
#include "planning/catalog.hpp"

namespace augur::planning {

const std::vector<const CatalogEntry*>& all_entries() {
    static const std::vector<const CatalogEntry*> entries = [] {
        std::vector<const CatalogEntry*> out;
        for (const auto* part : {&common_entries(), &web_entries(), &game_entries()})
            for (const CatalogEntry& entry : *part) out.push_back(&entry);
        return out;
    }();
    return entries;
}

const CatalogEntry* entry_for_quality(std::string_view quality) {
    for (const CatalogEntry* entry : all_entries())
        if (entry->quality == quality) return entry;
    return nullptr;
}

} // namespace augur::planning
