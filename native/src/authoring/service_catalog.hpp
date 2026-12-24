// Domain: test-lifecycle
#pragma once
// Excubitor の一覧 excubitor.catalog.yaml から、サービスの名前とポートだけを読む
// (src/tests/latency/service-catalog.ts)。YAML 全体は読まない。
#include "support/error.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace augur::authoring {

inline constexpr std::string_view catalog_file = "excubitor.catalog.yaml";

struct CatalogService {
    std::string code;
    std::optional<int> port;
    bool operator==(const CatalogService&) const = default;
};

std::vector<CatalogService> parse_catalog(std::string_view text);
Expected<std::vector<CatalogService>> read_repo_services(const std::string& repo_path);

// ARS_ROOT、無ければ Augur のフォルダの親
std::string default_ars_root(const std::string& home);
// <ars_root>/<子>/excubitor.catalog.yaml を 1 段だけ見て、code のサービスの http://127.0.0.1:<port>
// を返す。2 か所以上で宣言されていれば、選ばずに失敗にする
Expected<std::string> resolve_service_base_url(const std::string& code,
                                               const std::string& ars_root);
Expected<std::string> base_url_for(const CatalogService& service,
                                   std::string_view origin = catalog_file);

} // namespace augur::authoring
