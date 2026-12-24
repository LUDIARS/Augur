// Domain: test-lifecycle
#include "authoring/patterns.hpp"

#include "support/js_parse.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <set>

namespace augur::authoring {

std::size_t space_at(std::string_view text, std::size_t at) {
    if (at >= text.size()) return 0;
    const char c = text[at];
    if (c == ' ' || (c >= '\t' && c <= '\r')) return 1;
    if (text.substr(at, 2) == "\xC2\xA0") return 2;
    const std::string_view three = text.substr(at, 3);
    if (three.size() < 3) return 0;
    // U+1680、U+205F、U+3000、U+FEFF
    for (const std::string_view space :
         {"\xE1\x9A\x80", "\xE2\x81\x9F", "\xE3\x80\x80", "\xEF\xBB\xBF"})
        if (three == space) return 3;
    // U+2000 - U+200A、U+2028、U+2029、U+202F
    if (three.starts_with("\xE2\x80")) {
        const auto last = static_cast<unsigned char>(three[2]);
        if ((last >= 0x80 && last <= 0x8A) || last == 0xA8 || last == 0xA9 || last == 0xAF)
            return 3;
    }
    return 0;
}

std::size_t skip_space(std::string_view text, std::size_t at) {
    while (const std::size_t size = space_at(text, at)) at += size;
    return at;
}

std::size_t skip_non_space(std::string_view text, std::size_t at) {
    while (at < text.size() && space_at(text, at) == 0) ++at;
    return at;
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_word(char c) {
    return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool at_word(std::string_view text, std::size_t at, std::string_view word) {
    return at <= text.size() && text.substr(at).starts_with(word);
}

bool at_bounded_word(std::string_view text, std::size_t at, std::string_view word) {
    return (at == 0 || !is_word(text[at - 1])) && at_word(text, at, word);
}

std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> lines = lapilli::text::split(text, '\n');
    for (std::size_t i = 0; i + 1 < lines.size(); ++i)
        if (lines[i].ends_with('\r')) lines[i].pop_back();
    return lines;
}

std::string normalize_path(std::string_view path) {
    std::string out(path);
    std::replace(out.begin(), out.end(), '\\', '/');
    if (out.starts_with("./")) out.erase(0, 2);
    return out;
}

std::string base_name(std::string_view path) {
    while (path.size() > 1 && path.ends_with('/')) path.remove_suffix(1);
    const std::size_t slash = path.rfind('/');
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

std::string extension_of(std::string_view path) {
    const std::string name = base_name(path);
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0 || name == "..") return {};
    return name.substr(dot);
}

std::vector<std::string> sorted_unique(const std::vector<std::string>& values) {
    const std::set<std::string, lapilli::text::JsLess> unique(values.begin(), values.end());
    return {unique.begin(), unique.end()};
}

std::vector<std::string> sorted(std::vector<std::string> values) {
    std::sort(values.begin(), values.end(), lapilli::text::JsLess{});
    return values;
}

Json reorder_keys(const Json& value) {
    return *js_parse(stringify(value), nullptr, LoneSurrogates::keep);
}

bool contains(const std::vector<std::string>& values, std::string_view value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

std::string number_text(double value) { return lapilli::json::number_to_js_string(value); }
std::string text_of(const Json& object, const char* key) {
    return object.at(key).get<std::string>();
}
std::vector<std::string> texts_of(const Json& object, const char* key) {
    return object.at(key).get<std::vector<std::string>>();
}

} // namespace augur::authoring
