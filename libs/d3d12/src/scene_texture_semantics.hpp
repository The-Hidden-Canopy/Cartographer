#pragma once

#include <carto/assets/texture_mip.hpp>

namespace carto::d3d12::detail {

// Both slots use linear, independently mapped channels and the same box mip
// filter. Keep all other semantic combinations strict (notably normals and
// sRGB color), whose decoding or mip generation differs.
inline bool scene_texture_semantics_compatible(
    assets::TextureSemantic source, assets::TextureSemantic slot) {
    if (source == slot) return true;
    using S = assets::TextureSemantic;
    return (source == S::metallic_roughness && slot == S::occlusion) ||
        (source == S::occlusion && slot == S::metallic_roughness);
}

} // namespace carto::d3d12::detail
