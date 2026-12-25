// Domain: service-runtime
// 本物の標準入出力で augur chain の決まりを確かめるための、小さな操作。chain_process.mjs
// が起動する。
#include "app/chain_operation.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <thread>

namespace {

using augur::BasicExpected;
using augur::ChainRefusal;
using augur::ChainWork;
using augur::Expected;
using augur::Step;
using augur::zod::Json;

// steps 個の単位を、1 つ ms ミリ秒で進める。止める合図を見たら、mark のファイルを残してやめる
BasicExpected<ChainWork, ChainRefusal> prepare(const Json& params, const augur::Io&) {
    const int steps = params.value("steps", 1), ms = params.value("ms", 0);
    const std::string mark = params.value("mark", "");
    return ChainWork([steps, ms, mark](Step& root) -> Expected<Json> {
        for (int index = 1; index <= steps; ++index) {
            Step call = root.begin({.name = "call", .key = std::to_string(index)});
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
            while (std::chrono::steady_clock::now() < until) {
                if (call.stop_requested()) {
                    if (!mark.empty()) std::ofstream(mark) << "stopped";
                    call.fail(augur::stopped_error());
                    return augur::Unexpected(augur::stopped_error());
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            call.done({{"text", std::string(20000, 'x')}});
        }
        return Json{{"steps", steps}};
    });
}

constexpr std::array operations{augur::ChainOperation{
    .name = "sample", .root = "sample", .timeout_ms = 60000, .prepare = prepare}};

} // namespace

// NOLINTNEXTLINE(cpp-rules-C3.2): chain_process.mjs が起動する相手役で、試験そのものではない (§C3.2)
int main() {
    augur::Io io;
    io.err = [](std::string_view text) { std::fwrite(text.data(), 1, text.size(), stderr); };
    io.open_channel = augur::open_standard_channel;
    const std::vector<std::string> words{"chain", "sample"};
    const augur::Invocation invocation{augur::parse_args(words).value(), words};
    const auto code = augur::serve_chain(operations, invocation, io);
    return code ? code.value() : code.error().exit_code;
}
