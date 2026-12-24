// Domain: test-lifecycle
#include "app/command.hpp"
#include "config/augur_config.hpp"
#include "mcp/server.hpp"
#include "mcp/tools.hpp"

#include <array>

namespace augur {

namespace {

Expected<int> serve(const Invocation&, const Io& io) {
    AUGUR_TRY(const AugurConfig config, load_config(io.home));
    mcp::serve(mcp::test_tools(config, io.cwd), io.read_line, io.out);
    return 0;
}

constexpr std::array commands{Command{"mcp", serve}};

} // namespace

std::span<const Command> mcp_commands() { return commands; }

} // namespace augur
