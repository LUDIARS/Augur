// Domain: contract-observation
// 契約の runtime の雛形を、差し込みが使う形で一通り実体化する。雛形は写した先のリポの設定で
// 組み立てられるので、共通設定の最も厳しい警告でも何も出ないことを確かめる (実行はしない)
#include "../../../templates/contract-runtime/contract-runtime.hpp"

namespace {

const augur::ContractSpec kSpec{"C-1", "marker", "src/a.cpp:1"};
const auto kBoth = augur::predicates([](int value) { return value > 0; },
                                     [](int result, int) { return result > 0; });
const auto kPre = augur::pre_only([](int value) { return value > 0; });
const auto kPost = augur::post_only([](int result, int) { return result > 0; });
const auto kVoidPost = augur::post_only([](int value) { return value > 0; });

} // namespace

int runtime_shapes(int value) {
    const auto body = [&value] { return value + 1; };
    const int sum = augur::invoke_observed(kSpec, kBoth, body, value) +
                    augur::invoke_observed(kSpec, kPre, body, value) +
                    augur::invoke_observed(kSpec, kPost, body, value) +
                    augur::contract([](int number) { return number; }, kSpec)(value);
    const auto raise = [&value] { ++value; };
    augur::invoke_observed(kSpec, kPre, raise, value);
    augur::invoke_observed(kSpec, kVoidPost, raise, value);
    augur::contract([] {}, kSpec)();
    return sum;
}
