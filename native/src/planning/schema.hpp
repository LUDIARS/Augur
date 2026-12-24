// Domain: test-planning-engine
#pragma once
// 計画の入力の形 (spec/data/core-schema.md)。
#include "support/zod.hpp"

#include <span>
#include <string>

namespace augur::planning {

std::span<const std::string> objective_kinds();
std::span<const std::string> project_domains();
std::span<const std::string> experience_qualities();

// CreatePlanRequest
const zod::Schema& plan_request_schema();

} // namespace augur::planning
