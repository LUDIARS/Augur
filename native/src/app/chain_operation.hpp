// Domain: service-runtime
#pragma once
// 途中の状態を返す操作の表 (spec/interface/chain-cli.md)。コマンドの表 (app/command.hpp) と同じく、
// 各部が自分の操作を 1 つの表で返す。
#include "app/command.hpp"
#include "support/error.hpp"
#include "support/steps.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace augur {

// 要求そのものを断る理由。まだ何も始めていないときだけ使う
struct ChainRefusal {
    std::string code; // "AUGUR_INVALID_ARGUMENT" など
    std::string message;
    bool retryable = false;
};
// 要求の項目が、操作の「要求」の表に合わない
ChainRefusal bad_request(const Error& error);
// 台帳か設定が無い、壊れている
ChainRefusal bad_repository(const Error& error);

// 受け付けた仕事。根の結果 (data) を返す。失敗の理由は Error::reason
using ChainWork = std::function<Expected<zod::Json>(Step& root)>;

struct ChainOperation {
    std::string_view name; // "test.run" など
    std::string_view root; // 根の単位の名前
    std::int64_t timeout_ms = 0;
    bool read_only = false;
    std::size_t required_units = 1; // 必ず作る単位の数 (根を含む)
    std::size_t required_depth = 1; // 必ず作る深さ (根が 1)
    // 要求を確かめる。params に ctx は入っていない
    BasicExpected<ChainWork, ChainRefusal> (*prepare)(const zod::Json& params, const Io& io);
};

std::span<const ChainOperation> authoring_chains();
std::span<const ChainOperation> contracts_chains();
std::span<const ChainOperation> ledger_chains();

// augur chain <操作>。終了コードを返す。結果は終端の封筒で読み、終了コードでは決めない
Expected<int> serve_chain(std::span<const ChainOperation> operations, const Invocation& invocation,
                          const Io& io);

} // namespace augur
