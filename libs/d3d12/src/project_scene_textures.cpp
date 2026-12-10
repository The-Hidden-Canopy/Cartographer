#include "scene_material_texture_slots.hpp"
#include "scene_texture_semantics.hpp"

#include <carto/assets/blob_store.hpp>
#include <carto/assets/texture_image_decoder.hpp>
#include <carto/assets/texture_mip.hpp>
#include <carto/d3d12/scene_renderer.hpp>
#include <carto/project/project.hpp>

#include "scene_texture_views.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>

namespace carto::d3d12 {
namespace {

constexpr std::uint64_t kMaxSceneTextureBytes = 512ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxSceneTextures = 1024U;
struct RequestedSceneTexture {
    assets::TextureSemantic semantic = assets::TextureSemantic::data;
    std::set<std::uint16_t> color_views;
    std::set<std::uint16_t> color_views16;
};

core::Diagnostic invalid(std::string message) {
    return {core::ErrorCode::validation_failed, std::move(message)};
}

core::Result<void> collect_material_texture(
    std::map<assets::TextureAssetId, RequestedSceneTexture>& requested,
    const render::TextureRef& reference,
    assets::TextureSemantic semantic,
    std::optional<std::uint16_t> color_view, std::optional<std::uint16_t> color_view16) {
    if (!reference) return core::Result<void>::success();
    const auto [found, inserted] = requested.emplace(reference.asset,
        RequestedSceneTexture{semantic, {}, {}});
    if (!inserted && !detail::scene_texture_semantics_compatible(
            found->second.semantic, semantic)) {
        return core::Result<void>::failure({core::ErrorCode::unsupported,
            "one saved texture asset is used by multiple native material semantics"});
    }
    if (color_view) found->second.color_views.insert(*color_view);
    if (color_view16) found->second.color_views16.insert(*color_view16);
    return core::Result<void>::success();
}

assets::Rgba8MipOptions mip_options(assets::TextureSemantic semantic,
                                   std::optional<std::uint16_t> view) {
    const bool masked = view.value_or(0U) != 0U;
    return {semantic, assets::expected_color_space(semantic), masked,
            masked ? static_cast<std::uint8_t>(*view) : std::uint8_t{128U}, masked};
}

assets::Rgba16MipOptions mip_options16(assets::TextureSemantic semantic,
                                      std::optional<std::uint16_t> view) {
    const auto cutoff = view.value_or(0U);
    return {semantic, assets::expected_color_space(semantic), cutoff, cutoff != 0U};
}

core::Result<std::uint64_t> mip_payload_bytes(
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t max_levels, std::uint32_t bytes_per_texel = 4U) {
    std::uint64_t total = 0U;
    std::uint32_t levels = 0U;
    while (true) {
        const std::uint64_t pixels = static_cast<std::uint64_t>(width) * height;
        if (pixels > (std::numeric_limits<std::uint64_t>::max() - total) / bytes_per_texel) {
            return core::Result<std::uint64_t>::failure(invalid(
                "saved texture mip payload overflows its bounded size"));
        }
        total += pixels * bytes_per_texel;
        if (width == 1U && height == 1U) break;
        if (++levels >= max_levels) {
            return core::Result<std::uint64_t>::failure(invalid(
                "saved texture exceeds the native mip-level bound"));
        }
        width = std::max(1U, width / 2U);
        height = std::max(1U, height / 2U);
    }
    return core::Result<std::uint64_t>::success(total);
}

core::Result<std::vector<std::uint8_t>> read_verified_texture_blob(
    const std::filesystem::path& project_root,
    const project::TextureSourceRecord& source,
    const assets::TextureSourceLimits& limits) {
    using Output = core::Result<std::vector<std::uint8_t>>;
    assets::BlobStore store(project_root / ".carto-assets" / "source-blobs",
        assets::BlobStoreLimits{limits.max_source_bytes, 256U});
    const auto expected_path = store.path_for(source.content_digest);
    std::error_code error;
    const auto stored_path = std::filesystem::canonical(expected_path, error);
    if (error) return Output::failure({core::ErrorCode::not_found,
        "saved material texture bytes are missing from the project asset store"});
    const auto expected_relative = expected_path.lexically_relative(project_root);
    const auto stored_relative = stored_path.lexically_relative(project_root);
    if (stored_path.lexically_normal() != expected_path.lexically_normal() ||
        expected_relative.empty() || expected_relative.is_absolute() ||
        stored_relative.generic_string() != expected_relative.generic_string() ||
        source.relative_locator != expected_relative.generic_string() ||
        std::any_of(stored_relative.begin(), stored_relative.end(),
            [](const auto& component) { return component == ".."; })) {
        return Output::failure(invalid(
            "saved material texture locator is not its project-local content-addressed path"));
    }
    const auto size = std::filesystem::file_size(stored_path, error);
    if (error || size == 0U || size > limits.max_source_bytes) {
        return Output::failure(invalid(
            "saved material texture source is empty, unavailable, or exceeds its byte limit"));
    }
    return store.read(source.content_digest);
}

} // namespace

core::Result<std::vector<SceneRenderTexture>> load_project_scene_textures(
    const std::filesystem::path& project_path,
    const project::ProjectDocument& document) {
    using Output = core::Result<std::vector<SceneRenderTexture>>;
    if (project_path.empty()) {
        return Output::failure({core::ErrorCode::invalid_argument,
            "project texture loading requires the saved project path"});
    }
    if (auto valid = document.validate(); !valid) return Output::failure(valid.error());

    const auto& catalog = document.material_catalog();
    std::map<assets::TextureAssetId, RequestedSceneTexture> requested;
    const auto collect = [&requested, &catalog](const render::StandardMaterial& material)
        -> core::Result<void> {
        for (const auto& slot : detail::kSceneMaterialTextures) {
            const auto& reference = material.*slot.binding;
            std::optional<std::uint16_t> view, view16;
            if (slot.semantic == assets::TextureSemantic::base_color) {
                const auto sampler = catalog.samplers().find(reference.sampler);
                const bool samples_mips = sampler == catalog.samplers().end() || sampler->second.mip != project::SamplerFilter::none;
                view = detail::base_color_view(material, samples_mips);
                view16 = detail::base_color_view(material, samples_mips, true);
            }
            if (auto result = collect_material_texture(
                    requested, reference, slot.semantic, view, view16); !result) {
                return result;
            }
        }
        return core::Result<void>::success();
    };

    std::set<std::uint64_t> visible_mesh_assets;
    std::size_t visible_objects = 0U;
    for (const auto& object : document.scene().objects_sorted()) {
        if (!object.visible || !object.mesh_asset.has_value()) continue;
        if (++visible_objects > 4096U) {
            return Output::failure(invalid(
                "saved scene exceeds 4096 visible mesh objects"));
        }
        visible_mesh_assets.insert(*object.mesh_asset);
    }
    for (const auto& [key, assignment] : catalog.assignments()) {
        if (!visible_mesh_assets.contains(key.mesh_asset)) continue;
        const auto material = catalog.resolve_material(assignment.material, assignment.variant);
        if (!material) return Output::failure(material.error());
        if (auto result = collect(material.value()); !result) {
            return Output::failure(result.error());
        }
    }
    if (requested.size() > kMaxSceneTextures) {
        return Output::failure(invalid("saved scene exceeds 1024 referenced textures"));
    }

    std::error_code error;
    const auto requested_root = project_path.parent_path().empty()
        ? std::filesystem::current_path(error)
        : project_path.parent_path();
    if (error) return Output::failure({core::ErrorCode::io_error,
        "unable to resolve the saved project directory"});
    const auto project_root = std::filesystem::weakly_canonical(requested_root, error);
    if (error || project_root.empty()) {
        return Output::failure({core::ErrorCode::io_error,
            "unable to resolve the saved project directory"});
    }

    assets::TextureSourceLimits limits;
    std::vector<SceneRenderTexture> loaded;
    loaded.reserve(requested.size());
    std::uint64_t aggregate_mip_bytes = 0U;
    for (const auto& [identity, requested_texture] : requested) {
        const auto source = catalog.textures().find(identity);
        if (source == catalog.textures().end()) {
            return Output::failure({core::ErrorCode::not_found,
                "saved material texture has no current project source record"});
        }
        const bool rgba_base_color = source->second.format != assets::TextureSourceFormat::pfm &&
            requested_texture.semantic == assets::TextureSemantic::base_color;
        auto bytes = read_verified_texture_blob(project_root, source->second, limits);
        if (!bytes) return Output::failure(bytes.error().with_context(
            "saved material texture " + std::to_string(identity)));
        const auto inspected = assets::inspect_texture_source(bytes.value(), {}, limits);
        if (!inspected) return Output::failure(inspected.error().with_context(
            "saved material texture container"));
        if (inspected.value().source.digest != source->second.content_digest ||
            inspected.value().format != source->second.format ||
            inspected.value().width != source->second.width ||
            inspected.value().height != source->second.height) {
            return Output::failure({core::ErrorCode::stale_data,
                "saved material texture bytes differ from the current source record"});
        }
        const bool rgba16 = inspected.value().format == assets::TextureSourceFormat::png &&
            inspected.value().bit_depth == 16U;
        const auto color_space = assets::expected_color_space(requested_texture.semantic);
        const unsigned budget_texel_bytes = !rgba16 ? 4U : (color_space == assets::ColorSpace::srgb ? 16U : 8U);
        const auto& color_views = rgba16 ? requested_texture.color_views16 : requested_texture.color_views;
        const auto view_count = rgba_base_color ? std::max(std::size_t{1U}, color_views.size()) : 1U;
        if (view_count > kMaxSceneTextures - loaded.size())
            return Output::failure(invalid("saved scene exceeds 1024 texture views"));
        if (source->second.format == assets::TextureSourceFormat::pfm) {
            if (requested_texture.semantic != assets::TextureSemantic::base_color &&
                requested_texture.semantic != assets::TextureSemantic::emissive)
                return Output::failure({core::ErrorCode::unsupported,
                    "scene-linear float PFM sources are supported only for base-color or emissive slots"});
            const auto count=mip_payload_bytes(source->second.width,source->second.height,limits.max_mip_levels);
            if(!count || count.value()> (kMaxSceneTextureBytes-aggregate_mip_bytes)/4U)
                return Output::failure(invalid("saved float mip payload exceeds the native 512 MiB bound"));
            try {
                auto decoded=assets::decode_linear_pfm(bytes.value());
                auto float_mips=assets::generate_linear_float_mips(std::move(decoded),source->second.content_digest);
                SceneRenderTexture texture;texture.asset=identity;texture.current_source_digest=source->second.content_digest;
                texture.linear_float_mips=std::move(float_mips);
                texture.linear_float_semantic=requested_texture.semantic;
                loaded.push_back(std::move(texture));
                aggregate_mip_bytes+=count.value()*4U;
            } catch(const std::exception& e) {
                return Output::failure(invalid(std::string("saved float texture decode failed: ")+e.what()));
            }
            continue;
        }
        const auto mip_bytes = mip_payload_bytes(
            source->second.width, source->second.height, limits.max_mip_levels, budget_texel_bytes);
        if (!mip_bytes) return Output::failure(mip_bytes.error());
        if (mip_bytes.value() > (kMaxSceneTextureBytes - aggregate_mip_bytes) / view_count) {
            return Output::failure(invalid(
                "saved scene texture mip payload exceeds the native 512 MiB bound"));
        }
        std::optional<assets::DecodedRgba16Texture> decoded16;
        std::optional<assets::DecodedRgba8Texture> decoded8;
        if (rgba16) {
            auto decoded = assets::decode_png_rgba16(bytes.value(), limits);
            if (!decoded) return Output::failure(decoded.error().with_context("saved material RGBA16 PNG decode"));
            decoded16 = std::move(decoded.value());
        } else {
            auto decoded = assets::decode_texture_image_rgba8(std::move(bytes.value()),
                source->second.content_digest, source->second.width, source->second.height, limits);
            if (!decoded) return Output::failure(decoded.error().with_context(
                "saved material texture pixel decode"));
            decoded8 = std::move(decoded.value());
        }
        const auto cook_view = [&](std::optional<std::uint16_t> view) -> core::Result<void> {
            SceneRenderTexture texture;
            texture.asset = identity;
            texture.current_source_digest = source->second.content_digest;
            texture.alpha_coverage_view = view;
            if (decoded16) {
                auto mips = assets::generate_rgba16_mips(*decoded16, mip_options16(requested_texture.semantic, view), limits);
                if (!mips) return core::Result<void>::failure(mips.error().with_context("saved material RGBA16 mip generation"));
                texture.rgba16_mips = std::move(mips.value());
            } else {
                auto mips = assets::generate_rgba8_mips(*decoded8, mip_options(requested_texture.semantic, view), limits);
                if (!mips) return core::Result<void>::failure(mips.error().with_context("saved material texture mip generation"));
                texture.mips = std::move(mips.value());
            }
            if (detail::resident_unorm_upload_bytes(texture) != mip_bytes.value())
                return core::Result<void>::failure(invalid("generated material texture mip payload differs from its bounded extent"));
            loaded.push_back(std::move(texture));
            return core::Result<void>::success();
        };
        if (rgba_base_color && !color_views.empty()) {
            for (const auto view : color_views) {
                if (auto cooked = cook_view(view); !cooked) return Output::failure(cooked.error());
            }
        } else {
            const auto view = rgba_base_color ? std::optional<std::uint16_t>{0U} : std::nullopt;
            if (auto cooked = cook_view(view); !cooked) return Output::failure(cooked.error());
        }
        aggregate_mip_bytes += mip_bytes.value() * view_count;
    }
    return Output::success(std::move(loaded));
}

namespace detail {

core::Result<SceneTextureViewTable> inspect_scene_texture_views(std::span<const SceneRenderTexture> textures) {
    using Output = core::Result<SceneTextureViewTable>;
    SceneTextureViewTable table;
    for (const auto& texture : textures) {
        if (texture.asset == 0U || texture.current_source_digest.is_zero())
            return Output::failure({core::ErrorCode::stale_data, "scene texture has no current source identity"});
        if (texture.rgba16_mips) {
            const auto& mips = *texture.rgba16_mips;
            const auto cutoff = texture.alpha_coverage_view.value_or(0U);
            const auto supported = std::any_of(kSceneMaterialTextures.begin(), kSceneMaterialTextures.end(),
                [&](const auto& slot) { return slot.semantic == mips.semantic; });
            if (texture.linear_float_mips || !texture.mips.levels.empty() || mips.levels.empty() ||
                !supported || mips.color_space != assets::expected_color_space(mips.semantic) ||
                (texture.alpha_coverage_view && mips.semantic != assets::TextureSemantic::base_color) ||
                mips.alpha_cutoff != cutoff || mips.masked_color != (cutoff != 0U))
                return Output::failure(invalid("scene RGBA16 texture has an incompatible mip recipe"));
        } else if (texture.alpha_coverage_view) {
            const auto expected_algorithm = *texture.alpha_coverage_view == 0U
                ? assets::kRgba8MipAlgorithm : assets::kRgba8MaskedColorMipAlgorithm;
            const bool legacy_ordinary_view = *texture.alpha_coverage_view == 0U &&
                texture.mips.algorithm == assets::kRgba8LegacyMipAlgorithm;
            if (texture.linear_float_mips || texture.mips.levels.empty() ||
                *texture.alpha_coverage_view > 255U ||
                texture.mips.semantic != assets::TextureSemantic::base_color ||
                (texture.mips.algorithm != expected_algorithm && !legacy_ordinary_view))
                return Output::failure(invalid("scene coverage view does not have the required RGBA8 mip recipe"));
        }
        const auto first = table.lower_bound({texture.asset, std::nullopt});
        if (first != table.end() && first->first.first == texture.asset) {
            const auto& other = *first->second;
            if (!texture.alpha_coverage_view || !other.alpha_coverage_view ||
                texture.current_source_digest != other.current_source_digest ||
                texture.rgba16_mips.has_value() != other.rgba16_mips.has_value())
                return Output::failure({core::ErrorCode::stale_data,
                    "scene texture views mix source identities, encodings or single-texture bindings"});
            const auto same_base = [](const auto& a, const auto& b) {
                return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
            };
            const bool matches = texture.rgba16_mips
                ? same_base(texture.rgba16_mips->levels.front(), other.rgba16_mips->levels.front())
                : same_base(texture.mips.levels.front(), other.mips.levels.front());
            if (!matches)
                return Output::failure({core::ErrorCode::stale_data, "scene texture views differ at level zero"});
        }
        if (!table.emplace(SceneTextureKey{texture.asset, texture.alpha_coverage_view}, &texture).second)
            return Output::failure({core::ErrorCode::stale_data, "scene texture view identity is duplicated"});
    }
    return Output::success(std::move(table));
}

core::Result<void> prepare_scene_texture_views(SceneRenderRequest& request) {
    using Output = core::Result<void>;
    if (std::none_of(request.textures.begin(), request.textures.end(),
            [](const auto& texture) { return texture.alpha_coverage_view.has_value(); }))
        return Output::success();
    const auto inspected = inspect_scene_texture_views(request.textures);
    if (!inspected) return Output::failure(inspected.error());
    const auto& table = inspected.value();
    // Graph opacity is resolved by the request builder, after the disk loader
    // has seen the catalog factors. Compute the executed policies from those
    // resolved materials and recook only the missing views.
    std::map<assets::TextureAssetId, std::set<std::uint16_t>> desired;
    for (const auto& object : request.objects) {
        for (const auto& binding : object.materials) {
            const auto& material = binding.current_material.definition;
            if (!material.base_color) continue;
            const auto source = table.lower_bound({material.base_color.asset, std::nullopt});
            if (source == table.end() || source->first.first != material.base_color.asset || !source->first.second)
                continue;
            auto& views = desired[material.base_color.asset];
            if (const auto view = base_color_view(material, request.samplers, source->second->rgba16_mips.has_value()))
                views.insert(*view);
        }
    }
    std::vector<SceneTextureKey> missing;
    for (auto& [id, views] : desired) {
        if (views.empty()) views.insert(0U);
        for (const auto view : views) if (!table.contains({id, view})) missing.emplace_back(id, view);
    }
    const auto obsolete = [&](const SceneRenderTexture& texture) {
        const auto views = desired.find(texture.asset);
        return texture.alpha_coverage_view && views != desired.end() &&
            !views->second.contains(*texture.alpha_coverage_view);
    };
    const auto retired = static_cast<std::size_t>(std::count_if(request.textures.begin(), request.textures.end(), obsolete));
    if (retired == 0U && missing.empty()) return Output::success();
    if (request.textures.size() - retired + missing.size() > kMaxSceneTextures)
        return Output::failure(invalid("resolved scene exceeds 1024 texture views"));

    const assets::TextureSourceLimits limits;
    std::uint64_t remaining = kMaxSceneTextureBytes;
    for (const auto& texture : request.textures) {
        if (obsolete(texture)) {
            const auto valid = texture.rgba16_mips ? texture.rgba16_mips->validate(limits) : texture.mips.validate(limits);
            if (!valid) return valid;
            continue;
        }
        const auto bytes = resident_unorm_upload_bytes(texture);
        if (bytes > remaining)
            return Output::failure(invalid("resolved texture views exceed the native 512 MiB bound"));
        remaining -= bytes;
        if (texture.linear_float_mips) {
            for (const auto& level : texture.linear_float_mips->levels) {
                if (level.rgba.size() > remaining / sizeof(float))
                    return Output::failure(invalid("resolved texture views exceed the native 512 MiB bound"));
                remaining -= level.rgba.size() * sizeof(float);
            }
        }
    }
    for (const auto& [id, view] : missing) {
        const auto& source = *table.lower_bound({id, std::nullopt})->second;
        const auto bytes = resident_unorm_upload_bytes(source);
        if (bytes > remaining)
            return Output::failure(invalid("resolved texture views exceed the native 512 MiB bound"));
        remaining -= bytes;
    }
    std::vector<SceneRenderTexture> additions;
    additions.reserve(missing.size());
    for (const auto& [id, view] : missing) {
        const auto& source = *table.lower_bound({id, std::nullopt})->second;
        SceneRenderTexture texture;
        texture.asset = id;
        texture.current_source_digest = source.current_source_digest;
        texture.alpha_coverage_view = view;
        if (source.rgba16_mips) {
            auto mips = assets::recook_rgba16_mips(*source.rgba16_mips,
                mip_options16(assets::TextureSemantic::base_color, view), limits);
            if (!mips) return Output::failure(mips.error().with_context("resolved material RGBA16 coverage mip generation"));
            texture.rgba16_mips = std::move(mips.value());
        } else {
            auto mips = assets::recook_rgba8_mips(source.mips,
                mip_options(assets::TextureSemantic::base_color, view), limits);
            if (!mips) return Output::failure(mips.error().with_context("resolved material coverage mip generation"));
            texture.mips = std::move(mips.value());
        }
        additions.push_back(std::move(texture));
    }
    std::erase_if(request.textures, obsolete);
    for (auto& texture : additions) request.textures.push_back(std::move(texture));
    return Output::success();
}

} // namespace detail

} // namespace carto::d3d12
