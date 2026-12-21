#include <carto/assets/blob_store.hpp>
#include <carto/core/revision.hpp>
#include <carto/production/recipe.hpp>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// Recipe version 1 stores artifact kinds as integers. These public values are
// durable even if the enum declaration is reorganized in the future.
static_assert(static_cast<unsigned>(carto::production::ArtifactKind::cloth_rest_pose) == 6U);
static_assert(static_cast<unsigned>(carto::production::ArtifactKind::cloth_simulation) == 7U);

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

carto::assets::Sha256Digest digest(std::string_view value) {
    return carto::assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(value.data()), value.size()});
}

using namespace carto;

production::DestinationCapabilityProfile make_profile() {
    production::DestinationCapabilityProfile profile;
    profile.identity = "consumer.destination.handheld.v1";
    profile.profile_revision = core::Revision{2U};
    profile.capabilities.push_back(production::DestinationCapability{
        "destination.artifact.material-package",
        production::PreparedCapabilityEvidence::native_realization,
        "native material graph realized on device"});
    profile.capabilities.push_back(production::DestinationCapability{
        "destination.artifact.render-mesh",
        production::PreparedCapabilityEvidence::runtime_validated,
        "render mesh path validated on device"});
    require(static_cast<bool>(profile.validate()), "fixture profile validates");
    return profile;
}

production::AuthoritativeSource make_source(std::string identity) {
    production::AuthoritativeSource source;
    source.identity = std::move(identity);
    source.revision = core::Revision{4U};
    source.content_digest = digest("content-" + source.identity);
    return source;
}

production::RecipeProductRequest make_request(
    production::ArtifactKind kind,
    std::string algorithm,
    std::string representation,
    bool required = true) {
    production::RecipeProductRequest request;
    request.kind = kind;
    request.algorithm = std::move(algorithm);
    request.settings_digest = digest("settings-" + request.algorithm);
    request.representation_kind = std::move(representation);
    request.required = required;
    return request;
}

production::ProductionRecipe make_recipe(
    const assets::Sha256Digest& profile_digest) {
    production::ProductionRecipe recipe;
    recipe.identity = "recipe.camp-outpost.v1";
    recipe.source_namespace = "torture.world";
    recipe.source_revision = core::Revision{4U};
    recipe.scope.kind = production::PreparationScopeKind::scene;
    recipe.scope.expected_source_revision = core::Revision{4U};
    recipe.sources.push_back(make_source("source.mesh.a"));
    recipe.sources.push_back(make_source("source.mesh.b"));
    // Product requests are canonically sorted by (kind, algorithm, settings).
    recipe.products.push_back(make_request(production::ArtifactKind::material_package,
        "cook.material-v1", ""));
    recipe.products.push_back(make_request(production::ArtifactKind::render_mesh,
        "cook.static-v1", "lod0"));
    recipe.destination_profile_identity = "consumer.destination.handheld.v1";
    recipe.destination_profile_digest = profile_digest;
    recipe.budget_policy_digest = digest("budget-policy-v1");
    recipe.form = production::ExecutionForm::cached;
    recipe.platform_profile = "handheld.d3d12";
    require(static_cast<bool>(recipe.validate()), "fixture recipe validates");
    return recipe;
}

void recipe_round_trips_with_stable_digest() {
    const auto profile = make_profile();
    const auto profile_digest = profile.canonical_digest();
    require(static_cast<bool>(profile_digest), "fixture profile digest computes");
    const auto recipe = make_recipe(profile_digest.value());

    const std::string encoded = recipe.serialize();
    const auto reopened = production::ProductionRecipe::deserialize(encoded);
    require(reopened && reopened.value().serialize() == encoded,
        "production recipe survives deterministic round trip");
    const auto first = recipe.canonical_digest();
    const auto second = reopened.value().canonical_digest();
    require(first && second && first.value() == second.value(),
        "production recipe identity survives reopen");

    auto rebuilt = make_recipe(profile_digest.value());
    require(rebuilt.canonical_digest() && first &&
            rebuilt.canonical_digest().value() == first.value(),
        "identically constructed recipes share one digest");
    rebuilt.budget_policy_digest = digest("budget-policy-v2");
    const auto changed = rebuilt.canonical_digest();
    require(changed && first && changed.value() != first.value(),
        "budget policy drift changes the recipe digest");
}

void expansion_is_deterministic_and_complete() {
    const auto profile = make_profile();
    const auto profile_digest = profile.canonical_digest();
    require(static_cast<bool>(profile_digest), "fixture profile digest computes");
    const auto recipe = make_recipe(profile_digest.value());

    const auto first = production::expand_production_recipe(recipe, profile);
    const auto second = production::expand_production_recipe(recipe, profile);
    require(first && second && first.value().size() == 4U && second.value().size() == 4U,
        "two sources crossed with two product requests expand to four cook keys");
    require(first.value().size() == second.value().size() &&
            std::equal(first.value().begin(), first.value().end(), second.value().begin(),
                [](const production::ProductionCookKey& left,
                    const production::ProductionCookKey& right) {
                    return left.canonical() == right.canonical();
                }),
        "identical demand expands to identical cache identities");

    // Canonical ordering: source identity first, then artifact kind name.
    require(first.value()[0].source.identity == "source.mesh.a" &&
            first.value()[0].kind == production::ArtifactKind::material_package &&
            first.value()[1].source.identity == "source.mesh.a" &&
            first.value()[1].kind == production::ArtifactKind::render_mesh &&
            first.value()[2].source.identity == "source.mesh.b" &&
            first.value()[2].kind == production::ArtifactKind::material_package &&
            first.value()[3].source.identity == "source.mesh.b" &&
            first.value()[3].kind == production::ArtifactKind::render_mesh,
        "expansion order is canonical and deterministic");
    for (const auto& key : first.value()) {
        require(static_cast<bool>(key.validate()),
            "every expanded cook key validates");
    }
    require(first.value()[1].representation_kind == "lod0" &&
            first.value()[1].platform_profile == "handheld.d3d12" &&
            first.value()[1].form == production::ExecutionForm::cached,
        "expansion carries the recipe's representation, platform, and form");
    require(first.value()[0].canonical() < first.value()[1].canonical() &&
            first.value()[1].canonical() < first.value()[2].canonical() &&
            first.value()[2].canonical() < first.value()[3].canonical(),
        "cook keys are strictly sorted by canonical form");

    production::DestinationCapabilityProfile other = profile;
    other.identity = "consumer.destination.console.v1";
    require(!production::expand_production_recipe(recipe, other),
        "a destination whose digest differs from the recipe binding is stale");
}

void unsupported_capabilities_refuse_or_skip() {
    const auto profile = make_profile();
    const auto profile_digest = profile.canonical_digest();
    require(static_cast<bool>(profile_digest), "fixture profile digest computes");

    // Required demand the destination cannot meet refuses the expansion.
    auto refusing = make_recipe(profile_digest.value());
    refusing.products.push_back(make_request(
        production::ArtifactKind::publication_package, "cook.package-v1", ""));
    std::sort(refusing.products.begin(), refusing.products.end(),
        [](const auto& left, const auto& right) {
            return left.canonical() < right.canonical();
        });
    const auto refused = production::expand_production_recipe(refusing, profile);
    require(!refused && refused.error().code == core::ErrorCode::unsupported,
        "a required unsupported capability refuses with explicit evidence");

    // Optional demand the destination cannot meet is skipped, not fatal.
    auto skipping = make_recipe(profile_digest.value());
    skipping.products.push_back(make_request(
        production::ArtifactKind::evidence_bundle, "cook.evidence-v1", "",
        false));
    std::sort(skipping.products.begin(), skipping.products.end(),
        [](const auto& left, const auto& right) {
            return left.canonical() < right.canonical();
        });
    const auto skipped = production::expand_production_recipe(skipping, profile);
    require(skipped && skipped.value().size() == 4U,
        "an optional unsupported capability is skipped while demand proceeds");
    require(std::none_of(skipped.value().begin(), skipped.value().end(),
            [](const production::ProductionCookKey& key) {
                return key.kind == production::ArtifactKind::evidence_bundle;
            }),
        "skipped capabilities never produce cook keys");

    require(production::artifact_capability_feature(production::ArtifactKind::render_mesh) ==
            "destination.artifact.render-mesh",
        "capability feature names are deterministic per artifact kind");

    auto baking = make_recipe(profile_digest.value());
    baking.products.push_back(make_request(
        production::ArtifactKind::baked_texture, "carto.bake.cpu.v1", "normal", false));
    baking.products.push_back(make_request(
        production::ArtifactKind::cloth_rest_pose, "carto.prepared.receipt.v1",
        "prepared-receipt", false));
    baking.products.push_back(make_request(
        production::ArtifactKind::cloth_simulation, "carto.cloth.cpu.xpbd-reference.v5",
        "cloth-simulation", false));
    std::sort(baking.products.begin(), baking.products.end(),
        [](const auto& left, const auto& right) {
            return left.canonical() < right.canonical();
        });
    const auto reopened_baking = production::ProductionRecipe::deserialize(baking.serialize());
    require(reopened_baking && reopened_baking.value().products.size() == 5U &&
            std::any_of(reopened_baking.value().products.begin(),
                reopened_baking.value().products.end(), [](const auto& product) {
                    return product.kind == production::ArtifactKind::baked_texture;
                }),
        "baked-texture and receipt demand survive production recipe serialization");
    require(std::any_of(reopened_baking.value().products.begin(),
            reopened_baking.value().products.end(), [](const auto& product) {
                return product.kind == production::ArtifactKind::cloth_rest_pose;
            }) && production::artifact_capability_feature(
                production::ArtifactKind::cloth_rest_pose) ==
                "destination.artifact.cloth-rest-pose",
        "opaque prepared-product receipt demand survives recipe serialization");
    require(std::any_of(reopened_baking.value().products.begin(),
            reopened_baking.value().products.end(), [](const auto& product) {
                return product.kind == production::ArtifactKind::cloth_simulation;
            }) && production::artifact_capability_feature(
                production::ArtifactKind::cloth_simulation) ==
                "destination.artifact.cloth-simulation",
        "cloth simulation demand survives recipe serialization with a distinct capability");
    require(production::artifact_capability_feature(production::ArtifactKind::baked_texture) ==
            "destination.artifact.baked-texture",
        "baked-texture demand maps to its destination capability");
    const auto skipped_baking = production::expand_production_recipe(baking, profile);
    require(skipped_baking && skipped_baking.value().size() == 4U,
        "optional bake demand is skipped when the destination has no bake capability");
}

void hostile_recipes_fail_closed() {
    const auto profile = make_profile();
    const auto profile_digest = profile.canonical_digest();
    require(static_cast<bool>(profile_digest), "fixture profile digest computes");
    const auto recipe = make_recipe(profile_digest.value());
    const std::string encoded = recipe.serialize();

    std::string future = encoded;
    future.replace(0U, std::string{"CARTOGRAPHER_PRODUCTION_RECIPE 2"}.size(),
        "CARTOGRAPHER_PRODUCTION_RECIPE 99");
    require(!production::ProductionRecipe::deserialize(future),
        "future recipe versions fail precisely");
    require(!production::ProductionRecipe::deserialize(encoded + "trailing"),
        "recipe parser rejects trailing data");
    require(!production::ProductionRecipe::deserialize(
                "CARTOGRAPHER_PRODUCTION_RECIPE 1\n"
                "IDENTITY \"recipe.camp-outpost.v1\"\n"
                "SOURCE \"torture.world\" 4\n"
                "SCOPE 3 4 0 0\n"
                "PROFILE \"consumer.destination.handheld.v1\" 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
                "BUDGET 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
                "FORM 1\n"
                "PLATFORM \"handheld.d3d12\"\n"
                "SOURCES 4097\n"),
        "hostile source counts are rejected before allocation");

    auto duplicate_product = recipe;
    duplicate_product.products.push_back(duplicate_product.products.front());
    require(!duplicate_product.validate(),
        "duplicate product requests fail closed");
    auto conflicting_product = recipe;
    // Same kind, algorithm, settings, and representation: identical canonical
    // demand that only differs in its required flag.
    conflicting_product.products.push_back(production::RecipeProductRequest{
        production::ArtifactKind::render_mesh, "cook.static-v1",
        digest("settings-cook.static-v1"), "lod0", false});
    require(!conflicting_product.validate(),
        "requests that collide under canonical ordering fail closed");
    auto unsorted_sources = recipe;
    std::swap(unsorted_sources.sources.front(), unsorted_sources.sources.back());
    require(!unsorted_sources.validate(),
        "unsorted sources fail closed");
    auto zero_budget = recipe;
    zero_budget.budget_policy_digest = {};
    require(!zero_budget.validate(),
        "a recipe must bind a non-zero budget policy digest");
    auto bad_scope = recipe;
    bad_scope.scope.asset_ids = {11U, 12U};
    require(!bad_scope.validate(),
        "a scene scope cannot carry a mutable selection");
    require(!production::expand_production_recipe(zero_budget, profile),
        "invalid recipes fail closed before expansion");
}

} // namespace

namespace {

std::string replace_all(std::string text, std::string_view from, std::string_view to) {
    std::size_t at = 0U;
    while ((at = text.find(from, at)) != std::string::npos) {
        text.replace(at, from.size(), to);
        at += to.size();
    }
    return text;
}

// Rewrites a current recipe as version-1 text, with each kind name replaced by
// the integer that the given table assigns to it.
std::string as_version_1(
    const std::string& current,
    const std::vector<std::pair<std::string_view, unsigned>>& kinds) {
    std::string text = current;
    const std::string header = "CARTOGRAPHER_PRODUCTION_RECIPE 2\n";
    require(text.rfind(header, 0U) == 0U, "current recipes carry the version-2 header");
    text.replace(0U, header.size(), "CARTOGRAPHER_PRODUCTION_RECIPE 1\n");
    for (const auto& [name, value] : kinds) {
        text = replace_all(std::move(text), "PRODUCT " + std::string(name) + " ",
            "PRODUCT " + std::to_string(value) + " ");
    }
    return text;
}

const std::vector<std::pair<std::string_view, unsigned>> kPublicV1Kinds = {
    {"render-mesh", 0U}, {"material-package", 1U}, {"residency-page", 2U},
    {"publication-package", 3U}, {"evidence-bundle", 4U}, {"baked-texture", 5U},
    {"cloth-rest-pose", 6U}, {"cloth-simulation", 7U}};

void version_1_recipes_read_and_migrate_explicitly() {
    const auto profile = make_profile();
    const auto profile_digest = profile.canonical_digest();
    require(static_cast<bool>(profile_digest), "fixture profile digest computes");
    auto recipe = make_recipe(profile_digest.value());
    recipe.products.push_back(make_request(
        production::ArtifactKind::cloth_rest_pose, "carto.cloth.rest-pose-bake.v1",
        "prepared-receipt", false));
    recipe.products.push_back(make_request(
        production::ArtifactKind::cloth_simulation, "carto.cloth.cpu.xpbd-reference.v5",
        "cloth-simulation", false));
    std::sort(recipe.products.begin(), recipe.products.end(),
        [](const auto& left, const auto& right) {
            return left.canonical() < right.canonical();
        });
    const std::string current = recipe.serialize();
    require(current.find("PRODUCT cloth-rest-pose ") != std::string::npos &&
            current.find("PRODUCT cloth-simulation ") != std::string::npos,
        "version-2 recipes name artifact kinds instead of numbering them");

    const std::string legacy = as_version_1(current, kPublicV1Kinds);
    require(legacy.find("PRODUCT 6 ") != std::string::npos &&
            legacy.find("PRODUCT 7 ") != std::string::npos,
        "fixture produces public version-1 integers");
    const auto opened = production::ProductionRecipe::deserialize(legacy);
    require(opened && opened.value().serialize() == current,
        "public version-1 recipes still open and re-save as version 2");
    const auto migrated_public = production::ProductionRecipe::migrate_v1(
        legacy, production::RecipeV1KindOrder::public_v1);
    require(migrated_public && migrated_public.value().serialize() == current,
        "explicit public migration matches the default reader");

    const auto migrated_old = production::ProductionRecipe::migrate_v1(
        legacy, production::RecipeV1KindOrder::pre_consolidation);
    require(static_cast<bool>(migrated_old), "pre-consolidation migration succeeds");
    const auto find_algorithm = [&](production::ArtifactKind kind) {
        for (const auto& product : migrated_old.value().products) {
            if (product.kind == kind) return product.algorithm;
        }
        return std::string{};
    };
    require(find_algorithm(production::ArtifactKind::cloth_simulation) ==
                "carto.cloth.rest-pose-bake.v1" &&
            find_algorithm(production::ArtifactKind::cloth_rest_pose) ==
                "carto.cloth.cpu.xpbd-reference.v5",
        "pre-consolidation migration swaps the two cloth integers");
    require(static_cast<bool>(migrated_old.value().canonical_digest()),
        "a migrated recipe validates after re-sorting its products");

    const std::string unknown_kind = replace_all(legacy, "PRODUCT 6 ", "PRODUCT 8 ");
    require(!production::ProductionRecipe::deserialize(unknown_kind) &&
            !production::ProductionRecipe::migrate_v1(
                unknown_kind, production::RecipeV1KindOrder::pre_consolidation),
        "version-1 kinds this build cannot name are refused");
    require(!production::ProductionRecipe::migrate_v1(
                current, production::RecipeV1KindOrder::public_v1),
        "only version-1 text can be migrated");
    require(!production::ProductionRecipe::deserialize(
                replace_all(current, "PRODUCT cloth-rest-pose ", "PRODUCT 6 ")),
        "version-2 recipes refuse integer kinds");
    require(!production::ProductionRecipe::deserialize(
                replace_all(current, "PRODUCT cloth-rest-pose ", "PRODUCT cloth-future ")),
        "version-2 recipes refuse unknown kind names");
}

} // namespace

int main() {
    recipe_round_trips_with_stable_digest();
    expansion_is_deterministic_and_complete();
    unsupported_capabilities_refuse_or_skip();
    hostile_recipes_fail_closed();
    version_1_recipes_read_and_migrate_explicitly();
    std::cout << "production recipe tests passed\n";
    return EXIT_SUCCESS;
}
