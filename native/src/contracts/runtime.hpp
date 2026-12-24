// Domain: contract-observation
#pragma once
// 各リポへ配る契約の実行時 (src/contracts/runtime-{template,files}.ts)。
//   先頭の行が雛形の版と本文の sha256 を名乗るので、手で直した写しと古い写しを見分けられる
#include "support/error.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace augur::contracts {

// 雛形の動きを変えたら上げる
inline constexpr int runtime_template_version = 3;

struct RuntimeInspection {
    std::string state;   // current・missing・unmanaged・modified・outdated
    std::string message; // current では空
    std::string sha256;  // current だけ
};

// 写しの拡張子が選ぶ雛形のファイル名 (contract-runtime.hpp など)。知らない拡張子なら空
std::optional<std::string> runtime_template_file(std::string_view path);

std::string render_contract_runtime(std::string_view runtime_template);
// existing が空なら、まだ写しが無い
RuntimeInspection inspect_contract_runtime(const std::optional<std::string>& existing,
                                           std::string_view runtime_template);

// リポの中に書く。外へ出るなら、フォルダを作る前に断る
Expected<Done> write_runtime_copy(const std::string& project_dir, const std::string& runtime_file,
                                  std::string_view text);

} // namespace augur::contracts
