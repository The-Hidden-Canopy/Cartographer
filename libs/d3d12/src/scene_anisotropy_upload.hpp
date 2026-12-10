#pragma once

#include <carto/assets/texture_mip.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace carto::d3d12::detail {

// Hardware interpolation of two UNORM8 lanes reconstructs one linearly
// filtered signed moment in the saved-scene shader.
inline void write_scene_anisotropy_moment(std::uint8_t* output, double red, double green, double strength) {
    const auto moment = assets::anisotropy_axis_moment(red, green, strength);
    for (std::size_t axis = 0U; axis < moment.size(); ++axis) {
        const auto packed = static_cast<std::uint32_t>(
            std::lround(32767.0 * std::clamp(moment[axis], -1.0, 1.0)) + 32768L);
        output[axis * 2U] = static_cast<std::uint8_t>(packed >> 8U);
        output[axis * 2U + 1U] = static_cast<std::uint8_t>(packed & 255U);
    }
}

} // namespace carto::d3d12::detail
