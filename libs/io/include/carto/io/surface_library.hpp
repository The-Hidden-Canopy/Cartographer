#pragma once

#include <carto/core/result.hpp>
#include <carto/procedural/surface.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

namespace carto::io {

// Packs generated surface maps as a one-material GLB in the profile that
// import_gltf_materials admits, so generated and imported materials share one
// reviewed route into a project. The name takes letters, digits, spaces and
// "_.-". Repeats apply along the axes that wrap.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> encode_surface_glb(
    const procedural::GeneratedSurfaceMaps& maps, std::string_view name, double repeats = 1.0);

} // namespace carto::io
