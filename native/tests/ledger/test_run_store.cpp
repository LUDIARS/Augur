// Domain: test-lifecycle
#include "ledger/run_store.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_parse.hpp"

#include "lapilli/test/check.hpp"

#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {
struct Store {
    augur::AugurConfig config;
    Store() {
        config.data_dir = augur::from_path(std::filesystem::temp_directory_path() /
                                           ("augur-runs-" + augur::run_id(augur::now())));
        config.max_runs_per_repository = 2;
    }
    ~Store() { std::filesystem::remove_all(augur::to_path(config.data_dir)); }
};

augur::RunRecord run(const std::string& id, augur::Millis age = augur::Millis(0)) {
    auto value =
        augur::js_parse(
            R"({"runId":"","repository":"a/b","repoPath":"/r","headSha":"h","branch":null,"bundle":{"kind":"all","selector":null,
		"testIds":["t-1"],"reason":{"t-1":"all"}},"bus":"local","startedAt":"","finishedAt":"","durationMs":1,"results":[],
		"summary":{"total":0,"passed":0,"failed":0,"skipped":0,"error":0},"status":"passed"})")
            .value();
    value["runId"] = id;
    value["startedAt"] = value["finishedAt"] = augur::to_iso(augur::now() - age);
    return value;
}
} // namespace

LAPILLI_TEST("新しい順に返し、上限を超えた古いものを消す") {
    const Store fixture;
    auto store = augur::RunStore::open(fixture.config).value();
    for (int i = 3; i >= 1; --i)
        LAPILLI_CHECK(
            static_cast<bool>(store.put(run("r-" + std::to_string(i), std::chrono::minutes(i)))));
    const auto runs = store.list().value();
    LAPILLI_CHECK_EQ(runs.size(), std::size_t{2});
    LAPILLI_CHECK_EQ(runs[0].at("runId").get<std::string>(), std::string("r-1"));
    LAPILLI_CHECK(!store.get("r-3").value().has_value());
}

LAPILLI_TEST("判定つきは 3 倍長く残る") {
    const Store fixture;
    auto store = augur::RunStore::open(fixture.config).value();
    auto judged = run("r-judged", std::chrono::hours(24 * 60));
    judged["verdict"] =
        augur::js_parse(R"({"decision":"accept","by":"x","at":"2026-01-01T00:00:00.000Z"})")
            .value();
    LAPILLI_CHECK(static_cast<bool>(store.put(judged)));
    LAPILLI_CHECK(static_cast<bool>(store.put(run("r-plain", std::chrono::hours(24 * 60)))));
    LAPILLI_CHECK(store.get("r-judged").value().has_value());
    LAPILLI_CHECK(!store.get("r-plain").value().has_value());
}

LAPILLI_TEST("新しい DB を同時に開いて書いても落ちない") {
    Store fixture;
    fixture.config.max_runs_per_repository = 200;
    std::vector<std::string> problems(8);
    std::vector<std::thread> threads;
    for (std::size_t i = 0; i < problems.size(); ++i)
        threads.emplace_back([&, i] {
            auto opened = augur::RunStore::open(fixture.config);
            if (!opened) {
                problems[i] = opened.error().message;
                return;
            }
            augur::RunStore store = std::move(opened).value();
            for (int n = 0; n < 5; ++n)
                if (const auto written =
                        store.put(run("r-" + std::to_string(i) + "-" + std::to_string(n)));
                    !written)
                    problems[i] = written.error().message;
        });
    for (std::thread& thread : threads) thread.join();
    for (const std::string& problem : problems) LAPILLI_CHECK_EQ(problem, std::string());
    LAPILLI_CHECK_EQ(augur::RunStore::open(fixture.config).value().list().value().size(),
                     std::size_t{40});
}
