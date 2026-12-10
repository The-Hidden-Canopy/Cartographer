#pragma once

#include <carto/d3d12/projection_worker.hpp>
#include <carto/production/bake_graph.hpp>
#include <carto/production/bake_ray_worker.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace carto::d3d12 {

struct D3D12AmbientOcclusionBakeReport {
    production::AmbientOcclusionExecutionReport bake;
    std::optional<D3D12ProjectionReport> projection;
    std::optional<assets::Sha256Digest> cpu_reference_artifact_digest;

    [[nodiscard]] bool succeeded() const noexcept {
        if (!bake.succeeded() || !bake.artifact.has_value() || !projection.has_value() ||
            !cpu_reference_artifact_digest.has_value()) {
            return false;
        }
        const production::AmbientOcclusionMapArtifact& artifact = *bake.artifact;
        const D3D12ProjectionReport& worker = *projection;
        return !artifact.settings_digest.is_zero() &&
            artifact.artifact_digest == *cpu_reference_artifact_digest &&
            worker.worker_version == kD3D12ProjectionWorkerVersion &&
            worker.source_digest == artifact.recipe.binding.source.content_digest &&
            worker.target_digest == artifact.recipe.binding.target.content_digest &&
            worker.settings_digest == artifact.settings_digest &&
            worker.output_digest_matches() &&
            worker.evidence_digest_matches() &&
            !worker.request_digest.is_zero() && !worker.output_digest.is_zero() &&
            !worker.shader_source_digest.is_zero() && !worker.shader_binary_digest.is_zero() &&
            !worker.compiler_invocation_digest.empty() && !worker.adapter_name.empty() &&
            !worker.stable_adapter_id.empty() && !worker.driver.empty();
    }
};

struct D3D12BentNormalBakeReport {
    production::BentNormalExecutionReport bake;
    std::optional<D3D12ProjectionReport> projection;
    std::optional<assets::Sha256Digest> cpu_reference_artifact_digest;

    [[nodiscard]] bool succeeded() const noexcept {
        if (!bake.succeeded() || !bake.artifact.has_value() || !projection.has_value() ||
            !cpu_reference_artifact_digest.has_value()) {
            return false;
        }
        const production::BentNormalMapArtifact& artifact = *bake.artifact;
        const D3D12ProjectionReport& worker = *projection;
        // The worker projects the shared AO rays, so it carries the recipe
        // digest. The bent-normal artifact's own settings digest is
        // domain-separated from it and is checked by artifact validation.
        const auto recipe_digest = artifact.recipe.canonical_digest();
        if (!recipe_digest) return false;
        return !artifact.settings_digest.is_zero() &&
            artifact.artifact_digest == *cpu_reference_artifact_digest &&
            worker.worker_version == kD3D12ProjectionWorkerVersion &&
            worker.source_digest == artifact.recipe.binding.source.content_digest &&
            worker.target_digest == artifact.recipe.binding.target.content_digest &&
            worker.settings_digest == recipe_digest.value() &&
            worker.output_digest_matches() &&
            worker.evidence_digest_matches() &&
            !worker.request_digest.is_zero() && !worker.output_digest.is_zero() &&
            !worker.shader_source_digest.is_zero() && !worker.shader_binary_digest.is_zero() &&
            !worker.compiler_invocation_digest.empty() && !worker.adapter_name.empty() &&
            !worker.stable_adapter_id.empty() && !worker.driver.empty();
    }
};

struct D3D12NormalMapBakeReport {
    production::BakeExecutionReport bake;
    std::optional<D3D12ProjectionReport> projection;
    std::optional<assets::Sha256Digest> cpu_reference_artifact_digest;
    std::optional<production::BakeRayQueryCompileResult> ray_worker_contract;

    [[nodiscard]] bool succeeded() const noexcept {
        if (!bake.succeeded() || !bake.artifact.has_value() || !projection.has_value() ||
            !cpu_reference_artifact_digest.has_value() || !ray_worker_contract.has_value() ||
            !ray_worker_contract->succeeded() ||
            !ray_worker_contract->bake.artifact.has_value()) {
            return false;
        }
        const production::NormalMapArtifact& artifact = *bake.artifact;
        const D3D12ProjectionReport& worker = *projection;
        return artifact.normal_space == ray_worker_contract->request.normal_space &&
            artifact.artifact_digest == *cpu_reference_artifact_digest &&
            worker.worker_version == kD3D12ProjectionWorkerVersion &&
            worker.source_digest == artifact.recipe.source.content_digest &&
            worker.target_digest == artifact.recipe.target.content_digest &&
            worker.settings_digest == artifact.settings_digest &&
            worker.output_digest_matches() &&
            worker.evidence_digest_matches() &&
            !worker.request_digest.is_zero() && !worker.output_digest.is_zero() &&
            !worker.shader_source_digest.is_zero() && !worker.shader_binary_digest.is_zero() &&
            !worker.compiler_invocation_digest.empty() && !worker.adapter_name.empty() &&
            !worker.stable_adapter_id.empty() && !worker.driver.empty() &&
            ray_worker_contract->bake.artifact->artifact_digest == artifact.artifact_digest &&
            ray_worker_contract->cpu_reference_artifact_digest == artifact.artifact_digest;
    }
};

struct D3D12NormalMapTileScheduleEntry {
    production::BakeTileCoordinate tile;
    D3D12NormalMapBakeReport bake;
    double compile_milliseconds = 0.0;
};

struct D3D12NormalMapTileScheduleResult {
    std::vector<D3D12NormalMapTileScheduleEntry> entries;
    double compile_milliseconds = 0.0;
};

struct D3D12AmbientOcclusionTileScheduleEntry {
    production::BakeTileCoordinate tile;
    D3D12AmbientOcclusionBakeReport bake;
    double compile_milliseconds = 0.0;
};

struct D3D12AmbientOcclusionTileScheduleResult {
    std::vector<D3D12AmbientOcclusionTileScheduleEntry> entries;
    std::uint64_t covered_texels = 0U;
    std::uint64_t rays_cast = 0U;
    double compile_milliseconds = 0.0;
};

struct D3D12BentNormalTileScheduleEntry {
    production::BakeTileCoordinate tile;
    D3D12BentNormalBakeReport bake;
    double compile_milliseconds = 0.0;
};

struct D3D12BentNormalTileScheduleResult {
    std::vector<D3D12BentNormalTileScheduleEntry> entries;
    std::uint64_t covered_texels = 0U;
    std::uint64_t rays_cast = 0U;
    std::uint64_t occluded_rays = 0U;
    double compile_milliseconds = 0.0;
};

class D3D12HeightDisplacementBakeReport {
public:
    production::HeightDisplacementExecutionReport bake;

    [[nodiscard]] const std::optional<D3D12ProjectionReport>& projection() const noexcept {
        return projection_;
    }
    [[nodiscard]] bool succeeded() const;

private:
    std::optional<D3D12ProjectionReport> projection_;
    assets::Sha256Digest verified_artifact_digest_;

    friend D3D12HeightDisplacementBakeReport compile_height_displacement_d3d12(
        D3D12Device&, const production::HeightDisplacementRecipe&,
        const geometry::EditableMesh&, const geometry::EditableMesh&, std::stop_token);
};

class D3D12CurvatureBakeReport {
public:
    production::CurvatureExecutionReport bake;

    [[nodiscard]] const std::optional<D3D12ProjectionReport>& projection() const noexcept { return projection_; }
    [[nodiscard]] bool succeeded() const;

private:
    std::optional<D3D12ProjectionReport> projection_;
    assets::Sha256Digest verified_artifact_digest_;

    friend D3D12CurvatureBakeReport compile_curvature_d3d12(
        D3D12Device&, const production::CurvatureRecipe&, const geometry::EditableMesh&,
        const geometry::EditableMesh&, std::stop_token);
};

class D3D12ThicknessBakeReport {
public:
    production::ThicknessExecutionReport bake;

    // Entry-surface and inward-exit dispatches in execution order.
    [[nodiscard]] const std::array<D3D12ProjectionReport, 2U>& projections() const noexcept {
        return projections_;
    }
    [[nodiscard]] bool succeeded() const;

private:
    std::array<D3D12ProjectionReport, 2U> projections_;
    assets::Sha256Digest verified_artifact_digest_;

    friend D3D12ThicknessBakeReport compile_thickness_d3d12(
        D3D12Device&, const production::ThicknessRecipe&,
        const geometry::EditableMesh&, const geometry::EditableMesh&, std::stop_token);
};

[[nodiscard]] D3D12ThicknessBakeReport compile_thickness_d3d12(
    D3D12Device& device, const production::ThicknessRecipe& recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

template <typename Bake>
class D3D12UvRasterBakeReport {
public:
    Bake bake;

    [[nodiscard]] std::span<const D3D12ProjectionReport> raster_dispatches() const noexcept { return dispatches_; }
    [[nodiscard]] bool succeeded() const {
        if (!bake.succeeded() || dispatches_.empty() || artifact_seal_.is_zero()) return false;
        const auto& artifact = *bake.artifact;
        const auto settings = artifact.recipe.canonical_digest();
        return artifact.artifact_digest == artifact_seal_ && artifact.validate() && settings &&
            std::all_of(dispatches_.begin(), dispatches_.end(), [&](const auto& dispatch) {
                return dispatch.query_kind == ProjectionQueryKind::uv_coverage &&
                    dispatch.worker_version == kD3D12ProjectionWorkerVersion &&
                    dispatch.source_digest == artifact.recipe.source_digest &&
                    dispatch.target_digest == artifact.recipe.target_mesh_digest &&
                    dispatch.settings_digest == settings.value() &&
                    dispatch.output_digest_matches() && dispatch.evidence_digest_matches();
            });
    }

private:
    std::vector<D3D12ProjectionReport> dispatches_;
    assets::Sha256Digest artifact_seal_;

    friend D3D12UvRasterBakeReport<production::WorldPositionExecutionReport> compile_world_position_d3d12(
        D3D12Device&, const production::WorldPositionRecipe&, const project::ProjectDocument&, std::stop_token);
    friend D3D12UvRasterBakeReport<production::MaterialSurfaceIdExecutionReport> compile_material_surface_id_d3d12(
        D3D12Device&, const production::MaterialSurfaceIdRecipe&, const project::ProjectDocument&, std::stop_token);
};

using D3D12WorldPositionBakeReport = D3D12UvRasterBakeReport<production::WorldPositionExecutionReport>;
using D3D12MaterialSurfaceIdBakeReport = D3D12UvRasterBakeReport<production::MaterialSurfaceIdExecutionReport>;

[[nodiscard]] D3D12WorldPositionBakeReport compile_world_position_d3d12(
    D3D12Device& device, const production::WorldPositionRecipe& recipe,
    const project::ProjectDocument& document, std::stop_token stop_token = {});
[[nodiscard]] D3D12MaterialSurfaceIdBakeReport compile_material_surface_id_d3d12(
    D3D12Device& device, const production::MaterialSurfaceIdRecipe& recipe,
    const project::ProjectDocument& document, std::stop_token stop_token = {});

template <typename BakeReport>
[[nodiscard]] std::span<const D3D12ProjectionReport> bake_projection_reports(const BakeReport& report) noexcept {
    return report.projection ? std::span<const D3D12ProjectionReport>{&*report.projection, 1U}
                             : std::span<const D3D12ProjectionReport>{};
}

[[nodiscard]] inline std::span<const D3D12ProjectionReport> bake_projection_reports(
    const D3D12HeightDisplacementBakeReport& report) noexcept {
    return report.projection() ? std::span<const D3D12ProjectionReport>{&*report.projection(), 1U}
                               : std::span<const D3D12ProjectionReport>{};
}

[[nodiscard]] inline std::span<const D3D12ProjectionReport> bake_projection_reports(
    const D3D12CurvatureBakeReport& report) noexcept {
    return report.projection() ? std::span<const D3D12ProjectionReport>{&*report.projection(), 1U}
                               : std::span<const D3D12ProjectionReport>{};
}

[[nodiscard]] inline std::span<const D3D12ProjectionReport> bake_projection_reports(
    const D3D12ThicknessBakeReport& report) noexcept {
    return report.projections();
}

template <typename Bake>
[[nodiscard]] std::span<const D3D12ProjectionReport> bake_projection_reports(
    const D3D12UvRasterBakeReport<Bake>& report) noexcept {
    return report.raster_dispatches();
}

[[nodiscard]] core::Result<std::uint64_t> measure_bake_dispatch_time(std::span<const D3D12ProjectionReport> reports);

template <typename Report>
struct D3D12ScalarTileScheduleEntry {
    production::BakeTileCoordinate tile;
    Report bake;
    double compile_milliseconds = 0.0;
};

template <typename Report>
struct D3D12ScalarTileScheduleResult {
    std::vector<D3D12ScalarTileScheduleEntry<Report>> entries;
    double compile_milliseconds = 0.0;
};

template <typename Report>
struct D3D12DocumentTileScheduleResult {
    std::vector<D3D12ScalarTileScheduleEntry<Report>> entries;
    double compile_milliseconds = 0.0;
    std::uint64_t covered_texels = 0U;
};

using D3D12WorldPositionTileScheduleResult = D3D12DocumentTileScheduleResult<D3D12WorldPositionBakeReport>;
using D3D12MaterialSurfaceIdTileScheduleResult = D3D12DocumentTileScheduleResult<D3D12MaterialSurfaceIdBakeReport>;

[[nodiscard]] core::Result<D3D12WorldPositionTileScheduleResult> schedule_world_position_tiles_d3d12(
    D3D12Device& device, const production::WorldPositionRecipe& recipe,
    const project::ProjectDocument& document, std::stop_token stop_token = {});
[[nodiscard]] core::Result<D3D12MaterialSurfaceIdTileScheduleResult> schedule_material_surface_id_tiles_d3d12(
    D3D12Device& device, const production::MaterialSurfaceIdRecipe& recipe,
    const project::ProjectDocument& document, std::stop_token stop_token = {});

[[nodiscard]] core::Result<void> publish_world_position_map_d3d12(
    production::ProductionArtifactStore& store, production::ProductionArtifactReceipt receipt,
    const D3D12WorldPositionBakeReport& report, const project::ProjectDocument& current_document,
    const production::AdmissionPolicy& policy, std::stop_token stop_token = {});
[[nodiscard]] core::Result<void> publish_material_surface_id_map_d3d12(
    production::ProductionArtifactStore& store, production::ProductionArtifactReceipt receipt,
    const D3D12MaterialSurfaceIdBakeReport& report, const project::ProjectDocument& current_document,
    const production::AdmissionPolicy& policy, std::stop_token stop_token = {});

using D3D12HeightDisplacementTileScheduleResult = D3D12ScalarTileScheduleResult<D3D12HeightDisplacementBakeReport>;
using D3D12ThicknessTileScheduleResult = D3D12ScalarTileScheduleResult<D3D12ThicknessBakeReport>;
using D3D12CurvatureTileScheduleResult = D3D12ScalarTileScheduleResult<D3D12CurvatureBakeReport>;

[[nodiscard]] D3D12CurvatureBakeReport compile_curvature_d3d12(
    D3D12Device& device, const production::CurvatureRecipe& recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<D3D12CurvatureTileScheduleResult> schedule_curvature_tiles_d3d12(
    D3D12Device& device, const production::CurvatureRecipe& recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<void> publish_curvature_map_d3d12(
    production::ProductionArtifactStore& store, production::ProductionArtifactReceipt receipt,
    const D3D12CurvatureBakeReport& report, const geometry::EditableMesh& current_source,
    const geometry::EditableMesh& current_target, const production::AdmissionPolicy& policy,
    std::string platform_profile, std::stop_token stop_token = {});

[[nodiscard]] D3D12HeightDisplacementBakeReport compile_height_displacement_d3d12(
    D3D12Device& device, const production::HeightDisplacementRecipe& recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<D3D12HeightDisplacementTileScheduleResult> schedule_height_displacement_tiles_d3d12(
    D3D12Device& device, const production::HeightDisplacementRecipe& base_recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<void> publish_height_displacement_map_d3d12(
    production::ProductionArtifactStore& store, production::ProductionArtifactReceipt receipt,
    const D3D12HeightDisplacementBakeReport& report,
    const geometry::EditableMesh& current_source, const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy, std::string platform_profile,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<D3D12ThicknessTileScheduleResult> schedule_thickness_tiles_d3d12(
    D3D12Device& device, const production::ThicknessRecipe& base_recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<void> publish_thickness_map_d3d12(
    production::ProductionArtifactStore& store, production::ProductionArtifactReceipt receipt,
    const D3D12ThicknessBakeReport& report,
    const geometry::EditableMesh& current_source, const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy, std::string platform_profile,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<std::string> d3d12_bake_platform_profile(
    const D3D12ProjectionReport& worker);
[[nodiscard]] core::Result<std::string> d3d12_bake_platform_profile(
    std::span<const D3D12ProjectionReport> workers);

// Runs the projection on D3D12, builds the normal-map artifact from those GPU
// hits, and publishes it only when its canonical digest matches the CPU reference.
[[nodiscard]] D3D12NormalMapBakeReport compile_normal_map_d3d12(
    D3D12Device& device,
    const production::BakeRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    production::BakeNormalSpace normal_space,
    std::stop_token stop_token = {});

[[nodiscard]] D3D12NormalMapBakeReport compile_tangent_normal_map_d3d12(
    D3D12Device& device,
    const production::BakeRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

// Runs canonical AO rays on D3D12, reconstructs the RGBA8 artifact through the
// CPU reference encoder, and accepts it only when the artifact digest matches
// the deterministic CPU reference.
[[nodiscard]] D3D12AmbientOcclusionBakeReport compile_ambient_occlusion_d3d12(
    D3D12Device& device,
    const production::AmbientOcclusionRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

// Uses the D3D12 AO ray projection but reconstructs the bent-normal tangent
// vectors independently, then requires parity with the canonical CPU artifact.
[[nodiscard]] D3D12BentNormalBakeReport compile_bent_normal_d3d12(
    D3D12Device& device,
    const production::AmbientOcclusionRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

// Compiles every complete target UDIM tile in stable U,V order. Aggregate
// output/ray bounds are checked first. Cancelled jobs release submitted GPU
// work through its fence and return no partial schedule.
[[nodiscard]] core::Result<D3D12NormalMapTileScheduleResult>
schedule_normal_map_tiles_d3d12(
    D3D12Device& device,
    const production::BakeRecipe& base_recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    production::BakeNormalSpace normal_space,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<D3D12NormalMapTileScheduleResult>
schedule_tangent_normal_map_tiles_d3d12(
    D3D12Device& device,
    const production::BakeRecipe& base_recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<D3D12AmbientOcclusionTileScheduleResult>
schedule_ambient_occlusion_tiles_d3d12(
    D3D12Device& device,
    const production::AmbientOcclusionRecipe& base_recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<D3D12BentNormalTileScheduleResult>
schedule_bent_normal_tiles_d3d12(
    D3D12Device& device,
    const production::AmbientOcclusionRecipe& base_recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token = {});

// Publishes a D3D12 result only after rechecking its worker provenance, current
// mesh bindings, and deterministic CPU artifact parity through the same
// production receipt and content-addressed storage boundary as CPU bakes.
[[nodiscard]] core::Result<void> publish_normal_map_d3d12(
    production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt,
    const D3D12NormalMapBakeReport& report,
    const geometry::EditableMesh& current_source,
    const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy,
    production::BakeNormalSpace normal_space,
    std::string platform_profile,
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<void> publish_tangent_normal_map_d3d12(
    production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt,
    const D3D12NormalMapBakeReport& report,
    const geometry::EditableMesh& current_source,
    const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy,
    std::string platform_profile = "carto.d3d12.reference-verified.v1",
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<void> publish_ambient_occlusion_map_d3d12(
    production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt,
    const D3D12AmbientOcclusionBakeReport& report,
    const geometry::EditableMesh& current_source,
    const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy,
    std::string platform_profile = "carto.d3d12.reference-verified.v1",
    std::stop_token stop_token = {});

[[nodiscard]] core::Result<void> publish_bent_normal_map_d3d12(
    production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt,
    const D3D12BentNormalBakeReport& report,
    const geometry::EditableMesh& current_source,
    const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy,
    std::string platform_profile = "carto.d3d12.reference-verified.v1",
    std::stop_token stop_token = {});

} // namespace carto::d3d12
