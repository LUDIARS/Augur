// Domain: test-lifecycle
#pragma once
// テストのコマンドを動かす所 (src/bus)。シェルは通さない。wrapper は、設定のコマンドの
// {cmd}・{cwd}・{cwd_posix} を埋めてから、local と同じように動かす。
#include "config/tests_config.hpp"
#include "support/error.hpp"

#include "lapilli/process.hpp"

#include <atomic>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace augur {

struct BusOutput {
    // シグナルで終わったときと、起動の仕組みそのものが失敗したときは空。
    // 実行ファイルが無い・実行できないときは負の数 (Node 版と同じ。理由は err に入る)
    std::optional<int> exit_code;
    std::string out, err;
    bool timed_out = false;
    // 標準出力が上限 (64 MiB) を超えたので止めた
    bool output_limit = false;
    // stop で止めた
    bool stopped = false;
};

// Thread-safety: thread-compatible。stop の指す旗だけは、別のスレッドから立ててよい
struct BusInput {
    std::string cwd;
    std::vector<std::string> argv;
    lapilli::process::EnvList env;
    double timeout_ms = 0;
    // 真になったら、動いているものを子孫ごと止める
    const std::atomic<bool>* stop = nullptr;
};

// 時間切れと出力の超過では孫まで止める。起動できなかったことも結果に入れて返す
BusOutput run_on_bus(const BusConfig& bus, const BusInput& input);

// 子に渡す環境変数。決まった名前と allow にあるものだけ。AUGUR_ で始まるものは必ず落とす
lapilli::process::EnvList allowed_environment(const std::vector<std::string>& allow,
                                              const lapilli::process::EnvList& source);

// どの bus でも子に渡す名前 (ESSENTIAL_ENV)
std::span<const std::string_view> essential_environment();

std::string posix_quote(const std::string& value);
std::vector<std::string> expand_wrapper(const std::vector<std::string>& command,
                                        const std::vector<std::string>& argv,
                                        const std::string& cwd);

} // namespace augur
