// Domain: contract-observation
#include "contracts/events.hpp"

#include "support/ids.hpp"
#include "support/js_parse.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace augur::contracts {

namespace {

using zod::Json;
using Kind = ContractEvent::Kind;

const Json* member(const Json& object, const char* key) {
    const auto found = object.find(key);
    return found == object.end() ? nullptr : &*found;
}

// 空でない文字列だけ
std::optional<std::string> string_of(const Json* value) {
    if (value == nullptr || !value->is_string() || value->get_ref<const std::string&>().empty())
        return std::nullopt;
    return value->get<std::string>();
}

std::optional<Kind> kind_of(const std::string& message) {
    if (message == "contract observed") return Kind::observed;
    if (message == "contract violated") return Kind::violated;
    if (message == "contract predicate threw") return Kind::predicate_threw;
    // Node 版は素のオブジェクトを引くので、Object.prototype の名前の文も「知っている文」になり、
    // 違反に数えられる。同じ数になるように合わせる
    constexpr std::array<std::string_view, 12> inherited{
        "constructor",      "__defineGetter__", "__defineSetter__", "hasOwnProperty",
        "__lookupGetter__", "__lookupSetter__", "isPrototypeOf",    "propertyIsEnumerable",
        "toString",         "valueOf",          "toLocaleString",   "__proto__"};
    if (std::find(inherited.begin(), inherited.end(), message) != inherited.end())
        return Kind::violated;
    return std::nullopt;
}

// 段の名前が無い・知らないときは、文そのものが示す段にする (古い実行時の行も証拠に数える)
std::string phase_of(const Json* value, Kind kind) {
    constexpr std::array<std::string_view, 6> phases{"pre",       "post",      "postThrow",
                                                     "invariant", "predicate", "ok"};
    const std::optional<std::string> phase = string_of(value);
    if (phase && std::find(phases.begin(), phases.end(), *phase) != phases.end()) return *phase;
    if (kind == Kind::observed) return "ok";
    return kind == Kind::predicate_threw ? "predicate" : "post";
}

// ^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d+)?(?:Z|[+-]\d{2}:\d{2})$
bool is_iso_instant(std::string_view text) {
    const auto shaped = [&text](std::string_view shape) {
        if (text.size() < shape.size()) return false;
        for (std::size_t i = 0; i < shape.size(); ++i)
            if (shape[i] == '0' ? text[i] < '0' || text[i] > '9' : text[i] != shape[i])
                return false;
        text.remove_prefix(shape.size());
        return true;
    };
    if (!shaped("0000-00-00T00:00:00")) return false;
    if (text.starts_with('.')) {
        const std::size_t end = text.find_first_not_of("0123456789", 1);
        if (end == 1 || end == std::string_view::npos) return false;
        text.remove_prefix(end);
    }
    return text == "Z" || ((shaped("+00:00") || shaped("-00:00")) && text.empty());
}

// Date#toISOString。4 桁に収まらない年は、符号と 6 桁になる
std::string iso_text(std::int64_t milliseconds) {
    constexpr std::int64_t day = 86'400'000;
    constexpr std::int64_t first = -62'167'219'200'000; // 0000-01-01
    constexpr std::int64_t last = 253'402'300'799'999;  // 9999-12-31
    if (milliseconds >= first && milliseconds <= last) return to_iso(Millis(milliseconds));
    // 400 年ごとに暦が同じなので、4 桁の年へ移してから読む
    constexpr std::int64_t cycle = 146'097 * day;
    std::int64_t cycles = (milliseconds - first) / cycle;
    if (milliseconds < first + cycles * cycle) --cycles;
    const std::string shifted = to_iso(Millis(milliseconds - cycles * cycle));
    std::int64_t year = 0;
    std::from_chars(shifted.data(), shifted.data() + 4, year); // to_iso の先頭 4 文字は年
    year += cycles * 400;
    std::array<char, 16> digits{};
    std::snprintf(digits.data(), digits.size(), "%c%06lld", year < 0 ? '-' : '+',
                  static_cast<long long>(year < 0 ? -year : year));
    return digits.data() + shifted.substr(4);
}

} // namespace

std::optional<std::string> normalize_contract_timestamp(const Json& value) {
    if (value.is_number()) {
        constexpr double limit = 8.64e15; // Date が持てる範囲
        const double number = value.get<double>();
        if (!std::isfinite(number) || std::abs(number) > limit) return std::nullopt;
        return iso_text(static_cast<std::int64_t>(number));
    }
    if (!value.is_string()) return std::nullopt;
    const std::string& text = value.get_ref<const std::string&>();
    Millis at{0};
    if (!is_iso_instant(text) || !parse_iso(text, at)) return std::nullopt;
    return iso_text(at.count());
}

std::optional<ContractEvent> normalize_contract_event(std::string_view line) {
    const std::string text = lapilli::text::js_trim(line);
    if (text.empty()) return std::nullopt;
    const std::optional<Json> record = js_parse(text, nullptr, LoneSurrogates::keep);
    if (!record || !record->is_object()) return std::nullopt;
    const std::optional<Kind> kind = kind_of(string_of(member(*record, "msg")).value_or(""));
    if (!kind) return std::nullopt;
    static const Json nothing = Json::object();
    const Json* found = member(*record, "ctx");
    const Json& context = found != nullptr && found->is_object() ? *found : nothing;
    const std::optional<std::string> contract_id = string_of(member(context, "contract"));
    if (!contract_id) return std::nullopt;

    ContractEvent out;
    out.kind = *kind;
    out.contract_id = *contract_id;
    out.marker_id = string_of(member(context, "id"));
    out.phase = phase_of(member(context, "phase"), *kind);
    out.reason = string_of(member(context, "reason"));
    for (const Json* time :
         {member(context, "observed_at"), member(*record, "time"), member(*record, "ts")})
        if (!out.observed_at && time != nullptr)
            out.observed_at = normalize_contract_timestamp(*time);
    out.where = string_of(member(context, "where"));
    return out;
}

} // namespace augur::contracts
