// Domain: service-runtime
#include "app/chain_operation.hpp"
#include "app/command.hpp"
#include "app/handover.hpp"
#include "support/files.hpp"
#include "support/js_text.hpp"

#include <algorithm>
#include <array>

namespace augur {

namespace {

constexpr std::string_view usage_text = R"(Usage:
  augur plan [options] [description]     Plan tests and a fix policy for local changes
  augur review-plan --json               Decide which review checks one change needs (stdin JSON)
  augur inject <scan|apply|check|remove> Log injection (see spec/interface/inject-cli.md)
  augur contracts lint                   Check augur.contracts.json against the sources
  augur contracts report                 Aggregate weaver contract events (--since <iso> | --all)
  augur contracts runtime <sync|check>   Write / verify the project's copy of Augur's contract runtime
  augur tests <verb>                     Manage registered tests
  augur serve                            Start the optional loopback HTTP API
  augur mcp                              Start the stdio MCP server

Common options:
  --json                 print the response JSON verbatim
  --out <file>           write the output to a file instead of stdout
  --request <file|->     plan from a complete CreatePlanRequest and skip signal gathering
  --help                 show this message
)";

// 最初の語が選ぶ入口。語の後ろの読み方が違う 3 つは、残りの argv を読み直す
constexpr std::array<std::string_view, 8> top_level{"plan",  "review-plan", "inject", "contracts",
                                                    "tests", "serve",       "mcp",    "chain"};
constexpr std::array<std::string_view, 19> tests_verbs{
    "list",      "show",   "register", "lint",   "plan",    "author", "run",
    "exec-plan", "ingest", "seal",     "report", "verdict", "flag",   "evidence",
    "runs",      "sweep",  "revive",   "prune",  "latency"};

const Command* find_command(std::string_view name) {
    for (const auto table : {planning_commands(), ledger_commands(), authoring_commands(),
                             contracts_commands(), mcp_commands()})
        for (const Command& command : table)
            if (command.name == name) return &command;
    return nullptr;
}

// 途中の状態を返す操作 (spec/interface/chain-cli.md)。Node 版には無いので、usage には出さない
std::vector<ChainOperation> chain_operations() {
    std::vector<ChainOperation> out;
    for (const auto table : {authoring_chains(), contracts_chains(), ledger_chains()})
        out.insert(out.end(), table.begin(), table.end());
    return out;
}

Expected<int> dispatch(const Args& first, const std::vector<std::string>& argv, const Io& io) {
    std::string name = *first.command;
    Invocation invocation{first, argv};
    if (name == "tests" || name == "contracts") {
        invocation.argv = {argv.begin() + 1, argv.end()};
        // contracts runtime <sync|check> は、もう 1 語先まで名前
        const bool runtime =
            name == "contracts" && !invocation.argv.empty() && invocation.argv[0] == "runtime";
        if (runtime) {
            name += " runtime";
            invocation.argv.erase(invocation.argv.begin());
        }
        AUGUR_TRY(invocation.args, parse_args(invocation.argv));
        const std::string verb = invocation.args.command.value_or("");
        const bool known = name == "tests" ? std::find(tests_verbs.begin(), tests_verbs.end(),
                                                       verb) != tests_verbs.end()
                           : runtime       ? verb == "sync" || verb == "check"
                                           : verb == "lint" || verb == "report";
        if (!known) {
            if (runtime) {
                AUGUR_TRY([[maybe_unused]] const Done allowed,
                          invocation.args.allow_only({"--project", "--path", "--json", "--help"}));
            }
            return Unexpected(usage("unknown " + name + " verb '" + verb + "'"));
        }
        name += " " + verb;
    } else if (name == "inject") {
        invocation.argv = {argv.begin() + 1, argv.end()};
    } else if (name == "chain") {
        return serve_chain(chain_operations(), invocation, io);
    }
    const Command* command = find_command(name);
    if (command == nullptr ||
        (command->needs_node != nullptr && command->needs_node(invocation, io)))
        return hand_over(name, argv, io);
    return command->run(invocation, io);
}

} // namespace

int run_cli(const std::vector<std::string>& argv, const Io& io) {
    const auto args = parse_args(argv);
    if (!args) {
        io.err("error: " + args.error().message + "\n\n" + std::string(usage_text));
        return 1;
    }
    if (!args.value().command || *args.value().command == "help" || args.value().has("--help")) {
        io.out(usage_text);
        return 0;
    }
    if (std::find(top_level.begin(), top_level.end(), *args.value().command) == top_level.end()) {
        io.err("error: unknown command '" + *args.value().command + "'\n\n" +
               std::string(usage_text));
        return 1;
    }
    const auto code = dispatch(args.value(), argv, io);
    if (code) return code.value();
    io.err("error: " + code.error().message + "\n");
    return code.error().exit_code;
}

std::string repo_argument(const Invocation& invocation, const Io& io) {
    return resolve_path(io.cwd, invocation.args.value("--repo").value_or(io.cwd));
}

void emit(const Invocation& invocation, const Io& io, const zod::Json& value,
          std::string_view text) {
    io.out(invocation.args.has("--json") ? stringify(value, 2) + "\n" : std::string(text));
}

Expected<std::string> require_positional(const Invocation& invocation, std::size_t index,
                                         std::string_view label) {
    if (index >= invocation.args.positionals.size())
        return Unexpected(usage(std::string(label) + " is required"));
    return invocation.args.positionals[index];
}

} // namespace augur
