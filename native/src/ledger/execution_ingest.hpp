// Domain: test-lifecycle
#pragma once
// tests ingest / seal: Revisor の実行器がノードごとに報告したものから、テストの結果と、
// 封印した実行記録を作る (src/tests/execution/ingest.ts)。seal
// が記録を保存するほかは状態を持たない。 spec/interface/execution-plan.md §6
#include "ledger/execution.hpp"
#include "ledger/execution_plan.hpp"
#include "ledger/run_store.hpp"
#include "ledger/runners.hpp"

#include <string>
#include <vector>

namespace augur {

struct LoadedOutcome {
    zod::Json outcome; // node_outcome_schema() を通ったもの
    std::string directory; // 結果のファイルがあるフォルダ。ログの名前はここから数える
};

// 計画のファイルを読み、Augur が出した計画そのものであることを digest で確かめる
Contracted<ExecutionPlan> read_plan_file(const std::string& path);
Contracted<LoadedOutcome> read_outcome_file(const std::string& path);
// 1 つのノードの、テストごとの結果。runner 自身の出力がそう言わない限り passed にしない
Contracted<std::vector<RunResult>> ingest_outcome(const ExecutionPlan& plan,
                                                  const LoadedOutcome& loaded);

// 計画全体で 1 件の記録。必須のテストが全部 passed のときだけ passed。保存して返す
Contracted<RunRecord> seal_plan(const ExecutionPlan& plan, const std::string& outcomes_directory,
                                const std::string& repo_path, RunStore& store);
// 必須に failed があれば failed、全部 passed なら passed、ほかは error
std::string sealed_status(const zod::Json& required_test_ids,
                          const std::vector<RunResult>& results);

} // namespace augur
