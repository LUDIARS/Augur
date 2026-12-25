// Domain: test-lifecycle
#include "ledger/vitest.hpp"

#include "ledger/fields.hpp"
#include "support/files.hpp"
#include "support/js_parse.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <set>

namespace augur {

using zod::Json;

namespace {

using Argv = std::vector<std::string>;

#ifdef _WIN32
constexpr bool on_windows = true;
#else
constexpr bool on_windows = false;
#endif

// Windows の npx は .cmd で、シェル無しでは動かない。リポの vitest を node で直接動かす
Argv base_command(const RunnerConfig& config) {
    const Argv direct{"node", "node_modules/vitest/vitest.mjs"};
    Argv command = config.command.value_or(Argv{"npx", "vitest", "run"});
    if (command.size() > 1 && command[0] == "npx" && command[1] == "vitest")
        std::copy(direct.begin(), direct.end(), command.begin());
    return command;
}

Argv with_reporter(Argv argv) {
    const bool chosen = std::any_of(argv.begin(), argv.end(), [](const std::string& part) {
        return part == "--reporter=json" || part == "--reporter";
    });
    if (!chosen) argv.emplace_back("--reporter=json");
    return argv;
}

std::string unified(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    return path;
}

// typeof value === 'string' のときだけ中身
std::string string_or_empty(const Json* value) {
    return value != nullptr && value->is_string() ? value->get<std::string>() : std::string();
}

std::vector<std::string> strings_in(const Json* value) {
    std::vector<std::string> out;
    if (value != nullptr && value->is_array())
        for (const Json& item : *value)
            if (item.is_string()) out.push_back(item.get<std::string>());
    return out;
}

const Json& array_or_empty(const Json* value) {
    static const Json empty = Json::array();
    return value != nullptr && value->is_array() ? *value : empty;
}

std::string status_of(const Json& assertion) {
    const std::string status = string_or_empty(member(assertion, "status"));
    if (status == "passed" || status == "failed") return status;
    const bool skipped =
        status == "skipped" || status == "pending" || status == "todo" || status == "disabled";
    return skipped ? "skipped" : "error";
}

double duration_of(const Json& assertion) {
    const Json* duration = member(assertion, "duration");
    return duration != nullptr && duration->is_number() ? duration->get<double>() : 0;
}

std::string name_of(const Json& assertion) {
    const Json* full = member(assertion, "fullName");
    if (full != nullptr && full->is_string()) return full->get<std::string>();
    std::vector<std::string> parts = strings_in(member(assertion, "ancestorTitles"));
    parts.push_back(string_or_empty(member(assertion, "title")));
    std::erase(parts, std::string());
    return lapilli::text::js_join(parts, " ");
}

// 食い違いを記録だけから調べられるように、reporter にあった名前を 10 件まで並べる
std::string candidates(const std::vector<std::string>& names) {
    constexpr std::size_t limit = 10;
    if (names.empty()) return "(none)";
    std::string out;
    for (std::size_t i = 0; i < std::min(limit, names.size()); ++i)
        out += (i == 0 ? "  - " : "\n  - ") + names[i];
    if (names.size() > limit) out += "\n  … " + std::to_string(names.size() - limit) + " more";
    return out;
}

RunResult result_of(const TestRecord& test, const std::string& status, double duration) {
    return {{"testId", test.at("id")}, {"status", status}, {"durationMs", duration}};
}

// message と出力の終わりを付ける
RunResult with_failure(RunResult result, const std::string& message, const std::string& tail) {
    result["failureMessage"] = js_cut(message, 0, 2000);
    result["outputTail"] = tail;
    return result;
}

// ファイル全体の判定。1 件でも落ちれば落ちる。何も動いていないファイルは error
RunResult file_result(const TestRecord& test, const Json& assertions, const std::string& message,
                      const std::string& tail) {
    double duration = 0;
    std::size_t failed = 0, broken = 0, skipped = 0;
    std::vector<std::string> messages;
    for (const Json& assertion : assertions) {
        duration += duration_of(assertion);
        const std::string status = status_of(assertion);
        if (status == "skipped") ++skipped;
        if (status == "failed") ++failed;
        if (status == "error") ++broken;
        if (status != "failed" && status != "error") continue;
        const auto own = strings_in(member(assertion, "failureMessages"));
        messages.insert(messages.end(), own.begin(), own.end());
    }
    if (assertions.empty())
        return message.empty()
                   ? with_failure(result_of(test, "error", duration),
                                  "no assertions in reporter output for this file", tail)
                   : with_failure(result_of(test, "failed", duration), message, tail);
    if (failed + broken > 0) {
        const std::string status = failed > 0 ? "failed" : "error";
        const std::string joined = lapilli::text::js_join(messages, "\n");
        return with_failure(
            result_of(test, status, duration),
            joined.empty() ? std::to_string(failed + broken) + " assertion(s) " + status : joined,
            tail);
    }
    return result_of(test, skipped == assertions.size() ? "skipped" : "passed", duration);
}

RunResult read_test(const TestRecord& test, const Json& files, const std::string& tail) {
    const std::string registered = text_at(test, "file"), name = text_at(test, "name");
    const auto file = std::find_if(files.begin(), files.end(), [&](const Json& candidate) {
        const Json* reported = member(candidate, "name");
        return reported != nullptr && reported->is_string() &&
               same_test_file(reported->get<std::string>(), registered, on_windows);
    });
    if (file == files.end()) {
        std::vector<std::string> names;
        for (const Json& candidate : files)
            if (const Json* reported = member(candidate, "name");
                reported != nullptr && reported->is_string())
                names.push_back(reported->get<std::string>());
        return with_failure(result_of(test, "error", 0),
                            "file " + registered +
                                " not found in reporter output; reporter files:\n" +
                                candidates(names),
                            tail);
    }
    const Json& assertions = array_or_empty(member(*file, "assertionResults"));
    const std::string file_message = string_or_empty(member(*file, "message"));
    if (is_file_level(test)) return file_result(test, assertions, file_message, tail);

    std::vector<std::string> names;
    for (const Json& assertion : assertions) names.push_back(name_of(assertion));
    auto found = std::find(names.begin(), names.end(), name);
    if (found == names.end() && test.contains("selector"))
        found = std::find(names.begin(), names.end(), text_at(test, "selector"));
    if (found == names.end())
        found = std::find_if(names.begin(), names.end(), [&](const std::string& candidate) {
            return candidate.starts_with(name + " ");
        });
    if (found == names.end())
        return with_failure(result_of(test, "error", 0),
                            "test \"" + name + "\" not found in reporter output for " + registered +
                                "; reporter tests:\n" + candidates(names),
                            tail);
    const Json& assertion = assertions[static_cast<std::size_t>(found - names.begin())];
    const std::string status = status_of(assertion);
    RunResult result = result_of(test, status, duration_of(assertion));
    if (status != "failed" && status != "error") return result;
    const Json* messages = member(assertion, "failureMessages");
    const std::string message = messages != nullptr && messages->is_array()
                                    ? lapilli::text::js_join(strings_in(messages), "\n")
                                    : file_message;
    return with_failure(std::move(result), message.empty() ? "vitest assertion " + status : message,
                        tail);
}

// 開いた { を閉じる } の位置。JSON の文字列の中は数えない
std::size_t matching_brace(std::string_view text, std::size_t start) {
    int depth = 0;
    bool in_string = false;
    for (std::size_t at = start; at < text.size(); ++at) {
        const char c = text[at];
        if (in_string) {
            if (c == '\\')
                ++at;
            else if (c == '"')
                in_string = false;
        } else if (c == '"') {
            in_string = true;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}' && --depth == 0) {
            return at;
        }
    }
    return std::string_view::npos;
}

bool is_report(const std::optional<Json>& value) {
    if (!value) return false;
    const Json* results = member(*value, "testResults");
    return results != nullptr && results->is_array();
}

} // namespace

bool is_file_level(const TestRecord& test) {
    return !test.contains("selector") &&
           unified(text_at(test, "name")) == unified(text_at(test, "file"));
}

bool same_test_file(const std::string& reported, const std::string& registered, bool windows) {
    const auto fold = [windows](const std::string& path) {
        return windows ? lapilli::text::ascii_lower(unified(path)) : unified(path);
    };
    const std::string actual = fold(reported);
    std::string expected = fold(registered);
    if (expected.starts_with("./")) expected.erase(0, 2);
    if (actual == expected || actual.ends_with("/" + expected)) return true;
    return is_absolute_path(reported) &&
           fold(resolve_path(reported)) == fold(resolve_path(registered));
}

Expected<Json> parse_vitest_report(const std::string& out) {
    // 失敗の文は、絵文字の途中で切れていることがある
    constexpr auto keep = LoneSurrogates::keep;
    if (auto whole = js_parse(out, nullptr, keep); is_report(whole)) return std::move(*whole);
    bool saw_object = false;
    for (std::size_t start = out.find('{'); start != std::string::npos;
         start = out.find('{', start + 1)) {
        const std::size_t end = matching_brace(out, start);
        if (end == std::string::npos) continue;
        saw_object = true;
        if (auto value =
                js_parse(std::string_view(out).substr(start, end + 1 - start), nullptr, keep);
            is_report(value))
            return std::move(*value);
    }
    return Unexpected(
        failed(saw_object ? "no JSON document with testResults found" : "JSON document not found"));
}

std::vector<RunnerCall> build_vitest_calls(const TestRecords& tests, const RunnerConfig& config) {
    const Argv base = base_command(config);
    std::vector<RunnerCall> calls;
    RunnerCall together{"vitest", base, {}};
    std::set<std::string, lapilli::text::JsLess> files;
    for (const TestRecord& test : tests) {
        if (test.contains("selector")) continue;
        together.tests.push_back(test);
        files.insert(text_at(test, "file"));
    }
    if (!together.tests.empty()) {
        together.argv.insert(together.argv.end(), files.begin(), files.end());
        together.argv = with_reporter(std::move(together.argv));
        calls.push_back(std::move(together));
    }
    for (const TestRecord& test : tests) {
        if (!test.contains("selector")) continue;
        Argv argv = base;
        argv.insert(argv.end(), {text_at(test, "file"), config.selector_flag.value_or("-t"),
                                 text_at(test, "selector")});
        calls.push_back({"vitest", with_reporter(std::move(argv)), {test}});
    }
    return calls;
}

std::vector<RunResult> read_vitest_results(const RunnerCall& call, const BusOutput& output) {
    const std::string tail = js_cut(output.out + output.err, -4000);
    std::vector<RunResult> results;
    const auto all_failed = [&](const std::string& message) {
        for (const TestRecord& test : call.tests)
            results.push_back(with_failure(result_of(test, "error", 0), message, tail));
        return results;
    };
    if (const auto stopped = stop_reason(output)) return all_failed(*stopped);
    if (!output.exit_code) return all_failed("runner failed to start");
    const auto report = parse_vitest_report(output.out);
    if (!report)
        return all_failed("invalid vitest JSON reporter output: " + report.error().message);
    for (const TestRecord& test : call.tests) {
        RunResult result = read_test(test, report->at("testResults"), tail);
        const std::string status = text_at(result, "status");
        // 選んだテストが通っても、vitest 自身が失敗していたら通ったことにしない
        if (*output.exit_code != 0 && (status == "passed" || status == "skipped")) {
            result["status"] = "error";
            result = with_failure(std::move(result),
                                  "vitest exited " + std::to_string(*output.exit_code) +
                                      " despite reporting the selected assertion as " + status,
                                  tail);
        }
        results.push_back(std::move(result));
    }
    return results;
}

} // namespace augur
