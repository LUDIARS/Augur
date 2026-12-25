// Domain: native-foundation
#include "support/steps.hpp"

namespace augur {

namespace {
constexpr const char* stopped_reason = "stopped";
} // namespace

Error stopped_error() { return because(failed("stopped before it finished"), stopped_reason); }

bool is_stopped(const Error& error) { return error.reason == stopped_reason; }

Step::~Step() {
    if (state_ == State::running)
        fail(failed("the step ended without a result"), StepEffect::unknown);
}

Step Step::plan(const StepSpec& spec) const {
    if (sink_ == nullptr || unit_.empty()) return {};
    std::string unit = sink_->add(unit_, spec);
    // 足せなかった単位は、どこへも知らせない。止める合図だけは引き継ぐ
    return {sink_, std::move(unit), State::planned};
}

Step Step::begin(const StepSpec& spec) const {
    Step step = plan(spec);
    (void)step.start(); // 止められていれば、中の仕事が合図を見てやめる
    return step;
}

bool Step::start() {
    if (sink_ == nullptr) return true;
    if (state_ != State::planned || unit_.empty() || !sink_->start(unit_)) return false;
    state_ = State::running;
    return true;
}

bool Step::end() {
    // 始めていない単位の終わりは、前の単位の終わり方で決まる
    if (state_ != State::running) return false;
    state_ = State::ended;
    return true;
}

void Step::done(const zod::Json& result, StepEffect effect) {
    if (end()) sink_->finish(unit_, result, effect);
}

void Step::fail(const Error& error, StepEffect effect) {
    if (!end()) return;
    if (is_stopped(error))
        sink_->stopped(unit_, effect);
    else
        sink_->fail(unit_, error, effect);
}

} // namespace augur
