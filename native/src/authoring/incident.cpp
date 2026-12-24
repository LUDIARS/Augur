// Domain: test-lifecycle
#include "authoring/incident.hpp"

#include "authoring/patterns.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/js_parse.hpp"
#include "support/js_text.hpp"

#include "lapilli/js_math.hpp"
#include "lapilli/ordered.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace augur::authoring {

namespace {

using lapilli::text::js_trim;

std::string excerpt(const std::string& text) { return js_cut(text, 0, 1000); }

std::vector<IncidentAnchor> collapse(std::vector<IncidentAnchor> items) {
    std::set<std::string> seen;
    std::vector<IncidentAnchor> out;
    for (IncidentAnchor& item : items)
        if (seen.insert(item.anchor + "\n" + item.subject.file + "\n" +
                        number_text(item.subject.line))
                .second)
            out.push_back(std::move(item));
    std::stable_sort(out.begin(), out.end(), [](const auto& left, const auto& right) {
        return locale_compare(left.anchor, right.anchor) < 0;
    });
    return out;
}

// --- 場所の読み方 ---

struct Location {
    std::optional<std::string> file, symbol;
    std::optional<double> line;
};

// 末尾の ":<数字>" の位置
std::optional<std::size_t> trailing_number(std::string_view text) {
    std::size_t at = text.size();
    while (at > 0 && is_digit(text[at - 1])) --at;
    if (at == text.size() || at < 2 || text[at - 1] != ':') return std::nullopt;
    return at - 1;
}

// "src/a.ts:10:5#name"、"src/a.ts::name"、"name"
Location parse_location(const std::string& value) {
    Location out;
    std::string_view base = value;
    // /^(.*?)(?:#|::)([^:#]+)$/
    if (const std::size_t mark = base.find_last_of(":#");
        mark != std::string_view::npos && mark + 1 < base.size()) {
        const bool scoped = base[mark] == ':' && mark > 0 && base[mark - 1] == ':';
        if (base[mark] == '#' || scoped) {
            out.symbol = std::string(base.substr(mark + 1));
            base = base.substr(0, scoped ? mark - 1 : mark);
        }
    }
    // /^(.+?):(\d+)(?::\d+)?$/
    if (auto colon = trailing_number(base)) {
        std::size_t end = base.size();
        if (const auto earlier = trailing_number(base.substr(0, *colon))) {
            end = *colon;
            colon = earlier;
        }
        out.line = lapilli::js_math::js_to_number(base.substr(*colon + 1, end - *colon - 1));
        base = base.substr(0, *colon);
    }
    const std::string file = normalize_path(base);
    const std::size_t dot = file.rfind('.');
    const bool has_extension =
        dot != std::string::npos && dot + 1 < file.size() &&
        std::all_of(file.begin() + static_cast<std::ptrdiff_t>(dot) + 1, file.end(),
                    [](char c) { return is_word(c) && c != '_'; });
    if (file.find('/') != std::string::npos || has_extension) out.file = file;
    return out;
}

// anchor・anchorId という名前の文字列を、どの深さからも拾う
void extract_anchors(const Json& value, std::vector<std::string>& out) {
    if (value.is_array())
        for (const Json& child : value) extract_anchors(child, out);
    else if (value.is_object())
        for (const auto& [key, child] : value.items()) {
            if ((key == "anchor" || key == "anchorId") && child.is_string())
                out.push_back(child.get<std::string>());
            else
                extract_anchors(child, out);
        }
}

Expected<std::vector<IncidentAnchor>> resolve_affected(
    const std::string& affected, const IncidentDependencies& dependencies,
    const std::optional<std::string>& marker = std::nullopt) {
    const Location location = parse_location(affected);
    const std::optional<std::string> symbol = location.symbol ? location.symbol : marker;
    std::vector<IncidentAnchor> out;
    if (symbol && !symbol->empty()) {
        AUGUR_TRY(const std::vector<Json> hits, dependencies.find(*symbol));
        for (const Json& hit : hits) {
            const std::string file = normalize_path(text_of(hit, "filePath"));
            if (hit.at("anchor").is_null() || (location.file && file != *location.file)) continue;
            IncidentAnchor item;
            item.anchor = text_of(hit, "anchor");
            item.subject = {text_of(hit, "name"), file, hit.at("startLine").get<double>(),
                            text_of(hit, "signature")};
            out.push_back(std::move(item));
        }
        if (!out.empty()) return out;
    }
    AUGUR_TRY(const Json where, dependencies.where(affected));
    std::vector<std::string> anchors;
    extract_anchors(where, anchors);
    if (anchors.empty())
        return Unexpected(failed("Anatomia could not resolve incident affected site: " + affected));
    for (const std::string& anchor : sorted_unique(anchors)) {
        IncidentAnchor item;
        item.anchor = anchor;
        item.subject = {symbol.value_or(affected), location.file.value_or("incident/unknown"),
                        location.line.value_or(0), std::nullopt};
        out.push_back(std::move(item));
    }
    return out;
}

// --- 前書きのある Markdown ---

struct Field {
    bool list = false;
    std::string text;
    std::vector<std::string> items;
    // 空でない値だけ
    [[nodiscard]] std::vector<std::string> values() const {
        std::vector<std::string> out;
        if (!list && !text.empty()) out.push_back(text);
        for (const std::string& item : items)
            if (!item.empty()) out.push_back(item);
        return out;
    }
};
struct ProblemLog {
    std::map<std::string, Field> fields;
    std::string content;
};

std::string strip_quotes(const std::string& value) {
    const bool quoted = value.size() >= 2 && value.front() == value.back() &&
                        (value.front() == '"' || value.front() == '\'');
    return quoted ? value.substr(1, value.size() - 2) : value;
}

struct Block {
    std::string_view text;
    std::size_t end = 0; // 閉じる --- の後の空白まで読んだ位置
};
// /^---\s*\r?\n([\s\S]*?)\r?\n---\s*\r?\n?/
std::optional<Block> front_block(std::string_view body) {
    if (!body.starts_with("---")) return std::nullopt;
    // \s* は長いほうから試すので、空白の並びの後ろの改行から順に当てる
    for (std::size_t newline = skip_space(body, 3); newline-- > 3;) {
        if (body[newline] != '\n') continue;
        const std::size_t start = newline + 1, close = body.find("\n---", start);
        if (close == std::string_view::npos) continue;
        const std::size_t end = close > start && body[close - 1] == '\r' ? close - 1 : close;
        return Block{body.substr(start, end - start), skip_space(body, close + 4)};
    }
    return std::nullopt;
}

// 行の /^\s*-\s+(.+)$/。先頭と末尾の空白を落とした中身
std::optional<std::string> list_item(const std::string& line) {
    const std::size_t dash = skip_space(line, 0);
    if (dash >= line.size() || line[dash] != '-') return std::nullopt;
    const std::size_t first = space_at(line, dash + 1);
    // 後ろが空白だけのときは、最後の空白が中身に回る
    if (first == 0 || dash + 1 + first >= line.size()) return std::nullopt;
    return js_trim(std::string_view(line).substr(dash + 1));
}

struct KeyValue {
    std::string key, value;
};
// 行の /^([A-Za-z_][\w-]*):\s*(.*)$/
std::optional<KeyValue> key_value(const std::string& line) {
    if (line.empty() || !is_word(line[0]) || is_digit(line[0])) return std::nullopt;
    std::size_t end = 1;
    while (end < line.size() && (is_word(line[end]) || line[end] == '-')) ++end;
    if (end >= line.size() || line[end] != ':') return std::nullopt;
    return KeyValue{line.substr(0, end), js_trim(std::string_view(line).substr(end + 1))};
}

// affected の項目の下に字下げして書いた symbol: / line: を、"file:line#symbol" の形に足す
bool nested_location(const std::string& line, Field& affected) {
    const std::size_t at = skip_space(line, 0);
    if (at == 0) return false;
    const auto pair = key_value(line.substr(at));
    // 値は 1 文字以上 (空白でもよい)
    if (!pair || (pair->key != "symbol" && pair->key != "line") ||
        at + pair->key.size() + 1 >= line.size())
        return false;
    std::string& prior = affected.items.back();
    const std::string value = strip_quotes(pair->value);
    if (pair->key == "symbol") {
        prior += "#" + value;
        return true;
    }
    const std::vector<std::string> parts = lapilli::text::split(prior, '#');
    prior = parts[0] + ":" + value + (parts.size() > 1 ? "#" + parts[1] : "");
    return true;
}

Expected<ProblemLog> parse_problem_log(std::string_view body) {
    const auto block = front_block(body);
    if (!block) return Unexpected(failed("problem log has invalid frontmatter"));
    ProblemLog out;
    std::string current;
    for (const std::string& line : split_lines(block->text)) {
        if (current == "affected") {
            Field& affected = out.fields[current];
            if (!affected.items.empty() && nested_location(line, affected)) continue;
        }
        if (const auto pair = key_value(line)) {
            current = pair->key;
            Field field;
            field.text = strip_quotes(pair->value);
            if (field.text.starts_with('[') && field.text.ends_with(']')) {
                field.list = true;
                const std::string inner =
                    field.text.size() < 2 ? "" : field.text.substr(1, field.text.size() - 2);
                for (const std::string& item : lapilli::text::split(inner, ','))
                    if (std::string value = strip_quotes(js_trim(item)); !value.empty())
                        field.items.push_back(std::move(value));
            }
            out.fields[current] = std::move(field);
            continue;
        }
        const auto item = list_item(line);
        if (!item || current.empty()) continue;
        std::string value = strip_quotes(*item);
        if (current == "affected" && value.starts_with("file:"))
            value = value.substr(skip_space(value, 5));
        Field& field = out.fields[current];
        if (!field.list && !field.text.empty()) field.items.push_back(field.text);
        field.list = true;
        field.items.push_back(std::move(value));
    }
    out.content = js_trim(body.substr(block->end));
    return out;
}

Expected<std::vector<IncidentAnchor>> from_problem_log(const std::string& body,
                                                       const IncidentDependencies& dependencies) {
    AUGUR_TRY(ProblemLog parsed, parse_problem_log(body));
    const auto joined = [&](const char* key) {
        return lapilli::text::js_join(parsed.fields[key].values(), "; ");
    };
    const std::vector<std::string> affected = parsed.fields["affected"].values();
    if (affected.empty())
        return Unexpected(failed("problem log frontmatter must contain affected"));
    const std::string symptoms = joined("symptoms"), root_cause = joined("root_cause");
    std::vector<IncidentAnchor> out;
    for (const std::string& item : affected) {
        AUGUR_TRY(std::vector<IncidentAnchor> found, resolve_affected(item, dependencies));
        for (IncidentAnchor& anchor : found) {
            anchor.log = excerpt(parsed.content.empty() ? symptoms : parsed.content);
            anchor.failure =
                symptoms.empty() ? "The problem log records an operational failure." : symptoms;
            anchor.expected_after_fix =
                root_cause.empty()
                    ? "The affected behavior no longer exhibits the recorded symptoms."
                    : "The affected behavior no longer exhibits the failure after correcting: " +
                          root_cause;
            out.push_back(std::move(anchor));
        }
    }
    return collapse(std::move(out));
}

// --- Vestigium の JSONL ---

// 1 行の形。z.union の誤りは中身を言わず "Invalid input" になる
Expected<Json> parse_marker(const Json& raw) {
    using namespace zod;
    static const SchemaPtr outer =
        object({{"marker", unknown()}, {"site", unknown()}})->passthrough();
    static const SchemaPtr place =
        object({{"file", string()}, {"line", optional(number()->int_()->min(0))}})->passthrough();
    AUGUR_TRY(Json line, parse_with(*outer, raw));
    std::vector<Issue> issues;
    const auto invalid_input = [&](const char* key) {
        issues.push_back({{Json(key)}, "Invalid input"});
    };
    if (!line.contains("marker") || !(line["marker"].is_string() || line["marker"].is_number()))
        invalid_input("marker");
    if (!line.contains("site"))
        invalid_input("site");
    else if (!line["site"].is_string()) {
        const Json site = line["site"];
        const Result parsed = safe_parse(*place, &site);
        const bool number_only = site.is_object() && site.contains("file") &&
                                 site.at("file").is_string() && site.contains("line") &&
                                 site.at("line").is_number();
        if (parsed.success())
            line["site"] = *parsed.data;
        else if (!number_only)
            invalid_input("site");
        else // 数の範囲だけの誤りは、union でもそのまま出る
            for (Issue issue : parsed.issues) {
                issue.path.insert(issue.path.begin(), Json("site"));
                issues.push_back(std::move(issue));
            }
    }
    if (!issues.empty()) return Unexpected(invalid(std::move(issues)));
    return line;
}

std::string site_text(const Json& site) {
    if (site.is_string()) return site.get<std::string>();
    return text_of(site, "file") +
           (site.contains("line") ? ":" + number_text(site.at("line").get<double>()) : "");
}

Expected<std::vector<IncidentAnchor>> from_vestigium(const std::string& body,
                                                     const IncidentDependencies& dependencies) {
    lapilli::OrderedMap<std::string, Json> markers; // 場所ごとに最後の 1 件
    std::size_t number = 0;
    for (const std::string& line : split_lines(body)) {
        if (js_trim(line).empty()) continue;
        ++number;
        std::string why;
        const auto raw = js_parse(line, &why, LoneSurrogates::keep);
        if (!raw)
            return Unexpected(
                failed("Vestigium line " + std::to_string(number) + " is invalid JSON: " + why));
        AUGUR_TRY(Json marker, parse_marker(*raw));
        const std::string site = site_text(marker.at("site"));
        markers.set(site, std::move(marker));
    }
    std::vector<IncidentAnchor> out;
    for (const auto& [site, marker] : markers) {
        const Json& value = marker.at("marker");
        const std::string name =
            value.is_string() ? value.get<std::string>() : number_text(value.get<double>());
        AUGUR_TRY(std::vector<IncidentAnchor> found, resolve_affected(site, dependencies, name));
        for (IncidentAnchor& anchor : found) {
            anchor.log = excerpt(stringify(marker));
            anchor.failure = "Vestigium marker " + name + " occurred at " + site + ".";
            anchor.expected_after_fix =
                "The operation at " + site + " completes without emitting marker " + name + ".";
            out.push_back(std::move(anchor));
        }
    }
    return collapse(std::move(out));
}

// --- 失敗した実行 ---

Expected<std::vector<IncidentAnchor>> from_run(const std::string& run_id,
                                               const IncidentDependencies& dependencies) {
    AUGUR_TRY(const std::optional<RunRecord> run, dependencies.runs.get(run_id));
    if (!run) return Unexpected(failed("incident run not found: " + run_id));
    std::set<std::string> failed_ids;
    std::map<std::string, const Json*> results;
    for (const Json& result : run->at("results")) {
        const std::string id = text_of(result, "testId");
        results[id] = &result;
        if (result.at("status") == "failed" || result.at("status") == "error")
            failed_ids.insert(id);
    }
    if (failed_ids.empty())
        return Unexpected(failed("incident run has no failed tests: " + run_id));
    std::vector<IncidentAnchor> out;
    for (const TestRecord& test : dependencies.registry) {
        const std::string id = text_of(test, "id");
        if (!failed_ids.contains(id)) continue;
        const Json& result = *results.at(id);
        const std::string name = text_of(test, "name");
        for (const std::string& anchor : texts_of(test, "anchors")) {
            IncidentAnchor item;
            item.anchor = anchor;
            item.subject = {name, text_of(test, "file"), 0, std::nullopt};
            item.log = excerpt(result.contains("outputTail") ? text_of(result, "outputTail") : "");
            item.failure = result.contains("failureMessage")
                               ? text_of(result, "failureMessage")
                               : "Registered test " + id + " failed in run " + run_id + ".";
            item.expected_after_fix = "The boundary covered by " + name +
                                      " passes while preserving the previously failing case.";
            item.domains = domains_of(test);
            out.push_back(std::move(item));
        }
    }
    if (out.empty())
        return Unexpected(failed("failed tests in " + run_id + " have no registered anchors"));
    return collapse(std::move(out));
}

} // namespace

Expected<std::vector<IncidentAnchor>> intake_incident(const std::string& reference,
                                                      const IncidentDependencies& dependencies) {
    if (reference.starts_with("run:")) return from_run(reference.substr(4), dependencies);
    AUGUR_TRY(const std::string body, read_text(reference));
    std::string first;
    for (const std::string& line : split_lines(body))
        if (first = js_trim(line); !first.empty()) break;
    return first == "---" ? from_problem_log(body, dependencies)
                          : from_vestigium(body, dependencies);
}

} // namespace augur::authoring
