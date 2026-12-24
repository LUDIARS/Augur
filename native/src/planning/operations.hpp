// Domain: test-planning-engine
#pragma once
// plan と review-plan の中身。コマンドと MCP、tests plan (authoring) が同じ関数を呼ぶ。
#include "planning/facts.hpp"
#include "support/error.hpp"

#include <string>
#include <string_view>

namespace augur::planning {

// CreatePlanRequest から PlanResponse を作る。時刻も乱数も使わず、外へは何も呼ばない
Expected<zod::Json> create_plan(const zod::Json& request, const PlanOptions& options = {});

//--json が無いときの文章 (spec/interface/cli.md の Text Output Format)
std::string plan_text(const zod::Json& plan, const std::string& kind);

// Revisor が送る変更のあらまし (version 1) から、点検の要否を答える
// (spec/interface/review-plan-cli.md)
Expected<zod::Json> review_plan(std::string_view text);

} // namespace augur::planning
