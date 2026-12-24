// Domain: contract-observation
#pragma once
// augur.contracts.json の形 (src/contracts/manifest.ts)。どの関数に契約があり、条件がどこにあるか
#include "support/error.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace augur::contracts {

inline constexpr std::string_view manifest_name = "augur.contracts.json";

struct ContractEntry {
    std::string id;
    std::string criterion; // 受け入れ条件の全文。報告に 1 バイトも変えずに載せる
    std::string symbol; // `fn` か `Class.method`
    std::string file;   // normalize_repo_path を通したもの
    std::string module; // 同上
    double sample = 1;
};

struct ContractsManifest {
    std::string import_from;
    std::optional<std::string> runtime_file; // 書かれたまま
    std::vector<ContractEntry> contracts;    // 書かれた順。id は重ならない
};

Expected<ContractsManifest> parse_contracts_manifest(const zod::Json& value);

} // namespace augur::contracts
