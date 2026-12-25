// Domain: test-lifecycle
#pragma once
// Anatomia の CLI (<Anatomia>/bin/anatomia.mjs) を呼ぶ所。ここ以外から Anatomia を起動しない。
// Anatomia 側も C++ へ移行中なので、入口が変わったら直すのはこの 1 か所にする。
#include "support/error.hpp"
#include "support/steps.hpp"

#include <atomic>
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace augur {

// Thread-safety: thread-compatible。stop の指す旗だけは、別のスレッドから立ててよい
struct Anatomia {
    std::string directory; // AUGUR_ANATOMIA_DIR、無ければ Augur の隣
    // 1 回の起動にかけてよい時間。4,810 ファイルの解析が 2 分だった
    std::chrono::milliseconds timeout{std::chrono::minutes(15)};

    // 真になったら、動いている Anatomia を止める
    const std::atomic<bool>* stop = nullptr;

    static Anatomia locate(const std::string& home);

    // 返すのは schema を通した JSON。知らない項目も残す (分析の内容から番号を作る所があるため)
    // caller_depth を渡すと、変わった関数の呼び出し元も同じ 1 回の解析で返すよう頼む
    [[nodiscard]] Expected<zod::Json> pr_review(
        const std::string& repo_path, const std::optional<std::string>& base = std::nullopt,
        const std::optional<int>& caller_depth = std::nullopt) const;
    [[nodiscard]] Expected<zod::Json> domains_program(const std::string& repo_path) const;
    [[nodiscard]] Expected<zod::Json> entrypoints(const std::string& repo_path) const;
    [[nodiscard]] Expected<zod::Json> where(const std::string& task,
                                            const std::string& repo_path) const;
    [[nodiscard]] Expected<std::vector<zod::Json>> find(const std::string& name,
                                                        const std::string& repo_path) const;
    // depth 段まで呼び出し元をたどる。anchor の順
    [[nodiscard]] Expected<std::vector<zod::Json>> callers(const std::string& name,
                                                           const std::string& repo_path,
                                                           int depth) const;
    // anchors のどれかを呼んでいる anchor (anchors 自身は除く)。重複なしで UTF-16 の順
    [[nodiscard]] Expected<std::vector<std::string>> collect_callers(
        const std::string& repo_path, const std::vector<std::string>& anchors, int depth) const;

    [[nodiscard]] Expected<zod::Json> run(const std::vector<std::string>& arguments) const;
};

struct PrImpact {
    zod::Json analysis;
    std::vector<std::string> changed_anchors, impacted_anchors;
};
// parent の下に、共通の単位 impact を 1 つ足す (spec/interface/common.md)
Expected<PrImpact> analyze_pr(Anatomia anatomia, const std::string& repo_path,
                              const std::optional<std::string>& base, int caller_depth,
                              const Step& parent = Step());

zod::SchemaPtr pr_review_schema();
// diff.anchors の added と changed。重複なしで UTF-16 の順
std::vector<std::string> changed_anchors(const zod::Json& review);
// 分析に入っている、変わった関数ごとの呼び出し元。ちょうどこの段数のものが無ければ空
// (引数を知らない版の Anatomia か、よそで作った分析)。足りない分は callers に聞く
std::map<std::string, std::vector<std::string>> reported_callers(const zod::Json& review,
                                                                 int caller_depth);

} // namespace augur
