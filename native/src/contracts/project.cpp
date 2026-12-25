// Domain: contract-observation
#include "contracts/project.hpp"

#include "support/files.hpp"

#include <system_error>
#include <utility>

namespace augur::contracts {

namespace fs = std::filesystem;

std::string manifest_path(const std::string& project_dir) {
    return from_path((to_path(project_dir) / to_path(manifest_name)).lexically_normal());
}

Expected<fs::path> real_path(const std::string& path) {
    const fs::path full = to_path(resolve_path(path));
    std::error_code error;
    fs::path actual = fs::canonical(full, error);
    if (!error) return actual;
    // Node は頭から 1 段ずつ見るので、文に出るのは最初に無かった段
    fs::path missing;
    for (const fs::path& part : full) {
        missing /= part;
        std::error_code ignored;
        if (!fs::exists(fs::symlink_status(missing, ignored))) break;
    }
    return Unexpected(
        failed((error == std::errc::no_such_file_or_directory ? "ENOENT: no such file or directory"
                                                              : error.message()) +
               ", lstat '" + from_path(missing) + "'"));
}

Expected<Done> assert_contained(const fs::path& root, const fs::path& candidate,
                                const std::string& repo_path) {
    const fs::path relative = candidate.lexically_relative(root);
    if (relative.empty() || *relative.begin() == "..")
        return Unexpected(
            because(failed("contract path leaves project: " + repo_path), "path-refused"));
    return Done{};
}

Expected<std::optional<std::string>> existing_project_path(const std::string& project_dir,
                                                           const std::string& repo_path) {
    AUGUR_TRY(const fs::path root, real_path(project_dir));
    const std::string candidate = resolve_path(from_path(root), repo_path);
    AUGUR_TRY([[maybe_unused]] const Done inside,
              assert_contained(root, to_path(candidate), repo_path));
    if (!file_exists(candidate)) return std::optional<std::string>{};
    AUGUR_TRY(const fs::path actual, real_path(candidate));
    AUGUR_TRY([[maybe_unused]] const Done still_inside, assert_contained(root, actual, repo_path));
    std::error_code error;
    if (!fs::is_regular_file(actual, error)) return std::optional<std::string>{};
    return std::optional(from_path(actual));
}

Expected<std::optional<std::string>> read_project_file(const std::string& project_dir,
                                                       const std::string& repo_path) {
    AUGUR_TRY(const std::optional<std::string> path, existing_project_path(project_dir, repo_path));
    if (!path) return std::optional<std::string>{};
    AUGUR_TRY(std::string text, read_text(*path));
    return std::optional(std::move(text));
}

Expected<std::optional<ContractsManifest>> load_contracts_manifest(const std::string& project_dir) {
    AUGUR_TRY(const std::optional<std::string> path,
              existing_project_path(project_dir, std::string(manifest_name)));
    if (!path) return std::optional<ContractsManifest>{};
    AUGUR_TRY(const zod::Json value, read_json(*path));
    AUGUR_TRY(ContractsManifest manifest, parse_contracts_manifest(value));
    return std::optional(std::move(manifest));
}

} // namespace augur::contracts
