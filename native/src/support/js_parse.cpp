// Domain: native-foundation
#include "support/js_parse.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace augur {

namespace {

using lapilli::Json;

// 入れ子の上限 (V8 の JSON.parse は事実上無制限。ここはスタックを守るための値)
constexpr int kMaxDepth = 4096;

class Parser {
public:
    Parser(std::string_view text, LoneSurrogates surrogates)
        : s_(text), keep_(surrogates == LoneSurrogates::keep) {}

    std::optional<Json> run(std::string* why) {
        Json value;
        skip_ws();
        bool good = parse_value(value, 0);
        skip_ws();
        if (good && pos_ != s_.size())
            good = fail("Unexpected non-whitespace character after JSON");
        if (good) return value;
        if (why) *why = why_;
        return std::nullopt;
    }

private:
    std::string_view s_;
    bool keep_;
    std::size_t pos_ = 0;
    std::string why_;

    // V8 の「何が足りないか」の文。位置は UTF-16 の数え方
    bool fail(std::string_view what) {
        const std::string_view before = s_.substr(0, pos_);
        const std::size_t position = lapilli::text::js_length(before);
        const std::size_t line_start =
            before.rfind('\n') == std::string_view::npos ? 0 : before.rfind('\n') + 1;
        const auto line = 1 + std::count(before.begin(), before.end(), '\n');
        const std::size_t column = 1 + lapilli::text::js_length(before.substr(line_start));
        why_ = std::string(what) + (what.ends_with("JSON") ? "" : " in JSON") + " at position " +
               std::to_string(position) + " (line " + std::to_string(line) + " column " +
               std::to_string(column) + ")";
        return false;
    }

    // V8 の「この文字は来ないはず」の文。長い入力は前後 10 単位だけを引用する
    bool unexpected() {
        if (pos_ >= s_.size()) {
            why_ = "Unexpected end of JSON input";
            return false;
        }
        const char c = s_[pos_];
        if (c == '"') return fail("Unexpected string");
        if (c == '-' || (c >= '0' && c <= '9')) return fail("Unexpected number");
        if (s_ == "NaN" || s_ == "Infinity" || s_ == "undefined" || s_ == "[object Object]") {
            why_ = "\"" + std::string(s_) + "\" is not valid JSON";
            return false;
        }
        constexpr std::size_t context = 10;
        const std::u16string source = lapilli::text::to_utf16(s_);
        const std::size_t at = lapilli::text::js_length(s_.substr(0, pos_));
        std::size_t start = 0, end = source.size();
        if (source.size() > context * 2) {
            if (at >= context) start = at - context;
            if (at + context < source.size()) end = at + context;
        }
        const auto part = [&](std::size_t from, std::size_t to) {
            return lapilli::text::to_utf8(std::u16string_view(source).substr(from, to - from));
        };
        why_ = "Unexpected token '" + part(at, at + 1) + "', " + (start > 0 ? "..." : "") + "\"" +
               part(start, end) + "\"" + (end < source.size() ? "..." : "") + " is not valid JSON";
        return false;
    }

    void skip_ws() {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r'))
            ++pos_;
    }

    bool literal(std::string_view word) {
        for (const char c : word) {
            if (pos_ >= s_.size() || s_[pos_] != c) return unexpected();
            ++pos_;
        }
        return true;
    }

    bool parse_value(Json& out, int depth) {
        if (depth > kMaxDepth) return fail("Too deeply nested value");
        if (pos_ >= s_.size()) return unexpected();
        switch (s_[pos_]) {
            case '{': return parse_object(out, depth);
            case '[': return parse_array(out, depth);
            case '"': {
                std::string str;
                if (!parse_string(str)) return false;
                out = std::move(str);
                return true;
            }
            case 't': out = true; return literal("true");
            case 'f': out = false; return literal("false");
            case 'n': out = nullptr; return literal("null");
            default: return parse_number(out);
        }
    }

    // JS のオブジェクトは配列の添字になるキー ("0"〜"4294967294" の正準形)
    // を数の昇順で先に、残りを入れた順に並べる
    static std::optional<std::uint32_t> array_index(const std::string& key) {
        if (key.empty() || key.size() > 10 || (key.size() > 1 && key[0] == '0'))
            return std::nullopt;
        std::uint64_t n = 0;
        for (const char c : key) {
            if (c < '0' || c > '9') return std::nullopt;
            n = n * 10 + static_cast<std::uint64_t>(c - '0');
        }
        if (n >= 4294967295ULL) return std::nullopt;
        return static_cast<std::uint32_t>(n);
    }

    static void order_like_js(Json& object) {
        std::vector<std::pair<std::uint32_t, std::string>> indices;
        for (auto it = object.begin(); it != object.end(); ++it)
            if (const auto n = array_index(it.key())) indices.emplace_back(*n, it.key());
        if (indices.empty()) return;
        std::sort(indices.begin(), indices.end());
        Json ordered = Json::object();
        for (const auto& [n, key] : indices) ordered[key] = std::move(object[key]);
        for (auto it = object.begin(); it != object.end(); ++it)
            if (!array_index(it.key())) ordered[it.key()] = std::move(it.value());
        object = std::move(ordered);
    }

    bool parse_object(Json& out, int depth) {
        ++pos_;
        out = Json::object();
        bool first = true;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return true;
        }
        for (;;) {
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != '"')
                return fail(first ? "Expected property name or '}'"
                                  : "Expected double-quoted property name");
            first = false;
            std::string key;
            if (!parse_string(key)) return false;
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':')
                return fail("Expected ':' after property name");
            ++pos_;
            skip_ws();
            Json value;
            if (!parse_value(value, depth + 1)) return false;
            // 同じキーは値だけ置き換える (位置は最初のまま)
            out[key] = std::move(value);
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                order_like_js(out);
                return true;
            }
            return fail("Expected ',' or '}' after property value");
        }
    }

    bool parse_array(Json& out, int depth) {
        ++pos_;
        out = Json::array();
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return true;
        }
        for (;;) {
            skip_ws();
            Json value;
            if (!parse_value(value, depth + 1)) return false;
            out.push_back(std::move(value));
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return fail("Expected ',' or ']' after array element");
        }
    }

    static void append_utf8(std::string& out, char32_t cp) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool hex4(char32_t& out) {
        out = 0;
        for (int i = 0; i < 4; ++i, ++pos_) {
            const char c = pos_ < s_.size() ? s_[pos_] : '\0';
            out <<= 4;
            if (c >= '0' && c <= '9')
                out |= static_cast<char32_t>(c - '0');
            else if (c >= 'a' && c <= 'f')
                out |= static_cast<char32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                out |= static_cast<char32_t>(c - 'A' + 10);
            else
                return fail("Bad Unicode escape");
        }
        return true;
    }

    bool parse_string(std::string& out) {
        ++pos_;
        while (pos_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[pos_]);
            if (c == '"') {
                ++pos_;
                return true;
            }
            if (c < 0x20) return fail("Bad control character in string literal");
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                ++pos_;
                continue;
            }
            if (++pos_ >= s_.size()) return unexpected();
            const char e = s_[pos_++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    char32_t cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 6 <= s_.size() && s_[pos_] == '\\' &&
                        s_[pos_ + 1] == 'u') {
                        const std::size_t save = pos_;
                        pos_ += 2;
                        char32_t low = 0;
                        if (hex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                            append_utf8(out, 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00));
                            break;
                        }
                        pos_ = save;
                        why_.clear();
                    }
                    // 対にならないサロゲート
                    append_utf8(out, !keep_ && cp >= 0xD800 && cp <= 0xDFFF ? 0xFFFD : cp);
                    break;
                }
                default:
                    --pos_;
                    return static_cast<unsigned char>(e) < 0x80 ? fail("Bad escaped character")
                                                                : unexpected();
            }
        }
        return fail("Unterminated string");
    }

    bool parse_number(Json& out) {
        const std::size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == '-') ++pos_;
        const bool negative = pos_ != start;
        if (pos_ < s_.size() && s_[pos_] == '0') {
            ++pos_;
            if (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9')
                return fail("Unexpected number");
        } else if (pos_ < s_.size() && s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            return negative ? fail("No number after minus sign") : unexpected();
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            const std::size_t digits = pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
            if (pos_ == digits) return fail("Unterminated fractional number");
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            const std::size_t digits = pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
            if (pos_ == digits) return fail("Exponent part is missing a number");
        }
        // strtod は最近接の丸めで、JS の数値の読み方と同じ。桁あふれは ±HUGE_VAL (= ±Infinity)
        const std::string token(s_.substr(start, pos_ - start));
        out = std::strtod(token.c_str(), nullptr);
        return true;
    }
};

} // namespace

std::optional<lapilli::Json> js_parse(std::string_view text, std::string* why,
                                      LoneSurrogates surrogates) {
    return Parser(text, surrogates).run(why);
}

} // namespace augur
