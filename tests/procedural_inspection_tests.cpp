#include <carto/procedural/inspection.hpp>

#include <carto/core/diagnostic.hpp>

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>

namespace {

using namespace carto;
using namespace carto::procedural;
using core::ErrorCode;
using core::Vec3d;

template <typename Condition>
void require(const Condition& condition, const char* message) {
    if (!static_cast<bool>(condition)) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

template <typename Result>
void require_code(const Result& result, ErrorCode code, const char* message) {
    if (result) {
        std::cerr << "FAIL (unexpected success): " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
    if (result.error().code != code) {
        std::cerr << "FAIL (" << core::error_code_name(result.error().code) << ": "
                  << result.error().message << "): " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

GeneratedMesh box(double w, double h, double d) {
    GeneratedMesh mesh;
    for (int index = 0; index < 8; ++index) {
        mesh.positions.push_back(Vec3d{(index & 1) ? w : 0.0, (index & 2) ? h : 0.0,
                                       (index & 4) ? d : 0.0});
    }
    const std::array<std::array<std::uint32_t, 4>, 6> quads{{
        {0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}}};
    for (const auto& q : quads) {
        mesh.triangles.push_back({q[0], q[1], q[2]});
        mesh.triangles.push_back({q[0], q[2], q[3]});
    }
    return mesh;
}

DimensionalCharacteristic band(std::string id, InspectionMeasure measure,
                               std::optional<double> lower, std::optional<double> upper) {
    DimensionalCharacteristic characteristic;
    characteristic.id = std::move(id);
    characteristic.measure = measure;
    characteristic.lower = lower;
    characteristic.upper = upper;
    return characteristic;
}

InspectionRequirements box_requirements() {
    InspectionRequirements requirements;
    requirements.document_id = "test.box-drawing";
    requirements.revision = 3U;
    requirements.characteristics = {
        band("width", InspectionMeasure::extent_x, 1.99, 2.01),
        band("height", InspectionMeasure::extent_y, 0.9, 1.1),
        band("floor", InspectionMeasure::minimum_y, -0.001, 0.001),
        band("area", InspectionMeasure::surface_area, 6.9, 7.1),
        band("volume", InspectionMeasure::enclosed_volume, 0.99, 1.01),
        band("budget", InspectionMeasure::triangle_count, std::nullopt, 100.0),
    };
    return requirements;
}

assets::Sha256Digest geometry(std::string_view label) {
    return assets::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(label.data()), label.size()));
}

const CharacteristicResult& find(const InspectionReport& report, std::string_view id) {
    for (const auto& result : report.results) {
        if (result.id == id) return result;
    }
    std::cerr << "FAIL: missing result " << id << '\n';
    std::exit(EXIT_FAILURE);
}

void test_requirements_text() {
    const auto requirements = box_requirements();
    const auto text = requirements.serialize();
    require(text, "requirements serialize");
    require(text.value().rfind("carto.dimensional-requirements.v1\ndocument test.box-drawing\n"
                               "revision 3\ncharacteristic width extent_x 1.99 2.01\n", 0) == 0U,
            "requirements text starts with header, document, revision and first characteristic");
    require(text.value().find("characteristic budget triangle_count - 100\nend\n") !=
                std::string::npos,
            "open lower bound is written as a dash");
    const auto back = InspectionRequirements::deserialize(text.value());
    require(back, "requirements text reads back");
    require(back.value().serialize().value() == text.value(), "requirements text round-trips");
    require(back.value().digest().value() == requirements.digest().value(),
            "requirements digest is stable");

    require_code(InspectionRequirements::deserialize("carto.asset-recipe.v1\nend\n"),
                 ErrorCode::invalid_argument, "another document type is refused");
    auto broken = text.value();
    broken.replace(broken.find("extent_x"), 8U, "extent_w");
    require_code(InspectionRequirements::deserialize(broken), ErrorCode::invalid_argument,
                 "unknown measure is refused");
}

void test_requirement_validation() {
    auto bad = box_requirements();
    bad.characteristics.push_back(band("width", InspectionMeasure::extent_z, 0.0, 1.0));
    require_code(bad.validate(), ErrorCode::invalid_argument, "repeated id is refused");
    bad = box_requirements();
    bad.characteristics[0].lower = 3.0;
    require_code(bad.validate(), ErrorCode::invalid_argument, "inverted band is refused");
    bad = box_requirements();
    bad.characteristics[0].lower.reset();
    bad.characteristics[0].upper.reset();
    require_code(bad.validate(), ErrorCode::invalid_argument, "unbounded characteristic is refused");
    bad = box_requirements();
    bad.characteristics[0].upper = std::nan("");
    require_code(bad.validate(), ErrorCode::invalid_argument, "NaN limit is refused");
    bad = box_requirements();
    bad.characteristics.clear();
    require_code(bad.validate(), ErrorCode::invalid_argument, "empty requirements are refused");
    bad = box_requirements();
    bad.document_id = "Box Drawing";
    require_code(bad.validate(), ErrorCode::invalid_argument, "non-token document id is refused");
}

void test_conforming_box() {
    const auto mesh = box(2.0, 1.0, 0.5);
    const auto report = inspect_mesh(box_requirements(), mesh, geometry("box"));
    require(report, "box is inspected");
    require(report.value().summary == InspectionSummary::conforming, "box conforms");
    require(report.value().results.size() == 6U, "one result per characteristic");
    require(report.value().results[0].id == "width", "results keep requirements order");
    const auto& volume = find(report.value(), "volume");
    require(volume.value && std::fabs(*volume.value - 1.0) < 1e-12, "volume is measured");
    require(volume.rounding_bound > 0.0 && volume.rounding_bound < 1e-12,
            "volume carries a small positive rounding bound");
    require(find(report.value(), "floor").rounding_bound == 0.0, "minimum is exact");
    require(*find(report.value(), "budget").value == 12.0, "triangle count is measured");
    const auto text = report.value().serialize();
    require(text.find("\nsummary conforming\ndisposition pending_review\nend\n") != std::string::npos,
            "report ends with summary and pending review");
    require(text.find("\nresult floor minimum_y 0 0 -0.001 0.001 conforming\n") != std::string::npos,
            "result line carries value, bound, band and status");
}

void test_statuses_and_precedence() {
    const auto mesh = box(2.0, 1.0, 0.5);
    auto requirements = box_requirements();
    // The band edge sits exactly on the measured area, so its rounding
    // interval straddles it.
    requirements.characteristics[3] = band("area", InspectionMeasure::surface_area, 7.0, 7.5);
    auto report = inspect_mesh(requirements, mesh, geometry("box"));
    require(report, "area edge case is inspected");
    require(find(report.value(), "area").status == CharacteristicStatus::indeterminate,
            "value on a band edge is indeterminate");
    require(report.value().summary == InspectionSummary::indeterminate, "summary is indeterminate");

    requirements.characteristics[1] = band("height", InspectionMeasure::extent_y, 1.5, 2.0);
    report = inspect_mesh(requirements, mesh, geometry("box"));
    require(find(report.value(), "height").status == CharacteristicStatus::out_of_tolerance,
            "short box is out of tolerance");
    require(report.value().summary == InspectionSummary::out_of_tolerance,
            "out of tolerance outranks indeterminate");

    requirements.characteristics[5] = band("budget", InspectionMeasure::triangle_count, std::nullopt, 10.0);
    report = inspect_mesh(requirements, mesh, geometry("box"));
    require(find(report.value(), "budget").status == CharacteristicStatus::out_of_tolerance,
            "triangle budget is enforced");

    // An open surface has no enclosed volume.
    auto open = mesh;
    open.triangles.pop_back();
    auto plain = box_requirements();
    plain.characteristics[3] = band("area", InspectionMeasure::surface_area, 6.0, 7.1);
    report = inspect_mesh(plain, open, geometry("open"));
    require(report, "open surface is inspected");
    require(find(report.value(), "volume").status == CharacteristicStatus::not_measurable,
            "volume of an open surface is not measurable");
    require(!find(report.value(), "volume").value, "not measurable carries no value");
    require(report.value().serialize().find("\nresult volume enclosed_volume - 0 0.99 1.01 "
                                            "not_measurable\n") != std::string::npos,
            "not measurable is written with a dash");
    require(report.value().summary == InspectionSummary::incomplete,
            "not measurable makes the summary incomplete");

    plain.characteristics[1] = band("height", InspectionMeasure::extent_y, 1.5, 2.0);
    report = inspect_mesh(plain, open, geometry("open"));
    require(report.value().summary == InspectionSummary::out_of_tolerance,
            "out of tolerance outranks incomplete");
}

void test_binding_and_verification() {
    const auto mesh = box(2.0, 1.0, 0.5);
    const auto requirements = box_requirements();
    const auto first = inspect_mesh(requirements, mesh, geometry("box"));
    const auto second = inspect_mesh(requirements, mesh, geometry("box"));
    require(first.value().serialize() == second.value().serialize(), "inspection is deterministic");
    require(first.value().digest() == second.value().digest(), "report digest is stable");
    require(first.value().requirements_digest == requirements.digest().value(),
            "report names the requirements digest");
    require(first.value().serialize().find("\ngeometry " + geometry("box").hex() + '\n') !=
                std::string::npos,
            "report names the geometry digest");

    const auto text = first.value().serialize();
    require(verify_inspection_report(text, requirements, mesh, geometry("box")),
            "untouched report verifies");

    auto tampered = text;
    tampered.replace(tampered.find("summary conforming"), 18U, "summary indeterminate");
    require_code(verify_inspection_report(tampered, requirements, mesh, geometry("box")),
                 ErrorCode::validation_failed, "edited summary is refused");
    require_code(verify_inspection_report(text, requirements, box(2.0, 1.0, 0.6), geometry("box")),
                 ErrorCode::validation_failed, "another mesh is refused");
    require_code(verify_inspection_report(text, requirements, mesh, geometry("other")),
                 ErrorCode::validation_failed, "another geometry digest is refused");
    auto revised = requirements;
    revised.revision = 4U;
    require_code(verify_inspection_report(text, revised, mesh, geometry("box")),
                 ErrorCode::validation_failed, "another requirements revision is refused");

    auto bad_mesh = mesh;
    bad_mesh.triangles[0][2] = 99U;
    require_code(inspect_mesh(requirements, bad_mesh, geometry("bad")), ErrorCode::validation_failed,
                 "a mesh that fails measurement is refused");
}

class BoxProvider final : public ProceduralGeneratorProvider {
public:
    std::string_view provider_id() const noexcept override { return "test.inspection"; }

    std::vector<GeneratorDescriptor> descriptors() const override {
        GeneratorDescriptor descriptor;
        descriptor.id = "test.crate";
        descriptor.family = "architecture";
        ParameterDeclaration width;
        width.name = "width";
        width.minimum = 0.1;
        width.maximum = 5.0;
        width.default_number = 2.0;
        descriptor.parameters = {width};
        descriptor.produces_closed_surfaces = true;
        return {descriptor};
    }

    core::Result<GeneratedMesh> generate(
        const GeneratorDescriptor&, const ResolvedParameters& parameters) override {
        return core::Result<GeneratedMesh>::success(box(parameters.number("width"), 1.0, 0.5));
    }
};

void test_generated_asset() {
    BoxProvider provider;
    AssetRecipe recipe;
    recipe.generator = "test.crate";
    auto asset = generate_asset(provider, recipe);
    require(asset, "crate generates");
    const auto report = inspect_generated_asset(box_requirements(), asset.value());
    require(report, "generated crate is inspected");
    require(report.value().geometry_digest == asset.value().receipt.output_digest,
            "report binds to the asset's output digest");
    require(report.value().summary == InspectionSummary::conforming, "default crate conforms");

    recipe.numbers["width"] = 3.0;
    auto wide = generate_asset(provider, recipe);
    const auto wide_report = inspect_generated_asset(box_requirements(), wide.value());
    require(find(wide_report.value(), "width").status == CharacteristicStatus::out_of_tolerance,
            "a wider crate is out of tolerance");

    auto forged = asset.value();
    forged.mesh = box(2.0, 1.0, 0.6);
    require_code(inspect_generated_asset(box_requirements(), forged), ErrorCode::validation_failed,
                 "a mesh that does not match its receipt is refused");
}

void test_names() {
    for (int index = 0; index <= static_cast<int>(InspectionMeasure::triangle_count); ++index) {
        const auto measure = static_cast<InspectionMeasure>(index);
        const auto parsed = parse_inspection_measure(inspection_measure_name(measure));
        require(parsed && *parsed == measure, "every measure name round-trips");
    }
    require(!parse_inspection_measure("extent"), "unknown measure name is rejected");
}

} // namespace

int main() {
    test_names();
    test_requirements_text();
    test_requirement_validation();
    test_conforming_box();
    test_statuses_and_precedence();
    test_binding_and_verification();
    test_generated_asset();
    std::cout << "procedural inspection tests passed\n";
    return EXIT_SUCCESS;
}
