#pragma once

#include <carto/assets/texture_mip.hpp>
#include <carto/render/material.hpp>

#include <array>
#include <cstdint>
#include <string_view>

namespace carto::d3d12::detail {

struct SceneMaterialTextureSlot {
    render::TextureRef render::StandardMaterial::* binding;
    assets::TextureSemantic semantic;
    std::string_view name;
};

inline constexpr std::array kSceneMaterialTextures{
    SceneMaterialTextureSlot{&render::StandardMaterial::base_color, assets::TextureSemantic::base_color, "base-color"},
    SceneMaterialTextureSlot{&render::StandardMaterial::metallic_roughness,
                             assets::TextureSemantic::metallic_roughness, "metallic-roughness"},
    SceneMaterialTextureSlot{&render::StandardMaterial::normal, assets::TextureSemantic::normal, "normal"},
    SceneMaterialTextureSlot{&render::StandardMaterial::occlusion, assets::TextureSemantic::occlusion, "occlusion"},
    SceneMaterialTextureSlot{&render::StandardMaterial::emissive, assets::TextureSemantic::emissive, "emissive"},
    SceneMaterialTextureSlot{&render::StandardMaterial::anisotropy_map, assets::TextureSemantic::anisotropy, "anisotropy"},
};
inline constexpr std::uint32_t kSceneAnisotropySlot = 5U;
inline constexpr std::uint32_t kSceneMaterialTextureCount = static_cast<std::uint32_t>(kSceneMaterialTextures.size());
static_assert(kSceneAnisotropySlot + 1U == kSceneMaterialTextureCount);

} // namespace carto::d3d12::detail
