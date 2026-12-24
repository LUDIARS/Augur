// Domain: test-lifecycle
#pragma once
// 実行記録 <データ>/runs.sqlite。表・PRAGMA・残す件数は Node 版と同じで、両方の版が同時に開ける。
#include "config/augur_config.hpp"
#include "support/error.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace augur {

using RunRecord = zod::Json; // run_record_schema() を通ったもの

struct RunQuery {
    std::optional<std::string> repository, head_sha, bundle_kind, since, status;
};

class RunStore {
public:
    // data_dir が無ければ作る
    static Expected<RunStore> open(const AugurConfig& config);
    RunStore(RunStore&&) noexcept;
    RunStore& operator=(RunStore&&) noexcept;
    ~RunStore();

    // 書いたあと、古い記録を片付ける
    Expected<Done> put(const RunRecord& run);
    Expected<std::optional<RunRecord>> get(const std::string& run_id) const;
    // 新しい順
    Expected<std::vector<RunRecord>> list(const RunQuery& query = {}) const;

private:
    struct Impl;
    explicit RunStore(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace augur
