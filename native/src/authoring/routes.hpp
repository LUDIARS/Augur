// Domain: test-lifecycle
#pragma once
// Anatomia の入口の一覧から HTTP の経路を取り出す (src/tests/latency/routes.ts)。
// 動詞とパスは、Anatomia
// の理由の文、無ければ登録している元のコードから読む。読めなければ推測しない。
#include "support/zod.hpp"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace augur::authoring {

struct HttpRoute {
    std::string anchor, symbol, file;
    double line = 0;
    std::optional<std::string> method, path;
};
struct RouteSelection {
    std::vector<HttpRoute> probes; // method と path は必ずある。同じ path は 1 つ
    std::vector<std::pair<HttpRoute, std::string>> skipped; // 測らない理由つき
};

using SourceReader = std::function<std::optional<std::string>(const std::string& file)>;
SourceReader repo_source_reader(const std::string& repo_path);
// ファイル・行・名前の順
std::vector<HttpRoute> http_routes_from(const zod::Json& graph, const SourceReader& read_source);
// 測るのは引数の無い GET だけ
RouteSelection select_probes(const std::vector<HttpRoute>& routes);

} // namespace augur::authoring
