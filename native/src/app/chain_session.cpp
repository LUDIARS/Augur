// Domain: service-runtime
#include "app/chain_session.hpp"

#include "support/ids.hpp"
#include "support/js_text.hpp"

#include <algorithm>
#include <chrono>

namespace augur {

namespace {

constexpr std::uint64_t only_connection = 1;
constexpr std::uint32_t only_request = 1;

std::int64_t now_ms() { return now().count(); }

portus::ChainHostOptions host_options() {
    portus::ChainHostOptions out;
    out.max_body_bytes = portus::kChainJsonMaxEnvelopeBytes;
    return out;
}

portus::UnitEffect effect_of(StepEffect effect) {
    switch (effect) {
        case StepEffect::none: return portus::UnitEffect::none;
        case StepEffect::committed: return portus::UnitEffect::committed;
        case StepEffect::partial: return portus::UnitEffect::partial;
        case StepEffect::unknown: return portus::UnitEffect::unknown;
    }
    return portus::UnitEffect::unknown;
}

portus::ChainProblem problem_of(const Error& error) {
    portus::ChainProblem out{error.reason, error.retryable, std::nullopt};
    // 名前の付いていない失敗は、Augur の失敗として伝える。文面は標準エラーに出ている
    if (!portus::chain_problem_valid(out)) out = {"internal-error", false, std::nullopt};
    return out;
}

// 運べない値 (小数や、形の合わないもの) なら空
std::optional<portus::Json> to_portus(const zod::Json& value) {
    return portus::parse_chain_json(stringify(value)).value;
}

} // namespace

ChainSession::ChainSession(Write write, Log log)
    : write_(std::move(write)), log_(std::move(log)), host_(host_options()) {}

ChainSession::~ChainSession() = default;

std::optional<portus::ChainError> ChainSession::accept(const portus::ChainStart& start,
                                                       const portus::ChainOperation& operation) {
    const std::scoped_lock lock(mutex_);
    key_ = {"parent", start.context.chain, start.context.call};
    portus::ChainHostOutput output;
    const auto admission = host_.accept(
        {key_.service, ""}, operation, start.context,
        portus::chain_request_digest(operation.operation, operation.contract_version, start.params),
        {only_connection, only_request, portus::ChainEncoding::json}, now_ms(), output);
    if (admission.kind != portus::ChainAdmission::Kind::started) return admission.error;
    (void)host_.tree(key_)->start(key_.call, now_ms());
    host_.flush(key_, now_ms(), output);
    deliver(std::move(output));
    clock_ = std::jthread([this](const std::stop_token& stopping) { watch_clock(stopping); });
    return std::nullopt;
}

void ChainSession::cancel(const portus::ChainLineCancel& request) {
    const std::scoped_lock lock(mutex_);
    portus::ChainHostOutput output;
    // 取り消せるかどうかと、二度目かどうかは台帳が見る。答えの行は無い
    (void)host_.cancel({key_.service, ""},
                       {key_.chain, key_.call, request.cancel_id, request.reason}, now_ms(),
                       output);
    deliver(std::move(output));
}

void ChainSession::complete(const Expected<zod::Json>& outcome) {
    const std::scoped_lock lock(mutex_);
    portus::ChainTree* tree = host_.tree(key_);
    const std::int64_t at = now_ms();
    if (!outcome && is_stopped(outcome.error())) {
        (void)tree->confirm_cancelled(key_.call, portus::UnitEffect::none, at);
    } else if (!outcome) {
        end_with(key_.call, outcome.error(), StepEffect::none);
    } else if (auto data = to_portus(outcome.value());
               data && tree->set_data(std::move(*data), at) == portus::ChainChange::ok) {
        (void)tree->finish(key_.call, at);
    }
    // ここまでで終わらないのは、結果を運べないか、終えていない単位があるとき
    if (!tree->finished()) {
        (void)tree->fail(key_.call, {"internal-error", false, std::nullopt},
                         portus::UnitEffect::unknown, at);
        if (!tree->finished()) tree->expire(at);
    }
    advance();
}

std::string ChainSession::add(const std::string& parent, const StepSpec& spec) {
    const std::scoped_lock lock(mutex_);
    portus::UnitSpec unit;
    unit.name = spec.name;
    unit.key = spec.key;
    unit.after = spec.after;
    unit.required = spec.required;
    auto added = host_.tree(key_)->add(parent, unit, now_ms());
    if (!spec.required) optional_.insert(added.unit);
    advance();
    return std::move(added.unit);
}

bool ChainSession::start(const std::string& unit) {
    const std::scoped_lock lock(mutex_);
    const bool started = host_.tree(key_)->start(unit, now_ms()) == portus::ChainChange::ok;
    advance();
    return started;
}

void ChainSession::finish(const std::string& unit, const zod::Json& result, StepEffect effect) {
    const std::scoped_lock lock(mutex_);
    portus::ChainTree* tree = host_.tree(key_);
    auto value = result.empty() ? std::optional(portus::Json::object()) : to_portus(result);
    const bool kept = result.empty() || (value && tree->set_result(unit, std::move(*value)) !=
                                                      portus::ChainChange::too_large);
    if (kept)
        (void)tree->finish(unit, now_ms(), effect_of(effect));
    else
        (void)tree->fail(unit, {"internal-error", false, std::nullopt}, effect_of(effect),
                         now_ms());
    advance();
}

void ChainSession::fail(const std::string& unit, const Error& error, StepEffect effect) {
    const std::scoped_lock lock(mutex_);
    end_with(unit, error, effect);
    advance();
}

void ChainSession::stopped(const std::string& unit, StepEffect effect) {
    const std::scoped_lock lock(mutex_);
    (void)host_.tree(key_)->confirm_cancelled(unit, effect_of(effect), now_ms());
    advance();
}

bool ChainSession::required_child_failed(const std::string& unit) {
    const portus::ChainEnvelope all = host_.tree(key_)->envelope();
    return std::any_of(all.trace.begin(), all.trace.end(), [&](const portus::ChainUnit& row) {
        return portus::chain_unit_parent(row.unit) == unit && !optional_.contains(row.unit) &&
               (row.status == portus::UnitStatus::failed ||
                row.status == portus::UnitStatus::timed_out);
    });
}

void ChainSession::end_with(const std::string& unit, const Error& error, StepEffect effect) {
    // 子の失敗が元なら、文面も理由も子の行に出ている
    if (required_child_failed(unit)) {
        (void)host_.tree(key_)->fail(unit, {"child-failed", false, std::nullopt}, effect_of(effect),
                                     now_ms());
        return;
    }
    log_("error: " + error.message + "\n");
    (void)host_.tree(key_)->fail(unit, problem_of(error), effect_of(effect), now_ms());
}

void ChainSession::advance() {
    portus::ChainHostOutput output;
    host_.flush(key_, now_ms(), output);
    deliver(std::move(output));
}

void ChainSession::deliver(portus::ChainHostOutput output) {
    for (const portus::ChainOutgoing& frame : output.frames)
        if (!write_(portus::chain_line(frame))) stop_ = true;
    // 止める単位は 1 つずつ見分けない。仕事は 1 つの流れなので、合図も 1 つで足りる
    if (!output.check.empty() && !host_.tree(key_)->take_stops().empty()) stop_ = true;
    changed_.notify_all();
}

void ChainSession::watch_clock(const std::stop_token& stopping) {
    std::unique_lock lock(mutex_);
    while (!stopping.stop_requested()) {
        const auto due = host_.next_due();
        const std::int64_t wait = due ? std::max<std::int64_t>(*due - now_ms(), 0) : 60000;
        // 起こされたら、次の時刻を見直す
        if (changed_.wait_for(lock, stopping, std::chrono::milliseconds(wait),
                              [&] { return host_.next_due() != due; }))
            continue;
        if (stopping.stop_requested()) break;
        portus::ChainHostOutput output;
        host_.poll(now_ms(), output);
        deliver(std::move(output));
    }
}

} // namespace augur
