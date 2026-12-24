// Domain: test-lifecycle
#pragma once
// stdio の MCP (JSON-RPC 2.0 を 1 行に 1 つ)。Node 版の @modelcontextprotocol/sdk 1.30.0 が、道具と
// 資源だけを持つサーバーとして返すものと同じ形で答える。
//   道具と資源の呼び出しは 1 件ごとに別のスレッドで動かすので、テストの実行中も ping と次の頼みに
//   答えられる。答えの順は頼まれた順とは限らない (番号で対応する)
#include "support/zod.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace augur::mcp {

using zod::Json;

struct Failure { // JSON-RPC の error
    int code;
    std::string message;
};
using Reply = std::variant<Json, Failure>;
constexpr int method_not_found = -32601, invalid_params = -32602, internal_error = -32603;

struct Handlers {
    Json tools;              // tools/list の tools
    Json resource_templates; // resources/templates/list の resourceTemplates
    // 道具が落ちたときも result で返す (isError)
    std::function<Json(const std::string& name, const Json* arguments)> call_tool;
    std::function<Reply(const std::string& uri)> read_resource;
};

// read_line が空を返すまで答え続け、動いている呼び出しが終わるのを待って戻る。write は 1 行
//(改行つき) ずつ、重ならずに呼ぶ
void serve(const Handlers& handlers, const std::function<std::optional<std::string>()>& read_line,
           const std::function<void(std::string_view)>& write);

} // namespace augur::mcp
