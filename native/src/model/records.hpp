// Domain: test-lifecycle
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
// 台帳 version 2 の実行宣言の項目 (EXECUTION_DECLARATION_FIELDS)
const std::vector<std::string>& execution_declaration_fields();
// テストが要るホストの資源 { id, mode, scope }
zod::SchemaPtr test_resource_schema();
// 検証対象 { prHeadSha, baseSha, treeHash }
zod::SchemaPtr run_subject_schema();
zod::SchemaPtr test_record_schema();
zod::SchemaPtr run_record_schema();

} // namespace augur
