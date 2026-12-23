#pragma once
// inject は、入力の検査で落ちたとき、ほかのコマンドの "項目: 理由" ではなく ZodError#message
// (問題の一覧の JSON) をそのまま出す。zod::Issue は位置と文しか持たないので、文から残りの欄を戻す。
#include "support/error.hpp"

#include <string>
#include <utility>

namespace augur::contracts {

// input は検査した元の値 (受け取った値を載せる問題のため)
std::string zod_message(const std::vector<zod::Issue>& issues, const zod::Json& input);

// 検査で落ちた結果なら、文を ZodError#message に替える
template <class T>
Expected<T> with_zod_message(Expected<T> result, const zod::Json& input) {
    if (result || result.error().issues.empty()) return result;
    Error error = result.error();
    error.message = zod_message(error.issues, input);
    return Unexpected(std::move(error));
}

} // namespace augur::contracts
