// Domain: test-lifecycle
#pragma once
// vitest の JSON reporter (src/tests/runners/vitest*.ts)。
#include "ledger/runners.hpp"
#include "support/error.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace augur {

std::vector<RunnerCall> build_vitest_calls(const TestRecords& tests, const RunnerConfig& config);
std::vector<RunResult> read_vitest_results(const RunnerCall& call, const BusOutput& output);

// テストの console.log が混ざった標準出力から、testResults を持つ JSON を探す
Expected<zod::Json> parse_vitest_report(const std::string& out);
// 名前が自分のファイル名で selector の無いものは、1 件ではなくファイル全体を指す
bool is_file_level(const TestRecord& test);
// reporter の名前は絶対パス、台帳は相対パス。Windows では大文字と小文字を分けない
bool same_test_file(const std::string& reported, const std::string& registered, bool windows);

} // namespace augur
