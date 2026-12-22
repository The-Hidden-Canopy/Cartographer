#pragma once

#include <carto/procedural/asset.hpp>
#include <carto/procedural/inspection.hpp>
#include <carto/procedural/recipe.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace carto::procedural {

// Replayable journals of recipe edits.
//
// When an agent (or a person) works on an asset by editing its recipe one
// value at a time, record_recipe_journal applies each edit, runs checked
// generation and, when requirements are given, inspection, and records the
// canonical recipe digest, output digest and inspection summary each edit
// produced. The journal has a canonical text form.
//
// replay_recipe_journal starts again from the journal's first recipe,
// applies the same edits with the same provider and reports the first step
// whose recipe digest, output digest or summary differs from the record.
// A divergence is a finding, not an error: it means the provider, the
// requirements or the journal changed since recording. Replay never
// trusts the recorded digests; it recomputes every one.

enum class RecipeEditKind : std::uint8_t {
    set_number,
    set_choice,
    reset,     // the parameter goes back to its default
    set_seed,
};

[[nodiscard]] std::string_view recipe_edit_kind_name(RecipeEditKind kind) noexcept;

struct RecipeEdit {
    RecipeEditKind kind = RecipeEditKind::set_number;
    std::string parameter;  // unused for set_seed
    double number = 0.0;
    std::string choice;
    std::uint64_t seed = 0U;

    [[nodiscard]] static RecipeEdit set_number(std::string parameter, double value);
    [[nodiscard]] static RecipeEdit set_choice(std::string parameter, std::string value);
    [[nodiscard]] static RecipeEdit reset(std::string parameter);
    [[nodiscard]] static RecipeEdit set_seed(std::uint64_t value);

    // Applies the edit to a recipe; the generator still checks the result.
    [[nodiscard]] core::Result<void> apply(AssetRecipe& recipe) const;
};

struct RecipeJournalStep {
    RecipeEdit edit;
    assets::Sha256Digest recipe_digest;
    assets::Sha256Digest output_digest;
    std::optional<InspectionSummary> summary;  // present when inspected
};

struct RecipeJournal {
    static constexpr std::size_t kMaxSteps = 4096U;
    static constexpr std::size_t kMaxSerializedBytes = 4U * 1024U * 1024U;

    std::string actor;  // a recipe token naming who made the edits
    AssetRecipe start;
    std::vector<RecipeJournalStep> steps;

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] core::Result<std::string> serialize() const;
    [[nodiscard]] static core::Result<RecipeJournal> deserialize(std::string_view text);
    [[nodiscard]] core::Result<assets::Sha256Digest> digest() const;
};

// Records the edits in order. Any step that fails generation or inspection
// stops recording and is returned as an error naming the step.
[[nodiscard]] core::Result<RecipeJournal> record_recipe_journal(
    ProceduralGeneratorProvider& provider,
    std::string actor,
    const AssetRecipe& start,
    const std::vector<RecipeEdit>& edits,
    const InspectionRequirements* requirements = nullptr,
    const GenerationLimits& limits = {});

struct RecipeReplay {
    std::size_t matched_steps = 0U;
    // Index of the first step that differs, or that could not be replayed.
    std::optional<std::size_t> divergence;
    std::string divergence_reason;
    AssetRecipe final_recipe;  // after the last matched step

    [[nodiscard]] bool reproduced() const noexcept { return !divergence; }
};

// Requirements must be given exactly when the journal recorded summaries.
[[nodiscard]] core::Result<RecipeReplay> replay_recipe_journal(
    ProceduralGeneratorProvider& provider,
    const RecipeJournal& journal,
    const InspectionRequirements* requirements = nullptr,
    const GenerationLimits& limits = {});

} // namespace carto::procedural
