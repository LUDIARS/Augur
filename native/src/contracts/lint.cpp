// Domain: contract-observation
#include "contracts/lint.hpp"

#include "contracts/cpp_symbols.hpp"
#include "contracts/paths.hpp"
#include "contracts/project.hpp"

#include "lapilli/text.hpp"

#include <optional>
#include <utility>

namespace augur::contracts {

namespace {

// 包める定義が 1 つに決まらない理由。決まれば空
std::string symbol_problem(const std::string& file, const std::string& text,
                           const std::string& symbol) {
    const CppResolution resolved = resolve_cpp_symbol(lapilli::text::to_utf16(text), symbol);
    if (resolved.site) return {};
    if (!resolved.unsupported.empty())
        return symbol + " cannot be wrapped: " + resolved.unsupported;
    return file + " defines no single function " + symbol + " (missing or overloaded)";
}

} // namespace

Expected<std::vector<LintFinding>> lint_contracts(const std::string& project_dir,
                                                  const ContractsManifest& manifest) {
    std::vector<LintFinding> out;
    for (const ContractEntry& entry : manifest.contracts) {
        const auto add = [&](std::string code, const std::string& file, std::string message) {
            out.push_back({entry.id, std::move(code), file, entry.symbol, std::move(message)});
        };
        AUGUR_TRY(const std::optional<std::string> source,
                  read_project_file(project_dir, entry.file));
        if (!source) {
            add("unresolved", entry.file, "file not found: " + entry.file);
        } else {
            if (std::string problem = symbol_problem(entry.file, *source, entry.symbol);
                !problem.empty())
                add("unresolved", entry.file, std::move(problem));
            if (!is_header_path(manifest.import_from))
                add("runtime-include", entry.file,
                    "importFrom must name the C++ runtime header (e.g. "
                    "\"augur/contract_runtime.hpp\") for a C++ contract, not " +
                        manifest.import_from);
        }
        AUGUR_TRY(const std::optional<std::string> predicate,
                  read_project_file(project_dir, entry.module));
        if (!predicate)
            add("stale-module", entry.module, "predicate module not found: " + entry.module);
        else if (!cpp_predicate_name(lapilli::text::to_utf16(*predicate)))
            add("stale-module", entry.module,
                entry.module +
                    " must declare exactly one \"inline const auto <name> = "
                    "augur::predicates(pre, post);\" (or pre_only / post_only) at namespace scope");
    }
    return out;
}

} // namespace augur::contracts
