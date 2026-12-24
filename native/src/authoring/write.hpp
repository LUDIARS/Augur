// Domain: test-lifecycle
#pragma once
// 計画の対象を台帳とファイルに書く (src/tests/author/write.ts)。
#include "ledger/registry.hpp"
#include "support/error.hpp"

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace augur::authoring {

struct Registration {
    std::string repo_path;
    const zod::Json& plan;
    const zod::Json& target;
    std::string authored_by; // session・claude-cli
    std::string now;
    std::optional<std::string> note;
    std::vector<std::string> ux_refs;
};
// candidate として登録する。replaces があれば、その 1 件を退役させる
Expected<TestRecord> register_target(const Registration& input);
// 目印と本文をファイルに書いて (あれば後ろに足して) から登録する
Expected<TestRecord> write_authored_target(const Registration& input, const std::string& body);
Expected<Done> promote_candidates(const std::string& repo_path, const std::set<std::string>& ids);

// 計画の対象の、台帳での番号
std::string target_test_id(const zod::Json& plan, const zod::Json& target);

} // namespace augur::authoring
