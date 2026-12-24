// Domain: test-lifecycle
#pragma once
// augur mcp が見せる道具と資源 (src/mcp/server.ts)。中身は CLI と同じ operations を呼ぶ。
#include "config/augur_config.hpp"
#include "mcp/server.hpp"

#include <string>

namespace augur::mcp {

// config は、返したものより長く生きること。cwd は相対の repoPath の起点
Handlers test_tools(const AugurConfig& config, const std::string& cwd);

} // namespace augur::mcp
