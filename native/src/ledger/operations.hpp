#pragma once
// 台帳と実行記録に対する操作 (src/operations/tests.ts)。CLI と MCP が同じ関数を呼ぶ。
#include "config/augur_config.hpp"
#include "ledger/run.hpp"
#include "ledger/run_store.hpp"
#include "support/error.hpp"

namespace augur::operations {

// input.bundle の書き方が誤りなら exit_code 1、対象が 0 件なら 3
Expected<RunRecord> run(const AugurConfig& config, const RunInput& input);

} // namespace augur::operations
