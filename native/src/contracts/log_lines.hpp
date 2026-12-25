// Domain: contract-observation
#pragma once
// weaver のログを 1 行ずつ流す (src/contracts/log-lines.ts)。全部を持たないので、大きなログでも
// 使う量は 1 行ぶんで済む。
#include "support/error.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace augur::contracts {

inline constexpr std::size_t max_log_line_length = 8u << 20; // UTF-16 の数

// logs_dir の *.jsonl を名前の順に読む。フォルダが無ければ 1 行も来ない (証拠が無いだけ)。
// 読めないファイルと長すぎる行は誤り (証拠を黙って捨てない)。
// since (ISO の時刻) より前に書き終えたファイルは、その範囲の行を持たないので開かない
Expected<Done> for_each_log_line(const std::string& logs_dir,
                                 const std::function<void(std::string_view)>& line,
                                 const std::optional<std::string>& since = std::nullopt);

} // namespace augur::contracts
