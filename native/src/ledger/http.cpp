// Domain: test-lifecycle
#include "ledger/http.hpp"

#include "support/js_parse.hpp"
#include "support/js_text.hpp"
#include "support/steps.hpp"

#include "lapilli/http/client.hpp"
#include "lapilli/text.hpp"

#include <chrono>

namespace augur {

namespace http = lapilli::http;

Expected<zod::Json> HttpReply::json() const {
    std::string why;
    auto value = js_parse(body, &why);
    if (!value) return Unexpected(failed(why));
    return std::move(*value);
}

Expected<HttpReply> http_fetch(const std::string& method, const std::string& url,
                               const std::optional<zod::Json>& body, http::Headers headers,
                               const HttpLimits& limits) {
    http::ClientRequest request;
    request.method = method;
    request.url = url;
    request.headers = std::move(headers);
    request.user_agent = "augur";
    // Node の fetch の既定: 接続 10 秒、転送は 20 回まで追う
    request.connect_timeout = std::chrono::seconds(10);
    request.timeout = limits.timeout;
    request.cancel = limits.stop;
    request.redirect = http::RedirectMode::follow;
    request.max_redirects = 20;
    if (body) {
        request.headers.emplace_back("content-type", "application/json");
        request.body = stringify(*body);
    }
    http::FetchFailure failure;
    const auto response = http::try_fetch(request, &failure);
    if (!response) {
        if (failure.kind == http::FetchErrorKind::cancelled) return Unexpected(stopped_error());
        if (failure.kind == http::FetchErrorKind::invalid_url)
            return Unexpected(failed("Failed to parse URL from " + url));
        if (failure.kind == http::FetchErrorKind::credentials)
            return Unexpected(failed(
                "Request cannot be constructed from a URL that includes credentials: " + url));
        return Unexpected(failed("fetch failed"));
    }
    HttpReply reply;
    reply.status = response->status;
    reply.content_type =
        lapilli::text::ascii_lower(response->header("content-type").value_or(std::string()));
    reply.body = lapilli::text::sanitize_utf8(response->body);
    if (constexpr std::string_view mark = "\xEF\xBB\xBF"; reply.body.starts_with(mark))
        reply.body.erase(0, mark.size());
    return reply;
}

} // namespace augur
