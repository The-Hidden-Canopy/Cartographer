#include <carto/procedural/minimize.hpp>

#include <carto/core/diagnostic.hpp>

#include <array>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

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
    declaration.minimum = minimum;
    declaration.maximum = maximum;
    declaration.default_number = fallback;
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

GeneratorDescriptor wide_descriptor() {
    GeneratorDescriptor descriptor;
    descriptor.id = "test.wide";
    descriptor.family = "vegetation";
    for (const char* name : {"a", "b", "c", "d", "e", "f", "g", "h"}) {
        descriptor.parameters.push_back(real(name, 0.0, 10.0, 1.0));
    }
    descriptor.parameters.push_back(choice("style", {"plain", "x", "y"}, "plain"));
    return descriptor;
}

AssetRecipe everything_changed() {
    AssetRecipe recipe;
    recipe.generator = "test.wide";
    recipe.seed = 42U;
    for (const char* name : {"a", "b", "c", "d", "e", "f", "g", "h"}) recipe.numbers[name] = 7.0;
    recipe.numbers["b"] = 1.0;  // equal to its default, so not a deviation
    recipe.choices["style"] = "x";
    return recipe;
}

double number(const AssetRecipe& recipe, const char* name) {
    const auto found = recipe.numbers.find(name);
    return found == recipe.numbers.end() ? 1.0 : found->second;
}

std::string style(const AssetRecipe& recipe) {
    const auto found = recipe.choices.find("style");
    return found == recipe.choices.end() ? "plain" : found->second;
}

void test_two_causes() {
    std::size_t calls = 0U;
    const RecipeFailureTest test = [&](const AssetRecipe& recipe) -> core::Result<bool> {
        ++calls;
        return core::Result<bool>::success(number(recipe, "c") > 5.0 && style(recipe) == "x");
    };
    const auto result = minimize_failing_recipe(wide_descriptor(), everything_changed(), test);
    require(result, "two-cause failure minimizes");
    require(result.value().complete, "search completes");
    require(result.value().original_deviations == 9U, "seven numbers, the style and the seed deviate");
    require((result.value().deviations == std::vector<std::string>{"c", "style"}),
            "only c and style remain");
    require(result.value().recipe.seed == 0U, "seed goes back to its default");
    require(result.value().recipe.numbers.size() == 1U && number(result.value().recipe, "c") == 7.0,
            "minimal recipe sets only c");
    require(style(result.value().recipe) == "x", "minimal recipe keeps the style");
    require(result.value().tests == calls, "every test is counted once");
    require(test(result.value().recipe).value(), "minimal recipe still fails");
}

void test_seed_and_single_cause() {
    const RecipeFailureTest seeded = [](const AssetRecipe& recipe) -> core::Result<bool> {
        return core::Result<bool>::success(recipe.seed == 42U && number(recipe, "e") > 5.0);
    };
    auto result = minimize_failing_recipe(wide_descriptor(), everything_changed(), seeded);
    require(result, "seeded failure minimizes");
    require((result.value().deviations == std::vector<std::string>{"e", "seed"}),
            "the seed is kept when the failure needs it");
    require(result.value().recipe.seed == 42U, "minimal recipe keeps the seed");

    const RecipeFailureTest single = [](const AssetRecipe& recipe) -> core::Result<bool> {
        return core::Result<bool>::success(number(recipe, "h") > 5.0);
    };
    result = minimize_failing_recipe(wide_descriptor(), everything_changed(), single);
    require((result.value().deviations == std::vector<std::string>{"h"}), "one cause is found");

    const RecipeFailureTest always = [](const AssetRecipe&) { return core::Result<bool>::success(true); };
    result = minimize_failing_recipe(wide_descriptor(), everything_changed(), always);
    require(result.value().deviations.empty(), "defaults that fail leave no deviations");
    require(result.value().recipe.numbers.empty() && result.value().recipe.choices.empty(),
            "defaults that fail give an empty recipe");
}

void test_refusals_and_budget() {
    const RecipeFailureTest never = [](const AssetRecipe&) { return core::Result<bool>::success(false); };
    require_code(minimize_failing_recipe(wide_descriptor(), everything_changed(), never),
                 ErrorCode::invalid_argument, "a recipe that does not fail is refused");
    require_code(minimize_failing_recipe(wide_descriptor(), everything_changed(), RecipeFailureTest{}),
                 ErrorCode::invalid_argument, "a missing test is refused");

    auto foreign = everything_changed();
    foreign.numbers["z"] = 2.0;
    const RecipeFailureTest always = [](const AssetRecipe&) { return core::Result<bool>::success(true); };
    require(!minimize_failing_recipe(wide_descriptor(), foreign, always),
            "a recipe that does not fit the generator is refused");

    const RecipeFailureTest broken = [](const AssetRecipe& recipe) -> core::Result<bool> {
        if (recipe.numbers.size() < 3U) {
            return core::Result<bool>::failure(core::Diagnostic(ErrorCode::io_error, "test broke"));
        }
        return core::Result<bool>::success(true);
    };
    require_code(minimize_failing_recipe(wide_descriptor(), everything_changed(), broken),
                 ErrorCode::io_error, "a test error stops the search");

    const RecipeFailureTest pair = [](const AssetRecipe& recipe) -> core::Result<bool> {
        return core::Result<bool>::success(number(recipe, "a") > 5.0 && number(recipe, "g") > 5.0);
    };
    const auto limited = minimize_failing_recipe(wide_descriptor(), everything_changed(), pair, 3U);
    require(limited, "a spent budget still returns a result");
    require(!limited.value().complete, "a spent budget is reported");
    require(limited.value().tests == 3U, "the budget is respected");
    require(pair(limited.value().recipe).value(), "the partial result still fails");
}

GeneratedMesh box(double w, double h, double d, bool open) {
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
    if (open) mesh.triangles.pop_back();
    return mesh;
}

class CrateProvider final : public ProceduralGeneratorProvider {
public:
    std::string_view provider_id() const noexcept override { return "test.minimize"; }

    std::vector<GeneratorDescriptor> descriptors() const override {
        GeneratorDescriptor descriptor;
        descriptor.id = "test.crate";
        descriptor.family = "architecture";
        descriptor.parameters = {real("width", 0.1, 5.0, 2.0), real("height", 0.1, 5.0, 1.0),
                                 real("depth", 0.1, 5.0, 0.5),
                                 choice("finish", {"plain", "timber"}, "plain"),
                                 choice("fault", {"none", "open"}, "none")};
        descriptor.produces_closed_surfaces = true;
        return {descriptor};
    }

    core::Result<GeneratedMesh> generate(
        const GeneratorDescriptor&, const ResolvedParameters& parameters) override {
        return core::Result<GeneratedMesh>::success(
            box(parameters.number("width"), parameters.number("height"),
                parameters.number("depth"), parameters.choice("fault") == "open"));
    }
};

AssetRecipe crate_recipe() {
    AssetRecipe recipe;
    recipe.generator = "test.crate";
    recipe.seed = 9U;
    recipe.numbers = {{"width", 3.0}, {"height", 1.5}, {"depth", 0.7}};
    recipe.choices["finish"] = "timber";
    return recipe;
}

void test_with_provider() {
    CrateProvider provider;
    const auto descriptor = provider.descriptors().front();

    InspectionRequirements requirements;
    requirements.document_id = "test.crate-drawing";
    DimensionalCharacteristic width;
    width.id = "width";
    width.measure = InspectionMeasure::extent_x;
    width.upper = 2.01;
    DimensionalCharacteristic height;
    height.id = "height";
    height.measure = InspectionMeasure::extent_y;
    height.upper = 1.6;
    requirements.characteristics = {width, height};

    auto result = minimize_failing_recipe(descriptor, crate_recipe(),
                                          inspection_failure_test(provider, requirements));
    require(result, "inspection failure minimizes");
    require((result.value().deviations == std::vector<std::string>{"width"}),
            "only the width breaks the drawing");

    auto open = crate_recipe();
    open.choices["fault"] = "open";
    result = minimize_failing_recipe(descriptor, open,
                                     generation_failure_test(provider, "closed surface"));
    require(result, "generation failure minimizes");
    require((result.value().deviations == std::vector<std::string>{"fault"}),
            "only the fault breaks generation");
    require_code(minimize_failing_recipe(descriptor, open,
                                         generation_failure_test(provider, "no such message")),
                 ErrorCode::invalid_argument, "a refusal with another message does not count");
    require(!inspection_failure_test(provider, requirements)(open).value(),
            "a recipe that fails to generate is not an inspection failure");
}

} // namespace

int main() {
    test_two_causes();
    test_seed_and_single_cause();
    test_refusals_and_budget();
    test_with_provider();
    std::cout << "procedural minimize tests passed\n";
    return EXIT_SUCCESS;
}
