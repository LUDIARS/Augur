// Domain: contract-observation
#pragma once
// weaver のログを 1 行ずつ流す (src/contracts/log-lines.ts)。全部を持たないので、大きなログでも
// 使う量は 1 行ぶんで済む。
#include "support/error.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace augur::contracts {

inline constexpr std::size_t max_log_line_length = 8u << 20; // UTF-16 の数

// logs_dir の *.jsonl (名前の順)。since (ISO の時刻) より前に書き終えたファイルは、その範囲の行を
// 持たないので skipped に数えるだけにする。フォルダが無ければ空
struct LogFiles {
    std::vector<std::string> names;
    std::size_t skipped = 0;
};
Expected<LogFiles> list_log_files(const std::string& logs_dir,
                                  const std::optional<std::string>& since);
// 1 つを読む。stop が真になったら、読むのをやめて stopped_error を返す
Expected<Done> read_log_file(const std::string& logs_dir, const std::string& name,
                             const std::function<void(std::string_view)>& line,
                             const std::atomic<bool>* stop = nullptr);

// logs_dir の *.jsonl を名前の順に読む。フォルダが無ければ 1 行も来ない (証拠が無いだけ)。
// 読めないファイルと長すぎる行は誤り (証拠を黙って捨てない)
Expected<Done> for_each_log_line(const std::string& logs_dir,
                                 const std::function<void(std::string_view)>& line,
                                 const std::optional<std::string>& since = std::nullopt);

} // namespace augur::contracts
