// Domain: contract-observation
#pragma once
// 契約がディスクに触れる所 (src/contracts/project.ts)。リポの外を指すパスとリンクはここで断る。
//   project_dir は呼び出し側に渡されたまま受け取る (相対なら作業フォルダから)
#include "contracts/manifest.hpp"
#include "support/error.hpp"

#include <filesystem>
#include <optional>
#include <string>

namespace augur::contracts {

// <project_dir>/augur.contracts.json。誤りの文に出すので、絶対にはしない (path.join)
std::string manifest_path(const std::string& project_dir);

// 宣言の無いリポなら中身は空
Expected<std::optional<ContractsManifest>> load_contracts_manifest(const std::string& project_dir);

// リンクを解いた実体の場所。無いか、ファイルでなければ空。リポの外なら誤り
Expected<std::optional<std::string>> existing_project_path(const std::string& project_dir,
                                                           const std::string& repo_path);
// existing_project_path を読んだもの
Expected<std::optional<std::string>> read_project_file(const std::string& project_dir,
                                                       const std::string& repo_path);

Expected<Done> assert_contained(const std::filesystem::path& root,
                                const std::filesystem::path& candidate,
                                const std::string& repo_path);
// fs.realpathSync(resolve(path))
Expected<std::filesystem::path> real_path(const std::string& path);

} // namespace augur::contracts
