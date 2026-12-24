// Domain: native-foundation
#include "support/files.hpp"

#include <cerrno>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <system_error>
#include <thread>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "support/ids.hpp"
#include "support/js_parse.hpp"

#include "lapilli/text.hpp"

namespace augur {

namespace fs = std::filesystem;

namespace {

// 誤りの文に出る場所。Windows の Node は、渡された場所を絶対にしてから使う
std::string shown(std::string_view path) {
#ifdef _WIN32
    if (!path.empty()) return resolve_path(path);
#endif
    return std::string(path);
}

// Node (libuv) の名前と文。ここに無いものは OS の文で出す。read と write の文には、場所が付かない
std::string node_message(const std::error_code& error, std::string_view operation,
                         std::optional<std::string_view> path) {
    std::string reason;
    // 空の名前は、Windows の CRT では EINVAL になる
    if (error == std::errc::no_such_file_or_directory ||
        (error == std::errc::invalid_argument && path && path->empty()))
        reason = "ENOENT: no such file or directory";
    else if (error == std::errc::permission_denied)
        reason = "EACCES: permission denied";
    else if (error == std::errc::is_a_directory)
        reason = "EISDIR: illegal operation on a directory";
    else if (error == std::errc::not_a_directory)
        reason = "ENOTDIR: not a directory";
    else if (error == std::errc::file_exists)
        reason = "EEXIST: file already exists";
    else if (error == std::errc::no_space_on_device)
        reason = "ENOSPC: no space left on device";
    else
        reason = error.message();
    return reason + ", " + std::string(operation) + (path ? " '" + shown(*path) + "'" : "");
}

Unexpected io_failure(std::error_code error, std::string_view operation,
                      std::optional<std::string_view> path = std::nullopt) {
    if (!error) error = std::make_error_code(std::errc::io_error);
    return Unexpected(failed(node_message(error, operation, path)));
}

std::error_code last_error() { return {errno, std::generic_category()}; }

int process_id() {
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

} // namespace

fs::path to_path(std::string_view utf8) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): UTF-8 をバイトで読む (§C2.5)
    return {std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size())};
}

std::string from_path(const fs::path& path) {
    const std::u8string text = path.u8string();
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): UTF-8 をバイトで読む (§C2.5)
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

bool is_absolute_path(std::string_view path) { return to_path(path).is_absolute(); }

std::string resolve_path(std::string_view base, std::string_view path) {
    fs::path joined = (fs::absolute(to_path(base)) / to_path(path)).lexically_normal();
    if (!joined.has_filename() && joined != joined.root_path()) joined = joined.parent_path();
    return from_path(joined.make_preferred());
}

std::string resolve_path(std::string_view path) {
    return resolve_path(from_path(fs::current_path()), path);
}

bool file_exists(std::string_view path) {
    std::error_code error;
    return fs::exists(to_path(path), error);
}

Expected<std::string> read_bytes(std::string_view path) {
    const fs::path file = to_path(path);
    std::error_code error;
    if (fs::is_directory(file, error))
        return io_failure(std::make_error_code(std::errc::is_a_directory), "read");
    errno = 0;
    std::ifstream input(file, std::ios::binary);
    if (!input) return io_failure(last_error(), "open", path);
    std::ostringstream bytes;
    bytes << input.rdbuf();
    if (input.bad()) return io_failure(last_error(), "read");
    return std::move(bytes).str();
}

Expected<std::string> read_text(std::string_view path) {
    AUGUR_TRY(const std::string bytes, read_bytes(path));
    return lapilli::text::sanitize_utf8(bytes);
}

Expected<Done> write_text(std::string_view path, std::string_view text) {
    errno = 0;
    std::ofstream output(to_path(path), std::ios::binary | std::ios::trunc);
    if (!output) return io_failure(last_error(), "open", path);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    if (!output) return io_failure(last_error(), "write");
    return Done{};
}

Expected<Done> make_directories(std::string_view path) {
    std::error_code error;
    fs::create_directories(to_path(path), error);
    if (error) return io_failure(error, "mkdir", path);
    return Done{};
}

Expected<Done> replace_text(std::string_view path, std::string_view text) {
    const std::string temporary = std::string(path) + "." + std::to_string(process_id()) + "." +
                                  std::to_string(now().count()) + ".tmp";
    std::error_code error;
    if (auto written = write_text(temporary, text); !written) {
        fs::remove(to_path(temporary), error);
        return written;
    }
    fs::rename(to_path(temporary), to_path(path), error);
    if (error) {
        std::error_code ignored;
        fs::remove(to_path(temporary), ignored);
        return Unexpected(
            failed(node_message(error, "rename", temporary) + " -> '" + shown(path) + "'"));
    }
    return Done{};
}

Expected<zod::Json> read_json(std::string_view path) {
    AUGUR_TRY(const std::string text, read_text(path));
    std::string why;
    auto value = js_parse(text, &why, LoneSurrogates::keep);
    if (!value) return Unexpected(failed(why));
    return std::move(*value);
}

Expected<ExclusiveLock> ExclusiveLock::acquire(std::string path, std::chrono::milliseconds wait,
                                               Error busy) {
    constexpr auto retry = std::chrono::milliseconds(10);
    constexpr auto stale = std::chrono::seconds(30);
    const auto deadline = std::chrono::steady_clock::now() + wait;
    const fs::path file = to_path(path);
    for (;;) {
        errno = 0;
        //"x" は C11 の排他作成 (O_EXCL / CREATE_NEW)
#ifdef _WIN32
        std::FILE* handle = _wfopen(file.c_str(), L"wbx");
#else
        std::FILE* handle = std::fopen(file.c_str(), "wbx");
#endif
        if (handle != nullptr) {
            std::fclose(handle);
            return ExclusiveLock(std::move(path));
        }
        const std::error_code refused = last_error();
#ifdef _WIN32
        // 前の持ち主が消している途中のファイルは、消え終わるまで EACCES になる。少し待てば取れる
        const bool leaving = refused == std::errc::permission_denied;
#else
        const bool leaving = false;
#endif
        if (refused != std::errc::file_exists && !leaving) return io_failure(refused, "open", path);
        std::error_code error;
        const auto written = fs::last_write_time(file, error);
        if (!error && fs::file_time_type::clock::now() - written > stale) fs::remove(file, error);
        if (std::chrono::steady_clock::now() >= deadline) {
            if (leaving) return io_failure(refused, "open", path);
            return Unexpected(std::move(busy));
        }
        std::this_thread::sleep_for(retry);
    }
}

ExclusiveLock::~ExclusiveLock() {
    if (path_.empty()) return;
    // Windows では、ほかのプログラムが開いている間は消せない。残すと、次の人が 30 秒待つことになる
    for (int i = 0; i < 100; ++i) {
        std::error_code error;
        fs::remove(to_path(path_), error);
        if (!error) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

} // namespace augur
