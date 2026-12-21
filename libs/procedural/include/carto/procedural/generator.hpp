#pragma once

#include <carto/core/math.hpp>
#include <carto/core/result.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace carto::procedural {

// Provider-facing procedural generator contract. A generator declares the
// parameters a user may edit; Cartographer validates an AssetRecipe against
// that declaration, resolves defaults, hands the resolved values to an
// optional ProceduralGeneratorProvider, then checks and measures the mesh it
// returns. Cartographer ships no generators of its own in the public build.
// This header depends on core math only so a provider can build against it
// without the rest of the library. Lengths are in scene units; +Y is up.

enum class ParameterKind : std::uint8_t {
    real,     // any finite value in [minimum, maximum]
    integer,  // a whole number in [minimum, maximum]
    choice,   // one of `choices`
};

struct ParameterDeclaration {
    static constexpr std::size_t kMaxChoices = 64U;

    std::string name;
    ParameterKind kind = ParameterKind::real;
    double minimum = 0.0;
    double maximum = 0.0;
    double default_number = 0.0;
    std::vector<std::string> choices;
    std::string default_choice;

    [[nodiscard]] core::Result<void> validate() const;
};

// Names, generator ids and choice values use [a-z0-9_.-], 1 to 64 chars.
[[nodiscard]] bool is_recipe_token(std::string_view value) noexcept;

struct GeneratorDescriptor {
    static constexpr std::size_t kMaxParameters = 128U;

    std::string id;
    std::uint32_t version = 1U;
    // A short, human-readable family such as "vegetation", "tree",
    // "architecture", "wardrobe", "anatomy" or "surface_aging".
    std::string family;
    std::vector<ParameterDeclaration> parameters;
    // When true, every mesh this generator returns must be a closed,
    // consistently wound surface, and Cartographer refuses one that is not.
    bool produces_closed_surfaces = false;

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] const ParameterDeclaration* find(std::string_view name) const noexcept;
};

// Every declared parameter with a value: the recipe's own or the default.
struct ResolvedParameters {
    std::map<std::string, double, std::less<>> numbers;
    std::map<std::string, std::string, std::less<>> choices;
    std::uint64_t seed = 0U;

    [[nodiscard]] double number(std::string_view name, double fallback = 0.0) const;
    [[nodiscard]] std::string_view choice(std::string_view name) const;
};

struct GeneratedMesh {
    std::vector<core::Vec3d> positions;
    std::vector<std::array<std::uint32_t, 3>> triangles;  // counter-clockwise
    // Linear RGB per vertex in [0, 1], or empty.
    std::vector<core::Vec3d> colors;
};

class ProceduralGeneratorProvider {
public:
    virtual ~ProceduralGeneratorProvider() = default;

    [[nodiscard]] virtual std::string_view provider_id() const noexcept = 0;
    [[nodiscard]] virtual std::vector<GeneratorDescriptor> descriptors() const = 0;
    // Must be deterministic for the same descriptor and parameters.
    [[nodiscard]] virtual core::Result<GeneratedMesh> generate(
        const GeneratorDescriptor& descriptor,
        const ResolvedParameters& parameters) = 0;
};

struct GenerationLimits {
    std::size_t max_vertices = 1'048'576U;
    std::size_t max_triangles = 2'097'152U;
    double max_coordinate = 1.0e5;
};

// Cartographer's own figures for a generated mesh.
// boundary_edges: undirected edges used by one triangle.
// non_manifold_edges: edges used by more than two triangles.
// inconsistent_edges: edges whose two triangles run them the same way.
// closed: no boundary, non-manifold or inconsistent edges.
// enclosed_volume: signed volume by the divergence theorem, meaningful only
//   when closed (positive for outward-facing counter-clockwise winding).
struct MeshMeasurement {
    std::size_t vertices = 0U;
    std::size_t triangles = 0U;
    core::Vec3d minimum{};
    core::Vec3d maximum{};
    double surface_area = 0.0;
    double smallest_triangle_area = 0.0;
    std::size_t boundary_edges = 0U;
    std::size_t non_manifold_edges = 0U;
    std::size_t inconsistent_edges = 0U;
    bool closed = false;
    double enclosed_volume = 0.0;
};

// Checks the mesh against the limits (finite and bounded positions, indices
// in range, no repeated corner, no zero-area triangle, colours in range) and
// measures it. Fails on the first problem.
[[nodiscard]] core::Result<MeshMeasurement> measure_mesh(
    const GeneratedMesh& mesh,
    const GenerationLimits& limits = {});

} // namespace carto::procedural
