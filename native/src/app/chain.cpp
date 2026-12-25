// Domain: service-runtime
// augur chain <操作>: 標準入力の一行目で要求を受け、途中の状態を一行ずつ標準出力に書く
// (spec/interface/chain-cli.md、AIFormat protocol/chain-carriage.md「子プロセス」)。
#include "app/chain_operation.hpp"
#include "app/chain_session.hpp"
#include "support/js_parse.hpp"

#include <algorithm>
#include <exception>
#include <thread>

namespace augur {

namespace {

constexpr std::int64_t answer_within_ms = 1000; // どの操作も waitMs は同じ

int refuse(ChainChannel& channel, const Io& io, const portus::ChainNotice& notice, int code = 1) {
    io.err("error: " + notice.message + "\n");
    channel.write(portus::chain_line_error(notice));
    return code;
}

portus::ChainNotice notice_of(portus::ChainError error, std::string message) {
    portus::ChainNotice notice = portus::chain_notice(error);
    notice.message = std::move(message);
    return notice;
}

std::optional<std::string> next_line(portus::ChainLineReader& lines, ChainChannel& channel) {
    while (true) {
        if (auto line = lines.next()) return line;
        if (lines.failed()) return std::nullopt;
        const auto bytes = channel.read();
        if (!bytes) return std::nullopt;
        lines.append(*bytes);
    }
}

// ctx を除いた、操作の項目。読み方は、設定や台帳と同じにそろえる
zod::Json fields_of(const portus::Json& params) {
    zod::Json fields = js_parse(params.dump()).value_or(zod::Json::object());
    fields.erase("ctx");
    return fields;
}

portus::ChainOperation declaration_of(const ChainOperation& operation) {
    portus::ChainOperation out;
    out.root_name = operation.root;
    out.wait_ms = answer_within_ms;
    out.timeout_ms = operation.timeout_ms;
    out.cancellable = true;
    out.read_only = operation.read_only;
    out.required_units = operation.required_units;
    out.required_depth = operation.required_depth;
    return out;
}

// 二行目からは取消だけ
void read_cancels(portus::ChainLineReader& lines, ChainChannel& channel, ChainSession& session) {
    while (const auto line = next_line(lines, channel))
        if (const auto cancel = portus::parse_chain_line_cancel(*line); cancel.value)
            session.cancel(*cancel.value);
}

Expected<zod::Json> run_work(const ChainWork& work, ChainSession& session) {
    try {
        Step root(session, session.root());
        auto outcome = work(root);
        root.release();
        return outcome;
    } catch (const std::exception& error) {
        return Unexpected(failed(error.what()));
    }
}

} // namespace

ChainRefusal bad_request(const Error& error) {
    return {"AUGUR_INVALID_ARGUMENT", error.message, false};
}

ChainRefusal bad_repository(const Error& error) {
    return {"AUGUR_REPOSITORY_INVALID", error.message, false};
}

Expected<int> serve_chain(std::span<const ChainOperation> operations, const Invocation& invocation,
                          const Io& io) {
    AUGUR_TRY([[maybe_unused]] const Done allowed, invocation.args.allow_only({}));
    AUGUR_TRY(const std::string name, require_positional(invocation, 0, "operation"));
    if (invocation.args.positionals.size() > 1)
        return Unexpected(usage("chain takes one operation; send its fields on stdin"));

    const auto channel = io.open_channel();
    const auto operation =
        std::find_if(operations.begin(), operations.end(),
                     [&](const ChainOperation& candidate) { return candidate.name == name; });
    if (operation == operations.end())
        return refuse(
            *channel, io,
            notice_of(portus::ChainError::invalid_argument, "unknown operation '" + name + "'"));

    portus::ChainLineReader lines;
    const auto first = next_line(lines, *channel);
    if (!first)
        return refuse(*channel, io,
                      notice_of(portus::ChainError::invalid_argument,
                                "the request line is missing or too long"));
    const auto start = portus::parse_chain_start(*first);
    if (!start.value)
        return refuse(*channel, io, notice_of(portus::ChainError::invalid_argument, start.problem));
    const auto work = operation->prepare(fields_of(start.value->params), io);
    if (!work)
        return refuse(*channel, io,
                      {work.error().code, work.error().retryable, work.error().message});

    ChainSession session([&](std::string_view line) { return channel->write(line); }, io.err);
    if (const auto error = session.accept(*start.value, declaration_of(*operation)))
        return refuse(*channel, io, portus::chain_notice(*error));
    std::jthread reader([&] { read_cancels(lines, *channel, session); });
    const auto outcome = run_work(work.value(), session);
    session.complete(outcome);
    channel->stop_reading();
    reader.join();
    return 0;
}

} // namespace augur
