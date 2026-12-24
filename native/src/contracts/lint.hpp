// Domain: contract-observation
#pragma once
// 宣言と実物の食い違い (src/contracts/lint.ts)。番号の重なりは、宣言を読む時に断っている
#include "contracts/manifest.hpp"

#include <string>
#include <vector>

namespace augur::contracts {

struct LintFinding {
    std::string contract_id;
    std::string code; // unresolved・stale-module・runtime-include
    std::string file;
    std::string symbol;
    std::string message;
};

Expected<std::vector<LintFinding>> lint_contracts(const std::string& project_dir,
                                                  const ContractsManifest& manifest);

} // namespace augur::contracts
