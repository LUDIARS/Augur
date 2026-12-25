// Domain: test-lifecycle
#pragma once
// Revisor と Praeforma を呼ぶ fetch。失敗の文は Node の fetch と同じにする。
#include "support/error.hpp"

#include "lapilli/http/common.hpp"

#include <atomic>
#include <chrono>
#include <optional>
#include <string>

namespace augur {

struct HttpReply {
    int status = 0;
    std::string content_type; // 小文字。無ければ空
    std::string body;

    [[nodiscard]] bool ok() const { return status >= 200 && status <= 299; }
    [[nodiscard]] Expected<zod::Json> json() const; // Response#json
};

// Thread-safety: thread-compatible。stop の指す旗だけは、別のスレッドから立ててよい
struct HttpLimits {
    std::chrono::seconds timeout{300};       // 応答の始まりまで。Node の fetch の既定
    const std::atomic<bool>* stop = nullptr; // 真になったら、待つのをやめる
};
// body があれば JSON として送る。止められたら stopped_error
Expected<HttpReply> http_fetch(const std::string& method, const std::string& url,
                               const std::optional<zod::Json>& body = std::nullopt,
                               lapilli::http::Headers headers = {},
                               const HttpLimits& limits = HttpLimits());

} // namespace augur
