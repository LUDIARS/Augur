// Domain: test-planning-engine
#pragma once
// 体験の目標を、測れる上限に直す (spec/feature/experience-driven-constraints.md)。
#include "planning/facts.hpp"

namespace augur::planning {

struct ExperienceResolution {
    std::vector<Budget> budgets;
    std::vector<ExemptionPtr> applied;
    std::vector<ExemptionConflict> conflicts;
};

Expected<ExperienceResolution> resolve_experience(const zod::Json& goals,
                                                  const std::vector<RuntimeSignal>& signals,
                                                  const std::vector<Exemption>& proposals);

} // namespace augur::planning
