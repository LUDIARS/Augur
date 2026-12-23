#include "ledger/run_store.hpp"

#include "model/records.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_parse.hpp"

#include "lapilli/sqlite.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <thread>

namespace augur {

using zod::Json;

namespace {

const std::string& text_of(const RunRecord& run, const char* key) {
    return run.at(key).get_ref<const std::string&>();
}

bool newer(const RunRecord& left, const RunRecord& right) {
    const int started = locale_compare(text_of(right, "startedAt"), text_of(left, "startedAt"));
    return started != 0 ? started < 0
                        : locale_compare(text_of(right, "runId"), text_of(left, "runId")) < 0;
}

// 人の判定・旗・evidence が付いた記録は 3 倍長く、別の枠で残す
bool is_protected(const RunRecord& run) {
    return run.contains("verdict") || run.contains("flag") || run.contains("evidence");
}

std::set<std::string> retained_ids(std::vector<RunRecord> runs, double retention_days,
                                   double max_runs, Millis at) {
    std::stable_sort(runs.begin(), runs.end(), newer);
    std::map<std::string, std::pair<double, double>> counts; // リポ → (普通, 保護つき)
    std::set<std::string> ids;
    for (const RunRecord& run : runs) {
        const bool kept_longer = is_protected(run);
        Millis finished{0};
        const double factor = kept_longer ? 3 : 1;
        const bool readable = parse_iso(text_of(run, "finishedAt"), finished);
        const double age_days =
            std::chrono::duration<double, std::milli>(at - finished).count() / 86'400'000.0;
        if (readable && age_days > retention_days * factor) continue;
        auto& [normal, longer] = counts[text_of(run, "repository")];
        double& count = kept_longer ? longer : normal;
        if (++count <= max_runs * factor) ids.insert(text_of(run, "runId"));
    }
    return ids;
}

Expected<RunRecord> read_run(const std::string& data) {
    std::string why;
    const auto value = js_parse(data, &why);
    if (!value) return Unexpected(failed(why));
    return parse_with(*run_record_schema(), *value);
}

// lapilli::sqlite は例外で失敗を伝える。ここで値に変える
template <class T, class Body>
Expected<T> guarded(Body body) {
    try {
        return body();
    } catch (const lapilli::sqlite::Error& error) {
        return Unexpected(failed(error.what()));
    }
}

} // namespace

struct RunStore::Impl {
    lapilli::sqlite::Database database;
    double retention_days, max_runs;
};

RunStore::RunStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
RunStore::RunStore(RunStore&&) noexcept = default;
RunStore& RunStore::operator=(RunStore&&) noexcept = default;
RunStore::~RunStore() = default;

Expected<RunStore> RunStore::open(const AugurConfig& config) {
    AUGUR_TRY([[maybe_unused]] const Done made, make_directories(config.data_dir));
    return guarded<RunStore>([&]() -> Expected<RunStore> {
        lapilli::sqlite::OpenOptions options;
        options.create = true;
        options.busy_timeout_ms = 30'000;
        auto impl = std::make_unique<Impl>(Impl{
            lapilli::sqlite::Database::open(resolve_path(config.data_dir, "runs.sqlite"), options),
            config.retention_days, config.max_runs_per_repository});
        // 新しい DB を WAL に切り替える瞬間は busy_timeout が効かず SQLITE_BUSY
        // が返るので、少し待ってやり直す (Node 版と同じ 50 回)
        for (int attempt = 1;; ++attempt) {
            try {
                impl->database.exec("PRAGMA journal_mode = WAL");
                break;
            } catch (const lapilli::sqlite::Error& error) {
                if (attempt >= 50 || error.code() != lapilli::sqlite::code::busy) throw;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
        // 空白も Node 版と同じ文にする (sqlite_master に文がそのまま残る)
        impl->database.exec(
            "CREATE TABLE IF NOT EXISTS runs (\n        run_id TEXT PRIMARY KEY,\n        "
            "repository TEXT NOT NULL,\n"
            "        started_at TEXT NOT NULL,\n        data TEXT NOT NULL\n      )");
        impl->database.exec(
            "CREATE INDEX IF NOT EXISTS runs_repository_started ON runs(repository, started_at "
            "DESC)");
        return RunStore(std::move(impl));
    });
}

Expected<Done> RunStore::put(const RunRecord& run) {
    AUGUR_TRY(const RunRecord parsed, parse_with(*run_record_schema(), run));
    const auto written = guarded<Done>([&]() -> Expected<Done> {
        impl_->database
            .prepare(
                "INSERT INTO runs(run_id, repository, started_at, data) VALUES (?, ?, ?, ?) ON "
                "CONFLICT(run_id) DO UPDATE SET "
                "repository = excluded.repository, started_at = excluded.started_at, data = "
                "excluded.data")
            .bind_all(text_of(parsed, "runId"), text_of(parsed, "repository"),
                      text_of(parsed, "startedAt"), lapilli::json::stringify(parsed))
            .run();
        return Done{};
    });
    if (!written) return written;
    AUGUR_TRY(std::vector<RunRecord> runs, list());
    const std::set<std::string> kept =
        retained_ids(runs, impl_->retention_days, impl_->max_runs, now());
    return guarded<Done>([&]() -> Expected<Done> {
        for (const RunRecord& item : runs)
            if (!kept.contains(text_of(item, "runId")))
                impl_->database.prepare("DELETE FROM runs WHERE run_id = ?")
                    .bind_all(text_of(item, "runId"))
                    .run();
        return Done{};
    });
}

Expected<std::optional<RunRecord>> RunStore::get(const std::string& run_id) const {
    AUGUR_TRY(const auto data,
              (guarded<std::optional<std::string>>([&]() -> Expected<std::optional<std::string>> {
                  auto statement =
                      impl_->database.prepare("SELECT data FROM runs WHERE run_id = ?");
                  statement.bind_all(run_id);
                  if (!statement.step()) return std::optional<std::string>();
                  return std::optional<std::string>(statement.column_text(0));
              })));
    if (!data) return std::optional<RunRecord>();
    AUGUR_TRY(RunRecord run, read_run(*data));
    return std::optional<RunRecord>(std::move(run));
}

Expected<std::vector<RunRecord>> RunStore::list(const RunQuery& query) const {
    Millis since{0};
    if (query.since && !parse_iso(*query.since, since))
        return Unexpected(failed("since must be an ISO timestamp"));
    AUGUR_TRY(const auto rows,
              (guarded<std::vector<std::string>>([&]() -> Expected<std::vector<std::string>> {
                  std::vector<std::string> out;
                  auto statement = impl_->database.prepare("SELECT data FROM runs");
                  while (statement.step()) out.push_back(statement.column_text(0));
                  return out;
              })));
    std::vector<RunRecord> runs;
    for (const std::string& data : rows) {
        AUGUR_TRY(RunRecord run, read_run(data));
        Millis started{0};
        if (query.repository && text_of(run, "repository") != *query.repository) continue;
        if (query.head_sha && text_of(run, "headSha") != *query.head_sha) continue;
        if (query.bundle_kind && run.at("bundle").at("kind") != *query.bundle_kind) continue;
        if (query.status && text_of(run, "status") != *query.status) continue;
        if (query.since && !(parse_iso(text_of(run, "startedAt"), started) && started >= since))
            continue;
        runs.push_back(std::move(run));
    }
    std::stable_sort(runs.begin(), runs.end(), newer);
    return runs;
}

} // namespace augur
