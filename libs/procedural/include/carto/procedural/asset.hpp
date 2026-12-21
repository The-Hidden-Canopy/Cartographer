#pragma once

#include <carto/eval/graph.hpp>
#include <carto/eval/scheduler.hpp>
#include <carto/procedural/recipe.hpp>

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace carto::procedural {

struct GeneratedAssetReceipt {
    std::string provider_id;
    std::string generator;
    std::uint32_t version = 1U;
    // Digest of the canonical recipe (every parameter set explicitly).
    assets::Sha256Digest recipe_digest;
    // Digest of the mesh, bound to the recipe digest.
    assets::Sha256Digest output_digest;
    MeshMeasurement measurement;
};

struct GeneratedAsset {
    GeneratedMesh mesh;
    GeneratedAssetReceipt receipt;
};

// Digest of a generated mesh, bound to its recipe.
[[nodiscard]] assets::Sha256Digest generated_mesh_digest(
    const assets::Sha256Digest& recipe_digest,
    const GeneratedMesh& mesh);

// Checked generation. Finds the provider's descriptor for the recipe,
// validates and resolves the recipe, runs the provider, checks and measures
// the mesh, refuses an open surface from a generator that promised closed
// ones, and returns the mesh with a receipt. Fails closed at every step.
[[nodiscard]] core::Result<GeneratedAsset> generate_asset(
    ProceduralGeneratorProvider& provider,
    const AssetRecipe& recipe,
    const GenerationLimits& limits = {});

// Admits a receipt only when its digests match the canonical recipe and the
// mesh it claims to describe.
[[nodiscard]] core::Result<void> validate_generated_asset(
    const GeneratedAsset& asset,
    const AssetRecipe& canonical);

// ---- Evaluation graph bridge -------------------------------------------

// "procedural.<generator>.v<version>", with one evaluated_mesh output "mesh".
[[nodiscard]] eval::NodeTypeDefinition generator_node_type(
    const GeneratorDescriptor& descriptor);
inline constexpr std::string_view kGeneratorMeshPort = "mesh";

// Registers the generator's node type when the graph lacks it, then adds a
// node whose parameters digest is the canonical recipe digest, so editing a
// recipe value changes the node's parameters and invalidates its dependants.
[[nodiscard]] core::Result<eval::NodeId> add_recipe_node(
    eval::EvaluationGraph& graph,
    const GeneratorDescriptor& descriptor,
    const AssetRecipe& recipe);

// Hands the latest generated asset from a scheduled evaluation to its owner.
class GeneratedAssetSlot {
public:
    void store(GeneratedAsset asset);
    [[nodiscard]] std::optional<GeneratedAsset> take();

private:
    std::mutex mutex_;
    std::optional<GeneratedAsset> asset_;
};

// An evaluation function for EvaluationScheduler. It runs generate_asset,
// stores the asset in `slot` and returns the output digest as the cache
// value. The provider must outlive the scheduled job.
[[nodiscard]] eval::EvaluationFunction make_generation_function(
    ProceduralGeneratorProvider& provider,
    AssetRecipe recipe,
    std::shared_ptr<GeneratedAssetSlot> slot,
    GenerationLimits limits = {});

} // namespace carto::procedural
