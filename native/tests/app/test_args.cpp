// Domain: service-runtime
#include "app/args.hpp"

#include "lapilli/test/check.hpp"

#include <string>

LAPILLI_TEST("旗・位置引数・繰り返し") {
    const auto args =
        augur::parse_args({"plan", "--quality", "a", "--quality", "b", "--json", "words"}).value();
    LAPILLI_CHECK_EQ(*args.command, std::string("plan"));
    LAPILLI_CHECK_EQ(args.values("--quality").size(), std::size_t{2});
    LAPILLI_CHECK(args.has("--json"));
    LAPILLI_CHECK_EQ(args.positionals.at(0), std::string("words"));
    LAPILLI_CHECK_EQ(augur::parse_args({"--kind", "a", "--kind", "b"}).error().message,
                     std::string("--kind was given more than once"));
    LAPILLI_CHECK_EQ(augur::parse_args({"plan", "--kind", "--json"}).error().message,
                     std::string("--kind requires a value"));
}

LAPILLI_TEST("--business は list のときだけ値を取らない") {
    LAPILLI_CHECK_EQ(augur::parse_args({"list", "--business", "x"}).value().positionals.at(0),
                     std::string("x"));
    LAPILLI_CHECK_EQ(
        *augur::parse_args({"register", "--business", "x"}).value().value("--business"),
        std::string("x"));
}
