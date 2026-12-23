#pragma once
//<リポ>/.augur/tests.config.json (spec/data/test-registry.md)。
#include "support/error.hpp"

#include "lapilli/ordered.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace augur {

struct BusConfig {
    enum class Type { local, wrapper } type = Type::local;
    std::vector<std::string> command; // wrapper だけ
    std::vector<std::string> env;
};
using Buses = lapilli::OrderedMap<std::string, BusConfig>;

struct RunnerConfig {
    std::optional<std::vector<std::string>> command;
    std::optional<std::string> selector_flag;
};

struct TestsConfig {
    std::string repository;
    std::string default_bus;
    Buses buses;
    lapilli::OrderedMap<std::string, RunnerConfig> runners; // 設定に書いた順
    struct Quota {
        struct Domain {
            std::optional<double> max;
            std::optional<std::string> priority;
        };
        double fallback = 12;
        std::map<std::string, double> by_priority;
        std::map<std::string, Domain> domains;
        [[nodiscard]] double for_domain(const std::string& domain) const;
    } quota;
    struct Retirement {
        double probation_after_days = 90;
        double probation_after_passes = 30;
        double retire_after_days = 180;
        double incident_horizon_days = 365;
        std::vector<std::string> exempt_kinds;
        bool exempt_always = true;
    } retirement;
    int caller_depth = 2;
    std::optional<std::string> new_test_path;
    double timeout_ms = 600000;
};

zod::SchemaPtr bus_config_schema();
Buses read_buses(const zod::Json& value); // schema を通ったもの
Expected<TestsConfig> load_tests_config(std::string_view repo_path);

} // namespace augur
