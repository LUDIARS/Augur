// Domain: test-planning-engine
#include "planning/facts.hpp"

#include "planning/experience.hpp"
#include "planning/js_space.hpp"

#include "lapilli/ordered.hpp"
#include "lapilli/text.hpp"

namespace augur::planning {

using lapilli::text::js_trim;
using zod::Json;

namespace {

using FileSet = lapilli::OrderedSet<std::string>;

// /(.+)$/ : 残りの全部。ただし . は行の区切り (CR・LS・PS) に当たらないので、あれば当たらない
std::optional<std::string> rest_of_line(std::string_view text) {
    if (text.empty() || text.find('\r') != std::string_view::npos ||
        text.find("\u2028") != std::string_view::npos ||
        text.find("\u2029") != std::string_view::npos)
        return std::nullopt;
    return std::string(text);
}

// /^\+\+\+ b\/(.+)$/ か /^diff --git a\/\S+ b\/(.+)$/
std::optional<std::string> file_of(std::string_view line) {
    constexpr std::string_view added = "+++ b/", header = "diff --git a/", second = " b/";
    if (line.starts_with(added)) return rest_of_line(line.substr(added.size()));
    if (!line.starts_with(header)) return std::nullopt;
    line.remove_prefix(header.size());
    std::size_t end = 0;
    while (end < line.size() && js_space_length(line, end) == 0) ++end;
    if (end == 0 || !line.substr(end).starts_with(second)) return std::nullopt;
    return rest_of_line(line.substr(end + second.size()));
}

std::vector<std::string> texts_at(const Json& object, const char* key) {
    const auto found = object.find(key);
    return found == object.end() ? std::vector<std::string>{}
                                 : found->get<std::vector<std::string>>();
}

Json list_at(const Json& object, const char* key) {
    const auto found = object.find(key);
    return found == object.end() ? Json::array() : *found;
}

Failure parse_failure(const Json& value) {
    Failure out{.command = text_at(value, "command"),
                .exit_code = number_at(value, "exitCode"),
                .stdout_text = text_at(value, "stdout").value_or(""),
                .stderr_text = text_at(value, "stderr").value_or(""),
                .stack_trace = text_at(value, "stackTrace"),
                .frames = {}};
    for (const std::string& line : lapilli::text::split(out.stack_trace.value_or(""), '\n')) {
        std::string trimmed = js_trim(line);
        if (trimmed.starts_with("at ")) out.frames.push_back(std::move(trimmed));
    }
    return out;
}

} // namespace

Expected<Facts> normalize(const Json& request, const PlanOptions& options) {
    static const Json nothing = Json::object();
    const auto part = [&](const char* key) -> const Json& {
        const auto found = request.find(key);
        return found == request.end() ? nothing : *found;
    };
    const Json &objective = request.at("objective"), &project = part("project"),
               &change = part("change");

    Facts facts;
    facts.objective = {.kind = objective.at("kind").get<std::string>(),
                       .description = objective.at("description").get<std::string>(),
                       .desired_outcome = text_at(objective, "desiredOutcome")};
    facts.project_domain = text_at(project, "domain");
    facts.frameworks = texts_at(project, "frameworks");
    facts.test_runners = texts_at(project, "testRunners");

    FileSet files;
    for (const std::string& file : texts_at(change, "changedFiles")) files.add(file);
    if (const auto diff = text_at(change, "diff")) {
        facts.has_diff = true;
        for (const std::string& line : lapilli::text::split(*diff, '\n'))
            if (const auto file = file_of(line)) files.add(*file);
    }
    facts.changed_files = files.values();

    if (request.contains("failure")) facts.failure = parse_failure(request.at("failure"));
    if (facts.failure && facts.failure->exit_code == 0.0 &&
        !js_trim(facts.failure->stderr_text).empty())
        facts.conflicting_signals.emplace_back(
            "The supplied failure has exit code 0 but a non-empty error output; the failure signal "
            "may not reflect an actual failure.");

    facts.coverage_format = text_at(part("coverage"), "format");
    for (const Json& signal : list_at(request, "runtimeSignals"))
        facts.runtime.push_back({.type = signal.at("type").get<std::string>(),
                                 .name = signal.at("name").get<std::string>(),
                                 .value = lapilli::json::js_number_value(signal.at("value")),
                                 .unit = signal.at("unit").get<std::string>(),
                                 .percentile = number_at(signal, "percentile"),
                                 .scope = text_at(signal, "scope"),
                                 .source = text_at(signal, "source")});

    AUGUR_TRY(ExperienceResolution resolution,
              resolve_experience(list_at(request, "experienceGoals"), facts.runtime,
                                 options.proposed_exemptions));
    facts.budgets = std::move(resolution.budgets);
    facts.applied_exemptions = std::move(resolution.applied);
    facts.exemption_conflicts = std::move(resolution.conflicts);

    facts.focused_domains = list_at(part("focusedTesting"), "domains");
    facts.anatomia_domains = list_at(request, "anatomiaDomains");
    return facts;
}

} // namespace augur::planning
