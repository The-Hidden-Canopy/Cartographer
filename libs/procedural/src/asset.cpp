#include <carto/procedural/asset.hpp>

#include <bit>
#include <cstring>
#include <utility>
#include <vector>

namespace carto::procedural {
namespace {

constexpr std::string_view kMeshDigestDomain = "carto.procedural.mesh.v1";

void put_u64(std::vector<std::uint8_t>& bytes, std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void put_double(std::vector<std::uint8_t>& bytes, double value) {
    put_u64(bytes, std::bit_cast<std::uint64_t>(value == 0.0 ? 0.0 : value));
}

void put_vec(std::vector<std::uint8_t>& bytes, const core::Vec3d& value) {
    put_double(bytes, value.x);
    put_double(bytes, value.y);
    put_double(bytes, value.z);
}

const GeneratorDescriptor* find_descriptor(
    const std::vector<GeneratorDescriptor>& descriptors,
    const AssetRecipe& recipe) {
    for (const auto& descriptor : descriptors) {
        if (descriptor.id == recipe.generator && descriptor.version == recipe.version) {
            return &descriptor;
        }
    }
    return nullptr;
}

} // namespace

assets::Sha256Digest generated_mesh_digest(
    const assets::Sha256Digest& recipe_digest,
    const GeneratedMesh& mesh) {
    std::vector<std::uint8_t> bytes(kMeshDigestDomain.begin(), kMeshDigestDomain.end());
    bytes.insert(bytes.end(), recipe_digest.bytes.begin(), recipe_digest.bytes.end());
    put_u64(bytes, mesh.positions.size());
    for (const auto& p : mesh.positions) put_vec(bytes, p);
    put_u64(bytes, mesh.triangles.size());
    for (const auto& t : mesh.triangles) {
        for (const auto index : t) put_u64(bytes, index);
    }
    put_u64(bytes, mesh.colors.size());
    for (const auto& c : mesh.colors) put_vec(bytes, c);
    return assets::sha256(bytes);
}

core::Result<GeneratedAsset> generate_asset(
    ProceduralGeneratorProvider& provider,
    const AssetRecipe& recipe,
    const GenerationLimits& limits) {
    using R = core::Result<GeneratedAsset>;
    if (auto result = recipe.validate(); !result) return R::failure(result.error());
    const auto descriptors = provider.descriptors();
    const auto* descriptor = find_descriptor(descriptors, recipe);
    if (descriptor == nullptr) {
        return R::failure(core::Diagnostic(core::ErrorCode::not_found,
                                           "provider has no generator for this recipe")
                              .with_context(recipe.generator + " v" +
                                            std::to_string(recipe.version)));
    }
    auto canonical = canonical_recipe(*descriptor, recipe);
    if (!canonical) return R::failure(canonical.error());
    auto resolved = resolve_recipe(*descriptor, canonical.value());
    if (!resolved) return R::failure(resolved.error());
    auto recipe_digest = canonical.value().digest();
    if (!recipe_digest) return R::failure(recipe_digest.error());

    auto generated = provider.generate(*descriptor, resolved.value());
    if (!generated) {
        return R::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                                           "generator failed: " + generated.error().message)
                              .with_context(std::string(provider.provider_id())));
    }
    auto measurement = measure_mesh(generated.value(), limits);
    if (!measurement) {
        return R::failure(measurement.error().with_context(std::string(provider.provider_id())));
    }
    if (descriptor->produces_closed_surfaces && !measurement.value().closed) {
        return R::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                                           "generator promised a closed surface but returned "
                                           "an open or inconsistently wound one")
                              .with_context(descriptor->id));
    }

    GeneratedAsset asset;
    asset.mesh = std::move(generated.value());
    asset.receipt.provider_id = std::string(provider.provider_id());
    asset.receipt.generator = descriptor->id;
    asset.receipt.version = descriptor->version;
    asset.receipt.recipe_digest = recipe_digest.value();
    asset.receipt.output_digest = generated_mesh_digest(recipe_digest.value(), asset.mesh);
    asset.receipt.measurement = measurement.value();
    return R::success(std::move(asset));
}

core::Result<void> validate_generated_asset(
    const GeneratedAsset& asset,
    const AssetRecipe& canonical) {
    auto digest = canonical.digest();
    if (!digest) return core::Result<void>::failure(digest.error());
    if (asset.receipt.generator != canonical.generator ||
        asset.receipt.version != canonical.version ||
        asset.receipt.recipe_digest != digest.value()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data, "generated asset was made from another recipe"));
    }
    if (asset.receipt.output_digest != generated_mesh_digest(digest.value(), asset.mesh)) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed, "generated asset mesh does not match its receipt"));
    }
    return core::Result<void>::success();
}

eval::NodeTypeDefinition generator_node_type(const GeneratorDescriptor& descriptor) {
    eval::NodeTypeDefinition definition;
    definition.id = eval::NodeTypeId{
        "procedural." + descriptor.id + ".v" + std::to_string(descriptor.version)};
    definition.ports.push_back(eval::PortDescriptor{
        eval::PortId{std::string(kGeneratorMeshPort)},
        eval::PortDirection::output,
        eval::ValueKind::evaluated_mesh});
    return definition;
}

core::Result<eval::NodeId> add_recipe_node(
    eval::EvaluationGraph& graph,
    const GeneratorDescriptor& descriptor,
    const AssetRecipe& recipe) {
    using R = core::Result<eval::NodeId>;
    auto canonical = canonical_recipe(descriptor, recipe);
    if (!canonical) return R::failure(canonical.error());
    auto digest = canonical.value().digest();
    if (!digest) return R::failure(digest.error());
    auto definition = generator_node_type(descriptor);
    const auto type = definition.id;
    if (const auto* existing = graph.find_type(type); existing == nullptr) {
        if (auto result = graph.register_type(std::move(definition)); !result) {
            return R::failure(result.error());
        }
    } else if (existing->ports.size() != definition.ports.size() ||
               existing->ports.front().id != definition.ports.front().id ||
               existing->ports.front().value_kind != definition.ports.front().value_kind) {
        return R::failure(core::Diagnostic(core::ErrorCode::invalid_state,
                                           "graph already has a different node type of this name")
                              .with_context(type.value));
    }
    return graph.create_node(type, digest.value().hex());
}

void GeneratedAssetSlot::store(GeneratedAsset asset) {
    std::lock_guard lock(mutex_);
    asset_ = std::move(asset);
}

std::optional<GeneratedAsset> GeneratedAssetSlot::take() {
    std::lock_guard lock(mutex_);
    auto asset = std::move(asset_);
    asset_.reset();
    return asset;
}

eval::EvaluationFunction make_generation_function(
    ProceduralGeneratorProvider& provider,
    AssetRecipe recipe,
    std::shared_ptr<GeneratedAssetSlot> slot,
    GenerationLimits limits) {
    return [&provider, recipe = std::move(recipe), slot = std::move(slot), limits]()
               -> core::Result<eval::EvaluationCacheValue> {
        auto asset = generate_asset(provider, recipe, limits);
        if (!asset) return core::Result<eval::EvaluationCacheValue>::failure(asset.error());
        eval::EvaluationCacheValue value{asset.value().receipt.output_digest.hex()};
        if (slot) slot->store(std::move(asset.value()));
        return core::Result<eval::EvaluationCacheValue>::success(std::move(value));
    };
}

} // namespace carto::procedural
