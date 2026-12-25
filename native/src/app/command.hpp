// Domain: service-runtime
#pragma once
// コマンドの表。各部 (planning・ledger・authoring・contracts・mcp) は自分の表を 1 つ返し、app/
// がつなぐ。 まだ表に無いコマンドは Node 版へ渡る (app/handover)。
#include "app/args.hpp"
#include "app/chain_channel.hpp"
#include "support/error.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace augur {

// 標準入出力と作業フォルダ。試験では差し替える
struct Io {
    std::string home; // Augur のフォルダ
    std::string cwd;
    std::function<void(std::string_view)> out;
    std::function<void(std::string_view)> err;
    // 標準入力の全部。2 回目からは同じ内容を返す (--failure-log - の後の --coverage -
    // が空にならないように)
    std::function<const std::string&()> read_stdin;
    // 標準入力の次の 1 行 (改行は付かない)。改行で終わらない残りは捨て、終わりなら空 (mcp のため)
    std::function<std::optional<std::string>()> read_line;
    // augur chain が使う標準入出力。これを開いたら、上の口は err のほか使わない
    std::function<std::unique_ptr<ChainChannel>()> open_channel;
};

struct Invocation {
    Args args;
    std::vector<std::string> argv; // args の元。自分で読み直すコマンド (inject) のため
};

struct Command {
    std::string_view name; //"plan"、"tests list"、"contracts lint" など
    // 終了コードを返す。失敗の Error は app が "error: …" として出す
    Expected<int> (*run)(const Invocation& invocation, const Io& io);
    // true を返したら、この呼び出しは丸ごと Node 版へ渡す (TS/JS
    // の契約を持つリポなど)。標準入力を読む前に決める
    bool (*needs_node)(const Invocation& invocation, const Io& io) = nullptr;
};

std::span<const Command> planning_commands();
std::span<const Command> ledger_commands();
std::span<const Command> authoring_commands();
std::span<const Command> contracts_commands();
std::span<const Command> mcp_commands();

// augur <argv…>。終了コードを返す
int run_cli(const std::vector<std::string>& argv, const Io& io);

//--repo か作業フォルダ
std::string repo_argument(const Invocation& invocation, const Io& io);
//--json なら 2 字下げの JSON、無ければ text
void emit(const Invocation& invocation, const Io& io, const zod::Json& value,
          std::string_view text);
Expected<std::string> require_positional(const Invocation& invocation, std::size_t index,
                                         std::string_view label);

} // namespace augur
