// Domain: service-runtime
// augur chain の決まり: 一行目の要求、規定時間での応答、続きの行、取消、断り方。
#include "app/chain_operation.hpp"
#include "portus/chain_call.hpp"
#include "portus/chain_json.hpp"

#include "lapilli/test/check.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

using augur::ChainOperation;
using augur::ChainRefusal;
using augur::ChainWork;
using augur::Error;
using augur::Expected;
using augur::Step;
using augur::StepEffect;
using augur::zod::Json;

namespace {

constexpr const char* start_line =
    R"({"value":3,"ctx":{"chain":"c-1","call":"1.2","unitLimit":32}})"
    "\n";

// 標準入出力の代わり。届く塊と、書かれた行を持つ
struct Wire {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::string> input;
    std::vector<portus::ChainLine> lines;
    bool closed = false, stopped = false, reader_left = false;

    void send(std::string chunk) {
        const std::scoped_lock lock(mutex);
        input.push_back(std::move(chunk));
        changed.notify_all();
    }
    // 何行目かが書かれるまで待つ
    portus::ChainLine wait_line(std::size_t index) {
        std::unique_lock lock(mutex);
        if (!changed.wait_for(lock, std::chrono::seconds(20), [&] { return lines.size() > index; }))
            throw lapilli::test::Failure("a line did not arrive");
        return lines[index];
    }
};

class FakeChannel final : public augur::ChainChannel {
public:
    explicit FakeChannel(Wire& wire) : wire_(wire) {}
    std::optional<std::string> read() override {
        std::unique_lock lock(wire_.mutex);
        wire_.changed.wait(lock,
                           [&] { return !wire_.input.empty() || wire_.closed || wire_.stopped; });
        if (wire_.stopped || wire_.input.empty()) return std::nullopt;
        std::string chunk = std::move(wire_.input.front());
        wire_.input.pop_front();
        return chunk;
    }
    void stop_reading() override {
        const std::scoped_lock lock(wire_.mutex);
        wire_.stopped = true;
        wire_.changed.notify_all();
    }
    bool write(std::string_view bytes) override {
        const std::scoped_lock lock(wire_.mutex);
        if (wire_.reader_left) return false;
        if (!bytes.ends_with('\n')) throw lapilli::test::Failure("a line has no end");
        auto parsed = portus::parse_chain_line(bytes.substr(0, bytes.size() - 1));
        if (!parsed.value) throw lapilli::test::Failure("not a line: " + std::string(bytes));
        wire_.lines.push_back(std::move(*parsed.value));
        wire_.changed.notify_all();
        return true;
    }

private:
    Wire& wire_;
};

struct Ran {
    int code = 0;
    std::string errors;
};

Ran serve(Wire& wire, const ChainOperation& operation, std::vector<std::string> words = {}) {
    if (words.empty()) words = {"chain", std::string(operation.name)};
    Ran out;
    augur::Io io;
    io.err = [&](std::string_view text) { out.errors += text; };
    io.open_channel = [&] { return std::make_unique<FakeChannel>(wire); };
    const augur::Invocation invocation{augur::parse_args(words).value(), words};
    const auto code = augur::serve_chain(std::span(&operation, 1), invocation, io);
    out.code = code ? code.value() : code.error().exit_code;
    if (!code) out.errors += code.error().message;
    return out;
}

ChainOperation operation(augur::BasicExpected<ChainWork, ChainRefusal> (*prepare)(const Json&,
                                                                                  const augur::Io&),
                         std::int64_t timeout_ms = 60000) {
    return {.name = "test.sample", .root = "sample", .timeout_ms = timeout_ms, .prepare = prepare};
}

// 行を重ねた、最後の姿
portus::ChainEnvelope whole(const std::vector<portus::ChainLine>& lines) {
    portus::ChainEnvelope out;
    for (const auto& line : lines) {
        LAPILLI_CHECK(line.envelope.has_value());
        for (const auto& row : line.envelope->trace) {
            std::erase_if(out.trace, [&](const auto& known) { return known.unit == row.unit; });
            out.trace.push_back(row);
        }
        out.state = line.envelope->state;
        if (line.envelope->data) out.data = line.envelope->data;
    }
    return out;
}

const portus::ChainUnit& row(const portus::ChainEnvelope& envelope, std::string_view unit) {
    for (const auto& candidate : envelope.trace)
        if (candidate.unit == unit) return candidate;
    throw lapilli::test::Failure("no unit " + std::string(unit));
}

// 止める合図か、上限まで待つ
bool wait_stop(const Step& step, std::chrono::milliseconds limit) {
    const auto until = std::chrono::steady_clock::now() + limit;
    while (!step.stop_requested() && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return step.stop_requested();
}

} // namespace

LAPILLI_TEST("規定時間に終わる仕事は、終端の一行だけを書く") {
    Wire wire;
    wire.send(start_line);
    const Ran ran = serve(
        wire, operation([](const Json& params,
                           const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
            return ChainWork([value = params.at("value").get<double>(),
                              keys = params.size()](Step& root) -> Expected<Json> {
                Step read = root.begin({.name = "read"});
                read.done({{"value", value}, {"keys", keys}});
                Step store = root.begin({.name = "store", .after = read.unit()});
                store.done(Json::object(), StepEffect::committed);
                return Json{{"stored", true}};
            });
        }));
    LAPILLI_CHECK_EQ(ran.code, 0);
    LAPILLI_CHECK_EQ(ran.errors, std::string());
    LAPILLI_CHECK_EQ(wire.lines.size(), std::size_t{1});
    LAPILLI_CHECK(wire.lines[0].kind == portus::ChainLine::Kind::response);
    const auto& envelope = *wire.lines[0].envelope;
    LAPILLI_CHECK_EQ(envelope.chain, std::string("c-1"));
    LAPILLI_CHECK_EQ(envelope.call, std::string("1.2"));
    LAPILLI_CHECK(envelope.state == portus::ChainState::succeeded);
    LAPILLI_CHECK(envelope.data->at("stored").as_bool());
    // ctx は、操作に渡らない
    LAPILLI_CHECK_EQ(row(envelope, "1.2.1").result->dump(), std::string(R"({"value":3,"keys":1})"));
    LAPILLI_CHECK_EQ(row(envelope, "1.2.2").after, std::string("1.2.1"));
    LAPILLI_CHECK(row(envelope, "1.2.2").effect == portus::UnitEffect::committed);
}

LAPILLI_TEST("長い仕事は、規定時間で pending を書き、続きを一行ずつ書く") {
    Wire wire;
    wire.send(R"({"ctx":{"chain":"c-1","call":"1","unitLimit":32,"waitMs":50}})"
              "\n");
    serve(wire, operation([](const Json&,
                             const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
              return ChainWork([](Step& root) -> Expected<Json> {
                  for (const char* key : {"a", "b"}) {
                      Step call = root.begin({.name = "call", .key = key});
                      std::this_thread::sleep_for(std::chrono::milliseconds(120));
                      call.done({{"total", 1}});
                  }
                  return Json::object();
              });
          }));
    LAPILLI_CHECK(wire.lines.at(0).kind == portus::ChainLine::Kind::response);
    LAPILLI_CHECK(wire.lines[0].envelope->state == portus::ChainState::pending);
    LAPILLI_CHECK(row(*wire.lines[0].envelope, "1.1").status == portus::UnitStatus::running);
    LAPILLI_CHECK(wire.lines.size() >= 3);
    for (std::size_t index = 1; index < wire.lines.size(); ++index) {
        LAPILLI_CHECK(wire.lines[index].kind == portus::ChainLine::Kind::push);
        LAPILLI_CHECK(wire.lines[index].envelope->seq > wire.lines[index - 1].envelope->seq);
    }
    const auto last = whole(wire.lines);
    LAPILLI_CHECK(last.state == portus::ChainState::succeeded);
    LAPILLI_CHECK_EQ(row(last, "1.2").key, std::string("b"));
}

LAPILLI_TEST("必須の単位の失敗は、理由を行に、文面を標準エラーに出す") {
    Wire wire;
    wire.send(start_line);
    const Ran ran = serve(
        wire, operation([](const Json&,
                           const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
            return ChainWork([](Step& root) -> Expected<Json> {
                Step select = root.begin({.name = "select"});
                const Step record = root.plan({.name = "record", .after = select.unit()});
                AUGUR_TRY(const int count,
                          select.guard(Expected<int>(augur::Unexpected(augur::because(
                              augur::failed("test bundle is empty", 3), "bundle-empty")))));
                return Json{{"count", count}};
            });
        }));
    // 終了コードは、仕事の結果を表さない
    LAPILLI_CHECK_EQ(ran.code, 0);
    LAPILLI_CHECK_EQ(ran.errors, std::string("error: test bundle is empty\n"));
    const auto last = whole(wire.lines);
    LAPILLI_CHECK(last.state == portus::ChainState::failed);
    LAPILLI_CHECK_EQ(row(last, "1.2").error->kind, std::string("child-failed"));
    LAPILLI_CHECK_EQ(row(last, "1.2.1").error->kind, std::string("bundle-empty"));
    LAPILLI_CHECK(row(last, "1.2.2").status == portus::UnitStatus::skipped);
}

LAPILLI_TEST("任意の単位の失敗では、後ろへ進む。名前の無い失敗は internal-error にする") {
    Wire wire;
    wire.send(start_line);
    serve(wire, operation([](const Json&,
                             const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
              return ChainWork([](Step& root) -> Expected<Json> {
                  Step registry = root.begin({.name = "registry", .required = false});
                  registry.fail(augur::failed("disk full"), StepEffect::unknown);
                  root.begin({.name = "next", .after = registry.unit()}).done();
                  return Json::object();
              });
          }));
    const auto last = whole(wire.lines);
    LAPILLI_CHECK(last.state == portus::ChainState::succeeded);
    LAPILLI_CHECK_EQ(row(last, "1.2.1").error->kind, std::string("internal-error"));
    LAPILLI_CHECK(row(last, "1.2.2").status == portus::UnitStatus::succeeded);
}

LAPILLI_TEST("取消の行で仕事が止まり、根は cancelled になる") {
    Wire wire;
    wire.send(R"({"ctx":{"chain":"c-1","call":"1","unitLimit":32,"waitMs":20}})"
              "\n");
    std::thread caller([&] {
        LAPILLI_CHECK(wire.wait_line(0).envelope->state == portus::ChainState::pending);
        wire.send("not json\n"); // 取消でない行は読み飛ばす
        wire.send(portus::chain_line_cancel({"x-1", "user"}));
    });
    serve(wire, operation([](const Json&,
                             const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
              return ChainWork([](Step& root) -> Expected<Json> {
                  Step call = root.begin({.name = "call"});
                  const Step record = root.plan({.name = "record", .after = call.unit()});
                  if (!wait_stop(call, std::chrono::seconds(20)))
                      return augur::Unexpected(augur::failed("was not stopped"));
                  AUGUR_TRY([[maybe_unused]] const int none,
                            call.guard(Expected<int>(augur::Unexpected(augur::stopped_error()))));
                  return Json::object();
              });
          }));
    caller.join();
    const auto last = whole(wire.lines);
    LAPILLI_CHECK(last.state == portus::ChainState::cancelled);
    LAPILLI_CHECK(row(last, "1.1").status == portus::UnitStatus::cancelled);
    LAPILLI_CHECK(row(last, "1.2").status == portus::UnitStatus::skipped);
}

LAPILLI_TEST("期限を過ぎたら timed_out を書き、仕事にも止まるよう知らせる") {
    Wire wire;
    wire.send(start_line);
    serve(wire,
          operation(
              [](const Json&, const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
                  return ChainWork([](Step& root) -> Expected<Json> {
                      Step call = root.begin({.name = "call"});
                      LAPILLI_CHECK(wait_stop(call, std::chrono::seconds(20)));
                      return augur::Unexpected(augur::stopped_error());
                  });
              },
              100));
    const auto last = whole(wire.lines);
    LAPILLI_CHECK(last.state == portus::ChainState::timed_out);
    LAPILLI_CHECK(row(last, "1.2.1").status == portus::UnitStatus::timed_out);
}

LAPILLI_TEST("読む相手がいなくなったら、仕事を止める") {
    Wire wire;
    wire.reader_left = true;
    wire.send(R"({"ctx":{"chain":"c-1","call":"1","unitLimit":32,"waitMs":20}})"
              "\n");
    static bool stopped = false;
    serve(wire, operation([](const Json&,
                             const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
              return ChainWork([](Step& root) -> Expected<Json> {
                  stopped = wait_stop(root, std::chrono::seconds(20));
                  return augur::Unexpected(augur::stopped_error());
              });
          }));
    LAPILLI_CHECK(stopped);
}

LAPILLI_TEST("例外、終えていない単位、運べない結果でも、終端の行を書く") {
    using Prepare =
        augur::BasicExpected<ChainWork, ChainRefusal> (*)(const Json&, const augur::Io&);
    const Prepare throws = [](const Json&,
                              const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
        return ChainWork([](Step& root) -> Expected<Json> {
            const Step call = root.begin({.name = "call"});
            throw std::runtime_error("boom");
        });
    };
    const Prepare fraction = [](const Json&,
                                const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
        return ChainWork([](Step& root) -> Expected<Json> {
            root.begin({.name = "call"}).done({{"ms", 0.5}});
            return Json::object();
        });
    };
    const Prepare left_open =
        [](const Json&, const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
        return ChainWork([](Step& root) -> Expected<Json> {
            const Step forgotten = root.plan({.name = "forgotten"});
            return Json::object();
        });
    };
    for (const Prepare prepare : {throws, fraction, left_open}) {
        Wire wire;
        wire.send(start_line);
        LAPILLI_CHECK_EQ(serve(wire, operation(prepare)).code, 0);
        LAPILLI_CHECK(whole(wire.lines).state == portus::ChainState::failed);
    }
}

LAPILLI_TEST("要求を断るときは error の一行だけを書き、何も始めない") {
    const auto never = operation(
        [](const Json& params, const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
            if (params.contains("value"))
                return augur::BasicUnexpected(augur::bad_request(augur::usage("value: not known")));
            return ChainWork([](Step&) -> Expected<Json> { return Json::object(); });
        });
    const auto refusal = [&](const std::string& line, std::vector<std::string> words = {}) {
        Wire wire;
        wire.closed = true;
        if (!line.empty()) wire.input.push_back(line);
        const Ran ran = serve(wire, never, std::move(words));
        LAPILLI_CHECK_EQ(ran.code, 1);
        LAPILLI_CHECK_EQ(wire.lines.size(), std::size_t{1});
        LAPILLI_CHECK(!ran.errors.empty());
        return wire.lines[0].notice->code;
    };
    LAPILLI_CHECK_EQ(refusal(start_line), std::string("AUGUR_INVALID_ARGUMENT"));
    const std::string invalid = "CHAIN_INVALID_ARGUMENT";
    LAPILLI_CHECK_EQ(refusal(""), invalid);                // 何も来ない
    LAPILLI_CHECK_EQ(refusal(R"({"value":1})"), invalid);  // 改行が無い
    LAPILLI_CHECK_EQ(refusal("{\"value\":1}\n"), invalid); // ctx が無い
    LAPILLI_CHECK_EQ(refusal("[]\n"), invalid);
    LAPILLI_CHECK_EQ(refusal(start_line, {"chain", "test.other"}), invalid);
    LAPILLI_CHECK_EQ(
        refusal(
            R"({"ctx":{"chain":"c-1","call":"1","unitLimit":1,"deadline":"2020-01-01T00:00:00.000Z"}})"
            "\n"),
        invalid);
    Wire unused;
    LAPILLI_CHECK_EQ(serve(unused, never, {"chain"}).code, 1); // 操作の名前が無い
    LAPILLI_CHECK(unused.lines.empty());
}

LAPILLI_TEST("一行目は、いくつに分かれて届いてもよい") {
    Wire wire;
    const std::string line = R"({"ctx":{"chain":"c-1","call":"1","unitLimit":8}})"
                             "\r\n";
    for (const char byte : line) wire.send(std::string(1, byte));
    serve(wire, operation([](const Json&,
                             const augur::Io&) -> augur::BasicExpected<ChainWork, ChainRefusal> {
              return ChainWork([](Step&) -> Expected<Json> { return Json::object(); });
          }));
    LAPILLI_CHECK(whole(wire.lines).state == portus::ChainState::succeeded);
}
