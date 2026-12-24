// Domain: test-lifecycle
#pragma once
// 受け入れた実行を、Revisor の PR に外部の検証として届ける (src/tests/flag.ts、
// spec/interface/revisor-verification.md)。
#include "ledger/run_store.hpp"
#include "support/error.hpp"

#include <optional>
#include <string>

namespace augur {

// 合格していて、accept の判定が付いている記録だけを届けられる
Expected<Done> check_flaggable(const RunRecord& run);
// 届かなかった理由も値で返す (run_record_schema() の flag)。contracts は契約の件数
zod::Json flag_run(const RunRecord& run, const std::string& pull_request,
                   const std::string& revisor_url, const std::optional<zod::Json>& contracts);

} // namespace augur
