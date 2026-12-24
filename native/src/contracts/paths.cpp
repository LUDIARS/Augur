// Domain: contract-observation
#include "contracts/paths.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace augur::contracts {

namespace {

std::string forward_slashes(std::string_view path) {
    std::string out(path);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

std::string_view without_dot_slash(std::string_view path) {
    return path.starts_with("./") ? path.substr(2) : path;
}

std::vector<std::string> segments(std::string_view path) {
    std::vector<std::string> out;
    for (std::string& part : lapilli::text::split(path, '/'))
        if (!part.empty() && part != ".") out.push_back(std::move(part));
    return out;
}

template <std::size_t N>
bool has_extension(std::string_view path, const std::array<std::string_view, N>& extensions) {
    const std::string lower = lapilli::text::ascii_lower(path);
    return std::any_of(extensions.begin(), extensions.end(),
                       [&](std::string_view extension) { return lower.ends_with(extension); });
}

} // namespace

std::string posix_normalize(std::string_view path) {
    if (path.empty()) return ".";
    const bool absolute = path.starts_with('/');
    std::vector<std::string> kept;
    for (std::string& part : segments(path)) {
        if (part != "..")
            kept.push_back(std::move(part));
        else if (!kept.empty() && kept.back() != "..")
            kept.pop_back();
        else if (!absolute)
            kept.push_back(std::move(part));
    }
    std::string out = lapilli::text::js_join(kept, "/");
    if (out.empty() && !absolute) out = ".";
    if (path.ends_with('/') && !(absolute && out.empty())) out += '/';
    return absolute ? "/" + out : out;
}

std::string relative_from_file(std::string_view from_file, std::string_view target) {
    std::vector<std::string> from = segments(from_file);
    if (!from.empty()) from.pop_back();
    const std::vector<std::string> to = segments(target);
    std::size_t shared = 0;
    while (shared < from.size() && shared < to.size() && from[shared] == to[shared]) ++shared;
    std::vector<std::string> out(from.size() - shared, "..");
    out.insert(out.end(), to.begin() + static_cast<std::ptrdiff_t>(shared), to.end());
    return lapilli::text::js_join(out, "/");
}

bool is_repo_relative_path(std::string_view path) {
    const std::string slashes = forward_slashes(path);
    const bool control = std::any_of(slashes.begin(), slashes.end(), [](char c) {
        return static_cast<unsigned char>(c) < 0x20U || c == '\x7f';
    });
    const bool drive = path.size() >= 2 && path[1] == ':' &&
                       ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'));
    if (control || drive || slashes.starts_with('/')) return false;
    const std::string normalized = posix_normalize(without_dot_slash(slashes));
    return normalized != "." && normalized != ".." && !normalized.starts_with("../");
}

std::string normalize_repo_path(std::string_view path) {
    return posix_normalize(without_dot_slash(forward_slashes(path)));
}

bool is_cpp_path(std::string_view path) {
    constexpr std::array<std::string_view, 11> extensions{
        ".cc", ".cpp", ".cxx", ".c++", ".h", ".hh", ".hpp", ".hxx", ".h++", ".inl", ".ipp"};
    return has_extension(path, extensions);
}

bool is_header_path(std::string_view path) {
    constexpr std::array<std::string_view, 5> extensions{".h", ".hh", ".hpp", ".hxx", ".h++"};
    return has_extension(path, extensions);
}

} // namespace augur::contracts
