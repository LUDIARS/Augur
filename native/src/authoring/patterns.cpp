#include "authoring/patterns.hpp"

#include "support/files.hpp"
#include "support/js_parse.hpp"
#include "support/js_text.hpp"

#include "lapilli/js_math.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <optional>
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

Expected<Json> read_exact_json(const std::string& path) {
    AUGUR_TRY(const std::string text, read_text(path));
    std::string why;
    auto value = js_parse(text, &why, LoneSurrogates::keep);
    if (!value) return Unexpected(failed(why));
    return std::move(*value);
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

namespace {

// 値が無いときの文 ("Required") には、欲しかった型が残らない。この部が検査する形
// (Anatomia の答え・Elegantia の答え・計画の入力) では、欄の名前から決まる
std::string expected_type(const std::vector<Json>& path) {
    const std::string key =
        !path.empty() && path.back().is_string() ? path.back().get<std::string>() : "";
    static const std::set<std::string, std::less<>> arrays{"files",
                                                           "added",
                                                           "changed",
                                                           "removed",
                                                           "all",
                                                           "targetDomains",
                                                           "changedAnchors",
                                                           "unclassifiedAnchors",
                                                           "locations",
                                                           "changedFunctions",
                                                           "changedViolations",
                                                           "items",
                                                           "entries",
                                                           "classes"};
    static const std::set<std::string, std::less<>> objects{
        "diff", "anchors", "domain", "quality", "architecture", "dualLayer", "symbol", "source"};
    static const std::set<std::string, std::less<>> numbers{"line", "cyclomatic", "fanIn", "fanOut",
                                                            "threshold"};
    if (arrays.contains(key)) return "array";
    if (objects.contains(key)) return "object";
    if (numbers.contains(key)) return "number";
    if (key == "available") return "boolean";
    if (key == "status") return "'added' | 'deleted' | 'modified'";
    return "string";
}

const Json* find_value(const Json& input, const std::vector<Json>& path) {
    const Json* at = &input;
    for (const Json& part : path) {
        if (part.is_string()) {
            const auto it = at->find(part.get<std::string>());
            if (!at->is_object() || it == at->end()) return nullptr;
            at = &*it;
        } else {
            const auto index = part.get<std::size_t>();
            if (!at->is_array() || index >= at->size()) return nullptr;
            at = &(*at)[index];
        }
    }
    return at;
}

// "<head>N<tail>" の N
std::optional<double> number_between(std::string_view text, std::string_view head,
                                     std::string_view tail) {
    if (!text.starts_with(head) || !text.ends_with(tail) ||
        text.size() <= head.size() + tail.size())
        return std::nullopt;
    text.remove_prefix(head.size());
    text.remove_suffix(tail.size());
    return lapilli::js_math::js_to_number(text);
}

std::vector<std::string> quoted_values(std::string_view text) {
    std::vector<std::string> out;
    for (const std::string& part : lapilli::text::js_split(text, " | "))
        out.push_back(part.size() < 2 ? part : part.substr(1, part.size() - 2));
    return out;
}

Json issue_json(const zod::Issue& issue, const Json& input) {
    const std::string& message = issue.message;
    const Json path(issue.path);
    const std::string_view text = message;
    if (message == "Required") {
        const std::string expected = expected_type(issue.path);
        if (expected.starts_with('\''))
            return {{"expected", expected},
                    {"received", "undefined"},
                    {"code", "invalid_type"},
                    {"path", path},
                    {"message", message}};
        return {{"code", "invalid_type"},
                {"expected", expected},
                {"received", "undefined"},
                {"path", path},
                {"message", message}};
    }
    if (message == "Expected integer, received float")
        return {{"code", "invalid_type"},
                {"expected", "integer"},
                {"received", "float"},
                {"message", message},
                {"path", path}};
    constexpr std::string_view literal = "Invalid literal value, expected ",
                               enumeration = "Invalid enum value. Expected ",
                               discriminator = "Invalid discriminator value. Expected ",
                               received = ", received ";
    if (text.starts_with("Expected ") && text.find(received) != std::string_view::npos) {
        const std::size_t at = text.rfind(received);
        const std::string expected(text.substr(9, at - 9)),
            actual(text.substr(at + received.size()));
        if (expected.starts_with('\''))
            return {{"expected", expected},
                    {"received", actual},
                    {"code", "invalid_type"},
                    {"path", path},
                    {"message", message}};
        return {{"code", "invalid_type"},
                {"expected", expected},
                {"received", actual},
                {"path", path},
                {"message", message}};
    }
    if (text.starts_with(literal)) {
        Json out = Json::object();
        if (const Json* value = find_value(input, issue.path)) out["received"] = *value;
        out["code"] = "invalid_literal";
        out["expected"] = Json::parse(text.substr(literal.size()));
        out["path"] = path;
        out["message"] = message;
        return out;
    }
    if (text.starts_with(enumeration)) {
        const std::size_t at = text.rfind(received);
        const Json* value = find_value(input, issue.path);
        return {
            {"received", value == nullptr ? Json() : *value},
            {"code", "invalid_enum_value"},
            {"options", quoted_values(text.substr(enumeration.size(), at - enumeration.size()))},
            {"path", path},
            {"message", message}};
    }
    if (text.starts_with(discriminator))
        return {{"code", "invalid_union_discriminator"},
                {"options", quoted_values(text.substr(discriminator.size()))},
                {"path", path},
                {"message", message}};
    const auto too_small = [&](double minimum, const char* type) -> Json {
        return {{"code", "too_small"}, {"minimum", minimum}, {"type", type}, {"inclusive", true},
                {"exact", false},      {"message", message}, {"path", path}};
    };
    if (const auto n = number_between(message, "String must contain at least ", " character(s)"))
        return too_small(*n, "string");
    if (const auto n = number_between(message, "Number must be greater than or equal to ", ""))
        return too_small(*n, "number");
    return {{"code", "custom"}, {"message", message}, {"path", path}};
}

} // namespace

std::string zod_error_message(const std::vector<zod::Issue>& issues, const Json& input) {
    Json list = Json::array();
    for (const zod::Issue& issue : issues) list.push_back(issue_json(issue, input));
    return stringify(list, 2);
}

} // namespace augur::authoring
