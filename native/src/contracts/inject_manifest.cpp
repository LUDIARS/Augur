#include "contracts/inject_manifest.hpp"

#include "contracts/zod_message.hpp"
#include "support/files.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace augur::contracts {

namespace {

using zod::Json;

const zod::Schema& manifest_schema() {
    using namespace zod;
    static const SchemaPtr instance = [] {
        const SchemaPtr names = array(string()->min(1));
        return SchemaPtr(
            object(
                {
                    {"service", string()->min(1)},
                    {"include", default_(names, Json::array({"src/**/*.ts"}))},
                    {"exclude", default_(names, Json::array())},
                    {"runtime", default_(object({{"autoImport", default_(boolean(), true)},
                                                 {"entrypoints", default_(names, Json::array())}}),
                                         Json::object())},
                    {"rules",
                     default_(record(boolean(), enum_({inject_rules.begin(), inject_rules.end()})),
                              Json::object())},
                    {"importFrom", default_(string()->min(1), "@ludiars/log-weaver")},
                })
                ->strict());
    }();
    return *instance;
}

const zod::Schema& fleet_schema() {
    using namespace zod;
    static const SchemaPtr instance = object({{"projects", array(string()->min(1), 1)}})->strict();
    return *instance;
}

// 型 1 つと、続けてよい数
struct Atom {
    enum class Kind : std::uint8_t { literal, segment, any, folders } kind = Kind::literal;
    char16_t unit = 0;
    bool optional = false;
};

bool line_terminator(char16_t c) {
    return c == u'\n' || c == u'\r' || c == u'\u2028' || c == u'\u2029';
}

// 失敗の文に載せる、Node 版の正規表現
std::string regular_expression(const std::string& pattern) {
    std::string out = "^";
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const std::string_view rest = std::string_view(pattern).substr(i);
        if (rest.starts_with("**/")) {
            out += "(?:.*/)?";
            i += 2;
        } else if (rest.starts_with("**")) {
            out += ".*";
            i += 1;
        } else if (rest.starts_with('*')) {
            out += "[^/]*";
        } else {
            if (std::string_view(".+^${}()|[]\\").find(pattern[i]) != std::string_view::npos)
                out += '\\';
            out += pattern[i];
        }
    }
    return out + "$";
}

Expected<std::vector<Atom>> compile(const std::string& pattern) {
    const std::u16string text = lapilli::text::to_utf16(pattern);
    std::vector<Atom> out;
    // 直前の 1 つに量の指定が何個ついたか。`*` は指定つきで始まり、2 つ目の `?` は意味を変えない
    int quantifiers = 2;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const std::u16string_view rest = std::u16string_view(text).substr(i);
        if (rest.starts_with(u"**/")) {
            out.push_back({Atom::Kind::folders});
            quantifiers = 1;
            i += 2;
        } else if (rest.starts_with(u"**")) {
            out.push_back({Atom::Kind::any});
            quantifiers = 1;
            i += 1;
        } else if (rest.starts_with(u'*')) {
            out.push_back({Atom::Kind::segment});
            quantifiers = 1;
        } else if (rest.starts_with(u'?')) {
            if (quantifiers == 2)
                return Unexpected(failed("Invalid regular expression: /" +
                                         regular_expression(pattern) + "/: Nothing to repeat"));
            if (quantifiers++ == 0) out.back().optional = true;
        } else {
            out.push_back({Atom::Kind::literal, text[i]});
            quantifiers = 0;
        }
    }
    return out;
}

// 前から読み、atoms を何個まで使えば text のここまでに当たるかを全部持って進む
bool matches(std::u16string_view text, const std::vector<Atom>& atoms) {
    // reached[i] = atoms の先頭 i 個で、今の位置までに当たる
    std::vector<bool> reached(atoms.size() + 1, false);
    // folders の「/ で閉じるまで」の途中
    std::vector<bool> inside(atoms.size() + 1, false);
    const auto skip_empty = [&] {
        for (std::size_t i = 0; i < atoms.size(); ++i)
            if (reached[i] && (atoms[i].kind != Atom::Kind::literal || atoms[i].optional))
                reached[i + 1] = true;
    };
    reached[0] = true;
    skip_empty();
    for (const char16_t unit : text) {
        std::vector<bool> next(atoms.size() + 1, false), next_inside(atoms.size() + 1, false);
        for (std::size_t i = 0; i < atoms.size(); ++i) {
            switch (atoms[i].kind) {
                case Atom::Kind::literal:
                    if (reached[i] && atoms[i].unit == unit) next[i + 1] = true;
                    break;
                case Atom::Kind::segment:
                    if (reached[i] && unit != u'/') next[i] = true;
                    break;
                case Atom::Kind::any:
                    if (reached[i] && !line_terminator(unit)) next[i] = true;
                    break;
                case Atom::Kind::folders:
                    if (!reached[i] && !inside[i]) break;
                    if (unit == u'/') next[i + 1] = true;
                    if (!line_terminator(unit)) next_inside[i] = true;
                    break;
            }
        }
        reached = std::move(next);
        inside = std::move(next_inside);
        skip_empty();
    }
    return reached[atoms.size()];
}

} // namespace

Expected<bool> matches_any(std::string_view path, const std::vector<std::string>& patterns) {
    const std::u16string text = lapilli::text::to_utf16(path);
    for (const std::string& pattern : patterns) {
        AUGUR_TRY(const std::vector<Atom> atoms, compile(pattern));
        if (matches(text, atoms)) return true;
    }
    return false;
}

Expected<InjectManifest> load_inject_manifest(const std::string& project_dir) {
    AUGUR_TRY(const Json raw,
              read_json(from_path(to_path(project_dir) / to_path(inject_manifest_name))));
    AUGUR_TRY(const Json value, with_zod_message(parse_with(manifest_schema(), raw), raw));
    return InjectManifest{value.at("service").get<std::string>(),
                          value.at("include").get<std::vector<std::string>>(),
                          value.at("exclude").get<std::vector<std::string>>(),
                          value.at("rules").value(std::string(contract_rule), true)};
}

Expected<std::vector<std::string>> load_fleet(const std::string& path) {
    const std::string full = resolve_path(path);
    AUGUR_TRY(const Json raw, read_json(full));
    AUGUR_TRY(const Json value, with_zod_message(parse_with(fleet_schema(), raw), raw));
    const std::string folder = from_path(to_path(full).parent_path());
    std::vector<std::string> out;
    for (const Json& project : value.at("projects"))
        out.push_back(resolve_path(folder, project.get<std::string>()));
    return out;
}

} // namespace augur::contracts
