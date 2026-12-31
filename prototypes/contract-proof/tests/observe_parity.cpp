// Domain: contract-observation
// 今の augur::predicates の形と、Lorica の契約に載せた形が、同じ呼び出しに同じ記録を残すか
#include <augur/contract_observe.hpp>
#include <iostream>
#include <memory>
#include <stdexcept>
namespace old_form {
inline const auto area = augur::predicates([](int w, int h) { if (w == 13) throw 1; return w >= 0 && h >= 0 ? augur::pass() : augur::fail("辺は 0 以上"); },
                                           [](int r, int, int) { if (r == 77) throw 2; return r >= 0 ? augur::pass() : augur::fail("面積は 0 以上"); });
}
namespace contract {
inline constexpr auto area = [](auto on) { return std::move(on).pre([](int w, int h) { if (w == 13) throw 1; return w >= 0 && h >= 0; }, "辺は 0 以上")
                                               .post([](int r, int, int) { if (r == 77) throw 2; return r >= 0; }, "面積は 0 以上"); };
inline constexpr auto same = [](auto on) { return std::move(on).post([](const int& r, const int& a) { return &r == &a; }, "同じ場所"); };
inline constexpr auto make = [](auto on) { return std::move(on).post([](const std::unique_ptr<int>& r, int) { return r != nullptr; }, "空でない"); };
inline constexpr auto touch = [](auto on) { return std::move(on).pre([](int a) { return a > 0; }, "正"); };
}
const augur::ContractSpec spec{"C-1", "00000000", "x.cpp:1"};
int area_old(int w, int h) { return augur::invoke_observed(spec, old_form::area, [&]() -> int { if (w == 500) throw std::runtime_error("x"); return w * h; }, w, h); }
int area_new(int w, int h) { return augur::observe_contract(spec, contract::area, [&](auto&&...) -> int { if (w == 500) throw std::runtime_error("x"); return w * h; }, w, h); }
int& same(int& a) { return augur::observe_contract(spec, contract::same, [&](auto&&...) -> int& { return a; }, a); }
std::unique_ptr<int> make(int a) { return augur::observe_contract(spec, contract::make, [&](auto&&...) -> std::unique_ptr<int> { return std::make_unique<int>(a); }, a); }
void touch(int a) { return augur::observe_contract(spec, contract::touch, [&](auto&&...) -> void {}, a); }
int main(int argc, char** argv) {
    const bool now = argc > 1 && std::string(argv[1]) == "new";
    augur::testing::now_override() = 1'798'700'000'000;
    for (auto [w, h] : {std::pair{2, 3}, {-1, 3}, {-1, -3}, {13, 2}, {7, 11}, {500, 1}, {3, -2}})
        try { std::cout << (now ? area_new : area_old)(w, h) << "\n"; } catch (const std::exception& e) { std::cout << e.what() << "\n"; }
    if (now && argc > 2) { int x = 5; if (&same(x) != &x || *make(4) != 4) return 1; touch(1); touch(0); }
}
