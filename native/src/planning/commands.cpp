// Domain: test-planning-engine
#include "app/command.hpp"
#include "planning/operations.hpp"
#include "planning/request.hpp"
#include "support/files.hpp"
#include "support/js_text.hpp"

#include "lapilli/json.hpp"

#include <array>

namespace augur {

namespace {

using zod::Json;

Expected<int> plan(const Invocation& invocation, const Io& io) {
    const planning::GatherIo gather{
        .cwd = io.cwd,
        .warn = [&](const std::string& message) { io.err("warning: " + message + "\n"); },
        .read_stdin = io.read_stdin};
    AUGUR_TRY(const Json request, planning::build_request(invocation.args, gather));
    AUGUR_TRY(const Json response, planning::create_plan(request));
    const std::string text =
        invocation.args.has("--json")
            ? stringify(response, 2) + "\n"
            : planning::plan_text(response, request.at("objective").at("kind").get<std::string>());
    // ファイルに書いたら、標準出力には何も出さない
    if (const auto out = invocation.args.value("--out")) {
        AUGUR_TRY([[maybe_unused]] const Done written, write_text(*out, text));
    } else {
        io.out(text);
    }
    return 0;
}

// 答えは --json が無くても JSON
Expected<int> review_plan(const Invocation& invocation, const Io& io) {
    AUGUR_TRY([[maybe_unused]] const Done allowed,
              invocation.args.allow_only({"--json", "--help"}));
    AUGUR_TRY(const Json response, planning::review_plan(io.read_stdin()));
    io.out(stringify(response, 2) + "\n");
    return 0;
}

constexpr std::array commands{
    Command{"plan", plan},
    Command{"review-plan", review_plan},
};

} // namespace

std::span<const Command> planning_commands() { return commands; }

} // namespace augur
