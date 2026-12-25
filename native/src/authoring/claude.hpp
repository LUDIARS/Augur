// Domain: test-lifecycle
#pragma once
// claude -p に 1 件ずつテストを書かせ、返事を確かめる (src/tests/author/claude-cli.ts)。
#include "support/error.hpp"

#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace augur::authoring {

// Thread-safety: thread-compatible。stop の指す旗だけは、別のスレッドから立ててよい
struct ClaudeOptions {
    std::string command = "claude";
    std::vector<std::string> prefix_args; // 試験で身代わりを挟む
    std::chrono::milliseconds timeout{120000};
    const std::atomic<bool>* stop = nullptr; // 真になったら、動いている claude を止める
};
struct ClaudeRequest {
    std::string model; // 役の名前 (sonnet など) か、モデルの番号
    std::string file, runner;
    zod::Json brief;
    std::string source_excerpt;
    struct Exemplar {
        std::string file, source;
    };
    std::optional<Exemplar> exemplar;
    bool existing_file = false;
};

// CLI が無い・起動できないときだけ exit_code が 2 で、作成の全体を止める。ほかの失敗 (1) は、その
// 1 件だけの失敗
Expected<std::string> generate_with_claude(const ClaudeRequest& request,
                                           const ClaudeOptions& options = {});
// 計画に無いファイル、禁じた語、runner が読めない形を断る
Expected<Done> validate_body(const std::string& body, const ClaudeRequest& request);

} // namespace augur::authoring
