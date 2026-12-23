#pragma once
// JSON.parse と同じ読み方。Praeforma native (src/pf/json/js_parse, 55479bb) に、V8
// と同じ失敗の文を足したもの。 lapilli::json::parse (nlohmann) との違い:
//   - 数は JS と同じく全部 double (1e400 は Infinity、大きな整数は丸める)
//   - 対にならないサロゲートのエスケープも受ける。UTF-8 では表せないので U+FFFD にする
//   - 同じキーは後の値が勝ち、位置は最初のキーのまま。添字になるキーは数の順で先に並ぶ (JS
//   のオブジェクトと同じ)
#include "lapilli/json.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace augur {

// 読めなければ空。why には Error#message と同じ文が入る ("Unexpected end of JSON input" など)
std::optional<lapilli::Json> js_parse(std::string_view text, std::string* why = nullptr);

} // namespace augur
