#include <carto/procedural/inspection.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <set>
#include <system_error>
#include <utility>

namespace carto::procedural {
namespace {

constexpr std::string_view kRequirementsHeader = "carto.dimensional-requirements.v1";
constexpr std::string_view kReportHeader = "carto.dimensional-inspection-report.v1";

constexpr std::array<std::string_view, 13> kMeasureNames = {
    "extent_x",  "extent_y",  "extent_z",     "minimum_x",       "minimum_y",
    "minimum_z", "maximum_x", "maximum_y",    "maximum_z",       "surface_area",
    "enclosed_volume",        "vertex_count", "triangle_count",
};

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

std::string format_number(double value) {
    char buffer[64];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (error != std::errc{}) return {};
    std::string text(buffer, end);
    return text == "-0" ? std::string("0") : text;
}

std::string format_bound(const std::optional<double>& bound) {
    return bound ? format_number(*bound) : std::string("-");
}

bool parse_number(std::string_view text, double& value) {
    if (text.empty()) return false;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size() && std::isfinite(value);
}

bool parse_bound(std::string_view text, std::optional<double>& bound) {
    if (text == "-") {
        bound.reset();
        return true;
    }
    double value = 0.0;
    if (!parse_number(text, value)) return false;
    bound = value;
    return true;
}

bool parse_revision(std::string_view text, std::uint32_t& value) {
    if (text.empty() || (text.size() > 1U && text.front() == '0')) return false;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}

std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> parts;
    std::size_t start = 0U;
    while (start <= text.size()) {
        const auto found = text.find(separator, start);
        const auto end = found == std::string_view::npos ? text.size() : found;
        parts.push_back(text.substr(start, end - start));
        if (found == std::string_view::npos) break;
        start = found + 1U;
    }
    return parts;
}

assets::Sha256Digest digest_text(const std::string& text) {
    return assets::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

// Figures taken from the mesh by inspection itself, with rounding bounds.
struct InspectedFigures {
    MeshMeasurement measurement;
    double area_bound = 0.0;
    double volume_bound = 0.0;
};

core::Result<InspectedFigures> inspect_figures(
    const GeneratedMesh& mesh,
    const GenerationLimits& limits) {
    auto measured = measure_mesh(mesh, limits);
    if (!measured) return core::Result<InspectedFigures>::failure(measured.error());
    InspectedFigures figures;
    figures.measurement = measured.value();

    // Conservative bounds on accumulated rounding: each triangle's term is
    // bounded by a magnitude built from its edge and position lengths, and
    // the sum of n terms carries at most (n + 16) machine epsilons of that
    // total magnitude.
    double area_magnitude = 0.0;
    double volume_magnitude = 0.0;
    for (const auto& t : mesh.triangles) {
        const auto& a = mesh.positions[t[0]];
        const auto& b = mesh.positions[t[1]];
        const auto& c = mesh.positions[t[2]];
        const double ab = (b - a).length();
        const double ac = (c - a).length();
        const double reach = a.length() + b.length() + c.length();
        area_magnitude += 0.5 * ab * ac + 0.5 * reach * (ab + ac);
        volume_magnitude += a.length() * b.length() * c.length() / 6.0;
    }
    const double epsilon = std::numeric_limits<double>::epsilon();
    const double terms = static_cast<double>(mesh.triangles.size()) + 16.0;
    figures.area_bound = terms * epsilon * area_magnitude;
    figures.volume_bound = terms * epsilon * volume_magnitude;
    return core::Result<InspectedFigures>::success(figures);
}

CharacteristicResult inspect_one(
    const DimensionalCharacteristic& characteristic,
    const InspectedFigures& figures) {
    const auto& m = figures.measurement;
    const double epsilon = std::numeric_limits<double>::epsilon();
    CharacteristicResult result;
    result.id = characteristic.id;
    result.measure = characteristic.measure;
    result.lower = characteristic.lower;
    result.upper = characteristic.upper;

    double value = 0.0;
    double bound = 0.0;
    switch (characteristic.measure) {
    case InspectionMeasure::extent_x:
        value = m.maximum.x - m.minimum.x;
        bound = epsilon * std::fabs(value);
        break;
    case InspectionMeasure::extent_y:
        value = m.maximum.y - m.minimum.y;
        bound = epsilon * std::fabs(value);
        break;
    case InspectionMeasure::extent_z:
        value = m.maximum.z - m.minimum.z;
        bound = epsilon * std::fabs(value);
        break;
    case InspectionMeasure::minimum_x: value = m.minimum.x; break;
    case InspectionMeasure::minimum_y: value = m.minimum.y; break;
    case InspectionMeasure::minimum_z: value = m.minimum.z; break;
    case InspectionMeasure::maximum_x: value = m.maximum.x; break;
    case InspectionMeasure::maximum_y: value = m.maximum.y; break;
    case InspectionMeasure::maximum_z: value = m.maximum.z; break;
    case InspectionMeasure::surface_area:
        value = m.surface_area;
        bound = figures.area_bound;
        break;
    case InspectionMeasure::enclosed_volume:
        if (!m.closed) {
            result.status = CharacteristicStatus::not_measurable;
            return result;
        }
        value = m.enclosed_volume;
        bound = figures.volume_bound;
        break;
    case InspectionMeasure::vertex_count: value = static_cast<double>(m.vertices); break;
    case InspectionMeasure::triangle_count: value = static_cast<double>(m.triangles); break;
    }

    result.value = value;
    result.rounding_bound = bound;
    const double low = value - bound;
    const double high = value + bound;
    const bool below = characteristic.lower && high < *characteristic.lower;
    const bool above = characteristic.upper && low > *characteristic.upper;
    const bool inside = (!characteristic.lower || low >= *characteristic.lower) &&
                        (!characteristic.upper || high <= *characteristic.upper);
    if (below || above) {
        result.status = CharacteristicStatus::out_of_tolerance;
    } else if (inside) {
        result.status = CharacteristicStatus::conforming;
    } else {
        result.status = CharacteristicStatus::indeterminate;
    }
    return result;
}

InspectionSummary summarize(const std::vector<CharacteristicResult>& results) {
    bool missing = false;
    bool unsure = false;
    for (const auto& result : results) {
        if (result.status == CharacteristicStatus::out_of_tolerance) {
            return InspectionSummary::out_of_tolerance;
        }
        missing = missing || result.status == CharacteristicStatus::not_measurable;
        unsure = unsure || result.status == CharacteristicStatus::indeterminate;
    }
    if (missing) return InspectionSummary::incomplete;
    if (unsure) return InspectionSummary::indeterminate;
    return InspectionSummary::conforming;
}

} // namespace

std::string_view inspection_measure_name(InspectionMeasure measure) noexcept {
    const auto index = static_cast<std::size_t>(measure);
    return index < kMeasureNames.size() ? kMeasureNames[index] : std::string_view{};
}

std::optional<InspectionMeasure> parse_inspection_measure(std::string_view name) noexcept {
    for (std::size_t index = 0U; index < kMeasureNames.size(); ++index) {
        if (kMeasureNames[index] == name) return static_cast<InspectionMeasure>(index);
    }
    return std::nullopt;
}

std::string_view characteristic_status_name(CharacteristicStatus status) noexcept {
    switch (status) {
    case CharacteristicStatus::conforming: return "conforming";
    case CharacteristicStatus::indeterminate: return "indeterminate";
    case CharacteristicStatus::out_of_tolerance: return "out_of_tolerance";
    case CharacteristicStatus::not_measurable: return "not_measurable";
    }
    return {};
}

std::string_view inspection_summary_name(InspectionSummary summary) noexcept {
    switch (summary) {
    case InspectionSummary::conforming: return "conforming";
    case InspectionSummary::indeterminate: return "indeterminate";
    case InspectionSummary::incomplete: return "incomplete";
    case InspectionSummary::out_of_tolerance: return "out_of_tolerance";
    }
    return {};
}

core::Result<void> InspectionRequirements::validate() const {
    using R = core::Result<void>;
    if (!is_recipe_token(document_id)) {
        return R::failure(invalid("inspection document id must be a recipe token"));
    }
    if (revision == 0U) return R::failure(invalid("inspection revision must be positive"));
    if (characteristics.empty()) {
        return R::failure(invalid("inspection requirements list no characteristics"));
    }
    if (characteristics.size() > kMaxCharacteristics) {
        return R::failure(invalid("inspection requirements list too many characteristics"));
    }
    std::set<std::string_view> seen;
    for (const auto& characteristic : characteristics) {
        if (!is_recipe_token(characteristic.id)) {
            return R::failure(invalid("characteristic id must be a recipe token")
                                  .with_context(characteristic.id));
        }
        if (!seen.insert(characteristic.id).second) {
            return R::failure(invalid("characteristic id is repeated").with_context(characteristic.id));
        }
        if (inspection_measure_name(characteristic.measure).empty()) {
            return R::failure(invalid("characteristic measure is unknown").with_context(characteristic.id));
        }
        if (!characteristic.lower && !characteristic.upper) {
            return R::failure(invalid("characteristic needs a lower or an upper limit")
                                  .with_context(characteristic.id));
        }
        if ((characteristic.lower && !std::isfinite(*characteristic.lower)) ||
            (characteristic.upper && !std::isfinite(*characteristic.upper))) {
            return R::failure(invalid("characteristic limits must be finite")
                                  .with_context(characteristic.id));
        }
        if (characteristic.lower && characteristic.upper &&
            *characteristic.lower > *characteristic.upper) {
            return R::failure(invalid("characteristic lower limit is above its upper limit")
                                  .with_context(characteristic.id));
        }
    }
    return R::success();
}

core::Result<std::string> InspectionRequirements::serialize() const {
    if (auto result = validate(); !result) return core::Result<std::string>::failure(result.error());
    std::string text(kRequirementsHeader);
    text += "\ndocument " + document_id;
    text += "\nrevision " + std::to_string(revision);
    for (const auto& characteristic : characteristics) {
        text += "\ncharacteristic " + characteristic.id + ' ';
        text += inspection_measure_name(characteristic.measure);
        text += ' ' + format_bound(characteristic.lower) + ' ' + format_bound(characteristic.upper);
    }
    text += "\nend\n";
    return core::Result<std::string>::success(std::move(text));
}

core::Result<InspectionRequirements> InspectionRequirements::deserialize(std::string_view text) {
    using R = core::Result<InspectionRequirements>;
    if (text.size() > kMaxSerializedBytes) return R::failure(invalid("requirements text is too long"));
    if (text.empty() || text.back() != '\n') {
        return R::failure(invalid("requirements text must end with a newline"));
    }
    auto lines = split(text.substr(0U, text.size() - 1U), '\n');
    if (lines.size() < 5U || lines.front() != kRequirementsHeader || lines.back() != "end") {
        return R::failure(invalid("text is not a carto.dimensional-requirements.v1 document"));
    }
    InspectionRequirements requirements;
    const auto document = split(lines[1], ' ');
    const auto revision = split(lines[2], ' ');
    if (document.size() != 2U || document[0] != "document" || revision.size() != 2U ||
        revision[0] != "revision" || !parse_revision(revision[1], requirements.revision)) {
        return R::failure(invalid("requirements header lines are malformed"));
    }
    requirements.document_id = std::string(document[1]);
    for (std::size_t index = 3U; index + 1U < lines.size(); ++index) {
        const auto words = split(lines[index], ' ');
        DimensionalCharacteristic characteristic;
        std::optional<InspectionMeasure> measure;
        if (words.size() != 5U || words[0] != "characteristic" ||
            !(measure = parse_inspection_measure(words[2])) ||
            !parse_bound(words[3], characteristic.lower) ||
            !parse_bound(words[4], characteristic.upper)) {
            return R::failure(invalid("requirements characteristic line is malformed")
                                  .with_context("line " + std::to_string(index + 1U)));
        }
        characteristic.id = std::string(words[1]);
        characteristic.measure = *measure;
        requirements.characteristics.push_back(std::move(characteristic));
    }
    if (auto result = requirements.validate(); !result) return R::failure(result.error());
    return R::success(std::move(requirements));
}

core::Result<assets::Sha256Digest> InspectionRequirements::digest() const {
    auto text = serialize();
    if (!text) return core::Result<assets::Sha256Digest>::failure(text.error());
    return core::Result<assets::Sha256Digest>::success(digest_text(text.value()));
}

std::string InspectionReport::serialize() const {
    std::string text(kReportHeader);
    text += "\ndocument " + document_id;
    text += "\nrevision " + std::to_string(revision);
    text += "\nrequirements " + requirements_digest.hex();
    text += "\ngeometry " + geometry_digest.hex();
    for (const auto& result : results) {
        text += "\nresult " + result.id + ' ';
        text += inspection_measure_name(result.measure);
        text += ' ' + format_bound(result.value) + ' ' + format_number(result.rounding_bound);
        text += ' ' + format_bound(result.lower) + ' ' + format_bound(result.upper) + ' ';
        text += characteristic_status_name(result.status);
    }
    text += "\nsummary ";
    text += inspection_summary_name(summary);
    text += "\ndisposition pending_review\nend\n";
    return text;
}

assets::Sha256Digest InspectionReport::digest() const {
    return digest_text(serialize());
}

core::Result<InspectionReport> inspect_mesh(
    const InspectionRequirements& requirements,
    const GeneratedMesh& mesh,
    const assets::Sha256Digest& geometry_digest,
    const GenerationLimits& limits) {
    using R = core::Result<InspectionReport>;
    auto requirements_digest = requirements.digest();
    if (!requirements_digest) return R::failure(requirements_digest.error());
    auto figures = inspect_figures(mesh, limits);
    if (!figures) return R::failure(figures.error());

    InspectionReport report;
    report.document_id = requirements.document_id;
    report.revision = requirements.revision;
    report.requirements_digest = requirements_digest.value();
    report.geometry_digest = geometry_digest;
    report.results.reserve(requirements.characteristics.size());
    for (const auto& characteristic : requirements.characteristics) {
        report.results.push_back(inspect_one(characteristic, figures.value()));
    }
    report.summary = summarize(report.results);
    return R::success(std::move(report));
}

core::Result<InspectionReport> inspect_generated_asset(
    const InspectionRequirements& requirements,
    const GeneratedAsset& asset,
    const GenerationLimits& limits) {
    if (asset.receipt.output_digest !=
        generated_mesh_digest(asset.receipt.recipe_digest, asset.mesh)) {
        return core::Result<InspectionReport>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed, "generated asset mesh does not match its receipt"));
    }
    return inspect_mesh(requirements, asset.mesh, asset.receipt.output_digest, limits);
}

core::Result<void> verify_inspection_report(
    std::string_view report_text,
    const InspectionRequirements& requirements,
    const GeneratedMesh& mesh,
    const assets::Sha256Digest& geometry_digest,
    const GenerationLimits& limits) {
    auto report = inspect_mesh(requirements, mesh, geometry_digest, limits);
    if (!report) return core::Result<void>::failure(report.error());
    if (report.value().serialize() != report_text) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "inspection report does not match its requirements and geometry"));
    }
    return core::Result<void>::success();
}

} // namespace carto::procedural
