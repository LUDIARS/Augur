// Domain: test-lifecycle
#include "ledger/flag.hpp"

#include "ledger/fields.hpp"
#include "ledger/http.hpp"
#include "support/ids.hpp"
#include "support/js_parse.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"
#include "lapilli/url.hpp"

#include <algorithm>
#include <cstdlib>
#include <string_view>

namespace augur {

using zod::Json;

namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }

// text の at から続く数字を読む。1 文字も無ければ空
std::optional<double> number_from(std::string_view text, std::size_t at) {
    std::size_t end = at;
    while (end < text.size() && digit(text[end])) ++end;
    if (end == at) return std::nullopt;
    return std::strtod(std::string(text.substr(at, end - at)).c_str(), nullptr);
}

//"#12" か "Rv#12" (大文字と小文字は問わない) の番号。ほかの形なら空
std::optional<double> short_number(const std::string& value) {
    std::string_view rest = value;
    if (lapilli::text::ascii_iequals(rest.substr(0, 2), "rv")) rest.remove_prefix(2);
    if (!rest.starts_with('#') || !std::all_of(rest.begin() + 1, rest.end(), digit))
        return std::nullopt;
    return number_from(rest, 1);
}

// Revisor の PR の番号。版によって項目の名前が違う
std::optional<double> number_of(const Json& item) {
    for (const char* key : {"number", "reviewNumber", "localPrNumber", "sequenceNumber", "sequence",
                            "displayNumber"}) {
        const Json* value = member(item, key);
        if (value == nullptr) continue;
        if (value->is_number()) return value->get<double>();
        if (!value->is_string()) continue;
        const std::string text = value->get<std::string>();
        if (std::all_of(text.begin(), text.end(), digit))
            if (const auto number = number_from(text, 0)) return number;
    }
    const Json* label = member(item, "label");
    if (label == nullptr || label->is_null()) label = member(item, "displayId");
    if (label == nullptr || !label->is_string()) return std::nullopt;
    const std::string text = label->get<std::string>();
    for (std::size_t at = text.find('#'); at != std::string::npos; at = text.find('#', at + 1))
        if (const auto number = number_from(text, at + 1)) return number;
    return std::nullopt;
}

// 一覧の応答。配列そのものか、どれかの項目に入った配列
Json items_of(const Json& value) {
    if (value.is_array()) return value;
    for (const char* key : {"pullRequests", "items", "results", "data"})
        if (const Json* nested = member(value, key); nested != nullptr && nested->is_array())
            return *nested;
    return Json::array();
}

// token は Revisor の書く口を全部通すので、Revisor が待つこの PC の外へは送らない。
// 読めない URL は、fetch の誤りに任せる
bool leaves_this_machine(const std::string& base) {
    const auto url = lapilli::url::parse(base);
    return url && url->hostname != "localhost" && url->hostname != "[::1]" &&
           !(url->hostname.starts_with("127.") &&
             url->hostname.find_first_not_of("0123456789.") == std::string::npos);
}

// "#12" の形なら、開いている PR から探して Revisor の id に直す
Expected<std::string> resolve_pull_request(const std::string& base, const std::string& value,
                                           const HttpLimits& limits = HttpLimits()) {
    const auto wanted = short_number(value);
    if (!wanted) return value;
    const auto unavailable = [](auto result) {
        return because(std::move(result), "revisor-unavailable", true);
    };
    AUGUR_TRY(const HttpReply reply,
              unavailable(http_fetch("GET", base + "/v1/local-prs?view=summary&state=open",
                                     std::nullopt, {}, limits)));
    if (!reply.ok())
        return Unexpected(unavailable(failed("could not resolve " + value + ": Revisor returned " +
                                             std::to_string(reply.status))));
    AUGUR_TRY(const Json data, unavailable(reply.json()));
    for (const Json& item : items_of(data)) {
        if (!item.is_object() || number_of(item) != wanted) continue;
        const Json* id = member(item, "id");
        if (id != nullptr && id->is_string()) return id->get<std::string>();
        break;
    }
    return Unexpected(
        because(failed("pull request " + value + " was not found"), "pull-request-not-found"));
}

// { error: { … } } の中身。その形でなければ空
std::optional<Json> error_in(const std::string& body) {
    const auto parsed = js_parse(body);
    if (!parsed) return std::nullopt;
    const Json* error = member(*parsed, "error");
    if (error == nullptr || !error->is_object()) return std::nullopt;
    return *error;
}

std::string detail_of(const HttpReply& reply) {
    if (const auto error = error_in(reply.body)) {
        const Json *message = member(*error, "message"), *code = member(*error, "code");
        const bool named = code != nullptr && code->is_string();
        if (message != nullptr && message->is_string()) {
            const std::string prefix = named ? code->get<std::string>()
                                       : code == nullptr || code->is_null()
                                           ? std::to_string(reply.status)
                                           : stringify(*code);
            return prefix + ": " + message->get<std::string>();
        }
        if (named) return code->get<std::string>();
    }
    const std::string text = lapilli::text::js_trim(reply.body);
    return text.empty() ? "Revisor returned " + std::to_string(reply.status) : text;
}

// Revisor の決まった形の誤りか。違えば、その道がまだ無い版の 404 とみなす
bool answered_by_contract(const HttpReply& reply) {
    if (reply.content_type.find("json") == std::string::npos) return false;
    const auto error = error_in(reply.body);
    const Json* code = error ? member(*error, "code") : nullptr;
    return code != nullptr && code->is_string();
}

// 送る先と token。使えなければ、結果に残す outcome と理由
struct Route {
    std::string base, token;
};
struct Obstacle {
    const char *outcome, *reason, *detail;
};
BasicExpected<Route, Obstacle> route_to(const RevisorAddress& revisor) {
    Route route{revisor.url, lapilli::text::js_trim(revisor.token)};
    if (route.base.ends_with('/')) route.base.pop_back();
    if (route.token.empty())
        return BasicUnexpected(Obstacle{"not_supported", "revisor-token-missing",
                                        "not recorded in Revisor: AUGUR_REVISOR_TOKEN is not set"});
    if (!std::all_of(route.token.begin(), route.token.end(),
                     [](char c) { return c > ' ' && c <= '~'; }))
        return BasicUnexpected(
            Obstacle{"error", "revisor-token-invalid",
                     "not recorded in Revisor: AUGUR_REVISOR_TOKEN holds characters a token cannot "
                     "have"});
    if (leaves_this_machine(route.base))
        return BasicUnexpected(
            Obstacle{"error", "revisor-not-local",
                     "not recorded in Revisor: the workflow token is sent only to this machine "
                     "(localhost, 127.0.0.0/8, [::1])"});
    return route;
}

Json verification_body(const RunRecord& run, const std::optional<Json>& contracts) {
    const Json &verdict = run.at("verdict"), &bundle = run.at("bundle");
    Json summary = run.at("summary");
    if (contracts) summary["contracts"] = *contracts;
    Json body{{"source", "augur"},
              {"headSha", run.at("headSha")},
              {"runId", run.at("runId")},
              {"decision", "accept"},
              {"by", verdict.at("by")},
              {"at", verdict.at("at")},
              {"summary", summary},
              {"bundle", {{"kind", bundle.at("kind")}, {"testIds", bundle.at("testIds")}}},
              {"reportUrl", nullptr}};
    if (verdict.contains("note")) body["note"] = verdict.at("note");
    return body;
}

Expected<HttpReply> send_verification(const Route& route, const std::string& id,
                                      const RunRecord& run, const std::optional<Json>& contracts,
                                      const HttpLimits& limits = HttpLimits()) {
    return http_fetch(
        "POST",
        route.base + "/v1/local-prs/" + lapilli::url::encode_uri_component(id) + "/verification",
        verification_body(run, contracts), {{"authorization", "Bearer " + route.token}}, limits);
}

struct Answer {
    const char *outcome, *reason;
    std::string detail;
};
Answer read_answer(const HttpReply& reply) {
    if (reply.ok()) return {"ok", "", ""};
    if (reply.status == 404 && !answered_by_contract(reply))
        return {"not_supported", "revisor-unsupported",
                "Revisor verification route is not available"};
    if (reply.status == 400 || reply.status == 404 || reply.status == 409)
        return {"rejected", "revisor-refused", detail_of(reply)};
    return {"error", reply.status >= 500 ? "revisor-unavailable" : "revisor-refused",
            detail_of(reply)};
}

Unexpected not_flaggable(const char* message, const char* reason) {
    return Unexpected(because(failed(message, 1), reason));
}

} // namespace

Expected<Done> check_flaggable(const RunRecord& run) {
    // 実行計画から封印した記録を外からの検証として使ってよいかは未決
    // (spec/interface/execution-plan.md §11)
    if (run.contains("plan"))
        return not_flaggable("a run sealed from an execution plan cannot be flagged", "run-sealed");
    if (run.at("status") != "passed")
        return not_flaggable("run status must be passed before flagging", "run-not-passed");
    const Json* verdict = member(run, "verdict");
    if (verdict == nullptr || verdict->at("decision") != "accept")
        return not_flaggable("an accept verdict is required before flagging",
                             verdict == nullptr ? "verdict-missing" : "verdict-rejected");
    return Done{};
}

Json flag_run(const RunRecord& run, const std::string& pull_request, const RevisorAddress& revisor,
              const std::optional<Json>& contracts) {
    const std::string at = to_iso(now());
    const auto result = [&](const std::string& id, const char* outcome, const std::string& detail) {
        Json flag{{"target", "revisor"}, {"pullRequestId", id}, {"at", at}, {"outcome", outcome}};
        if (!detail.empty()) flag["detail"] = js_cut(detail, 0, 2000);
        return flag;
    };
    const auto route = route_to(revisor);
    if (!route) return result(pull_request, route.error().outcome, route.error().detail);
    const auto id = resolve_pull_request(route->base, pull_request);
    if (!id) return result(pull_request, "rejected", id.error().message);
    const auto reply = send_verification(route.value(), id.value(), run, contracts);
    if (!reply) return result(id.value(), "error", reply.error().message);
    const Answer answer = read_answer(reply.value());
    return result(id.value(), answer.outcome, answer.detail);
}

Expected<std::string> deliver_flag(const RunRecord& run, const std::string& pull_request,
                                   const RevisorAddress& revisor,
                                   const std::optional<Json>& contracts, const Step& root,
                                   Step& check) {
    constexpr std::chrono::seconds each{30};
    const auto route = route_to(revisor);
    if (!route) {
        const Error error = because(failed(route.error().detail), route.error().reason);
        check.fail(error);
        return Unexpected(error);
    }
    const Json& summary = run.at("summary");
    check.done({{"total", summary.at("total")}, {"passed", summary.at("passed")}});
    std::string id = pull_request, before = check.unit();
    if (short_number(pull_request)) {
        Step resolve = root.plan({.name = "resolve", .after = before});
        if (!resolve.start()) return Unexpected(resolve.not_started());
        AUGUR_TRY(id, resolve.guard(
                          resolve_pull_request(route->base, pull_request, {each, root.stop()})));
        resolve.done({{"pullRequest", id}});
        before = resolve.unit();
    }
    Step send = root.plan({.name = "send", .after = before});
    if (!send.start()) return Unexpected(send.not_started());
    // 送り始めたら、取り消されても答えを待つ。届いたかどうかが分からなくなるため
    AUGUR_TRY(const HttpReply reply,
              send.guard(because(send_verification(route.value(), id, run, contracts, {each}),
                                 "revisor-unavailable", true),
                         StepEffect::unknown));
    if (const Answer answer = read_answer(reply); !reply.ok()) {
        const bool unavailable = reply.status >= 500;
        const Error error = because(failed(answer.detail), answer.reason, unavailable);
        send.fail(error, unavailable ? StepEffect::unknown : StepEffect::none);
        return Unexpected(error);
    }
    send.done(Json::object(), StepEffect::committed);
    return id;
}

} // namespace augur
