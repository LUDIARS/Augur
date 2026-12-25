// Domain: test-lifecycle
#pragma once
// tests exec-plan: 束を、Revisor が起動する実行計画にする (src/tests/execution/plan.ts と
// predictability.ts)。何をどの順で動かすかを決めるだけで、ここでは何も起動しない。
// spec/interface/execution-plan.md §3 (計画)、§4 (起動)、§5 (予測可能性と順)、§7 (方針)
#include "config/augur_config.hpp"
#include "ledger/execution.hpp"
#include "ledger/registry.hpp"
#include "ledger/run_store.hpp"
#include "support/steps.hpp"

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace augur {

using ExecutionPlan = zod::Json; // execution_plan_schema() を通ったもの

struct ExecPlanInput {
    std::string repo_path;
    std::vector<std::string> bundles;
    zod::Json subject;               // run_subject_schema() を通ったもの
    std::optional<zod::Json> policy; // test_policy_schema() を通ったもの
    // base 側の .augur/tests.jsonl の各行。無ければ、どの実行宣言も「変わった」と扱う
    std::optional<std::vector<zod::Json>> base_ledger;
    // base 側の .augur/tests.config.json (検査の前)
    std::optional<zod::Json> base_config;
    std::optional<std::vector<std::string>> changed_anchors, changed_paths;
    // bus:<名前> のタグが無いテストの bus。無ければリポの defaultBus
    std::optional<std::string> bus;
    std::optional<double> plan_schema;
};

// 選ばれたテストが 0 件なら空 (Node 版の EmptyBundleError)
Contracted<std::optional<ExecutionPlan>> build_execution_plan(const ExecPlanInput& input,
                                                              const AugurConfig& config,
                                                              const RunStore& store,
                                                              const Step& root = Step());

// 計画から executionPlanId・createdAt・planDigest を除いたものの digest
std::string plan_digest_of(zod::Json plan);
// 最初に出てくる、形の正しい bus:<名前> のタグ
std::optional<std::string> tagged_bus(const zod::Json& record);

// 通るかどうかを、動かす前にどこまで言えるか (predictability.ts)
struct HistorySample {
    std::string status; // passed・failed・error
    double duration_ms = 0;
};
struct PredictabilityContext {
    bool declaration_changed = false;
    // 変更が触れる anchor とパス。呼び出し側が渡さなければ空
    std::optional<std::set<std::string>> changed_anchors, changed_paths;
};
// { class, passRate, samples, flips, lastStatus, proximity, expectedMs }。samples は新しい順
zod::Json assess_predictability(const TestRecord& test, const std::vector<HistorySample>& samples,
                                const PredictabilityContext& context);

} // namespace augur
