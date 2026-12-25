// Domain: native-foundation
#pragma once
// 仕事を「単位」に分けて、途中の状態を外へ知らせる口。操作のコードはここだけを知り、運び方
// (app/chain_session) を知らない。知らせる先が無いときは何もしないので、今の CLI と MCP は
// 引数を渡さずに同じ関数を呼べる。
//   名前と結果の形は spec/interface/ の「チェーンの形」の表に合わせる
#include "support/error.hpp"

#include <atomic>
#include <string>
#include <utility>

namespace augur {

// 残った副作用
enum class StepEffect { none, committed, partial, unknown };

struct StepSpec {
    std::string name;
    std::string key = {};   // 並ぶ単位を見分ける対象。[A-Za-z0-9][A-Za-z0-9._-]{0,95}
    std::string after = {}; // 待つ兄弟の unit
    bool required = true;   // 偽なら、失敗しても親と後ろの単位を続ける
};

// 知らせる先。unit は add が返した番号
class StepSink {
public:
    StepSink() = default;
    StepSink(const StepSink&) = delete;
    StepSink& operator=(const StepSink&) = delete;
    StepSink(StepSink&&) = delete;
    StepSink& operator=(StepSink&&) = delete;
    virtual ~StepSink() = default;

    // 足せなかったら空 (取消の後や、数の上限)
    virtual std::string add(const std::string& parent, const StepSpec& spec) = 0;
    // 始められなければ false (取消や期限の後)。その仕事はしない
    virtual bool start(const std::string& unit) = 0;
    virtual void finish(const std::string& unit, const zod::Json& result, StepEffect effect) = 0;
    virtual void fail(const std::string& unit, const Error& error, StepEffect effect) = 0;
    // 取消で止まったことを確かめた
    virtual void stopped(const std::string& unit, StepEffect effect) = 0;
    // 真になったら、できるだけ早く仕事をやめる。子プロセスの起動にそのまま渡せる
    [[nodiscard]] virtual const std::atomic<bool>& stop_requested() const = 0;
};

// 単位の key に使える形ならそのまま、使えなければ要約 (16 進 24 桁)
std::string step_key(const std::string& id);

// 取消で仕事をやめたときの失敗。これを受けた単位は、失敗ではなく「止まった」になる
Error stopped_error();
bool is_stopped(const Error& error);

// 単位 1 つ。done か fail で終える。終えずに捨てると失敗として知らせる (知らせ忘れで、待つ側が
// 期限まで待ち続けないように)。既定の Step は、どこへも知らせない
class Step {
public:
    Step() = default;
    // 知らせる先がもう始めている単位 (根)
    Step(StepSink& sink, std::string unit)
        : sink_(&sink), unit_(std::move(unit)), state_(State::running) {}
    Step(Step&& other) noexcept
        : sink_(std::exchange(other.sink_, nullptr)),
          unit_(std::move(other.unit_)),
          state_(other.state_) {}
    Step(const Step&) = delete;
    Step& operator=(const Step&) = delete;
    Step& operator=(Step&&) = delete;
    ~Step();

    // 子を足す。plan は足すだけで、始めるときに start を呼ぶ。始めなければ、前の単位の失敗で
    // 自然に「始めなかった」になる
    [[nodiscard]] Step plan(const StepSpec& spec) const;
    [[nodiscard]] Step begin(const StepSpec& spec) const;
    // false なら、もう止められている。その仕事はしない
    [[nodiscard]] bool start();

    void done(const zod::Json& result = zod::Json::object(), StepEffect effect = StepEffect::none);
    void fail(const Error& error, StepEffect effect = StepEffect::none);
    // 終わりを、知らせる先が別に受け取る (根)
    void release() { state_ = State::ended; }
    // 失敗だけを知らせて、そのまま返す:  AUGUR_TRY(auto x, step.guard(load(...)));
    template <class T>
    Expected<T> guard(Expected<T> result, StepEffect effect = StepEffect::none) {
        if (!result) fail(result.error(), effect);
        return result;
    }

    [[nodiscard]] const std::string& unit() const { return unit_; }
    // 止める合図。知らせる先が無ければ nullptr
    [[nodiscard]] const std::atomic<bool>* stop() const {
        return sink_ == nullptr ? nullptr : &sink_->stop_requested();
    }
    [[nodiscard]] bool stop_requested() const { return stop() != nullptr && *stop(); }
    // start が false だった理由。止められていなければ、単位の数が呼ぶ側の上限に届いている
    [[nodiscard]] Error not_started() const;

private:
    enum class State { planned, running, ended };
    Step(StepSink* sink, std::string unit, State state)
        : sink_(sink), unit_(std::move(unit)), state_(state) {}
    // 知らせてよい状態か。よければ「終わった」にする
    bool end();

    StepSink* sink_ = nullptr;
    std::string unit_;
    State state_ = State::planned;
};

} // namespace augur
