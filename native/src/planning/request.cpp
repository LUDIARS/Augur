// Domain: test-planning-engine
#include "planning/request.hpp"

#include "planning/schema.hpp"
#include "support/js_parse.hpp"

#include "lapilli/text.hpp"

#include <algorithm>

namespace augur::planning {

using lapilli::text::js_trim;
using zod::Json;

namespace {

using Flags = std::initializer_list<std::string_view>;

// フォルダを見て材料を集める旗。--request とは一緒に使えない (2 つの答えを混ぜないため)
constexpr Flags gathering_flags{
    "--base",     "--no-git",  "--failure-log", "--failure-command", "--failure-exit",
    "--coverage", "--signals", "--goals",       "--quality",         "--domain",
    "--project",  "--kind",    "--description", "--outcome"};
constexpr Flags plan_flags{"--base",         "--no-git",   "--failure-log", "--failure-command",
                           "--failure-exit", "--coverage", "--signals",     "--goals",
                           "--quality",      "--domain",   "--project",     "--kind",
                           "--description",  "--outcome",  "--request",     "--json",
                           "--out",          "--help"};

Expected<Done> one_of(std::string_view flag, const std::string& value,
                      std::span<const std::string> allowed) {
    if (std::find(allowed.begin(), allowed.end(), value) != allowed.end()) return Done{};
    return Unexpected(usage(std::string(flag) + " must be one of: " +
                            lapilli::text::js_join({allowed.begin(), allowed.end()}, ", ")));
}

Expected<std::string> description_of(const Args& args) {
    if (args.positionals.size() > 1)
        return Unexpected(usage("only one positional description is accepted"));
    const auto flag = args.value("--description");
    if (flag && !args.positionals.empty())
        return Unexpected(usage("--description and a positional description cannot both be given"));
    std::string text;
    if (flag)
        text = js_trim(*flag);
    else if (!args.positionals.empty())
        text = js_trim(args.positionals.front());
    if (text.empty())
        return Unexpected(usage("--description (or a positional description) is required"));
    return text;
}

Expected<Json> objective_of(const Args& args) {
    AUGUR_TRY(const std::string description, description_of(args));
    const std::string kind = args.value("--kind").value_or("unknown");
    AUGUR_TRY([[maybe_unused]] const Done known, one_of("--kind", kind, objective_kinds()));
    Json out{{"kind", kind}, {"description", description}};
    if (const auto outcome = args.value("--outcome")) out["desiredOutcome"] = *outcome;
    return out;
}

Expected<std::optional<Json>> project_of(const Args& args, const GatherIo& io) {
    std::optional<Json> project;
    if (const auto path = args.value("--project")) {
        project = read_json_signal(io, *path, "project context");
        // オブジェクトでない値を広げても、使う項目は 1 つも出てこない
        if (project && !project->is_object()) project = Json::object();
    } else {
        AUGUR_TRY(project, infer_project(io));
    }
    if (const auto domain = args.value("--domain")) {
        AUGUR_TRY([[maybe_unused]] const Done known,
                  one_of("--domain", *domain, project_domains()));
        if (!project) project = Json::object();
        (*project)["domain"] = *domain;
    }
    return project;
}

Expected<std::optional<Json>> change_of(const Args& args, const GatherIo& io) {
    if (args.has("--no-git")) return std::optional<Json>{};
    const std::string base = args.value("--base").value_or("HEAD");
    // git の旗として読まれないように
    if (base.starts_with('-'))
        return Unexpected(usage("--base must name a git ref, not an option"));
    return gather_change(io, base);
}

// /^-?\d+$/
bool is_integer(std::string_view text) {
    if (text.starts_with('-')) text.remove_prefix(1);
    return !text.empty() &&
           std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// Number(text)。JSON と違って、先頭の 0 はあってよい
Json number_from(std::string_view text) {
    const bool negative = text.starts_with('-');
    if (negative) text.remove_prefix(1);
    text.remove_prefix(std::min(text.find_first_not_of('0'), text.size() - 1));
    return *js_parse((negative ? "-" : "") + std::string(text));
}

Expected<std::optional<Json>> failure_of(const Args& args, const GatherIo& io) {
    Json failure = Json::object();
    if (const auto command = args.value("--failure-command")) failure["command"] = *command;
    if (const auto code = args.value("--failure-exit")) {
        if (!is_integer(*code)) return Unexpected(usage("--failure-exit must be an integer"));
        failure["exitCode"] = number_from(*code);
    }
    // 道具によって失敗を出す先が違うので、記録は標準出力として渡す
    if (const auto path = args.value("--failure-log"))
        if (const auto text = read_signal(io, *path)) failure["stdout"] = *text;
    return failure.empty() ? std::optional<Json>{} : std::optional(std::move(failure));
}

std::optional<Json> list_of(const Args& args, const GatherIo& io, const char* flag,
                            std::string_view label) {
    const auto path = args.value(flag);
    if (!path) return std::nullopt;
    auto list = read_json_signal(io, *path, label);
    return list && list->is_array() ? std::move(list) : std::nullopt;
}

} // namespace

Expected<Json> build_request(const Args& args, const GatherIo& io) {
    AUGUR_TRY([[maybe_unused]] const Done allowed, args.allow_only(plan_flags));
    if (const auto path = args.value("--request")) {
        AUGUR_TRY([[maybe_unused]] const Done alone, args.reject(gathering_flags, "--request"));
        auto supplied = read_json_signal(io, *path, "request");
        if (!supplied) return Unexpected(usage("could not read a request from " + *path));
        return std::move(*supplied);
    }

    // 集める順は、警告と誤りの出る順になる
    AUGUR_TRY(Json objective, objective_of(args));
    Json request{{"objective", std::move(objective)}};
    const auto add = [&](const char* key, std::optional<Json> value) {
        if (value) request[key] = std::move(*value);
    };
    AUGUR_TRY(std::optional<Json> project, project_of(args, io));
    add("project", std::move(project));
    AUGUR_TRY(std::optional<Json> change, change_of(args, io));
    add("change", std::move(change));
    AUGUR_TRY(std::optional<Json> failure, failure_of(args, io));
    add("failure", std::move(failure));
    if (const auto path = args.value("--coverage"))
        if (const auto text = read_signal(io, *path)) add("coverage", coverage_from(*path, *text));
    if (auto signals = list_of(args, io, "--signals", "runtime signals");
        signals && !signals->empty())
        add("runtimeSignals", std::move(signals));
    Json goals = list_of(args, io, "--goals", "experience goals").value_or(Json::array());
    for (const std::string& quality : args.values("--quality")) {
        AUGUR_TRY([[maybe_unused]] const Done known,
                  one_of("--quality", quality, experience_qualities()));
        goals.push_back(Json{{"quality", quality}});
    }
    if (!goals.empty()) add("experienceGoals", std::move(goals));
    return request;
}

} // namespace augur::planning
