// Domain: test-lifecycle
#include "authoring/http.hpp"

#include "lapilli/http/client.hpp"

namespace augur::authoring {

namespace {

HttpAnswer get(const std::string& url, std::chrono::milliseconds timeout, bool keep_body,
               const std::atomic<bool>* stop) {
    HttpAnswer answer;
    lapilli::http::ClientRequest request;
    request.url = url;
    request.cancel = stop;
    request.headers = {{"accept", "*/*"}, {"accept-language", "*"}, {"sec-fetch-mode", "cors"}};
    request.user_agent = "node";
    request.redirect = lapilli::http::RedirectMode::follow;
    request.max_redirects = 20;
    request.timeout = timeout;
    request.connect_timeout = timeout;
    request.max_body = lapilli::unlimited;
    request.on_head = [&](const lapilli::http::ClientResponse& head) {
        answer.status = head.status;
    };
    request.on_chunk = [&](std::string_view chunk) {
        if (keep_body) answer.body += chunk;
        return true;
    };
    lapilli::http::FetchFailure failure;
    if (!lapilli::http::try_fetch(request, &failure))
        answer.error = failure.kind == lapilli::http::FetchErrorKind::timeout
                           ? "This operation was aborted"
                       : answer.status ? "terminated"
                                       : "fetch failed";
    return answer;
}

} // namespace

HttpAnswer http_get(const std::string& url, std::chrono::milliseconds timeout, bool keep_body) {
    return get(url, timeout, keep_body, nullptr);
}

HttpGet http_get_until(const std::atomic<bool>* stop) {
    return [stop](const std::string& url, std::chrono::milliseconds timeout, bool keep_body) {
        return get(url, timeout, keep_body, stop);
    };
}

} // namespace augur::authoring
