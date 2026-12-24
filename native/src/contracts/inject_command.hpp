// Domain: contract-observation
#pragma once
// augur inject <scan|apply|check|remove> (scripts/inject-logs.ts、spec/interface/inject-cli.md)。
// 引数は自分で読む。使い方の誤りも終了コード 2 で終わるのは、ほかのコマンドと違う。
#include "app/command.hpp"

namespace augur::contracts {

Expected<int> run_inject_command(const Invocation& invocation, const Io& io);
// 対象のどれかに、TS/JS の契約か、差し込みの対象になる TS/JS のファイルがある
bool inject_needs_node(const Invocation& invocation, const Io& io);

} // namespace augur::contracts
