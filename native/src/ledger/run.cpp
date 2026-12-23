#include "ledger/run.hpp"

namespace augur {

// ledger の担当が実装する (native/README.md の分担)
Expected<RunRecord> execute_run(const RunInput&, const AugurConfig&, RunStore&) {
    return Unexpected(failed("not ported to the C++ edition yet: running tests", 70));
}

} // namespace augur
