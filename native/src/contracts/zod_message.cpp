#include "contracts/zod_message.hpp"

#include "support/js_parse.hpp"

#include "lapilli/json.hpp"
#include "lapilli/text.hpp"

#include <map>
#include <optional>
#include <string_view>
#include <vector>

namespace augur::contracts {

namespace {

using zod::Json;

// text が head で始まれば、その後ろ
std::optional<std::string> after(std::string_view text, std::string_view head) {
    if (!text.starts_with(head)) return std::nullopt;
    return std::string(text.substr(head.size()));
}

// "'a' | 'b'" → ["a","b"] (一覧の区切りだけが違う "'a', 'b'" も)
Json quoted_names(std::string_view text, std::string_view separator) {
    Json out = Json::array();
    for (const std::string& name : lapilli::text::js_split(text, separator))
        out.push_back(name.substr(1, name.size() - 2));
    return out;
}

// 値が無いときの文は "Required" だけなので、求めていた型は欄の名前から戻す。
// inject が読む 4 つの形 (契約の宣言・差し込みの設定・fleet・Anatomia の差分) で名前は重ならない
std::string expected_type(const Json& key) {
    static const std::map<std::string, std::string, std::less<>> types{
        {"projects", "array"},
        {"files", "array"},
        {"added", "array"},
        {"changed", "array"},
        {"removed", "array"},
        {"all", "array"},
        {"targetDomains", "array"},
        {"changedAnchors", "array"},
        {"changedFunctions", "array"},
        {"unclassifiedAnchors", "array"},
        {"locations", "array"},
        {"changedViolations", "array"},
        {"diff", "object"},
        {"anchors", "object"},
        {"domain", "object"},
        {"dualLayer", "object"},
        {"quality", "object"},
        {"architecture", "object"},
        {"line", "number"},
        {"cyclomatic", "number"},
        {"fanIn", "number"},
        {"fanOut", "number"},
        {"available", "boolean"},
        {"status", "'added' | 'deleted' | 'modified'"},
    };
    const auto found = key.is_string() ? types.find(key.get<std::string>()) : types.end();
    return found == types.end() ? "string" : found->second;
}

const Json* value_at(const Json& input, const std::vector<Json>& path) {
    const Json* value = &input;
    for (const Json& key : path) {
        if (key.is_string() ? !value->is_object() || !value->contains(key.get<std::string>())
                            : !value->is_array() || key.get<std::size_t>() >= value->size())
            return nullptr;
        value = key.is_string() ? &value->at(key.get<std::string>())
                                : &value->at(key.get<std::size_t>());
    }
    return value;
}

Json bound(std::string_view code, std::string_view name, const std::string& rest,
           std::string_view type) {
    return {
        {"code", code},
        {std::string(name), js_parse(lapilli::text::js_split(rest, " ").front()).value_or(Json())},
        {"type", type},
        {"inclusive", true},
        {"exact", false}};
}

// 欄の並びは zod 3.25 の addIssueToContext と同じ。検査 (min など) の問題だけ、文が位置より先に来る
Json issue_json(const zod::Issue& issue, const Json& input) {
    const std::string& message = issue.message;
    const auto located = [&issue](Json out) {
        out["path"] = issue.path;
        out["message"] = issue.message;
        return out;
    };
    const auto checked = [&issue](Json out) {
        out["message"] = issue.message;
        out["path"] = issue.path;
        return out;
    };
    const auto invalid_type = [](const std::string& expected, const std::string& received) {
        if (expected.starts_with('\'')) // enum だけ並びが違う
            return Json{{"expected", expected}, {"received", received}, {"code", "invalid_type"}};
        return Json{{"code", "invalid_type"}, {"expected", expected}, {"received", received}};
    };
    if (message == "Required")
        return located(invalid_type(expected_type(issue.path.empty() ? Json() : issue.path.back()),
                                    "undefined"));
    if (message == "Expected integer, received float")
        return checked(invalid_type("integer", "float"));
    if (const auto rest = after(message, "Expected ")) {
        const std::size_t split = rest->rfind(", received ");
        return located(invalid_type(rest->substr(0, split), rest->substr(split + 11)));
    }
    if (const auto rest = after(message, "Unrecognized key(s) in object: "))
        return located({{"code", "unrecognized_keys"}, {"keys", quoted_names(*rest, ", ")}});
    if (const auto rest = after(message, "Invalid enum value. Expected ")) {
        const std::size_t split = rest->find(", received '");
        const std::string received = rest->substr(split + 12);
        return located({{"received", received.substr(0, received.size() - 1)},
                        {"code", "invalid_enum_value"},
                        {"options", quoted_names(rest->substr(0, split), " | ")}});
    }
    if (const auto rest = after(message, "Invalid literal value, expected ")) {
        Json out = Json::object();
        if (const Json* received = value_at(input, issue.path)) out["received"] = *received;
        out["code"] = "invalid_literal";
        out["expected"] = js_parse(*rest).value_or(Json());
        return located(std::move(out));
    }
    if (const auto rest = after(message, "String must contain at least "))
        return checked(bound("too_small", "minimum", *rest, "string"));
    if (const auto rest = after(message, "Array must contain at least "))
        return checked(bound("too_small", "minimum", *rest, "array"));
    if (const auto rest = after(message, "Number must be greater than or equal to "))
        return checked(bound("too_small", "minimum", *rest, "number"));
    if (const auto rest = after(message, "Number must be less than or equal to "))
        return checked(bound("too_big", "maximum", *rest, "number"));
    // 自分で足した検査。refine は文が先、superRefine は位置が先
    const Json custom{{"code", "custom"}};
    return message.starts_with("duplicate ") ? located(custom) : checked(custom);
}

} // namespace

std::string zod_message(const std::vector<zod::Issue>& issues, const Json& input) {
    Json out = Json::array();
    for (const zod::Issue& issue : issues) out.push_back(issue_json(issue, input));
    return lapilli::json::stringify(out, 2);
}

} // namespace augur::contracts
