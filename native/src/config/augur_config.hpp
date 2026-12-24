// Domain: service-runtime
#pragma once
// Augur 自身の設定: augur.config.json、<データ>/repositories.json、環境変数
// (spec/data/persistence.md)。
#include "config/tests_config.hpp"
#include "support/error.hpp"

#include "lapilli/ordered.hpp"

#include <optional>
#include <string>

namespace augur {

struct AugurConfig {
    std::string home; // Augur のフォルダ
    int port = 4210;
    std::string log_level;
    Buses buses;
    lapilli::OrderedMap<std::string, std::string> repositories; // 名前 → 絶対パス
    double retention_days = 30;
    double max_runs_per_repository = 200;
    std::string data_dir;
    std::optional<std::string> authoring_model;
};

// 環境変数。無いときと空のときは空の文字列 (Node 版はどちらも「指定なし」と扱う)
std::string environment(const char* name);
// AUGUR_HOME、無ければ実行ファイルから上へ augur.config.json を探す
Expected<std::string> find_home(const std::string& executable);
Expected<AugurConfig> load_config(const std::string& home);
//--bus の名前: 対象リポの設定が先、次に Augur の設定
Expected<BusConfig> resolve_bus(const AugurConfig& config, const std::string& name,
                                const Buses& repository_buses);

} // namespace augur
