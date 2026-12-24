// Domain: contract-observation
#pragma once
// augur.inject.json と fleet ファイルの形、対象の選び方 (src/inject/{manifest,glob}.ts)
#include "support/error.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace augur::contracts {

inline constexpr std::string_view inject_manifest_name = "augur.inject.json";
inline constexpr std::string_view contract_rule = "contract-wrap";
// ログの 5 つの規則は TS/JS だけのもので、C++ 版には無い (名前は引数と設定の検査に使う)
inline constexpr std::array<std::string_view, 6> inject_rules{"entry-runtime",  "silent-catch",
                                                              "spawn-watch",    "interval-guard",
                                                              "listener-guard", contract_rule};

struct InjectManifest {
    std::string service;
    std::vector<std::string> include;
    std::vector<std::string> exclude;
    bool contract_wrap = true; // rules["contract-wrap"]。書かれていなければ有効
};

// 失敗の文は ZodError#message の形 (contracts/zod_message)
Expected<InjectManifest> load_inject_manifest(const std::string& project_dir);
// fleet に並ぶリポ。絶対パス
Expected<std::vector<std::string>> load_fleet(const std::string& path);

// `**` は何段でも、`*` は 1 段の中。ほかの字はそのまま。
// `?` だけは Node 版が正規表現に素通しするので、直前の 1 つを「無くてもよい」にする
Expected<bool> matches_any(std::string_view path, const std::vector<std::string>& patterns);

} // namespace augur::contracts
