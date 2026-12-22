#pragma once

#include <carto/procedural/asset.hpp>
#include <carto/procedural/inspection.hpp>
#include <carto/procedural/recipe.hpp>

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace carto::procedural {

// Failure minimization for asset recipes.
//
// Given a recipe that shows a failure, and a test that says whether a recipe
// still shows it, minimize_failing_recipe finds a smaller set of the recipe's
// deviations from the generator's defaults that still shows it. A deviation
// is a parameter whose value differs from its declared default; the seed is
// one more deviation when it is not zero. The search is delta debugging, so
// the result is one-minimal: putting back any single remaining deviation to
// its default makes the failure go away. It is not guaranteed to be the
// smallest such set overall.
//
// The test must be deterministic. Each distinct set of deviations is tested
// at most once, and the search stops when it reaches max_tests, returning
// the smallest failing recipe found so far with complete set to false.

// Returns true when the recipe still shows the failure of interest. An error
// stops the search and is returned to the caller.
using RecipeFailureTest = std::function<core::Result<bool>(const AssetRecipe&)>;

struct RecipeMinimization {
    // The generator, version and only the remaining deviations; every other
    // parameter takes its default.
    AssetRecipe recipe;
    // Names of the remaining deviations, sorted; "seed" when the seed is one.
    std::vector<std::string> deviations;
    std::size_t original_deviations = 0U;
    std::size_t tests = 0U;
    bool complete = true;
};

[[nodiscard]] core::Result<RecipeMinimization> minimize_failing_recipe(
    const GeneratorDescriptor& descriptor,
    const AssetRecipe& failing,
    const RecipeFailureTest& still_fails,
    std::size_t max_tests = 512U);

// A test that is true when checked generation refuses the recipe, and, when
// `message_contains` is not empty, the refusal's message contains it.
[[nodiscard]] RecipeFailureTest generation_failure_test(
    ProceduralGeneratorProvider& provider,
    std::string message_contains = {},
    GenerationLimits limits = {});

// A test that is true when the recipe generates and its inspection against
// the requirements is out of tolerance. A recipe that fails to generate does
// not count, since that is a different failure.
[[nodiscard]] RecipeFailureTest inspection_failure_test(
    ProceduralGeneratorProvider& provider,
    InspectionRequirements requirements,
    GenerationLimits limits = {});

} // namespace carto::procedural
