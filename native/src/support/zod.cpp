// Domain: native-foundation
#include "support/zod.hpp"

#include "support/js_text.hpp"

#include "lapilli/text.hpp"
#include "lapilli/url.hpp"

#include <algorithm>
#include <cmath>

namespace augur::zod {

namespace {

std::string js_number(double n) { return lapilli::json::number_to_js_string(n); }

std::string join_values(const std::vector<std::string>& values,
                        std::string_view separator = " | ") {
    std::string out;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i) out += separator;
        out += "'" + values[i] + "'";
    }
    return out;
}

// zod 3 の datetimeRegex: 日付は暦どおり (2月は閏年だけ29日)、秒は省けない版と省ける版があり 3.24
// 以降は省ける、小数は何桁でも
bool is_utc_datetime(const std::string& s) {
    std::size_t at = 0;
    const auto digits = [&](std::size_t count, int& out) {
        out = 0;
        for (std::size_t i = 0; i < count; ++i, ++at) {
            if (at >= s.size() || s[at] < '0' || s[at] > '9') return false;
            out = out * 10 + (s[at] - '0');
        }
        return true;
    };
    const auto literal = [&](char c) { return at < s.size() && s[at] == c && (++at, true); };
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (!digits(4, year) || !literal('-') || !digits(2, month) || !literal('-') ||
        !digits(2, day) || !literal('T'))
        return false;
    constexpr int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return false;
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (day < 1 || day > lengths[month - 1] + (month == 2 && leap ? 1 : 0)) return false;
    if (!digits(2, hour) || !literal(':') || !digits(2, minute) || hour > 23 || minute > 59)
        return false;
    if (literal(':')) {
        if (!digits(2, second) || second > 59) return false;
        if (literal('.')) {
            const std::size_t start = at;
            while (at < s.size() && s[at] >= '0' && s[at] <= '9') ++at;
            if (at == start) return false;
        }
    }
    return literal('Z') && at == s.size();
}

std::string type_message(const std::string& expected, const std::string& received) {
    return received == "undefined" ? "Required" : "Expected " + expected + ", received " + received;
}

void invalid_type(Context& ctx, const std::string& expected, const Json* value) {
    const std::string received = parsed_type(value);
    ctx.add_located(type_message(expected, received),
                    {{"code", "invalid_type"}, {"expected", expected}, {"received", received}});
    ctx.abort();
}

// 長さと大きさの検査の欄。name は minimum か maximum
Json bound(const char* name, double value, const char* type, bool inclusive = true,
           bool exact = false) {
    return {{"code", std::string_view(name) == "minimum" ? "too_small" : "too_big"},
            {name, value},
            {"type", type},
            {"inclusive", inclusive},
            {"exact", exact}};
}

class BooleanSchema : public Schema {
public:
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        if (!value || !value->is_boolean()) {
            invalid_type(ctx, "boolean", value);
            return std::nullopt;
        }
        return *value;
    }
};

class UnknownSchema : public Schema {
public:
    std::optional<Json> parse(const Json* value, Context&) const override {
        if (!value) return std::nullopt;
        return *value;
    }
};

// z.record(key, value): key の指定があれば値の前に検査する。
//   出力の組み立て (mergeObjectSync) は "__proto__" のキーを捨てる
class RecordSchema : public Schema {
public:
    RecordSchema(SchemaPtr value, SchemaPtr key) : value_(std::move(value)), key_(std::move(key)) {}
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        if (!value || !value->is_object()) {
            invalid_type(ctx, "object", value);
            return std::nullopt;
        }
        Json out = Json::object();
        for (const auto& [key, item] : value->items()) {
            ctx.push(Json(key));
            if (key_) {
                const Json name(key);
                key_->parse(&name, ctx);
            }
            auto parsed = value_->parse(&item, ctx);
            ctx.pop();
            if (key != "__proto__" && parsed) out[key] = std::move(*parsed);
        }
        return out;
    }

private:
    SchemaPtr value_, key_;
};

class EnumSchema : public Schema {
public:
    explicit EnumSchema(std::vector<std::string> values) : values_(std::move(values)) {}
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        if (!value || !value->is_string()) {
            const std::string expected = join_values(values_), received = parsed_type(value);
            ctx.add_located(
                type_message(expected, received),
                {{"expected", expected}, {"received", received}, {"code", "invalid_type"}});
            ctx.abort();
            return std::nullopt;
        }
        const std::string s = value->get<std::string>();
        for (const std::string& v : values_)
            if (v == s) return *value;
        ctx.add_located(
            "Invalid enum value. Expected " + join_values(values_) + ", received '" + s + "'",
            {{"received", s}, {"code", "invalid_enum_value"}, {"options", values_}});
        ctx.abort();
        return std::nullopt;
    }

private:
    std::vector<std::string> values_;
};

class ArraySchema : public Schema {
public:
    ArraySchema(SchemaPtr element, std::optional<double> min, std::optional<double> max,
                std::optional<double> length)
        : element_(std::move(element)), min_(min), max_(max), length_(length) {}
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        if (!value || !value->is_array()) {
            invalid_type(ctx, "array", value);
            return std::nullopt;
        }
        const double n = static_cast<double>(value->size());
        // ZodArray: 長さの検査を先に、それから要素
        if (length_ && n != *length_)
            ctx.add("Array must contain exactly " + js_number(*length_) + " element(s)",
                    bound(n < *length_ ? "minimum" : "maximum", *length_, "array", true, true));
        if (min_ && n < *min_)
            ctx.add("Array must contain at least " + js_number(*min_) + " element(s)",
                    bound("minimum", *min_, "array"));
        if (max_ && n > *max_)
            ctx.add("Array must contain at most " + js_number(*max_) + " element(s)",
                    bound("maximum", *max_, "array"));
        Json out = Json::array();
        for (std::size_t i = 0; i < value->size(); ++i) {
            ctx.push(Json(i));
            auto item = element_->parse(&(*value)[i], ctx);
            ctx.pop();
            out.push_back(item ? std::move(*item) : Json(nullptr));
        }
        return out;
    }

private:
    SchemaPtr element_;
    std::optional<double> min_, max_, length_;
};

class LiteralSchema : public Schema {
public:
    explicit LiteralSchema(Json value) : value_(std::move(value)) {}
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        if (!value || *value != value_) {
            Json fields = Json::object();
            if (value) fields["received"] = *value;
            fields["code"] = "invalid_literal";
            fields["expected"] = value_;
            ctx.add_located("Invalid literal value, expected " + lapilli::json::stringify(value_),
                            std::move(fields));
            ctx.abort();
            return std::nullopt;
        }
        return *value;
    }

private:
    Json value_;
};

class DiscriminatedUnionSchema : public Schema {
public:
    DiscriminatedUnionSchema(std::string key,
                             std::vector<std::pair<std::string, SchemaPtr>> options)
        : key_(std::move(key)), options_(std::move(options)) {}
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        if (!value || !value->is_object()) {
            invalid_type(ctx, "object", value);
            return std::nullopt;
        }
        const auto it = value->find(key_);
        if (it != value->end() && it->is_string()) {
            for (const auto& [name, option] : options_)
                if (name == it->get<std::string>()) return option->parse(value, ctx);
        }
        std::vector<std::string> names;
        for (const auto& option : options_) names.push_back(option.first);
        ctx.push(Json(key_));
        ctx.add_located("Invalid discriminator value. Expected " + join_values(names),
                        {{"code", "invalid_union_discriminator"}, {"options", names}});
        ctx.pop();
        ctx.abort();
        return std::nullopt;
    }

private:
    std::string key_;
    std::vector<std::pair<std::string, SchemaPtr>> options_;
};

// ZodIssue 1 件。message の位置は Issue::message_first のとおり
Json issue_json(const Issue& issue) {
    Json item = issue.fields;
    if (issue.message_first) item["message"] = issue.message;
    item["path"] = issue.path;
    if (!issue.message_first) item["message"] = issue.message;
    return item;
}

class UnionSchema : public Schema {
public:
    explicit UnionSchema(std::vector<SchemaPtr> options) : options_(std::move(options)) {}
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        // ZodUnion: 問題の無い最初の選択肢、無ければ検査だけ落ちた (dirty) 最初の選択肢
        std::optional<std::pair<Context, std::optional<Json>>> dirty;
        Json errors = Json::array();
        for (const SchemaPtr& option : options_) {
            Context child(ctx.path());
            auto out = option->parse(value, child);
            if (child.issues().empty()) return out;
            if (!child.aborted() && !dirty) dirty.emplace(child, out);
            Json issues = Json::array();
            for (const Issue& issue : child.issues()) issues.push_back(issue_json(issue));
            errors.push_back(Json{{"issues", std::move(issues)}, {"name", "ZodError"}});
        }
        if (dirty) {
            ctx.append(dirty->first);
            return dirty->second;
        }
        ctx.add_located("Invalid input",
                        {{"code", "invalid_union"}, {"unionErrors", std::move(errors)}});
        ctx.abort();
        return std::nullopt;
    }

private:
    std::vector<SchemaPtr> options_;
};

class SuperRefineSchema : public Schema {
public:
    SuperRefineSchema(SchemaPtr inner, std::function<void(const Json&, Context&)> fn)
        : inner_(std::move(inner)), fn_(std::move(fn)) {}
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        Context child(ctx.path());
        auto out = inner_->parse(value, child);
        ctx.append(child);
        if (child.aborted()) {
            ctx.abort();
            return out;
        }
        if (out) fn_(*out, ctx);
        return out;
    }

private:
    SchemaPtr inner_;
    std::function<void(const Json&, Context&)> fn_;
};

class DefaultSchema : public Schema {
public:
    DefaultSchema(SchemaPtr inner, Json value)
        : inner_(std::move(inner)), value_(std::move(value)) {}
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        return inner_->parse(value ? value : &value_, ctx);
    }

private:
    SchemaPtr inner_;
    Json value_;
};

class OptionalSchema : public Schema {
public:
    explicit OptionalSchema(SchemaPtr inner) : inner_(std::move(inner)) {}
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        if (!value) return std::nullopt;
        return inner_->parse(value, ctx);
    }

private:
    SchemaPtr inner_;
};

class NullableSchema : public Schema {
public:
    explicit NullableSchema(SchemaPtr inner) : inner_(std::move(inner)) {}
    std::optional<Json> parse(const Json* value, Context& ctx) const override {
        if (value && value->is_null()) return Json(nullptr);
        return inner_->parse(value, ctx);
    }

private:
    SchemaPtr inner_;
};

} // namespace

std::string error_message(const std::vector<Issue>& issues) {
    Json list = Json::array();
    for (const Issue& issue : issues) list.push_back(issue_json(issue));
    return stringify(list, 2);
}

std::string parsed_type(const Json* value) {
    if (!value) return "undefined";
    switch (value->type()) {
        case Json::value_t::string: return "string";
        case Json::value_t::boolean: return "boolean";
        case Json::value_t::null: return "null";
        case Json::value_t::array: return "array";
        case Json::value_t::object: return "object";
        case Json::value_t::number_float:
            return std::isnan(value->get<double>()) ? "nan" : "number";
        case Json::value_t::number_integer:
        case Json::value_t::number_unsigned: return "number";
        default: return "unknown";
    }
}

//--- string ---

std::shared_ptr<StringSchema> StringSchema::with(Check check) const {
    auto next = std::make_shared<StringSchema>(*this);
    next->checks_.push_back(std::move(check));
    return next;
}
std::shared_ptr<StringSchema> StringSchema::trim() const {
    return with({Check::trim, 0, {}, {}, {}});
}
std::shared_ptr<StringSchema> StringSchema::min(double n) const {
    return with({Check::min, n, {}, {}, bound("minimum", n, "string")});
}
std::shared_ptr<StringSchema> StringSchema::max(double n) const {
    return with({Check::max, n, {}, {}, bound("maximum", n, "string")});
}
std::shared_ptr<StringSchema> StringSchema::regex(std::function<bool(const std::string&)> test,
                                                  std::string message) const {
    return with({Check::test,
                 0,
                 std::move(test),
                 std::move(message),
                 {{"validation", "regex"}, {"code", "invalid_string"}}});
}

std::shared_ptr<StringSchema> StringSchema::starts_with(std::string prefix) const {
    std::string message = "Invalid input: must start with \"" + prefix + "\"";
    Json fields{{"code", "invalid_string"}, {"validation", {{"startsWith", prefix}}}};
    return with(
        {Check::test, 0,
         [prefix = std::move(prefix)](const std::string& s) { return s.starts_with(prefix); },
         std::move(message), std::move(fields)});
}
std::shared_ptr<StringSchema> StringSchema::datetime() const {
    return with({Check::test,
                 0,
                 is_utc_datetime,
                 "Invalid datetime",
                 {{"code", "invalid_string"}, {"validation", "datetime"}}});
}
std::shared_ptr<StringSchema> StringSchema::url() const {
    return with({Check::test,
                 0,
                 [](const std::string& s) { return lapilli::url::parse(s).has_value(); },
                 "Invalid url",
                 {{"validation", "url"}, {"code", "invalid_string"}}});
}

std::optional<Json> StringSchema::parse(const Json* value, Context& ctx) const {
    if (!value || !value->is_string()) {
        invalid_type(ctx, "string", value);
        return std::nullopt;
    }
    std::string s = value->get<std::string>();
    for (const Check& check : checks_) {
        switch (check.kind) {
            case Check::trim: s = lapilli::text::js_trim(s); break;
            case Check::min:
                if (static_cast<double>(js_length(s)) < check.value)
                    ctx.add(
                        "String must contain at least " + js_number(check.value) + " character(s)",
                        check.fields);
                break;
            case Check::max:
                if (static_cast<double>(js_length(s)) > check.value)
                    ctx.add(
                        "String must contain at most " + js_number(check.value) + " character(s)",
                        check.fields);
                break;
            case Check::test:
                if (!check.test_value(s)) ctx.add(check.message, check.fields);
                break;
        }
    }
    return Json(s);
}

//--- number ---

std::shared_ptr<NumberSchema> NumberSchema::with(Check check) const {
    auto next = std::make_shared<NumberSchema>(*this);
    next->checks_.push_back(check);
    return next;
}
std::shared_ptr<NumberSchema> NumberSchema::int_() const { return with({Check::integer}); }
std::shared_ptr<NumberSchema> NumberSchema::positive() const {
    return with({Check::min, 0, false});
}
std::shared_ptr<NumberSchema> NumberSchema::min(double n) const {
    return with({Check::min, n, true});
}
std::shared_ptr<NumberSchema> NumberSchema::max(double n) const {
    return with({Check::max, n, true});
}
std::shared_ptr<NumberSchema> NumberSchema::finite() const { return with({Check::finite}); }

std::optional<Json> NumberSchema::parse(const Json* value, Context& ctx) const {
    if (!value || !value->is_number() || parsed_type(value) != "number") {
        invalid_type(ctx, "number", value);
        return std::nullopt;
    }
    const double n = lapilli::json::js_number_value(*value);
    for (const Check& check : checks_) {
        switch (check.kind) {
            case Check::integer:
                // Number.isInteger
                if (!std::isfinite(n) || std::trunc(n) != n)
                    ctx.add(
                        "Expected integer, received float",
                        {{"code", "invalid_type"}, {"expected", "integer"}, {"received", "float"}});
                break;
            case Check::min:
                if (check.inclusive ? n < check.value : n <= check.value)
                    ctx.add(std::string("Number must be ") +
                                (check.inclusive ? "greater than or equal to " : "greater than ") +
                                js_number(check.value),
                            bound("minimum", check.value, "number", check.inclusive));
                break;
            case Check::max:
                if (check.inclusive ? n > check.value : n >= check.value)
                    ctx.add(std::string("Number must be ") +
                                (check.inclusive ? "less than or equal to " : "less than ") +
                                js_number(check.value),
                            bound("maximum", check.value, "number", check.inclusive));
                break;
            case Check::finite:
                if (!std::isfinite(n)) ctx.add("Number must be finite", {{"code", "not_finite"}});
                break;
        }
    }
    return *value;
}

//--- object ---

std::shared_ptr<ObjectSchema> ObjectSchema::strict() const {
    auto next = std::make_shared<ObjectSchema>(shape_);
    next->unknown_ = Unknown::strict;
    return next;
}

std::shared_ptr<ObjectSchema> ObjectSchema::passthrough() const {
    auto next = std::make_shared<ObjectSchema>(shape_);
    next->unknown_ = Unknown::passthrough;
    return next;
}

std::optional<Json> ObjectSchema::parse(const Json* value, Context& ctx) const {
    if (!value || !value->is_object()) {
        invalid_type(ctx, "object", value);
        return std::nullopt;
    }
    // 知らないキーは捨てる (strip)。出力のキーは定義の順で、入力にあったものだけ
    Json out = Json::object();
    for (const auto& [key, schema] : shape_) {
        const auto it = value->find(key);
        const Json* item = it == value->end() ? nullptr : &*it;
        ctx.push(Json(key));
        auto parsed = schema->parse(item, ctx);
        ctx.pop();
        if (parsed || item) out[key] = parsed ? std::move(*parsed) : Json(nullptr);
    }
    if (unknown_ == Unknown::strip) return out;
    std::vector<std::string> keys;
    for (auto it = value->begin(); it != value->end(); ++it) {
        const bool known = std::any_of(shape_.begin(), shape_.end(),
                                       [&](const auto& item) { return item.first == it.key(); });
        if (known) continue;
        if (unknown_ == Unknown::passthrough)
            out[it.key()] = it.value();
        else
            keys.push_back(it.key());
    }
    if (!keys.empty())
        ctx.add_located("Unrecognized key(s) in object: " + join_values(keys, ", "),
                        {{"code", "unrecognized_keys"}, {"keys", keys}});
    return out;
}

//--- 組み立て ---

std::shared_ptr<StringSchema> string() { return std::make_shared<StringSchema>(); }
std::shared_ptr<NumberSchema> number() { return std::make_shared<NumberSchema>(); }
SchemaPtr boolean() { return std::make_shared<BooleanSchema>(); }
SchemaPtr unknown() { return std::make_shared<UnknownSchema>(); }
SchemaPtr record(SchemaPtr value, SchemaPtr key) {
    return std::make_shared<RecordSchema>(std::move(value), std::move(key));
}
SchemaPtr enum_(std::vector<std::string> values) {
    return std::make_shared<EnumSchema>(std::move(values));
}
SchemaPtr array(SchemaPtr element, std::optional<double> min, std::optional<double> max,
                std::optional<double> length) {
    return std::make_shared<ArraySchema>(std::move(element), min, max, length);
}
std::shared_ptr<ObjectSchema> object(ObjectSchema::Shape shape) {
    return std::make_shared<ObjectSchema>(std::move(shape));
}
SchemaPtr super_refine(SchemaPtr inner, std::function<void(const Json&, Context&)> fn) {
    return std::make_shared<SuperRefineSchema>(std::move(inner), std::move(fn));
}
SchemaPtr refine(SchemaPtr inner, std::function<bool(const Json&)> test, std::string message) {
    return super_refine(std::move(inner), [test = std::move(test), message = std::move(message)](
                                              const Json& value, Context& ctx) {
        if (!test(value)) ctx.add(message);
    });
}
SchemaPtr default_(SchemaPtr inner, Json value) {
    return std::make_shared<DefaultSchema>(std::move(inner), std::move(value));
}
SchemaPtr literal(Json value) { return std::make_shared<LiteralSchema>(std::move(value)); }
SchemaPtr discriminated_union(std::string key,
                              std::vector<std::pair<std::string, SchemaPtr>> options) {
    return std::make_shared<DiscriminatedUnionSchema>(std::move(key), std::move(options));
}
SchemaPtr union_(std::vector<SchemaPtr> options) {
    return std::make_shared<UnionSchema>(std::move(options));
}
SchemaPtr optional(SchemaPtr inner) { return std::make_shared<OptionalSchema>(std::move(inner)); }
SchemaPtr nullable(SchemaPtr inner) { return std::make_shared<NullableSchema>(std::move(inner)); }

Result safe_parse(const Schema& schema, const Json* value) {
    Context ctx;
    auto data = schema.parse(value, ctx);
    Result result;
    result.issues = ctx.issues();
    if (result.issues.empty()) result.data = data ? std::move(*data) : Json(nullptr);
    return result;
}

} // namespace augur::zod
