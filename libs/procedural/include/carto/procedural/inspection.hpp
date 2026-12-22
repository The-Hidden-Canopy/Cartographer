#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/procedural/asset.hpp>
#include <carto/procedural/generator.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace carto::procedural {

// Independent dimensional inspection of a mesh.
//
// A requirements document lists characteristics, each a measure Cartographer
// takes from the mesh itself and an inclusive tolerance band. Inspection
// re-measures the mesh (it never trusts a provider's or receipt's figures),
// attaches a stated floating-point rounding bound to each value, and gives
// every characteristic one of four statuses:
//
//   conforming        the whole interval value +/- bound lies inside the band
//   out_of_tolerance  the whole interval lies outside the band
//   indeterminate     the interval straddles a band edge
//   not_measurable    the measure has no meaning for this mesh, such as the
//                     enclosed volume of an open surface
//
// The summary is out_of_tolerance if any characteristic is, else incomplete
// if any is not measurable, else indeterminate if any is, else conforming.
// The rounding bound is arithmetic error only. It is not a measurement
// uncertainty in the metrology sense and says nothing about how faithful the
// mesh is to a physical part. A report never accepts or rejects anything:
// its disposition is always pending_review, for a person to decide.
//
// Both documents have canonical text forms. The report's text names the
// SHA-256 of the requirements text and the geometry digest it was taken
// from, so verify_inspection_report can recompute it from those inputs and
// refuse a report that was edited, or taken from other inputs.

enum class InspectionMeasure : std::uint8_t {
    extent_x,
    extent_y,
    extent_z,
    minimum_x,
    minimum_y,
    minimum_z,
    maximum_x,
    maximum_y,
    maximum_z,
    surface_area,
    enclosed_volume,
    vertex_count,
    triangle_count,
};

[[nodiscard]] std::string_view inspection_measure_name(InspectionMeasure measure) noexcept;
[[nodiscard]] std::optional<InspectionMeasure> parse_inspection_measure(
    std::string_view name) noexcept;

struct DimensionalCharacteristic {
    std::string id;  // a recipe token, unique in its document
    InspectionMeasure measure = InspectionMeasure::extent_y;
    std::optional<double> lower;  // inclusive; absent means unbounded below
    std::optional<double> upper;  // inclusive; absent means unbounded above
};

struct InspectionRequirements {
    static constexpr std::size_t kMaxCharacteristics = 256U;
    static constexpr std::size_t kMaxSerializedBytes = 65'536U;

    std::string document_id;  // a recipe token
    std::uint32_t revision = 1U;
    std::vector<DimensionalCharacteristic> characteristics;

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] core::Result<std::string> serialize() const;
    [[nodiscard]] static core::Result<InspectionRequirements> deserialize(std::string_view text);
    [[nodiscard]] core::Result<assets::Sha256Digest> digest() const;
};

enum class CharacteristicStatus : std::uint8_t {
    conforming,
    indeterminate,
    out_of_tolerance,
    not_measurable,
};

enum class InspectionSummary : std::uint8_t {
    conforming,
    indeterminate,
    incomplete,
    out_of_tolerance,
};

[[nodiscard]] std::string_view characteristic_status_name(CharacteristicStatus status) noexcept;
[[nodiscard]] std::string_view inspection_summary_name(InspectionSummary summary) noexcept;

struct CharacteristicResult {
    std::string id;
    InspectionMeasure measure = InspectionMeasure::extent_y;
    std::optional<double> value;  // absent when not measurable
    double rounding_bound = 0.0;
    std::optional<double> lower;
    std::optional<double> upper;
    CharacteristicStatus status = CharacteristicStatus::not_measurable;
};

struct InspectionReport {
    std::string document_id;
    std::uint32_t revision = 1U;
    assets::Sha256Digest requirements_digest;
    assets::Sha256Digest geometry_digest;
    std::vector<CharacteristicResult> results;  // in requirements order
    InspectionSummary summary = InspectionSummary::incomplete;

    // Canonical text; it always ends with "disposition pending_review".
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] assets::Sha256Digest digest() const;
};

// Inspects any mesh. The caller names the geometry digest the report binds
// to; the mesh is checked and measured with measure_mesh first and refused
// if it fails those checks.
[[nodiscard]] core::Result<InspectionReport> inspect_mesh(
    const InspectionRequirements& requirements,
    const GeneratedMesh& mesh,
    const assets::Sha256Digest& geometry_digest,
    const GenerationLimits& limits = {});

// Inspects a generated asset, binding the report to its output digest after
// checking that the digest matches the mesh it carries.
[[nodiscard]] core::Result<InspectionReport> inspect_generated_asset(
    const InspectionRequirements& requirements,
    const GeneratedAsset& asset,
    const GenerationLimits& limits = {});

// Recomputes the report from the requirements and the mesh, and succeeds only
// when `report_text` is byte-for-byte the canonical report for them.
[[nodiscard]] core::Result<void> verify_inspection_report(
    std::string_view report_text,
    const InspectionRequirements& requirements,
    const GeneratedMesh& mesh,
    const assets::Sha256Digest& geometry_digest,
    const GenerationLimits& limits = {});

} // namespace carto::procedural
