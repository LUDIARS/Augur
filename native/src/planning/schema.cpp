// Domain: test-planning-engine
#include "planning/schema.hpp"

#include <set>
#include <vector>

namespace augur::planning {

using zod::Json;

namespace {

const std::vector<std::string>& kinds() {
    static const std::vector<std::string> values{"new_feature", "bug_fix",     "regression",
                                                 "refactor",    "performance", "stability",
                                                 "security",    "unknown"};
    return values;
}
const std::vector<std::string>& domains() {
    static const std::vector<std::string> values{"web", "game", "service", "other"};
    return values;
}
const std::vector<std::string>& qualities() {
    static const std::vector<std::string> values{
        // どの製品にも (EG-C01 から EG-C12)
        "responsiveness", "smoothness", "feedback", "stability_feel", "consistency",
        "startup_readiness", "progress_transparency", "recoverability", "continuity",
        "effortlessness", "accessibility", "resource_frugality",
        // ウェブ (EG-W01 から EG-W04)
        "freshness", "seamless_navigation", "cross_browser_consistency", "shareability",
        // ゲーム (EG-G01 から EG-G12)
        "control_latency", "frame_pacing", "netplay_responsiveness", "sync_integrity",
        "disruption_tolerance", "matchmaking_flow", "load_seamlessness", "audio_visual_sync",
        "fairness_feel", "progression_integrity", "visual_fidelity", "content_rating_compliance",
        "custom"};
    return values;
}

zod::SchemaPtr priority() { return zod::enum_({"critical", "high", "medium", "low"}); }

zod::SchemaPtr experience_goal() {
    using namespace zod;
    const auto target = object({{"metric", string()},
                                {"threshold", number()},
                                {"unit", string()},
                                {"percentile", optional(number())},
                                {"scope", optional(string())}});
    const auto exemption = object({{"scope", string()},
                                   {"reason", string()},
                                   {"relaxedTarget", optional(target)},
                                   {"proposedBy", optional(enum_({"caller", "llm"}))}});
    return object({{"quality", enum_(qualities())},
                   {"description", optional(string())},
                   {"targets", optional(array(target))},
                   {"exemptions", optional(array(exemption))}});
}

zod::SchemaPtr focused_testing() {
    using namespace zod;
    const auto risk = enum_({"boundary", "memory_safety", "authorization", "state_transition",
                             "concurrency", "contract"});
    const auto name = string()->min(1);
    const auto variable = object({{"name", name},
                                  {"kind", enum_({"parameter", "field"})},
                                  {"priority", priority()},
                                  {"type", optional(name)}});
    const auto target = object({{"symbol", name},
                                {"file", name},
                                {"line", number()->int_()->min(0)},
                                {"variables", array(variable)}});
    const auto domain = object({{"domain", name},
                                {"priority", priority()},
                                {"risks", array(risk, 1)},
                                {"inferredRisks", optional(array(risk, 1))},
                                {"rationale", optional(name)},
                                {"targets", array(target, 1)}});
    return super_refine(object({{"source", literal("anatomia")}, {"domains", array(domain, 1)}}),
                        [](const Json& value, Context& ctx) {
                            std::set<std::string> seen;
                            ctx.push("domains");
                            const Json& list = value.at("domains");
                            for (std::size_t index = 0; index < list.size(); ++index) {
                                const std::string key = list[index].at("domain").get<std::string>();
                                if (seen.insert(key).second) continue;
                                ctx.push(index);
                                ctx.push("domain");
                                ctx.add_located("duplicate focused domain \"" + key + "\"");
                                ctx.pop();
                                ctx.pop();
                            }
                            ctx.pop();
                        });
}

// Anatomia の「変更が入る領域」。project.domain (web・game…) とは別のもの
zod::SchemaPtr anatomia_domains() {
    using namespace zod;
    const auto name = string()->min(1);
    const auto domain =
        object({{"name", name},
                {"layer", enum_({"program", "business"})},
                {"files", optional(array(name))},
                {"membership", object({{"src", boolean()}, {"tests", boolean()}})}});
    return super_refine(array(domain, 1), [](const Json& value, Context& ctx) {
        std::set<std::string> seen;
        for (std::size_t index = 0; index < value.size(); ++index) {
            const std::string domain_name = value[index].at("name").get<std::string>(),
                              layer = value[index].at("layer").get<std::string>();
            if (seen.insert(layer + ":" + domain_name).second) continue;
            ctx.push(index);
            ctx.push("name");
            ctx.add_located("duplicate Anatomia domain \"" + domain_name + "\" in layer " + layer);
            ctx.pop();
            ctx.pop();
        }
    });
}

} // namespace

std::span<const std::string> objective_kinds() { return kinds(); }
std::span<const std::string> project_domains() { return domains(); }
std::span<const std::string> experience_qualities() { return qualities(); }

const zod::Schema& plan_request_schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const auto text = optional(string());
        const auto texts = optional(array(string()));
        // 省けない文字列の検査の文は、項目ごとに決めたもの
        const auto description =
            string()->regex([](const std::string& value) { return !value.empty(); },
                            "objective.description is required");
        const auto signal = object({{"type", enum_({"web_response", "api_latency", "memory", "cpu",
                                                    "media_analysis", "custom"})},
                                    {"name", string()},
                                    {"value", number()},
                                    {"unit", string()},
                                    {"percentile", optional(number())},
                                    {"scope", text},
                                    {"source", text}});
        const auto constraint =
            object({{"type", enum_({"runner", "framework", "scope", "time", "policy", "custom"})},
                    {"value", string()}});
        return SchemaPtr(object({
            {"objective", object({{"kind", enum_(kinds())},
                                  {"description", description},
                                  {"desiredOutcome", text}})},
            {"project", optional(object({{"name", text},
                                         {"domain", optional(enum_(domains()))},
                                         {"language", text},
                                         {"frameworks", texts},
                                         {"testRunners", texts},
                                         {"packageManager", text}}))},
            {"change", optional(object({{"diff", text}, {"changedFiles", texts}}))},
            {"failure", optional(object({{"command", text},
                                         {"exitCode", optional(number()->int_())},
                                         {"stdout", text},
                                         {"stderr", text},
                                         {"stackTrace", text}}))},
            {"coverage", optional(object({{"format", enum_({"lcov", "json", "text", "unknown"})},
                                          {"content", string()}}))},
            {"runtimeSignals", optional(array(signal))},
            {"experienceGoals", optional(array(experience_goal()))},
            {"constraints", optional(array(constraint))},
            {"focusedTesting", optional(focused_testing())},
            {"anatomiaDomains", optional(anatomia_domains())},
        }));
    }();
    return *instance;
}

} // namespace augur::planning
