// Domain: service-runtime
#pragma once
// 一回の起動が受け持つ、チェーン 1 つ。単位の知らせを Portus の台帳に入れ、規定時間での応答と、
// その後の続きを一行ずつ書く。仕事をするスレッドが待っている間も、時計の糸が書く。
#include "portus/chain_host.hpp"
#include "portus/chain_json.hpp"
#include "support/steps.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>

namespace augur {

// Thread-safety: thread-safe。すべての口が 1 つの mutex を取る。write もその中で呼ぶ
class ChainSession final : public StepSink {
public:
    // write が false を返したら (相手が読むのをやめた)、仕事を止める
    using Write = std::function<bool(std::string_view line)>;
    // log には、失敗した単位の文面が一件ずつ届く。封筒に入るのは理由の名前だけ
    using Log = std::function<void(std::string_view text)>;
    ChainSession(Write write, Log log);
    ChainSession(const ChainSession&) = delete;
    ChainSession& operator=(const ChainSession&) = delete;
    ChainSession(ChainSession&&) = delete;
    ChainSession& operator=(ChainSession&&) = delete;
    ~ChainSession() override;

    // 受け付けて、根を始める。断るときだけ理由を返す。一度だけ呼ぶ
    [[nodiscard]] std::optional<portus::ChainError> accept(const portus::ChainStart& start,
                                                           const portus::ChainOperation& operation);
    [[nodiscard]] const std::string& root() const { return key_.call; }
    void cancel(const portus::ChainLineCancel& request);
    // 根の自分の分が終わった。終端の封筒を書いてから戻る
    void complete(const Expected<zod::Json>& outcome);

    std::string add(const std::string& parent, const StepSpec& spec) override;
    bool start(const std::string& unit) override;
    void finish(const std::string& unit, const zod::Json& result, StepEffect effect) override;
    void fail(const std::string& unit, const Error& error, StepEffect effect) override;
    void stopped(const std::string& unit, StepEffect effect) override;
    [[nodiscard]] const std::atomic<bool>& stop_requested() const override { return stop_; }

private:
    void end_with(const std::string& unit, const Error& error, StepEffect effect);
    [[nodiscard]] bool required_child_failed(const std::string& unit);
    // 台帳を進め、出てきた行を書く。mutex_ を持って呼ぶ
    void advance();
    void deliver(portus::ChainHostOutput output);
    void watch_clock(const std::stop_token& stopping);

    Write write_;
    Log log_;
    std::atomic<bool> stop_ = false;
    std::mutex mutex_;
    portus::ChainHost host_;
    portus::ChainKey key_;
    std::set<std::string> optional_; // 失敗しても、親を失敗にしない単位
    std::condition_variable_any changed_;
    std::jthread clock_; // 最後に作り、最初に止める
};

} // namespace augur
