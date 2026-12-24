// Domain: test-planning-engine
#pragma once
// plan の旗から CreatePlanRequest を組み立てる (spec/interface/cli.md の Options)。
#include "app/args.hpp"
#include "planning/gather.hpp"

namespace augur::planning {

// まだ schema は通していない
Expected<zod::Json> build_request(const Args& args, const GatherIo& io);

} // namespace augur::planning
