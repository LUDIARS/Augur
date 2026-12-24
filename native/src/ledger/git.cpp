// Domain: test-lifecycle
#include "ledger/git.hpp"

#include "support/files.hpp"

#include "lapilli/text.hpp"

#include <filesystem>

namespace augur {

namespace {

Expected<std::string> read_trimmed(const std::string& path) {
    AUGUR_TRY(const std::string text, read_text(path));
    return lapilli::text::js_trim(text);
}

Expected<std::string> git_directory(const std::string& repository) {
    std::string path = resolve_path(repository, ".git");
    std::error_code error;
    if (std::filesystem::is_directory(to_path(path), error)) return path;
    constexpr std::string_view prefix = "gitdir:";
    AUGUR_TRY(const std::string content, read_trimmed(path));
    if (!content.starts_with(prefix))
        return Unexpected(failed("invalid .git file in " + repository));
    return resolve_path(repository, lapilli::text::js_trim(content.substr(prefix.size())));
}

// worktree の .git は、枝の一覧などを元のリポと共有する
Expected<std::string> common_directory(const std::string& directory) {
    const std::string path = resolve_path(directory, "commondir");
    if (!file_exists(path)) return directory;
    AUGUR_TRY(const std::string value, read_trimmed(path));
    return resolve_path(directory, value);
}

Expected<std::string> read_ref(const std::string& directory, const std::string& ref) {
    if (const std::string path = directory + "/" + ref; file_exists(path))
        return read_trimmed(path);
    AUGUR_TRY(const std::string common, common_directory(directory));
    if (const std::string path = common + "/" + ref; file_exists(path)) return read_trimmed(path);
    const std::string packed = resolve_path(common, "packed-refs");
    if (!file_exists(packed)) return std::string("unknown");
    AUGUR_TRY(const std::string text, read_text(packed));
    for (std::string& line : lapilli::text::split(text, '\n')) {
        if (line.ends_with('\r')) line.pop_back();
        if (line.ends_with(" " + ref)) return line.substr(0, line.find(' '));
    }
    return std::string("unknown");
}

} // namespace

Expected<GitMetadata> read_git_metadata(const std::string& repo_path) {
    const std::string repository = resolve_path(repo_path);
    if (!file_exists(resolve_path(repository, ".git"))) return GitMetadata{};
    AUGUR_TRY(const std::string directory, git_directory(repository));
    AUGUR_TRY(const std::string head, read_trimmed(resolve_path(directory, "HEAD")));
    GitMetadata out;
    if (!head.starts_with("ref: ")) {
        if (!head.empty()) out.head_sha = head;
        return out;
    }
    constexpr std::string_view heads = "refs/heads/";
    const std::string ref = head.substr(5);
    out.branch = ref.starts_with(heads) ? ref.substr(heads.size()) : ref;
    AUGUR_TRY(out.head_sha, read_ref(directory, ref));
    return out;
}

} // namespace augur
