#pragma once

#include <carto/core/math.hpp>
#include <carto/core/result.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace carto::production_authoring {

// Provider-facing drape problem. Cartographer builds it from a GarmentAsset,
// its DrapeRequest and caller geometry (see drape.hpp), hands it to an
// optional ClothDrapeProvider, then measures the returned positions itself:
// the receipt's strain, shear and bend figures never come from the provider.
// This header depends on core math only so a provider can build against it
// without the authoring library. Lengths are in scene units; +Y is up.

// Solver-facing copy of a FabricIntent's physical fields.
struct DrapeFabric {
    double areal_density = 0.0;     // mass per area
    double thickness = 0.0;         // collision thickness
    double stretch_stiffness = 0.0;
    double shear_stiffness = 0.0;
    double bend_stiffness = 0.0;
    double friction = 0.0;
    double damping = 0.0;           // fraction of velocity removed per second

    [[nodiscard]] core::Result<void> validate() const;
};

struct DrapePin {
    std::uint32_t vertex = 0U;
    core::Vec3d target{};
};

enum class DrapeColliderShape : std::uint8_t {
    sphere,   // centre a, radius
    capsule,  // segment a..b, radius
    plane,    // point a, unit normal
};

struct DrapeCollider {
    DrapeColliderShape shape = DrapeColliderShape::sphere;
    core::Vec3d a{};
    core::Vec3d b{};
    core::Vec3d normal{0.0, 1.0, 0.0};
    double radius = 0.0;
    double friction = 0.4;

    [[nodiscard]] core::Result<void> validate() const;
    // Signed distance from p to the collider surface (negative inside).
    [[nodiscard]] double signed_distance(core::Vec3d p) const noexcept;
};

struct DrapeProblem {
    static constexpr std::size_t kMaxVertices = 262'144U;
    static constexpr std::size_t kMaxTriangles = 524'288U;
    static constexpr std::size_t kMaxPins = 16'384U;
    static constexpr std::size_t kMaxColliders = 256U;
    static constexpr double kMaxCoordinate = 1.0e6;

    std::vector<core::Vec3d> rest_positions;
    std::vector<std::array<std::uint32_t, 3>> triangles;  // counter-clockwise
    std::vector<DrapePin> pins;
    std::vector<DrapeCollider> colliders;
    DrapeFabric fabric;
    core::Vec3d gravity{0.0, -9.81, 0.0};
    // From the DrapeRequest: the provider advances exactly `iterations` steps
    // of `time_step` seconds, deterministically for `stable_seed`.
    std::uint32_t iterations = 0U;
    double time_step = 0.0;
    std::uint64_t stable_seed = 0U;

    [[nodiscard]] core::Result<void> validate() const;
};

struct DrapeSolution {
    std::vector<core::Vec3d> positions;
    std::uint32_t iterations = 0U;
    // The provider's own judgement that motion has settled.
    bool settled = false;
};

class ClothDrapeProvider {
public:
    virtual ~ClothDrapeProvider() = default;

    [[nodiscard]] virtual std::string_view provider_id() const noexcept = 0;
    // True when the solve ran on a native runtime rather than a CPU reference.
    [[nodiscard]] virtual bool native_runtime() const noexcept { return false; }
    [[nodiscard]] virtual core::Result<DrapeSolution> solve(const DrapeProblem& problem) = 0;
};

// Cartographer's own measurement of a drape against the rest surface.
// strain: largest |length / rest_length - 1| over triangle edges.
// shear: largest change of a triangle corner angle from rest, in radians.
// bend: largest change of the angle between the two triangle normals at an
//   interior edge from rest, in radians.
// pin_error: largest distance from a pinned vertex to its target.
// penetration: largest depth of a vertex inside a collider surface.
struct DrapeMeasurement {
    double maximum_strain = 0.0;
    double maximum_shear = 0.0;
    double maximum_bend = 0.0;
    double maximum_pin_error = 0.0;
    double maximum_penetration = 0.0;
};

[[nodiscard]] core::Result<DrapeMeasurement> measure_drape(
    const DrapeProblem& problem,
    std::span<const core::Vec3d> positions);

} // namespace carto::production_authoring
