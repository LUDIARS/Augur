// Domain: test-lifecycle
// 1 行ずつのやり取りの、突き合わせでは順が決められない所: 並行、取り消し、形の合わない行。
#include "mcp/server.hpp"

#include "lapilli/test/check.hpp"

#include <chrono>
#include <future>
#include <string>
#include <thread>
#include <vector>

using namespace augur::mcp;

namespace {

struct Client {
    std::vector<std::string> lines, answers;
    Handlers handlers{Json::array(), Json::array(),
                      [](const std::string& name, const Json*) { return Json{{"called", name}}; },
                      [](const std::string& uri) -> Reply { return Failure{invalid_params, uri}; }};

    // before は、次の行を渡す直前に呼ぶ
    void run(const std::function<void(std::size_t)>& before = [](std::size_t) {}) {
        std::size_t next = 0;
        serve(
            handlers,
            [&]() -> std::optional<std::string> {
                before(next);
                if (next == lines.size()) return std::nullopt;
                return lines[next++];
            },
            [&](std::string_view text) { answers.emplace_back(text); });
    }
};

std::string call(int id) {
    return R"({"jsonrpc":"2.0","id":)" + std::to_string(id) +
           R"(,"method":"tools/call","params":{"name":"slow"}})";
}

} // namespace

LAPILLI_TEST("動いている間も ping に答え、終わりを待って戻る") {
    Client client;
    std::promise<void> release;
    client.handlers.call_tool = [gate = release.get_future().share()](const std::string&,
                                                                      const Json*) {
        gate.wait();
        return Json{{"done", true}};
    };
    client.lines = {call(1), R"({"jsonrpc":"2.0","id":"p","method":"ping"})"};
    client.run([&](std::size_t next) {
        if (next == 2) release.set_value();
    });
    LAPILLI_CHECK(
        client.answers ==
        (std::vector<std::string>{"{\"result\":{},\"jsonrpc\":\"2.0\",\"id\":\"p\"}\n",
                                  "{\"result\":{\"done\":true},\"jsonrpc\":\"2.0\",\"id\":1}\n"}));
}

LAPILLI_TEST("取り消した頼みには答えない") {
    Client client;
    std::promise<void> release;
    client.handlers.call_tool = [gate = release.get_future().share()](const std::string&,
                                                                      const Json*) {
        gate.wait();
        return Json::object();
    };
    client.lines = {
        call(1), call(2),
        R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":1}})"};
    client.run([&](std::size_t next) {
        if (next == 3) release.set_value();
    });
    LAPILLI_CHECK(client.answers ==
                  (std::vector<std::string>{"{\"result\":{},\"jsonrpc\":\"2.0\",\"id\":2}\n"}));
}

LAPILLI_TEST("形の合わない行には何も答えない") {
    Client client;
    client.lines = {"",
                    "{oops",
                    "[]",
                    R"({"jsonrpc":"1.0","id":1,"method":"ping"})",
                    R"({"jsonrpc":"2.0","id":1.5,"method":"ping"})",
                    R"({"jsonrpc":"2.0","id":null,"method":"ping"})",
                    R"({"jsonrpc":"2.0","id":1,"method":"ping","extra":1})",
                    R"({"jsonrpc":"2.0","id":1,"result":{}})",
                    "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"ping\"}\r"};
    client.run();
    LAPILLI_CHECK(client.answers ==
                  (std::vector<std::string>{"{\"result\":{},\"jsonrpc\":\"2.0\",\"id\":7}\n"}));
}

LAPILLI_TEST("道具の中の例外は、その頼みの失敗になる") {
    Client client;
    client.handlers.call_tool = [](const std::string&, const Json*) -> Json {
        throw std::runtime_error("broken");
    };
    client.lines = {call(1)};
    client.run();
    LAPILLI_CHECK(client.answers == (std::vector<std::string>{
                                        "{\"jsonrpc\":\"2.0\",\"id\":1,\"error\":{\"code\":-32603,"
                                        "\"message\":\"broken\"}}\n"}));
}
