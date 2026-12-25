// Domain: service-runtime
// augur の実行ファイル。引数・標準入出力・作業フォルダを用意して run_cli に渡すだけ。
#include "app/command.hpp"
#include "config/augur_config.hpp"
#include "support/files.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <optional>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
// clang-format off: shellapi.h は windows.h の後でないと読めない
#include <windows.h>
#include <shellapi.h>
// clang-format on
#endif

namespace {

void write_all(std::FILE* stream, std::string_view text) {
    // Node の書き出しと同じく、対にならないサロゲートはここで U+FFFD になる
    const std::string bytes = augur::to_well_formed(std::string(text));
    std::fwrite(bytes.data(), 1, bytes.size(), stream);
    std::fflush(stream);
}

std::string read_all(std::FILE* stream) {
    std::string bytes;
    char buffer[65536];
    while (const std::size_t count = std::fread(buffer, 1, sizeof buffer, stream))
        bytes.append(buffer, count);
    return lapilli::text::sanitize_utf8(bytes);
}

std::optional<std::string> next_line(std::FILE* stream) {
    std::string bytes;
    for (int c = std::getc(stream); c != EOF; c = std::getc(stream)) {
        if (c == '\n') return lapilli::text::sanitize_utf8(bytes);
        bytes += static_cast<char>(c);
    }
    return std::nullopt;
}

std::vector<std::string> arguments([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
#ifdef _WIN32
    // main の argv は既定のコードページで壊れるので、UTF-16 の元を読む
    int count = 0;
    wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::string> out;
    for (int i = 0; wide != nullptr && i < count; ++i)
        out.push_back(augur::from_path(std::filesystem::path(wide[i])));
    LocalFree(wide);
    return out;
#else
    return {argv, argv + argc};
#endif
}

std::string own_path([[maybe_unused]] const std::string& argv0) {
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    buffer.resize(GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size())));
    return augur::from_path(std::filesystem::path(buffer));
#else
    std::error_code error;
    const auto self = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? argv0 : augur::from_path(self);
#endif
}

} // namespace

int main(int argc, char** argv) {
    try {
#ifdef _WIN32
        // 改行を CRLF に変えない (JSON を読む側と、バイトの比較のため)
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
        _setmode(_fileno(stderr), _O_BINARY);
#endif
        std::vector<std::string> words = arguments(argc, argv);
        const auto home = augur::find_home(own_path(words.at(0)));
        if (!home) {
            write_all(stderr, "error: " + home.error().message + "\n");
            return home.error().exit_code;
        }
        std::optional<std::string> input;
        augur::Io io;
        io.home = home.value();
        io.cwd = augur::from_path(std::filesystem::current_path());
        io.out = [](std::string_view text) { write_all(stdout, text); };
        io.err = [](std::string_view text) { write_all(stderr, text); };
        io.read_stdin = [&]() -> const std::string& {
            if (!input) input = read_all(stdin);
            return *input;
        };
        io.read_line = [] { return next_line(stdin); };
        io.open_channel = augur::open_standard_channel;
        return augur::run_cli({words.begin() + 1, words.end()}, io);
    } catch (const std::exception& error) {
        // ここまで来た例外は Augur の失敗。1 (頼み方の誤り) にしない
        std::fprintf(stderr, "error: %s\n", error.what());
        return 2;
    }
}
