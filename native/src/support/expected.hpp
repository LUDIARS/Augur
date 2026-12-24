// Domain: native-foundation
// Minimal Expected for the native port (AIFormat RULE_CODE_CPP C5.1), from Anatomia native: a
// subset of the C++23 std::expected API. clang 18 with libstdc++ 13 has no std::expected, so this
// stays until C1.7 allows it. Nothing outside that subset may be added here.
#pragma once

#include <type_traits>
#include <utility>
#include <variant>

namespace augur {

template <class E>
class BasicUnexpected {
public:
    constexpr explicit BasicUnexpected(E error) : error_(std::move(error)) {}
    [[nodiscard]] constexpr const E& error() const& noexcept { return error_; }
    [[nodiscard]] constexpr E&& error() && noexcept { return std::move(error_); }

private:
    E error_;
};

template <class E>
BasicUnexpected(E) -> BasicUnexpected<E>;

template <class T, class E>
class [[nodiscard]] BasicExpected {
    static_assert(!std::is_reference_v<T> && !std::is_void_v<T>);

public:
    using value_type = T;
    using error_type = E;

    constexpr BasicExpected(T value) : state_(std::in_place_index<0>, std::move(value)) {}
    constexpr BasicExpected(BasicUnexpected<E> error)
        : state_(std::in_place_index<1>, std::move(error).error()) {}

    [[nodiscard]] constexpr bool has_value() const noexcept { return state_.index() == 0; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return has_value(); }

    // value() throws std::bad_variant_access when there is no value. Check first in product code.
    [[nodiscard]] constexpr const T& value() const& { return std::get<0>(state_); }
    [[nodiscard]] constexpr T&& value() && { return std::get<0>(std::move(state_)); }
    [[nodiscard]] constexpr const E& error() const& { return std::get<1>(state_); }

    [[nodiscard]] constexpr const T& operator*() const& { return std::get<0>(state_); }
    [[nodiscard]] constexpr T& operator*() & { return std::get<0>(state_); }
    [[nodiscard]] constexpr const T* operator->() const { return &std::get<0>(state_); }
    [[nodiscard]] constexpr T* operator->() { return &std::get<0>(state_); }

private:
    std::variant<T, E> state_;
};

} // namespace augur
