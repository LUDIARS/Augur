// Domain: test-lifecycle
#pragma once
// tests latency: 動いているサービスの、引数の無い GET を順に測る
// (src/tests/latency/{measure,runner}.ts)。サービスの起動はしない。
#include "authoring/http.hpp"
#include "authoring/routes.hpp"
#include "authoring/service_catalog.hpp"
#include "support/error.hpp"
#include "support/steps.hpp"

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace augur::authoring {

struct LatencyOptions {
    std::optional<std::string> service;
    double iterations = 20;
    double threshold_ms = 1000;
    double request_timeout_ms = 10000;
};
// Thread-safety: thread-compatible。stop の指す旗だけは、別のスレッドから立ててよい
struct LatencyProbe {
    HttpGet get = http_get;
    std::function<double()> now_ms;          // 無ければ単調時計
    const std::atomic<bool>* stop = nullptr; // 真になったら、次の 1 回を送らない
};

// 小さいほうから数えて p% 目にあたる、実際に測れた値。samples は空でないこと
double percentile(std::vector<double> samples, double p);

// {baseUrl, iterations, thresholdMs, percentile, status, routes, summary}。測る口ごとに、step の
// 下へ単位 probe を足す。止められたら、そこまでの結果を返す
zod::Json measure_latency(const std::string& base_url, const RouteSelection& selection,
                          const LatencyOptions& options, const LatencyProbe& probe = {},
                          const Step& step = Step());

// 件数だけ: {passed, failed, skipped, error}
zod::Json latency_counts(const zod::Json& report);

struct LatencyCheckDependencies {
    std::function<Expected<zod::Json>(const std::string& repo_path)> entrypoints;
    std::function<Expected<std::vector<CatalogService>>(const std::string& repo_path)> services =
        read_repo_services;
    LatencyProbe probe;
};
// measure_latency の結果の先頭に service を足したもの。root には、
// spec/interface/test-operations.md の service.latency.measure の単位を足す
Expected<zod::Json> check_latency(const std::string& repo_path, const LatencyOptions& options,
                                  const LatencyCheckDependencies& dependencies,
                                  const Step& root = Step());

} // namespace augur::authoring
