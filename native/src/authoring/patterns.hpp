#pragma once
// 元の TS が正規表現と zod でしていたことのうち、この部だけで使う小さな部品。
#include "support/error.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace augur::authoring {

using zod::Json;

// \s に当たる文字が at にあればその長さ (バイト)、無ければ 0
std::size_t space_at(std::string_view text, std::size_t at);
// at から \s* を読み飛ばした位置
std::size_t skip_space(std::string_view text, std::size_t at);
// at から [^\s]+ を読んだ位置
std::size_t skip_non_space(std::string_view text, std::size_t at);
bool is_word(char c);  // \w
bool is_digit(char c); // \d
// text[at..] が word で始まれば true
bool at_word(std::string_view text, std::size_t at, std::string_view word);
//\b が at の前にあり、そこから word が始まる
bool at_bounded_word(std::string_view text, std::size_t at, std::string_view word);
// split(/\r?\n/)
std::vector<std::string> split_lines(std::string_view text);

// \ を / に直し、先頭の ./ を 1 つ外す
std::string normalize_path(std::string_view path);
// node:path の extname・basename・dirname + join のうち、/ 区切りの相対パスに要る分
std::string extension_of(std::string_view path);
std::string base_name(std::string_view path);

// 重複を除いて UTF-16 の順 ([...new Set(x)].sort())
std::vector<std::string> sorted_unique(const std::vector<std::string>& values);
std::vector<std::string> sorted(std::vector<std::string> values); // 重複は残す
bool contains(const std::vector<std::string>& values, std::string_view value);
std::string number_text(double value); // String(n)
std::string text_of(const Json& object, const char* key);
std::vector<std::string> texts_of(const Json& object, const char* key);

// read_json と同じ。対にならないサロゲートを捨てない
Expected<Json> read_exact_json(const std::string& path);
// 数字だけのキーを、JS のオブジェクトと同じく数の順で先に並べる
Json reorder_keys(const Json& value);

// ZodError#message (問題の一覧を 2 字下げの JSON にしたもの)。input は検査した値で、
// "received" に元の値を入れるのに使う。support/zod
// は文面だけを持つので、ほかの欄は文面と欄の名前から戻す
std::string zod_error_message(const std::vector<zod::Issue>& issues, const Json& input);

} // namespace augur::authoring
