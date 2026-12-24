#pragma once

#include <carto/core/result.hpp>
#include <carto/procedural/generator.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace carto::procedural {

// Provider-facing procedural surface contract. A surface generator declares
// user-editable parameters in the same GeneratorDescriptor form as a mesh
// generator and returns one set of tileable material maps. Cartographer
// measures the maps itself and refuses any it cannot admit. Like
// generator.hpp, this header depends on core only.

enum class NormalConvention : std::uint8_t {
    directx,  // tangent-space +Y down the image (green inverted)
    opengl,   // tangent-space +Y up the image
};

// Tightly packed, top-left-origin RGBA8 pixels.
struct SurfaceMapImage {
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::vector<std::uint8_t> rgba;
};

// What the base colour's alpha channel means. Opaque maps must be fully opaque.
enum class SurfaceCoverage : std::uint8_t {
    opaque,
    cutout,   // a hard edge at one half, such as a leaf card
    blended,  // fractional coverage, such as a strip of hair
};

// One tileable material: an sRGB base colour, a tangent-space normal map and
// a glTF-style occlusion/roughness/metallic map (R occlusion, G roughness,
// B metallic, each multiplying its factor). All three share one extent,
// repeat every `tile_length` scene units, and are opaque unless `coverage`
// says otherwise. A card (a leaf, a strip of hair) clears wraps_u or wraps_v
// for the edges that do not repeat.
struct GeneratedSurfaceMaps {
    SurfaceMapImage base_color;
    SurfaceMapImage normal;
    SurfaceMapImage occlusion_roughness_metallic;
    NormalConvention normal_convention = NormalConvention::directx;
    double roughness = 0.5;
    double metallic = 0.0;
    double tile_length = 0.1;
    double transmission = 0.0;
    double ior = 1.5;
    double clearcoat = 0.0;
    // Highlight stretch, and its direction in radians from the +U tangent.
    double anisotropy = 0.0;
    double anisotropy_rotation = 0.0;
    SurfaceCoverage coverage = SurfaceCoverage::opaque;
    bool wraps_u = true;
    bool wraps_v = true;
};

class ProceduralSurfaceProvider {
public:
    virtual ~ProceduralSurfaceProvider() = default;

    [[nodiscard]] virtual std::string_view provider_id() const noexcept = 0;
    [[nodiscard]] virtual std::vector<GeneratorDescriptor> descriptors() const = 0;
    // Called only with parameters resolved against `descriptor`.
    [[nodiscard]] virtual core::Result<GeneratedSurfaceMaps> generate(
        const GeneratorDescriptor& descriptor,
        const ResolvedParameters& parameters) = 0;
};

struct SurfaceMapLimits {
    std::uint32_t min_extent = 4U;
    std::uint32_t max_extent = 4096U;
    // A decoded 8-bit normal may be this far from unit length.
    double max_normal_length_error = 0.03;
    // The wrap seam may step this many times the mean neighbouring step,
    // plus `seam_slack` 8-bit levels, before the maps count as not tileable.
    double max_seam_ratio = 1.5;
    double seam_slack = 1.0;
};

struct SurfaceMapMeasurement {
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    double max_normal_length_error = 0.0;
    double min_normal_z = 1.0;
    // Mean 8-bit step across the wrap seams and between neighbouring pixels,
    // for whichever map and axis comes closest to the seam limit.
    double worst_seam_step = 0.0;
    double interior_step_at_worst_seam = 0.0;
    std::array<double, 3> mean_base_color{};  // encoded, in [0, 1]
    double mean_roughness = 0.0;              // factor times the G channel
    double mean_metallic = 0.0;               // factor times the B channel
};

// Checks and measures surface maps. Refuses mismatched or non-power-of-two
// extents, short pixel arrays, undeclared transparency, normals that are not unit
// length or that face into the surface, maps whose wrap seams step more
// than their interior (they would not tile), and material factors outside
// their physical ranges.
[[nodiscard]] core::Result<SurfaceMapMeasurement> measure_surface_maps(
    const GeneratedSurfaceMaps& maps,
    const SurfaceMapLimits& limits = {});

} // namespace carto::procedural
