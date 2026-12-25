// Domain: test-lifecycle
#pragma once
// テスト計画を作る (src/tests/plan/plan.ts)。分析か障害の記録から対象を選び、上限に収め、保存する。
#include "anatomia/anatomia.hpp"
#include "authoring/guardrails.hpp"
#include "authoring/plan_store.hpp"
#include "ledger/run_store.hpp"
#include "support/steps.hpp"

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace augur::authoring {

struct PlanDependencies {
    // caller_depth を渡すと、呼び出し元も同じ解析で返すよう頼む
    std::function<Expected<Json>(const std::string& repo, const std::optional<std::string>& base,
                                 const std::optional<int>& caller_depth)>
        analyze;
    std::function<Expected<Json>(const std::string& repo)> domains;
    // 複数のスレッドから同時に呼ぶ
    std::function<Expected<std::vector<Json>>(const std::string& name, const std::string& repo,
                                              int depth)>
        callers;
    std::function<Expected<std::vector<Json>>(const std::string& name, const std::string& repo)>
        find;
    std::function<Expected<Json>(const std::string& task, const std::string& repo)> where;
    LatencyDependencies latency;

    // Anatomia の CLI、リポの excubitor.catalog.yaml、Elegantia
    // stop が真になったら、動いている Anatomia を止める
    static PlanDependencies system(const std::string& home,
                                   const std::atomic<bool>* stop = nullptr);
};

// source は {type: "pr" | "incident" | "experience", …} (spec/interface/tests-api.md)。
// 渡されなかったら空。root には、spec/interface/test-operations.md の test.plan.create の単位を足す
Expected<Json> create_test_plan(const std::string& repo_path, const std::optional<Json>& source,
                                const PlanStore& plans, const RunStore& runs,
                                const PlanDependencies& dependencies, const Step& root = Step());

} // namespace augur::authoring
