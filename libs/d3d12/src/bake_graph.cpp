#include <carto/d3d12/bake_graph.hpp>

#include "ambient_occlusion_projection.hpp"
#include "bent_normal_validation.hpp"
#include "normal_map_projection.hpp"
#include "scalar_projection.hpp"
#include "uv_raster_worker.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace carto::d3d12 {
namespace {

using SourceTriangleIdentity = std::pair<std::uint64_t, std::uint32_t>;
using AmbientOcclusionRayIdentity =
    std::tuple<std::uint64_t, std::uint32_t, std::uint32_t, std::uint32_t>;

core::Result<void> validate_receipt_gpu_time(
    std::span<const D3D12ProjectionReport> reports,
    const production::ProductionArtifactReceipt& receipt,
    const production::AdmissionPolicy& policy) {
    // A dispatch interval excludes transfers and other device work; it is not
    // sufficient evidence for a whole-operation GPU time budget.
    if (policy.max_gpu_milliseconds.has_value())
        return core::Result<void>::failure(core::Diagnostic(core::ErrorCode::unsupported,
            "D3D12 dispatch timing cannot establish a total GPU time budget"));
    const auto measured = measure_bake_dispatch_time(reports);
    if (!measured) return core::Result<void>::failure(measured.error());
    const double measured_ms = static_cast<double>(measured.value()) / 1'000'000.0;
    if (receipt.cost.gpu_milliseconds != measured_ms)
        return core::Result<void>::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 receipt GPU time differs from the sealed dispatch measurement"));
    return core::Result<void>::success();
}

core::Result<void> validate_receipt_gpu_time(
    const D3D12ProjectionReport& report,
    const production::ProductionArtifactReceipt& receipt,
    const production::AdmissionPolicy& policy) {
    return validate_receipt_gpu_time(std::span<const D3D12ProjectionReport>{&report, 1U}, receipt, policy);
}

std::string hex_text(std::string_view value) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(value.size() * 2U);
    for (const char character : value) {
        const auto byte = static_cast<unsigned char>(character);
        result.push_back(digits[byte >> 4U]);
        result.push_back(digits[byte & 0x0fU]);
    }
    return result;
}

template <typename Report>
void add_error(
    Report& report,
    std::string code,
    std::string message) {
    report.artifact.reset();
    production::BakeDiagnostic diagnostic{
        std::move(code), std::move(message), true, std::nullopt, std::nullopt,
        std::nullopt, std::nullopt};
    constexpr std::size_t maximum_diagnostics = 64U;
    if (report.diagnostics.size() < maximum_diagnostics) {
        report.diagnostics.push_back(std::move(diagnostic));
    } else if (report.diagnostics.back().code == "diagnostics_truncated") {
        report.diagnostics.back().is_error = true;
    } else {
        report.diagnostics.back() = production::BakeDiagnostic{
            "diagnostics_truncated",
            "additional bake diagnostics were omitted after the bounded report limit",
            true, std::nullopt, std::nullopt, std::nullopt, std::nullopt};
    }
}

template <typename TileBakeReport>
core::Diagnostic failed_tile_schedule(
    std::string_view map_name,
    production::BakeTileCoordinate tile,
    const TileBakeReport& report) {
    const auto diagnostic = std::find_if(
        report.bake.diagnostics.begin(), report.bake.diagnostics.end(),
        [](const production::BakeDiagnostic& value) { return value.is_error; });
    const std::string detail = diagnostic == report.bake.diagnostics.end()
        ? "D3D12 tile compiler failed without an error diagnostic"
        : diagnostic->code + ": " + diagnostic->message;
    return core::Diagnostic(core::ErrorCode::validation_failed,
        std::string(map_name) + " D3D12 tile (" + std::to_string(tile.tile_u) +
            "," + std::to_string(tile.tile_v) + ") failed: " + detail);
}

core::Diagnostic cancelled_tile_schedule(std::string_view map_name) {
    return core::Diagnostic(core::ErrorCode::invalid_state,
        std::string(map_name) +
            " D3D12 tile schedule cancelled; no schedule was returned");
}

struct AmbientOcclusionD3D12Projection {
    production::detail::AmbientOcclusionProjectionWork work;
    std::optional<D3D12ProjectionReport> report;
    std::vector<std::uint8_t> hit_flags;
    bool succeeded = false;
};

AmbientOcclusionD3D12Projection project_ambient_occlusion_d3d12(
    D3D12Device& device,
    const production::AmbientOcclusionRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token) {
    AmbientOcclusionD3D12Projection result;
    const auto cancelled = [&] {
        if (!stop_token.stop_requested()) return false;
        add_error(result.work.validation, "bake_cancelled", "D3D12 ambient ray projection was cancelled");
        return true;
    };
    result.work = production::detail::prepare_ambient_occlusion_projection_work(
        recipe, source, target, stop_token);
    const bool has_validation_errors = std::any_of(
        result.work.validation.diagnostics.begin(),
        result.work.validation.diagnostics.end(),
        [](const production::BakeDiagnostic& diagnostic) { return diagnostic.is_error; });
    if (has_validation_errors || cancelled()) return result;
    if (result.work.rays.empty() || result.work.source_triangles.empty()) {
        add_error(result.work.validation, "d3d12_ao_projection_work_empty",
            "canonical AO rasterization produced no projection rays or source triangles");
        return result;
    }

    const auto settings_digest = recipe.canonical_digest();
    if (!settings_digest) {
        add_error(result.work.validation, "d3d12_ao_recipe_invalid",
            settings_digest.error().message);
        return result;
    }
    D3D12ProjectionRequest request;
    request.source_digest = recipe.binding.source.content_digest;
    request.target_digest = recipe.binding.target.content_digest;
    request.settings_digest = settings_digest.value();
    request.backface_policy = ProjectionBackfacePolicy::both_sides;
    request.triangles.reserve(result.work.source_triangles.size());
    std::map<SourceTriangleIdentity, std::size_t> source_indices;
    for (std::size_t index = 0U; index < result.work.source_triangles.size(); ++index) {
        if ((index & 255U) == 0U && cancelled()) return result;
        const auto& triangle = result.work.source_triangles[index];
        request.triangles.push_back(ProjectionTriangle{
            triangle.face_id,
            triangle.fan_index,
            triangle.positions[0U],
            triangle.positions[1U],
            triangle.positions[2U],
        });
        if (!source_indices.emplace(
                SourceTriangleIdentity{triangle.face_id, triangle.fan_index}, index).second) {
            add_error(result.work.validation, "d3d12_ao_source_identity_collision",
                "canonical AO source snapshot contains duplicate triangle identities");
            return result;
        }
    }

    std::map<AmbientOcclusionRayIdentity, std::size_t> ray_indices;
    std::vector<std::size_t> ordered_rays;
    ordered_rays.reserve(result.work.rays.size());
    request.rays.reserve(result.work.rays.size());
    for (std::size_t index = 0U; index < result.work.rays.size(); ++index) {
        if ((index & 255U) == 0U && cancelled()) return result;
        const auto& ray = result.work.rays[index];
        const AmbientOcclusionRayIdentity identity{
            ray.target_face.value, ray.texel_y, ray.texel_x, ray.sample_index};
        if (!ray_indices.emplace(identity, index).second) {
            add_error(result.work.validation, "d3d12_ao_ray_identity_collision",
                "canonical AO rasterization produced duplicate ray identities");
            return result;
        }
        ordered_rays.push_back(index);
    }
    std::stable_sort(ordered_rays.begin(), ordered_rays.end(),
        [&result](std::size_t left, std::size_t right) {
            const auto& a = result.work.rays[left];
            const auto& b = result.work.rays[right];
            return AmbientOcclusionRayIdentity{
                a.target_face.value, a.texel_y, a.texel_x, a.sample_index} <
                AmbientOcclusionRayIdentity{
                    b.target_face.value, b.texel_y, b.texel_x, b.sample_index};
        });
    for (const std::size_t index : ordered_rays) {
        if (cancelled()) return result;
        const auto& ray = result.work.rays[index];
        request.rays.push_back(ProjectionRay{
            ray.target_face.value,
            ray.texel_x,
            ray.texel_y,
            ray.sample_index,
            ray.origin,
            ray.direction,
            recipe.max_distance,
        });
    }

    auto projection = run_d3d12_projection_worker(device, request, stop_token);
    if (cancelled()) return result;
    if (!projection) {
        add_error(result.work.validation, "d3d12_ao_projection_failed",
            projection.error().message);
        return result;
    }
    result.report = std::move(projection.value());
    const D3D12ProjectionReport& evidence = *result.report;
    if (evidence.worker_version != kD3D12ProjectionWorkerVersion ||
        evidence.source_digest != request.source_digest ||
        evidence.target_digest != request.target_digest ||
        evidence.settings_digest != request.settings_digest ||
        evidence.request_digest.is_zero() ||
        !evidence.output_digest_matches() || !evidence.evidence_digest_matches() ||
        evidence.shader_source_digest.is_zero() ||
        evidence.shader_binary_digest.is_zero() ||
        evidence.compiler_invocation_digest.empty() || evidence.adapter_name.empty() ||
        evidence.stable_adapter_id.empty() || evidence.driver.empty()) {
        add_error(result.work.validation, "d3d12_ao_projection_evidence_invalid",
            "D3D12 worker report is incomplete or differs from the submitted ray request");
        return result;
    }
    if (evidence.hits.size() != request.rays.size()) {
        add_error(result.work.validation, "d3d12_ao_projection_result_count_invalid",
            "D3D12 AO worker returned a different hit count than the submitted ray count");
        return result;
    }

    result.hit_flags.assign(result.work.rays.size(), 0U);
    std::vector<bool> seen(result.work.rays.size(), false);
    for (const ProjectionHit& hit : evidence.hits) {
        if (cancelled()) return result;
        const AmbientOcclusionRayIdentity identity{
            hit.target_face_id, hit.texel_y, hit.texel_x, hit.sample_index};
        const auto ray_index = ray_indices.find(identity);
        if (ray_index == ray_indices.end() || seen[ray_index->second]) {
            add_error(result.work.validation, "d3d12_ao_projection_identity_invalid",
                "D3D12 AO worker returned an unknown or duplicate target ray identity");
            return result;
        }
        seen[ray_index->second] = true;
        if (hit.hit && !source_indices.contains(
                SourceTriangleIdentity{hit.source_face_id, hit.source_fan_index})) {
            add_error(result.work.validation, "d3d12_ao_source_identity_invalid",
                "D3D12 AO worker selected a source triangle outside the bake snapshot");
            return result;
        }
        result.hit_flags[ray_index->second] = hit.hit ? 1U : 0U;
    }
    result.succeeded = true;
    return result;
}

} // namespace

core::Result<std::uint64_t> measure_bake_dispatch_time(std::span<const D3D12ProjectionReport> reports) {
    using Output = core::Result<std::uint64_t>;
    if (reports.empty()) return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
        "D3D12 publication requires sealed compute-queue timestamp evidence"));
    std::uint64_t total = 0U;
    for (const auto& report : reports) {
        if (!report.evidence_digest_matches() || !report.gpu_dispatch_nanoseconds ||
            *report.gpu_dispatch_nanoseconds > std::numeric_limits<std::uint64_t>::max() - total) {
            return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
                "D3D12 dispatch timestamp evidence is absent, invalid or exceeds the timing range"));
        }
        total += *report.gpu_dispatch_nanoseconds;
    }
    return Output::success(total);
}

core::Result<std::string> d3d12_bake_platform_profile(
    const D3D12ProjectionReport& worker) {
    if (worker.worker_version != kD3D12ProjectionWorkerVersion ||
        worker.stable_adapter_id.empty() || worker.driver.empty() ||
        worker.compiler_invocation_digest.empty() || worker.shader_source_digest.is_zero() ||
        worker.shader_binary_digest.is_zero()) {
        return core::Result<std::string>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 worker lacks stable adapter, driver, compiler, or shader identity"));
    }
    const std::string canonical =
        "CARTO_D3D12_BAKE_PLATFORM 1\nVERSION " +
        std::to_string(worker.worker_version) + "\nADAPTER " +
        hex_text(worker.stable_adapter_id) + "\nDRIVER " + hex_text(worker.driver) +
        "\nCOMPILER " + hex_text(worker.compiler_invocation_digest) +
        "\nSHADER_SOURCE " + worker.shader_source_digest.hex() +
        "\nSHADER_BINARY " + worker.shader_binary_digest.hex() + "\n";
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(canonical.data());
    const assets::Sha256Digest digest = assets::sha256(
        std::span<const std::uint8_t>{bytes, canonical.size()});
    return core::Result<std::string>::success("carto.d3d12." + digest.hex());
}

core::Result<std::string> d3d12_bake_platform_profile(std::span<const D3D12ProjectionReport> workers) {
    using Output = core::Result<std::string>;
    if (workers.empty()) return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
        "D3D12 bake lacks projection worker provenance"));
    auto profile = d3d12_bake_platform_profile(workers.front());
    if (!profile) return profile;
    for (const auto& worker : workers.subspan(1U)) {
        const auto other = d3d12_bake_platform_profile(worker);
        if (!other || other.value() != profile.value()) {
            return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                "D3D12 bake dispatches use different worker platform profiles"));
        }
    }
    return profile;
}

D3D12NormalMapBakeReport compile_normal_map_d3d12(
    D3D12Device& device,
    const production::BakeRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    production::BakeNormalSpace normal_space,
    std::stop_token stop_token) {
    D3D12NormalMapBakeReport result;
    std::optional<D3D12ProjectionReport> projection_evidence;
    result.ray_worker_contract = production::compile_normal_map_with_ray_worker(
        recipe, source, target, normal_space,
        [&device, &projection_evidence, stop_token](
            const production::BakeRayQueryRequest& neutral_request) {
            production::BakeRayQueryReport neutral_report;
            const auto cancelled = [&] {
                if (!stop_token.stop_requested()) return false;
                neutral_report.success = false;
                neutral_report.error = "D3D12 normal ray projection was cancelled";
                neutral_report.outcomes.clear();
                return true;
            };
            D3D12ProjectionRequest request;
            request.source_digest = neutral_request.recipe.source.content_digest;
            request.target_digest = neutral_request.recipe.target.content_digest;
            request.settings_digest = neutral_request.settings_digest;
            request.backface_policy =
                neutral_request.recipe.backface_policy == production::BakeBackfacePolicy::front_only
                ? ProjectionBackfacePolicy::front_only
                : ProjectionBackfacePolicy::both_sides;
            request.triangles.reserve(neutral_request.triangles.size());
            for (const production::BakeRayQueryTriangle& triangle : neutral_request.triangles) {
                if (cancelled()) return neutral_report;
                request.triangles.push_back(ProjectionTriangle{
                    triangle.face_id,
                    triangle.fan_index,
                    triangle.positions[0U],
                    triangle.positions[1U],
                    triangle.positions[2U],
                });
            }
            request.rays.reserve(neutral_request.rays.size());
            for (const production::BakeRayQueryRay& ray : neutral_request.rays) {
                if (cancelled()) return neutral_report;
                if (ray.sample_index > std::numeric_limits<std::uint32_t>::max()) {
                    neutral_report.error = "D3D12 ray sample identity exceeds its protocol range";
                    return neutral_report;
                }
                request.rays.push_back(ProjectionRay{
                    ray.target_face_id,
                    ray.texel_x,
                    ray.texel_y,
                    static_cast<std::uint32_t>(ray.sample_index),
                    ray.origin,
                    ray.direction,
                    ray.maximum_distance,
                });
            }

            const auto projection = run_d3d12_projection_worker(device, request, stop_token);
            if (!projection) {
                neutral_report.error = projection.error().message;
                return neutral_report;
            }
            projection_evidence = projection.value();
            const D3D12ProjectionReport& evidence = *projection_evidence;
            if (evidence.worker_version != kD3D12ProjectionWorkerVersion ||
                evidence.source_digest != request.source_digest ||
                evidence.target_digest != request.target_digest ||
                evidence.settings_digest != request.settings_digest ||
                evidence.request_digest.is_zero() ||
                !evidence.output_digest_matches() ||
                !evidence.evidence_digest_matches() ||
                evidence.shader_source_digest.is_zero() ||
                evidence.shader_binary_digest.is_zero() ||
                evidence.compiler_invocation_digest.empty() ||
                evidence.stable_adapter_id.empty() || evidence.driver.empty() ||
                evidence.hits.size() != neutral_request.rays.size()) {
                neutral_report.error =
                    "D3D12 worker report is incomplete or does not match its submitted request";
                return neutral_report;
            }

            neutral_report.worker_version = evidence.worker_version;
            neutral_report.evidence_class = device.is_software_adapter()
                ? production::BakeRayEvidenceClass::software
                : production::BakeRayEvidenceClass::hardware;
            neutral_report.worker_id = evidence.stable_adapter_id;
            neutral_report.elapsed_nanoseconds = evidence.wall_time_nanoseconds;
            neutral_report.success = true;
            const std::string worker_build =
                "CARTO_D3D12_RAY_WORKER_BUILD 1\nVERSION " +
                std::to_string(evidence.worker_version) + "\nDRIVER " +
                hex_text(evidence.driver) + "\nCOMPILER " +
                hex_text(evidence.compiler_invocation_digest) + "\nSHADER_SOURCE " +
                evidence.shader_source_digest.hex() + "\nSHADER_BINARY " +
                evidence.shader_binary_digest.hex() + "\n";
            const auto* worker_build_bytes =
                reinterpret_cast<const std::uint8_t*>(worker_build.data());
            neutral_report.worker_build_digest = assets::sha256(
                std::span<const std::uint8_t>{worker_build_bytes, worker_build.size()});

            neutral_report.outcomes.reserve(evidence.hits.size());
            for (std::size_t index = 0U; index < evidence.hits.size(); ++index) {
                if ((index & 255U) == 0U && cancelled()) return neutral_report;
                const production::BakeRayQueryRay& ray = neutral_request.rays[index];
                const ProjectionHit& hit = evidence.hits[index];
                if (hit.target_face_id != ray.target_face_id ||
                    hit.texel_x != ray.texel_x || hit.texel_y != ray.texel_y ||
                    hit.sample_index != ray.sample_index) {
                    neutral_report.success = false;
                    neutral_report.error =
                        "D3D12 worker reordered or changed a canonical ray identity";
                    neutral_report.outcomes.clear();
                    return neutral_report;
                }
                production::BakeRayQueryOutcome outcome;
                outcome.sample_index = hit.sample_index;
                outcome.target_face_id = hit.target_face_id;
                outcome.texel_x = hit.texel_x;
                outcome.texel_y = hit.texel_y;
                outcome.hit = hit.hit;
                outcome.backface = hit.backface;
                if (hit.hit) {
                    outcome.source_face_id = hit.source_face_id;
                    outcome.source_fan_index = hit.source_fan_index;
                    outcome.distance = hit.distance;
                    outcome.barycentric = {
                        1.0 - static_cast<double>(hit.barycentric_u) -
                            static_cast<double>(hit.barycentric_v),
                        static_cast<double>(hit.barycentric_u),
                        static_cast<double>(hit.barycentric_v),
                    };
                }
                if (hit.has_rejected_backface) {
                    outcome.rejected_backface = std::pair{
                        hit.rejected_source_face_id,
                        hit.rejected_source_fan_index};
                }
                neutral_report.outcomes.push_back(std::move(outcome));
            }
            if (auto binding = production::refresh_bake_ray_query_report(
                    neutral_request, neutral_report); !binding) {
                neutral_report.success = false;
                neutral_report.error = binding.error().message;
            }
            return neutral_report;
        }, stop_token);
    result.bake = result.ray_worker_contract->bake;
    if (projection_evidence.has_value()) {
        result.projection = std::move(projection_evidence);
    }
    if (!result.ray_worker_contract->cpu_reference_artifact_digest.is_zero()) {
        result.cpu_reference_artifact_digest =
            result.ray_worker_contract->cpu_reference_artifact_digest;
    }
    return result;
}

D3D12NormalMapBakeReport compile_tangent_normal_map_d3d12(
    D3D12Device& device,
    const production::BakeRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token) {
    return compile_normal_map_d3d12(
        device, recipe, source, target, production::BakeNormalSpace::tangent, stop_token);
}

D3D12AmbientOcclusionBakeReport compile_ambient_occlusion_d3d12(
    D3D12Device& device,
    const production::AmbientOcclusionRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token) {
    D3D12AmbientOcclusionBakeReport result;
    AmbientOcclusionD3D12Projection projection = project_ambient_occlusion_d3d12(
        device, recipe, source, target, stop_token);
    result.projection = std::move(projection.report);
    if (!projection.succeeded) {
        result.bake = std::move(projection.work.validation);
        return result;
    }
    result.bake = production::detail::compile_ambient_occlusion_from_projection(
        std::move(projection.work), projection.hit_flags, stop_token);
    if (stop_token.stop_requested()) {
        if (result.bake.artifact.has_value())
            add_error(result.bake, "bake_cancelled", "D3D12 ambient-occlusion bake was cancelled");
        return result;
    }
    const production::AmbientOcclusionExecutionReport reference =
        production::compile_ambient_occlusion_cpu(recipe, source, target, stop_token);
    if (stop_token.stop_requested()) {
        add_error(result.bake, "bake_cancelled", "D3D12 ambient-occlusion parity check was cancelled");
        return result;
    }
    if (result.bake.succeeded() && !reference.succeeded()) {
        add_error(result.bake, "d3d12_ao_cpu_reference_rejected",
            "GPU AO bake produced an artifact while the CPU reference rejected the same inputs");
        return result;
    }
    if (!result.bake.succeeded() && reference.succeeded()) {
        add_error(result.bake, "d3d12_ao_cpu_reference_status_mismatch",
            "GPU AO bake rejected inputs accepted by the CPU reference");
        return result;
    }
    if (!result.bake.succeeded()) return result;

    result.cpu_reference_artifact_digest = reference.artifact->artifact_digest;
    if (result.bake.artifact->artifact_digest != reference.artifact->artifact_digest) {
        add_error(result.bake, "d3d12_ao_cpu_reference_artifact_mismatch",
            "GPU AO output differs from the canonical CPU bake artifact");
    }
    return result;
}

D3D12BentNormalBakeReport compile_bent_normal_d3d12(
    D3D12Device& device,
    const production::AmbientOcclusionRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token) {
    D3D12BentNormalBakeReport result;
    // The AO and bent-normal maps share canonical rays. Reconstruct each map
    // separately from the same checked D3D12 projection evidence.
    AmbientOcclusionD3D12Projection projection = project_ambient_occlusion_d3d12(
        device, recipe, source, target, stop_token);
    result.projection = std::move(projection.report);
    if (!projection.succeeded) {
        result.bake = detail::bent_normal_validation_failure(
            std::move(projection.work.validation));
        if (result.bake.diagnostics.empty()) {
            add_error(result.bake, "d3d12_bent_normal_projection_failed",
                "D3D12 bent-normal projection did not produce verified ray evidence");
        }
        return result;
    }
    result.bake = production::detail::compile_bent_normal_from_projection(
        recipe, source, target, projection.work.rays, projection.hit_flags, stop_token);
    if (!result.bake.succeeded()) return result;

    const production::BentNormalExecutionReport reference =
        production::compile_bent_normal_cpu(recipe, source, target, stop_token);
    if (stop_token.stop_requested()) {
        add_error(result.bake, "bake_cancelled", "D3D12 bent-normal parity check was cancelled");
        return result;
    }
    if (!reference.succeeded() || !reference.artifact.has_value()) {
        add_error(result.bake, "d3d12_bent_normal_cpu_reference_rejected",
            "D3D12 bent-normal bake produced an artifact while the CPU reference rejected the same inputs");
        return result;
    }
    result.cpu_reference_artifact_digest = reference.artifact->artifact_digest;
    if (result.bake.artifact->artifact_digest != reference.artifact->artifact_digest) {
        add_error(result.bake, "d3d12_bent_normal_cpu_reference_artifact_mismatch",
            "D3D12 bent-normal output differs from the canonical CPU bake artifact");
    }
    return result;
}

core::Result<D3D12NormalMapTileScheduleResult>
schedule_normal_map_tiles_d3d12(
    D3D12Device& device,
    const production::BakeRecipe& base_recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    production::BakeNormalSpace normal_space,
    std::stop_token stop_token) {
    using Output = core::Result<D3D12NormalMapTileScheduleResult>;
    if (stop_token.stop_requested()) {
        return Output::failure(cancelled_tile_schedule("normal-map"));
    }
    if (normal_space != production::BakeNormalSpace::tangent &&
        normal_space != production::BakeNormalSpace::object) {
        return Output::failure(core::Diagnostic(core::ErrorCode::invalid_argument,
            "D3D12 bake normal space is unsupported"));
    }
    if (auto result = base_recipe.validate(); !result) {
        return Output::failure(result.error());
    }
    if (auto result = production::validate_bake_sources(base_recipe, source, target); !result) {
        return Output::failure(result.error());
    }
    const auto tiles = production::enumerate_bake_tiles(
        target, base_recipe.target_uv_set, stop_token);
    if (!tiles) return Output::failure(tiles.error());
    if (tiles.value().empty() ||
        tiles.value().size() > production::kMaxBakeTileScheduleTiles) {
        return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 normal-map tile schedule is empty or exceeds its tile bound"));
    }
    const std::uint64_t tile_texels =
        static_cast<std::uint64_t>(base_recipe.width) * base_recipe.height;
    const std::uint64_t tile_bytes = tile_texels * 4ULL;
    if (tile_bytes == 0U || tiles.value().size() >
            production::kMaxBakeTileScheduleRgbaBytes / tile_bytes) {
        return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
            "D3D12 normal-map schedule exceeds its aggregate RGBA8 budget"));
    }

    D3D12NormalMapTileScheduleResult schedule;
    schedule.entries.reserve(tiles.value().size());
    for (const production::BakeTileCoordinate tile : tiles.value()) {
        if (stop_token.stop_requested()) {
            return Output::failure(cancelled_tile_schedule("normal-map"));
        }
        production::BakeRecipe tile_recipe = base_recipe;
        tile_recipe.tile_u = tile.tile_u;
        tile_recipe.tile_v = tile.tile_v;
        tile_recipe.identity = base_recipe.identity + "/tile/" +
            std::to_string(tile.tile_u) + "/" + std::to_string(tile.tile_v);
        if (auto result = tile_recipe.validate(); !result) {
            return Output::failure(result.error().with_context(
                "D3D12 UDIM tile " + std::to_string(tile.tile_u) + "," +
                std::to_string(tile.tile_v)));
        }
        const auto started = std::chrono::steady_clock::now();
        D3D12NormalMapBakeReport bake = compile_normal_map_d3d12(
            device, tile_recipe, source, target, normal_space, stop_token);
        const auto finished = std::chrono::steady_clock::now();
        if (stop_token.stop_requested()) {
            return Output::failure(cancelled_tile_schedule("normal-map"));
        }
        if (!bake.succeeded()) {
            return Output::failure(failed_tile_schedule("normal-map", tile, bake));
        }
        const double compile_milliseconds = std::chrono::duration<double, std::milli>(
            finished - started).count();
        if (!std::isfinite(compile_milliseconds) || compile_milliseconds < 0.0 ||
            compile_milliseconds > std::numeric_limits<double>::max() -
                schedule.compile_milliseconds) {
            return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                "D3D12 normal-map schedule compile duration is invalid"));
        }
        schedule.compile_milliseconds += compile_milliseconds;
        schedule.entries.push_back(D3D12NormalMapTileScheduleEntry{
            tile, std::move(bake), compile_milliseconds});
    }
    if (stop_token.stop_requested()) {
        return Output::failure(cancelled_tile_schedule("normal-map"));
    }
    if (auto result = production::validate_bake_sources(base_recipe, source, target); !result) {
        return Output::failure(result.error().with_context(
            "revalidating D3D12 normal-map sources after tile scheduling"));
    }
    return Output::success(std::move(schedule));
}

core::Result<D3D12NormalMapTileScheduleResult>
schedule_tangent_normal_map_tiles_d3d12(
    D3D12Device& device,
    const production::BakeRecipe& base_recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token) {
    return schedule_normal_map_tiles_d3d12(
        device, base_recipe, source, target, production::BakeNormalSpace::tangent, stop_token);
}

core::Result<D3D12AmbientOcclusionTileScheduleResult>
schedule_ambient_occlusion_tiles_d3d12(
    D3D12Device& device,
    const production::AmbientOcclusionRecipe& base_recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token) {
    using Output = core::Result<D3D12AmbientOcclusionTileScheduleResult>;
    if (stop_token.stop_requested()) {
        return Output::failure(cancelled_tile_schedule("ambient-occlusion"));
    }
    if (auto result = base_recipe.validate(); !result) {
        return Output::failure(result.error());
    }
    if (auto result = production::validate_bake_sources(
            base_recipe.binding, source, target); !result) {
        return Output::failure(result.error());
    }
    const auto tiles = production::enumerate_bake_tiles(
        target, base_recipe.binding.target_uv_set, stop_token);
    if (!tiles) return Output::failure(tiles.error());
    if (tiles.value().empty() ||
        tiles.value().size() > production::kMaxBakeTileScheduleTiles) {
        return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 AO tile schedule is empty or exceeds its tile bound"));
    }
    const std::uint64_t tile_texels =
        static_cast<std::uint64_t>(base_recipe.binding.width) *
        base_recipe.binding.height;
    const std::uint64_t tile_bytes = tile_texels * 4ULL;
    const std::uint64_t tile_rays = tile_texels * base_recipe.sample_count;
    if (tile_bytes == 0U || tile_rays == 0U ||
        tiles.value().size() > production::kMaxBakeTileScheduleRgbaBytes / tile_bytes ||
        tiles.value().size() > production::kMaxBakeAmbientOcclusionRays / tile_rays) {
        return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
            "D3D12 AO schedule exceeds its aggregate output or ray budget"));
    }

    D3D12AmbientOcclusionTileScheduleResult schedule;
    schedule.entries.reserve(tiles.value().size());
    for (const production::BakeTileCoordinate tile : tiles.value()) {
        if (stop_token.stop_requested()) {
            return Output::failure(cancelled_tile_schedule("ambient-occlusion"));
        }
        production::AmbientOcclusionRecipe tile_recipe = base_recipe;
        tile_recipe.binding.tile_u = tile.tile_u;
        tile_recipe.binding.tile_v = tile.tile_v;
        tile_recipe.binding.identity = base_recipe.binding.identity + "/tile/" +
            std::to_string(tile.tile_u) + "/" + std::to_string(tile.tile_v);
        if (auto result = tile_recipe.validate(); !result) {
            return Output::failure(result.error().with_context(
                "D3D12 AO UDIM tile " + std::to_string(tile.tile_u) + "," +
                std::to_string(tile.tile_v)));
        }
        const auto started = std::chrono::steady_clock::now();
        D3D12AmbientOcclusionBakeReport bake = compile_ambient_occlusion_d3d12(
            device, tile_recipe, source, target, stop_token);
        const auto finished = std::chrono::steady_clock::now();
        if (stop_token.stop_requested()) {
            return Output::failure(cancelled_tile_schedule("ambient-occlusion"));
        }
        if (!bake.succeeded()) {
            return Output::failure(failed_tile_schedule("ambient-occlusion", tile, bake));
        }
        const production::AmbientOcclusionMapArtifact& artifact = *bake.bake.artifact;
        const double compile_milliseconds = std::chrono::duration<double, std::milli>(
            finished - started).count();
        if (!std::isfinite(compile_milliseconds) || compile_milliseconds < 0.0 ||
            compile_milliseconds > std::numeric_limits<double>::max() -
                schedule.compile_milliseconds ||
            artifact.covered_texels > std::numeric_limits<std::uint64_t>::max() -
                schedule.covered_texels ||
            artifact.rays_cast > std::numeric_limits<std::uint64_t>::max() -
                schedule.rays_cast) {
            return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                "D3D12 AO schedule totals are invalid"));
        }
        schedule.covered_texels += artifact.covered_texels;
        schedule.rays_cast += artifact.rays_cast;
        schedule.compile_milliseconds += compile_milliseconds;
        schedule.entries.push_back(D3D12AmbientOcclusionTileScheduleEntry{
            tile, std::move(bake), compile_milliseconds});
    }
    if (stop_token.stop_requested()) {
        return Output::failure(cancelled_tile_schedule("ambient-occlusion"));
    }
    if (auto result = production::validate_bake_sources(
            base_recipe.binding, source, target); !result) {
        return Output::failure(result.error().with_context(
            "revalidating D3D12 AO sources after tile scheduling"));
    }
    return Output::success(std::move(schedule));
}

core::Result<D3D12BentNormalTileScheduleResult>
schedule_bent_normal_tiles_d3d12(
    D3D12Device& device,
    const production::AmbientOcclusionRecipe& base_recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    std::stop_token stop_token) {
    using Output = core::Result<D3D12BentNormalTileScheduleResult>;
    if (stop_token.stop_requested()) {
        return Output::failure(cancelled_tile_schedule("bent-normal"));
    }
    if (auto result = base_recipe.validate(); !result) {
        return Output::failure(result.error());
    }
    if (auto result = production::validate_bake_sources(
            base_recipe.binding, source, target); !result) {
        return Output::failure(result.error());
    }
    const auto tiles = production::enumerate_bake_tiles(
        target, base_recipe.binding.target_uv_set, stop_token);
    if (!tiles) return Output::failure(tiles.error());
    if (tiles.value().empty() ||
        tiles.value().size() > production::kMaxBakeTileScheduleTiles) {
        return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 bent-normal tile schedule is empty or exceeds its tile bound"));
    }
    const std::uint64_t tile_texels =
        static_cast<std::uint64_t>(base_recipe.binding.width) *
        base_recipe.binding.height;
    if (tile_texels == 0U ||
        tile_texels > std::numeric_limits<std::uint64_t>::max() / 4ULL ||
        tile_texels > std::numeric_limits<std::uint64_t>::max() /
            base_recipe.sample_count) {
        return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
            "D3D12 bent-normal tile size exceeds aggregate accounting limits"));
    }
    const std::uint64_t tile_bytes = tile_texels * 4ULL;
    const std::uint64_t tile_rays = tile_texels * base_recipe.sample_count;
    if (tiles.value().size() > production::kMaxBakeTileScheduleRgbaBytes / tile_bytes ||
        tiles.value().size() > production::kMaxBakeAmbientOcclusionRays / tile_rays) {
        return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
            "D3D12 bent-normal schedule exceeds its aggregate output or ray budget"));
    }

    D3D12BentNormalTileScheduleResult schedule;
    schedule.entries.reserve(tiles.value().size());
    for (const production::BakeTileCoordinate tile : tiles.value()) {
        if (stop_token.stop_requested()) {
            return Output::failure(cancelled_tile_schedule("bent-normal"));
        }
        production::AmbientOcclusionRecipe tile_recipe = base_recipe;
        tile_recipe.binding.tile_u = tile.tile_u;
        tile_recipe.binding.tile_v = tile.tile_v;
        tile_recipe.binding.identity = base_recipe.binding.identity + "/tile/" +
            std::to_string(tile.tile_u) + "/" + std::to_string(tile.tile_v);
        if (auto result = tile_recipe.validate(); !result) {
            return Output::failure(result.error().with_context(
                "D3D12 bent-normal UDIM tile " + std::to_string(tile.tile_u) + "," +
                std::to_string(tile.tile_v)));
        }
        const auto started = std::chrono::steady_clock::now();
        D3D12BentNormalBakeReport bake = compile_bent_normal_d3d12(
            device, tile_recipe, source, target, stop_token);
        const auto finished = std::chrono::steady_clock::now();
        if (stop_token.stop_requested()) {
            return Output::failure(cancelled_tile_schedule("bent-normal"));
        }
        if (!bake.succeeded()) {
            return Output::failure(failed_tile_schedule("bent-normal", tile, bake));
        }
        const production::BentNormalMapArtifact& artifact = *bake.bake.artifact;
        const double compile_milliseconds = std::chrono::duration<double, std::milli>(
            finished - started).count();
        if (!std::isfinite(compile_milliseconds) || compile_milliseconds < 0.0 ||
            compile_milliseconds > std::numeric_limits<double>::max() -
                schedule.compile_milliseconds ||
            artifact.covered_texels > std::numeric_limits<std::uint64_t>::max() -
                schedule.covered_texels ||
            artifact.rays_cast > std::numeric_limits<std::uint64_t>::max() -
                schedule.rays_cast ||
            artifact.occluded_rays > std::numeric_limits<std::uint64_t>::max() -
                schedule.occluded_rays) {
            return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                "D3D12 bent-normal schedule totals are invalid"));
        }
        schedule.covered_texels += artifact.covered_texels;
        schedule.rays_cast += artifact.rays_cast;
        schedule.occluded_rays += artifact.occluded_rays;
        schedule.compile_milliseconds += compile_milliseconds;
        schedule.entries.push_back(D3D12BentNormalTileScheduleEntry{
            tile, std::move(bake), compile_milliseconds});
    }
    if (stop_token.stop_requested()) {
        return Output::failure(cancelled_tile_schedule("bent-normal"));
    }
    if (auto result = production::validate_bake_sources(
            base_recipe.binding, source, target); !result) {
        return Output::failure(result.error().with_context(
            "revalidating D3D12 bent-normal sources after tile scheduling"));
    }
    return Output::success(std::move(schedule));
}

core::Result<void> publish_ambient_occlusion_map_d3d12(
    production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt,
    const D3D12AmbientOcclusionBakeReport& report,
    const geometry::EditableMesh& current_source,
    const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy,
    std::string platform_profile,
    std::stop_token stop_token) {
    if (stop_token.stop_requested())
        return core::Result<void>::failure(cancelled_tile_schedule("ambient-occlusion publication"));
    if (!report.succeeded()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 AO report lacks verified CPU parity or worker provenance"));
    }
    const production::AmbientOcclusionMapArtifact& artifact = *report.bake.artifact;
    if (auto timing = validate_receipt_gpu_time(*report.projection, receipt, policy); !timing) return timing;
    const auto worker_profile = d3d12_bake_platform_profile(*report.projection);
    if (!worker_profile || worker_profile.value() != platform_profile) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 AO receipt profile does not bind the reported adapter and shader"));
    }
    if (auto validation = artifact.validate(); !validation) return validation;
    if (auto validation = production::validate_bake_sources(
            artifact.recipe.binding, current_source, current_target); !validation) {
        return validation;
    }
    const auto reference = production::compile_ambient_occlusion_cpu(
        artifact.recipe, current_source, current_target, stop_token);
    if (stop_token.stop_requested())
        return core::Result<void>::failure(cancelled_tile_schedule("ambient-occlusion publication"));
    if (!reference.succeeded() || !reference.artifact.has_value() ||
        reference.artifact->artifact_digest != artifact.artifact_digest ||
        report.cpu_reference_artifact_digest != artifact.artifact_digest) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 AO output no longer matches the deterministic CPU reference"));
    }
    const auto expected_key = production::bake_ambient_occlusion_cook_key(
        artifact.recipe, platform_profile);
    if (!expected_key) return core::Result<void>::failure(expected_key.error());
    if (receipt.key != expected_key.value()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 AO receipt key differs from its source, target, or worker profile"));
    }
    return production::publish_ambient_occlusion_map(store, std::move(receipt), artifact,
        current_source, current_target, policy, std::move(platform_profile));
}

core::Result<void> publish_bent_normal_map_d3d12(
    production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt,
    const D3D12BentNormalBakeReport& report,
    const geometry::EditableMesh& current_source,
    const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy,
    std::string platform_profile,
    std::stop_token stop_token) {
    if (stop_token.stop_requested())
        return core::Result<void>::failure(cancelled_tile_schedule("bent-normal publication"));
    if (!report.succeeded()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 bent-normal report lacks verified CPU parity or worker provenance"));
    }
    const production::BentNormalMapArtifact& artifact = *report.bake.artifact;
    if (auto timing = validate_receipt_gpu_time(*report.projection, receipt, policy); !timing) return timing;
    const auto worker_profile = d3d12_bake_platform_profile(*report.projection);
    if (!worker_profile || worker_profile.value() != platform_profile) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 bent-normal receipt profile does not bind the reported adapter and shader"));
    }
    if (auto result = artifact.validate(); !result) return result;
    if (auto result = production::validate_bake_sources(
            artifact.recipe.binding, current_source, current_target); !result) {
        return result;
    }
    const production::BentNormalExecutionReport reference =
        production::compile_bent_normal_cpu(
            artifact.recipe, current_source, current_target, stop_token);
    if (stop_token.stop_requested())
        return core::Result<void>::failure(cancelled_tile_schedule("bent-normal publication"));
    if (!reference.succeeded() || !reference.artifact.has_value() ||
        reference.artifact->artifact_digest != artifact.artifact_digest ||
        report.cpu_reference_artifact_digest != artifact.artifact_digest) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 bent-normal output no longer matches the deterministic CPU reference"));
    }
    const auto expected_key = production::bake_bent_normal_cook_key(
        artifact.recipe, platform_profile);
    if (!expected_key) return core::Result<void>::failure(expected_key.error());
    if (receipt.key != expected_key.value()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 bent-normal receipt key differs from its source, target, or worker profile"));
    }
    return production::publish_bent_normal_map(store, std::move(receipt), artifact,
        current_source, current_target, policy, std::move(platform_profile));
}

core::Result<void> publish_normal_map_d3d12(
    production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt,
    const D3D12NormalMapBakeReport& report,
    const geometry::EditableMesh& current_source,
    const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy,
    production::BakeNormalSpace normal_space,
    std::string platform_profile,
    std::stop_token stop_token) {
    if (stop_token.stop_requested())
        return core::Result<void>::failure(cancelled_tile_schedule("normal-map publication"));
    if (!report.succeeded()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 normal-map report lacks verified CPU parity or worker provenance"));
    }
    const production::NormalMapArtifact& artifact = *report.bake.artifact;
    if (artifact.normal_space != normal_space) {
        return core::Result<void>::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 normal-map publication space differs from the verified result"));
    }
    if (auto timing = validate_receipt_gpu_time(*report.projection, receipt, policy); !timing) return timing;
    const auto worker_profile = d3d12_bake_platform_profile(*report.projection);
    if (!worker_profile || worker_profile.value() != platform_profile) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 normal-map receipt profile does not bind the reported adapter and shader"));
    }
    if (auto result = artifact.validate(); !result) return result;
    if (auto result = production::validate_bake_sources(
            artifact.recipe, current_source, current_target); !result) {
        return result;
    }
    if (!report.ray_worker_contract.has_value()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 normal-map report lacks the neutral ray-worker contract"));
    }
    if (auto result = production::validate_normal_map_ray_worker_result(
            *report.ray_worker_contract, current_source, current_target, stop_token); !result) {
        return result;
    }
    if (report.cpu_reference_artifact_digest != artifact.artifact_digest) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 normal-map output no longer matches its sealed CPU reference"));
    }
    const auto expected_key = production::bake_production_cook_key(
        artifact.recipe, normal_space, platform_profile);
    if (!expected_key) return core::Result<void>::failure(expected_key.error());
    if (receipt.key != expected_key.value()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "D3D12 normal-map receipt key differs from its source, target, or worker profile"));
    }
    if (stop_token.stop_requested())
        return core::Result<void>::failure(cancelled_tile_schedule("normal-map publication"));
    return production::publish_normal_map(store, std::move(receipt), artifact,
        current_source, current_target, policy, std::move(platform_profile));
}

core::Result<void> publish_tangent_normal_map_d3d12(
    production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt,
    const D3D12NormalMapBakeReport& report,
    const geometry::EditableMesh& current_source,
    const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy,
    std::string platform_profile,
    std::stop_token stop_token) {
    return publish_normal_map_d3d12(store, std::move(receipt), report,
        current_source, current_target, policy, production::BakeNormalSpace::tangent,
        std::move(platform_profile), stop_token);
}

namespace {

using ScalarProjectionOutcomes = core::Result<std::vector<production::detail::ScalarProjectionHit>>;

ScalarProjectionOutcomes dispatch_scalar_projection(
    D3D12Device& device, const production::BakeRecipe& binding, assets::Sha256Digest settings,
    std::span<const production::detail::ScalarProjectionTriangle> triangles,
    std::span<const production::detail::ScalarProjectionRay> rays,
    production::BakeBackfacePolicy backface_policy, D3D12ProjectionReport& evidence,
    std::stop_token stop_token) {
    const auto cancelled = [] {
        return ScalarProjectionOutcomes::failure(cancelled_tile_schedule("scalar projection"));
    };
    D3D12ProjectionRequest request;
    request.source_digest = binding.source.content_digest;
    request.target_digest = binding.target.content_digest;
    request.settings_digest = settings;
    request.backface_policy = backface_policy == production::BakeBackfacePolicy::front_only
        ? ProjectionBackfacePolicy::front_only : ProjectionBackfacePolicy::both_sides;
    request.triangles.reserve(triangles.size());
    for (const auto& triangle : triangles) {
        if (stop_token.stop_requested()) return cancelled();
        request.triangles.push_back({triangle.face_id, triangle.fan_index,
            triangle.positions[0], triangle.positions[1], triangle.positions[2]});
    }
    request.rays.reserve(rays.size());
    for (std::size_t index = 0U; index < rays.size(); ++index) {
        if (stop_token.stop_requested()) return cancelled();
        const auto& ray = rays[index];
        request.rays.push_back({ray.target_face.value, ray.x, ray.y, static_cast<std::uint32_t>(index),
            ray.origin, ray.direction, ray.maximum_distance, ray.minimum_distance});
    }
    std::sort(request.rays.begin(), request.rays.end(), [](const ProjectionRay& a, const ProjectionRay& b) {
        return std::tie(a.target_face_id, a.texel_y, a.texel_x, a.sample_index) <
            std::tie(b.target_face_id, b.texel_y, b.texel_x, b.sample_index);
    });
    auto projection = run_d3d12_projection_worker(device, request, stop_token);
    if (!projection) return ScalarProjectionOutcomes::failure(projection.error());
    auto& worker = projection.value();
    if (!worker.evidence_digest_matches() || !worker.output_digest_matches() ||
        worker.hits.size() != request.rays.size()) {
        return ScalarProjectionOutcomes::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 scalar projection has incomplete or unsealed hit evidence"));
    }
    std::vector<production::detail::ScalarProjectionHit> outcomes(rays.size());
    for (std::size_t index = 0U; index < worker.hits.size(); ++index) {
        if (stop_token.stop_requested()) return cancelled();
        const auto& ray = request.rays[index];
        const auto& hit = worker.hits[index];
        if (hit.sample_index != ray.sample_index || hit.target_face_id != ray.target_face_id ||
            hit.texel_x != ray.texel_x || hit.texel_y != ray.texel_y) {
            return ScalarProjectionOutcomes::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                "D3D12 scalar projection changed a submitted ray identity"));
        }
        const double u = hit.barycentric_u;
        const double v = hit.barycentric_v;
        outcomes[ray.sample_index] = {hit.source_face_id, hit.source_fan_index, hit.distance, hit.hit, {1.0 - u - v, u, v}};
    }
    evidence = std::move(worker);
    return ScalarProjectionOutcomes::success(std::move(outcomes));
}

template <typename Bake>
bool verified_single_projection(const Bake& bake, const std::optional<D3D12ProjectionReport>& projection,
    assets::Sha256Digest artifact_digest) {
    if (!bake.succeeded() || !projection || artifact_digest.is_zero()) return false;
    const auto& artifact = *bake.artifact;
    const auto& worker = *projection;
    const auto settings = artifact.recipe.canonical_digest();
    return artifact.artifact_digest == artifact_digest && artifact.validate() && settings &&
        worker.worker_version == kD3D12ProjectionWorkerVersion &&
        worker.source_digest == artifact.recipe.binding.source.content_digest &&
        worker.target_digest == artifact.recipe.binding.target.content_digest &&
        worker.settings_digest == settings.value() && worker.output_digest_matches() &&
        worker.evidence_digest_matches();
}

} // namespace

bool D3D12CurvatureBakeReport::succeeded() const {
    return verified_single_projection(bake, projection_, verified_artifact_digest_);
}

namespace {

template <typename Recipe>
production::detail::UvRasterWorker make_uv_raster_worker(D3D12Device& device, const Recipe& recipe,
    std::vector<D3D12ProjectionReport>& dispatches, std::stop_token stop_token) {
    return [&device, &recipe, &dispatches, stop_token](
        std::span<const production::detail::UvRasterTriangle> triangles,
        std::span<const production::detail::UvRasterSample> reference,
        std::uint32_t width, std::uint32_t height) -> core::Result<void> {
        using Output = core::Result<void>;
        const auto cancelled = [] {
            return Output::failure(core::Diagnostic(core::ErrorCode::invalid_state, "D3D12 UV raster cancelled"));
        };
        if (stop_token.stop_requested()) return cancelled();
        if (triangles.empty() || triangles.size() > kMaxD3D12ProjectionRecords || reference.empty() ||
            static_cast<std::uint64_t>(width) * height != reference.size() ||
            reference.size() > kMaxD3D12ProjectionPairs / triangles.size()) {
            return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
                "D3D12 UV tile exceeds its coverage record or candidate-pair budget"));
        }
        const auto settings = recipe.canonical_digest();
        if (!settings) return Output::failure(settings.error());
        D3D12ProjectionRequest request;
        request.source_digest = recipe.source_digest;
        request.target_digest = recipe.target_mesh_digest;
        request.settings_digest = settings.value();
        request.query_kind = ProjectionQueryKind::uv_coverage;
        request.triangles.reserve(triangles.size());
        for (const auto& triangle : triangles) {
            if (stop_token.stop_requested()) return cancelled();
            const auto vertex = [&](std::size_t corner) {
                const auto uv = triangle.tile_uvs[corner];
                return core::Vec3d{uv.x, uv.y, 0.0};
            };
            request.triangles.push_back({triangle.face.value, triangle.fan_index, vertex(0U), vertex(1U), vertex(2U)});
        }
        constexpr auto dispatch_limit = static_cast<std::size_t>(kMaxD3D12ProjectionRecords);
        request.rays.reserve(std::min(dispatch_limit, reference.size()));
        std::vector<D3D12ProjectionReport> verified;
        for (std::size_t start = 0U; start < reference.size(); start += dispatch_limit) {
            request.rays.clear();
            const auto end = std::min(start + dispatch_limit, reference.size());
            for (std::size_t index = start; index < end; ++index) {
                if ((index & 255U) == 0U && stop_token.stop_requested()) return cancelled();
                const auto x = static_cast<std::uint32_t>(index % width);
                const auto y = static_cast<std::uint32_t>(index / width);
                request.rays.push_back({recipe.target_mesh_asset, x, y, 0U,
                    {(static_cast<double>(x) + 0.5) / width, (static_cast<double>(y) + 0.5) / height, 1.0},
                    {0.0, 0.0, -1.0}, 1.0});
            }
            auto dispatched = run_d3d12_projection_worker(device, request, stop_token);
            if (!dispatched) return Output::failure(dispatched.error());
            if (stop_token.stop_requested()) return cancelled();
            const auto& report = dispatched.value();
            if (report.query_kind != request.query_kind || report.request_digest.is_zero() ||
                report.hits.size() != request.rays.size() || !report.output_digest_matches() ||
                !report.evidence_digest_matches()) {
                return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                    "D3D12 UV raster returned incomplete worker evidence"));
            }
            for (std::size_t offset = 0U; offset < report.hits.size(); ++offset) {
                if ((offset & 255U) == 0U && stop_token.stop_requested()) return cancelled();
                const auto& hit = report.hits[offset];
                const auto& sample = request.rays[offset];
                const auto& cpu = reference[start + offset];
                const bool covered = cpu.face.value != 0U;
                const auto differs = [&] {
                    return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                        "D3D12 UV coverage differs from the CPU reference at texel " +
                        std::to_string(sample.texel_x) + "," + std::to_string(sample.texel_y)));
                };
                if (hit.target_face_id != sample.target_face_id || hit.texel_x != sample.texel_x ||
                    hit.texel_y != sample.texel_y || hit.sample_index != sample.sample_index || hit.hit != covered ||
                    (covered && (hit.source_face_id != cpu.face.value || hit.source_fan_index != cpu.fan_index))) {
                    return differs();
                }
                if (covered) {
                    const double u = hit.barycentric_u;
                    const double v = hit.barycentric_v;
                    if (std::abs(1.0 - u - v - cpu.barycentric[0U]) > 1e-4 ||
                        std::abs(u - cpu.barycentric[1U]) > 1e-4 || std::abs(v - cpu.barycentric[2U]) > 1e-4) {
                        return differs();
                    }
                }
            }
            verified.push_back(std::move(dispatched).value());
        }
        dispatches = std::move(verified);
        return Output::success();
    };
}

} // namespace

D3D12WorldPositionBakeReport compile_world_position_d3d12(
    D3D12Device& device, const production::WorldPositionRecipe& recipe,
    const project::ProjectDocument& document, std::stop_token stop_token) {
    D3D12WorldPositionBakeReport result;
    result.bake = production::detail::compile_world_position_with_raster(recipe, document,
        make_uv_raster_worker(device, recipe, result.dispatches_, stop_token), stop_token);
    if (result.bake.succeeded()) result.artifact_seal_ = result.bake.artifact->artifact_digest;
    else result.dispatches_.clear();
    return result;
}

D3D12MaterialSurfaceIdBakeReport compile_material_surface_id_d3d12(
    D3D12Device& device, const production::MaterialSurfaceIdRecipe& recipe,
    const project::ProjectDocument& document, std::stop_token stop_token) {
    D3D12MaterialSurfaceIdBakeReport result;
    result.bake = production::detail::compile_material_surface_id_with_raster(recipe, document,
        make_uv_raster_worker(device, recipe, result.dispatches_, stop_token), stop_token);
    if (result.bake.succeeded()) result.artifact_seal_ = result.bake.artifact->artifact_digest;
    else result.dispatches_.clear();
    return result;
}

D3D12CurvatureBakeReport compile_curvature_d3d12(
    D3D12Device& device, const production::CurvatureRecipe& recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target, std::stop_token stop_token) {
    D3D12CurvatureBakeReport result;
    result.bake = production::detail::compile_curvature_with_projection(recipe, source, target,
        [&](auto triangles, auto rays, production::BakeBackfacePolicy policy) {
            const auto settings = recipe.canonical_digest();
            if (!settings) return ScalarProjectionOutcomes::failure(settings.error());
            D3D12ProjectionReport evidence;
            auto outcomes = dispatch_scalar_projection(device, recipe.binding, settings.value(), triangles, rays,
                policy, evidence, stop_token);
            if (outcomes) result.projection_ = std::move(evidence);
            return outcomes;
        }, stop_token);
    if (result.bake.succeeded() && result.projection_) {
        result.verified_artifact_digest_ = result.bake.artifact->artifact_digest;
    }
    return result;
}

bool D3D12HeightDisplacementBakeReport::succeeded() const {
    return verified_single_projection(bake, projection_, verified_artifact_digest_);
}

D3D12HeightDisplacementBakeReport compile_height_displacement_d3d12(
    D3D12Device& device, const production::HeightDisplacementRecipe& recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target,
    std::stop_token stop_token) {
    using namespace production::detail;
    D3D12HeightDisplacementBakeReport result;
    result.bake = compile_height_displacement_with_projection(recipe, source, target,
        [&](std::span<const ScalarProjectionTriangle> triangles, std::span<const ScalarProjectionRay> rays,
            production::BakeBackfacePolicy backface_policy) {
            const auto settings = recipe.canonical_digest();
            if (!settings) return ScalarProjectionOutcomes::failure(settings.error());
            D3D12ProjectionReport evidence;
            auto outcomes = dispatch_scalar_projection(device, recipe.binding, settings.value(), triangles, rays,
                backface_policy, evidence, stop_token);
            if (outcomes) result.projection_ = std::move(evidence);
            return outcomes;
        }, stop_token);
    if (result.bake.succeeded() && result.projection_) {
        result.verified_artifact_digest_ = result.bake.artifact->artifact_digest;
    }
    return result;
}

bool D3D12ThicknessBakeReport::succeeded() const {
    if (!bake.succeeded() || verified_artifact_digest_.is_zero()) return false;
    const auto& artifact = *bake.artifact;
    if (artifact.artifact_digest != verified_artifact_digest_ || !artifact.validate()) return false;
    const auto settings = artifact.recipe.canonical_digest();
    return settings && std::all_of(projections_.begin(), projections_.end(), [&](const auto& worker) {
        return worker.worker_version == kD3D12ProjectionWorkerVersion &&
            worker.source_digest == artifact.recipe.binding.source.content_digest &&
            worker.target_digest == artifact.recipe.binding.target.content_digest &&
            worker.settings_digest == settings.value() && !worker.hits.empty() &&
            worker.output_digest_matches() && worker.evidence_digest_matches();
    });
}

D3D12ThicknessBakeReport compile_thickness_d3d12(
    D3D12Device& device, const production::ThicknessRecipe& recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target,
    std::stop_token stop_token) {
    using namespace production::detail;
    D3D12ThicknessBakeReport result;
    std::size_t dispatch_index = 0U;
    result.bake = compile_thickness_with_projection(recipe, source, target,
        [&](std::span<const ScalarProjectionTriangle> triangles, std::span<const ScalarProjectionRay> rays,
            production::BakeBackfacePolicy backface_policy) {
            const auto settings = recipe.canonical_digest();
            if (!settings) return ScalarProjectionOutcomes::failure(settings.error());
            if (dispatch_index == result.projections_.size()) {
                return ScalarProjectionOutcomes::failure(core::Diagnostic(core::ErrorCode::invalid_state,
                    "D3D12 thickness projection requested an unexpected dispatch"));
            }
            return dispatch_scalar_projection(device, recipe.binding, settings.value(), triangles, rays,
                backface_policy, result.projections_[dispatch_index++], stop_token);
        }, stop_token);
    if (result.bake.succeeded() && dispatch_index == result.projections_.size()) {
        result.verified_artifact_digest_ = result.bake.artifact->artifact_digest;
    }
    return result;
}

namespace {

template <typename Schedule, typename Recipe, typename CompileTile>
core::Result<Schedule> schedule_scalar_tiles_d3d12(
    D3D12Device& device, const Recipe& base_recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target,
    std::string_view map_kind, CompileTile compile_tile, std::stop_token stop_token) {
    using Output = core::Result<Schedule>;
    if (stop_token.stop_requested()) return Output::failure(cancelled_tile_schedule(map_kind));
    if (auto valid = base_recipe.validate(); !valid) return Output::failure(valid.error());
    if (auto valid = production::validate_bake_sources(base_recipe.binding, source, target); !valid)
        return Output::failure(valid.error());
    const auto tiles = production::enumerate_bake_tiles(target, base_recipe.binding.target_uv_set, stop_token);
    if (!tiles) return Output::failure(tiles.error());
    const std::uint64_t tile_bytes = static_cast<std::uint64_t>(base_recipe.binding.width) *
        base_recipe.binding.height * 4ULL;
    if (tile_bytes == 0U || tiles.value().empty() || tiles.value().size() > production::kMaxBakeTileScheduleTiles ||
        tiles.value().size() > production::kMaxBakeTileScheduleRgbaBytes / tile_bytes) {
        return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
            std::string(map_kind) + " D3D12 schedule exceeds its tile or artifact budget"));
    }
    Schedule schedule;
    schedule.entries.reserve(tiles.value().size());
    std::uint64_t evidence_budget = production::kMaxBakeTileScheduleRgbaBytes -
        tile_bytes * tiles.value().size();
    for (const auto tile : tiles.value()) {
        if (stop_token.stop_requested()) return Output::failure(cancelled_tile_schedule(map_kind));
        auto recipe = base_recipe;
        recipe.binding.tile_u = tile.tile_u;
        recipe.binding.tile_v = tile.tile_v;
        recipe.binding.identity += "/tile/" + std::to_string(tile.tile_u) + "/" + std::to_string(tile.tile_v);
        const auto start = std::chrono::steady_clock::now();
        auto bake = compile_tile(device, recipe, source, target, stop_token);
        const double milliseconds = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        if (stop_token.stop_requested()) return Output::failure(cancelled_tile_schedule(map_kind));
        if (!bake.succeeded()) return Output::failure(failed_tile_schedule(map_kind, tile, bake));
        for (const auto& projection : bake_projection_reports(bake)) {
            const std::uint64_t hit_bytes = static_cast<std::uint64_t>(projection.hits.size()) * sizeof(ProjectionHit);
            if (hit_bytes > evidence_budget) {
                return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
                    std::string(map_kind) + " D3D12 schedule exceeds its retained hit budget"));
            }
            evidence_budget -= hit_bytes;
        }
        if (!std::isfinite(milliseconds) || milliseconds < 0.0 ||
            milliseconds > std::numeric_limits<double>::max() - schedule.compile_milliseconds) {
            return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
                std::string(map_kind) + " D3D12 schedule exceeds its timing range"));
        }
        schedule.compile_milliseconds += milliseconds;
        schedule.entries.push_back({tile, std::move(bake), milliseconds});
    }
    if (stop_token.stop_requested()) return Output::failure(cancelled_tile_schedule(map_kind));
    if (auto valid = production::validate_bake_sources(base_recipe.binding, source, target); !valid)
        return Output::failure(valid.error());
    return Output::success(std::move(schedule));
}

template <typename Report, typename CompileReference, typename PublishArtifact>
core::Result<void> publish_scalar_map_d3d12(
    production::ProductionArtifactStore& store, production::ProductionArtifactReceipt receipt,
    const Report& report,
    const geometry::EditableMesh& current_source, const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy, std::string platform_profile, std::stop_token stop_token,
    CompileReference compile_reference, PublishArtifact publish_artifact) {
    if (stop_token.stop_requested())
        return core::Result<void>::failure(cancelled_tile_schedule("scalar map publication"));
    if (!report.succeeded()) return core::Result<void>::failure(core::Diagnostic(core::ErrorCode::validation_failed,
        "D3D12 scalar publication requires a sealed CPU-parity result"));
    const auto projections = bake_projection_reports(report);
    if (auto timing = validate_receipt_gpu_time(projections, receipt, policy); !timing) return timing;
    const auto profile = d3d12_bake_platform_profile(projections);
    if (!profile || platform_profile != profile.value()) {
        return core::Result<void>::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 scalar receipt profile differs from the verified worker"));
    }
    const auto& artifact = *report.bake.artifact;
    const auto reference = compile_reference(artifact.recipe, current_source, current_target, stop_token);
    if (stop_token.stop_requested())
        return core::Result<void>::failure(cancelled_tile_schedule("scalar map publication"));
    if (!reference.succeeded() || reference.artifact->artifact_digest != artifact.artifact_digest) {
        return core::Result<void>::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 scalar artifact differs from the current CPU reference"));
    }
    return publish_artifact(store, std::move(receipt), artifact,
        current_source, current_target, policy, std::move(platform_profile));
}

template <typename Schedule, typename Recipe, typename ValidateSource, typename CompileTile>
core::Result<Schedule> schedule_document_uv_tiles_d3d12(D3D12Device& device,
    const Recipe& base, const project::ProjectDocument& document, std::string_view map_kind,
    std::uint64_t bytes_per_texel, ValidateSource validate_source, CompileTile compile_tile,
    std::stop_token stop_token) {
    using Output = core::Result<Schedule>;
    if (stop_token.stop_requested()) return Output::failure(cancelled_tile_schedule(map_kind));
    if (static_cast<std::uint64_t>(base.width) * base.height > production::detail::kMaxVerifiedUvRasterSamples) {
        return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
            std::string(map_kind) + " D3D12 schedule exceeds its native texel limit"));
    }
    const auto tiles = production::detail::plan_document_uv_tiles(base, document, map_kind, validate_source,
        bytes_per_texel + sizeof(ProjectionHit), stop_token);
    if (!tiles) return Output::failure(tiles.error());
    Schedule schedule;
    schedule.entries.reserve(tiles.value().size());
    for (const auto tile : tiles.value()) {
        if (stop_token.stop_requested()) return Output::failure(cancelled_tile_schedule(map_kind));
        const auto recipe = production::detail::document_uv_tile_recipe(base, tile);
        const auto start = std::chrono::steady_clock::now();
        auto bake = compile_tile(device, recipe, document, stop_token);
        const double milliseconds = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        if (stop_token.stop_requested()) return Output::failure(cancelled_tile_schedule(map_kind));
        if (!bake.succeeded()) return Output::failure(failed_tile_schedule(map_kind, tile, bake));
        if (!std::isfinite(milliseconds) || milliseconds < 0.0 ||
            milliseconds > std::numeric_limits<double>::max() - schedule.compile_milliseconds) {
            return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                std::string(map_kind) + " D3D12 schedule duration is invalid"));
        }
        schedule.compile_milliseconds += milliseconds;
        schedule.covered_texels += bake.bake.covered_texels;
        schedule.entries.push_back({tile, std::move(bake), milliseconds});
    }
    if (stop_token.stop_requested()) return Output::failure(cancelled_tile_schedule(map_kind));
    if (auto valid = validate_source(base, document); !valid) return Output::failure(valid.error());
    return Output::success(std::move(schedule));
}

template <typename Report, typename ValidateSource, typename CompileReference, typename MakeKey>
core::Result<void> publish_document_uv_map_d3d12(production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt, const Report& report,
    const project::ProjectDocument& document, const production::AdmissionPolicy& policy,
    std::stop_token stop_token, ValidateSource validate_source, CompileReference compile_reference, MakeKey make_key) {
    using Output = core::Result<void>;
    const auto cancelled = [] { return Output::failure(cancelled_tile_schedule("document map publication")); };
    if (stop_token.stop_requested()) return cancelled();
    if (!report.succeeded()) return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
        "D3D12 document map publication requires a sealed UV parity result"));
    const auto reports = report.raster_dispatches();
    if (auto valid = validate_receipt_gpu_time(reports, receipt, policy); !valid) return valid;
    const auto profile = d3d12_bake_platform_profile(reports);
    if (!profile) return Output::failure(profile.error());
    const auto& artifact = *report.bake.artifact;
    const auto key = make_key(artifact.recipe, profile.value());
    if (!key) return Output::failure(key.error());
    if (receipt.key != key.value()) return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
        "D3D12 document map receipt does not match its verified recipe and worker profile"));
    if (auto valid = validate_source(artifact.recipe, document); !valid) return valid;
    const auto canonical = compile_reference(artifact.recipe, document, stop_token);
    if (stop_token.stop_requested()) return cancelled();
    if (!canonical.succeeded() || canonical.artifact->artifact_digest != artifact.artifact_digest) {
        return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 document map differs from the current CPU reference"));
    }
    const auto payload = artifact.serialize();
    if (!payload) return Output::failure(payload.error());
    if (stop_token.stop_requested()) return cancelled();
    const production::AuthoritativeSource source{
        artifact.recipe.source_namespace, artifact.recipe.source_revision, artifact.recipe.source_digest};
    return store.publish(std::move(receipt), payload.value(), source, policy);
}

} // namespace

core::Result<D3D12HeightDisplacementTileScheduleResult> schedule_height_displacement_tiles_d3d12(
    D3D12Device& device, const production::HeightDisplacementRecipe& base_recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target, std::stop_token stop_token) {
    return schedule_scalar_tiles_d3d12<D3D12HeightDisplacementTileScheduleResult>(device, base_recipe,
        source, target, "height displacement", compile_height_displacement_d3d12, stop_token);
}

core::Result<D3D12ThicknessTileScheduleResult> schedule_thickness_tiles_d3d12(
    D3D12Device& device, const production::ThicknessRecipe& base_recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target, std::stop_token stop_token) {
    return schedule_scalar_tiles_d3d12<D3D12ThicknessTileScheduleResult>(device, base_recipe,
        source, target, "thickness", compile_thickness_d3d12, stop_token);
}

core::Result<D3D12CurvatureTileScheduleResult> schedule_curvature_tiles_d3d12(
    D3D12Device& device, const production::CurvatureRecipe& base_recipe,
    const geometry::EditableMesh& source, const geometry::EditableMesh& target, std::stop_token stop_token) {
    return schedule_scalar_tiles_d3d12<D3D12CurvatureTileScheduleResult>(device, base_recipe,
        source, target, "curvature", compile_curvature_d3d12, stop_token);
}

core::Result<void> publish_height_displacement_map_d3d12(
    production::ProductionArtifactStore& store, production::ProductionArtifactReceipt receipt,
    const D3D12HeightDisplacementBakeReport& report,
    const geometry::EditableMesh& current_source, const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy, std::string platform_profile, std::stop_token stop_token) {
    return publish_scalar_map_d3d12(store, std::move(receipt), report, current_source, current_target,
        policy, std::move(platform_profile), stop_token,
        production::compile_height_displacement_cpu, production::publish_height_displacement_map);
}

core::Result<void> publish_thickness_map_d3d12(
    production::ProductionArtifactStore& store, production::ProductionArtifactReceipt receipt,
    const D3D12ThicknessBakeReport& report,
    const geometry::EditableMesh& current_source, const geometry::EditableMesh& current_target,
    const production::AdmissionPolicy& policy, std::string platform_profile, std::stop_token stop_token) {
    return publish_scalar_map_d3d12(store, std::move(receipt), report, current_source, current_target,
        policy, std::move(platform_profile), stop_token, production::compile_thickness_cpu, production::publish_thickness_map);
}

core::Result<void> publish_curvature_map_d3d12(
    production::ProductionArtifactStore& store, production::ProductionArtifactReceipt receipt,
    const D3D12CurvatureBakeReport& report, const geometry::EditableMesh& source,
    const geometry::EditableMesh& target, const production::AdmissionPolicy& policy,
    std::string platform_profile, std::stop_token stop_token) {
    return publish_scalar_map_d3d12(store, std::move(receipt), report, source, target,
        policy, std::move(platform_profile), stop_token, production::compile_curvature_cpu, production::publish_curvature_map);
}

core::Result<D3D12WorldPositionTileScheduleResult> schedule_world_position_tiles_d3d12(
    D3D12Device& device, const production::WorldPositionRecipe& base, const project::ProjectDocument& document,
    std::stop_token stop_token) {
    return schedule_document_uv_tiles_d3d12<D3D12WorldPositionTileScheduleResult>(device,
        base, document, "world-position", 32U, production::validate_world_position_source,
        compile_world_position_d3d12, stop_token);
}

core::Result<D3D12MaterialSurfaceIdTileScheduleResult> schedule_material_surface_id_tiles_d3d12(
    D3D12Device& device, const production::MaterialSurfaceIdRecipe& base, const project::ProjectDocument& document,
    std::stop_token stop_token) {
    return schedule_document_uv_tiles_d3d12<D3D12MaterialSurfaceIdTileScheduleResult>(device,
        base, document, "material/surface ID", production::kMaterialSurfaceIdTexelBytes,
        production::validate_material_surface_id_source, compile_material_surface_id_d3d12, stop_token);
}

core::Result<void> publish_world_position_map_d3d12(production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt, const D3D12WorldPositionBakeReport& report,
    const project::ProjectDocument& document, const production::AdmissionPolicy& policy, std::stop_token stop_token) {
    return publish_document_uv_map_d3d12(store, std::move(receipt), report, document, policy, stop_token,
        production::validate_world_position_source, production::compile_world_position_cpu,
        production::world_position_cook_key);
}

core::Result<void> publish_material_surface_id_map_d3d12(production::ProductionArtifactStore& store,
    production::ProductionArtifactReceipt receipt, const D3D12MaterialSurfaceIdBakeReport& report,
    const project::ProjectDocument& document, const production::AdmissionPolicy& policy, std::stop_token stop_token) {
    return publish_document_uv_map_d3d12(store, std::move(receipt), report, document, policy, stop_token,
        production::validate_material_surface_id_source, production::compile_material_surface_id_cpu,
        production::material_surface_id_cook_key);
}

} // namespace carto::d3d12
