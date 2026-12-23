#pragma once
// 候補を計画の対象 (TestTarget) にする: 置き場所、runner、依頼文 (src/tests/plan/briefs.ts)。
#include "authoring/targets.hpp"

#include <string>

namespace augur::authoring {

// 対象のファイル名を決めるのに要る設定。設定の runners の最初の名前は、書いた順で決まる
struct Layout {
    std::optional<std::string> new_test_path;
    std::string first_runner; // 無ければ空
};
Expected<Layout> load_layout(const std::string& repo_path, const TestsConfig& config);

Expected<Json> materialize_target(const Candidate& candidate, const TestRecords& registry,
                                  const Layout& layout, const Json& program);

// "api_latency p95 <= 1000ms on /v1/x"
std::string describe_budget(const Json& budget);

// 試験のために出している
Expected<std::string> new_test_path(const std::string& implementation_file, const Layout& layout);
std::string runner_for(const std::string& file, const Layout& layout);

} // namespace augur::authoring
