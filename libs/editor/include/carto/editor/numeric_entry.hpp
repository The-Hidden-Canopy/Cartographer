#pragma once

#include <carto/core/result.hpp>

#include <string_view>

namespace carto::editor {

enum class NumericUnit { length, angle_degrees, unitless, scale_factor };

struct NumericValue {
    double value = 0.0;
    bool relative = false;

    [[nodiscard]] constexpr bool operator==(const NumericValue&) const noexcept = default;
};

// Parses bounded scalar expressions. Lengths resolve to meters, angles to
// degrees, unitless values accept no suffix, and scale factors additionally
// accept a percent suffix on a scalar (50% is 0.5). A leading += or -= marks a
// relative delta. Operators and parentheses are supported with finite
// intermediate values. Decimal parsing uses '.' regardless of process locale.
[[nodiscard]] core::Result<NumericValue> parse_numeric_value(
    std::string_view text, NumericUnit unit = NumericUnit::length);

// Resolves an absolute value or relative delta against a finite base value.
[[nodiscard]] core::Result<double> resolve_numeric_value(
    std::string_view text,
    double base,
    NumericUnit unit = NumericUnit::length);

} // namespace carto::editor
