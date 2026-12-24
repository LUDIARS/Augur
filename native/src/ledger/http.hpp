// Domain: test-lifecycle
#pragma once
// Revisor と Praeforma を呼ぶ fetch。失敗の文は Node の fetch と同じにする。
#include "support/error.hpp"

#include "lapilli/http/common.hpp"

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

// body があれば JSON として送る
Expected<HttpReply> http_fetch(const std::string& method, const std::string& url,
                               const std::optional<zod::Json>& body = std::nullopt,
                               lapilli::http::Headers headers = {});

} // namespace augur
