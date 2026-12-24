// Domain: test-lifecycle
#include "app/command.hpp"
#include "authoring/latency.hpp"
#include "authoring/operations.hpp"
#include "authoring/patterns.hpp"

#include "lapilli/js_math.hpp"
#include "lapilli/text.hpp"

#include <array>

namespace augur {

namespace {

using authoring::Operations;
using authoring::text_of;
using zod::Json;

// 登録した・合わなかったものを 1 行ずつ
std::string registration_text(const Json& result) {
    std::string text;
    for (const Json& test : result.at("registered"))
        text += "registered " + text_of(test, "id") + " " + text_of(test, "name") + "\n";
    for (const Json& target : result.at("unmatched"))
        text += "unmatched " + text_of(target, "key") + ": " + text_of(target, "reason") + "\n";
    return text;
}

Expected<int> register_command(const Invocation& invocation, const Io& io) {
    const Args& args = invocation.args;
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              args.allow_only({"--repo", "--from-plan", "--file", "--name", "--runner",
                               "--selector", "--kind", "--program", "--business", "--anchor",
                               "--ux", "--runtime", "--always", "--json"}));
    AUGUR_TRY(const AugurConfig config, load_config(io.home));
    const Operations operations = Operations::system(config);
    const std::string repo = repo_argument(invocation, io);
    if (const auto plan = args.value("--from-plan")) {
        AUGUR_TRY(const Json result, operations.register_from_plan(repo, *plan));
        emit(invocation, io, result, registration_text(result));
        return 0;
    }
    Json input = Json::object();
    for (const auto& [flag, key] : {std::pair{"--file", "file"}, std::pair{"--name", "name"},
                                    std::pair{"--runner", "runner"}}) {
        AUGUR_TRY(input[key], args.require(flag));
    }
    for (const auto& [flag, key] :
         {std::pair{"--selector", "selector"}, std::pair{"--kind", "kind"}})
        if (const auto value = args.value(flag)) input[key] = *value;
    for (const auto& [flag, key] :
         {std::pair{"--program", "program"}, std::pair{"--business", "business"},
          std::pair{"--anchor", "anchors"}, std::pair{"--ux", "uxRefs"}})
        input[key] = args.values(flag);
    input["runtime"] = args.has("--runtime");
    input["always"] = args.has("--always");
    AUGUR_TRY(const Json test, operations.register_test(repo, input));
    emit(invocation, io, test,
         "registered " + text_of(test, "id") + " " + text_of(test, "name") + "\n");
    return 0;
}

// 応答時間の番人を、何を見て決めたか
std::string guardrail_text(const Json& plan) {
    if (!plan.contains("guardrailSources")) return {};
    const Json &sources = plan.at("guardrailSources"), &elegantia = sources.at("elegantia");
    const auto joined = [](const Json& object, const char* key, std::string_view separator) {
        return lapilli::text::js_join(authoring::texts_of(object, key), separator);
    };
    std::string asked = text_of(elegantia, "status");
    if (asked == "ok") {
        const std::string refs = joined(elegantia, "refs", ", ");
        asked += " (" + (refs.empty() ? "no augur items" : refs) + ")";
    } else if (elegantia.contains("detail")) {
        asked += " — " + text_of(elegantia, "detail");
    }
    std::string text =
        "web/api: " +
        (sources.at("webApi").get<bool>() ? "yes (" + joined(sources, "reasons", "; ") + ")"
                                          : "no") +
        "\nelegantia: " + asked + "\n";
    for (const Json& diagnostic : sources.at("diagnostics"))
        text += "! " + diagnostic.get<std::string>() + "\n";
    return text;
}

Expected<int> plan_command(const Invocation& invocation, const Io& io) {
    const Args& args = invocation.args;
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              args.allow_only({"--repo", "--analyze", "--base", "--analysis", "--pr", "--incident",
                               "--no-impact", "--json"}));
    const auto incident = args.value("--incident"), analysis = args.value("--analysis");
    const bool analyze = args.has("--analyze");
    if (incident && (analysis || analyze))
        return Unexpected(usage("--incident cannot be combined with --analyze or --analysis"));
    if (!incident && analyze == analysis.has_value())
        return Unexpected(usage("choose exactly one of --analyze or --analysis"));
    Json source{{"type", incident ? "incident" : "pr"}, {"noImpact", args.has("--no-impact")}};
    if (incident) {
        source["file"] = *incident;
    } else {
        source["analyze"] = analyze;
        if (analysis) source["analysisFile"] = *analysis;
        for (const auto& [flag, key] : {std::pair{"--base", "base"}, std::pair{"--pr", "pr"}})
            if (const auto value = args.value(flag)) source[key] = *value;
    }
    AUGUR_TRY(const AugurConfig config, load_config(io.home));
    AUGUR_TRY(const Json plan,
              Operations::system(config).plan(repo_argument(invocation, io), source));
    const std::string status = text_of(plan, "status");
    emit(invocation, io, plan,
         "test plan " + text_of(plan, "planId") + ": " + status +
             "\ntargets: " + std::to_string(plan.at("targets").size()) + "\ndropped: " +
             std::to_string(plan.at("dropped").size()) + "\n" + guardrail_text(plan));
    return status == "blocked_by_domain" ? 4 : 0;
}

Expected<int> author_command(const Invocation& invocation, const Io& io) {
    const Args& args = invocation.args;
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              args.allow_only({"--repo", "--plan", "--author", "--before", "--bus", "--json"}));
    authoring::AuthorInput input;
    AUGUR_TRY(input.plan_id, args.require("--plan"));
    input.repo_path = repo_argument(invocation, io);
    input.author = args.value("--author").value_or("session");
    input.bus = args.value("--bus");
    input.before = args.value("--before");
    AUGUR_TRY(const AugurConfig config, load_config(io.home));
    AUGUR_TRY(const Json result, Operations::system(config).author(input));
    const auto count = [&](const char* key) { return std::to_string(result.at(key).size()); };
    emit(invocation, io, result,
         "author " + text_of(result, "author") + ": " + count("authored") + " authored, " +
             count("failed") + " failed, " + count("briefs") + " briefs\n");
    return 0;
}

std::string latency_text(const Json& result) {
    const auto number = [](const Json& object, const char* key) {
        return authoring::number_text(object.at(key).get<double>());
    };
    std::string text = "Augur latency — " + text_of(result, "service") + " " +
                       text_of(result, "baseUrl") + "\nBudget: p" + number(result, "percentile") +
                       " <= " + number(result, "thresholdMs") + "ms over " +
                       number(result, "iterations") + " requests per route\n\n";
    for (const Json& route : result.at("routes")) {
        const std::string status = text_of(route, "status");
        const std::string mark = status == "passed"    ? "✔"
                                 : status == "failed"  ? "✘"
                                 : status == "skipped" ? "–"
                                                       : "!";
        text += "  " + mark + " " + text_of(route, "method") + " " + text_of(route, "path") + " (" +
                text_of(route, "symbol") + ")";
        if (route.contains("p95Ms"))
            text += " p95 " + number(route, "p95Ms") + "ms max " + number(route, "maxMs") + "ms";
        if (route.contains("reason")) text += " — " + text_of(route, "reason");
        text += "\n";
    }
    const Json& summary = result.at("summary");
    return text + "\nStatus: " + text_of(result, "status") + " — " + number(summary, "passed") +
           " passed, " + number(summary, "failed") + " failed, " + number(summary, "error") +
           " error, " + number(summary, "skipped") + " skipped\n";
}

// 0 = 全部が予算の中、1 = 超えた、2 = 測れない経路があった、3 = 測るものが無い
Expected<int> latency_command(const Invocation& invocation, const Io& io) {
    const Args& args = invocation.args;
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              args.allow_only(
                  {"--repo", "--service", "--iterations", "--threshold", "--timeout", "--json"}));
    authoring::LatencyOptions options;
    options.service = args.value("--service");
    for (const auto& [flag, target] : {std::pair{"--iterations", &options.iterations},
                                       std::pair{"--threshold", &options.threshold_ms},
                                       std::pair{"--timeout", &options.request_timeout_ms}})
        if (const auto raw = args.value(flag)) {
            *target = lapilli::js_math::js_to_number(*raw);
            if (!lapilli::js_math::js_is_integer(*target) || *target < 1)
                return Unexpected(usage(std::string(flag) + " must be a positive integer"));
        }
    AUGUR_TRY([[maybe_unused]] const AugurConfig config, load_config(io.home));
    const Anatomia anatomia = Anatomia::locate(io.home);
    authoring::LatencyCheckDependencies dependencies;
    dependencies.entrypoints = [&](const std::string& repo) { return anatomia.entrypoints(repo); };
    AUGUR_TRY(const Json result,
              authoring::check_latency(repo_argument(invocation, io), options, dependencies));
    emit(invocation, io, result, latency_text(result));
    const std::string status = text_of(result, "status");
    return status == "passed" ? 0 : status == "failed" ? 1 : status == "error" ? 2 : 3;
}

constexpr std::array commands{
    Command{"tests register", register_command},
    Command{"tests plan", plan_command},
    Command{"tests author", author_command},
    Command{"tests latency", latency_command},
};

} // namespace

std::span<const Command> authoring_commands() { return commands; }

} // namespace augur
