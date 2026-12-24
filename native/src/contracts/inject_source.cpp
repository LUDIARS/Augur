// Domain: contract-observation
#include "contracts/inject_source.hpp"

#include "contracts/cpp_symbols.hpp"
#include "contracts/inject_manifest.hpp"
#include "contracts/paths.hpp"
#include "support/ids.hpp"

#include "lapilli/json.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace augur::contracts {

namespace {

// 包みの後ろ半分の印と、#include の 2 種類の印。それだけでは点に数えない
constexpr std::string_view end_rule = "contract-end";
constexpr std::string_view predicate_rule = "contract-predicate";
constexpr std::string_view runtime_rule = "import";

constexpr std::u16string_view open_prefix = u" return ::augur::invoke_observed(";

bool bookkeeping(std::string_view rule) {
    return rule == end_rule || rule == predicate_rule || rule == runtime_rule;
}

std::u16string wide(std::string_view text) { return lapilli::text::to_utf16(text); }

std::string marker_text(std::string_view rule, std::string_view id) {
    return "/* augur-inject:" + std::string(rule) + ":" + std::string(id) + " */";
}

// C++ の文字列リテラル
std::string cpp_string(std::string_view value) {
    std::string out = "\"";
    for (const char c : value) {
        if (c == '\\' || c == '"') out += '\\';
        out += c;
    }
    return out + '"';
}

std::size_t line_of(std::u16string_view text, std::size_t position) {
    return 1 + static_cast<std::size_t>(std::count(
                   text.begin(), text.begin() + static_cast<std::ptrdiff_t>(position), u'\n'));
}

struct Candidate {
    InjectionPoint point;
    std::optional<std::size_t> marker; // 差し込み済みなら、その印の位置
    const ContractTarget* target = nullptr;
    CppFunctionSite site;
};

std::vector<Candidate> scan(const std::string& file, std::u16string_view text,
                            const std::vector<Marker>& markers,
                            const std::vector<ContractTarget>& targets) {
    std::vector<Candidate> out;
    for (const ContractTarget& target : targets) {
        if (target.file != normalize_repo_path(file)) continue;
        Candidate candidate;
        candidate.target = &target;
        candidate.point = {std::string(contract_rule),
                           contract_point_id(target),
                           file,
                           1,
                           contract_anchor(target),
                           "unresolved"};
        if (!target.predicate_name) {
            candidate.point.state = "stale-module";
            out.push_back(std::move(candidate));
            continue;
        }
        const CppResolution resolved = resolve_cpp_symbol(text, target.symbol);
        if (resolved.site) {
            candidate.site = *resolved.site;
            candidate.point.line = resolved.site->line;
            // 実行時をヘッダの名前で取り込むので、ヘッダでなければ組み立てられない
            if (is_header_path(target.import_from)) {
                const auto found =
                    std::find_if(markers.begin(), markers.end(), [&](const Marker& marker) {
                        return marker.rule == contract_rule && marker.id == candidate.point.id;
                    });
                if (found != markers.end()) candidate.marker = found->start;
                candidate.point.state = candidate.marker ? "applied" : "pending";
            }
        }
        out.push_back(std::move(candidate));
    }
    return out;
}

struct Edit {
    std::size_t start = 0;
    std::u16string text;
};

// 後ろから差し込む。同じ位置なら、並びの後のものが前に来る
std::u16string splice(std::u16string_view text, std::vector<Edit> edits) {
    std::stable_sort(edits.begin(), edits.end(),
                     [](const Edit& a, const Edit& b) { return a.start > b.start; });
    std::u16string out(text);
    for (const Edit& edit : edits) out.insert(std::min(edit.start, out.size()), edit.text);
    return out;
}

std::string open_fragment(const Candidate& candidate) {
    const ContractTarget& target = *candidate.target;
    const std::string sample =
        target.sample == 1 ? "" : ", " + lapilli::json::number_to_js_string(target.sample);
    return " return ::augur::invoke_observed(::augur::ContractSpec{" +
           cpp_string(target.contract_id) + ", " + cpp_string(candidate.point.id) + ", " +
           cpp_string(candidate.point.file + ":" + std::to_string(candidate.point.line)) + sample +
           "}, " + *target.predicate_name + ", [&]() -> " + candidate.site.return_type + " { " +
           marker_text(contract_rule, candidate.point.id);
}

std::string close_fragment(const Candidate& candidate) {
    std::string out = "}";
    for (const std::string& parameter : candidate.site.parameters) out += ", " + parameter;
    return out + "); " + marker_text(end_rule, candidate.point.id) + " ";
}

bool blank(char16_t c) { return c == u' ' || c == u'\t'; }
bool digit(char16_t c) { return c >= u'0' && c <= u'9'; }
bool letter(char16_t c) {
    return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || c == u'_';
}
// JS の正規表現の ^ と $ (m) が区切りとみなす文字
bool line_terminator(char16_t c) {
    return c == u'\n' || c == u'\r' || c == u'\u2028' || c == u'\u2029';
}

void skip_blanks(std::u16string_view text, std::size_t& at) {
    while (at < text.size() && blank(text[at])) ++at;
}

// 行の頭から ^[ \t]*#[ \t]* を読めたら、その次の位置
std::optional<std::size_t> directive(std::u16string_view text, std::size_t line_start) {
    std::size_t at = line_start;
    skip_blanks(text, at);
    if (at >= text.size() || text[at] != u'#') return std::nullopt;
    ++at;
    skip_blanks(text, at);
    return at;
}

template <class Visit>
void each_line(std::u16string_view text, Visit visit) {
    for (std::size_t start = 0; start <= text.size();) {
        std::size_t end = start;
        while (end < text.size() && !line_terminator(text[end])) ++end;
        visit(start, end);
        start = end + 1;
    }
}

// 最後の #include か #pragma once の行の次。どちらも無ければ 0
std::size_t include_anchor(std::u16string_view text) {
    std::size_t anchor = 0;
    each_line(text, [&](std::size_t start, std::size_t end) {
        const auto name = directive(text, start);
        if (!name) return;
        std::size_t at = *name;
        if (text.substr(at).starts_with(u"include")) {
            at += 7;
        } else if (text.substr(at).starts_with(u"pragma")) {
            const std::size_t space = at + 6;
            at = space;
            skip_blanks(text, at);
            if (at == space || !text.substr(at).starts_with(u"once")) return;
            at += 4;
        } else {
            return;
        }
        if (at < text.size() && (letter(text[at]) || digit(text[at]))) return; // \b
        // CR だけの改行でも 2 つ進む (Node 版と同じ)
        anchor = end;
        if (end < text.size() && text[end] == u'\r') anchor = end + 2;
        if (end < text.size() && text[end] == u'\n') anchor = end + 1;
    });
    return anchor;
}

bool has_include(std::u16string_view text, const std::string& path) {
    const std::u16string wanted = wide(path);
    bool found = false;
    each_line(text, [&](std::size_t start, std::size_t) {
        const auto name = directive(text, start);
        if (!name || !text.substr(*name).starts_with(u"include")) return;
        std::size_t at = *name + 7;
        skip_blanks(text, at);
        if (at >= text.size() || (text[at] != u'"' && text[at] != u'<')) return;
        const std::u16string_view rest = text.substr(at + 1);
        found = found || (rest.starts_with(wanted) && rest.size() > wanted.size() &&
                          (rest[wanted.size()] == u'"' || rest[wanted.size()] == u'>'));
    });
    return found;
}

std::optional<Edit> include_edit(const std::string& file, std::u16string_view text,
                                 const std::vector<Candidate>& pending) {
    const bool crlf = text.find(u"\r\n") != std::u16string_view::npos;
    const std::string newline = crlf ? "\r\n" : "\n";
    const auto line = [&](const std::string& path, std::string_view rule, std::string_view anchor) {
        return "#include " + cpp_string(path) + " " +
               marker_text(rule, point_id(rule, file, anchor)) + newline;
    };
    std::string lines;
    std::set<std::string> seen;
    for (const Candidate& candidate : pending) {
        const std::string header = relative_from_file(file, candidate.target->module);
        if (seen.contains(header) || has_include(text, header)) continue;
        seen.insert(header);
        lines += line(header, predicate_rule, candidate.target->contract_id);
    }
    const std::string& runtime = pending.front().target->import_from;
    if (!has_include(text, runtime)) lines = line(runtime, runtime_rule, runtime) + lines;
    if (lines.empty()) return std::nullopt;
    const std::size_t anchor = include_anchor(text);
    // 最後の #include に改行が無ければ、先に足す
    if (anchor > 0 && (anchor > text.size() || text[anchor - 1] != u'\n')) lines = newline + lines;
    return Edit{anchor, wide(lines)};
}

std::size_t line_start(std::u16string_view text, std::size_t index) {
    const std::size_t newline =
        index == 0 ? std::u16string_view::npos : text.rfind(u'\n', index - 1);
    return newline == std::u16string_view::npos ? 0 : newline + 1;
}

// ^\}(?:, [A-Za-z_]\w*(?:, [A-Za-z_]\w*)*)?\); $
bool closes_wrap(std::u16string_view text) {
    if (!text.starts_with(u'}')) return false;
    text.remove_prefix(1);
    while (text.starts_with(u", ")) {
        text.remove_prefix(2);
        if (text.empty() || !letter(text.front())) return false;
        while (!text.empty() && (letter(text.front()) || digit(text.front())))
            text.remove_prefix(1);
    }
    return text == u"); ";
}

struct Range {
    std::size_t start = 0, end = 0;
};

// 印 1 つが指す、差し込んだ範囲。形が崩れていれば空
std::optional<Range> fragment_of(std::u16string_view text, const Marker& marker) {
    if (marker.rule == contract_rule) {
        const std::size_t start = text.rfind(open_prefix, marker.start);
        if (start == std::u16string_view::npos ||
            text.substr(start, marker.start - start).find(u'\n') != std::u16string_view::npos)
            return std::nullopt;
        return Range{start, marker.end};
    }
    const std::size_t from = line_start(text, marker.start);
    if (marker.rule == end_rule) {
        for (std::size_t at = marker.start; at-- > from;)
            if (closes_wrap(text.substr(at, marker.start - at)))
                return Range{at, marker.end + (text.substr(marker.end).starts_with(u' ') ? 1 : 0)};
        return std::nullopt;
    }
    // ^#include "[^"\n]+" $
    constexpr std::u16string_view head = u"#include \"";
    const std::u16string_view line = text.substr(from, marker.start - from);
    if (!line.starts_with(head) || line.find(u'"', head.size()) != line.size() - 2 ||
        line.size() < head.size() + 3 || !line.ends_with(u"\" "))
        return std::nullopt;
    std::size_t end = marker.end;
    if (end < text.size() && text[end] == u'\r') ++end;
    if (end < text.size() && text[end] == u'\n') ++end;
    return Range{from, end};
}

} // namespace

std::vector<Marker> find_markers(std::u16string_view text) {
    constexpr std::u16string_view prefix = u"/* augur-inject:";
    constexpr std::size_t id_length = 8;
    std::vector<Marker> out;
    std::size_t from = 0;
    for (std::size_t start = text.find(prefix); start != std::u16string_view::npos;
         start = text.find(prefix, from)) {
        from = start + 1;
        std::size_t at = start + prefix.size();
        const auto take = [&](auto accepts) {
            const std::size_t begin = at;
            while (at < text.size() && accepts(text[at])) ++at;
            return lapilli::text::to_utf8(text.substr(begin, at - begin));
        };
        std::string rule = take([](char16_t c) { return (c >= u'a' && c <= u'z') || c == u'-'; });
        if (rule.empty() || at >= text.size() || text[at] != u':') continue;
        ++at;
        std::string id = take([](char16_t c) { return digit(c) || (c >= u'a' && c <= u'f'); });
        if (id.size() != id_length || !text.substr(at).starts_with(u" */")) continue;
        from = at + 3;
        out.push_back({std::move(rule), std::move(id), start, from});
    }
    return out;
}

std::string point_id(std::string_view rule, std::string_view file, std::string_view anchor) {
    std::string key(rule);
    key += '|';
    key += file;
    key += '|';
    key += anchor;
    key += "|0"; // 同じ目印の何番目か。契約の差し込みではいつも 0
    return sha256_hex(key).substr(0, 8);
}

std::string contract_point_id(const ContractTarget& target) {
    return point_id(contract_rule, target.file, target.symbol + '\0' + target.contract_id);
}

std::string contract_anchor(const ContractTarget& target) {
    return target.symbol + " (" + target.contract_id + ")";
}

std::vector<InjectionPoint> check_source(const std::string& file, std::u16string_view text,
                                         const std::vector<ContractTarget>& targets) {
    const std::vector<Marker> markers = find_markers(text);
    std::vector<InjectionPoint> out;
    std::set<std::size_t> claimed;
    for (Candidate& candidate : scan(file, text, markers, targets)) {
        if (candidate.marker) claimed.insert(*candidate.marker);
        out.push_back(std::move(candidate.point));
    }
    const auto orphan = [&](const Marker& marker, const char* why) {
        out.push_back({marker.rule, marker.id, file, line_of(text, marker.start), why, "orphaned"});
    };
    bool any_rule = false;
    for (const Marker& marker : markers) {
        if (bookkeeping(marker.rule)) continue;
        any_rule = true;
        if (!claimed.contains(marker.start)) orphan(marker, "(marker present, anchor gone)");
    }
    if (!any_rule)
        for (const Marker& marker : markers) orphan(marker, "(import with no remaining fragments)");
    return out;
}

std::optional<std::u16string> apply_contracts(const std::string& file, std::u16string_view text,
                                              const std::vector<ContractTarget>& targets) {
    std::vector<Candidate> pending = scan(file, text, find_markers(text), targets);
    std::erase_if(pending, [](const Candidate& item) { return item.point.state != "pending"; });
    if (pending.empty()) return std::nullopt;
    std::vector<Edit> edits;
    for (const Candidate& candidate : pending) {
        edits.push_back({candidate.site.body_open, wide(open_fragment(candidate))});
        edits.push_back({candidate.site.body_close, wide(close_fragment(candidate))});
    }
    if (auto include = include_edit(file, text, pending)) edits.push_back(std::move(*include));
    return splice(text, std::move(edits));
}

std::optional<std::u16string> remove_contracts(std::u16string_view text) {
    std::vector<Marker> markers = find_markers(text);
    std::erase_if(markers, [](const Marker& marker) {
        return marker.rule != contract_rule && !bookkeeping(marker.rule);
    });
    if (markers.empty()) return std::nullopt;
    std::u16string out(text);
    // 後ろから外せば、手前の位置は変わらない。形の崩れた所は印だけを消す
    for (auto marker = markers.rbegin(); marker != markers.rend(); ++marker) {
        const Range range = fragment_of(out, *marker).value_or(Range{marker->start, marker->end});
        out.erase(range.start, range.end - range.start);
    }
    return out;
}

} // namespace augur::contracts
