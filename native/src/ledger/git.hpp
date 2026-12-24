// Domain: test-lifecycle
#pragma once
// git を起動せずに .git を読む (src/tests/git.ts)。worktree と packed-refs にも対応する。
#include "support/error.hpp"

#include <optional>
#include <string>

namespace augur {

struct GitMetadata {
    std::string head_sha = "unknown";
    std::optional<std::string> branch;
};
Expected<GitMetadata> read_git_metadata(const std::string& repo_path);

} // namespace augur
