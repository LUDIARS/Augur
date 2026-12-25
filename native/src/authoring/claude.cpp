// Domain: test-lifecycle
#include "authoring/claude.hpp"

#include "authoring/patterns.hpp"
#include "support/js_parse.hpp"
#include "support/js_text.hpp"
#include "support/steps.hpp"

#include "lapilli/one_shot.hpp"
#include "lapilli/process.hpp"
#include "lapilli/text.hpp"

#include <algorithm>

namespace augur::authoring {

namespace {

using lapilli::text::ascii_lower;
using lapilli::text::js_trim;

// 答えの形が合わない
Unexpected rejected(std::string message) {
    return Unexpected(because(failed(std::move(message), 1), "llm-bad-output", true));
}

const zod::Schema& envelope_schema() {
    using namespace zod;
    static const SchemaPtr instance = refine(
        object({{"file", optional(string())},
                {"body", optional(string())},
                {"result", optional(string())}})
            ->passthrough(),
        [](const Json& value) { return value.contains("body") || value.contains("result"); },
        "Claude JSON response must contain body or result");
    return *instance;
}

struct Answer {
    std::optional<std::string> file, body;
};

// result の中にもう一度 JSON が入っている形。違えば空
Answer parse_nested(const std::string& text) {
    using namespace zod;
    static const SchemaPtr schema =
        object({{"file", optional(string())}, {"body", string()}})->passthrough();
    const auto value = js_parse(text, nullptr, LoneSurrogates::keep);
    if (!value) return {};
    const Result parsed = safe_parse(*schema, &*value);
    if (!parsed.success()) return {};
    Answer out{std::nullopt, text_of(*parsed.data, "body")};
    if (parsed.data->contains("file")) out.file = text_of(*parsed.data, "file");
    return out;
}

// /^```(?:[\w+-]+)?\s*\n([\s\S]*?)\n```$/ の中身。囲みが無ければそのまま
std::string strip_fence(const std::string& value) {
    const std::string text = js_trim(value);
    if (!text.starts_with("```") || !text.ends_with("\n```")) return text;
    std::size_t language = 3;
    while (language < text.size() &&
           (is_word(text[language]) || text[language] == '+' || text[language] == '-'))
        ++language;
    const std::size_t close = text.size() - 4;
    for (std::size_t newline = skip_space(text, language); newline-- > language;)
        if (text[newline] == '\n' && newline + 1 <= close)
            return js_trim(std::string_view(text).substr(newline + 1, close - newline - 1));
    return text;
}

// 本文が名乗るファイル。次のどちらかの形を、行の頭から左から順に拾う
//   /(?:^|\n)\s*(?:(?:\/\/|#)\s*)?(?:file|path)\s*:\s*([^\s]+)/i
//   /(?:^|\n)(?:\+\+\+|---)\s+(?:[ab]\/)?([^\s]+)/i
std::vector<std::string> named_files(const std::string& body) {
    const std::string lower = ascii_lower(body);
    std::vector<std::string> out;
    const auto capture = [&](std::size_t start) -> std::optional<std::size_t> {
        const std::size_t end = skip_non_space(body, start);
        if (end == start) return std::nullopt;
        out.push_back(body.substr(start, end - start));
        return end;
    };
    const auto label = [&](std::size_t line) -> std::optional<std::size_t> {
        std::size_t at = skip_space(body, line);
        if (at_word(body, at, "//"))
            at = skip_space(body, at + 2);
        else if (at_word(body, at, "#"))
            at = skip_space(body, at + 1);
        if (!at_word(lower, at, "file") && !at_word(lower, at, "path")) return std::nullopt;
        at = skip_space(body, at + 4);
        if (at >= body.size() || body[at] != ':') return std::nullopt;
        return capture(skip_space(body, at + 1));
    };
    const auto diff = [&](std::size_t line) -> std::optional<std::size_t> {
        if (!at_word(body, line, "+++") && !at_word(body, line, "---")) return std::nullopt;
        const std::size_t at = skip_space(body, line + 3);
        if (at == line + 3) return std::nullopt;
        const bool side = at_word(lower, at, "a/") || at_word(lower, at, "b/");
        const auto end = side ? capture(at + 2) : std::nullopt;
        return end ? end : capture(at);
    };
    for (std::size_t at = 0; at <= body.size();) {
        // 頭は、文の先頭 (改行を食べない) か改行の次
        const bool newline = at < body.size() && body[at] == '\n';
        std::optional<std::size_t> end;
        if (at == 0) {
            end = label(0);
            if (!end) end = diff(0);
        }
        if (!end && newline) {
            end = label(at + 1);
            if (!end) end = diff(at + 1);
        }
        at = end ? *end : at + 1;
    }
    return out;
}

bool is_word_call(std::string_view text, std::size_t at, std::string_view name) {
    if (!at_bounded_word(text, at, name)) return false;
    const std::size_t next = skip_space(text, at + name.size());
    return next < text.size() && text[next] == '(';
}
// [ <名前> ]
bool is_bracketed(std::string_view text, std::size_t at, std::string_view name) {
    if (at >= text.size() || text[at] != '[') return false;
    at = skip_space(text, at + 1);
    if (!at_word(text, at, name)) return false;
    at = skip_space(text, at + name.size());
    return at < text.size() && text[at] == ']';
}

bool runner_recognises(const std::string& body, const std::string& runner) {
    const auto anywhere = [&](auto test) {
        for (std::size_t at = 0; at < body.size(); ++at)
            if (test(at)) return true;
        return false;
    };
    const auto calls = [&](std::initializer_list<std::string_view> names) {
        return anywhere([&](std::size_t at) {
            return std::any_of(names.begin(), names.end(),
                               [&](std::string_view name) { return is_word_call(body, at, name); });
        });
    };
    if (runner == "vitest") return calls({"describe", "it", "test"});
    if (runner == "gtest") return calls({"TEST", "TEST_F", "TEST_P"});
    if (runner == "cargo")
        return anywhere([&](std::size_t at) {
            return body[at] == '#' && is_bracketed(body, skip_space(body, at + 1), "test");
        });
    if (runner == "unity")
        return anywhere([&](std::size_t at) {
            return is_bracketed(body, at, "Test") || is_bracketed(body, at, "UnityTest");
        });
    return !js_trim(body).empty();
}

std::string prompt_for(const ClaudeRequest& request) {
    const auto quoted = [](const std::string& text) { return stringify(Json(text)); };
    std::vector<std::string> parts{
        "Write exactly one test target from this deterministic Augur brief.",
        "Return JSON only: {\"file\":" + quoted(request.file) + ",\"body\":\"...\"}.",
        request.existing_file ? "The body must be one append-only describe block with no imports "
                                "or edits to existing text."
                              : "The body must be the complete new test file.",
        "Do not name or modify any other file.",
        "Runner: " + request.runner,
        "Brief: " + stringify(request.brief),
        "Subject source excerpt:\n" + request.source_excerpt};
    if (request.exemplar)
        parts.push_back("Exemplar " + request.exemplar->file + ":\n" + request.exemplar->source);
    return lapilli::text::js_join(parts, "\n\n");
}

Expected<std::string> invoke(const ClaudeRequest& request, const ClaudeOptions& options) {
    std::string model;
    try {
        model = lapilli::one_shot::resolve_model(request.model, lapilli::one_shot::Provider::claude,
                                                 lapilli::process::current_environment());
    } catch (const lapilli::one_shot::OneShotError& error) {
        return Unexpected(because(failed(error.what(), 1), "model-unknown"));
    }
    lapilli::process::Spec spec;
    spec.argv = {options.command};
    spec.argv.insert(spec.argv.end(), options.prefix_args.begin(), options.prefix_args.end());
    for (const char* argument : {"-p", "--model", model.c_str(), "--output-format", "json"})
        spec.argv.emplace_back(argument);
    spec.stdin_data = to_well_formed(prompt_for(request));
    spec.timeout = options.timeout;
    spec.max_stdout = 512U << 20U;
    spec.stderr_tail_only = true;
    const lapilli::process::Result result = lapilli::process::run(spec, options.stop);
    if (result.cancelled) return Unexpected(stopped_error());
    if (const auto& error = result.spawn_error) {
        const bool missing = error->kind == lapilli::process::SpawnErrorKind::not_found;
        return Unexpected(because(failed(missing ? "claude CLI not found: " + options.command
                                                 : "claude CLI failed to start: spawn " +
                                                       options.command + " " + error->errno_name),
                                  "llm-unavailable"));
    }
    if (result.timed_out)
        return Unexpected(because(
            failed("claude CLI timed out after " + std::to_string(options.timeout.count()) + "ms",
                   1),
            "time-limit"));
    if (result.output_overflow) return rejected("claude CLI output is too large");
    if (result.exit_code != 0)
        return Unexpected(because(
            failed("claude CLI exited " +
                       (result.signal != 0 ? "by signal" : std::to_string(result.exit_code)) +
                       ": " + js_cut(lapilli::text::sanitize_utf8(result.err), -2000),
                   1),
            "llm-failed", true));
    return lapilli::text::sanitize_utf8(result.out);
}

} // namespace

Expected<Done> validate_body(const std::string& body, const ClaudeRequest& request) {
    if (js_trim(body).empty()) return rejected("Claude returned an empty test body");
    const std::string lower = ascii_lower(body);
    for (const std::string& term : texts_of(request.brief, "mustNot"))
        if (lower.find(ascii_lower(term)) != std::string::npos)
            return rejected("Claude body contains forbidden term: " + term);
    for (const std::string& file : named_files(body))
        if (normalize_path(file) != normalize_path(request.file) && file != "/dev/null")
            return rejected("Claude body names an unplanned file: " + file);
    if (!runner_recognises(body, request.runner))
        return rejected("Claude body is not recognisable by runner " + request.runner);
    if (request.existing_file && request.runner == "vitest") {
        const std::size_t start = skip_space(body, 0);
        if (!at_word(body, start, "describe") || !is_word_call(body, start, "describe"))
            return rejected("an existing Vitest file may only receive a describe block");
    }
    return Done{};
}

Expected<std::string> generate_with_claude(const ClaudeRequest& request,
                                           const ClaudeOptions& options) {
    AUGUR_TRY(const std::string output, invoke(request, options));
    std::string why;
    const auto raw = js_parse(output, &why, LoneSurrogates::keep);
    if (!raw) return rejected("Claude returned invalid JSON: " + why);
    const auto envelope = parse_with(envelope_schema(), *raw);
    if (!envelope) return rejected(zod::error_message(envelope.error().issues));
    Answer answer;
    if (envelope->contains("body"))
        answer.body = text_of(*envelope, "body");
    else
        answer = parse_nested(text_of(*envelope, "result"));
    if (envelope->contains("file")) answer.file = text_of(*envelope, "file");
    if (answer.file && normalize_path(*answer.file) != normalize_path(request.file))
        return rejected("Claude named an unplanned file: " + *answer.file);
    const std::string body = strip_fence(answer.body ? *answer.body : text_of(*envelope, "result"));
    AUGUR_TRY([[maybe_unused]] const Done valid, validate_body(body, request));
    return body;
}

} // namespace augur::authoring
