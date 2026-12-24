// Domain: test-lifecycle
// 応答時間の測定と、その材料 (test/unit/latency/*、test/cli/tests-latency.test.ts)
#include "authoring/elegantia.hpp"
#include "authoring/guardrails.hpp"
#include "authoring/latency.hpp"
#include "fixtures.hpp"

#include "lapilli/test/check.hpp"

#include <map>

using namespace augur;
using namespace augur::authoring;
using fixtures::column;
using fixtures::json;
using Strings = std::vector<std::string>;

namespace {

const std::string fragment = R"(# comment
services:
  - code: foo
    name: Foo # trailing comment
    port: 4210
    health:
      type: http
      port: 9999
  - code: "bar"
    command: node worker.js
)";

HttpRoute probe_of(const std::string& path) {
    return {"a-" + path, "handler", "src/server.ts", 1, "GET", path};
}

// path ごとに決まった時間と状態で答える。時計は答えるたびに進む
struct Scripted {
    std::map<std::string, double> latency;
    std::map<std::string, int> status;
    double clock = 0;
    int calls = 0;

    LatencyProbe probe() {
        return {[this](const std::string& url, std::chrono::milliseconds, bool) {
                    const std::string path = url.substr(url.find('/', 8));
                    ++calls;
                    clock += latency.contains(path) ? latency.at(path) : 1;
                    return HttpAnswer{status.contains(path) ? status.at(path) : 200, "",
                                      std::nullopt};
                },
                [this] { return clock; }};
    }
};
Json measure(Scripted& script, const Strings& paths, LatencyOptions options = {}) {
    RouteSelection selection;
    for (const std::string& path : paths) selection.probes.push_back(probe_of(path));
    return measure_latency("http://127.0.0.1:4000/", selection, options, script.probe());
}

HttpGet respond(HttpAnswer answer) {
    return [answer](const std::string&, std::chrono::milliseconds, bool) { return answer; };
}

} // namespace

LAPILLI_TEST("一覧からは、サービスの直下の code と port だけを読む") {
    LAPILLI_CHECK(parse_catalog(fragment) ==
                  (std::vector<CatalogService>{{"foo", 4210}, {"bar", std::nullopt}}));
    LAPILLI_CHECK(parse_catalog("services:\n  - code: a\n    port: 70000\n").at(0).port ==
                  std::nullopt);
    LAPILLI_CHECK(parse_catalog("other:\n  - code: a\n").empty());
}

LAPILLI_TEST("サービスの場所は、1 か所だけで宣言されているときに決まる") {
    const fixtures::Repo repo;
    repo.write("Elegantia/excubitor.catalog.yaml", "services:\n  - code: elegantia\n    port: 1\n");
    repo.write("Foo/excubitor.catalog.yaml", fragment);
    LAPILLI_CHECK_EQ(resolve_service_base_url("elegantia", repo.path).value(),
                     std::string("http://127.0.0.1:1"));
    const auto why = [&](const char* code) {
        return resolve_service_base_url(code, repo.path).error().message;
    };
    LAPILLI_CHECK(why("bar").ends_with("declares no port"));
    LAPILLI_CHECK(why("none").ends_with("declares service code \"none\""));
    repo.write("Copy/excubitor.catalog.yaml", fragment);
    LAPILLI_CHECK(why("foo").find("declared by 2 fragments") != std::string::npos);
}

LAPILLI_TEST("予算: 既定が先頭で、同じ予算は 1 つにまとまる") {
    const Json same = json(R"({"metric":"api_latency","threshold":1000,"unit":"ms","percentile":95,
        "scope":"*"})");
    const auto groups = merge_latency_budgets(
        {"ok",
         std::nullopt,
         "http://x",
         {Json{{"id", "AP02"}, {"augur", same}}, Json{{"id", "AP01"}, {"augur", same}},
          json(R"({"id":"AP03","augur":null})"),
          json(R"({"id":"G","augur":{"metric":"api_latency","threshold":300,"unit":"ms"}})")}});
    LAPILLI_CHECK_EQ(groups.size(), std::size_t{2});
    LAPILLI_CHECK(groups[0].is_default);
    LAPILLI_CHECK_EQ(groups[0].elegantia_refs, (Strings{"AP01", "AP02"}));
    LAPILLI_CHECK_EQ(groups[1].key, std::string("api_latency:any:<=300ms:*"));
    LAPILLI_CHECK_EQ(merge_latency_budgets({"unreachable", "x", std::nullopt, {}}).size(),
                     std::size_t{1});
}

LAPILLI_TEST("Elegantia が答えない理由を、そのまま返す") {
    const Expected<std::string> base = std::string("http://127.0.0.1:1/");
    const auto ask = [&](HttpAnswer answer) { return fetch_antipatterns(base, respond(answer)); };
    const auto ok = ask({200, R"({"items":[{"id":"AP02"},{"id":"AP01","augur":null}]})", {}});
    LAPILLI_CHECK_EQ(ok.status, std::string("ok"));
    LAPILLI_CHECK(ok.items.at(0).at("id") == "AP01");
    LAPILLI_CHECK_EQ(ask({std::nullopt, "", "fetch failed"}).detail.value(),
                     std::string("GET http://127.0.0.1:1/api/antipatterns failed: fetch failed"));
    LAPILLI_CHECK(ask({503, "", {}}).detail.value().ends_with("returned HTTP 503"));
    LAPILLI_CHECK_EQ(ask({200, "<html>", {}}).status, std::string("invalid"));
    LAPILLI_CHECK_EQ(ask({200, R"({"items":[{"title":"no id"}]})", {}}).status,
                     std::string("invalid"));
    LAPILLI_CHECK_EQ(fetch_antipatterns(Unexpected(failed("no fragment"))).status,
                     std::string("unresolved"));
}

LAPILLI_TEST("p95 は実際に測れた値 (nearest rank)") {
    std::vector<double> samples;
    for (int i = 20; i >= 1; --i) samples.push_back(i);
    LAPILLI_CHECK_EQ(percentile(samples, 95), 19.0);
    LAPILLI_CHECK_EQ(percentile({5}, 95), 5.0);
    LAPILLI_CHECK_EQ(percentile({3, 1, 2}, 50), 2.0);
}

LAPILLI_TEST("予算と同じなら合格、超えたら不合格") {
    Scripted script{{{"/fast", 1000}, {"/slow", 1000.06}}, {}};
    const Json report = measure(script, {"/slow", "/fast"});
    LAPILLI_CHECK_EQ(script.calls, 40);
    LAPILLI_CHECK_EQ(column(report.at("routes"), "path"), (Strings{"/fast", "/slow"}));
    LAPILLI_CHECK_EQ(column(report.at("routes"), "status"), (Strings{"passed", "failed"}));
    LAPILLI_CHECK(report.at("routes").at(1).at("reason") == "p95 1000.1ms exceeds 1000ms");
    LAPILLI_CHECK(report.at("status") == "failed");
}

LAPILLI_TEST("認証の要る経路は 1 回で飛ばし、500 と通信の失敗は誤りにする") {
    Scripted script{{}, {{"/admin", 401}, {"/boom", 503}}};
    const Json report = measure(script, {"/admin", "/boom"});
    LAPILLI_CHECK_EQ(script.calls, 2);
    LAPILLI_CHECK(report.at("routes").at(0).at("reason") == "requires authentication (HTTP 401)");
    LAPILLI_CHECK(report.at("status") == "error");
    RouteSelection selection;
    selection.probes = {probe_of("/x")};
    const Json offline =
        measure_latency("http://x", selection, {},
                        {respond({std::nullopt, "", "fetch failed"}), [] { return 0.0; }});
    LAPILLI_CHECK(offline.at("routes").at(0).at("reason") == "GET /x failed: fetch failed");
}

LAPILLI_TEST("経路は、理由の文、登録のコード、Next のファイル名から読む") {
    const auto entry = [](const char* name, const char* path, double line,
                          const Strings& reasons = {}) {
        Json out{{"classes", {"http-route"}},
                 {"symbol", {{"anchor", name}, {"name", name}, {"path", path}, {"line", line}}}};
        if (!reasons.empty()) out["reasons"] = reasons;
        return out;
    };
    const Json graph{{"entries",
                      {entry("list", "src/a.ts", 3, {"by hand", "GET /v1/items → list()"}),
                       entry("root", "src/a.ts", 4, {"GET  → root()"}),
                       entry("health", "src/r.ts", 1), entry("item", "src/r.ts", 3),
                       entry("orphan", "src/z.ts", 9), entry("GET", "app/(shop)/api/x/route.ts", 1),
                       entry("handler", "pages/api/status/index.ts", 1)}}};
    const auto routes =
        http_routes_from(graph, [](const std::string& file) -> std::optional<std::string> {
            if (file != "src/r.ts") return std::nullopt;
            return "xapp.get('/no', health); app.get('/v1/health', health);\n"
                   "router .get( `/v1/items/:id` ,item )";
        });
    Strings seen;
    for (const HttpRoute& route : routes)
        seen.push_back(route.symbol + " " + route.method.value_or("-") + " " +
                       route.path.value_or("-"));
    LAPILLI_CHECK_EQ(seen, (Strings{"GET GET /api/x", "handler ALL /api/status",
                                    "list GET /v1/items", "root GET ", "health GET /v1/health",
                                    "item GET /v1/items/:id", "orphan - -"}));
    const RouteSelection selection = select_probes(routes);
    LAPILLI_CHECK_EQ(selection.probes.size(), std::size_t{4});
    LAPILLI_CHECK_EQ(selection.skipped.at(1).second,
                     std::string("path /v1/items/:id takes arguments"));
    LAPILLI_CHECK_EQ(
        selection.skipped.at(2).second,
        std::string("route method/path could not be recovered for orphan (src/z.ts:9)"));
}

LAPILLI_TEST("サービスが 1 つに決まらなければ断る") {
    const auto refuse = [](std::vector<CatalogService> services, LatencyOptions options = {}) {
        LatencyCheckDependencies dependencies;
        dependencies.services = [services](const std::string&) {
            return Expected<std::vector<CatalogService>>(services);
        };
        return check_latency("/repo", options, dependencies).error();
    };
    LAPILLI_CHECK(refuse({}).message.find("declares no service with a port") != std::string::npos);
    LAPILLI_CHECK(refuse({{"a", 1}, {"b", 2}}).message.find("(a, b)") != std::string::npos);
    LatencyOptions named;
    named.service = "z";
    LAPILLI_CHECK(refuse({{"a", 1}}, named).message.ends_with("declares no service \"z\""));
    LAPILLI_CHECK_EQ(refuse({}).exit_code, 1);
}
