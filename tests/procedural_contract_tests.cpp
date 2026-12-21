#include <carto/procedural/asset.hpp>

#include <carto/core/diagnostic.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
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

ParameterDeclaration real(std::string name, double minimum, double maximum, double fallback) {
    ParameterDeclaration declaration;
    declaration.name = std::move(name);
    declaration.kind = ParameterKind::real;
    declaration.minimum = minimum;
    declaration.maximum = maximum;
    declaration.default_number = fallback;
    return declaration;
}

ParameterDeclaration integer(std::string name, double minimum, double maximum, double fallback) {
    auto declaration = real(std::move(name), minimum, maximum, fallback);
    declaration.kind = ParameterKind::integer;
    return declaration;
}

ParameterDeclaration choice(std::string name, std::vector<std::string> choices, std::string fallback) {
    ParameterDeclaration declaration;
    declaration.name = std::move(name);
    declaration.kind = ParameterKind::choice;
    declaration.choices = std::move(choices);
    declaration.default_choice = std::move(fallback);
    return declaration;
}

GeneratorDescriptor box_descriptor() {
    GeneratorDescriptor descriptor;
    descriptor.id = "test.box";
    descriptor.version = 2U;
    descriptor.family = "architecture";
    descriptor.parameters = {
        real("width", 0.01, 10.0, 1.0),
        real("height", 0.01, 10.0, 2.0),
        real("depth", 0.01, 10.0, 0.5),
        integer("storeys", 1.0, 40.0, 3.0),
        choice("finish", {"brick", "render", "timber"}, "brick"),
    };
    descriptor.produces_closed_surfaces = true;
    return descriptor;
}

GeneratorDescriptor sheet_descriptor() {
    GeneratorDescriptor descriptor;
    descriptor.id = "test.sheet";
    descriptor.family = "wardrobe";
    descriptor.parameters = {
        real("size", 0.1, 4.0, 1.0),
        choice("fault", {"none", "nan", "index", "corner", "zero_area", "colour", "empty",
                         "far", "fail"}, "none"),
    };
    return descriptor;
}

GeneratorDescriptor liar_descriptor() {
    auto descriptor = sheet_descriptor();
    descriptor.id = "test.liar";
    descriptor.parameters.pop_back();
    descriptor.produces_closed_surfaces = true;
    return descriptor;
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

class TestProvider final : public ProceduralGeneratorProvider {
public:
    int calls = 0;

    std::string_view provider_id() const noexcept override { return "test.provider"; }

    std::vector<GeneratorDescriptor> descriptors() const override {
        return {box_descriptor(), sheet_descriptor(), liar_descriptor()};
    }

    core::Result<GeneratedMesh> generate(
        const GeneratorDescriptor& descriptor,
        const ResolvedParameters& parameters) override {
        ++calls;
        if (descriptor.id == "test.box") {
            auto mesh = box(parameters.number("width"), parameters.number("height"),
                            parameters.number("depth"));
            const double shade = parameters.choice("finish") == "timber" ? 0.6 : 0.4;
            mesh.colors.assign(mesh.positions.size(), Vec3d{shade, shade * 0.8, shade * 0.5});
            return core::Result<GeneratedMesh>::success(std::move(mesh));
        }
        const double s = parameters.number("size");
        GeneratedMesh mesh;
        mesh.positions = {{0, 0, 0}, {s, 0, 0}, {s, 0, s}, {0, 0, s}};
        mesh.triangles = {{0, 2, 1}, {0, 3, 2}};
        const auto fault = parameters.choice("fault");
        if (fault == "nan") mesh.positions[1].x = std::numeric_limits<double>::quiet_NaN();
        if (fault == "index") mesh.triangles[1][2] = 7U;
        if (fault == "corner") mesh.triangles[1] = {0, 0, 2};
        if (fault == "zero_area") mesh.positions[3] = Vec3d{0, 0, 0} + (mesh.positions[2] - Vec3d{0, 0, 0}) * 2.0;
        if (fault == "colour") mesh.colors.assign(4U, Vec3d{0.5, 1.5, 0.5});
        if (fault == "empty") mesh.triangles.clear();
        if (fault == "far") mesh.positions[2].z = 1.0e9;
        if (fault == "fail") {
            return core::Result<GeneratedMesh>::failure(
                core::Diagnostic(ErrorCode::unsupported, "fault requested"));
        }
        return core::Result<GeneratedMesh>::success(std::move(mesh));
    }
};

AssetRecipe box_recipe() {
    AssetRecipe recipe;
    recipe.generator = "test.box";
    recipe.version = 2U;
    recipe.seed = 77U;
    recipe.numbers["width"] = 3.0;
    recipe.numbers["storeys"] = 5.0;
    recipe.choices["finish"] = "timber";
    return recipe;
}

void test_descriptor_validation() {
    require(box_descriptor().validate(), "box descriptor validates");
    auto bad = box_descriptor();
    bad.parameters[0].default_number = 20.0;
    require_code(bad.validate(), ErrorCode::invalid_argument, "default outside range is refused");
    bad = box_descriptor();
    bad.parameters[3].maximum = 40.5;
    require_code(bad.validate(), ErrorCode::invalid_argument, "fractional integer bound is refused");
    bad = box_descriptor();
    bad.parameters[4].default_choice = "stone";
    require_code(bad.validate(), ErrorCode::invalid_argument, "unknown default choice is refused");
    bad = box_descriptor();
    bad.parameters.push_back(real("width", 0.0, 1.0, 0.5));
    require_code(bad.validate(), ErrorCode::invalid_argument, "duplicate parameter is refused");
    bad = box_descriptor();
    bad.id = "Test Box";
    require_code(bad.validate(), ErrorCode::invalid_argument, "non-token id is refused");
    bad = box_descriptor();
    bad.version = 0U;
    require_code(bad.validate(), ErrorCode::invalid_argument, "version zero is refused");
}

void test_recipe_text() {
    const auto recipe = box_recipe();
    const auto text = recipe.serialize();
    require(text, "recipe serializes");
    require(text.value() ==
                "carto.asset-recipe.v1\ngenerator test.box\nversion 2\nseed 77\n"
                "number storeys 5\nnumber width 3\nchoice finish timber\nend\n",
            "recipe text is canonical and sorted");
    const auto parsed = AssetRecipe::deserialize(text.value());
    require(parsed, "recipe text parses");
    require(parsed.value().serialize().value() == text.value(), "recipe text round-trips");
    require(parsed.value().digest().value() == recipe.digest().value(), "round trip keeps digest");

    AssetRecipe fractional = recipe;
    fractional.numbers["width"] = 0.1 + 0.2;
    const auto fractional_text = fractional.serialize().value();
    require(AssetRecipe::deserialize(fractional_text).value().numbers.at("width") == 0.1 + 0.2,
            "numbers round-trip exactly");

    // Hand-edited order is accepted and re-serialized canonically.
    const auto edited = AssetRecipe::deserialize(
        "carto.asset-recipe.v1\ngenerator test.box\nversion 2\nseed 77\n"
        "choice finish timber\nnumber width 3\nnumber storeys 5\nend\n");
    require(edited && edited.value().digest().value() == recipe.digest().value(),
            "edited order gives the same digest");

    require_code(AssetRecipe::deserialize("carto.asset-recipe.v1\ngenerator test.box\nend\n"),
                 ErrorCode::invalid_argument, "truncated recipe is refused");
    require_code(AssetRecipe::deserialize(
                     "carto.asset-recipe.v1\ngenerator test.box\nversion 2\nseed 77\n"
                     "number width 3\nnumber width 4\nend\n"),
                 ErrorCode::invalid_argument, "duplicate value is refused");
    require_code(AssetRecipe::deserialize(
                     "carto.asset-recipe.v1\ngenerator test.box\nversion 2\nseed 77\n"
                     "number width nan\nend\n"),
                 ErrorCode::invalid_argument, "non-finite number is refused");
    require_code(AssetRecipe::deserialize(
                     "carto.asset-recipe.v1\ngenerator test.box\nversion 02\nseed 77\nend\n"),
                 ErrorCode::invalid_argument, "non-canonical version is refused");
    require_code(AssetRecipe::deserialize(
                     "carto.asset-recipe.v1\ngenerator test.box\nversion 2\nseed 77\n"
                     "script run me\nend\n"),
                 ErrorCode::invalid_argument, "unknown line kind is refused");
    require_code(AssetRecipe::deserialize(
                     "carto.asset-recipe.v1\ngenerator test.box\nversion 2\nseed 77\nend"),
                 ErrorCode::invalid_argument, "missing final newline is refused");
}

void test_resolution() {
    const auto descriptor = box_descriptor();
    const auto resolved = resolve_recipe(descriptor, box_recipe());
    require(resolved, "recipe resolves");
    require(resolved.value().number("width") == 3.0, "set value is used");
    require(resolved.value().number("height") == 2.0, "default fills unset value");
    require(resolved.value().choice("finish") == "timber", "choice resolves");
    require(resolved.value().seed == 77U, "seed resolves");

    auto recipe = box_recipe();
    recipe.numbers["width"] = 11.0;
    require_code(resolve_recipe(descriptor, recipe), ErrorCode::validation_failed,
                 "out of range value is refused");
    recipe = box_recipe();
    recipe.numbers["storeys"] = 2.5;
    require_code(resolve_recipe(descriptor, recipe), ErrorCode::validation_failed,
                 "fractional integer is refused");
    recipe = box_recipe();
    recipe.numbers["roof_pitch"] = 0.5;
    require_code(resolve_recipe(descriptor, recipe), ErrorCode::validation_failed,
                 "undeclared parameter is refused");
    recipe = box_recipe();
    recipe.choices["finish"] = "glass";
    require_code(resolve_recipe(descriptor, recipe), ErrorCode::validation_failed,
                 "unknown choice is refused");
    recipe = box_recipe();
    recipe.choices["width"] = "wide";
    recipe.numbers.erase("width");
    require_code(resolve_recipe(descriptor, recipe), ErrorCode::validation_failed,
                 "choice for a number parameter is refused");
    recipe = box_recipe();
    recipe.version = 1U;
    require_code(resolve_recipe(descriptor, recipe), ErrorCode::version_mismatch,
                 "other version is refused");

    // Leaving a value at its default or setting it explicitly is the same asset.
    auto implicit = box_recipe();
    auto explicit_default = box_recipe();
    explicit_default.numbers["height"] = 2.0;
    require(implicit.digest().value() != explicit_default.digest().value(),
            "raw recipes differ");
    require(canonical_recipe(descriptor, implicit).value().digest().value() ==
                canonical_recipe(descriptor, explicit_default).value().digest().value(),
            "canonical recipes match");
}

void test_generate() {
    TestProvider provider;
    const auto asset = generate_asset(provider, box_recipe());
    require(asset, "box generates");
    const auto& receipt = asset.value().receipt;
    require(receipt.provider_id == "test.provider" && receipt.generator == "test.box" &&
                receipt.version == 2U,
            "receipt names provider and generator");
    const auto& m = receipt.measurement;
    require(m.vertices == 8U && m.triangles == 12U, "box counts");
    require(m.closed && m.boundary_edges == 0U && m.inconsistent_edges == 0U, "box is closed");
    require(std::fabs(m.enclosed_volume - 3.0 * 2.0 * 0.5) < 1e-12, "box volume measured");
    require(std::fabs(m.surface_area - 2.0 * (6.0 + 1.5 + 1.0)) < 1e-12, "box area measured");
    require(m.maximum.x == 3.0 && m.maximum.y == 2.0 && m.maximum.z == 0.5, "box bounds");

    const auto canonical = canonical_recipe(box_descriptor(), box_recipe()).value();
    require(receipt.recipe_digest == canonical.digest().value(), "receipt binds canonical recipe");
    require(validate_generated_asset(asset.value(), canonical), "receipt admits its asset");

    const auto again = generate_asset(provider, box_recipe());
    require(again.value().receipt.output_digest == receipt.output_digest, "generation is repeatable");

    auto edited = box_recipe();
    edited.numbers["depth"] = 0.75;
    const auto other = generate_asset(provider, edited);
    require(other.value().receipt.output_digest != receipt.output_digest, "edit changes the asset");
    require_code(validate_generated_asset(other.value(), canonical), ErrorCode::stale_data,
                 "receipt refuses another recipe");

    auto tampered = asset.value();
    tampered.mesh.positions[0].x += 1e-9;
    require_code(validate_generated_asset(tampered, canonical), ErrorCode::validation_failed,
                 "receipt refuses a changed mesh");

    // A seed is part of the recipe identity even when the generator ignores it.
    auto reseeded = box_recipe();
    reseeded.seed = 78U;
    require(generate_asset(provider, reseeded).value().receipt.output_digest != receipt.output_digest,
            "seed is bound into the output digest");

    AssetRecipe sheet;
    sheet.generator = "test.sheet";
    const auto open = generate_asset(provider, sheet);
    require(open && !open.value().receipt.measurement.closed &&
                open.value().receipt.measurement.boundary_edges == 4U,
            "open sheet is measured as open");
}

void test_fail_closed() {
    TestProvider provider;
    AssetRecipe missing;
    missing.generator = "test.tree";
    require_code(generate_asset(provider, missing), ErrorCode::not_found, "unknown generator");
    auto stale = box_recipe();
    stale.version = 1U;
    require_code(generate_asset(provider, stale), ErrorCode::not_found, "unknown version");

    AssetRecipe liar;
    liar.generator = "test.liar";
    require_code(generate_asset(provider, liar), ErrorCode::validation_failed,
                 "open mesh from a closed-surface generator is refused");

    const char* faults[] = {"nan", "index", "corner", "zero_area", "colour", "empty", "far", "fail"};
    for (const char* fault : faults) {
        AssetRecipe recipe;
        recipe.generator = "test.sheet";
        recipe.choices["fault"] = fault;
        const auto result = generate_asset(provider, recipe);
        if (result || result.error().code != ErrorCode::validation_failed) {
            std::cerr << "FAIL: fault " << fault << " was not refused\n";
            std::exit(EXIT_FAILURE);
        }
    }

    GenerationLimits tight;
    tight.max_triangles = 11U;
    require_code(generate_asset(provider, box_recipe(), tight), ErrorCode::validation_failed,
                 "triangle limit is enforced");

    const int before = provider.calls;
    auto bad = box_recipe();
    bad.numbers["width"] = -1.0;
    require_code(generate_asset(provider, bad), ErrorCode::validation_failed, "bad value refused");
    require(provider.calls == before, "provider is not called for a refused recipe");
}

void test_evaluation_bridge() {
    const auto descriptor = box_descriptor();
    const auto type = generator_node_type(descriptor);
    require(type.id.value == "procedural.test.box.v2", "node type id");
    require(type.validate(), "node type validates");

    eval::EvaluationGraph graph;
    const auto first = add_recipe_node(graph, descriptor, box_recipe());
    require(first, "recipe node is added");
    const auto second = add_recipe_node(graph, descriptor, box_recipe());
    require(second && second.value() != first.value(), "second node reuses the type");
    const auto* node = graph.find_node(first.value());
    const auto canonical = canonical_recipe(descriptor, box_recipe()).value();
    require(node != nullptr && node->parameters_digest == canonical.digest().value().hex(),
            "node parameters digest is the canonical recipe digest");

    auto bad = box_recipe();
    bad.numbers["width"] = 99.0;
    require(!add_recipe_node(graph, descriptor, bad), "invalid recipe adds no node");
    require(graph.node_count() == 2U, "graph unchanged by refusal");

    TestProvider provider;
    auto slot = std::make_shared<GeneratedAssetSlot>();
    eval::EvaluationScheduler scheduler(1U);
    eval::EvaluationTicket ticket{first.value(), graph.revision(), node->parameter_revision,
                                  node->parameters_digest};
    require(scheduler.submit(ticket, make_generation_function(provider, box_recipe(), slot),
                             eval::EvaluationPriority::interactive),
            "generation job submits");
    std::optional<eval::EvaluationCandidate> candidate;
    for (int attempt = 0; attempt < 500 && !candidate; ++attempt) {
        candidate = scheduler.poll();
        if (!candidate) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(candidate && candidate->output, "scheduled generation completes");
    const auto stored = slot->take();
    require(stored.has_value(), "slot holds the generated asset");
    require(candidate->output->output_digest == stored->receipt.output_digest.hex(),
            "cache value is the output digest");
    require(!slot->take().has_value(), "slot hands the asset over once");

    auto failing = box_recipe();
    failing.numbers["width"] = 99.0;
    require(scheduler.submit(ticket, make_generation_function(provider, failing, slot)),
            "failing job submits");
    candidate.reset();
    for (int attempt = 0; attempt < 500 && !candidate; ++attempt) {
        candidate = scheduler.poll();
        if (!candidate) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(candidate && !candidate->output && candidate->diagnostic, "failed job has no output");
    require(!slot->take().has_value(), "failed job stores nothing");
}

} // namespace

int main() {
    test_descriptor_validation();
    test_recipe_text();
    test_resolution();
    test_generate();
    test_fail_closed();
    test_evaluation_bridge();
    std::cout << "procedural contract tests passed\n";
    return EXIT_SUCCESS;
}
