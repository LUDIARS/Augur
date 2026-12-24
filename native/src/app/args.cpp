// Domain: service-runtime
#include "app/args.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>

namespace augur {

namespace {

// 2 回書いてよい旗。ほかは、2 つ目を黙って捨てずに誤りにする
// --bundle を重ねられるのは tests exec-plan だけ。tests run は 2 つ目を自分で断る
constexpr std::array<std::string_view, 7> repeatable{
    "--quality", "--rule", "--program", "--business", "--anchor", "--ux", "--bundle"};

// 値を取らない旗
constexpr std::array<std::string_view, 21> boolean{
    "--no-git",           "--json",    "--dry-run",   "--strict", "--help",       "--business-only",
    "--program-only",     "--runtime", "--always",    "--cached", "--no-promote", "--for-revisor",
    "--markdown",         "--accept",  "--reject",    "--apply",  "--analyze",    "--no-impact",
    "--include-existing", "--all",     "--acceptance"};

template <class List>
bool contains(const List& list, std::string_view item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}

} // namespace

Expected<Args> parse_args(const std::vector<std::string>& argv) {
    Args out;
    for (std::size_t index = 0; index < argv.size(); ++index) {
        const std::string& token = argv[index];
        if (!token.starts_with("--")) {
            if (!out.command && out.positionals.empty())
                out.command = token;
            else
                out.positionals.push_back(token);
            continue;
        }
        //--business と --program は、list のときだけ「どちらの側か」の旗になる
        const bool listing =
            out.command == "list" ||
            (out.command == "tests" && !out.positionals.empty() && out.positionals[0] == "list");
        if (contains(boolean, token) ||
            (listing && (token == "--business" || token == "--program"))) {
            out.flags.set(token, {"true"});
            continue;
        }
        if (index + 1 >= argv.size() || argv[index + 1].starts_with("--"))
            return Unexpected(usage(token + " requires a value"));
        const std::string& value = argv[++index];
        std::vector<std::string>* existing = out.flags.get(token);
        if (existing == nullptr)
            out.flags.set(token, {value});
        else if (contains(repeatable, token))
            existing->push_back(value);
        else
            return Unexpected(usage(token + " was given more than once"));
    }
    return out;
}

std::optional<std::string> Args::value(const std::string& name) const {
    const auto* found = flags.get(name);
    return found == nullptr || found->empty() ? std::nullopt : std::optional(found->front());
}

std::vector<std::string> Args::values(const std::string& name) const {
    return flags.get_copy(name).value_or(std::vector<std::string>{});
}

Expected<std::string> Args::require(const std::string& name) const {
    auto found = value(name);
    if (!found) return Unexpected(usage(name + " is required"));
    return std::move(*found);
}

Expected<Done> Args::allow_only(std::initializer_list<std::string_view> allowed) const {
    std::vector<std::string> unknown;
    for (const auto& [name, values] : flags)
        if (!contains(allowed, name)) unknown.push_back(name);
    if (unknown.empty()) return Done{};
    return Unexpected(usage(std::string("unknown option") + (unknown.size() > 1 ? "s" : "") + ": " +
                            lapilli::text::js_join(unknown, ", ")));
}

Expected<Done> Args::reject(std::initializer_list<std::string_view> names,
                            std::string_view because) const {
    std::vector<std::string> present;
    for (const std::string_view name : names)
        if (flags.has(std::string(name))) present.emplace_back(name);
    if (present.empty()) return Done{};
    return Unexpected(usage(lapilli::text::js_join(present, ", ") + " cannot be combined with " +
                            std::string(because)));
}

} // namespace augur
