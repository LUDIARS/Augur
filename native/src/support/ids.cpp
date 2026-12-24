// Domain: native-foundation
#include "support/ids.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <array>
#include <cstdio>
#include <stdexcept>

namespace augur {

namespace {

std::string hex(const unsigned char* data, std::size_t size) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        out += digits[data[i] >> 4U];
        out += digits[data[i] & 15U];
    }
    return out;
}

std::string digest_hex(const EVP_MD* algorithm, std::string_view data) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(data.data(), data.size(), digest.data(), &size, algorithm, nullptr) != 1)
        throw std::runtime_error("OpenSSL digest failed");
    return hex(digest.data(), size);
}

template <std::size_t N>
std::array<unsigned char, N> random_bytes() {
    std::array<unsigned char, N> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(N)) != 1)
        throw std::runtime_error("OpenSSL random source failed");
    return bytes;
}

} // namespace

std::string sha1_hex(std::string_view data) { return digest_hex(EVP_sha1(), data); }
std::string sha256_hex(std::string_view data) { return digest_hex(EVP_sha256(), data); }

Millis now() { return std::chrono::duration_cast<Millis>(Clock::now().time_since_epoch()); }

std::string to_iso(Millis since_epoch) {
    const auto days = std::chrono::floor<std::chrono::days>(since_epoch);
    const std::chrono::year_month_day date{std::chrono::sys_days(days)};
    const std::chrono::hh_mm_ss<Millis> time{since_epoch - days};
    std::array<char, 40> out{};
    std::snprintf(out.data(), out.size(), "%04d-%02u-%02uT%02d:%02d:%02d.%03dZ",
                  static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                  static_cast<unsigned>(date.day()), static_cast<int>(time.hours().count()),
                  static_cast<int>(time.minutes().count()),
                  static_cast<int>(time.seconds().count()),
                  static_cast<int>(time.subseconds().count()));
    return out.data();
}

bool parse_iso(std::string_view text, Millis& out) {
    std::size_t at = 0;
    const auto number = [&](std::size_t count, int& value) {
        value = 0;
        for (std::size_t i = 0; i < count; ++i, ++at) {
            if (at >= text.size() || text[at] < '0' || text[at] > '9') return false;
            value = value * 10 + (text[at] - '0');
        }
        return true;
    };
    const auto literal = [&](char c) { return at < text.size() && text[at] == c && (++at, true); };
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, millis = 0;
    if (!number(4, year) || !literal('-') || !number(2, month) || !literal('-') || !number(2, day))
        return false;
    const std::chrono::year_month_day date{std::chrono::year(year),
                                           std::chrono::month(static_cast<unsigned>(month)),
                                           std::chrono::day(static_cast<unsigned>(day))};
    // V8 は月ごとの日数を見ずに 31 日までを受け、翌月へ送る ("2026-02-30" は 3 月 2 日)
    if (month < 1 || month > 12 || day < 1 || day > 31) return false;
    Millis offset{0};
    if (at != text.size()) {
        if (!literal('T') || !number(2, hour) || !literal(':') || !number(2, minute)) return false;
        if (literal(':')) {
            if (!number(2, second)) return false;
            if (literal('.')) {
                const std::size_t start = at;
                for (int scale = 100; at < text.size() && text[at] >= '0' && text[at] <= '9';
                     ++at, scale /= 10)
                    millis += (text[at] - '0') * scale;
                if (at == start) return false;
            }
        }
        if (hour > 24 || minute > 59 || second > 59 ||
            (hour == 24 && (minute != 0 || second != 0 || millis != 0)))
            return false;
        if (!literal('Z')) {
            const bool negative = at < text.size() && text[at] == '-';
            int offset_hour = 0, offset_minute = 0;
            if ((!literal('+') && !literal('-')) || !number(2, offset_hour) || !literal(':') ||
                !number(2, offset_minute))
                return false;
            if (offset_hour > 23 || offset_minute > 59) return false;
            offset = std::chrono::hours(offset_hour) + std::chrono::minutes(offset_minute);
            if (negative) offset = -offset;
        }
        if (at != text.size()) return false;
    }
    const auto first =
        std::chrono::sys_days(date.year() / date.month() / std::chrono::day(1)).time_since_epoch();
    out = std::chrono::duration_cast<Millis>(first + std::chrono::days(day - 1)) +
          std::chrono::hours(hour) + std::chrono::minutes(minute) + std::chrono::seconds(second) +
          Millis(millis) - offset;
    return true;
}

std::string run_id(Millis at) {
    std::string digits;
    for (const char c : to_iso(at))
        if (c >= '0' && c <= '9') digits += c;
    const auto suffix = random_bytes<4>();
    return "r-" + digits + "-" + hex(suffix.data(), suffix.size());
}

std::string execution_plan_id(Millis at) {
    // toISOString から - と : と、小数点より後ろを落とす
    std::string timestamp;
    for (const char c : to_iso(at).substr(0, 19))
        if (c != '-' && c != ':') timestamp += c;
    const auto suffix = random_bytes<2>();
    return "xp_" + timestamp + "_" + hex(suffix.data(), suffix.size());
}

std::string plan_id(Millis at) {
    constexpr std::string_view alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    std::string out(26, '0');
    auto time = static_cast<std::uint64_t>(at.count());
    for (std::size_t i = 10; i-- > 0; time >>= 5U) out[i] = alphabet[time & 31U];
    // 乱数 80 ビット = 5 ビット × 16 文字
    for (std::size_t i = 10; const unsigned char byte : random_bytes<16>())
        out[i++] = alphabet[byte & 31U];
    return "plan_" + out;
}

} // namespace augur
