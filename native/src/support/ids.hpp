// Domain: native-foundation
#pragma once
// 番号の作り方。台帳・差し込みの印・実行記録に残るので、Node 版と 1 文字も違えない。
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace augur {

using Clock = std::chrono::system_clock;
using Millis = std::chrono::milliseconds;

std::string sha1_hex(std::string_view data);
std::string sha256_hex(std::string_view data);

// Date#toISOString (ミリ秒 3 桁と Z)
std::string to_iso(Millis since_epoch);
// 今の時刻 (Date.now)
Millis now();
// z.string().datetime() を通った文字列と、時差つき・日付だけの ISO 8601 を読む
// (Date.parse)。読めなければ false
bool parse_iso(std::string_view text, Millis& out);

//"r-<年月日時分秒ミリ秒>-<8 桁の 16 進>"
std::string run_id(Millis at);
//"xp_<年月日T時分秒>_<4 桁の 16 進>"
std::string execution_plan_id(Millis at);
//"plan_<ULID>": 時刻 10 文字 + 乱数 16 文字 (Crockford base32)
std::string plan_id(Millis at);

} // namespace augur
