// Domain: service-runtime
#pragma once
// 引数の読み方 (src/cli/args.ts)。旗を集めるだけで、意味は各コマンドが決める。
#include "support/error.hpp"

#include "lapilli/ordered.hpp"

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace augur {

class Args {
public:
    std::optional<std::string> command;
    std::vector<std::string> positionals;
    lapilli::OrderedMap<std::string, std::vector<std::string>> flags;

    [[nodiscard]] bool has(const std::string& name) const { return flags.has(name); }
    [[nodiscard]] std::optional<std::string> value(const std::string& name) const;
    [[nodiscard]] std::vector<std::string> values(const std::string& name) const;
    [[nodiscard]] Expected<std::string> require(
        const std::string& name) const; // 無ければ "<name> is required"
    // 知らない旗は誤り。黙って捨てると、打ち間違いが既定値で動いてしまう
    [[nodiscard]] Expected<Done> allow_only(std::initializer_list<std::string_view> allowed) const;
    [[nodiscard]] Expected<Done> reject(std::initializer_list<std::string_view> names,
                                        std::string_view because) const;
};

Expected<Args> parse_args(const std::vector<std::string>& argv);

} // namespace augur
