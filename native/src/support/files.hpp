// Domain: native-foundation
#pragma once
// ファイルの読み書き。失敗の文は Node の fs と同じ形 ("ENOENT: no such file or directory, open
// '…'")。
#include "support/error.hpp"

#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>

namespace augur {

// UTF-8 の文字列とパスの行き来 (Windows の既定のコードページを通さない)
std::filesystem::path to_path(std::string_view utf8);
std::string from_path(const std::filesystem::path& path);
// node:path の resolve: 絶対にして . と .. を畳む。末尾の区切りは落とす。実体は見ない
std::string resolve_path(std::string_view base, std::string_view path);
std::string resolve_path(std::string_view path); // base は作業フォルダ
bool is_absolute_path(std::string_view path);

bool file_exists(std::string_view path); // existsSync
// readFileSync(path): 中身のバイト列そのまま
Expected<std::string> read_bytes(std::string_view path);
// readFileSync(path, 'utf8'): 壊れた UTF-8 は U+FFFD
Expected<std::string> read_text(std::string_view path);
Expected<Done> write_text(std::string_view path, std::string_view text);
// mkdirSync({ recursive: true })
Expected<Done> make_directories(std::string_view path);
// 同じフォルダの一時ファイルに書いてから置き換える。読み手には前か後のどちらかだけが見える
Expected<Done> replace_text(std::string_view path, std::string_view text);
// 開いて JSON.parse まで
Expected<zod::Json> read_json(std::string_view path);

// 「新しく作れた者が持つ」lock。Node 版 (openSync(path, 'wx')) と同じファイルを取り合える。
//   取れない間は 10ms ごとに試す。30 秒より古いものは、落ちた相手の残りとみなして消す
class ExclusiveLock {
public:
    // wait 以内に取れなければ busy を返す
    static Expected<ExclusiveLock> acquire(std::string path, std::chrono::milliseconds wait,
                                           Error busy);
    ExclusiveLock(ExclusiveLock&& other) noexcept : path_(std::exchange(other.path_, {})) {}
    ExclusiveLock(const ExclusiveLock&) = delete;
    ExclusiveLock& operator=(const ExclusiveLock&) = delete;
    ExclusiveLock& operator=(ExclusiveLock&&) = delete;
    ~ExclusiveLock();

private:
    explicit ExclusiveLock(std::string path) : path_(std::move(path)) {}
    std::string path_;
};

} // namespace augur
