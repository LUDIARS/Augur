// Domain: contract-observation
#include "contracts/manifest.hpp"

#include "contracts/paths.hpp"

#include <set>
#include <utility>

namespace augur::contracts {

namespace {

using zod::Json;

const zod::Schema& schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const SchemaPtr path = refine(
            string()->min(1),
            [](const Json& value) { return is_repo_relative_path(value.get<std::string>()); },
            "must be a repository-relative path contained by the project");
        const SchemaPtr entry =
            object({
                       {"id", string()->min(1)},
                       {"criterion", string()->min(1)},
                       {"symbol", string()->min(1)},
                       {"file", path},
                       {"module", path},
                       {"mode", default_(enum_({"observe", "enforce"}), "observe")},
                       {"sample", default_(number()->min(0)->max(1), 1)},
                   })
                ->strict();
        const SchemaPtr manifest =
            object({
                       {"version", literal(1)},
                       {"contractsDir", default_(path, "contracts")},
                       {"importFrom", default_(string()->min(1), "@ludiars/log-weaver")},
                       {"runtimeFile", optional(path)},
                       {"contracts", default_(array(entry), Json::array())},
                   })
                ->strict();
        return super_refine(manifest, [](const Json& value, Context& ctx) {
            std::set<std::string> seen;
            ctx.push("contracts");
            for (std::size_t index = 0; index < value.at("contracts").size(); ++index) {
                const std::string id = value.at("contracts").at(index).at("id").get<std::string>();
                if (seen.insert(id).second) continue;
                ctx.push(index);
                ctx.push("id");
                ctx.add_located("duplicate contract id '" + id + "'");
                ctx.pop();
                ctx.pop();
            }
            ctx.pop();
        });
    }();
    return *instance;
}

} // namespace

Expected<ContractsManifest> parse_contracts_manifest(const Json& value) {
    AUGUR_TRY(const Json checked, parse_with(schema(), value));
    ContractsManifest out;
    out.import_from = checked.at("importFrom").get<std::string>();
    if (checked.contains("runtimeFile"))
        out.runtime_file = checked.at("runtimeFile").get<std::string>();
    for (const Json& entry : checked.at("contracts"))
        out.contracts.push_back({entry.at("id").get<std::string>(),
                                 entry.at("criterion").get<std::string>(),
                                 entry.at("symbol").get<std::string>(),
                                 normalize_repo_path(entry.at("file").get<std::string>()),
                                 normalize_repo_path(entry.at("module").get<std::string>()),
                                 entry.at("sample").get<double>()});
    return out;
}

} // namespace augur::contracts
