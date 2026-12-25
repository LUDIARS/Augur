// Domain: contract-observation
#include "contracts/inject_project.hpp"

#include "anatomia/anatomia.hpp"
#include "contracts/cpp_symbols.hpp"
#include "contracts/paths.hpp"
#include "contracts/project.hpp"
#include "support/files.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <map>
#include <set>
#include <system_error>
#include <utility>

namespace augur::contracts {

namespace fs = std::filesystem;

namespace {

using zod::Json;
using FileSet = std::set<std::string, lapilli::text::JsLess>;

std::string join(const std::string& folder, const std::string& name) {
    return from_path(to_path(folder) / to_path(name));
}

// Anatomia の差分に「足された」とある関数を指す契約だけを残す。Anatomia はメソッドを名前だけで
// 言うので、`Class.method` は後ろだけでも合わせる
void keep_added(ContractsManifest& manifest, const Json& review) {
    std::set<std::pair<std::string, std::string>> added;
    for (const Json& file : review.at("diff").at("files"))
        for (const Json& function : file.at("added"))
            added.emplace(normalize_repo_path(file.at("path").get<std::string>()),
                          function.at("name").get<std::string>());
    std::erase_if(manifest.contracts, [&](const ContractEntry& entry) {
        const std::size_t dot = entry.symbol.find('.');
        const bool method = dot != std::string::npos && dot > 0;
        return !added.contains({entry.file, entry.symbol}) &&
               !(method && added.contains({entry.file, entry.symbol.substr(dot + 1)}));
    });
}

Expected<std::optional<ContractsManifest>> load_manifest(const std::string& project_dir) {
    AUGUR_TRY(const std::optional<std::string> path,
              existing_project_path(project_dir, std::string(manifest_name)));
    if (!path) return std::optional<ContractsManifest>{};
    AUGUR_TRY(const Json raw, read_json(*path));
    AUGUR_TRY(ContractsManifest manifest, with_issue_list(parse_contracts_manifest(raw)));
    return std::optional(std::move(manifest));
}

Expected<Json> load_review(const std::string& home, const std::string& project_dir,
                           const ContractSelection& selection) {
    if (selection.review != nullptr) return *selection.review;
    if (!selection.analysis_file)
        return with_issue_list(Anatomia::locate(home).pr_review(project_dir, selection.diff_base));
    AUGUR_TRY(const Json raw, read_json(*selection.analysis_file));
    return with_issue_list(parse_with(*pr_review_schema(), raw));
}

// include に当たるファイル。リンクはたどらない
Expected<Done> collect_files(const std::string& root, const std::string& folder,
                             const InjectManifest& manifest, FileSet& out) {
    const std::string full = folder.empty() ? root : join(root, folder);
    std::error_code error;
    fs::directory_iterator entries(to_path(full), error);
    for (; !error && entries != fs::directory_iterator(); entries.increment(error)) {
        const std::string name = from_path(entries->path().filename());
        const std::string relative = folder.empty() ? name : folder + "/" + name;
        std::error_code ignored;
        const fs::file_status status = entries->symlink_status(ignored);
        if (fs::is_symlink(status)) continue;
        if (fs::is_directory(status)) {
            if (name == "node_modules" || name == ".git" || name == "dist" || name == "coverage")
                continue;
            AUGUR_TRY([[maybe_unused]] const Done walked,
                      collect_files(root, relative, manifest, out));
            continue;
        }
        AUGUR_TRY(const bool included, matches_any(relative, manifest.include));
        if (!included) continue;
        AUGUR_TRY(const bool excluded, matches_any(relative, manifest.exclude));
        if (!excluded) out.insert(relative);
    }
    if (!error) return Done{};
    const std::string reason = error == std::errc::permission_denied ? "EACCES: permission denied"
                               : error == std::errc::no_such_file_or_directory
                                   ? "ENOENT: no such file or directory"
                                   : error.message();
    return Unexpected(failed(reason + ", scandir '" + full + "'"));
}

Json point_json(const InjectionPoint& point) {
    return {{"rule", point.rule}, {"id", point.id},         {"file", point.file},
            {"line", point.line}, {"anchor", point.anchor}, {"state", point.state}};
}

} // namespace

Expected<std::vector<ContractTarget>> load_contract_targets(const std::string& home,
                                                            const std::string& project_dir,
                                                            const ContractSelection& selection) {
    std::vector<ContractTarget> out;
    AUGUR_TRY(std::optional<ContractsManifest> manifest, load_manifest(project_dir));
    if (!manifest) return out;
    if (!selection.include_existing && (selection.analysis_file || selection.diff_base)) {
        AUGUR_TRY(const Json review, load_review(home, project_dir, selection));
        keep_added(*manifest, review);
    }
    for (const ContractEntry& entry : manifest->contracts) {
        AUGUR_TRY(const std::optional<std::string> predicate,
                  read_project_file(project_dir, entry.module));
        out.push_back(
            {entry.id, manifest->import_from, entry.file, entry.symbol, entry.module, entry.sample,
             predicate ? cpp_predicate_name(lapilli::text::to_utf16(*predicate)) : std::nullopt});
    }
    return out;
}

Expected<Json> run_inject(const std::string& project_dir, InjectAction action,
                          const std::vector<ContractTarget>& targets,
                          const InjectOptions& options) {
    const std::string root = resolve_path(project_dir);
    AUGUR_TRY(const InjectManifest manifest, load_inject_manifest(root));
    FileSet files;
    AUGUR_TRY([[maybe_unused]] const Done walked, collect_files(root, "", manifest, files));
    // 契約は、include が覆っていないファイルを名指ししてよい
    for (const ContractTarget& target : targets) {
        AUGUR_TRY(const std::optional<std::string> found, existing_project_path(root, target.file));
        if (found) files.insert(target.file);
    }

    const auto selected = [&](std::string_view rule) {
        return options.rules.empty() ||
               std::find(options.rules.begin(), options.rules.end(), rule) != options.rules.end();
    };
    static const std::vector<ContractTarget> none;
    const std::vector<ContractTarget>& active = manifest.contract_wrap ? targets : none;
    std::vector<InjectionPoint> points;
    std::vector<std::string> changed;
    for (const std::string& file : files) {
        const std::string full = join(root, file);
        AUGUR_TRY(const std::string source, read_text(full));
        std::u16string text = lapilli::text::to_utf16(source);
        std::optional<std::u16string> edited;
        if (action == InjectAction::apply && selected(contract_rule))
            edited = apply_contracts(file, text, active);
        if (action == InjectAction::remove && selected(contract_rule))
            edited = remove_contracts(text);
        if (edited) {
            text = std::move(*edited);
            changed.push_back(file);
            if (options.write) {
                AUGUR_TRY(
                    [[maybe_unused]] const Done written,
                    because(write_text(full, lapilli::text::to_utf8(text)), "write-failed", true));
            }
        }
        if (action == InjectAction::remove) continue;
        for (InjectionPoint& point : check_source(file, text, active))
            points.push_back(std::move(point));
    }
    if (action != InjectAction::remove)
        for (const ContractTarget& target : active)
            if (!files.contains(target.file))
                points.push_back({std::string(contract_rule), contract_point_id(target),
                                  target.file, 1, contract_anchor(target), "unresolved"});

    constexpr std::array<std::pair<const char*, const char*>, 5> states{
        {{"applied", "applied"},
         {"pending", "pending"},
         {"orphaned", "orphaned"},
         {"unresolved", "unresolved"},
         {"stale-module", "staleModule"}}};
    std::map<std::string, std::size_t> counts;
    Json listed = Json::array();
    for (const InjectionPoint& point : points) {
        if (!selected(point.rule)) continue;
        listed.push_back(point_json(point));
        ++counts[point.state];
    }
    Json summary = Json::object();
    for (const auto& [state, name] : states) summary[name] = counts[state];
    return Json{{"project", root},
                {"service", manifest.service},
                {"points", std::move(listed)},
                {"filesChanged", changed},
                {"summary", std::move(summary)}};
}

Expected<ActiveMarkers> active_contract_markers(const std::string& project_dir) {
    ActiveMarkers out;
    AUGUR_TRY(const std::vector<ContractTarget> targets,
              load_contract_targets({}, project_dir, {std::nullopt, std::nullopt, true}));
    if (targets.empty()) return out;
    const auto result = run_inject(project_dir, InjectAction::check, targets,
                                   {.rules = {std::string(contract_rule)}});
    // augur.inject.json がまだ無いリポでも、報告は「差し込まれていない」として出す
    if (!result) return out;
    std::set<std::string> applied;
    for (const Json& point : result.value().at("points"))
        if (point.at("state") == "applied") applied.insert(point.at("id").get<std::string>());
    for (const ContractTarget& target : targets)
        if (const std::string id = contract_point_id(target); applied.contains(id))
            out[target.contract_id] = id;
    return out;
}

bool injects_scripts(const std::string& project_dir) {
    const std::string root = resolve_path(project_dir);
    const auto manifest = load_inject_manifest(root);
    if (!manifest) return false;
    FileSet files;
    if (!collect_files(root, "", manifest.value(), files)) return false;
    return !std::all_of(files.begin(), files.end(),
                        [](const std::string& file) { return is_cpp_path(file); });
}

} // namespace augur::contracts
