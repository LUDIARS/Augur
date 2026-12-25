// Domain: test-lifecycle
#include "ledger/bus.hpp"

#include "support/files.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <limits>
#include <string_view>

namespace augur {

namespace process = lapilli::process;

namespace {

constexpr std::array<std::string_view, 9> essential{
    "PATH", "Path", "HOME", "USERPROFILE", "SYSTEMROOT", "SystemRoot", "PATHEXT", "TEMP", "TMP"};

// String#replaceAll(from, to)。JS は置き換える側の $$・$&・$`・$' を特別に読む。
// posix_quote は引数を ' で囲むので、$ で終わる引数はここに当たる (Node 版の今の動き)
std::string replace_all(const std::string& text, std::string_view from, const std::string& to) {
    std::string out;
    std::size_t at = 0;
    for (std::size_t found = text.find(from); found != std::string::npos;
         found = text.find(from, at)) {
        out.append(text, at, found - at);
        at = found + from.size();
        for (std::size_t i = 0; i < to.size(); ++i) {
            const char kind = to[i] == '$' && i + 1 < to.size() ? to[i + 1] : '\0';
            if (kind == '$')
                out += '$';
            else if (kind == '&')
                out += from;
            else if (kind == '`')
                out.append(text, 0, found);
            else if (kind == '\'')
                out.append(text, at);
            else {
                out += to[i];
                continue;
            }
            ++i;
        }
    }
    return out.append(text, at);
}

// C:\work → /mnt/c/work
std::string to_posix_path(std::string path) {
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    if (path.size() > 1 && letter(path[0]) && path[1] == ':')
        path = "/mnt/" + lapilli::text::ascii_lower(path.substr(0, 1)) + path.substr(2);
    std::replace(path.begin(), path.end(), '\\', '/');
    return path;
}

// 見出しの無いスクリプト (ENOEXEC) は sh で動かす。Node は execvp を使うのでこうなる
std::optional<process::Spec> through_shell([[maybe_unused]] process::Spec spec) {
#ifdef _WIN32
    return std::nullopt;
#else
    std::string program = spec.argv[0];
    if (program.find('/') == std::string::npos)
        program =
            process::find_executable(program, process::env_get(spec.env, "PATH")).value_or(program);
    spec.argv[0] = program;
    spec.argv.insert(spec.argv.begin(), "/bin/sh");
    return spec;
#endif
}

} // namespace

std::span<const std::string_view> essential_environment() { return essential; }

process::EnvList allowed_environment(const std::vector<std::string>& allow,
                                     const process::EnvList& source) {
    process::EnvList out;
    for (const auto& [name, value] : source) {
        const bool allowed =
            std::find(essential.begin(), essential.end(), name) != essential.end() ||
            std::find(allow.begin(), allow.end(), name) != allow.end();
        if (allowed && !name.starts_with("AUGUR_")) out.emplace_back(name, value);
    }
    return out;
}

std::string posix_quote(const std::string& value) {
    return "'" + replace_all(value, "'", "'\\''") + "'";
}

std::vector<std::string> expand_wrapper(const std::vector<std::string>& command,
                                        const std::vector<std::string>& argv,
                                        const std::string& cwd) {
    std::string cmd;
    for (const std::string& part : argv) cmd += (cmd.empty() ? "" : " ") + posix_quote(part);
    const std::string cwd_posix = posix_quote(to_posix_path(cwd));
    std::vector<std::string> out;
    for (const std::string& part : command)
        out.push_back(replace_all(replace_all(replace_all(part, "{cmd}", cmd), "{cwd}", cwd),
                                  "{cwd_posix}", cwd_posix));
    return out;
}

BusOutput run_on_bus(const BusConfig& bus, const BusInput& input) {
    process::Spec spec;
    spec.argv = bus.type == BusConfig::Type::local
                    ? input.argv
                    : expand_wrapper(bus.command, input.argv, input.cwd);
    BusOutput output;
    if (spec.argv.empty() || spec.argv[0].empty()) {
        output.err = "bus argv must not be empty";
        return output;
    }
    for (std::string& part : spec.argv) part = to_well_formed(std::move(part));
    spec.cwd = to_path(input.cwd);
    spec.env_mode = process::EnvMode::replace;
    spec.env = input.env;
    // setTimeout は 2^31 - 1 を超えると 1 ミリ秒になる
    spec.timeout =
        std::chrono::milliseconds(input.timeout_ms > std::numeric_limits<std::int32_t>::max()
                                      ? 1
                                      : static_cast<long long>(input.timeout_ms));
    spec.max_stdout = 64U << 20U;
    spec.max_stderr = 1U << 20U;
    spec.stderr_tail_only = true;

    process::Result result = process::run(spec, input.stop);
    if (result.spawn_error && result.spawn_error->errno_name == "ENOEXEC")
        if (const auto shell = through_shell(spec)) result = process::run(*shell, input.stop);

    output.timed_out = result.timed_out;
    output.stopped = result.cancelled;
    output.output_limit = result.output_overflow;
    output.out = lapilli::text::sanitize_utf8(result.out);
    output.err = lapilli::text::sanitize_utf8(result.err);
    if (result.spawn_error) {
        std::string name = result.spawn_error->errno_name;
#ifdef _WIN32
        if (name == "ENOEXEC") name = "EFTYPE"; // libuv での ERROR_BAD_EXE_FORMAT の名前
#endif
        const bool program = name == "ENOENT" || name == "EACCES";
        if (program) output.exit_code = -1;
        output.err = name.empty() ? result.spawn_error->message
                                  : "spawn " + (program ? spec.argv[0] + " " : "") + name;
    } else if (!result.timed_out && !result.output_overflow && result.signal == 0) {
        output.exit_code = result.exit_code;
    }
    return output;
}

} // namespace augur
