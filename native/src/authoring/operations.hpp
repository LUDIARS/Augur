// Domain: test-lifecycle
#pragma once
// CLI と MCP が呼ぶ、計画・登録・作成の処理 (src/operations/tests.ts)。
#include "authoring/author.hpp"
#include "authoring/plan.hpp"
#include "authoring/plan_store.hpp"
#include "config/augur_config.hpp"
#include "support/error.hpp"
#include "support/steps.hpp"

#include <atomic>
#include <functional>
#include <string>

namespace augur::authoring {

struct Operations {
    const AugurConfig& config;
    PlanStore plans;
    PlanDependencies planning;
    AuthorDependencies authoring;
    std::function<Millis()> clock = now;

    // 本物の Anatomia・Claude・実行につないだもの。config はこれより長く生きること
    // stop が真になったら、動いている Anatomia と Claude を止める
    static Operations system(const AugurConfig& config, const std::atomic<bool>* stop = nullptr);

    // source は {type: "pr" | "incident" | "experience", …}。保存した TestPlan を返す
    [[nodiscard]] Expected<zod::Json> plan(const std::string& repo_path,
                                           const std::optional<zod::Json>& source,
                                           const Step& root = Step()) const;
    [[nodiscard]] Expected<zod::Json> get_plan(const std::string& plan_id) const;
    // input は register の項目 (file・name・runner・program など)。書いた 1 件を返す
    [[nodiscard]] Expected<zod::Json> register_test(const std::string& repo_path,
                                                    const zod::Json& input) const;
    // {registered, unmatched}
    [[nodiscard]] Expected<zod::Json> register_from_plan(const std::string& repo_path,
                                                         const std::string& plan_id) const;
    [[nodiscard]] Expected<zod::Json> author(const AuthorInput& input,
                                             const Step& root = Step()) const;

private:
    [[nodiscard]] Expected<zod::Json> stored_plan(const std::string& plan_id) const;
};

} // namespace augur::authoring
