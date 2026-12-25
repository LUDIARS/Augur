// Domain: native-foundation
#pragma once
// 失敗の値。どの層も Expected<T> を返し、文面と終了コードへの変換は app/ の 1 か所だけで行う
// (AIFormat §C5.1)。
#include "support/expected.hpp"
#include "support/zod.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace augur {

struct Error {
    // Node 版の Error#message と同じ文 (先頭の "error: " は app が付ける)
    std::string message;
    // spec/interface/cli.md の終了コード。1 = 頼み方の誤り、2 = Augur の失敗、ほかはコマンドごと
    int exit_code = 2;
    // 入力の検査で落ちたとき (Node 版の ZodError)。CLI は最初の 1 件だけを "項目: 理由" で見せる
    std::vector<zod::Issue> issues;
    // 途中の状態を知らせるときの理由の名前 ("bundle-empty" など。spec/interface/ の
    // 「失敗の理由」)。CLI の文面と終了コードには使わない
    std::string reason = {};
    bool retryable = false; // 同じ頼みを、直さずにやり直してよい
};

// Node 版で投げる型との対応: UsageError → usage、ZodError → invalid、exitCode を持つ Error →
// failed(1)、ただの Error → failed
inline Error failed(std::string message, int exit_code = 2) {
    return {std::move(message), exit_code, {}};
}
inline Error usage(std::string message) { return {std::move(message), 1, {}}; }
Error invalid(std::vector<zod::Issue> issues);
// 理由の名前を付ける。もう付いていれば、元のままにする
inline Error because(Error error, std::string_view reason, bool retryable = false) {
    if (error.reason.empty()) {
        error.reason = reason;
        error.retryable = retryable;
    }
    return error;
}

template <class T>
using Expected = BasicExpected<T, Error>;
using Unexpected = BasicUnexpected<Error>;
struct Done {}; // 値の無い成功

// 失敗をそのまま呼び出し元へ返す:  AUGUR_TRY(auto config, load_config(home));
// 失敗の型は問わない (Error でも、契約の誤りでも)
#define AUGUR_TRY_CONCAT2(a, b) a##b
#define AUGUR_TRY_CONCAT(a, b) AUGUR_TRY_CONCAT2(a, b)
#define AUGUR_TRY_IMPL(result, declaration, expression)           \
    auto result = (expression);                                   \
    if (!result) return ::augur::BasicUnexpected(result.error()); \
    declaration = std::move(result).value()
#define AUGUR_TRY(declaration, expression) \
    AUGUR_TRY_IMPL(AUGUR_TRY_CONCAT(augur_try_, __LINE__), declaration, expression)

template <class T>
Expected<T> because(Expected<T> result, std::string_view reason, bool retryable = false) {
    if (result) return result;
    return Unexpected(because(result.error(), reason, retryable));
}

// 検査で落ちたときの文を、最初の 1 件 ("項目: 理由") ではなく ZodError#message にしたもの。
// Node 版が Error#message をそのまま使う所のため
inline std::string issue_list(const Error& error) {
    return error.issues.empty() ? error.message : zod::error_message(error.issues);
}
template <class T>
Expected<T> with_issue_list(Expected<T> result) {
    if (result) return result;
    Error error = result.error();
    error.message = issue_list(error);
    return Unexpected(std::move(error));
}

// schema を通す。落ちたら invalid
Expected<zod::Json> parse_with(const zod::Schema& schema, const zod::Json& value);

} // namespace augur
