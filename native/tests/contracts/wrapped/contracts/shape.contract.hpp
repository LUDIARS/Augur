#pragma once
#include "augur/contract_runtime.hpp"
namespace contracts {
inline const auto area_checks = augur::predicates(
    [](int width, int height) { return width >= 0 && height >= 0; },
    [](int result, int, int) { return result >= 0 ? augur::pass() : augur::fail("negative area"); });
}  // namespace contracts
