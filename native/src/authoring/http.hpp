// Domain: test-lifecycle
#pragma once
// fetch(url) の GET のうち、この部で使う分。失敗の文は Node の fetch と同じにする。
#include <atomic>
#include <chrono>
#include <functional>
#include <optional>
#include <string>

namespace augur::authoring {

struct HttpAnswer {
    std::optional<int> status;        // 応答の頭まで届いた
    std::string body;                 // keep_body のときだけ
    std::optional<std::string> error; // 途中で失敗した ("fetch failed" など)
};

using HttpGet = std::function<HttpAnswer(const std::string& url, std::chrono::milliseconds timeout,
                                         bool keep_body)>;
HttpAnswer http_get(const std::string& url, std::chrono::milliseconds timeout, bool keep_body);
// stop が真になったら、待つのをやめる http_get
HttpGet http_get_until(const std::atomic<bool>* stop);

} // namespace augur::authoring
