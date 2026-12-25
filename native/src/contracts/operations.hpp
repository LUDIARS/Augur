// Domain: contract-observation
#pragma once
// 契約のコマンドの中身。引数を読むのは commands.cpp と inject_command.cpp
#include "contracts/aggregate.hpp"
#include "contracts/lint.hpp"
#include "contracts/manifest.hpp"
#include "contracts/runtime.hpp"
#include "support/error.hpp"

#include <optional>
#include <string>

namespace augur::contracts {

// 宣言が無ければ「<場所> not found」(頼み方の誤り)
Expected<ContractsManifest> require_contracts_manifest(const std::string& project_dir);

//--logs、VESTIGIUM_LOGS_DIR、<リポ>/logs の順
std::string resolve_logs_dir(const std::string& project_dir,
                             const std::optional<std::string>& explicit_dir);

struct ContractCollection {
    std::string logs_dir;
    zod::Json summary; // ContractAccumulator::finish
};
// 記録のフォルダが無いときのまとめ。数えられないので、契約は unrecorded とし、数は持たない
Expected<ContractCollection> unrecorded_contracts(const std::string& project_dir,
                                                  const std::string& logs_dir,
                                                  const ContractWindow& window);
Expected<ContractCollection> collect_contract_summary(const std::string& project_dir,
                                                      const std::optional<std::string>& logs_dir,
                                                      const ContractWindow& window);

// 実行時の写しと、比べる相手の雛形
struct RuntimeTarget {
    std::string project_dir;
    std::string runtime_file;
    std::string runtime_template;
};
// path が空なら宣言の runtimeFile
Expected<RuntimeTarget> resolve_runtime_target(const std::string& home,
                                               const std::string& project_dir,
                                               const std::optional<std::string>& path);
Expected<RuntimeInspection> inspect_runtime(const RuntimeTarget& target);
Expected<Done> write_runtime(const RuntimeTarget& target);

} // namespace augur::contracts
