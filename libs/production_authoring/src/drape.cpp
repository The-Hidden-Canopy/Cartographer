#include <carto/production_authoring/drape.hpp>

#include <carto/core/diagnostic.hpp>

#include <algorithm>
#include <cmath>
#include <bit>
#include <cstdint>
#include <string>
#include <utility>

namespace carto::production_authoring {

namespace {

core::Diagnostic rejected(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

core::Diagnostic stale(std::string message) {
    return core::Diagnostic(core::ErrorCode::stale_data, std::move(message));
}

// IEEE-754 bit pattern as 16 lowercase hex digits; locale-free and exact.
void append_hex(std::string& out, double value) {
    static constexpr char kDigits[] = "0123456789abcdef";
    const auto bits = std::bit_cast<std::uint64_t>(value == 0.0 ? 0.0 : value);
    for (int shift = 60; shift >= 0; shift -= 4) {
        out.push_back(kDigits[(bits >> shift) & 0xFU]);
    }
}

} // namespace

core::Result<DrapeProblem> make_drape_problem(
    const GarmentAsset& garment,
    const DrapeRequest& request,
    const DrapeGeometry& geometry) {
    using Out = core::Result<DrapeProblem>;
    if (auto result = garment.validate(); !result) return Out::failure(result.error());
    if (auto result = request.validate(); !result) return Out::failure(result.error());
    const auto garment_digest = garment.canonical_digest();
    if (!garment_digest) return Out::failure(garment_digest.error());
    if (request.source != garment.source || request.garment_digest != garment_digest.value()) {
        return Out::failure(stale("drape request does not match the current garment"));
    }
    const auto fabric = garment.fabrics().find(geometry.fabric);
    if (fabric == garment.fabrics().end()) {
        return Out::failure(core::Diagnostic(core::ErrorCode::not_found,
            "drape fabric is not part of the garment"));
    }
    const FabricIntent& f = fabric->second;
    DrapeProblem problem;
    problem.rest_positions = geometry.rest_positions;
    problem.triangles = geometry.triangles;
    problem.pins = geometry.pins;
    problem.colliders = geometry.colliders;
    problem.fabric = DrapeFabric{f.areal_density, f.thickness, f.stretch_stiffness,
        f.shear_stiffness, f.bend_stiffness, f.friction, f.damping};
    problem.gravity = geometry.gravity;
    problem.iterations = request.iterations;
    problem.time_step = request.time_step;
    problem.stable_seed = request.stable_seed;
    if (auto result = problem.validate(); !result) return Out::failure(result.error());
    return Out::success(std::move(problem));
}

core::Result<assets::Sha256Digest> drape_output_digest(
    const assets::Sha256Digest& request_digest,
    std::span<const core::Vec3d> positions) {
    using Out = core::Result<assets::Sha256Digest>;
    if (request_digest.is_zero() || positions.empty()) {
        return Out::failure(core::Diagnostic(core::ErrorCode::invalid_argument,
            "drape output digest needs a request and positions"));
    }
    std::string text = "drape-output-v1{request=" + request_digest.hex() +
                       ";vertices=" + std::to_string(positions.size()) + ";positions=";
    text.reserve(text.size() + positions.size() * 51U);
    for (const auto& p : positions) {
        if (!p.finite()) {
            return Out::failure(core::Diagnostic(core::ErrorCode::invalid_argument,
                "drape output position is not finite"));
        }
        append_hex(text, p.x);
        text.push_back(',');
        append_hex(text, p.y);
        text.push_back(',');
        append_hex(text, p.z);
        text.push_back(';');
    }
    text.push_back('}');
    return Out::success(assets::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size())));
}

core::Result<DrapeOutcome> drape_garment(
    ClothDrapeProvider& provider,
    const GarmentAsset& garment,
    const DrapeRequest& request,
    const DrapeGeometry& geometry,
    const DrapeLimits& limits) {
    using Out = core::Result<DrapeOutcome>;
    if (!std::isfinite(limits.pin_tolerance) || limits.pin_tolerance < 0.0 ||
        !std::isfinite(limits.penetration_tolerance) || limits.penetration_tolerance < 0.0) {
        return Out::failure(core::Diagnostic(core::ErrorCode::invalid_argument,
            "drape limits must be finite and non-negative"));
    }
    auto problem = make_drape_problem(garment, request, geometry);
    if (!problem) return Out::failure(problem.error());
    const auto request_digest = request.canonical_digest();
    if (!request_digest) return Out::failure(request_digest.error());

    auto solved = provider.solve(problem.value());
    if (!solved) {
        return Out::failure(solved.error().with_context(
            "drape provider " + std::string(provider.provider_id())));
    }
    DrapeSolution solution = std::move(solved.value());
    if (solution.iterations != request.iterations) {
        return Out::failure(rejected("drape provider ran a different number of steps"));
    }
    const auto measured = measure_drape(problem.value(), solution.positions);
    if (!measured) return Out::failure(measured.error());
    const DrapeMeasurement& m = measured.value();
    if (m.maximum_pin_error > limits.pin_tolerance) {
        return Out::failure(rejected("drape left a pinned vertex off its target"));
    }
    if (m.maximum_penetration > limits.penetration_tolerance) {
        return Out::failure(rejected("drape left a vertex inside a collider"));
    }
    const auto output = drape_output_digest(request_digest.value(), solution.positions);
    if (!output) return Out::failure(output.error());

    DrapeOutcome outcome;
    outcome.measurement = m;
    outcome.receipt = DrapeReceipt{
        .source = request.source,
        .request_digest = request_digest.value(),
        .output_digest = output.value(),
        .evidence_source = provider.native_runtime() ? DrapeEvidenceSource::native_runtime
                                                     : DrapeEvidenceSource::cpu_reference,
        .iterations = request.iterations,
        .maximum_strain = m.maximum_strain,
        .maximum_shear = m.maximum_shear,
        .maximum_bend = m.maximum_bend,
        .converged = solution.settled &&
                     std::max({m.maximum_strain, m.maximum_shear, m.maximum_bend}) <=
                         request.convergence_tolerance,
    };
    if (auto result = validate_drape_receipt(garment, request, outcome.receipt); !result) {
        return Out::failure(result.error());
    }
    outcome.positions = std::move(solution.positions);
    return Out::success(std::move(outcome));
}

} // namespace carto::production_authoring
