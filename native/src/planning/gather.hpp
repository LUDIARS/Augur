// Domain: test-planning-engine
#pragma once
// 作業フォルダから計画の材料を集める。外へ呼ぶのは git だけ。集められないものは、警告を出して
// 無いまま続ける (spec/interface/cli.md)。
#include "support/error.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace augur::planning {

struct GitResult {
    bool ok = false;
    std::string out;
    std::string err;
};
GitResult run_git(const std::vector<std::string>& args, const std::string& cwd);

struct GatherIo {
    std::string cwd;
    std::function<void(const std::string&)> warn;
    std::function<const std::string&()> read_stdin;
    std::function<GitResult(const std::vector<std::string>&, const std::string&)> git = run_git;
};

// {diff?, changedFiles?}。どちらも無ければ空
std::optional<zod::Json> gather_change(const GatherIo& io, const std::string& base);
//"-" は標準入力
std::optional<std::string> read_signal(const GatherIo& io, const std::string& path);
std::optional<zod::Json> read_json_signal(const GatherIo& io, const std::string& path,
                                          std::string_view label);
zod::Json coverage_from(std::string_view path, const std::string& text);
// package.json から分かる名前・管理の道具・テストの道具。何も無ければ空。
// 中身が null のときだけは Node 版と同じく誤り
Expected<std::optional<zod::Json>> infer_project(const GatherIo& io);

} // namespace augur::planning
