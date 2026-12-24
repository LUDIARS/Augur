// Domain: test-lifecycle
#pragma once
// テスト計画の形と、<データ>/test-plans/plan_<ULID>.json への保存 (spec/data/persistence.md)。
#include "support/error.hpp"
#include "support/ids.hpp"

#include <functional>
#include <optional>
#include <string>

namespace augur::authoring {

zod::SchemaPtr test_plan_schema();
zod::SchemaPtr plan_id_schema(); // 大文字の plan_<ULID> だけ

struct PlanStore {
    std::string data_dir;
    std::function<Millis()> clock = now;
    std::function<std::string(Millis)> new_id = plan_id;

    // 番号を付けて保存し、schema を通した計画を返す
    [[nodiscard]] Expected<zod::Json> save(zod::Json plan, const std::string& repo_path) const;
    // {kind, planId, createdAt, repoPath, plan}。古い置き場 plans/ と、古い形 (包み無し・response
    // の中) も読む。無ければ空
    [[nodiscard]] Expected<std::optional<zod::Json>> get(const std::string& id) const;
};

} // namespace augur::authoring
