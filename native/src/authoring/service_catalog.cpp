// Domain: test-lifecycle
#include "authoring/service_catalog.hpp"

#include "authoring/patterns.hpp"
#include "config/augur_config.hpp"
#include "support/files.hpp"

#include "lapilli/js_math.hpp"
#include "lapilli/text.hpp"

#include <filesystem>
#include <utility>

namespace augur::authoring {

namespace {

namespace fs = std::filesystem;
using lapilli::text::js_length;
using lapilli::text::js_trim;

// 行の後ろの注釈 (空白 + # から先) を落とす。行全体の注釈は空にする
std::string_view without_comment(std::string_view line) {
    if (line.starts_with('#')) return {};
    for (std::size_t at = 0; at < line.size();) {
        const std::size_t end = skip_space(line, at);
        if (end > at && end < line.size() && line[end] == '#') return line.substr(0, at);
        at = end > at ? end : at + 1;
    }
    return line;
}

// /^services\s*:\s*$/
bool opens_services(std::string_view line) {
    if (!line.starts_with("services")) return false;
    const std::size_t colon = skip_space(line, 8);
    return colon < line.size() && line[colon] == ':' && skip_space(line, colon + 1) == line.size();
}

// /^([A-Za-z_][\w-]*)\s*:\s*(.*)$/ の code と port だけを拾う
void assign_field(CatalogService& service, std::string_view text) {
    if (text.empty() || !is_word(text[0]) || is_digit(text[0])) return;
    std::size_t end = 1;
    while (end < text.size() && (is_word(text[end]) || text[end] == '-')) ++end;
    const std::size_t colon = skip_space(text, end);
    if (colon >= text.size() || text[colon] != ':') return;
    std::string value = js_trim(text.substr(colon + 1));
    if (value.size() >= 2 && value.front() == value.back() &&
        (value.front() == '"' || value.front() == '\''))
        value = value.substr(1, value.size() - 2);
    const std::string_view name = text.substr(0, end);
    if (name == "code") service.code = value;
    if (name == "port") {
        const double port = lapilli::js_math::js_to_number(value);
        if (lapilli::js_math::js_is_integer(port) && port > 0 && port < 65536)
            service.port = static_cast<int>(port);
    }
}

std::string scandir_failure(const std::error_code& error, const std::string& path) {
    std::string reason = error.message();
    if (error == std::errc::no_such_file_or_directory)
        reason = "ENOENT: no such file or directory";
    else if (error == std::errc::not_a_directory)
        reason = "ENOTDIR: not a directory";
    else if (error == std::errc::permission_denied)
        reason = "EACCES: permission denied";
    return reason + ", scandir '" + path + "'";
}

} // namespace

std::vector<CatalogService> parse_catalog(std::string_view text) {
    std::vector<CatalogService> services;
    bool in_services = false, has_current = false;
    std::optional<std::size_t> item_indent;
    for (const std::string& raw : split_lines(text)) {
        const std::string_view line = without_comment(raw);
        if (js_trim(line).empty()) continue;
        const std::size_t start = skip_space(line, 0);
        if (start == 0) {
            in_services = opens_services(line);
            item_indent.reset();
            continue;
        }
        if (!in_services) continue;
        const std::size_t indent = js_length(line.substr(0, start));
        // /^(\s*)-\s+(.*)$/
        const bool item = line[start] == '-' && space_at(line, start + 1) > 0;
        if (item && (!item_indent || *item_indent == indent)) {
            item_indent = indent;
            services.emplace_back();
            has_current = true;
            assign_field(services.back(), line.substr(skip_space(line, start + 1)));
        } else if (has_current && item_indent && indent == *item_indent + 2) {
            assign_field(services.back(), js_trim(line));
        }
    }
    std::erase_if(services, [](const CatalogService& service) { return service.code.empty(); });
    return services;
}

Expected<std::vector<CatalogService>> read_repo_services(const std::string& repo_path) {
    const std::string file = resolve_path(resolve_path(repo_path), catalog_file);
    if (!file_exists(file)) return std::vector<CatalogService>{};
    AUGUR_TRY(const std::string text, read_text(file));
    return parse_catalog(text);
}

std::string default_ars_root(const std::string& home) {
    const std::string configured = environment("ARS_ROOT");
    return configured.empty() ? resolve_path(home, "..") : resolve_path(configured);
}

Expected<std::string> resolve_service_base_url(const std::string& code,
                                               const std::string& ars_root) {
    std::vector<std::string> children;
    std::error_code error;
    for (fs::directory_iterator it(to_path(ars_root), error), end; !error && it != end;
         it.increment(error)) {
        std::error_code ignored;
        const std::string name = from_path(it->path().filename());
        // シンボリックリンクは数えない (Dirent#isDirectory と同じ)
        if (!name.starts_with('.') && fs::is_directory(it->symlink_status(ignored)))
            children.push_back(name);
    }
    if (error)
        return Unexpected(failed("Excubitor catalog root " + ars_root +
                                 " is unreadable: " + scandir_failure(error, ars_root)));
    std::vector<std::pair<std::string, CatalogService>> hits;
    for (const std::string& child : sorted(std::move(children))) {
        const std::string folder = resolve_path(ars_root, child);
        const auto services = read_repo_services(folder);
        if (!services) continue;
        for (const CatalogService& service : *services)
            if (service.code == code)
                hits.emplace_back(resolve_path(folder, catalog_file), service);
    }
    if (hits.empty())
        return Unexpected(failed("no Excubitor catalog fragment under " + ars_root +
                                 " declares service code \"" + code + "\""));
    if (hits.size() > 1) {
        std::vector<std::string> fragments;
        for (const auto& [fragment, service] : hits) fragments.push_back(fragment);
        return Unexpected(failed(
            "service code \"" + code + "\" is declared by " + std::to_string(hits.size()) +
            " fragments (" + lapilli::text::js_join(fragments, ", ") + "); refusing to pick one"));
    }
    return base_url_for(hits[0].second, hits[0].first);
}

Expected<std::string> base_url_for(const CatalogService& service, std::string_view origin) {
    if (!service.port)
        return Unexpected(failed("service \"" + service.code + "\" in " + std::string(origin) +
                                 " declares no port"));
    return "http://127.0.0.1:" + std::to_string(*service.port);
}

} // namespace augur::authoring
