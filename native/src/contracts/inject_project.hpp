// Domain: contract-observation
#pragma once
// リポ 1 つへの差し込み (src/inject/{project,contract-project,contract-markers}.ts)
#include "contracts/aggregate.hpp"
#include "contracts/inject_manifest.hpp"
#include "contracts/inject_source.hpp"
#include "support/error.hpp"

#include <optional>
#include <string>
#include <vector>

namespace augur::contracts {

enum class InjectAction { scan, apply, check, remove };

// どの契約を対象にするか。どれも無ければ全部
struct ContractSelection {
    std::optional<std::string> diff_base; // この版から増えた関数だけ (Anatomia に聞く)
    std::optional<std::string> analysis_file; // すでにある Anatomia の結果を使う
    bool include_existing = false;            // 上の 2 つより強い
    // diff_base で、もう聞いてある答え。あれば聞き直さない
    const zod::Json* review = nullptr;
};

// 失敗の文は ZodError#message の形。home は diff_base で Anatomia を探すときだけ使う
Expected<std::vector<ContractTarget>> load_contract_targets(const std::string& home,
                                                            const std::string& project_dir,
                                                            const ContractSelection& selection);

struct InjectOptions {
    bool write = false;
    std::vector<std::string> rules; // 空なら全部
};
// {project, service, points, filesChanged, summary}
Expected<zod::Json> run_inject(const std::string& project_dir, InjectAction action,
                               const std::vector<ContractTarget>& targets,
                               const InjectOptions& options);

// 今のソースに差し込まれている契約。設定が無い・読めないリポは「何も差し込まれていない」
Expected<ActiveMarkers> active_contract_markers(const std::string& project_dir);

// TS/JS のファイルが差し込みの対象に入るか。入るなら TypeScript の構文解析が要るので、Node 版へ渡す
bool injects_scripts(const std::string& project_dir);

} // namespace augur::contracts
