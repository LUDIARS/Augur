// Domain: native-foundation
#pragma once
// JS の文字列のうち、UTF-8 では表せない所。String#slice は絵文字の途中でも切るので、
// 対にならないサロゲートが 1 つ残る。Node 版はそれを "\ude00" の形で実行記録と標準出力に書く。
// ここでは WTF-8 (ED A0..BF xx) のまま文字列に持ち、JSON に書くときに \u の形へ戻す。
// ほかの文字の扱いは lapilli::text と同じ
#include "support/zod.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace augur {

// String#length
std::size_t js_length(std::string_view text);
// String#slice。負の位置は後ろから数える。サロゲートの間で切ったら、片方だけを残す
std::string js_cut(std::string_view text, long long start);
std::string js_cut(std::string_view text, long long start, long long end);
// JSON.stringify(value, null, indent)
std::string stringify(const zod::Json& value, int indent = 0);
// UTF-8 で外へ出すときの形。対にならないサロゲートは U+FFFD になる
std::string to_well_formed(std::string text);

} // namespace augur
