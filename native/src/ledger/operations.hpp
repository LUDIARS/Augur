#pragma once
// 台帳と実行記録に対する操作 (src/operations/tests.ts)。CLI と MCP が同じ関数を呼ぶ。
// repo_path は絶対パス。返す JSON は Node 版と同じ形。exit_code は CLI の終了コード
#include "config/augur_config.hpp"
#include "ledger/registry.hpp"
#include "ledger/report.hpp"
#include "ledger/run.hpp"
#include "ledger/run_store.hpp"
#include "support/error.hpp"

#include <optional>
#include <string>
#include <vector>

namespace augur::operations {

// MCP の repoPath か repository (Augur の設定にある名前)。repoPath が先
Expected<std::string> resolve_repository(const AugurConfig& config,
                                         const std::optional<std::string>& repository,
                                         const std::optional<std::string>& repo_path);

struct TestQuery {
    std::optional<std::string> domain, kind, status;
};
Expected<TestRecords> list_tests(const std::string& repo_path, const TestQuery& query = {});
// 業務ドメインごとのテストの一覧 (ServiceCatalog)
Expected<zod::Json> catalog(const AugurConfig& config, const std::string& repo_path);

// input.bundle の書き方が誤りなら exit_code 1、対象が 0 件なら 3
Expected<RunRecord> run(const AugurConfig& config, const RunInput& input);
Expected<RunRecord> find_run(const AugurConfig& config, const std::string& run_id);
Expected<std::vector<RunRecord>> list_runs(const AugurConfig& config, const RunQuery& query);
Expected<Report> report(const AugurConfig& config, const std::string& run_id);
// verdict は { decision, by, at, note? }。判定を付けた記録を返す
Expected<RunRecord> verdict(const AugurConfig& config, const std::string& run_id,
                            const zod::Json& verdict);
// 届いた結果 (FlagResult)。url が無ければ AUGUR_REVISOR_URL、それも無ければ既定の場所
Expected<zod::Json> flag(const AugurConfig& config, const std::string& run_id,
                         const std::string& pull_request,
                         const std::optional<std::string>& url = std::nullopt);
Expected<zod::Json> evidence(const AugurConfig& config, const std::string& run_id,
                             const std::string& repo_path, bool dry_run);

// { changes, applied }。at が無ければ今
Expected<zod::Json> sweep(const std::string& repo_path, const std::optional<std::string>& at,
                          bool apply);
Expected<TestRecord> revive(const std::string& repo_path, const std::string& test_id);
// { files, applied }。apply なら、退役したテストだけのファイルと台帳の行を消す
Expected<zod::Json> prune(const std::string& repo_path, bool apply);

} // namespace augur::operations
