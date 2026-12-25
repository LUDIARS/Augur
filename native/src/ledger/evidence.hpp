// Domain: test-lifecycle
#pragma once
// テストの結果を、Praeforma の UX シナリオの証拠として届ける (src/tests/evidence.ts、
// spec/interface/praeforma-evidence.md)。
#include "ledger/registry.hpp"
#include "ledger/run_store.hpp"
#include "support/error.hpp"
#include "support/steps.hpp"

#include <functional>
#include <string>

namespace augur {

// 1 件ごとの失敗は返り値の failed に入る (PraeformaEvidenceResult と同じ JSON)。
// 誤りになるのは、<リポ>/.augur/praeforma.json が無い・壊れているときだけ (exit_code 2)
Expected<zod::Json> publish_evidence(const RunRecord& run, const TestRecords& records,
                                     const std::string& repo_path, bool dry_run);

// 登録した証拠の一覧と、行き先の無い UX の参照を記録に残す。同時には呼ばない
using SaveEvidence =
    std::function<Expected<Done>(const zod::Json& evidence, const zod::Json& unresolved)>;
// 同じことを、途中の状態を知らせながら 4 つまで並べて行い、1 件ごとに save を呼ぶ。resolve は
// 始まっている単位で、ここで終える。1 件でも登録できなければ誤り (posts-incomplete)
Expected<zod::Json> publish_evidence_in_steps(const RunRecord& run, const TestRecords& records,
                                              const std::string& repo_path, bool dry_run,
                                              const SaveEvidence& save, const Step& root,
                                              Step& resolve);

} // namespace augur
