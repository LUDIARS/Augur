#include "authoring/briefs.hpp"

#include "authoring/patterns.hpp"
#include "model/records.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"

#include "lapilli/ordered.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <set>

namespace augur::authoring {

namespace {

// /(?:^|\/)(?:__tests__\/.*|[^/]+\.test\.[^/]+)$/
bool is_test_file(const std::string& file) {
    const std::string path = normalize_path(file);
    if (path.starts_with("__tests__/") || path.find("/__tests__/") != std::string::npos)
        return true;
    const std::string name = path.substr(path.rfind('/') + 1);
    const std::size_t at = name.find(".test.", 1);
    return at != std::string::npos && at + 6 < name.size();
}

std::size_t common_path_length(const std::string& left, const std::string& right) {
    const auto a = lapilli::text::split(normalize_path(left), '/'),
               b = lapilli::text::split(normalize_path(right), '/');
    std::size_t length = 0;
    while (length < a.size() && length < b.size() && a[length] == b[length]) ++length;
    return length;
}

Expected<std::string> safe_relative(const std::string& file) {
    std::string path = normalize_path(file);
    const bool drive = path.size() > 2 && path[1] == ':' && path[2] == '/' && is_word(path[0]) &&
                       !is_digit(path[0]) && path[0] != '_';
    if (path.starts_with('/') || drive || contains(lapilli::text::split(path, '/'), ".."))
        return Unexpected(failed("layout.newTestPath produced an unsafe path: " + file));
    return path;
}

// replaceAll(pattern, value)。JS は置き換える文字列の $$ $& $` $' を読み替える
std::string replace_all(const std::string& text, std::string_view pattern,
                        const std::string& value) {
    std::string out;
    std::size_t from = 0;
    for (std::size_t at = 0; (at = text.find(pattern, from)) != std::string::npos;
         from = at + pattern.size()) {
        out.append(text, from, at - from);
        for (std::size_t i = 0; i < value.size(); ++i) {
            const char next = value[i] == '$' && i + 1 < value.size() ? value[i + 1] : '\0';
            if (next == '$')
                out += '$';
            else if (next == '&')
                out += pattern;
            else if (next == '`')
                out.append(text, 0, at);
            else if (next == '\'')
                out.append(text, at + pattern.size());
            else {
                out += value[i];
                continue;
            }
            ++i;
        }
    }
    return out.append(text, from);
}

bool shares_program(const TestRecord& test, const Candidate& candidate) {
    if (test.at("status") == "retired") return false;
    const std::vector<std::string> domains = texts_of(test.at("domains"), "program");
    return std::any_of(domains.begin(), domains.end(), [&](const std::string& domain) {
        return contains(candidate.domains.program, domain);
    });
}

Expected<std::string> place_target(const Candidate& candidate, const TestRecords& registry,
                                   const Layout& layout, const Json& program) {
    lapilli::OrderedSet<std::string> files;
    for (const TestRecord& test : registry)
        if (shares_program(test, candidate)) files.add(text_of(test, "file"));
    for (const Json& module : program.at("modules")) {
        if (module.at("layer").is_null() ||
            !contains(candidate.domains.program,
                      text_of(module, "layer") + ":" + text_of(module, "moduleId")))
            continue;
        for (const std::string& file : texts_of(module, "files"))
            if (is_test_file(file)) files.add(file);
    }
    if (files.empty()) return new_test_path(candidate.subject.file, layout);
    return *std::min_element(files.begin(), files.end(),
                             [&](const std::string& left, const std::string& right) {
                                 const auto a = common_path_length(candidate.subject.file, left),
                                            b = common_path_length(candidate.subject.file, right);
                                 return a != b ? a > b : locale_compare(left, right) < 0;
                             });
}

std::string purpose_for(const Candidate& candidate) {
    const std::string& symbol = candidate.subject.symbol;
    if (candidate.kind == "regression")
        return "Reproduce the observed failure at " + symbol +
               " and prove the corrected behavior remains stable.";
    if (candidate.kind == "guardrail")
        return "Enforce the planned experience constraint at " + symbol +
               " with a deterministic runner assertion.";
    return "Prove the observable contract of " + symbol +
           " for the changed behavior and its impacted callers.";
}

std::string assertion_for(const std::string& risk) {
    if (risk == "boundary") return "valid, empty, invalid, and boundary inputs";
    if (risk == "memory_safety") return "ownership, bounds, and release invariants";
    if (risk == "authorization") return "authority checks at the trust boundary";
    if (risk == "state_transition")
        return "valid and invalid state transitions and their invariants";
    if (risk == "concurrency") return "ordering invariants under repeated or overlapping execution";
    return "public preconditions, postconditions, and compatibility behavior";
}

// signature の最初の (…) の中の名前
std::vector<std::string> parameters_of(const std::string& signature) {
    std::vector<std::string> out;
    const std::size_t open = signature.find('(');
    const std::size_t close = open == std::string::npos ? open : signature.find(')', open);
    if (close == std::string::npos) return out;
    for (const std::string& part :
         lapilli::text::split(signature.substr(open + 1, close - open - 1), ',')) {
        const std::string trimmed = lapilli::text::js_trim(part);
        std::string name = lapilli::text::js_trim(trimmed.substr(0, trimmed.find_first_of(":=")));
        if (!name.empty()) out.push_back(std::move(name));
    }
    return out;
}

std::vector<std::string> must_assert(const Candidate& candidate) {
    lapilli::OrderedSet<std::string> assertions;
    if (const auto& signature = candidate.subject.signature) {
        for (const std::string& parameter : parameters_of(*signature))
            assertions.add("observable behavior for parameter " + parameter);
        assertions.add("the contract expressed by " + *signature);
    } else {
        assertions.add("the subject's observable return value or state change");
    }
    for (const std::string& risk : candidate.risks) assertions.add(assertion_for(risk));
    if (candidate.kind == "regression")
        assertions.add("the exact failing case and the corrected post-fix behavior");
    if (candidate.kind == "guardrail")
        assertions.add("the configured threshold at the intended scope");
    std::vector<std::string> out = assertions.values();
    if (candidate.budget) {
        out.push_back(describe_budget(*candidate.budget) +
                      ", measured externally (api_latency: `augur tests latency`)");
        if (!candidate.elegantia_refs.empty())
            out.push_back("the Elegantia antipatterns " +
                          lapilli::text::js_join(candidate.elegantia_refs, ", ") + " do not occur");
    }
    return out;
}

Json brief_for(const Candidate& candidate, const TestRecords& registry) {
    const std::string label = candidate.kind == "assurance"    ? "Assurance"
                              : candidate.kind == "regression" ? "Regression"
                                                               : "Guardrail";
    std::vector<const TestRecord*> related;
    for (const TestRecord& test : registry)
        if (shares_program(test, candidate)) related.push_back(&test);
    std::stable_sort(
        related.begin(), related.end(), [](const TestRecord* left, const TestRecord* right) {
            const int file = locale_compare(text_of(*left, "file"), text_of(*right, "file"));
            return file != 0 ? file < 0
                             : locale_compare(text_of(*left, "name"), text_of(*right, "name")) < 0;
        });
    Json exemplars = Json::array();
    for (std::size_t i = 0; i < related.size() && i < 2; ++i)
        exemplars.push_back({{"file", related[i]->at("file")}, {"name", related[i]->at("name")}});
    Json brief{
        {"title", label + ": " + candidate.subject.symbol +
                      (candidate.budget ? " " + describe_budget(*candidate.budget) : "")},
        {"purpose", purpose_for(candidate)},
        {"subject", candidate.subject.json()},
        {"risks", sorted(candidate.risks)},
        {"exemplars", exemplars},
        {"mustAssert", must_assert(candidate)},
        {"mustNot", {"network", "real database", "sleep"}},
    };
    if (candidate.incident) brief["incident"] = *candidate.incident;
    return brief;
}

} // namespace

Expected<Layout> load_layout(const std::string& repo_path, const TestsConfig& config) {
    // TestsConfig::runners は名前の順なので、書いた順の最初はファイルから読む
    AUGUR_TRY(const Json raw,
              read_json(resolve_path(resolve_path(repo_path), ".augur/tests.config.json")));
    Layout layout{config.new_test_path, {}};
    if (const auto runners = raw.find("runners");
        runners != raw.end() && runners->is_object() && !runners->empty())
        layout.first_runner = runners->begin().key();
    return layout;
}

std::string describe_budget(const Json& budget) {
    std::string out = text_of(budget, "metric");
    if (budget.contains("percentile"))
        out += " p" + number_text(budget.at("percentile").get<double>());
    out += " <= " + number_text(budget.at("threshold").get<double>()) + text_of(budget, "unit");
    if (budget.contains("scope")) out += " on " + text_of(budget, "scope");
    return out;
}

Expected<std::string> new_test_path(const std::string& implementation_file, const Layout& layout) {
    const std::string path = normalize_path(implementation_file), extension = extension_of(path),
                      module = path.substr(0, path.size() - extension.size());
    if (layout.new_test_path)
        return safe_relative(replace_all(*layout.new_test_path, "{module}", module));
    std::string folder = path; // dirname: 末尾の / は数えない
    while (folder.size() > 1 && folder.ends_with('/')) folder.pop_back();
    const std::filesystem::path sibling =
        to_path(folder).parent_path() / to_path(base_name(module) + ".test" + extension);
    std::string joined = from_path(sibling.lexically_normal());
    std::replace(joined.begin(), joined.end(), '\\', '/');
    return safe_relative(joined);
}

std::string runner_for(const std::string& file, const Layout& layout) {
    const std::string extension = lapilli::text::ascii_lower(extension_of(file));
    if (extension == ".rs") return "cargo";
    if (extension == ".cc" || extension == ".cpp" || extension == ".cxx" || extension == ".c")
        return "gtest";
    if (extension == ".cs") return "unity";
    return contains(runner_ids(), layout.first_runner) ? layout.first_runner : "vitest";
}

Expected<Json> materialize_target(const Candidate& candidate, const TestRecords& registry,
                                  const Layout& layout, const Json& program) {
    AUGUR_TRY(const std::string file, place_target(candidate, registry, layout, program));
    const PriorityDecision decision = priority_for(candidate.facts, candidate.kind);
    Json target{
        {"key", candidate.key},
        {"kind", candidate.kind},
        {"priority", decision.priority},
        {"domains", candidate.domains.json()},
        {"anchors", sorted(candidate.anchors)},
        {"impacted", sorted(candidate.impacted)},
        {"file", file},
        {"runner", runner_for(file, layout)},
        {"runtime", decision.runtime},
        {"brief", brief_for(candidate, registry)},
    };
    if (candidate.budget) target["budget"] = *candidate.budget;
    if (!candidate.elegantia_refs.empty())
        target["elegantiaRefs"] = sorted(candidate.elegantia_refs);
    return target;
}

} // namespace augur::authoring
