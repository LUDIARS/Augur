#pragma once
// 台帳の 1 行 (TestRecord) と実行記録 (RunRecord) の形 (spec/data/test-registry.md)。
//   中身は schema を通した Json のまま持つ。schema
//   を通ると、キーは定義の順に並び、知らないキーは落ちる (か誤りになる) ので、 そのまま書き出せば
//   Node 版と同じバイト列になる
#include "support/zod.hpp"

#include <string>
#include <vector>

namespace augur {

const std::vector<std::string>& runner_ids();
const std::vector<std::string>& test_kinds();
const std::vector<std::string>& test_statuses();

// repo からの相対パスで、区切りは / だけ、.. を含まない
zod::SchemaPtr repository_file_schema();
zod::SchemaPtr test_record_schema();
zod::SchemaPtr run_record_schema();

} // namespace augur
