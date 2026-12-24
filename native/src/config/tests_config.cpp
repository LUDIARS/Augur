// Domain: service-runtime
#include "config/tests_config.hpp"

#include "support/files.hpp"

namespace augur {

namespace {

using zod::Json;

const zod::Schema& schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const auto positive_integer = [](double fallback) {
            return default_(number()->int_()->positive(), fallback);
        };
        const auto non_negative = [](double fallback) {
            return default_(number()->min(0), fallback);
        };
        const auto priorities = std::vector<std::string>{"critical", "high", "medium", "low"};
        const auto runner = object({
                                       {"command", optional(array(string(), 1))},
                                       {"selectorFlag", optional(string())},
                                       {"reporter", optional(string())},
                                   })
                                ->passthrough();
        return SchemaPtr(
            object(
                {
                    {"version", default_(union_({literal(1), literal(2)}), 1)},
                    {"repository", string()->min(1)},
                    {"defaultBus", default_(string()->min(1), "local")},
                    {"buses", default_(record(bus_config_schema()), Json::object())},
                    {"runners", default_(record(runner), Json::object())},
                    {"quota",
                     default_(
                         object({
                             {"default",
                              default_(object({{"max", positive_integer(12)}}), Json::object())},
                             {"byPriority", default_(object({
                                                         {"critical", positive_integer(24)},
                                                         {"high", positive_integer(16)},
                                                         {"medium", positive_integer(10)},
                                                         {"low", positive_integer(6)},
                                                     }),
                                                     Json::object())},
                             {"domains",
                              default_(
                                  record(object({
                                                    {"max", optional(number()->int_()->positive())},
                                                    {"priority", optional(enum_(priorities))},
                                                })
                                             ->strict()),
                                  Json::object())},
                         }),
                         Json::object())},
                    {"retirement",
                     default_(object({
                                  {"probationAfterDays", non_negative(90)},
                                  {"probationAfterPasses", default_(number()->int_()->min(0), 30)},
                                  {"retireAfterDays", non_negative(180)},
                                  {"incidentHorizonDays", non_negative(365)},
                                  {"exemptKinds",
                                   default_(array(enum_({"regression", "assurance", "guardrail"})),
                                            Json::array({"guardrail"}))},
                                  {"exemptAlways", default_(boolean(), true)},
                              }),
                              Json::object())},
                    {"impact",
                     default_(object({{"callerDepth", default_(number()->int_()->min(0), 2)}}),
                              Json::object())},
                    {"layout",
                     default_(object({{"newTestPath", optional(string())}}), Json::object())},
                    {"timeoutMs", positive_integer(600000)},
                })
                ->strict());
    }();
    return *instance;
}

template <class T>
std::optional<T> maybe(const Json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end()) return std::nullopt;
    return it->get<T>();
}

} // namespace

zod::SchemaPtr bus_config_schema() {
    using namespace zod;
    const auto env = default_(array(string()), Json::array());
    return discriminated_union(
        "type",
        {
            {"local", object({{"type", literal("local")}, {"env", env}})->strict()},
            {"wrapper",
             object({{"type", literal("wrapper")}, {"command", array(string(), 1)}, {"env", env}})
                 ->strict()},
        });
}

Buses read_buses(const Json& value) {
    Buses out;
    for (const auto& [name, item] : value.items()) {
        BusConfig bus;
        bus.env = item.at("env").get<std::vector<std::string>>();
        if (item.at("type") == "wrapper") {
            bus.type = BusConfig::Type::wrapper;
            bus.command = item.at("command").get<std::vector<std::string>>();
        }
        out.set(name, std::move(bus));
    }
    return out;
}

Json bus_json(const BusConfig& bus) {
    if (bus.type == BusConfig::Type::local) return {{"type", "local"}, {"env", bus.env}};
    return {{"type", "wrapper"}, {"command", bus.command}, {"env", bus.env}};
}

double TestsConfig::Quota::for_domain(const std::string& domain) const {
    if (const auto entry = domains.find(domain); entry != domains.end()) {
        if (entry->second.max) return *entry->second.max;
        if (entry->second.priority) return by_priority.at(*entry->second.priority);
    }
    return fallback;
}

Expected<TestsConfig> load_tests_config(std::string_view repo_path) {
    const std::string path = resolve_path(resolve_path(repo_path), ".augur/tests.config.json");
    if (!file_exists(path)) return Unexpected(failed("test configuration not found: " + path));
    AUGUR_TRY(const Json raw, read_json(path));
    return parse_tests_config(raw);
}

Expected<TestsConfig> parse_tests_config(const Json& raw) {
    AUGUR_TRY(const Json value, parse_with(schema(), raw));

    TestsConfig out;
    out.version = value.at("version").get<int>();
    out.repository = value.at("repository").get<std::string>();
    out.default_bus = value.at("defaultBus").get<std::string>();
    out.buses = read_buses(value.at("buses"));
    for (const auto& [name, item] : value.at("runners").items())
        out.runners.set(name, {maybe<std::vector<std::string>>(item, "command"),
                               maybe<std::string>(item, "selectorFlag"), item});
    const Json& quota = value.at("quota");
    out.quota.fallback = quota.at("default").at("max").get<double>();
    for (const auto& [name, item] : quota.at("byPriority").items())
        out.quota.by_priority[name] = item.get<double>();
    for (const auto& [name, item] : quota.at("domains").items())
        out.quota.domains[name] = {maybe<double>(item, "max"),
                                   maybe<std::string>(item, "priority")};
    const Json& retirement = value.at("retirement");
    out.retirement = {retirement.at("probationAfterDays").get<double>(),
                      retirement.at("probationAfterPasses").get<double>(),
                      retirement.at("retireAfterDays").get<double>(),
                      retirement.at("incidentHorizonDays").get<double>(),
                      retirement.at("exemptKinds").get<std::vector<std::string>>(),
                      retirement.at("exemptAlways").get<bool>()};
    out.caller_depth = value.at("impact").at("callerDepth").get<int>();
    out.new_test_path = maybe<std::string>(value.at("layout"), "newTestPath");
    out.timeout_ms = value.at("timeoutMs").get<double>();
    return out;
}

} // namespace augur
