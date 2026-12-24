// Domain: test-lifecycle
#include "mcp/server.hpp"

#include "support/js_parse.hpp"
#include "support/js_text.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace augur::mcp {

namespace {

constexpr std::array<std::string_view, 5> protocol_versions{
    "2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05", "2024-10-07"};

const Json* field(const Json* object, const char* key) {
    if (object == nullptr || !object->is_object()) return nullptr;
    const auto found = object->find(key);
    return found == object->end() ? nullptr : &*found;
}

// 頼みの形の検査。SDK は zod 4 を使うので、文は support/zod (zod 3) とは違う
class Shape {
public:
    void expect(const Json* value, std::string_view type, std::vector<std::string> path) {
        const std::string received = zod::parsed_type(value);
        if (received == (type == "record" ? "object" : type)) return;
        problems_.push_back({{"expected", type},
                             {"code", "invalid_type"},
                             {"path", std::move(path)},
                             {"message", "Invalid input: expected " + std::string(type) +
                                             ", received " + received}});
    }
    void expect_optional(const Json* value, std::string_view type, std::vector<std::string> path) {
        if (value != nullptr) expect(value, type, std::move(path));
    }
    [[nodiscard]] std::optional<Reply> failure() const {
        if (problems_.empty()) return std::nullopt;
        return Failure{internal_error, stringify(problems_, 2)};
    }

private:
    Json problems_ = Json::array();
};

struct Message {
    std::optional<Json> id; // 無ければ知らせ
    std::string method;
    std::optional<Json> params;
};

bool only_keys(const Json& object, std::initializer_list<std::string_view> allowed) {
    return std::all_of(object.items().begin(), object.items().end(), [&](const auto& item) {
        return std::find(allowed.begin(), allowed.end(), item.key()) != allowed.end();
    });
}

bool is_id(const Json& value) {
    if (value.is_string()) return true;
    if (!value.is_number()) return false;
    const double number = value.get<double>();
    return std::trunc(number) == number && std::abs(number) <= 9007199254740991.0;
}

// JSON-RPC の頼みか知らせ。SDK と同じく、形の合わない行には何も答えない
std::optional<Message> read_message(std::string line) {
    if (line.ends_with('\r')) line.pop_back();
    const auto value = js_parse(line, nullptr, LoneSurrogates::keep);
    if (!value || !value->is_object() || !only_keys(*value, {"jsonrpc", "id", "method", "params"}))
        return std::nullopt;
    const Json *version = field(&*value, "jsonrpc"), *id = field(&*value, "id"),
               *method = field(&*value, "method"), *params = field(&*value, "params"),
               *meta = field(params, "_meta");
    if (version == nullptr || *version != "2.0" || method == nullptr || !method->is_string() ||
        (id != nullptr && !is_id(*id)) || (params != nullptr && !params->is_object()) ||
        (meta != nullptr && !meta->is_object()))
        return std::nullopt;
    Message message;
    if (id != nullptr) message.id = *id;
    message.method = method->get<std::string>();
    if (params != nullptr) message.params = *params;
    return message;
}

Reply initialize(const Json* params) {
    Shape shape;
    shape.expect(params, "object", {"params"});
    const Json *version = field(params, "protocolVersion"), *client = field(params, "clientInfo");
    if (params != nullptr) {
        shape.expect(version, "string", {"params", "protocolVersion"});
        shape.expect(field(params, "capabilities"), "object", {"params", "capabilities"});
        shape.expect(client, "object", {"params", "clientInfo"});
        if (client != nullptr && client->is_object())
            for (const char* key : {"name", "version"})
                shape.expect(field(client, key), "string", {"params", "clientInfo", key});
    }
    if (auto failure = shape.failure()) return *failure;
    const std::string asked = version->get<std::string>();
    const bool known = std::find(protocol_versions.begin(), protocol_versions.end(), asked) !=
                       protocol_versions.end();
    const Json changes{{"listChanged", true}};
    return Json{{"protocolVersion", known ? asked : std::string(protocol_versions.front())},
                {"capabilities", {{"tools", changes}, {"resources", changes}}},
                {"serverInfo", {{"name", "augur"}, {"version", "0.1.0"}}}};
}

Reply listing(const Json* params, const char* name, const Json& items) {
    Shape shape;
    shape.expect_optional(field(params, "cursor"), "string", {"params", "cursor"});
    if (auto failure = shape.failure()) return *failure;
    return Json{{name, items}};
}

Reply call_tool(const Json* params, const Handlers& handlers) {
    if (const Json* task = field(params, "task"); task != nullptr && task->is_object())
        return Failure{internal_error,
                       "Server does not support task creation (required for tools/call)"};
    Shape shape;
    shape.expect(params, "object", {"params"});
    const Json *name = field(params, "name"), *arguments = field(params, "arguments");
    if (params != nullptr) {
        shape.expect(name, "string", {"params", "name"});
        shape.expect_optional(arguments, "record", {"params", "arguments"});
    }
    if (auto failure = shape.failure()) return *failure;
    return handlers.call_tool(name->get<std::string>(), arguments);
}

Reply read_resource(const Json* params, const Handlers& handlers) {
    Shape shape;
    shape.expect(params, "object", {"params"});
    const Json* uri = field(params, "uri");
    if (params != nullptr) shape.expect(uri, "string", {"params", "uri"});
    if (auto failure = shape.failure()) return *failure;
    return handlers.read_resource(uri->get<std::string>());
}

class Session {
public:
    Session(const Handlers& handlers, const std::function<void(std::string_view)>& write)
        : handlers_(handlers), write_(write) {}
    ~Session() { wait(true); }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    void receive(const Message& message) {
        const Json* params = message.params ? &*message.params : nullptr;
        if (!message.id) {
            if (message.method == "notifications/cancelled") cancel(field(params, "requestId"));
            return;
        }
        const std::string& method = message.method;
        if (method == "tools/call" || method == "resources/read") {
            start(message);
        } else if (method == "ping") {
            answer(*message.id, Json::object());
        } else if (method == "initialize") {
            answer(*message.id, initialize(params));
        } else if (method == "tools/list") {
            answer(*message.id, listing(params, "tools", handlers_.tools));
        } else if (method == "resources/list") {
            answer(*message.id, listing(params, "resources", Json::array()));
        } else if (method == "resources/templates/list") {
            answer(*message.id, listing(params, "resourceTemplates", handlers_.resource_templates));
        } else {
            answer(*message.id, Failure{method_not_found, "Method not found"});
        }
    }

private:
    struct Call {
        std::string id; // JSON で書いた番号
        bool cancelled = false, finished = false;
        std::thread thread;
    };

    const Handlers& handlers_;
    const std::function<void(std::string_view)>& write_;
    std::mutex mutex_; // 書き出しと calls_
    std::list<Call> calls_;

    void answer(const Json& id, const Reply& reply) {
        const std::scoped_lock lock(mutex_);
        send(id, reply);
    }

    void send(const Json& id, const Reply& reply) {
        Json out;
        if (const auto* result = std::get_if<Json>(&reply)) {
            out = {{"result", *result}, {"jsonrpc", "2.0"}, {"id", id}};
        } else {
            const Failure& failure = std::get<Failure>(reply);
            out = {{"jsonrpc", "2.0"},
                   {"id", id},
                   {"error", {{"code", failure.code}, {"message", failure.message}}}};
        }
        write_(stringify(out) + "\n");
    }

    void start(const Message& message) {
        wait(false);
        const std::scoped_lock lock(mutex_);
        Call& call = calls_.emplace_back();
        call.id = stringify(*message.id);
        call.thread = std::thread([this, &call, message] {
            Reply reply;
            try {
                const Json* params = message.params ? &*message.params : nullptr;
                reply = message.method == "tools/call" ? call_tool(params, handlers_)
                                                       : read_resource(params, handlers_);
            } catch (const std::exception& error) {
                reply = Failure{internal_error, error.what()};
            }
            const std::scoped_lock finished(mutex_);
            if (!call.cancelled) send(*message.id, reply);
            call.finished = true;
        });
    }

    // 取り消された頼みには答えない。動いているものは最後まで動く (Node 版と同じ)
    void cancel(const Json* id) {
        if (id == nullptr || !is_id(*id)) return;
        const std::string target = stringify(*id);
        const std::scoped_lock lock(mutex_);
        for (Call& call : calls_)
            if (call.id == target) call.cancelled = true;
    }

    // 終わったスレッドを片付ける。all なら全部が終わるまで待つ
    void wait(bool all) {
        std::list<Call> done;
        {
            const std::scoped_lock lock(mutex_);
            for (auto call = calls_.begin(); call != calls_.end();) {
                const auto next = std::next(call);
                if (all || call->finished) done.splice(done.end(), calls_, call);
                call = next;
            }
        }
        for (Call& call : done) call.thread.join();
    }
};

} // namespace

void serve(const Handlers& handlers, const std::function<std::optional<std::string>()>& read_line,
           const std::function<void(std::string_view)>& write) {
    Session session(handlers, write);
    while (auto line = read_line())
        if (const auto message = read_message(std::move(*line))) session.receive(*message);
}

} // namespace augur::mcp
