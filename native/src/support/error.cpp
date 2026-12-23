#include "support/error.hpp"

namespace augur {

Error invalid(std::vector<zod::Issue> issues) {
    Error error;
    error.exit_code = 1;
    if (issues.empty()) {
        error.message = "request is invalid";
        return error;
    }
    std::string path;
    for (const zod::Json& part : issues.front().path) {
        if (!path.empty()) path += '.';
        path += part.is_string() ? part.get<std::string>() : lapilli::json::stringify(part);
    }
    error.message = path.empty() ? issues.front().message : path + ": " + issues.front().message;
    error.issues = std::move(issues);
    return error;
}

std::string node_message(const Error& error) {
    return error.issues.empty() ? error.message : zod::error_message(error.issues);
}

Expected<zod::Json> parse_with(const zod::Schema& schema, const zod::Json& value) {
    zod::Result result = zod::safe_parse(schema, &value);
    if (!result.success()) return Unexpected(invalid(std::move(result.issues)));
    return std::move(*result.data);
}

} // namespace augur
