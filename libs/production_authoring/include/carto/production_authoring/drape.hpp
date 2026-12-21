#pragma once

#include <carto/production_authoring/authoring.hpp>
#include <carto/production_authoring/drape_problem.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace carto::production_authoring {

// Checked garment drape. The caller supplies the surface and scene; the
// garment supplies the fabric and the request supplies the step budget.
// Cartographer validates everything, runs an optional ClothDrapeProvider,
// measures the result itself and returns a DrapeReceipt that
// validate_drape_receipt admits. No drape solver ships in the public build.

struct DrapeGeometry {
    FabricIntentId fabric;
    std::vector<core::Vec3d> rest_positions;
    std::vector<std::array<std::uint32_t, 3>> triangles;
    std::vector<DrapePin> pins;
    std::vector<DrapeCollider> colliders;
    core::Vec3d gravity{0.0, -9.81, 0.0};
};

struct DrapeLimits {
    double pin_tolerance = 1.0e-3;
    double penetration_tolerance = 1.0e-3;
};

struct DrapeOutcome {
    std::vector<core::Vec3d> positions;
    DrapeMeasurement measurement;
    DrapeReceipt receipt;
};

// Build the provider problem for a garment request; fails when the request
// is stale for the garment or the fabric is not in it.
[[nodiscard]] core::Result<DrapeProblem> make_drape_problem(
    const GarmentAsset& garment,
    const DrapeRequest& request,
    const DrapeGeometry& geometry);

// Digest of a drape output, bound to its request.
[[nodiscard]] core::Result<assets::Sha256Digest> drape_output_digest(
    const assets::Sha256Digest& request_digest,
    std::span<const core::Vec3d> positions);

// Converged means the provider reported settled and every measured figure
// is within the request's convergence tolerance. Pins off target or vertices
// inside a collider beyond the limits fail the drape.
[[nodiscard]] core::Result<DrapeOutcome> drape_garment(
    ClothDrapeProvider& provider,
    const GarmentAsset& garment,
    const DrapeRequest& request,
    const DrapeGeometry& geometry,
    const DrapeLimits& limits = {});

} // namespace carto::production_authoring
