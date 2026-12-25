// Domain: test-lifecycle
#pragma once
// テストを束ねて実行し、記録を作る (src/tests/run.ts)。tests run と、author の前後の実行が使う。
#include "config/augur_config.hpp"
#include "ledger/bundle.hpp"
#include "ledger/run_store.hpp"
#include "support/error.hpp"
#include "support/steps.hpp"

#include <optional>
#include <string>

namespace augur {

struct RunInput {
    std::string repo_path;
    BundleRequest bundle; // 文字で書いたものは parse_bundle で読む
    std::optional<std::string> head, bus;
    bool cached = false;
    bool promote = true;
    bool for_revisor = false; // 台帳を書き換えない
};

// 記録を保存して返す。対象が 0 件なら exit_code 3 の失敗 ("test bundle is empty")
// root には、spec/interface/test-operations.md の test.run の単位を足す。root を渡したときは、
// 記録を先に残し、台帳を更新できなくても失敗にしない。reused には、前の記録を返したかが入る
Expected<RunRecord> execute_run(const RunInput& input, const AugurConfig& config, RunStore& store,
                                const Step& root = Step(), bool* reused = nullptr);

} // namespace augur
