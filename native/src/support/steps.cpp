// Domain: native-foundation
#include "support/steps.hpp"

#include "support/ids.hpp"

#include <algorithm>

namespace augur {

namespace {
constexpr const char* stopped_reason = "stopped";
} // namespace

std::string step_key(const std::string& id) {
    const auto plain = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    };
    const bool usable = !id.empty() && id.size() <= 96 && plain(id.front()) &&
                        std::all_of(id.begin(), id.end(), [&](char c) {
                            return plain(c) || c == '.' || c == '_' || c == '-';
                        });
    return usable ? id : sha256_hex(id).substr(0, 24);
}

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

Error Step::not_started() const {
    if (sink_ == nullptr || !unit_.empty() || stop_requested()) return stopped_error();
    return because(failed("the request allows no more units"), "unit-limit");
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
