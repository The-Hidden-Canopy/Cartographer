#include <carto/procedural/minimize.hpp>

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <utility>

namespace carto::procedural {
namespace {

struct Deviation {
    enum class Kind { number, choice, seed } kind = Kind::number;
    std::string name;
    double number = 0.0;
    std::string choice;
    std::uint64_t seed = 0U;
};

AssetRecipe build(const AssetRecipe& failing,
                  const std::vector<Deviation>& deviations,
                  const std::vector<std::size_t>& subset) {
    AssetRecipe recipe;
    recipe.generator = failing.generator;
    recipe.version = failing.version;
    recipe.seed = 0U;
    for (const auto index : subset) {
        const auto& deviation = deviations[index];
        switch (deviation.kind) {
        case Deviation::Kind::number: recipe.numbers[deviation.name] = deviation.number; break;
        case Deviation::Kind::choice: recipe.choices[deviation.name] = deviation.choice; break;
        case Deviation::Kind::seed: recipe.seed = deviation.seed; break;
        }
    }
    return recipe;
}

std::string key_of(const std::vector<std::size_t>& subset) {
    std::string key;
    for (const auto index : subset) key += std::to_string(index) + ',';
    return key;
}

class Search {
public:
    Search(const AssetRecipe& failing, std::vector<Deviation> deviations,
           const RecipeFailureTest& test, std::size_t max_tests)
        : failing_(failing), deviations_(std::move(deviations)), test_(test), max_tests_(max_tests) {}

    // nullopt when the budget is spent.
    core::Result<std::optional<bool>> fails(const std::vector<std::size_t>& subset) {
        using R = core::Result<std::optional<bool>>;
        const auto key = key_of(subset);
        if (const auto found = cache_.find(key); found != cache_.end()) {
            return R::success(found->second);
        }
        if (tests_ >= max_tests_) return R::success(std::nullopt);
        ++tests_;
        auto result = test_(build(failing_, deviations_, subset));
        if (!result) return R::failure(result.error());
        cache_.emplace(key, result.value());
        return R::success(result.value());
    }

    [[nodiscard]] std::size_t tests() const noexcept { return tests_; }
    [[nodiscard]] const std::vector<Deviation>& deviations() const noexcept { return deviations_; }

private:
    const AssetRecipe& failing_;
    std::vector<Deviation> deviations_;
    const RecipeFailureTest& test_;
    std::size_t max_tests_;
    std::size_t tests_ = 0U;
    std::map<std::string, bool> cache_;
};

std::vector<std::vector<std::size_t>> chunks(const std::vector<std::size_t>& set, std::size_t n) {
    std::vector<std::vector<std::size_t>> parts;
    std::size_t start = 0U;
    for (std::size_t part = 0U; part < n; ++part) {
        const std::size_t end = start + (set.size() - start) / (n - part);
        parts.emplace_back(set.begin() + static_cast<std::ptrdiff_t>(start),
                           set.begin() + static_cast<std::ptrdiff_t>(end));
        start = end;
    }
    return parts;
}

std::vector<std::size_t> without(const std::vector<std::size_t>& set,
                                 const std::vector<std::size_t>& part) {
    std::vector<std::size_t> rest;
    std::set_difference(set.begin(), set.end(), part.begin(), part.end(), std::back_inserter(rest));
    return rest;
}

} // namespace

core::Result<RecipeMinimization> minimize_failing_recipe(
    const GeneratorDescriptor& descriptor,
    const AssetRecipe& failing,
    const RecipeFailureTest& still_fails,
    std::size_t max_tests) {
    using R = core::Result<RecipeMinimization>;
    if (!still_fails) return R::failure(core::Diagnostic(core::ErrorCode::invalid_argument,
                                                         "minimization needs a failure test"));
    if (max_tests == 0U) {
        return R::failure(core::Diagnostic(core::ErrorCode::invalid_argument,
                                           "minimization needs a positive test budget"));
    }
    if (auto resolved = resolve_recipe(descriptor, failing); !resolved) {
        return R::failure(resolved.error());
    }

    std::vector<Deviation> deviations;
    for (const auto& [name, value] : failing.numbers) {
        const auto* declaration = descriptor.find(name);
        if (declaration != nullptr && value != declaration->default_number) {
            deviations.push_back({Deviation::Kind::number, name, value, {}, 0U});
        }
    }
    for (const auto& [name, value] : failing.choices) {
        const auto* declaration = descriptor.find(name);
        if (declaration != nullptr && value != declaration->default_choice) {
            deviations.push_back({Deviation::Kind::choice, name, 0.0, value, 0U});
        }
    }
    if (failing.seed != 0U) deviations.push_back({Deviation::Kind::seed, "seed", 0.0, {}, failing.seed});

    RecipeMinimization minimization;
    minimization.original_deviations = deviations.size();
    Search search(failing, std::move(deviations), still_fails, max_tests);

    std::vector<std::size_t> current(minimization.original_deviations);
    for (std::size_t index = 0U; index < current.size(); ++index) current[index] = index;

    auto whole = search.fails(current);
    if (!whole) return R::failure(whole.error());
    if (!whole.value().value_or(false)) {
        return R::failure(core::Diagnostic(core::ErrorCode::invalid_argument,
                                           "the recipe does not show the failure"));
    }

    bool budget_spent = false;
    auto settle = [&](const std::vector<std::size_t>& subset) -> core::Result<bool> {
        auto result = search.fails(subset);
        if (!result) return core::Result<bool>::failure(result.error());
        if (!result.value()) {
            budget_spent = true;
            return core::Result<bool>::success(false);
        }
        return core::Result<bool>::success(*result.value());
    };

    auto empty = settle({});
    if (!empty) return R::failure(empty.error());
    if (empty.value()) current.clear();

    std::size_t n = 2U;
    while (current.size() >= 2U && !budget_spent) {
        n = std::min(n, current.size());
        const auto parts = chunks(current, n);
        bool reduced = false;
        for (const auto& part : parts) {
            auto result = settle(part);
            if (!result) return R::failure(result.error());
            if (budget_spent) break;
            if (result.value()) {
                current = part;
                n = 2U;
                reduced = true;
                break;
            }
        }
        if (!reduced && !budget_spent && n > 2U) {
            for (const auto& part : parts) {
                const auto rest = without(current, part);
                auto result = settle(rest);
                if (!result) return R::failure(result.error());
                if (budget_spent) break;
                if (result.value()) {
                    current = rest;
                    n = std::max<std::size_t>(n - 1U, 2U);
                    reduced = true;
                    break;
                }
            }
        }
        if (reduced || budget_spent) continue;
        if (n >= current.size()) break;
        n = std::min(n * 2U, current.size());
    }

    minimization.recipe = build(failing, search.deviations(), current);
    for (const auto index : current) minimization.deviations.push_back(search.deviations()[index].name);
    std::sort(minimization.deviations.begin(), minimization.deviations.end());
    minimization.tests = search.tests();
    minimization.complete = !budget_spent;
    return R::success(std::move(minimization));
}

RecipeFailureTest generation_failure_test(
    ProceduralGeneratorProvider& provider,
    std::string message_contains,
    GenerationLimits limits) {
    return [&provider, message_contains = std::move(message_contains),
            limits](const AssetRecipe& recipe) -> core::Result<bool> {
        auto asset = generate_asset(provider, recipe, limits);
        if (asset) return core::Result<bool>::success(false);
        const bool matches = message_contains.empty() ||
                             asset.error().message.find(message_contains) != std::string::npos;
        return core::Result<bool>::success(matches);
    };
}

RecipeFailureTest inspection_failure_test(
    ProceduralGeneratorProvider& provider,
    InspectionRequirements requirements,
    GenerationLimits limits) {
    return [&provider, requirements = std::move(requirements),
            limits](const AssetRecipe& recipe) -> core::Result<bool> {
        auto asset = generate_asset(provider, recipe, limits);
        if (!asset) return core::Result<bool>::success(false);
        auto report = inspect_generated_asset(requirements, asset.value(), limits);
        if (!report) return core::Result<bool>::failure(report.error());
        return core::Result<bool>::success(report.value().summary ==
                                           InspectionSummary::out_of_tolerance);
    };
}

} // namespace carto::procedural
