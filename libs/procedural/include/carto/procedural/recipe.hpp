#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/procedural/generator.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace carto::procedural {

inline constexpr std::string_view kAssetRecipeMediaType =
    "application/vnd.cartographer.asset-recipe+text;v=1";

// A user-editable asset recipe: which generator, which version, the values
// the user set and the seed. Unset parameters take the generator's defaults
// when resolved. serialize() is canonical, so equal recipes have equal bytes
// and equal digests.
struct AssetRecipe {
    static constexpr std::size_t kMaxValues = 128U;
    static constexpr std::size_t kMaxSerializedBytes = 65'536U;

    std::string generator;
    std::uint32_t version = 1U;
    std::uint64_t seed = 0U;
    std::map<std::string, double, std::less<>> numbers;
    std::map<std::string, std::string, std::less<>> choices;

    // Checks the recipe's own shape, not its fit to a generator.
    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] core::Result<std::string> serialize() const;
    [[nodiscard]] static core::Result<AssetRecipe> deserialize(std::string_view text);
    [[nodiscard]] core::Result<assets::Sha256Digest> digest() const;
};

// Checks the recipe names this generator and version, sets only declared
// parameters with the right kind, and keeps every value in range; then
// fills in defaults for the rest.
[[nodiscard]] core::Result<ResolvedParameters> resolve_recipe(
    const GeneratorDescriptor& descriptor,
    const AssetRecipe& recipe);

// The recipe with every parameter set explicitly; its digest is the identity
// of the asset it produces, whatever defaults the user left alone.
[[nodiscard]] core::Result<AssetRecipe> canonical_recipe(
    const GeneratorDescriptor& descriptor,
    const AssetRecipe& recipe);

// The canonical recipe as text, which a project keeps as the source of what
// the recipe made.
[[nodiscard]] core::Result<std::string> canonical_recipe_text(
    const GeneratorDescriptor& descriptor,
    const AssetRecipe& recipe);

// A readable name for what a recipe makes: its first choice that is not the
// map size ("mossy_cobbles" gives "Mossy Cobbles"), else the generator id.
[[nodiscard]] std::string recipe_display_name(
    const GeneratorDescriptor& descriptor,
    const AssetRecipe& recipe);

} // namespace carto::procedural
