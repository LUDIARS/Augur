// Domain: test-lifecycle
#pragma once
// 台帳の runner ごとの、起動の引数の作り方と出力の読み方 (src/tests/runners)。
#include "config/tests_config.hpp"
#include "ledger/bus.hpp"
#include "ledger/registry.hpp"

#include <string>
#include <vector>

namespace augur {

// 1 回の起動。vitest は selector の無いものをまとめて 1 回、ほかは 1 件ずつ
struct RunnerCall {
    std::string runner;
    std::vector<std::string> argv;
    TestRecords tests;
};

using RunResult = zod::Json; // run_record_schema() の results の 1 件

std::vector<RunnerCall> build_calls(const std::string& runner, const TestRecords& tests,
                                    const RunnerConfig& config);
// tests と同じ順
// Augur が runner を止めた理由。止めていなければ空
std::optional<std::string> stop_reason(const BusOutput& output);
std::vector<RunResult> read_results(const RunnerCall& call, const BusOutput& output);

} // namespace augur
