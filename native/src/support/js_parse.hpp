// Domain: native-foundation
#pragma once
// JSON.parse と同じ読み方。Praeforma native (src/pf/json/js_parse, 55479bb) に、V8
// と同じ失敗の文を足したもの。 lapilli::json::parse (nlohmann) との違い:
//   - 数は JS と同じく全部 double (1e400 は Infinity、大きな整数は丸める)
//   - 対にならないサロゲートのエスケープも受ける。UTF-8 では表せないので、ふつうは U+FFFD にする。
//   keep なら js_text.hpp の形で残す (実行記録を読んで書き戻すとき)
//   - 同じキーは後の値が勝ち、位置は最初のキーのまま。添字になるキーは数の順で先に並ぶ (JS
//   のオブジェクトと同じ)
#include "lapilli/json.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace augur {

enum class LoneSurrogates { replace, keep };
// 読めなければ空。why には Error#message と同じ文が入る ("Unexpected end of JSON input" など)
std::optional<lapilli::Json> js_parse(std::string_view text, std::string* why = nullptr,
                                      LoneSurrogates surrogates = LoneSurrogates::replace);

} // namespace augur
