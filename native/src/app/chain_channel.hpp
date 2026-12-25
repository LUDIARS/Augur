// Domain: service-runtime
#pragma once
// 途中の状態を一行ずつ書くときの、標準入力と標準出力 (AIFormat protocol/chain-carriage.md
// 「子プロセス」)。io.out と違い、相手が読むのをやめたことが分かり、読み取りを途中でやめられる。
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace augur {

// Thread-safety: read は 1 つのスレッドから、write は呼び出し側が順に呼ぶ。stop_reading は
// どのスレッドから呼んでもよい
class ChainChannel {
public:
    ChainChannel() = default;
    ChainChannel(const ChainChannel&) = delete;
    ChainChannel& operator=(const ChainChannel&) = delete;
    ChainChannel(ChainChannel&&) = delete;
    ChainChannel& operator=(ChainChannel&&) = delete;
    virtual ~ChainChannel() = default;

    // 届いた分。終わりか、stop_reading の後なら空
    virtual std::optional<std::string> read() = 0;
    // 待っている read をやめさせ、戻るまで待つ
    virtual void stop_reading() = 0;
    // 相手がもう読んでいなければ false
    virtual bool write(std::string_view bytes) = 0;
};

std::unique_ptr<ChainChannel> open_standard_channel();

} // namespace augur
