// Domain: test-lifecycle
#pragma once
// 受け入れた実行を、Revisor の PR に外部の検証として届ける (src/tests/flag.ts、
// spec/interface/revisor-verification.md)。
#include "ledger/run_store.hpp"
#include "support/error.hpp"
#include "support/steps.hpp"

#include <optional>
#include <string>

namespace augur {

// 合格していて、accept の判定が付いている記録だけを届けられる
Expected<Done> check_flaggable(const RunRecord& run);
// Revisor の場所と、その workflow token。token はこの PC の Revisor にだけ送る。
// 空なら何も送らず、記録できなかったと答える
struct RevisorAddress {
    std::string url, token;
};
// 届かなかった理由も値で返す (run_record_schema() の flag)。contracts は契約の件数
// 記録は書き換えない
zod::Json flag_run(const RunRecord& run, const std::string& pull_request,
                   const RevisorAddress& revisor, const std::optional<zod::Json>& contracts);
// 同じことを、途中の状態を知らせながら行う。check は始まっている単位で、ここで終える。
// 届けた PR の id を返す。届かなければ、理由の名前を付けた誤り
Expected<std::string> deliver_flag(const RunRecord& run, const std::string& pull_request,
                                   const RevisorAddress& revisor,
                                   const std::optional<zod::Json>& contracts, const Step& root,
                                   Step& check);

} // namespace augur
