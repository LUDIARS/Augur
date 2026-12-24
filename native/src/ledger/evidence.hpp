// Domain: test-lifecycle
#pragma once
// テストの結果を、Praeforma の UX シナリオの証拠として届ける (src/tests/evidence.ts、
// spec/interface/praeforma-evidence.md)。
#include "ledger/registry.hpp"
#include "ledger/run_store.hpp"
#include "support/error.hpp"

#include <string>

namespace augur {

// 1 件ごとの失敗は返り値の failed に入る (PraeformaEvidenceResult と同じ JSON)。
// 誤りになるのは、<リポ>/.augur/praeforma.json が無い・壊れているときだけ (exit_code 2)
Expected<zod::Json> publish_evidence(const RunRecord& run, const TestRecords& records,
                                     const std::string& repo_path, bool dry_run);

} // namespace augur
