#include "ledger/operations.hpp"

#include "ledger/bundle.hpp"

namespace augur::operations {

Expected<RunRecord> run(const AugurConfig& config, const RunInput& input) {
    if (const auto bundle = parse_bundle(input.bundle); !bundle)
        return Unexpected(usage(bundle.error().message));
    AUGUR_TRY(RunStore store, RunStore::open(config));
    return execute_run(input, config, store);
}

} // namespace augur::operations
