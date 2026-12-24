// Domain: contract-observation
#pragma once
// 契約の宣言に書くパス (src/contracts/paths.ts)。リポからの相対で、区切りは / に揃える。
#include <string>
#include <string_view>

namespace augur::contracts {

// path.posix.normalize
std::string posix_normalize(std::string_view path);
// path.posix.relative(dirname(from_file), target)。どちらも normalize_repo_path を通したもの
std::string relative_from_file(std::string_view from_file, std::string_view target);

// どう解いてもリポの外へ出ないパスだけ true
bool is_repo_relative_path(std::string_view path);
// 区切りは /、先頭の ./ は落とす
std::string normalize_repo_path(std::string_view path);

// C++ の契約として扱う拡張子 (src/contracts/cpp/parser.ts)。大文字と小文字は区別しない
bool is_cpp_path(std::string_view path);
bool is_header_path(std::string_view path);

} // namespace augur::contracts
