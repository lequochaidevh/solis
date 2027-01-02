#pragma once

#include "core/result.hpp"

#include <charconv>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace solis {

// Parses an exact integer (signed or unsigned) with zero heap allocation and zero exceptions.
// Rejects trailing garbage (e.g. "123abc" or "Hic") and out-of-range values.
template <typename IntT>
[[nodiscard]] inline Result parse_int(std::string_view str, IntT& out_val) noexcept {
    static_assert(std::is_integral_v<IntT> && !std::is_same_v<IntT, bool>, "IntT must be an integral type");
    if (str.empty()) {
        return Result::InvalidValue;
    }

    // Reject leading '+' because std::from_chars only accepts optional '-' for signed types
    if constexpr (std::is_signed_v<IntT>) {
        if (str.front() == '+') {
            str.remove_prefix(1);
            if (str.empty()) return Result::InvalidValue;
        }
    }

    IntT        parsed{};
    const char* begin    = str.data();
    const char* end      = str.data() + str.size();
    const auto [ptr, ec] = std::from_chars(begin, end, parsed);

    if (ec != std::errc() || ptr != end) {
        return Result::InvalidValue;
    }

    out_val = parsed;
    return Result::Ok;
}

// Parses a boolean string ("true"/"1" -> true, "false"/"0" -> false)
[[nodiscard]] inline Result parse_bool(std::string_view str, bool& out_val) noexcept {
    if (str == "true" || str == "1") {
        out_val = true;
        return Result::Ok;
    }
    if (str == "false" || str == "0") {
        out_val = false;
        return Result::Ok;
    }
    return Result::InvalidValue;
}

}  // namespace solis
