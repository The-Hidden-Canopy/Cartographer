#include <carto/d3d12/texture_upload.hpp>

#include "scene_anisotropy_upload.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <string>
#include <utility>

namespace carto::d3d12 {
namespace {

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

std::uint64_t align_up(std::uint64_t value, std::uint64_t alignment) {
    const std::uint64_t remainder = value % alignment;
    return remainder == 0U ? value : value + alignment - remainder;
}

std::uint64_t upload_bytes_per_texel(gpu::Format format) noexcept {
    if (format == gpu::Format::rgba32_float) return 16U;
    return format == gpu::Format::rgba16_unorm ? 8U : 4U;
}

float srgb16_to_linear(std::uint16_t code) {
    static const auto table = [] {
        std::array<float, 65536U> values{};
        for (std::size_t i = 0U; i < values.size(); ++i) {
            const double encoded = static_cast<double>(i) / 65535.0;
            values[i] = static_cast<float>(encoded <= 0.04045 ? encoded / 12.92 :
                std::pow((encoded + 0.055) / 1.055, 2.4));
        }
        return values;
    }();
    return table[code];
}

} // namespace

core::Result<void> TextureUploadPlan::validate() const {
    if (mip_artifact_digest.is_zero() || staging_digest.is_zero() ||
        assets::sha256(staging_bytes) != staging_digest ||
        texture.dimension != gpu::TextureDimension::texture_2d ||
        texture.depth != 1U || texture.layers != 1U ||
        (texture.format != gpu::Format::rgba8_unorm &&
         texture.format != gpu::Format::rgba8_srgb &&
         texture.format != gpu::Format::rgba16_unorm &&
         texture.format != gpu::Format::rgba32_float) ||
        !gpu::has_usage(texture.usage, gpu::TextureUsage::sampled) ||
        !gpu::has_usage(texture.usage, gpu::TextureUsage::transfer_destination) ||
        footprints.empty() || footprints.size() != texture.mip_levels ||
        staging_bytes.empty() ||
        staging_bytes.size() > assets::kMaxRgba8MipArtifactBytes) {
        return core::Result<void>::failure(validation(
            "D3D12 texture upload plan identity or descriptor is invalid"));
    }
    std::uint32_t expected_width = texture.width;
    std::uint32_t expected_height = texture.height;
    std::uint64_t expected_resident_bytes = 0U;
    std::uint64_t previous_end = 0U;
    for (std::size_t index = 0U; index < footprints.size(); ++index) {
        const TextureMipUploadFootprint& footprint = footprints[index];
        const std::uint64_t expected_row_bytes = static_cast<std::uint64_t>(expected_width) *
            upload_bytes_per_texel(texture.format);
        if (footprint.mip_level != index || footprint.width != expected_width ||
            footprint.height != expected_height ||
            footprint.row_bytes != expected_row_bytes ||
            footprint.row_pitch < footprint.row_bytes ||
            footprint.row_pitch % kTextureDataPitchAlignment != 0U ||
            footprint.offset % kTextureDataPlacementAlignment != 0U ||
            footprint.offset < previous_end) {
            return core::Result<void>::failure(validation(
                "D3D12 texture upload footprint is non-canonical"));
        }
        const std::uint64_t footprint_bytes =
            static_cast<std::uint64_t>(footprint.row_pitch) * footprint.height;
        if (footprint.offset > staging_bytes.size() ||
            footprint_bytes > staging_bytes.size() - footprint.offset ||
            expected_resident_bytes > std::numeric_limits<std::uint64_t>::max() -
                expected_row_bytes * expected_height) {
            return core::Result<void>::failure(validation(
                "D3D12 texture upload footprint exceeds staging bounds"));
        }
        previous_end = footprint.offset + footprint_bytes;
        expected_resident_bytes += expected_row_bytes * expected_height;
        expected_width = std::max(1U, expected_width / 2U);
        expected_height = std::max(1U, expected_height / 2U);
    }
    if (previous_end != staging_bytes.size() ||
        expected_resident_bytes != resident_bytes ||
        footprints.back().width != 1U || footprints.back().height != 1U) {
        return core::Result<void>::failure(validation(
            "D3D12 texture upload totals or terminal mip are invalid"));
    }
    return gpu::validate(texture);
}

core::Result<TextureUploadPlan> build_texture_upload_plan(
    const assets::Rgba8MipChain& chain) {
    if (auto result = chain.validate(); !result) {
        return core::Result<TextureUploadPlan>::failure(result.error());
    }
    TextureUploadPlan plan;
    plan.mip_artifact_digest = chain.artifact_digest;
    plan.texture = gpu::TextureDesc{
        chain.levels.front().width,
        chain.levels.front().height,
        1U,
        1U,
        static_cast<std::uint32_t>(chain.levels.size()),
        chain.color_space == assets::ColorSpace::srgb
            ? gpu::Format::rgba8_srgb
            : gpu::Format::rgba8_unorm,
        gpu::TextureDimension::texture_2d,
        gpu::TextureUsage::sampled | gpu::TextureUsage::transfer_destination,
    };

    std::uint64_t cursor = 0U;
    for (std::size_t index = 0U; index < chain.levels.size(); ++index) {
        const assets::Rgba8MipLevel& level = chain.levels[index];
        const std::uint64_t row_bytes = static_cast<std::uint64_t>(level.width) * 4U;
        const std::uint64_t row_pitch = align_up(row_bytes, kTextureDataPitchAlignment);
        const std::uint64_t offset = align_up(cursor, kTextureDataPlacementAlignment);
        const std::uint64_t footprint_bytes = row_pitch * level.height;
        if (row_bytes > std::numeric_limits<std::uint32_t>::max() ||
            row_pitch > std::numeric_limits<std::uint32_t>::max() ||
            offset > assets::kMaxRgba8MipArtifactBytes ||
            footprint_bytes > assets::kMaxRgba8MipArtifactBytes - offset) {
            return core::Result<TextureUploadPlan>::failure(validation(
                "D3D12 texture upload layout exceeds bounded address space"));
        }
        plan.footprints.push_back({
            static_cast<std::uint32_t>(index),
            level.width,
            level.height,
            static_cast<std::uint32_t>(row_bytes),
            static_cast<std::uint32_t>(row_pitch),
            offset,
        });
        cursor = offset + footprint_bytes;
        plan.resident_bytes += level.pixels.size();
    }
    plan.staging_bytes.assign(static_cast<std::size_t>(cursor), 0U);
    for (std::size_t index = 0U; index < chain.levels.size(); ++index) {
        const assets::Rgba8MipLevel& level = chain.levels[index];
        const TextureMipUploadFootprint& footprint = plan.footprints[index];
        for (std::uint32_t row = 0U; row < level.height; ++row) {
            const std::size_t source_offset =
                static_cast<std::size_t>(row) * footprint.row_bytes;
            const std::size_t destination_offset =
                static_cast<std::size_t>(footprint.offset) +
                static_cast<std::size_t>(row) * footprint.row_pitch;
            std::copy_n(
                level.pixels.begin() + static_cast<std::ptrdiff_t>(source_offset),
                footprint.row_bytes,
                plan.staging_bytes.begin() +
                    static_cast<std::ptrdiff_t>(destination_offset));
        }
    }
    plan.staging_digest = assets::sha256(plan.staging_bytes);
    if (auto result = plan.validate(); !result) {
        return core::Result<TextureUploadPlan>::failure(result.error());
    }
    return core::Result<TextureUploadPlan>::success(std::move(plan));
}

namespace {

core::Result<TextureUploadPlan> build_rgba16_upload_plan(const assets::Rgba16MipChain& chain, gpu::Format format) {
    using Result = core::Result<TextureUploadPlan>;
    if (auto result = chain.validate(); !result) return Result::failure(result.error());
    TextureUploadPlan plan;
    plan.mip_artifact_digest = chain.artifact_digest;
    const auto bytes_per_texel = upload_bytes_per_texel(format);
    plan.texture = gpu::TextureDesc{chain.levels.front().width, chain.levels.front().height,
        1U, 1U, static_cast<std::uint32_t>(chain.levels.size()), format,
        gpu::TextureDimension::texture_2d,
        gpu::TextureUsage::sampled | gpu::TextureUsage::transfer_destination};
    std::uint64_t cursor = 0;
    for (std::size_t i = 0; i < chain.levels.size(); ++i) {
        const auto& level = chain.levels[i];
        const auto row_bytes = std::uint64_t(level.width) * bytes_per_texel;
        const auto row_pitch = align_up(row_bytes, kTextureDataPitchAlignment);
        const auto offset = align_up(cursor, kTextureDataPlacementAlignment);
        const auto size = row_pitch * level.height;
        if (row_bytes > std::numeric_limits<std::uint32_t>::max() ||
            row_pitch > std::numeric_limits<std::uint32_t>::max() ||
            offset > assets::kMaxRgba8MipArtifactBytes ||
            size > assets::kMaxRgba8MipArtifactBytes - offset)
            return Result::failure(validation("D3D12 RGBA16 upload exceeds bounded address space"));
        plan.footprints.push_back({static_cast<std::uint32_t>(i), level.width, level.height,
            static_cast<std::uint32_t>(row_bytes), static_cast<std::uint32_t>(row_pitch), offset});
        cursor = offset + size;
        plan.resident_bytes += row_bytes * level.height;
    }
    plan.staging_bytes.assign(static_cast<std::size_t>(cursor), 0U);
    for (std::size_t i = 0; i < chain.levels.size(); ++i) {
        const auto& level = chain.levels[i];
        const auto& footprint = plan.footprints[i];
        for (std::uint32_t y = 0; y < level.height; ++y) {
            const auto source = std::size_t(y) * level.width * 4U;
            const auto dest = std::size_t(footprint.offset) + std::size_t(y) * footprint.row_pitch;
            if (format == gpu::Format::rgba8_unorm) {
                for (std::size_t x = 0U; x < level.width; ++x) {
                    const auto* rgba = level.pixels.data() + source + x * 4U;
                    detail::write_scene_anisotropy_moment(plan.staging_bytes.data() + dest + x * 4U,
                        rgba[0U] / 65535.0, rgba[1U] / 65535.0, rgba[2U] / 65535.0);
                }
                continue;
            }
            for (std::size_t c = 0; c < std::size_t(level.width) * 4U; ++c) {
                const auto value = level.pixels[source + c];
                if (format == gpu::Format::rgba32_float) {
                    const auto bits = std::bit_cast<std::uint32_t>(c % 4U == 3U
                        ? static_cast<float>(value) / 65535.0F : srgb16_to_linear(value));
                    for (unsigned byte = 0U; byte < 4U; ++byte)
                        plan.staging_bytes[dest + c * 4U + byte] = static_cast<std::uint8_t>(bits >> (byte * 8U));
                } else {
                    plan.staging_bytes[dest + c * 2U] = static_cast<std::uint8_t>(value);
                    plan.staging_bytes[dest + c * 2U + 1U] = static_cast<std::uint8_t>(value >> 8U);
                }
            }
        }
    }
    plan.staging_digest = assets::sha256(plan.staging_bytes);
    if (auto result = plan.validate(); !result) return Result::failure(result.error());
    return Result::success(std::move(plan));
}

} // namespace

core::Result<TextureUploadPlan> build_texture_upload_plan(const assets::Rgba16MipChain& chain,
                                                         bool linearize_srgb_for_filtering) {
    const auto format = linearize_srgb_for_filtering && chain.color_space == assets::ColorSpace::srgb
        ? gpu::Format::rgba32_float : gpu::Format::rgba16_unorm;
    return build_rgba16_upload_plan(chain, format);
}

core::Result<TextureUploadPlan> build_scene_texture_upload_plan(const assets::Rgba16MipChain& chain) {
    if (chain.semantic == assets::TextureSemantic::anisotropy)
        return build_rgba16_upload_plan(chain, gpu::Format::rgba8_unorm);
    return build_texture_upload_plan(chain, true);
}

core::Result<void> append_texture_upload_copies(
    device_ir::DeviceCommandStream& stream,
    gpu::BufferHandle source,
    gpu::TextureHandle destination,
    const TextureUploadPlan& plan) {
    if (!source || !destination) {
        return core::Result<void>::failure(invalid(
            "D3D12 texture upload copies require live resource handles"));
    }
    if (auto result = plan.validate(); !result) return result;
    for (const TextureMipUploadFootprint& footprint : plan.footprints) {
        stream.append(device_ir::CmdCopyBufferToTexture{
            source, destination, footprint.offset, footprint.mip_level});
    }
    return core::Result<void>::success();
}

} // namespace carto::d3d12
