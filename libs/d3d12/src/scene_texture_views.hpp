#pragma once

#include <carto/d3d12/scene_renderer.hpp>

#include <map>
#include <span>
#include <utility>

namespace carto::d3d12::detail {

using SceneTextureKey = std::pair<assets::TextureAssetId, std::optional<std::uint16_t>>;
using SceneTextureViewTable = std::map<SceneTextureKey, const SceneRenderTexture*>;

inline std::uint64_t resident_unorm_upload_bytes(const SceneRenderTexture& texture) noexcept {
    if (!texture.rgba16_mips) return texture.mips.resident_bytes();
    // Charge the larger of the retained chain and the native upload.
    // UNORM16 data and packed axes need at most the size of the chain.
    return texture.rgba16_mips->resident_bytes() *
        (texture.rgba16_mips->color_space == assets::ColorSpace::srgb ? 2U : 1U);
}

core::Result<SceneTextureViewTable> inspect_scene_texture_views(std::span<const SceneRenderTexture> textures);

// A null policy identifies a masked draw whose shader cannot admit any
// pixels. Such a draw can bind any admitted view of its own source.
inline std::optional<std::uint16_t> base_color_view(const render::StandardMaterial& material, bool samples_mips,
                                                  bool high_precision = false) {
    const auto cutoff = static_cast<float>(material.alpha_cutoff);
    if (material.alpha_mode != render::AlphaMode::masked || cutoff <= 0.0F) return 0U;
    const auto base_alpha = static_cast<float>(material.base_color_factor.w);
    const auto channel = material.base_color.channels.rgba[3U];
    if (base_alpha < cutoff || (material.base_color && channel == render::TextureChannel::constant_zero))
        return std::nullopt;
    if (!samples_mips || !material.base_color || channel != render::TextureChannel::alpha) return 0U;
    // Match the normalized source codes and the shader's float factors.
    const unsigned maximum = high_precision ? 65535U : 255U;
    unsigned low = 1U;
    unsigned high = maximum;
    while (low < high) {
        const unsigned code = low + (high - low) / 2U;
        if ((static_cast<float>(code) / static_cast<float>(maximum)) * base_alpha >= cutoff) high = code;
        else low = code + 1U;
    }
    return static_cast<std::uint16_t>(low);
}

inline std::optional<std::uint16_t> base_color_view(const render::StandardMaterial& material,
    const std::map<render::SamplerId, gpu::SamplerDesc>& samplers, bool high_precision = false) {
    const auto sampler = samplers.find(material.base_color.sampler);
    return base_color_view(material, sampler == samplers.end() || sampler->second.max_lod > 0.0F, high_precision);
}

template<class Value>
auto select_scene_texture_view(const std::map<SceneTextureKey, Value>& textures,
    assets::TextureAssetId asset, std::optional<std::uint16_t> policy) {
    const auto first = textures.lower_bound({asset, std::nullopt});
    if (first == textures.end() || first->first.first != asset) return textures.end();
    if (!first->first.second.has_value() || !policy.has_value()) return first;
    return textures.find({asset, policy});
}

// Reconciles saved base-color views with the actual material factors after graph
// evaluation. Existing caller-supplied single-texture inputs stay explicit.
core::Result<void> prepare_scene_texture_views(SceneRenderRequest& request);

} // namespace carto::d3d12::detail
