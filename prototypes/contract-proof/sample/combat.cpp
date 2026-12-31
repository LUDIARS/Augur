// Domain: combat-sample
#include "combat.hpp"
#include "combat_cnt.hpp"

namespace game {

int clamp(int x, int lo, int hi) {
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

int apply_damage(int hp, int damage) { return clamp(hp - damage, 0, 100); }

int ratio(int part, int whole) { return part * 100 / whole; }

int hud_percent(int hp) { return ratio(hp, 100); }

int read_level(const int* saved) {
    if (saved == nullptr) return 1;
    return clamp(*saved, 1, 99);
}

// 誤り: null を調べていない
int level_bonus(const int* saved) { return *saved > 50 ? 10 : 0; }

int parse_damage(int raw) { return raw < 0 || raw > 999 ? 0 : raw; }

int on_packet(int hp, int raw) { return apply_damage(hp, parse_damage(raw)); }

// 誤り: 外から来た値をそのまま渡している
int on_packet_unchecked(int hp, int raw) { return apply_damage(hp, raw); }

int sum_to(int n) {
    int total = 0;
    for (int i = 0; i < n; ++i) {
        LORICA_CONTRACT_ASSERT(0 <= i && 0 <= total && total <= i * 100);
        total += 100;
    }
    return total;
}

// 誤り: a + b があふれる
int midpoint(int a, int b) { return (a + b) / 2; }

} // namespace game
