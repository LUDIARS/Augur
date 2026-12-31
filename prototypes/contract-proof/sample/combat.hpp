#pragma once
namespace game {
int clamp(int x, int lo, int hi);
int apply_damage(int hp, int damage);
int ratio(int part, int whole);
int read_level(const int* saved);
int level_bonus(const int* saved);
int parse_damage(int raw);
int on_packet(int hp, int raw);
int on_packet_unchecked(int hp, int raw);
int sum_to(int n);
int midpoint(int a, int b);
int hud_percent(int hp);
} // namespace game
