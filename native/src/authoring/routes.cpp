// Domain: test-lifecycle
#include "authoring/routes.hpp"

#include "authoring/patterns.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <set>

namespace augur::authoring {

namespace {

constexpr std::array<std::string_view, 8> verbs{"GET",    "POST",    "PUT",  "PATCH",
                                                "DELETE", "OPTIONS", "HEAD", "ALL"};
constexpr std::string_view arrow = "\xE2\x86\x92"; // →

struct Shape {
    std::string method, path;
};

// /^(GET|…|ALL)\s+(\S*)\s+→/
std::optional<Shape> shape_from_reason(std::string_view reason) {
    for (const std::string_view verb : verbs) {
        if (!reason.starts_with(verb)) continue;
        const std::size_t start = skip_space(reason, verb.size());
        if (start == verb.size()) continue;
        const std::size_t end = skip_non_space(reason, start);
        const std::size_t after = skip_space(reason, end);
        if (after > end && at_word(reason, after, arrow))
            return Shape{std::string(verb), std::string(reason.substr(start, end - start))};
        // 空のパス: 動詞と → の間に空白が 2 つ以上
        const bool wide = start > verb.size() + space_at(reason, verb.size());
        if (wide && at_word(reason, start, arrow)) return Shape{std::string(verb), ""};
    }
    return std::nullopt;
}

// 末尾の .js .jsx .ts .tsx の前まで。違えば空
std::optional<std::string_view> without_script_extension(std::string_view file) {
    if (file.ends_with('x')) file.remove_suffix(1);
    if (!file.ends_with(".js") && !file.ends_with(".ts")) return std::nullopt;
    return file.substr(0, file.size() - 3);
}

// (?:^|\/)<folder>\/ の後ろの位置を、左から順に
std::vector<std::size_t> after_folder(std::string_view file, std::string_view folder) {
    std::vector<std::size_t> out;
    for (std::size_t at = 0; (at = file.find(folder, at)) != std::string_view::npos; ++at)
        if (at == 0 || file[at - 1] == '/') out.push_back(at + folder.size());
    return out;
}

// /(?:^|\/)app\/(.*)\/route\.[jt]sx?$/
std::optional<std::string> next_app_path(std::string_view file) {
    const auto stem = without_script_extension(file);
    if (!stem || !stem->ends_with("/route")) return std::nullopt;
    const std::size_t end = stem->size() - 6;
    for (const std::size_t start : after_folder(file, "app/")) {
        if (start > end) break;
        std::vector<std::string> segments =
            lapilli::text::split(file.substr(start, end - start), '/');
        // (名前) の区切りはパスに出ない
        std::erase_if(segments, [](const std::string& segment) {
            return segment.size() >= 2 && segment.starts_with('(') && segment.ends_with(')');
        });
        return "/" + lapilli::text::js_join(segments, "/");
    }
    return std::nullopt;
}

// /(?:^|\/)pages\/(api\/.+)\.[jt]sx?$/
std::optional<std::string> next_api_path(std::string_view file) {
    const auto stem = without_script_extension(file);
    if (!stem) return std::nullopt;
    for (const std::size_t start : after_folder(file, "pages/")) {
        if (start >= stem->size()) break;
        std::string_view path = stem->substr(start);
        if (!path.starts_with("api/") || path.size() < 5) continue;
        if (path.ends_with("/index")) path.remove_suffix(6);
        return "/" + std::string(path);
    }
    return std::nullopt;
}

// \b(?:app|router|server|api)\s*\.\s*(get|…|all)\s*\(\s*[`'"]([^`'"]*)[`'"]\s*,\s*<symbol>\s*[,)]
std::optional<Shape> registration_at(std::string_view source, std::size_t at,
                                     const std::string& symbol) {
    constexpr std::string_view quotes = "`'\"";
    std::size_t next = 0;
    for (const std::string_view owner : {"app", "router", "server", "api"})
        if (at_bounded_word(source, at, owner)) next = at + owner.size();
    if (next == 0) return std::nullopt;
    const auto symbolic = [&](char c) {
        next = skip_space(source, next);
        return next < source.size() && source[next] == c && (++next, true);
    };
    if (!symbolic('.')) return std::nullopt;
    next = skip_space(source, next);
    std::string method;
    for (const std::string_view verb : verbs)
        if (at_word(source, next, lapilli::text::ascii_lower(verb))) method = verb;
    if (method.empty()) return std::nullopt;
    next += method.size();
    if (!symbolic('(')) return std::nullopt;
    next = skip_space(source, next);
    if (next >= source.size() || !quotes.contains(source[next])) return std::nullopt;
    const std::size_t start = next + 1, end = source.find_first_of(quotes, start);
    if (end == std::string_view::npos) return std::nullopt;
    next = end + 1;
    if (!symbolic(',')) return std::nullopt;
    next = skip_space(source, next);
    if (!at_word(source, next, symbol)) return std::nullopt;
    next = skip_space(source, next + symbol.size());
    if (next >= source.size() || (source[next] != ',' && source[next] != ')')) return std::nullopt;
    return Shape{method, std::string(source.substr(start, end - start))};
}

std::optional<Shape> shape_from_source(const HttpRoute& route, const SourceReader& read_source) {
    if (std::find(verbs.begin(), verbs.end(), route.symbol) != verbs.end())
        if (auto path = next_app_path(route.file)) return Shape{route.symbol, std::move(*path)};
    if (auto path = next_api_path(route.file)) return Shape{"ALL", std::move(*path)};
    const std::optional<std::string> source = read_source(route.file);
    if (!source) return std::nullopt;
    for (std::size_t at = 0; at < source->size(); ++at)
        if (auto shape = registration_at(*source, at, route.symbol)) return shape;
    return std::nullopt;
}

} // namespace

SourceReader repo_source_reader(const std::string& repo_path) {
    return [root = resolve_path(repo_path)](const std::string& file) -> std::optional<std::string> {
        const std::string path =
            from_path((to_path(root) / to_path("./" + file)).lexically_normal());
        if (!path.starts_with(root) || !file_exists(path)) return std::nullopt;
        auto text = read_text(path);
        if (!text) return std::nullopt;
        return std::move(text).value();
    };
}

std::vector<HttpRoute> http_routes_from(const Json& graph, const SourceReader& read_source) {
    std::vector<HttpRoute> routes;
    for (const Json& entry : graph.at("entries")) {
        if (!contains(texts_of(entry, "classes"), "http-route")) continue;
        const Json& symbol = entry.at("symbol");
        HttpRoute route{text_of(symbol, "anchor"),
                        text_of(symbol, "name"),
                        normalize_path(text_of(symbol, "path")),
                        symbol.at("line").get<double>(),
                        std::nullopt,
                        std::nullopt};
        std::optional<Shape> shape;
        if (entry.contains("reasons"))
            for (const std::string& reason : texts_of(entry, "reasons"))
                if (!shape) shape = shape_from_reason(reason);
        if (!shape) shape = shape_from_source(route, read_source);
        if (shape) {
            route.method = shape->method;
            route.path = shape->path;
        }
        routes.push_back(std::move(route));
    }
    std::stable_sort(routes.begin(), routes.end(),
                     [](const HttpRoute& left, const HttpRoute& right) {
                         if (const int file = locale_compare(left.file, right.file); file != 0)
                             return file < 0;
                         if (left.line != right.line) return left.line < right.line;
                         return locale_compare(left.symbol, right.symbol) < 0;
                     });
    return routes;
}

RouteSelection select_probes(const std::vector<HttpRoute>& routes) {
    RouteSelection out;
    std::set<std::string> seen;
    for (const HttpRoute& route : routes) {
        const auto skip = [&](std::string reason) {
            out.skipped.emplace_back(route, std::move(reason));
        };
        if (!route.method || !route.path)
            skip("route method/path could not be recovered for " + route.symbol + " (" +
                 route.file + ":" + number_text(route.line) + ")");
        else if (*route.method != "GET" && *route.method != "ALL")
            skip(*route.method + " route; only GET routes are measured");
        else if (!route.path->starts_with('/') ||
                 route.path->find_first_of(":*{[") != std::string::npos)
            skip("path " + *route.path + " takes arguments");
        else if (seen.insert(*route.path).second) {
            out.probes.push_back(route);
            out.probes.back().method = "GET";
        }
    }
    return out;
}

} // namespace augur::authoring
