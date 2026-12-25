// Domain: contract-observation
#include "contracts/log_lines.hpp"

#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/steps.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <system_error>
#include <vector>

namespace augur::contracts {

namespace fs = std::filesystem;

namespace {

// UTF-16 の 1 単位は、UTF-8 では多くて 3 バイト。これより長ければ数えるまでもない
constexpr std::size_t max_line_bytes = max_log_line_length * 3;

bool too_long(const std::string& line) {
    return line.size() > max_line_bytes || (line.size() > max_log_line_length &&
                                            lapilli::text::js_length(line) > max_log_line_length);
}

Expected<Done> read_lines(const std::string& path,
                          const std::function<void(std::string_view)>& deliver,
                          const std::atomic<bool>* stop) {
    errno = 0;
    std::ifstream input(to_path(path), std::ios::binary);
    if (!input) {
        const auto text = read_text(path); // Node と同じ文を作る
        return Unexpected(text ? failed("EIO: i/o error, open '" + path + "'") : text.error());
    }
    const auto finish = [&](std::string& line) -> std::optional<Error> {
        if (too_long(line))
            return failed("contract log line exceeds " + std::to_string(max_log_line_length) +
                          " UTF-16 code units: " + path);
        const std::string text = lapilli::text::sanitize_utf8(line);
        line.clear();
        if (!lapilli::text::js_trim(text).empty()) deliver(text);
        return std::nullopt;
    };
    std::vector<char> buffer(64u * 1024u);
    std::string line;
    while (input) {
        if (stop != nullptr && *stop) return Unexpected(stopped_error());
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        std::string_view chunk(buffer.data(), static_cast<std::size_t>(input.gcount()));
        while (!chunk.empty()) {
            const std::size_t newline = chunk.find('\n');
            line.append(chunk.substr(0, newline));
            if (newline == std::string_view::npos) break;
            if (auto error = finish(line)) return Unexpected(std::move(*error));
            chunk.remove_prefix(newline + 1);
        }
        // 改行の来ない行を、ためこむ前に止める
        if (line.size() > max_line_bytes) break;
    }
    if (input.bad()) return Unexpected(failed("EIO: i/o error, read"));
    if (auto error = finish(line)) return Unexpected(std::move(*error));
    return Done{};
}

// ファイルの更新時刻は、最後の行に付けた時計より少し遅れることがある
constexpr std::chrono::minutes write_time_slack{1};

std::optional<fs::file_time_type> oldest_write(const std::optional<std::string>& since) {
    Millis at{0};
    if (!since || !parse_iso(*since, at)) return std::nullopt;
    const auto age = now() - at + write_time_slack;
    return fs::file_time_type::clock::now() -
           std::chrono::duration_cast<fs::file_time_type::duration>(age);
}

} // namespace

Expected<LogFiles> list_log_files(const std::string& logs_dir,
                                  const std::optional<std::string>& since) {
    LogFiles out;
    std::error_code error;
    if (!fs::is_directory(to_path(logs_dir), error)) return out;
    std::vector<std::string> names;
    fs::directory_iterator entries(to_path(logs_dir), error);
    for (; !error && entries != fs::directory_iterator(); entries.increment(error)) {
        const std::string name = from_path(entries->path().filename());
        // リンクは読まない (Dirent#isFile)
        std::error_code ignored;
        if (name.ends_with(".jsonl") && fs::is_regular_file(entries->symlink_status(ignored)))
            names.push_back(name);
    }
    if (error)
        return Unexpected(
            failed((error == std::errc::permission_denied ? "EACCES: permission denied"
                                                          : error.message()) +
                   ", scandir '" + logs_dir + "'"));
    std::sort(names.begin(), names.end(), lapilli::text::JsLess{});
    const std::optional<fs::file_time_type> oldest = oldest_write(since);
    for (std::string& name : names) {
        if (oldest) {
            const fs::file_time_type written =
                fs::last_write_time(to_path(logs_dir) / to_path(name), error);
            if (!error && written < *oldest) {
                ++out.skipped;
                continue;
            }
        }
        out.names.push_back(std::move(name));
    }
    return out;
}

Expected<Done> read_log_file(const std::string& logs_dir, const std::string& name,
                             const std::function<void(std::string_view)>& line,
                             const std::atomic<bool>* stop) {
    return read_lines(from_path(to_path(logs_dir) / to_path(name)), line, stop);
}

Expected<Done> for_each_log_line(const std::string& logs_dir,
                                 const std::function<void(std::string_view)>& line,
                                 const std::optional<std::string>& since) {
    AUGUR_TRY(const LogFiles files, list_log_files(logs_dir, since));
    for (const std::string& name : files.names) {
        AUGUR_TRY([[maybe_unused]] const Done read, read_log_file(logs_dir, name, line));
    }
    return Done{};
}

} // namespace augur::contracts
