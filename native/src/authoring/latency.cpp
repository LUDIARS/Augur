// Domain: test-lifecycle
#include "authoring/latency.hpp"

#include "authoring/patterns.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"

#include "lapilli/js_math.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace augur::authoring {

namespace {

double steady_ms() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

double tenth(double value) { return lapilli::js_math::js_round(value * 10) / 10; }

Json route_json(const HttpRoute& route) {
    return {{"method", route.method.value_or("?")},
            {"path", route.path.value_or("(" + route.symbol + ")")},
            {"symbol", route.symbol},
            {"file", route.file}};
}

// 項目の順も Node 版と同じにする (--json はこのまま書く)
Json probe_route(const std::string& base_url, const HttpRoute& route, const LatencyOptions& options,
                 const LatencyProbe& probe) {
    const auto now_ms = probe.now_ms ? probe.now_ms : std::function<double()>(steady_ms);
    // setTimeout は 1ms 未満と 2^31 以上を 1ms にする
    const double timeout = options.request_timeout_ms > 2147483647 ? 1 : options.request_timeout_ms;
    Json out = route_json(route);
    std::vector<double> samples;
    const auto stop = [&](const char* status, std::string reason) {
        out["status"] = status;
        out["reason"] = std::move(reason);
        out["samples"] = samples.size();
        return out;
    };
    for (double index = 0; index < options.iterations; ++index) {
        if (probe.stop != nullptr && *probe.stop) return stop("error", "stopped");
        const double started = now_ms();
        const HttpAnswer answer =
            probe.get(base_url + *route.path,
                      std::chrono::milliseconds(static_cast<long long>(timeout)), false);
        if (answer.error || !answer.status)
            return stop("error", "GET " + *route.path + " failed: " + answer.error.value_or(""));
        const double elapsed = now_ms() - started;
        const int status = *answer.status;
        if (status == 401 || status == 403)
            return stop("skipped", "requires authentication (HTTP " + std::to_string(status) + ")");
        if (status >= 500)
            return stop("error", "GET " + *route.path + " returned HTTP " + std::to_string(status));
        samples.push_back(elapsed);
    }
    const double p95 = percentile(samples, 95);
    const bool over = p95 > options.threshold_ms;
    out["status"] = over ? "failed" : "passed";
    out["samples"] = samples.size();
    out["p95Ms"] = tenth(p95);
    out["maxMs"] = tenth(*std::max_element(samples.begin(), samples.end()));
    if (over)
        out["reason"] = "p95 " + number_text(tenth(p95)) + "ms exceeds " +
                        number_text(options.threshold_ms) + "ms";
    return out;
}

// 知らせる形。時間は整数のマイクロ秒
Json probe_result(const Json& measured) {
    const auto micros = [&](const char* key) {
        return measured.contains(key)
                   ? Json(lapilli::js_math::js_round(measured.at(key).get<double>() * 1000))
                   : Json();
    };
    return {{"path", measured.at("path")},
            {"status", measured.at("status")},
            {"samples", measured.at("samples")},
            {"p95Us", micros("p95Ms")},
            {"maxUs", micros("maxMs")},
            {"reason", measured.contains("reason") ? measured.at("reason") : Json()}};
}

Expected<CatalogService> pick_service(const std::vector<CatalogService>& services,
                                      const std::optional<std::string>& code) {
    const std::string file(catalog_file);
    if (code) {
        for (const CatalogService& service : services)
            if (service.code == *code) return service;
        return Unexpected(failed(file + " declares no service \"" + *code + "\"", 1));
    }
    std::vector<CatalogService> with_port;
    std::vector<std::string> names;
    for (const CatalogService& service : services)
        if (service.port) {
            with_port.push_back(service);
            names.push_back(service.code);
        }
    if (with_port.empty())
        return Unexpected(failed(file + " declares no service with a port; this repository has no "
                                        "Web/API surface to measure",
                                 1));
    if (with_port.size() > 1)
        return Unexpected(failed(file + " declares several services with ports (" +
                                     lapilli::text::js_join(names, ", ") +
                                     "); choose one with --service",
                                 1));
    return with_port[0];
}

} // namespace

double percentile(std::vector<double> samples, double p) {
    std::sort(samples.begin(), samples.end());
    const double rank = std::ceil(p / 100 * static_cast<double>(samples.size()));
    return samples[static_cast<std::size_t>(std::max(0.0, rank - 1))];
}

Json measure_latency(const std::string& base_url, const RouteSelection& selection,
                     const LatencyOptions& options, const LatencyProbe& probe, const Step& step) {
    std::string base = base_url;
    while (base.ends_with('/')) base.pop_back();
    std::vector<Json> routes;
    for (const auto& [route, reason] : selection.skipped) {
        Json item = route_json(route);
        item["status"] = "skipped";
        item["samples"] = 0;
        item["reason"] = reason;
        routes.push_back(std::move(item));
    }
    for (const HttpRoute& route : selection.probes) {
        // 同じ道は 1 度しか選ばれていない
        const std::string key = sha256_hex("GET " + *route.path).substr(0, 24);
        Step one = step.plan({.name = "probe", .key = key, .required = false});
        if (!one.start()) break;
        Json measured = probe_route(base, route, options, probe);
        if (step.stop_requested())
            one.fail(stopped_error());
        else
            one.done(probe_result(measured));
        routes.push_back(std::move(measured));
    }
    std::stable_sort(routes.begin(), routes.end(), [](const Json& left, const Json& right) {
        for (const char* key : {"path", "method", "symbol"})
            if (const int order = locale_compare(text_of(left, key), text_of(right, key));
                order != 0)
                return order < 0;
        return false;
    });
    const auto count = [&](const char* status) {
        return std::count_if(routes.begin(), routes.end(),
                             [&](const Json& route) { return route.at("status") == status; });
    };
    const auto passed = count("passed"), over = count("failed"), broken = count("error");
    return {{"baseUrl", base},
            {"iterations", options.iterations},
            {"thresholdMs", options.threshold_ms},
            {"percentile", 95},
            {"status", over > 0             ? "failed"
                       : broken > 0         ? "error"
                       : passed + over == 0 ? "empty"
                                            : "passed"},
            {"routes", routes},
            {"summary",
             {{"measured", passed + over},
              {"passed", passed},
              {"failed", over},
              {"skipped", count("skipped")},
              {"error", broken}}}};
}

Expected<Json> check_latency(const std::string& repo_path, const LatencyOptions& options,
                             const LatencyCheckDependencies& dependencies, const Step& root) {
    const std::string repo = resolve_path(repo_path);
    Step choosing = root.begin({.name = "routes"});
    Step probing = root.plan({.name = "probes", .after = choosing.unit()});
    Step judging = root.plan({.name = "verdict", .after = probing.unit()});
    AUGUR_TRY(const std::vector<CatalogService> services,
              choosing.guard(because(dependencies.services(repo), "catalog-invalid")));
    AUGUR_TRY(
        const CatalogService service,
        choosing.guard(because(pick_service(services, options.service), "service-not-found")));
    const auto base_url = base_url_for(service);
    if (!base_url)
        return choosing.guard(Expected<Json>(
            Unexpected(because(failed(base_url.error().message, 1), "service-not-found"))));
    Step asking = choosing.begin({.name = "entrypoints"});
    const auto graph = asking.guard(because(dependencies.entrypoints(repo), "anatomia-bad-output"));
    if (!graph) return choosing.guard(Expected<Json>(Unexpected(graph.error())));
    asking.done({{"entries", graph->at("entries").size()}});
    const RouteSelection selection =
        select_probes(http_routes_from(*graph, repo_source_reader(repo)));
    constexpr std::size_t most = 100;
    if (root.stop() != nullptr && selection.probes.size() > most)
        return choosing.guard(Expected<Json>(
            Unexpected(because(failed(std::to_string(selection.probes.size()) +
                                      " routes to measure; at most " + std::to_string(most)),
                               "unit-limit"))));
    choosing.done({{"probes", selection.probes.size()}, {"skipped", selection.skipped.size()}});

    if (!probing.start()) return Unexpected(probing.not_started());
    Json out{{"service", service.code}};
    const Json report = measure_latency(*base_url, selection, options, dependencies.probe, probing);
    if (probing.stop_requested()) {
        probing.fail(stopped_error());
        return Unexpected(stopped_error());
    }
    probing.done({{"measured", report.at("summary").at("measured")}});
    for (const auto& [key, value] : report.items()) out[key] = value;
    if (judging.start()) judging.done(latency_counts(out));
    return out;
}

Json latency_counts(const Json& report) {
    const Json& summary = report.at("summary");
    Json out = Json::object();
    for (const char* key : {"passed", "failed", "skipped", "error"}) out[key] = summary.at(key);
    return out;
}

} // namespace augur::authoring
