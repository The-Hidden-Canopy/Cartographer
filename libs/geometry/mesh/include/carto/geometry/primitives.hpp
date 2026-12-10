#pragma once

#include <carto/core/result.hpp>
#include <carto/geometry/mesh.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace carto::geometry {

// Dimensions are full extents. The returned meshes use deterministic stable
// element IDs and outward/upward winding, respectively.
[[nodiscard]] core::Result<EditableMesh> make_box(core::Vec3d size);
[[nodiscard]] core::Result<EditableMesh> make_plane(double width, double depth);

enum class PanelOpeningShape { circular, rectangular, doorway, solid_wall };

struct PanelThroughOpening {
    static constexpr std::uint32_t kMinSegments = 8U;
    static constexpr std::uint32_t kMaxSegments = 96U;

    core::Vec2d center{};
    PanelOpeningShape shape = PanelOpeningShape::rectangular;
    double radius = 0.05;
    std::uint32_t segments = 24U;
    core::Vec2d rectangle_size{0.1, 0.1};
};

struct PanelOpeningParameters {
    static constexpr std::size_t kMaxAdditionalOpenings = 7U;

    core::Vec3d panel_size{0.6, 0.4, 0.04};
    core::Vec2d center{};
    PanelOpeningShape shape = PanelOpeningShape::circular;
    double radius = 0.125;
    std::uint32_t segments = 48U;
    core::Vec2d rectangle_size{0.24, 0.2};
    bool generate_uv = false;
    std::vector<PanelThroughOpening> additional_openings{};
};

// A closed solid with a through-opening on local Z. The doorway opens at
// the panel's lower Y edge; center.x locates it and rectangle_size gives
// the clear width and height. Center.y is unused for doorways. A solid
// wall uses the same exterior dimensions without a primary opening.
// Additional openings are enclosed circular or rectangular through cuts.
[[nodiscard]] core::Result<EditableMesh> make_panel_with_opening(const PanelOpeningParameters& parameters);

struct SolidStairLanding {
    std::uint32_t step = 1U; // one-based tread following this riser
    double run = 0.9;       // full horizontal depth of the landing
};

enum class SolidStairTurnDirection { left, right };

struct SolidStairTurn {
    std::uint32_t after_step = 1U;
    SolidStairTurnDirection direction = SolidStairTurnDirection::right;
};

struct SolidStairParameters {
    static constexpr std::uint32_t kMaxSteps = 128U;
    static constexpr std::size_t kMaxLandings = 8U;

    double width = 1.0;
    double riser = 0.175;
    double tread = 0.28;
    std::uint32_t steps = 8U;
    bool generate_uv = false;
    std::vector<SolidStairLanding> landings{};
    std::optional<SolidStairTurn> turn{};
};

struct SolidStairMeasurements {
    double rise{};
    double run{};
};

[[nodiscard]] core::Result<SolidStairMeasurements> measure_solid_stair(const SolidStairParameters& parameters);
// Closed stepped solid, from the floor at local Y=0. Width follows X,
// each tread advances along positive Z, and each riser advances along Y.
// A landing extends its tread without adding a riser. An optional quarter
// turn continues from the landing toward local -X (left) or +X (right).
[[nodiscard]] core::Result<EditableMesh> make_solid_stair(const SolidStairParameters& parameters);

struct SketchCorner {
    std::size_t x_axis = 0U;
    std::size_t y_axis = 0U;

    friend bool operator==(const SketchCorner&, const SketchCorner&) = default;
};

struct SketchAxisDimension {
    std::uint32_t anchor = 0U;
    std::uint32_t driven = 0U;
    // Signed offset in metres from the anchor or a position between two anchors.
    double offset = 0.0;
    std::optional<std::uint32_t> midpoint_end{};
    // Absent keeps the exact midpoint rule when a second anchor is present.
    // Explicit fractions exclude 0, 0.5, and 1 to keep one canonical recipe.
    std::optional<double> anchor_fraction{};

    friend bool operator==(const SketchAxisDimension&, const SketchAxisDimension&) = default;
};

struct DimensionedSketch {
    // Absolute coordinates in metres for axes without a dimension driver.
    // Corner indices follow the ascending order of the solved axes.
    std::vector<double> x_axes;
    std::vector<double> y_axes;
    // Ordered closed outline, with the first corner supplied only once.
    std::vector<SketchCorner> corners;
    std::vector<SketchAxisDimension> x_dimensions{};
    std::vector<SketchAxisDimension> y_dimensions{};

    friend bool operator==(const DimensionedSketch&, const DimensionedSketch&) = default;
};

[[nodiscard]] core::Result<std::vector<double>> solve_sketch_axes(
    std::span<const double> axes, std::span<const SketchAxisDimension> dimensions);
[[nodiscard]] core::Result<std::vector<core::Vec2d>> solve_dimensioned_sketch(const DimensionedSketch& sketch);

struct SketchPadAxisAnchor {
    std::uint32_t axis = 0U;
    double offset = 0.0;

    friend bool operator==(const SketchPadAxisAnchor&, const SketchPadAxisAnchor&) = default;
};

struct SketchPadCenterAnchors {
    std::optional<SketchPadAxisAnchor> x;
    std::optional<SketchPadAxisAnchor> y;

    friend bool operator==(const SketchPadCenterAnchors&, const SketchPadCenterAnchors&) = default;
};

struct SketchPadAxisSpan {
    std::uint32_t first = 0U;
    std::uint32_t second = 1U;
    double offset = 0.0;

    friend bool operator==(const SketchPadAxisSpan&, const SketchPadAxisSpan&) = default;
};

enum class SketchPadPocketEntry : std::uint8_t { positive_z, negative_z };
enum class SketchPadPocketShape : std::uint8_t { rectangle, circle };

inline constexpr std::uint32_t kMinSketchPadBoreSides = 12U;
inline constexpr std::uint32_t kDefaultSketchPadBoreSides = 32U;
inline constexpr std::uint32_t kMaxSketchPadBoreSides = 96U;

struct SketchPadPocket {
    core::Vec2d center;
    double width = 0.0;
    double height = 0.0;
    double depth = 0.0;
    SketchPadCenterAnchors anchors{};
    std::optional<SketchPadAxisSpan> width_span{};
    std::optional<SketchPadAxisSpan> height_span{};
    std::optional<double> floor_thickness{};
    SketchPadPocketEntry entry{SketchPadPocketEntry::positive_z};
    // Round pockets use width or its X span as diameter. Height is unused.
    SketchPadPocketShape shape{SketchPadPocketShape::rectangle};
    std::uint32_t sides = kDefaultSketchPadBoreSides;

    friend bool operator==(const SketchPadPocket& a, const SketchPadPocket& b) noexcept {
        return a.center.x == b.center.x && a.center.y == b.center.y && a.width == b.width &&
            a.height == b.height && a.depth == b.depth && a.anchors == b.anchors &&
            a.width_span == b.width_span && a.height_span == b.height_span &&
            a.floor_thickness == b.floor_thickness && a.entry == b.entry &&
            a.shape == b.shape && a.sides == b.sides;
    }
};

struct SketchPadThroughHole {
    core::Vec2d center;
    double diameter = 0.0;
    SketchPadCenterAnchors anchors{};
    std::optional<SketchPadAxisSpan> diameter_x_span{};
    std::uint32_t sides = kDefaultSketchPadBoreSides;

    friend bool operator==(const SketchPadThroughHole& a, const SketchPadThroughHole& b) noexcept {
        return a.center.x == b.center.x && a.center.y == b.center.y && a.diameter == b.diameter &&
            a.anchors == b.anchors && a.diameter_x_span == b.diameter_x_span && a.sides == b.sides;
    }
};

struct SketchPadThroughSlot {
    core::Vec2d center;
    double width = 0.0;
    double height = 0.0;
    SketchPadCenterAnchors anchors{};
    std::optional<SketchPadAxisSpan> width_span{};
    std::optional<SketchPadAxisSpan> height_span{};

    friend bool operator==(const SketchPadThroughSlot& a, const SketchPadThroughSlot& b) noexcept {
        return a.center.x == b.center.x && a.center.y == b.center.y && a.width == b.width &&
            a.height == b.height && a.anchors == b.anchors && a.width_span == b.width_span &&
            a.height_span == b.height_span;
    }
};

using SketchPadCut = std::variant<SketchPadPocket, SketchPadThroughHole, SketchPadThroughSlot>;
inline constexpr std::size_t kMaxSketchPadCuts = 8U;

// The fixed coordinate must be zero where a solved axis owns the value.
// Offsets and axis coordinates are in metres.
[[nodiscard]] core::Result<double> solve_sketch_pad_axis_coordinate(
    double fixed, const std::optional<SketchPadAxisAnchor>& anchor, std::span<const double> solved_axes);

// Size in metres between two solved axes plus the signed offset. A driven size stores zero in fixed.
[[nodiscard]] core::Result<double> solve_sketch_pad_size(
    double fixed, const std::optional<SketchPadAxisSpan>& span, std::span<const double> solved_axes);

// Resolve cut depth from the entry face. A driven pocket stores zero in depth
// and retains floor_thickness of material at the opposite face.
[[nodiscard]] core::Result<double> solve_sketch_pad_pocket_depth(const SketchPadPocket& pocket, double pad_depth);

// Validate the feature references and dimensions without performing a boolean.
[[nodiscard]] core::Result<void> validate_sketch_pad_cuts(
    const DimensionedSketch& sketch, double depth, std::span<const SketchPadCut> cuts);

// Caps the sketch and pads it along local Z, centered on the sketch plane.
// Blind pockets enter from their selected face. Round cuts obey the saved cutter resolution.
[[nodiscard]] core::Result<EditableMesh> make_sketch_pad(
    const DimensionedSketch& sketch, double depth, bool generate_uv = false,
    std::span<const SketchPadCut> cuts = {});

struct SketchRevolveOptions {
    double axis_x = 0.0;
    double sweep_degrees = 360.0;
    std::uint32_t segments = 48U;
    std::optional<SketchPadAxisAnchor> x_anchor{};

    friend bool operator==(const SketchRevolveOptions&, const SketchRevolveOptions&) = default;
};

// The sketch lies in XY on one side of a line parallel to Y. Axis
// vertices are shared across sectors. Partial sweeps have two planar caps.
[[nodiscard]] core::Result<void> validate_sketch_revolve(
    const DimensionedSketch& sketch, const SketchRevolveOptions& options);
[[nodiscard]] core::Result<EditableMesh> make_sketch_revolve(
    const DimensionedSketch& sketch, const SketchRevolveOptions& options, bool generate_uv = false);

enum class MeshMirrorAxis { x, y, z };

// Produces independent reflected topology. Stable vertex/face IDs and
// supported surface attributes follow their original elements.
[[nodiscard]] core::Result<EditableMesh> mirror_mesh(const EditableMesh& source, MeshMirrorAxis axis, double plane);

} // namespace carto::geometry
