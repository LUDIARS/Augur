// Domain: test-lifecycle
#include "ledger/runners.hpp"

#include "ledger/fields.hpp"
#include "ledger/vitest.hpp"
#include "support/js_text.hpp"

namespace augur {

namespace {

using Argv = std::vector<std::string>;

Argv preset(const std::string& runner, const TestRecord& test, const RunnerConfig& config) {
    const std::string selector = text_at(test, test.contains("selector") ? "selector" : "name");
    Argv argv;
    if (runner == "cargo") {
        argv = config.command.value_or(Argv{"cargo", "test"});
        argv.push_back(selector);
    } else if (runner == "gtest") {
        // ctest は --gtest_filter を読まないので、今は全件が動く。直すのは移行の後
        argv = config.command.value_or(Argv{"ctest", "--output-on-failure"});
        argv.push_back("--gtest_filter=" + selector);
    } else {
        argv = config.command.value_or(Argv{"unity", "-batchmode", "-runTests"});
        argv.insert(argv.end(), {"-testFilter", selector});
    }
    return argv;
}

const std::string& first_of(const std::string& text, const std::string& fallback) {
    return text.empty() ? fallback : text;
}

// 終了コードだけで決める runner (vitest 以外)
std::vector<RunResult> from_exit_code(const RunnerCall& call, const BusOutput& output) {
    const std::optional<std::string> stopped = stop_reason(output);
    const bool broken = stopped || !output.exit_code;
    const std::string status = broken ? "error" : *output.exit_code == 0 ? "passed" : "failed";
    std::string message;
    if (stopped)
        message = *stopped;
    else if (!output.exit_code)
        message = js_cut(first_of(output.err, "runner failed to start"), 0, 2000);
    else
        message = js_cut(
            first_of(output.err,
                     first_of(output.out, "runner exited " + std::to_string(*output.exit_code))),
            -2000);
    std::vector<RunResult> results;
    for (const TestRecord& test : call.tests) {
        RunResult result{{"testId", test.at("id")}, {"status", status}, {"durationMs", 0}};
        if (status != "passed") {
            result["failureMessage"] = message;
            result["outputTail"] = js_cut(output.out + output.err, -4000);
        }
        results.push_back(std::move(result));
    }
    return results;
}

} // namespace

std::optional<std::string> stop_reason(const BusOutput& output) {
    if (output.timed_out) return "runner timed out";
    if (output.output_limit) return "runner output exceeded 64 MiB";
    return std::nullopt;
}

std::vector<RunnerCall> build_calls(const std::string& runner, const TestRecords& tests,
                                    const RunnerConfig& config) {
    if (runner == "vitest") return build_vitest_calls(tests, config);
    std::vector<RunnerCall> calls;
    for (const TestRecord& test : tests)
        calls.push_back(
            {runner,
             runner == "command" ? test.at("command").get<Argv>() : preset(runner, test, config),
             {test}});
    return calls;
}

std::vector<RunResult> read_results(const RunnerCall& call, const BusOutput& output) {
    return call.runner == "vitest" ? read_vitest_results(call, output)
                                   : from_exit_code(call, output);
}

} // namespace augur
