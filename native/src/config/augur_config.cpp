// Domain: service-runtime
#include "config/augur_config.hpp"

#include "support/files.hpp"

#include "lapilli/process.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>

namespace augur {

namespace {

using zod::Json;

const std::vector<std::string> log_levels{"fatal", "error", "warn", "info", "debug", "trace"};

const zod::Schema& schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        return SchemaPtr(
            object({
                       {"port", number()->int_()->positive()},
                       {"logLevel", enum_(log_levels)},
                       {"buses", default_(record(bus_config_schema()),
                                          Json::parse(R"({"local":{"type":"local","env":[]}})"))},
                       {"repositories", default_(record(string()), Json::object())},
                       {"runCache", default_(object({
                                                 {"retentionDays", default_(number()->min(0), 30)},
                                                 {"maxRunsPerRepository",
                                                  default_(number()->int_()->positive(), 200)},
                                             }),
                                             Json::object())},
                       {"dataDir", optional(string()->min(1))},
                       {"authoring",
                        default_(object({{"model", optional(string()->min(1))}}), Json::object())},
                   })
                ->strict());
    }();
    return *instance;
}

// リポジトリの外に置く対象リポの一覧。Augur のリポに対象の名前を書かずに済ませるためのもの
Expected<Done> add_local_repositories(AugurConfig& config) {
    const std::string configured = environment("AUGUR_REPOSITORIES_FILE");
    const std::string path =
        resolve_path(config.data_dir, configured.empty() ? "repositories.json" : configured);
    if (!file_exists(path)) return Done{};
    auto raw = read_json(path);
    if (!raw)
        return Unexpected(
            failed("local repositories file is not valid JSON: " + raw.error().message));
    const auto parsed = zod::safe_parse(*zod::record(zod::string()->min(1)), &raw.value());
    if (!parsed.success())
        return Unexpected(failed("local repositories file must map \"owner/name\" to a path"));
    std::string duplicates;
    for (const auto& [name, value] : parsed.data->items())
        if (config.repositories.has(name)) duplicates += (duplicates.empty() ? "" : ", ") + name;
    if (!duplicates.empty())
        return Unexpected(failed(
            "repositories defined in both augur.config.json and the local file: " + duplicates));
    const std::string base = resolve_path(path, "..");
    for (const auto& [name, value] : parsed.data->items())
        config.repositories.set(name, resolve_path(base, value.get<std::string>()));
    return Done{};
}

// Number(raw): 前後の空白を許す 10 進の整数だけを見る (16 進などの書き方は設定では使わない)
Expected<int> port_from_environment(int fallback) {
    const std::string raw = environment("AUGUR_PORT");
    if (raw.empty()) return fallback;
    const std::string digits = lapilli::text::js_trim(raw);
    const bool numeric =
        !digits.empty() && digits.size() < 8 &&
        std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
    int port = 0;
    if (numeric) std::from_chars(digits.data(), digits.data() + digits.size(), port);
    if (port <= 0 || port > 65535)
        return Unexpected(failed("AUGUR_PORT must be a valid port number, got \"" + raw + "\""));
    return port;
}

} // namespace

std::string environment(const char* name) {
    return lapilli::process::env_get(lapilli::process::current_environment(), name).value_or("");
}

Expected<std::string> find_home(const std::string& executable) {
    if (const std::string given = environment("AUGUR_HOME"); !given.empty())
        return resolve_path(given);
    std::error_code error;
    std::filesystem::path directory =
        std::filesystem::weakly_canonical(to_path(executable), error).parent_path();
    for (; !directory.empty(); directory = directory.parent_path()) {
        if (std::filesystem::exists(directory / "augur.config.json", error))
            return from_path(directory);
        if (directory == directory.root_path()) break;
    }
    return Unexpected(failed("cannot find the Augur folder; set AUGUR_HOME"));
}

Expected<AugurConfig> load_config(const std::string& home) {
    AUGUR_TRY(const Json raw, read_json(resolve_path(home, "augur.config.json")));
    AUGUR_TRY(const Json value, parse_with(schema(), raw));
    AugurConfig out;
    out.home = home;
    std::string data_dir = environment("AUGUR_DATA_DIR");
    if (data_dir.empty()) data_dir = value.value("dataDir", ".augur-data");
    out.data_dir = resolve_path(home, data_dir);
    AUGUR_TRY(out.port, port_from_environment(value.at("port").get<int>()));
    out.log_level = value.at("logLevel").get<std::string>();
    if (const std::string level = environment("AUGUR_LOG_LEVEL"); !level.empty()) {
        if (std::find(log_levels.begin(), log_levels.end(), level) == log_levels.end())
            return Unexpected(failed("AUGUR_LOG_LEVEL must be one of " +
                                     lapilli::text::js_join(log_levels, "/") + ", got \"" + level +
                                     "\""));
        out.log_level = level;
    }
    out.buses = read_buses(value.at("buses"));
    for (const auto& [name, path] : value.at("repositories").items())
        out.repositories.set(name, resolve_path(home, path.get<std::string>()));
    AUGUR_TRY([[maybe_unused]] const Done added, add_local_repositories(out));
    out.retention_days = value.at("runCache").at("retentionDays").get<double>();
    out.max_runs_per_repository = value.at("runCache").at("maxRunsPerRepository").get<double>();
    if (const Json& authoring = value.at("authoring"); authoring.contains("model"))
        out.authoring_model = authoring.at("model").get<std::string>();
    return out;
}

Expected<BusConfig> resolve_bus(const AugurConfig& config, const std::string& name,
                                const Buses& repository_buses) {
    if (const BusConfig* bus = repository_buses.get(name)) return *bus;
    if (const BusConfig* bus = config.buses.get(name)) return *bus;
    return Unexpected(failed("unknown bus: " + name));
}

} // namespace augur
