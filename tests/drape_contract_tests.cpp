#include <carto/production_authoring/drape.hpp>

#include <carto/core/diagnostic.hpp>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace {

using namespace carto;
using namespace carto::production_authoring;
using core::ErrorCode;
using core::Vec3d;

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

template <typename Result>
void require_code(const Result& result, ErrorCode code, const char* message) {
    require(!result && result.error().code == code, message);
}

assets::Sha256Digest digest(std::string_view value) {
    return assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(value.data()), value.size()});
}

biological::AuthoringSourceIdentity source(std::string_view suffix) {
    return biological::AuthoringSourceIdentity{
        "fixtures/drape", 9001U, core::Revision{1U}, digest(std::string("drape-") + std::string(suffix))};
}

GarmentAsset garment() {
    GarmentAsset g;
    g.source = source("garment");
    g.semantic_name = "test-sheet";
    require(static_cast<bool>(g.insert_fabric(FabricIntent{
                .id = FabricIntentId{1U},
                .family = "plain-weave",
                .weave_field_digest = digest("weave"),
                .areal_density = 0.25,
                .thickness = 0.002,
                .stretch_stiffness = 1.0e6,
                .shear_stiffness = 1.0e4,
                .bend_stiffness = 10.0,
                .friction = 0.4,
                .damping = 0.1,
            })),
        "fabric enters the garment");
    require(static_cast<bool>(g.insert_panel(GarmentPanel{
                .id = PanelId{1U},
                .semantic_type = "sheet",
                .outline_digest = digest("outline"),
                .rest_shape_digest = digest("rest"),
                .fabric = FabricIntentId{1U},
                .boundary_edges = 4U,
            })),
        "panel enters the garment");
    require(static_cast<bool>(g.add_representation(ClothRepresentation{
                .kind = ClothRepresentationKind::baked,
                .product_digest = digest("baked"),
                .rest_pose_digest = digest("baked-rest"),
                .lineage_digest = digest("baked-lineage"),
                .resident_bytes = 1024U,
            })),
        "representation enters the garment");
    require(static_cast<bool>(g.validate()), "garment validates");
    return g;
}

DrapeRequest request_for(const GarmentAsset& g) {
    return DrapeRequest{
        .source = g.source,
        .garment_digest = g.canonical_digest().value(),
        .iterations = 8U,
        .time_step = 1.0 / 60.0,
        .convergence_tolerance = 1.0e-6,
        .stable_seed = 7U,
    };
}

// Unit square in the XZ plane at y = 1, split along the 0-2 diagonal.
DrapeGeometry square() {
    DrapeGeometry geometry;
    geometry.fabric = FabricIntentId{1U};
    geometry.rest_positions = {{0, 1, 0}, {1, 1, 0}, {1, 1, 1}, {0, 1, 1}};
    geometry.triangles = {{{0, 2, 1}}, {{0, 3, 2}}};
    geometry.pins = {{0U, {0, 1, 0}}, {1U, {1, 1, 0}}};
    geometry.colliders = {{DrapeColliderShape::plane, {0, 0, 0}, {}, {0, 1, 0}, 0.0, 0.4}};
    return geometry;
}

class ScriptedDrape final : public ClothDrapeProvider {
public:
    DrapeSolution next;
    bool native = false;
    bool fail = false;
    int calls = 0;

    std::string_view provider_id() const noexcept override { return "test.scripted-drape"; }
    bool native_runtime() const noexcept override { return native; }
    core::Result<DrapeSolution> solve(const DrapeProblem& problem) override {
        ++calls;
        if (fail) {
            return core::Result<DrapeSolution>::failure(
                core::Diagnostic(ErrorCode::invalid_state, "solver diverged"));
        }
        DrapeSolution s = next;
        if (s.positions.empty()) s.positions = problem.rest_positions;
        if (s.iterations == 0U) s.iterations = problem.iterations;
        return core::Result<DrapeSolution>::success(std::move(s));
    }
};

void problem_validation() {
    const auto g = garment();
    const auto problem = make_drape_problem(g, request_for(g), square());
    require(static_cast<bool>(problem), "square drape problem builds");
    require(problem.value().fabric.areal_density == 0.25 && problem.value().iterations == 8U,
        "fabric and step budget copied into the problem");

    auto geometry = square();
    geometry.triangles.push_back({{0, 0, 1}});
    require_code(make_drape_problem(g, request_for(g), geometry), ErrorCode::invalid_argument,
        "repeated triangle vertex rejected");
    geometry = square();
    geometry.triangles.push_back({{0, 1, 3}});
    geometry.triangles.push_back({{0, 1, 2}});
    require_code(make_drape_problem(g, request_for(g), geometry), ErrorCode::invalid_argument,
        "non-manifold edge rejected");
    geometry = square();
    geometry.pins.push_back({0U, {0, 1, 0}});
    require_code(make_drape_problem(g, request_for(g), geometry), ErrorCode::invalid_argument,
        "repeated pin rejected");
    geometry = square();
    geometry.colliders[0].normal = {0, 2, 0};
    require_code(make_drape_problem(g, request_for(g), geometry), ErrorCode::invalid_argument,
        "non-unit plane normal rejected");
    geometry = square();
    geometry.fabric = FabricIntentId{9U};
    require_code(make_drape_problem(g, request_for(g), geometry), ErrorCode::not_found,
        "unknown fabric rejected");
    auto stale_request = request_for(g);
    stale_request.garment_digest = digest("older garment");
    require_code(make_drape_problem(g, stale_request, square()), ErrorCode::stale_data,
        "stale request rejected");
}

void measurement() {
    const auto g = garment();
    const auto problem = make_drape_problem(g, request_for(g), square()).value();
    auto rest = measure_drape(problem, problem.rest_positions);
    require(rest && rest.value().maximum_strain == 0.0 && rest.value().maximum_shear == 0.0 &&
            rest.value().maximum_bend == 0.0 && rest.value().maximum_pin_error == 0.0 &&
            rest.value().maximum_penetration == 0.0,
        "rest surface measures zero");

    // Stretch 10 % along x: edge 0-1 grows by 0.1.
    std::vector<Vec3d> stretched = problem.rest_positions;
    for (auto& p : stretched) p.x *= 1.1;
    const auto s = measure_drape(problem, stretched).value();
    require(std::abs(s.maximum_strain - 0.1) < 1e-12, "edge strain measured");
    require(s.maximum_shear > 0.0, "non-uniform stretch changes corner angles");
    require(std::abs(s.maximum_pin_error - 0.1) < 1e-12, "moved pin measured");

    // Fold vertex 3 straight down about the diagonal 0-2 by 90 degrees.
    std::vector<Vec3d> folded = problem.rest_positions;
    folded[3] = {0.5, 1.0 - std::sqrt(0.5), 0.5};
    const auto f = measure_drape(problem, folded).value();
    require(std::abs(f.maximum_bend - std::numbers::pi / 2.0) < 1e-12, "fold angle measured");
    require(f.maximum_strain < 1e-12, "a fold about the diagonal keeps edge lengths");
    require(f.maximum_penetration == 0.0, "fold stays above the floor");

    std::vector<Vec3d> sunk = problem.rest_positions;
    sunk[2].y = -0.25;
    require(std::abs(measure_drape(problem, sunk).value().maximum_penetration - 0.25) < 1e-12,
        "vertex below the floor measured");
    sunk.pop_back();
    require_code(measure_drape(problem, sunk), ErrorCode::validation_failed,
        "wrong position count refused");
}

void checked_drape() {
    const auto g = garment();
    const auto request = request_for(g);
    ScriptedDrape provider;
    provider.next.settled = true;
    const auto outcome = drape_garment(provider, g, request, square());
    require(static_cast<bool>(outcome), "settled drape at rest is admitted");
    const auto& receipt = outcome.value().receipt;
    require(receipt.converged && receipt.iterations == 8U &&
            receipt.evidence_source == DrapeEvidenceSource::cpu_reference,
        "receipt records convergence, steps and evidence");
    require(static_cast<bool>(validate_drape_receipt(g, request, receipt)),
        "receipt admits against the garment");
    require(receipt.output_digest ==
                drape_output_digest(request.canonical_digest().value(), outcome.value().positions)
                    .value(),
        "output digest binds the positions");

    // The same solve with one vertex moved changes the output digest.
    provider.next.positions = square().rest_positions;
    provider.next.positions[3].y -= 0.1;
    provider.next.settled = true;
    const auto moved = drape_garment(provider, g, request, square());
    require(static_cast<bool>(moved) && moved.value().receipt.output_digest != receipt.output_digest,
        "different output, different digest");
    require(!moved.value().receipt.converged,
        "measured bend above tolerance is not converged even when the provider settles");

    provider.next = DrapeSolution{};
    provider.next.settled = false;
    const auto unsettled = drape_garment(provider, g, request, square());
    require(unsettled && !unsettled.value().receipt.converged, "unsettled drape is not converged");

    provider.native = true;
    require(drape_garment(provider, g, request, square()).value().receipt.evidence_source ==
                DrapeEvidenceSource::native_runtime,
        "native provider recorded as native evidence");
    provider.native = false;

    provider.next.positions = square().rest_positions;
    provider.next.positions[0] = {0.0, 1.5, 0.0};
    require_code(drape_garment(provider, g, request, square()), ErrorCode::validation_failed,
        "pin off target rejected");

    provider.next.positions = square().rest_positions;
    provider.next.positions[2].y = -0.01;
    require_code(drape_garment(provider, g, request, square()), ErrorCode::validation_failed,
        "vertex inside the floor rejected");
    DrapeLimits loose;
    loose.penetration_tolerance = 0.02;
    require(static_cast<bool>(drape_garment(provider, g, request, square(), loose)),
        "penetration within the caller's limit admitted");

    provider.next = DrapeSolution{};
    provider.next.iterations = 3U;
    require_code(drape_garment(provider, g, request, square()), ErrorCode::validation_failed,
        "different step count rejected");

    provider.next = DrapeSolution{};
    provider.next.positions = {{0, 1, 0}};
    require_code(drape_garment(provider, g, request, square()), ErrorCode::validation_failed,
        "wrong vertex count rejected");

    provider.next = DrapeSolution{};
    provider.next.positions = square().rest_positions;
    provider.next.positions[1].x = std::nan("");
    require(!drape_garment(provider, g, request, square()), "non-finite output rejected");

    provider.next = DrapeSolution{};
    provider.fail = true;
    const auto failed = drape_garment(provider, g, request, square());
    require(!failed && failed.error().message == "solver diverged" &&
            !failed.error().context.empty(),
        "provider failure carries its reason and the provider id");
    provider.fail = false;

    auto stale = request;
    stale.garment_digest = digest("older garment");
    const int before = provider.calls;
    require_code(drape_garment(provider, g, stale, square()), ErrorCode::stale_data,
        "stale request refused before solving");
    require(provider.calls == before, "provider not called for a stale request");
}

} // namespace

int main() {
    problem_validation();
    measurement();
    checked_drape();
    std::cout << "drape contract tests passed\n";
    return EXIT_SUCCESS;
}
