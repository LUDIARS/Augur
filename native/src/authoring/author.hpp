// Domain: test-lifecycle
#pragma once
// 計画からテストを作る (src/tests/author/author.ts)。session は依頼文を返すだけ。claude-cli は
// 1 件ずつ書かせて登録し、動かして、通ったものだけを active にする。
#include "authoring/claude.hpp"
#include "authoring/plan_store.hpp"
#include "ledger/run.hpp"
#include "support/error.hpp"

#include <functional>
#include <optional>
#include <string>

namespace augur::authoring {

struct AuthorInput {
    std::string plan_id;
    std::string repo_path; // 空なら、計画を作ったリポ
    std::string author = "session";
    std::optional<std::string> bus;
    std::optional<std::string> before; // 直す前のコミット。再現テストがそこで落ちることを確かめる
};
struct AuthorDependencies {
    std::function<Expected<RunRecord>(const RunInput& input)> run;
    ClaudeOptions claude;
};

// {planId, author, briefs, authored, failed, dropped, runId?, beforeRunId?}
Expected<zod::Json> author_tests(const AuthorInput& input, const zod::Json& stored_plan,
                                 const std::optional<std::string>& model,
                                 const std::function<Millis()>& clock,
                                 const AuthorDependencies& dependencies);

} // namespace augur::authoring
