#include <carto/geometry/sweep.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <span>
#include <sstream>
#include <string>
#include <utility>

namespace carto::geometry {

namespace {

constexpr double kFrameEpsilon = 1.0e-12;
constexpr double kJointTangentDotMinimum = 1.0 - 1.0e-8;
constexpr double kMaxProfileCoordinate = 1.0e4;
constexpr double kMaxScale = 100.0;

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

bool valid_identity(std::string_view identity) noexcept {
    if (identity.empty() || identity.size() > SweepSource::kMaxIdentityBytes) return false;
    for (const char value : identity) {
        const bool letter = (value >= 'a' && value <= 'z') ||
            (value >= 'A' && value <= 'Z');
        const bool digit = value >= '0' && value <= '9';
        if (!letter && !digit && value != '.' && value != '_' && value != '-') return false;
    }
    return identity.front() != '.' && identity.front() != '-' && identity.front() != '_';
}

bool valid_cap_policy(SweepCapPolicy policy) noexcept {
    return policy == SweepCapPolicy::open || policy == SweepCapPolicy::both ||
        policy == SweepCapPolicy::start || policy == SweepCapPolicy::end || policy == SweepCapPolicy::loop;
}

bool same_position(core::Vec3d a, core::Vec3d b) noexcept {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

double cross2(core::Vec2d a, core::Vec2d b, core::Vec2d c) noexcept {
    return (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x);
}

double polygon_area_twice(const std::vector<core::Vec2d>& points) noexcept {
    double area = 0.0;
    for (std::size_t index = 0U; index < points.size(); ++index) {
        const auto& current = points[index];
        const auto& next = points[(index + 1U) % points.size()];
        area += current.x * next.y - next.x * current.y;
    }
    return area;
}

int orientation_sign(double value) noexcept {
    constexpr double kEpsilon = 1.0e-12;
    if (value > kEpsilon) return 1;
    if (value < -kEpsilon) return -1;
    return 0;
}

bool on_segment(core::Vec2d a, core::Vec2d b, core::Vec2d point) noexcept {
    constexpr double kEpsilon = 1.0e-12;
    return point.x >= std::min(a.x, b.x) - kEpsilon &&
        point.x <= std::max(a.x, b.x) + kEpsilon &&
        point.y >= std::min(a.y, b.y) - kEpsilon &&
        point.y <= std::max(a.y, b.y) + kEpsilon;
}

bool segments_intersect(
    core::Vec2d a, core::Vec2d b, core::Vec2d c, core::Vec2d d) noexcept {
    const auto orient = [](core::Vec2d p, core::Vec2d q, core::Vec2d r) {
        return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
    };
    const int abc = orientation_sign(orient(a, b, c));
    const int abd = orientation_sign(orient(a, b, d));
    const int cda = orientation_sign(orient(c, d, a));
    const int cdb = orientation_sign(orient(c, d, b));
    if (abc != abd && cda != cdb && abc != 0 && abd != 0 && cda != 0 && cdb != 0) {
        return true;
    }
    return (abc == 0 && on_segment(a, b, c)) ||
        (abd == 0 && on_segment(a, b, d)) ||
        (cda == 0 && on_segment(c, d, a)) ||
        (cdb == 0 && on_segment(c, d, b));
}

bool read_unsigned(std::istream& input, std::uint64_t& value) {
    std::string token;
    if (!(input >> token) || token.empty()) return false;
    const auto parsed = std::from_chars(token.data(), token.data() + token.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size();
}

bool read_double(std::istream& input, double& value) {
    std::string token;
    if (!(input >> token) || token.empty()) return false;
    const auto parsed = std::from_chars(token.data(), token.data() + token.size(), value,
        std::chars_format::general);
    return parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size() &&
        std::isfinite(value);
}

core::Vec3d rotate_about_axis(
    core::Vec3d value, core::Vec3d axis, double sine, double cosine) noexcept {
    return value * cosine + core::cross(axis, value) * sine +
        axis * (core::dot(axis, value) * (1.0 - cosine));
}

struct Frame final {
    core::Vec3d tangent;
    core::Vec3d binormal;
    core::Vec3d normal;
};

core::Result<Frame> initial_frame(core::Vec3d tangent, core::Vec3d reference_up) {
    const auto projected_up = reference_up - tangent * core::dot(reference_up, tangent);
    const auto normal = projected_up.normalized();
    if (!normal.finite()) {
        return core::Result<Frame>::failure(validation(
            "sweep reference frame is parallel to the initial centerline tangent"));
    }
    const auto binormal = core::cross(tangent, normal).normalized();
    if (!binormal.finite()) {
        return core::Result<Frame>::failure(validation(
            "sweep reference frame could not produce an orthogonal basis"));
    }
    return core::Result<Frame>::success(Frame{tangent, binormal, normal});
}

core::Result<Frame> transport_frame(const Frame& previous, core::Vec3d tangent) {
    const double cosine = std::clamp(core::dot(previous.tangent, tangent), -1.0, 1.0);
    auto axis = core::cross(previous.tangent, tangent);
    const double sine = axis.length();
    if (!std::isfinite(sine)) {
        return core::Result<Frame>::failure(validation(
            "sweep frame transport encountered a non-finite tangent change"));
    }
    if (cosine < -1.0 + 1.0e-10) {
        return core::Result<Frame>::failure(validation(
            "sweep centerline contains an ambiguous near-180-degree reversal"));
    }

    core::Vec3d normal = previous.normal;
    if (sine > kFrameEpsilon) {
        axis = axis * (1.0 / sine);
        normal = rotate_about_axis(normal, axis, sine, cosine);
    }
    normal = (normal - tangent * core::dot(normal, tangent)).normalized();
    const auto binormal = core::cross(tangent, normal).normalized();
    if (!normal.finite() || !binormal.finite()) {
        return core::Result<Frame>::failure(validation(
            "sweep frame transport could not maintain an orthogonal basis"));
    }
    return core::Result<Frame>::success(Frame{tangent, binormal, normal});
}

} // namespace

core::Result<StraightSweepMeasure> measure_straight_sweep(
    const SweepSource& source, const CurvePath& centerline) {
    using Result = core::Result<StraightSweepMeasure>;
    if (auto valid = source.validate(); !valid) return Result::failure(valid.error());
    if (auto valid = centerline.validate(); !valid) return Result::failure(valid.error());
    if (source.centerline_identity != centerline.source_identity ||
        source.centerline_revision != centerline.source_revision) {
        return Result::failure(core::Diagnostic(core::ErrorCode::stale_data,
            "straight sweep measure requires the exact authored centerline"));
    }
    if (centerline.segments.size() != 1U || source.cap_policy != SweepCapPolicy::both ||
        source.inner_profile_scale != 0.0 || source.start_scale != source.end_scale) {
        return Result::failure(core::Diagnostic(core::ErrorCode::unsupported,
            "straight sweep measure supports one filled, capped, constant-scale segment"));
    }
    const auto& s = centerline.segments.front();
    const double coordinates[3][4] = {{s.p0.x, s.p1.x, s.p2.x, s.p3.x},
        {s.p0.y, s.p1.y, s.p2.y, s.p3.y}, {s.p0.z, s.p1.z, s.p2.z, s.p3.z}};
    int axis = -1;
    for (int i = 0; i < 3; ++i) {
        const auto& c = coordinates[i];
        if (c[0] == c[1] && c[1] == c[2] && c[2] == c[3]) continue;
        if (axis != -1 || !((c[0] < c[1] && c[1] < c[2] && c[2] < c[3]) ||
            (c[0] > c[1] && c[1] > c[2] && c[2] > c[3]))) {
            return Result::failure(core::Diagnostic(core::ErrorCode::unsupported,
                "straight sweep measure requires a monotone axis-aligned path"));
        }
        axis = i;
    }
    if (axis == -1) return Result::failure(validation("straight sweep path has zero length"));
    core::Vec3d tangent{};
    const double direction = coordinates[axis][3] > coordinates[axis][0] ? 1.0 : -1.0;
    if (axis == 0) tangent.x = direction;
    else if (axis == 1) tangent.y = direction;
    else tangent.z = direction;
    if (auto frame = initial_frame(tangent, source.reference_up); !frame)
        return Result::failure(frame.error());
    const double area = 0.5 * polygon_area_twice(source.profile) *
        source.start_scale * source.start_scale;
    const double length = std::abs(coordinates[axis][3] - coordinates[axis][0]);
    const double volume = area * length;
    if (!std::isfinite(area) || !std::isfinite(length) || !std::isfinite(volume) ||
        area <= 0.0 || length <= 0.0 || volume <= 0.0) {
        return Result::failure(validation("straight sweep source measure is non-finite or degenerate"));
    }
    return Result::success({source.source_identity, source.source_revision,
        centerline.source_identity, centerline.source_revision, area, length, volume, std::nullopt});
}

core::Result<void> SweepSource::validate() const {
    if (!valid_identity(source_identity) || source_revision.value() == 0U ||
        !valid_identity(centerline_identity) || centerline_revision.value() == 0U) {
        return core::Result<void>::failure(invalid(
            "sweep source or centerline identity/revision is invalid"));
    }
    if (profile.size() < 3U || profile.size() > kMaxProfilePoints) {
        return core::Result<void>::failure(validation(
            "sweep profile point count is outside its supported bound"));
    }
    const double reference_up_length = reference_up.length();
    if (!reference_up.finite() || !std::isfinite(reference_up_length) ||
        reference_up_length <= kFrameEpsilon) {
        return core::Result<void>::failure(validation(
            "sweep reference-up vector must be finite and nonzero"));
    }
    if (samples_per_segment == 0U ||
        samples_per_segment > CurvePath::kMaxSamplesPerSegment ||
        samples_per_segment > kMaxStations ||
        start_scale <= 0.0 || end_scale <= 0.0 ||
        start_scale > kMaxScale || end_scale > kMaxScale ||
        !std::isfinite(start_scale) || !std::isfinite(end_scale)) {
        return core::Result<void>::failure(validation(
            "sweep sampling or endpoint scale is outside its supported bound"));
    }
    if (!valid_cap_policy(cap_policy)) {
        return core::Result<void>::failure(invalid("sweep cap policy is unknown"));
    }
    if (cap_policy == SweepCapPolicy::loop && start_scale != end_scale)
        return core::Result<void>::failure(validation("closed sweep requires one matching endpoint scale"));
    for (const auto point : profile) {
        if (!point.finite() || std::abs(point.x) > kMaxProfileCoordinate ||
            std::abs(point.y) > kMaxProfileCoordinate) {
            return core::Result<void>::failure(validation(
                "sweep profile contains a non-finite or out-of-range point"));
        }
    }
    if (!(polygon_area_twice(profile) > kFrameEpsilon)) {
        return core::Result<void>::failure(validation(
            "sweep profile must have positive counter-clockwise area"));
    }
    for (std::size_t index = 0U; index < profile.size(); ++index) {
        const auto& current = profile[index];
        const auto& next = profile[(index + 1U) % profile.size()];
        const auto& after_next = profile[(index + 2U) % profile.size()];
        if (std::hypot(next.x - current.x, next.y - current.y) <= kFrameEpsilon ||
            cross2(current, next, after_next) <= kFrameEpsilon) {
            return core::Result<void>::failure(validation(
                "sweep profile must be strictly convex with distinct ordered points"));
        }
    }
    for (std::size_t first = 0U; first < profile.size(); ++first) {
        const std::size_t first_next = (first + 1U) % profile.size();
        for (std::size_t second = first + 1U; second < profile.size(); ++second) {
            const std::size_t second_next = (second + 1U) % profile.size();
            if (first == second || first_next == second || second_next == first) continue;
            if (segments_intersect(
                profile[first], profile[first_next], profile[second], profile[second_next])) {
                return core::Result<void>::failure(validation(
                    "sweep profile contains intersecting non-adjacent edges"));
            }
        }
    }
    if (!std::isfinite(inner_profile_scale) || inner_profile_scale < 0.0 ||
        inner_profile_scale >= 1.0) {
        return core::Result<void>::failure(validation(
            "sweep inner profile scale must be zero (solid) or strictly between zero and one"));
    }
    if (inner_profile_scale > 0.0) {
        for (std::size_t index = 0U; index < profile.size(); ++index) {
            const auto a = profile[index];
            const auto b = profile[(index + 1U) % profile.size()];
            const double edge_length = std::hypot(b.x - a.x, b.y - a.y);
            const double origin_distance = (a.x * b.y - a.y * b.x) / edge_length;
            if (!std::isfinite(origin_distance) ||
                origin_distance * (1.0 - inner_profile_scale) *
                    std::min(start_scale, end_scale) <= kFrameEpsilon) {
                return core::Result<void>::failure(validation(
                    "hollow sweep requires the profile origin strictly inside with a resolvable wall"));
            }
        }
        SweepSource inner = *this;
        inner.inner_profile_scale = 0.0;
        for (auto& point : inner.profile) {
            point.x *= inner_profile_scale;
            point.y *= inner_profile_scale;
        }
        if (auto result = inner.validate(); !result) {
            return core::Result<void>::failure(result.error().with_context("sweep inner profile"));
        }
    }
    return core::Result<void>::success();
}

std::string SweepSource::serialize() const {
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::setprecision(std::numeric_limits<double>::max_digits10);
    const std::uint32_t version = owner_object_id != 0U ? kSchemaVersion
        : inner_profile_scale == 0.0 ? 1U : 2U;
    output << "CARTOGRAPHER_SWEEP_SOURCE "
           << version << '\n';
    output << "IDENTITY " << std::quoted(source_identity) << ' '
           << source_revision.value() << '\n';
    output << "CENTERLINE " << std::quoted(centerline_identity) << ' '
           << centerline_revision.value() << '\n';
    if (version >= 3U) output << "OWNER_OBJECT " << owner_object_id << '\n';
    output << "SAMPLING " << samples_per_segment << '\n';
    output << "FRAME " << reference_up.x << ' ' << reference_up.y << ' '
           << reference_up.z << '\n';
    output << "SCALE " << start_scale << ' ' << end_scale << '\n';
    output << "CAPS " << static_cast<unsigned>(cap_policy) << '\n';
    if (version >= 2U) output << "INNER_SCALE " << inner_profile_scale << '\n';
    output << "PROFILE " << profile.size() << '\n';
    for (const auto point : profile) output << "POINT " << point.x << ' ' << point.y << '\n';
    return output.str();
}

core::Result<SweepSource> SweepSource::deserialize(std::string_view text) {
    if (text.empty() || text.size() > kMaxSerializedBytes) {
        return core::Result<SweepSource>::failure(validation(
            "sweep source is empty or exceeds its serialized size limit"));
    }
    std::istringstream input{std::string(text)};
    input.imbue(std::locale::classic());
    std::string marker;
    std::uint64_t version = 0U;
    if (!(input >> marker) || marker != "CARTOGRAPHER_SWEEP_SOURCE" ||
        !read_unsigned(input, version) || version == 0U || version > kSchemaVersion) {
        return core::Result<SweepSource>::failure(validation(
            "sweep source header or schema version is unsupported"));
    }

    SweepSource source;
    std::string field;
    std::uint64_t source_revision = 0U;
    std::uint64_t centerline_revision = 0U;
    if (!(input >> field) || field != "IDENTITY" ||
        !(input >> std::quoted(source.source_identity)) ||
        !read_unsigned(input, source_revision) ||
        !(input >> field) || field != "CENTERLINE" ||
        !(input >> std::quoted(source.centerline_identity)) ||
        !read_unsigned(input, centerline_revision)) {
        return core::Result<SweepSource>::failure(validation(
            "sweep source identity block is malformed"));
    }
    source.source_revision = core::Revision{source_revision};
    source.centerline_revision = core::Revision{centerline_revision};

    if (version >= 3U) {
        std::uint64_t owner_object_id = 0U;
        if (!(input >> field) || field != "OWNER_OBJECT" ||
            !read_unsigned(input, owner_object_id) || owner_object_id == 0U) {
            return core::Result<SweepSource>::failure(validation(
                "sweep source owner-object binding is malformed"));
        }
        source.owner_object_id = owner_object_id;
    }

    std::uint64_t sample_count = 0U;
    if (!(input >> field) || field != "SAMPLING" || !read_unsigned(input, sample_count) ||
        sample_count > std::numeric_limits<std::uint32_t>::max()) {
        return core::Result<SweepSource>::failure(validation(
            "sweep source sampling block is malformed"));
    }
    source.samples_per_segment = static_cast<std::uint32_t>(sample_count);
    if (!(input >> field) || field != "FRAME" ||
        !read_double(input, source.reference_up.x) ||
        !read_double(input, source.reference_up.y) ||
        !read_double(input, source.reference_up.z) ||
        !(input >> field) || field != "SCALE" ||
        !read_double(input, source.start_scale) || !read_double(input, source.end_scale)) {
        return core::Result<SweepSource>::failure(validation(
            "sweep source frame or scale block is malformed"));
    }
    std::uint64_t encoded_caps = 0U;
    if (!(input >> field) || field != "CAPS" || !read_unsigned(input, encoded_caps) ||
        encoded_caps > std::numeric_limits<std::uint8_t>::max()) {
        return core::Result<SweepSource>::failure(validation(
            "sweep source cap block is malformed"));
    }
    source.cap_policy = static_cast<SweepCapPolicy>(encoded_caps);
    if (version >= 2U &&
        (!(input >> field) || field != "INNER_SCALE" ||
         !read_double(input, source.inner_profile_scale) ||
         (version == 2U ? source.inner_profile_scale <= 0.0
                        : source.inner_profile_scale < 0.0))) {
        return core::Result<SweepSource>::failure(validation(
            "hollow sweep source inner profile block is malformed"));
    }

    std::uint64_t profile_count = 0U;
    if (!(input >> field) || field != "PROFILE" || !read_unsigned(input, profile_count) ||
        profile_count > kMaxProfilePoints) {
        return core::Result<SweepSource>::failure(validation(
            "sweep source profile block exceeds its bounded capacity"));
    }
    source.profile.reserve(static_cast<std::size_t>(profile_count));
    for (std::uint64_t index = 0U; index < profile_count; ++index) {
        core::Vec2d point;
        if (!(input >> field) || field != "POINT" ||
            !read_double(input, point.x) || !read_double(input, point.y)) {
            return core::Result<SweepSource>::failure(validation(
                "sweep source profile point is malformed"));
        }
        source.profile.push_back(point);
    }
    if (input >> field) {
        return core::Result<SweepSource>::failure(validation(
            "sweep source contains trailing data"));
    }
    if (auto result = source.validate(); !result) {
        return core::Result<SweepSource>::failure(result.error());
    }
    return core::Result<SweepSource>::success(std::move(source));
}

std::string railing_member_identity(std::string_view railing, std::size_t index) {
    if (index == 0U) return std::string(railing) + ".top";
    if (index == 1U) return std::string(railing) + ".bottom";
    return std::string(railing) + ".post-" + std::to_string(index - 1U);
}

core::Result<std::vector<core::Vec2d>> build_railing_member_profile(
    double width, double depth, double corner_radius) {
    using Result = core::Result<std::vector<core::Vec2d>>;
    const double x = width * 0.5;
    const double y = depth * 0.5;
    if (!std::isfinite(width) || !std::isfinite(depth) || x <= 0.0 || y <= 0.0 ||
        !std::isfinite(corner_radius) || corner_radius < 0.0 || corner_radius >= std::min(x, y))
        return Result::failure(invalid("Railing corner radius must be zero or smaller than half both profile dimensions."));
    if (corner_radius == 0.0) return Result::success({{-x, -y}, {x, -y}, {x, y}, {-x, y}});

    constexpr std::array<core::Vec2d, 5U> quarter{{
        {0.0, -1.0}, {0.3826834323650898, -0.9238795325112867}, {0.7071067811865476, -0.7071067811865476},
        {0.9238795325112867, -0.3826834323650898}, {1.0, 0.0}}};
    const double cx = x - corner_radius;
    const double cy = y - corner_radius;
    const std::array<core::Vec2d, 4U> centers{{{cx, -cy}, {cx, cy}, {-cx, cy}, {-cx, -cy}}};
    auto arc = quarter;
    std::vector<core::Vec2d> profile;
    profile.reserve(arc.size() * centers.size());
    for (const auto center : centers) {
        for (auto direction : arc) profile.push_back(center + direction * corner_radius);
        for (auto& direction : arc) direction = {-direction.y, direction.x};
    }
    return Result::success(std::move(profile));
}

core::Result<std::vector<RailingMemberSource>> build_railing_sources(
    const CurvePath& base, const RailingParameters& parameters) {
    using Result = core::Result<std::vector<RailingMemberSource>>;
    if (!valid_identity(parameters.source_identity) ||
        parameters.source_identity.size() > SweepSource::kMaxIdentityBytes - std::string_view(".post-65.path").size()) {
        return Result::failure(invalid("Choose a valid railing identity with room for member names."));
    }
    const auto positive = [](double value) { return std::isfinite(value) && value > 0.0; };
    if (!positive(parameters.top_height) || !positive(parameters.bottom_height) ||
        !positive(parameters.rail_width) || !positive(parameters.rail_depth) ||
        !positive(parameters.post_width) || !positive(parameters.max_post_spacing) ||
        parameters.bottom_height < parameters.rail_depth * 0.5 ||
        parameters.top_height - parameters.bottom_height <= parameters.rail_depth) {
        return Result::failure(invalid("Railing dimensions must be finite with ground clearance and separated rails."));
    }
    if (parameters.rail_samples_per_segment == 0U ||
        parameters.rail_samples_per_segment > CurvePath::kMaxSamplesPerSegment) {
        return Result::failure(invalid("Rail samples per segment are outside the curve sampling bounds."));
    }
    const auto rails = build_railing_member_profile(parameters.rail_width, parameters.rail_depth,
        parameters.rail_corner_radius);
    if (!rails) return Result::failure(rails.error().with_context("rail profile"));
    const auto posts = build_railing_member_profile(parameters.post_width, parameters.post_width,
        parameters.post_corner_radius);
    if (!posts) return Result::failure(posts.error().with_context("post profile"));
    const auto stations = parameters.continuous_post_spacing
        ? base.sample_continuous_arc_length(parameters.max_post_spacing, RailingParameters::kMaxPosts + 1U)
        : base.sample_arc_length(parameters.max_post_spacing);
    if (!stations) return Result::failure(stations.error().with_context("railing base curve"));
    if (base.segments.empty() ||
        parameters.rail_samples_per_segment > (SweepSource::kMaxStations - 1U) / base.segments.size()) {
        return Result::failure(validation("Reduce rail samples per segment to fit the base curve's station budget."));
    }
    const auto& sampled = stations.value();
    const bool closed = sampled.size() > 2U && same_position(sampled.front().position, sampled.back().position);
    const std::span<const CurveSample> samples(sampled.data(), sampled.size() - (closed ? 1U : 0U));
    if (samples.size() < 2U || samples.size() > RailingParameters::kMaxPosts) {
        return Result::failure(validation("Railing needs two to 65 post stations at the declared spacing."));
    }
    for (std::size_t index = 0U; index < samples.size(); ++index) {
        const auto& current = samples[index];
        if (std::hypot(current.tangent.x, current.tangent.z) <= kFrameEpsilon) {
            return Result::failure(validation("Railing base cannot run vertically at a post station."));
        }
        for (std::size_t prior = 0U; prior < index; ++prior) {
            const auto separation = current.position - samples[prior].position;
            if (std::abs(separation.x) < parameters.post_width &&
                std::abs(separation.z) < parameters.post_width &&
                std::abs(separation.y) < parameters.top_height) {
                return Result::failure(validation("The base curve places overlapping post footprints."));
            }
        }
    }

    std::vector<RailingMemberSource> members;
    members.reserve(samples.size() + 2U);
    const auto add_member = [&](std::vector<CubicBezierSegment> segments,
        const std::vector<core::Vec2d>& profile, core::Vec3d up, std::uint32_t subdivisions,
        SweepCapPolicy caps) -> core::Result<void> {
        RailingMemberSource member;
        member.sweep.source_identity = railing_member_identity(parameters.source_identity, members.size());
        member.sweep.source_revision = core::Revision{1U};
        member.centerline.source_identity = member.sweep.source_identity + ".path";
        member.centerline.source_revision = core::Revision{1U};
        member.centerline.segments = std::move(segments);
        member.sweep.centerline_identity = member.centerline.source_identity;
        member.sweep.centerline_revision = member.centerline.source_revision;
        member.sweep.samples_per_segment = subdivisions;
        member.sweep.reference_up = up;
        member.sweep.cap_policy = caps;
        member.sweep.profile = profile;
        if (auto valid = member.centerline.validate(); !valid) return valid;
        if (auto valid = member.sweep.validate(); !valid) return valid;
        members.push_back(std::move(member));
        return core::Result<void>::success();
    };
    for (auto role : {std::string_view("top"), std::string_view("bottom")}) {
        const core::Vec3d offset{0.0, role == "top" ? parameters.top_height : parameters.bottom_height, 0.0};
        auto segments = base.segments;
        for (auto& segment : segments) {
            segment.p0 = segment.p0 + offset;
            segment.p1 = segment.p1 + offset;
            segment.p2 = segment.p2 + offset;
            segment.p3 = segment.p3 + offset;
        }
        if (auto built = add_member(std::move(segments), rails.value(),
                {0.0, 1.0, 0.0}, parameters.rail_samples_per_segment,
                closed ? SweepCapPolicy::loop : SweepCapPolicy::both); !built) {
            return Result::failure(built.error());
        }
    }
    const core::Vec3d height{0.0, parameters.top_height, 0.0};
    for (std::size_t index = 0U; index < samples.size(); ++index) {
        const auto origin = samples[index].position;
        if (auto built = add_member({{origin, origin + height * (1.0 / 3.0), origin + height * (2.0 / 3.0), origin + height}},
                posts.value(), {0.0, 0.0, 1.0}, 1U, SweepCapPolicy::both); !built) {
            return Result::failure(built.error());
        }
    }
    return Result::success(std::move(members));
}

core::Result<SweptMeshProduct> build_sweep_mesh(
    const SweepSource& source,
    const CurvePath& centerline,
    std::optional<attributes::UvSetId> uv_set) {
    if (auto result = source.validate(); !result) {
        return core::Result<SweptMeshProduct>::failure(result.error());
    }
    if (auto result = centerline.validate(); !result) {
        return core::Result<SweptMeshProduct>::failure(
            result.error().with_context("sweep centerline"));
    }
    if (source.centerline_identity != centerline.source_identity ||
        source.centerline_revision != centerline.source_revision) {
        return core::Result<SweptMeshProduct>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "sweep source does not match the exact centerline identity and revision"));
    }
    if (uv_set && *uv_set == 0U) {
        return core::Result<SweptMeshProduct>::failure(invalid("sweep UV identity must be nonzero"));
    }
    const std::size_t segment_count = centerline.segments.size();
    if (source.samples_per_segment > (SweepSource::kMaxStations - 1U) / segment_count) {
        return core::Result<SweptMeshProduct>::failure(validation(
            "sweep sampling request exceeds the station budget"));
    }
    const std::size_t station_budget =
        segment_count * static_cast<std::size_t>(source.samples_per_segment) + 1U;
    const bool hollow = source.inner_profile_scale > 0.0;
    const bool closed = source.cap_policy == SweepCapPolicy::loop;
    const std::size_t shell_count = hollow ? 2U : 1U;
    const std::size_t generated_vertices = station_budget * source.profile.size() * shell_count;
    const std::size_t cap_ends = source.cap_policy == SweepCapPolicy::both ? 2U :
        ((source.cap_policy == SweepCapPolicy::start ||
          source.cap_policy == SweepCapPolicy::end) ? 1U : 0U);
    const std::size_t cap_faces = cap_ends * (hollow ? source.profile.size() : 1U);
    const std::size_t generated_faces =
        (station_budget - 1U) * source.profile.size() * shell_count + cap_faces;
    if (generated_vertices > SweepSource::kMaxGeneratedElements ||
        generated_faces > SweepSource::kMaxGeneratedElements) {
        return core::Result<SweptMeshProduct>::failure(validation(
            "sweep output exceeds the generated element budget"));
    }

    auto sampled = centerline.sample_uniform(source.samples_per_segment);
    if (!sampled) {
        return core::Result<SweptMeshProduct>::failure(
            sampled.error().with_context("sweep centerline sampling"));
    }
    std::vector<CurveSample> stations;
    stations.reserve(station_budget);
    for (const auto& sample : sampled.value()) {
        if (!stations.empty() && same_position(sample.position, stations.back().position)) {
            if (core::dot(stations.back().tangent, sample.tangent) <
                kJointTangentDotMinimum) {
                return core::Result<SweptMeshProduct>::failure(validation(
                    "sweep centerline contains a tangent-discontinuous segment joint"));
            }
            stations.back().tangent =
                (stations.back().tangent + sample.tangent).normalized();
            continue;
        }
        if (!stations.empty() &&
            (sample.position - stations.back().position).length() <= kFrameEpsilon) {
            return core::Result<SweptMeshProduct>::failure(validation(
                "sweep centerline contains consecutive coincident stations"));
        }
        stations.push_back(sample);
    }
    if (stations.size() < 2U || stations.size() > SweepSource::kMaxStations) {
        return core::Result<SweptMeshProduct>::failure(validation(
            "sweep station count is outside its supported bound"));
    }
    if (closed && (stations.size() < 4U || !same_position(stations.front().position, stations.back().position) ||
        core::dot(stations.front().tangent, stations.back().tangent) < kJointTangentDotMinimum)) {
        return core::Result<SweptMeshProduct>::failure(validation(
            "closed sweep requires an exact endpoint and a continuous seam tangent"));
    }
    if (closed) {
        const auto tangent = (stations.front().tangent + stations.back().tangent).normalized();
        stations.front().tangent = tangent;
        stations.back().tangent = tangent;
    }
    const std::size_t ring_count = stations.size() - (closed ? 1U : 0U);
    const std::size_t station_vertices = ring_count * source.profile.size() * shell_count;
    const std::size_t station_faces =
        (stations.size() - 1U) * source.profile.size() * shell_count + cap_faces;
    if (station_vertices > SweepSource::kMaxGeneratedElements ||
        station_faces > SweepSource::kMaxGeneratedElements) {
        return core::Result<SweptMeshProduct>::failure(validation(
            "sweep output exceeds the generated element budget"));
    }

    std::vector<Frame> frames;
    frames.reserve(stations.size());
    auto first_frame = initial_frame(stations.front().tangent.normalized(), source.reference_up);
    if (!first_frame) {
        return core::Result<SweptMeshProduct>::failure(first_frame.error());
    }
    frames.push_back(first_frame.value());
    for (std::size_t index = 1U; index < stations.size(); ++index) {
        const auto tangent = stations[index].tangent.normalized();
        if (!tangent.finite()) {
            return core::Result<SweptMeshProduct>::failure(validation(
                "sweep centerline contains a degenerate tangent"));
        }
        auto transported = transport_frame(frames.back(), tangent);
        if (!transported) {
            return core::Result<SweptMeshProduct>::failure(transported.error());
        }
        frames.push_back(transported.value());
    }

    std::vector<double> along;
    if (uv_set || closed) {
        along.resize(stations.size());
        for (std::size_t index = 1U; index < stations.size(); ++index)
            along[index] = along[index - 1U] + (stations[index].position - stations[index - 1U].position).length();
        const double total = along.back();
        if (!std::isfinite(total) || total <= 0.0)
            return core::Result<SweptMeshProduct>::failure(validation("sweep path length is not representable"));
        for (double& distance : along) distance /= total;
    }
    if (closed) {
        // Close the transported frame by distributing its residual twist
        // over the loop's measured station lengths.
        const auto& first = frames.front();
        const auto& last = frames.back();
        const double twist = std::atan2(core::dot(first.tangent, core::cross(last.normal, first.normal)),
                                        core::dot(last.normal, first.normal));
        for (std::size_t index = 1U; index < ring_count; ++index) {
            auto& frame = frames[index];
            const double angle = twist * along[index];
            frame.normal = rotate_about_axis(frame.normal, frame.tangent, std::sin(angle), std::cos(angle));
            frame.binormal = core::cross(frame.tangent, frame.normal).normalized();
        }
    }

    EditableMesh mesh;
    std::vector<std::vector<VertexId>> rings;
    rings.reserve(ring_count);
    std::vector<std::vector<VertexId>> inner_rings;
    if (hollow) inner_rings.reserve(ring_count);
    for (std::size_t station_index = 0U; station_index < ring_count; ++station_index) {
        const double t = static_cast<double>(station_index) /
            static_cast<double>(stations.size() - 1U);
        const double scale = source.start_scale + (source.end_scale - source.start_scale) * t;
        std::vector<VertexId> ring;
        ring.reserve(source.profile.size());
        for (const auto point : source.profile) {
            const auto position = stations[station_index].position +
                (frames[station_index].binormal * point.x +
                 frames[station_index].normal * point.y) * scale;
            auto added = mesh.add_vertex(position);
            if (!added) {
                return core::Result<SweptMeshProduct>::failure(
                    added.error().with_context("sweep vertex generation"));
            }
            ring.push_back(added.value());
        }
        rings.push_back(std::move(ring));
        if (hollow) {
            std::vector<VertexId> inner_ring;
            inner_ring.reserve(source.profile.size());
            for (const auto point : source.profile) {
                const auto position = stations[station_index].position +
                    (frames[station_index].binormal * point.x +
                     frames[station_index].normal * point.y) * (scale * source.inner_profile_scale);
                auto added = mesh.add_vertex(position);
                if (!added) return core::Result<SweptMeshProduct>::failure(
                    added.error().with_context("sweep inner vertex generation"));
                inner_ring.push_back(added.value());
            }
            inner_rings.push_back(std::move(inner_ring));
        }
    }

    std::vector<double> around;
    std::vector<attributes::AttributeValue> corner_uvs;
    core::Vec2d cap_center{};
    double cap_extent = 1.0;
    if (uv_set) {
        around.resize(source.profile.size() + 1U);
        auto low = source.profile.front();
        auto high = low;
        for (std::size_t index = 0U; index < source.profile.size(); ++index) {
            const auto point = source.profile[index];
            const auto next = source.profile[(index + 1U) % source.profile.size()];
            around[index + 1U] = around[index] + std::hypot(next.x - point.x, next.y - point.y);
            low = {std::min(low.x, point.x), std::min(low.y, point.y)};
            high = {std::max(high.x, point.x), std::max(high.y, point.y)};
        }
        const double perimeter = around.back();
        if (!std::isfinite(perimeter) || perimeter <= 0.0) {
            return core::Result<SweptMeshProduct>::failure(validation("sweep UV distances are not representable"));
        }
        for (double& value : around) value /= perimeter;
        cap_center = {(low.x + high.x) * 0.5, (low.y + high.y) * 0.5};
        cap_extent = std::max(high.x - low.x, high.y - low.y);
        corner_uvs.reserve(station_faces * 4U + source.profile.size() * cap_ends);
    }
    // Each chart has padding at the tile border and between neighboring
    // charts. Corner data gives the wrap seam distinct 0/1 coordinates.
    enum class Chart { outer, inner, start, end };
    const auto push_uv = [&](Chart chart, core::Vec2d uv) {
        constexpr double padding = 0.01;
        constexpr double side = 0.5 - 2.0 * padding;
        const auto index = static_cast<unsigned>(chart);
        corner_uvs.emplace_back(core::Vec2d{(index % 2U) * 0.5 + padding + side * uv.x,
                                          (index / 2U) * 0.5 + padding + side * uv.y});
    };
    const auto push_cap_uv = [&](Chart chart, std::size_t index, double profile_scale) {
        const auto point = source.profile[index];
        const double x = (point.x * profile_scale - cap_center.x) / cap_extent;
        const double y = (point.y * profile_scale - cap_center.y) / cap_extent;
        push_uv(chart, {0.5 + (chart == Chart::end ? -x : x), 0.5 + y});
    };

    for (std::size_t station_index = 0U; station_index + 1U < stations.size(); ++station_index) {
        const std::size_t following_ring = (station_index + 1U) % ring_count;
        for (std::size_t profile_index = 0U; profile_index < source.profile.size();
             ++profile_index) {
            const std::size_t next = (profile_index + 1U) % source.profile.size();
            auto added = mesh.add_face({
                rings[station_index][profile_index],
                rings[following_ring][profile_index],
                rings[following_ring][next],
                rings[station_index][next],
            });
            if (!added) {
                return core::Result<SweptMeshProduct>::failure(
                    added.error().with_context("sweep side-face generation"));
            }
            if (uv_set) {
                const double u0 = along[station_index], u1 = along[station_index + 1U];
                const double v0 = around[profile_index], v1 = around[profile_index + 1U];
                push_uv(Chart::outer, {u0, v0});
                push_uv(Chart::outer, {u1, v0});
                push_uv(Chart::outer, {u1, v1});
                push_uv(Chart::outer, {u0, v1});
            }
            if (hollow) {
                auto inner = mesh.add_face({
                    inner_rings[station_index][profile_index],
                    inner_rings[station_index][next],
                    inner_rings[following_ring][next],
                    inner_rings[following_ring][profile_index]});
                if (!inner) return core::Result<SweptMeshProduct>::failure(
                    inner.error().with_context("sweep inner side-face generation"));
                if (uv_set) {
                    const double u0 = along[station_index], u1 = along[station_index + 1U];
                    const double v0 = 1.0 - around[profile_index], v1 = 1.0 - around[profile_index + 1U];
                    push_uv(Chart::inner, {u0, v0});
                    push_uv(Chart::inner, {u0, v1});
                    push_uv(Chart::inner, {u1, v1});
                    push_uv(Chart::inner, {u1, v0});
                }
            }
        }
    }

    const bool cap_start = source.cap_policy == SweepCapPolicy::both ||
        source.cap_policy == SweepCapPolicy::start;
    const bool cap_end = source.cap_policy == SweepCapPolicy::both ||
        source.cap_policy == SweepCapPolicy::end;
    if (hollow) {
        for (std::size_t index = 0U; index < source.profile.size(); ++index) {
            const auto next = (index + 1U) % source.profile.size();
            if (cap_start) {
                auto rim = mesh.add_face({rings.front()[index], rings.front()[next],
                    inner_rings.front()[next], inner_rings.front()[index]});
                if (!rim) return core::Result<SweptMeshProduct>::failure(
                    rim.error().with_context("sweep start rim generation"));
                if (uv_set) {
                    push_cap_uv(Chart::start, index, 1.0);
                    push_cap_uv(Chart::start, next, 1.0);
                    push_cap_uv(Chart::start, next, source.inner_profile_scale);
                    push_cap_uv(Chart::start, index, source.inner_profile_scale);
                }
            }
            if (cap_end) {
                auto rim = mesh.add_face({rings.back()[index], inner_rings.back()[index],
                    inner_rings.back()[next], rings.back()[next]});
                if (!rim) return core::Result<SweptMeshProduct>::failure(
                    rim.error().with_context("sweep end rim generation"));
                if (uv_set) {
                    push_cap_uv(Chart::end, index, 1.0);
                    push_cap_uv(Chart::end, index, source.inner_profile_scale);
                    push_cap_uv(Chart::end, next, source.inner_profile_scale);
                    push_cap_uv(Chart::end, next, 1.0);
                }
            }
        }
    } else if (cap_start) {
        auto added = mesh.add_face(rings.front());
        if (!added) {
            return core::Result<SweptMeshProduct>::failure(
                added.error().with_context("sweep start cap generation"));
        }
        if (uv_set) {
            for (std::size_t index = 0U; index < source.profile.size(); ++index) push_cap_uv(Chart::start, index, 1.0);
        }
    }
    if (cap_end && !hollow) {
        auto end_cap = rings.back();
        std::reverse(end_cap.begin(), end_cap.end());
        auto added = mesh.add_face(std::move(end_cap));
        if (!added) {
            return core::Result<SweptMeshProduct>::failure(
                added.error().with_context("sweep end cap generation"));
        }
        if (uv_set) {
            for (std::size_t index = source.profile.size(); index > 0U; --index) push_cap_uv(Chart::end, index - 1U, 1.0);
        }
    }
    if (uv_set) {
        auto payload = mesh.attributes();
        constexpr auto corner = attributes::AttributeDomain::corner;
        if (auto count = payload.set_domain_count(corner, corner_uvs.size()); !count) {
            return core::Result<SweptMeshProduct>::failure(count.error());
        }
        if (auto added = payload.add_layer({{"cartographer.sweep_uv", corner, attributes::AttributeType::vec2},
                std::move(corner_uvs)}); !added) {
            return core::Result<SweptMeshProduct>::failure(added.error());
        }
        attributes::UvSetTable sets;
        if (auto added = sets.add({*uv_set, "Sweep UV", "cartographer.sweep_uv", true, true}); !added) {
            return core::Result<SweptMeshProduct>::failure(added.error());
        }
        if (auto applied = mesh.set_attribute_payload(std::move(payload), std::move(sets)); !applied) {
            return core::Result<SweptMeshProduct>::failure(applied.error());
        }
    }
    if (auto result = mesh.validate(); !result) {
        return core::Result<SweptMeshProduct>::failure(
            result.error().with_context("generated sweep mesh"));
    }
    if (closed) {
        const auto topology = mesh.topology();
        if (!topology) return core::Result<SweptMeshProduct>::failure(topology.error());
        if (!topology.value().boundary_half_edges().empty())
            return core::Result<SweptMeshProduct>::failure(validation("closed sweep has an unresolved boundary"));
    }
    return core::Result<SweptMeshProduct>::success(SweptMeshProduct{
        std::move(mesh), source.source_identity, source.source_revision,
        centerline.source_identity, centerline.source_revision,
        source.owner_object_id, std::nullopt, {}, {}});
}

} // namespace carto::geometry
