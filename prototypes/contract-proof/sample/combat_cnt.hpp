// Domain: combat-sample
#pragma once
#include <augur/value_origin.hpp>
#include <lorica/contract_overlay.hpp>
#include <utility>

namespace game::contract {
using augur::origin;
using augur::value_note;

inline constexpr auto clamp = [](auto on) {
    return std::move(on)
        .pre([](int, int lo, int hi) { return lo <= hi; }, "lo <= hi")
        .post([](int r, int, int lo, int hi) { return lo <= r && r <= hi; }, "結果は lo 以上 hi 以下")
        .post([](int r, int x, int lo, int hi) { return r == x || (x < lo && r == lo) || (x > hi && r == hi); }, "範囲の中なら x のまま、外なら近い端");
};

inline constexpr auto apply_damage = [](auto on) {
    return std::move(on)
        .pre([](int hp, int) { return 0 <= hp && hp <= 100; }, "hp は 0..100")
        .pre([](int, int damage) { return 0 <= damage && damage <= 999; }, "damage は 0..999")
        .post([](int r, int hp, int) { return 0 <= r && r <= hp; }, "hp は増えず、0 を下回らない");
};
inline constexpr value_note apply_damage_values[] = {{"hp", origin::derived}, {"damage", origin::derived}};

inline constexpr auto ratio = [](auto on) {
    return std::move(on)
        .pre([](int part, int whole) { return 0 <= part && part <= whole && whole <= 1000; }, "0 <= part <= whole <= 1000")
        .pre([](int, int whole) { return whole != 0; }, "whole は 0 でない")
        .post([](int r, int, int) { return 0 <= r && r <= 100; }, "百分率");
};

inline constexpr auto hud_percent = [](auto on) {
    return std::move(on)
        .pre([](int hp) { return 0 <= hp && hp <= 100; }, "hp は 0..100")
        .post([](int r, int hp) { return r == hp; }, "上限 100 なので hp と同じ");
};

inline constexpr auto read_level = [](auto on) {
    return std::move(on).post([](int r, const int*) { return 1 <= r && r <= 99; }, "1..99");
};
inline constexpr value_note read_level_values[] = {{"saved", origin::nullable}};

inline constexpr auto level_bonus = [](auto on) {
    return std::move(on).post([](int r, const int*) { return 0 <= r && r <= 10; }, "0..10");
};
inline constexpr value_note level_bonus_values[] = {{"saved", origin::nullable}};

inline constexpr auto parse_damage = [](auto on) {
    return std::move(on).post([](int r, int) { return 0 <= r && r <= 999; }, "0..999");
};
inline constexpr value_note parse_damage_values[] = {{"raw", origin::input}};

inline constexpr auto on_packet = [](auto on) {
    return std::move(on)
        .pre([](int hp, int) { return 0 <= hp && hp <= 100; }, "hp は 0..100")
        .post([](int r, int hp, int) { return 0 <= r && r <= hp; }, "回復しない");
};
inline constexpr value_note on_packet_values[] = {{"raw", origin::input}};

inline constexpr auto on_packet_unchecked = [](auto on) {
    return std::move(on)
        .pre([](int hp, int) { return 0 <= hp && hp <= 100; }, "hp は 0..100")
        .post([](int r, int hp, int) { return 0 <= r && r <= hp; }, "回復しない");
};
inline constexpr value_note on_packet_unchecked_values[] = {{"raw", origin::input}};

inline constexpr auto sum_to = [](auto on) {
    return std::move(on)
        .pre([](int n) { return 0 <= n && n <= 1000; }, "n は 0..1000")
        .post([](int r, int n) { return 0 <= r && r <= n * 100; }, "0..n*100");
};

inline constexpr auto midpoint = [](auto on) {
    return std::move(on)
        .pre([](int a, int b) { return 0 <= a && a <= b; }, "0 <= a <= b")
        .post([](int r, int a, int b) { return a <= r && r <= b; }, "a と b の間");
};
} // namespace game::contract
