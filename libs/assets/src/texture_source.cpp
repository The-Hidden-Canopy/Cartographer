#include <carto/assets/linear_float_image.hpp>
#include <carto/assets/texture_source.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <string>
#include <utility>

namespace carto::assets {
namespace {

struct HeaderInfo {
    TextureSourceFormat format = TextureSourceFormat::png;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::uint32_t channels = 0U;
    std::uint32_t bit_depth = 0U;
    std::uint32_t mip_levels = 1U;
    bool compressed = false;
    bool high_dynamic_range = false;
    bool has_color_encoding_metadata = false;
};

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

std::uint16_t read_le16(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(bytes[offset]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1U]) << 8U);
}

std::uint32_t read_le32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    std::uint32_t value = 0U;
    for (unsigned shift = 0U; shift < 32U; shift += 8U) {
        value |= static_cast<std::uint32_t>(bytes[offset++]) << shift;
    }
    return value;
}

std::uint32_t read_be32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    std::uint32_t value = 0U;
    for (unsigned index = 0U; index < 4U; ++index) {
        value = (value << 8U) | bytes[offset + index];
    }
    return value;
}

std::uint32_t png_crc32(std::span<const std::uint8_t> bytes) {
    std::uint32_t crc = 0xffffffffU;
    for (const std::uint8_t byte : bytes) {
        crc ^= byte;
        for (unsigned bit = 0U; bit < 8U; ++bit) {
            const std::uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xedb88320U & mask);
        }
    }
    return ~crc;
}

bool media_type_matches(TextureSourceFormat format, std::string_view declared) {
    if (declared.empty() || declared == texture_source_media_type(format)) return true;
    switch (format) {
    case TextureSourceFormat::jpeg: return declared == "image/jpg";
    case TextureSourceFormat::tga: return declared == "image/tga";
    case TextureSourceFormat::dds: return declared == "image/dds";
    case TextureSourceFormat::exr: return declared == "image/exr";
    case TextureSourceFormat::png:
    case TextureSourceFormat::pfm: return false;
    }
    return false;
}

core::Result<HeaderInfo> inspect_png(std::span<const std::uint8_t> bytes) {
    constexpr std::array<std::uint8_t, 8U> signature{
        0x89U, 'P', 'N', 'G', 0x0dU, 0x0aU, 0x1aU, 0x0aU};
    if (bytes.size() < 45U || !std::equal(signature.begin(), signature.end(), bytes.begin())) {
        return core::Result<HeaderInfo>::failure(invalid("PNG source is truncated"));
    }

    HeaderInfo info;
    info.format = TextureSourceFormat::png;
    bool first = true;
    bool saw_idat = false;
    bool idat_ended = false;
    bool saw_transparency = false;
    bool saw_iend = false;
    std::uint8_t color_type = 0U;
    std::uint32_t palette_entries = 0U;
    std::size_t cursor = signature.size();
    while (cursor < bytes.size()) {
        if (bytes.size() - cursor < 12U) {
            return core::Result<HeaderInfo>::failure(invalid("PNG chunk header is truncated"));
        }
        const std::uint32_t length = read_be32(bytes, cursor);
        if (length > bytes.size() - cursor - 12U) {
            return core::Result<HeaderInfo>::failure(invalid("PNG chunk exceeds source bytes"));
        }
        const std::size_t type_offset = cursor + 4U;
        const std::size_t data_offset = type_offset + 4U;
        const std::size_t crc_offset = data_offset + length;
        const std::string_view type{
            reinterpret_cast<const char*>(bytes.data() + type_offset), 4U};
        for (std::size_t index = 0U; index < 4U; ++index) {
            const std::uint8_t value = bytes[type_offset + index];
            const bool ascii_letter = (value >= 'A' && value <= 'Z') ||
                (value >= 'a' && value <= 'z');
            if (!ascii_letter) {
                return core::Result<HeaderInfo>::failure(validation(
                    "PNG chunk type contains a non-letter byte"));
            }
        }
        if (bytes[type_offset + 2U] >= 'a' && bytes[type_offset + 2U] <= 'z') {
            return core::Result<HeaderInfo>::failure(validation(
                "PNG chunk type uses the reserved lowercase bit"));
        }
        const bool critical = bytes[type_offset] >= 'A' && bytes[type_offset] <= 'Z';
        if (critical && type != "IHDR" && type != "PLTE" &&
            type != "IDAT" && type != "IEND") {
            return core::Result<HeaderInfo>::failure(validation(
                "PNG contains an unsupported critical chunk"));
        }
        const std::uint32_t expected_crc = read_be32(bytes, crc_offset);
        const std::uint32_t actual_crc = png_crc32(bytes.subspan(type_offset, 4U + length));
        if (expected_crc != actual_crc) {
            return core::Result<HeaderInfo>::failure(validation("PNG chunk CRC mismatch"));
        }
        if (type == "acTL" || type == "fcTL" || type == "fdAT") {
            return core::Result<HeaderInfo>::failure(validation(
                "animated PNG chunks are unsupported by the single-frame texture source contract"));
        }
        if (type == "cHRM" || type == "gAMA" || type == "iCCP" ||
            type == "sBIT" || type == "sRGB" || type == "cICP" ||
            type == "mDCv" || type == "cLLi") {
            info.has_color_encoding_metadata = true;
        }
        if (first) {
            if (type != "IHDR" || length != 13U) {
                return core::Result<HeaderInfo>::failure(validation(
                    "PNG must begin with a 13-byte IHDR chunk"));
            }
            info.width = read_be32(bytes, data_offset);
            info.height = read_be32(bytes, data_offset + 4U);
            info.bit_depth = bytes[data_offset + 8U];
            color_type = bytes[data_offset + 9U];
            switch (color_type) {
            case 0U: info.channels = 1U; break;
            case 2U: info.channels = 3U; break;
            case 3U: info.channels = 1U; break;
            case 4U: info.channels = 2U; break;
            case 6U: info.channels = 4U; break;
            default:
                return core::Result<HeaderInfo>::failure(validation(
                    "PNG color type is unsupported"));
            }
            const bool legal_depth =
                (color_type == 0U && (info.bit_depth == 1U || info.bit_depth == 2U ||
                                      info.bit_depth == 4U || info.bit_depth == 8U ||
                                      info.bit_depth == 16U)) ||
                (color_type == 2U && (info.bit_depth == 8U || info.bit_depth == 16U)) ||
                (color_type == 3U && (info.bit_depth == 1U || info.bit_depth == 2U ||
                                      info.bit_depth == 4U || info.bit_depth == 8U)) ||
                ((color_type == 4U || color_type == 6U) &&
                 (info.bit_depth == 8U || info.bit_depth == 16U));
            if (!legal_depth || bytes[data_offset + 10U] != 0U ||
                bytes[data_offset + 11U] != 0U || bytes[data_offset + 12U] > 1U) {
                return core::Result<HeaderInfo>::failure(validation(
                    "PNG IHDR fields are unsupported"));
            }
            first = false;
        } else if (type == "IHDR") {
            return core::Result<HeaderInfo>::failure(validation("PNG contains duplicate IHDR"));
        }
        if (saw_idat && type != "IDAT") idat_ended = true;
        if (type == "PLTE") {
            if (palette_entries || saw_transparency || saw_idat || color_type == 0U || color_type == 4U ||
                length == 0U || length > 768U || length % 3U != 0U ||
                (color_type == 3U && length / 3U > (1U << info.bit_depth))) {
                return core::Result<HeaderInfo>::failure(validation(
                    "PNG palette chunk is duplicate, misplaced, or invalid"));
            }
            palette_entries = length / 3U;
        }
        if (type == "tRNS") {
            if (saw_transparency || saw_idat) {
                return core::Result<HeaderInfo>::failure(validation("PNG transparency chunk is duplicate or misplaced"));
            }
            const bool valid_key = (color_type == 0U && length == 2U) ||
                                   (color_type == 2U && length == 6U);
            const bool valid_palette_alpha = color_type == 3U && palette_entries != 0U && length <= palette_entries;
            if (!valid_key && !valid_palette_alpha) {
                return core::Result<HeaderInfo>::failure(validation("PNG transparency layout disagrees with its color or palette"));
            }
            saw_transparency = true;
        }
        if (type == "IDAT") {
            if (idat_ended || (color_type == 3U && palette_entries == 0U)) {
                return core::Result<HeaderInfo>::failure(validation(
                    "PNG image-data chunks are noncontiguous or lack a required palette"));
            }
            saw_idat = true;
        }
        if (type == "IEND") {
            if (length != 0U || !saw_idat) {
                return core::Result<HeaderInfo>::failure(validation(
                    "PNG IEND requires prior image data and an empty payload"));
            }
            saw_iend = true;
            cursor = crc_offset + 4U;
            break;
        }
        cursor = crc_offset + 4U;
    }
    if (!saw_iend || cursor != bytes.size()) {
        return core::Result<HeaderInfo>::failure(validation(
            "PNG is missing IEND or contains trailing polyglot data"));
    }
    return core::Result<HeaderInfo>::success(info);
}

bool jpeg_sof_marker(std::uint8_t marker) {
    switch (marker) {
    case 0xc0U: case 0xc1U: case 0xc2U: case 0xc3U:
    case 0xc5U: case 0xc6U: case 0xc7U:
    case 0xc9U: case 0xcaU: case 0xcbU:
    case 0xcdU: case 0xceU: case 0xcfU:
        return true;
    default:
        return false;
    }
}

core::Result<bool> inspect_exif_color_metadata(
    std::span<const std::uint8_t> app1_payload) {
    constexpr std::array<std::uint8_t, 6U> exif_signature{
        'E', 'x', 'i', 'f', 0U, 0U};
    if (app1_payload.size() < exif_signature.size() ||
        !std::equal(exif_signature.begin(), exif_signature.end(), app1_payload.begin())) {
        return core::Result<bool>::success(false);
    }

    const auto tiff = app1_payload.subspan(exif_signature.size());
    if (tiff.size() < 8U) {
        return core::Result<bool>::failure(validation(
            "JPEG EXIF TIFF header is truncated"));
    }
    const bool little_endian = tiff[0U] == 'I' && tiff[1U] == 'I';
    const bool big_endian = tiff[0U] == 'M' && tiff[1U] == 'M';
    if (!little_endian && !big_endian) {
        return core::Result<bool>::failure(validation(
            "JPEG EXIF TIFF byte order is invalid"));
    }
    const auto read_tiff_u16 = [tiff, little_endian](std::size_t offset)
        -> std::uint16_t {
        if (little_endian) {
            return static_cast<std::uint16_t>(tiff[offset]) |
                static_cast<std::uint16_t>(
                    static_cast<std::uint16_t>(tiff[offset + 1U]) << 8U);
        }
        return static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(tiff[offset]) << 8U) | tiff[offset + 1U]);
    };
    const auto read_tiff_u32 = [tiff, little_endian](std::size_t offset) {
        std::uint32_t value = 0U;
        for (unsigned index = 0U; index < 4U; ++index) {
            const unsigned shift = little_endian ? index * 8U : (3U - index) * 8U;
            value |= static_cast<std::uint32_t>(tiff[offset + index]) << shift;
        }
        return value;
    };
    if (read_tiff_u16(2U) != 42U) {
        return core::Result<bool>::failure(validation(
            "JPEG EXIF TIFF magic is unsupported"));
    }

    struct DirectoryInfo {
        bool has_color_metadata = false;
        std::optional<std::size_t> exif_ifd_offset;
    };
    const auto inspect_ifd = [&](std::size_t offset, bool exif_ifd)
        -> core::Result<DirectoryInfo> {
        if (offset < 8U || offset > tiff.size() || tiff.size() - offset < 2U) {
            return core::Result<DirectoryInfo>::failure(validation(
                "JPEG EXIF IFD offset exceeds its APP1 segment"));
        }
        const std::uint16_t entry_count = read_tiff_u16(offset);
        const std::size_t entries_offset = offset + 2U;
        if (tiff.size() - entries_offset < 4U ||
            entry_count > (tiff.size() - entries_offset - 4U) / 12U) {
            return core::Result<DirectoryInfo>::failure(validation(
                "JPEG EXIF IFD entries exceed their APP1 segment"));
        }

        DirectoryInfo result;
        for (std::size_t index = 0U; index < entry_count; ++index) {
            const std::size_t entry_offset = entries_offset + index * 12U;
            const std::uint16_t tag = read_tiff_u16(entry_offset);
            const std::uint16_t type = read_tiff_u16(entry_offset + 2U);
            const std::uint32_t count = read_tiff_u32(entry_offset + 4U);
            if (tag == 0x012dU || tag == 0x013eU || tag == 0x013fU ||
                tag == 0x0211U || tag == 0x0214U ||
                (exif_ifd && (tag == 0xa001U || tag == 0xa500U))) {
                result.has_color_metadata = true;
            }
            if (!exif_ifd && tag == 0x8769U) {
                if (type != 4U || count != 1U || result.exif_ifd_offset.has_value()) {
                    return core::Result<DirectoryInfo>::failure(validation(
                        "JPEG EXIF IFD pointer is malformed or duplicated"));
                }
                result.exif_ifd_offset = read_tiff_u32(entry_offset + 8U);
            }
        }
        return core::Result<DirectoryInfo>::success(std::move(result));
    };

    const auto ifd0 = inspect_ifd(read_tiff_u32(4U), false);
    if (!ifd0) return core::Result<bool>::failure(ifd0.error());
    if (!ifd0.value().exif_ifd_offset.has_value()) {
        return core::Result<bool>::success(ifd0.value().has_color_metadata);
    }
    const auto exif_ifd = inspect_ifd(*ifd0.value().exif_ifd_offset, true);
    if (!exif_ifd) return core::Result<bool>::failure(exif_ifd.error());
    return core::Result<bool>::success(
        ifd0.value().has_color_metadata || exif_ifd.value().has_color_metadata);
}

core::Result<HeaderInfo> inspect_jpeg(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 6U || bytes[0U] != 0xffU || bytes[1U] != 0xd8U ||
        bytes[bytes.size() - 2U] != 0xffU || bytes.back() != 0xd9U) {
        return core::Result<HeaderInfo>::failure(invalid(
            "JPEG source requires bounded SOI and EOI markers"));
    }
    HeaderInfo info;
    info.format = TextureSourceFormat::jpeg;
    constexpr std::array<std::uint8_t, 12U> icc_profile_signature{
        'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0U};
    bool found_sof = false;
    bool found_sos = false;
    std::array<bool, 256U> frame_components{};
    std::size_t first_scan_data_offset = 0U;
    std::size_t cursor = 2U;
    while (cursor + 1U < bytes.size() - 2U) {
        if (bytes[cursor] != 0xffU) {
            return core::Result<HeaderInfo>::failure(validation(
                "JPEG marker stream is malformed before scan data"));
        }
        while (cursor < bytes.size() && bytes[cursor] == 0xffU) ++cursor;
        if (cursor >= bytes.size()) break;
        const std::uint8_t marker = bytes[cursor++];
        if (marker == 0xdaU) {
            if (!found_sof || cursor + 2U > bytes.size() - 2U) {
                return core::Result<HeaderInfo>::failure(validation(
                    "JPEG scan begins without a complete frame and scan header"));
            }
            const std::uint16_t length = static_cast<std::uint16_t>(bytes[cursor] << 8U) |
                bytes[cursor + 1U];
            if (length < 8U || length > bytes.size() - 2U - cursor) {
                return core::Result<HeaderInfo>::failure(validation(
                    "JPEG scan header exceeds source bytes"));
            }
            const std::uint8_t scan_components = bytes[cursor + 2U];
            const std::uint32_t expected_length = 6U +
                static_cast<std::uint32_t>(scan_components) * 2U;
            const std::size_t scan_data_offset = cursor + length;
            if (scan_components == 0U || scan_components > info.channels ||
                length != expected_length || scan_data_offset >= bytes.size() - 2U) {
                return core::Result<HeaderInfo>::failure(validation(
                    "JPEG scan header is malformed or has no scan data"));
            }
            std::array<bool, 256U> selected{};
            for (std::size_t index = 0U; index < scan_components; ++index) {
                const auto id = bytes[cursor + 3U + index * 2U];
                if (!frame_components[id] || selected[id]) {
                    return core::Result<HeaderInfo>::failure(validation(
                        "JPEG scan selects an unknown or duplicate frame component"));
                }
                selected[id] = true;
            }
            first_scan_data_offset = scan_data_offset;
            found_sos = true;
            break;
        }
        if (marker < 0xc0U || marker == 0xd8U || marker == 0xd9U ||
            (marker >= 0xd0U && marker <= 0xd7U)) {
            return core::Result<HeaderInfo>::failure(validation("JPEG marker is misplaced"));
        }
        if (cursor + 2U > bytes.size()) {
            return core::Result<HeaderInfo>::failure(invalid("JPEG segment length is truncated"));
        }
        const std::uint16_t length = static_cast<std::uint16_t>(bytes[cursor] << 8U) |
            bytes[cursor + 1U];
        if (length < 2U || length > bytes.size() - cursor) {
            return core::Result<HeaderInfo>::failure(validation(
                "JPEG segment exceeds source bytes"));
        }
        if (marker == 0xe2U && length >= icc_profile_signature.size() + 2U &&
            std::equal(icc_profile_signature.begin(), icc_profile_signature.end(),
                bytes.begin() + static_cast<std::ptrdiff_t>(cursor + 2U))) {
            info.has_color_encoding_metadata = true;
        }
        if (marker == 0xe1U) {
            const auto exif_metadata = inspect_exif_color_metadata(
                bytes.subspan(cursor + 2U, length - 2U));
            if (!exif_metadata) {
                return core::Result<HeaderInfo>::failure(exif_metadata.error());
            }
            info.has_color_encoding_metadata = info.has_color_encoding_metadata ||
                exif_metadata.value();
        }
        if (jpeg_sof_marker(marker)) {
            if (found_sof || length < 8U) {
                return core::Result<HeaderInfo>::failure(validation(
                    "JPEG SOF segment is duplicate or too short"));
            }
            info.bit_depth = bytes[cursor + 2U];
            info.height = static_cast<std::uint32_t>(bytes[cursor + 3U] << 8U) |
                bytes[cursor + 4U];
            info.width = static_cast<std::uint32_t>(bytes[cursor + 5U] << 8U) |
                bytes[cursor + 6U];
            info.channels = bytes[cursor + 7U];
            const std::uint32_t expected_length = 8U + info.channels * 3U;
            if (length != expected_length || info.channels == 0U || info.channels > 4U ||
                info.bit_depth == 0U || info.bit_depth > 16U) {
                return core::Result<HeaderInfo>::failure(validation(
                    "JPEG SOF channel or precision contract is unsupported"));
            }
            for (std::size_t index = 0U; index < info.channels; ++index) {
                const auto id = bytes[cursor + 8U + index * 3U];
                if (frame_components[id]) {
                    return core::Result<HeaderInfo>::failure(validation(
                        "JPEG frame component is duplicated"));
                }
                frame_components[id] = true;
            }
            found_sof = true;
        }
        cursor += length;
    }
    if (!found_sof || !found_sos) {
        return core::Result<HeaderInfo>::failure(validation(
            "JPEG source has no supported frame and scan header"));
    }
    // Walk every scan and intervening segment through the unique terminal EOI.
    // This validates marker structure, not the entropy-coded pixel stream.
    const std::size_t eoi_offset = bytes.size() - 2U;
    std::size_t scan_cursor = first_scan_data_offset;
    bool in_scan = true;
    bool scan_has_data = false;
    while (scan_cursor < bytes.size()) {
        if (in_scan && bytes[scan_cursor] != 0xffU) {
            scan_has_data = true;
            ++scan_cursor;
            continue;
        }
        if (bytes[scan_cursor] != 0xffU) {
            return core::Result<HeaderInfo>::failure(validation(
                "JPEG contains data outside a scan"));
        }
        const std::size_t marker_start = scan_cursor;
        while (scan_cursor < bytes.size() && bytes[scan_cursor] == 0xffU) ++scan_cursor;
        if (scan_cursor == bytes.size()) {
            return core::Result<HeaderInfo>::failure(validation("JPEG marker is truncated"));
        }
        const std::uint8_t marker = bytes[scan_cursor++];
        if (marker == 0x00U) {
            if (!in_scan || scan_cursor - marker_start != 2U) {
                return core::Result<HeaderInfo>::failure(validation("JPEG byte stuffing is misplaced"));
            }
            scan_has_data = true;
            continue;
        }
        if (marker >= 0xd0U && marker <= 0xd7U) {
            if (!in_scan || !scan_has_data) {
                return core::Result<HeaderInfo>::failure(validation("JPEG restart marker is misplaced"));
            }
            continue;
        }
        if (in_scan && !scan_has_data) {
            return core::Result<HeaderInfo>::failure(validation("JPEG scan has no entropy data"));
        }
        in_scan = false;
        if (marker == 0xd9U) {
            if (scan_cursor != bytes.size()) {
                return core::Result<HeaderInfo>::failure(validation("JPEG EOI is premature"));
            }
            return core::Result<HeaderInfo>::success(info);
        }
        if (marker < 0xc0U || marker == 0xd8U || jpeg_sof_marker(marker)) {
            return core::Result<HeaderInfo>::failure(validation("JPEG marker is unsupported or misplaced"));
        }
        if (scan_cursor > eoi_offset || eoi_offset - scan_cursor < 2U) {
            return core::Result<HeaderInfo>::failure(validation("JPEG segment length is truncated"));
        }
        const std::uint16_t length =
            static_cast<std::uint16_t>(bytes[scan_cursor] << 8U) |
            bytes[scan_cursor + 1U];
        if (length < 2U || length > eoi_offset - scan_cursor) {
            return core::Result<HeaderInfo>::failure(validation("JPEG segment exceeds source bytes"));
        }
        if (marker == 0xe1U) {
            const auto exif_metadata = inspect_exif_color_metadata(
                bytes.subspan(scan_cursor + 2U, length - 2U));
            if (!exif_metadata) {
                return core::Result<HeaderInfo>::failure(exif_metadata.error());
            }
            info.has_color_encoding_metadata = info.has_color_encoding_metadata ||
                exif_metadata.value();
        }
        if (marker == 0xe2U && length >= icc_profile_signature.size() + 2U &&
            std::equal(icc_profile_signature.begin(), icc_profile_signature.end(),
                bytes.begin() + static_cast<std::ptrdiff_t>(scan_cursor + 2U))) {
            info.has_color_encoding_metadata = true;
        }
        if (marker == 0xdaU) {
            if (length < 8U) {
                return core::Result<HeaderInfo>::failure(validation("JPEG scan header is truncated"));
            }
            const auto count = bytes[scan_cursor + 2U];
            if (count == 0U || count > info.channels ||
                length != 6U + static_cast<std::uint32_t>(count) * 2U) {
                return core::Result<HeaderInfo>::failure(validation("JPEG scan header is malformed"));
            }
            std::array<bool, 256U> selected{};
            for (std::size_t index = 0U; index < count; ++index) {
                const auto id = bytes[scan_cursor + 3U + index * 2U];
                if (!frame_components[id] || selected[id]) {
                    return core::Result<HeaderInfo>::failure(validation(
                        "JPEG scan selects an unknown or duplicate frame component"));
                }
                selected[id] = true;
            }
            in_scan = true;
            scan_has_data = false;
        }
        scan_cursor += length;
    }
    return core::Result<HeaderInfo>::failure(validation("JPEG source has no terminal EOI"));
}

core::Result<HeaderInfo> inspect_tga(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 18U || bytes[1U] != 0U ||
        (bytes[2U] != 2U && bytes[2U] != 10U)) {
        return core::Result<HeaderInfo>::failure(invalid(
            "source is not a supported true-color TGA container"));
    }
    HeaderInfo info;
    info.format = TextureSourceFormat::tga;
    info.width = read_le16(bytes, 12U);
    info.height = read_le16(bytes, 14U);
    info.bit_depth = bytes[16U];
    if (info.bit_depth != 24U && info.bit_depth != 32U) {
        return core::Result<HeaderInfo>::failure(validation(
            "TGA source must use 24- or 32-bit true color"));
    }
    info.channels = info.bit_depth / 8U;
    info.compressed = bytes[2U] == 10U;
    const std::uint8_t alpha_bits = bytes[17U] & 0x0fU;
    if ((info.bit_depth == 24U && alpha_bits != 0U) ||
        (info.bit_depth == 32U && alpha_bits != 0U && alpha_bits != 8U)) {
        return core::Result<HeaderInfo>::failure(validation(
            "TGA alpha-bit declaration is unsupported"));
    }
    const std::size_t pixel_bytes = info.channels;
    const std::size_t data_offset = 18U + bytes[0U];
    if (data_offset > bytes.size()) {
        return core::Result<HeaderInfo>::failure(invalid("TGA image ID exceeds source bytes"));
    }
    const std::uint64_t pixel_count =
        static_cast<std::uint64_t>(info.width) * info.height;
    std::size_t image_end = data_offset;
    if (bytes[2U] == 2U) {
        const std::uint64_t required = pixel_count * pixel_bytes;
        if (required > bytes.size() - data_offset) {
            return core::Result<HeaderInfo>::failure(validation(
                "uncompressed TGA pixel payload is truncated"));
        }
        image_end += static_cast<std::size_t>(required);
    } else {
        std::uint64_t decoded_pixels = 0U;
        std::size_t cursor = data_offset;
        while (decoded_pixels < pixel_count) {
            if (cursor >= bytes.size()) {
                return core::Result<HeaderInfo>::failure(validation(
                    "RLE TGA packet stream is truncated"));
            }
            const std::uint8_t packet = bytes[cursor++];
            const std::uint64_t count = (packet & 0x7fU) + 1U;
            if (count > pixel_count - decoded_pixels) {
                return core::Result<HeaderInfo>::failure(validation(
                    "RLE TGA packet exceeds the declared pixel count"));
            }
            const std::uint64_t payload = (packet & 0x80U) != 0U
                ? pixel_bytes
                : count * pixel_bytes;
            if (payload > bytes.size() - cursor) {
                return core::Result<HeaderInfo>::failure(validation(
                    "RLE TGA packet payload is truncated"));
            }
            cursor += static_cast<std::size_t>(payload);
            decoded_pixels += count;
        }
        image_end = cursor;
    }

    constexpr std::array<std::uint8_t, 18U> tga_2_signature{
        'T', 'R', 'U', 'E', 'V', 'I', 'S', 'I', 'O', 'N', '-',
        'X', 'F', 'I', 'L', 'E', '.', 0U};
    constexpr std::size_t tga_footer_bytes = 26U;
    constexpr std::size_t tga_extension_bytes = 495U;
    if (bytes.size() >= tga_footer_bytes) {
        const std::size_t footer_offset = bytes.size() - tga_footer_bytes;
        const auto signature_offset = footer_offset + 8U;
        if (std::equal(tga_2_signature.begin(), tga_2_signature.end(),
                bytes.begin() + static_cast<std::ptrdiff_t>(signature_offset))) {
            const std::size_t extension_offset = read_le32(bytes, footer_offset);
            if (extension_offset != 0U) {
                if (extension_offset < image_end || extension_offset > footer_offset ||
                    footer_offset - extension_offset < tga_extension_bytes ||
                    read_le16(bytes, extension_offset) != tga_extension_bytes) {
                    return core::Result<HeaderInfo>::failure(validation(
                        "TGA 2.0 extension area is misplaced, truncated, or unsupported"));
                }
                const std::uint16_t gamma_numerator = read_le16(bytes, extension_offset + 478U);
                const std::uint16_t gamma_denominator = read_le16(bytes, extension_offset + 480U);
                const std::uint32_t color_correction_offset =
                    read_le32(bytes, extension_offset + 482U);
                info.has_color_encoding_metadata = gamma_numerator != 0U ||
                    gamma_denominator != 0U || color_correction_offset != 0U;
            }
        }
    }
    return core::Result<HeaderInfo>::success(info);
}

core::Result<HeaderInfo> inspect_dds(std::span<const std::uint8_t> bytes) {
    constexpr std::array<std::uint8_t, 4U> magic{'D', 'D', 'S', ' '};
    if (bytes.size() < 129U || !std::equal(magic.begin(), magic.end(), bytes.begin()) ||
        read_le32(bytes, 4U) != 124U || read_le32(bytes, 76U) != 32U) {
        return core::Result<HeaderInfo>::failure(invalid("DDS header is truncated or invalid"));
    }
    HeaderInfo info;
    info.format = TextureSourceFormat::dds;
    info.height = read_le32(bytes, 12U);
    info.width = read_le32(bytes, 16U);
    info.mip_levels = std::max(1U, read_le32(bytes, 28U));
    const std::uint32_t pixel_flags = read_le32(bytes, 80U);
    const std::uint32_t fourcc = read_le32(bytes, 84U);
    info.compressed = (pixel_flags & 0x4U) != 0U;
    std::size_t payload_offset = 128U;
    constexpr std::uint32_t dx10 =
        static_cast<std::uint32_t>('D') | (static_cast<std::uint32_t>('X') << 8U) |
        (static_cast<std::uint32_t>('1') << 16U) | (static_cast<std::uint32_t>('0') << 24U);
    if (info.compressed && fourcc == dx10) {
        if (bytes.size() < 149U) {
            return core::Result<HeaderInfo>::failure(invalid("DDS DX10 header is truncated"));
        }
        payload_offset = 148U;
        const std::uint32_t dxgi_format = read_le32(bytes, 128U);
        info.high_dynamic_range = dxgi_format == 95U || dxgi_format == 96U;
        if (dxgi_format == 98U || dxgi_format == 99U || info.high_dynamic_range) {
            info.channels = 4U;
        }
    } else if (!info.compressed) {
        const std::uint32_t rgb_bits = read_le32(bytes, 88U);
        if (rgb_bits == 0U || rgb_bits > 128U || rgb_bits % 8U != 0U) {
            return core::Result<HeaderInfo>::failure(validation(
                "DDS RGB bit depth is unsupported"));
        }
        info.channels = (pixel_flags & 0x1U) != 0U ? 4U : 3U;
        info.bit_depth = rgb_bits / info.channels;
    }
    if (payload_offset >= bytes.size()) {
        return core::Result<HeaderInfo>::failure(validation("DDS contains no image payload"));
    }
    return core::Result<HeaderInfo>::success(info);
}

bool read_cstring(
    std::span<const std::uint8_t> bytes,
    std::size_t& cursor,
    std::size_t end,
    std::string_view& value) {
    if (cursor >= end) return false;
    const std::size_t begin = cursor;
    while (cursor < end && bytes[cursor] != 0U) {
        if (cursor - begin >= 255U) return false;
        ++cursor;
    }
    if (cursor >= end) return false;
    value = std::string_view{
        reinterpret_cast<const char*>(bytes.data() + begin), cursor - begin};
    ++cursor;
    return true;
}

core::Result<HeaderInfo> inspect_exr(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 10U || read_le32(bytes, 0U) != 0x01312f76U) {
        return core::Result<HeaderInfo>::failure(invalid("EXR magic or header is invalid"));
    }
    HeaderInfo info;
    info.format = TextureSourceFormat::exr;
    info.high_dynamic_range = true;
    bool saw_data_window = false;
    bool saw_header_end = false;
    std::size_t cursor = 8U;
    while (cursor < bytes.size()) {
        std::string_view name;
        if (!read_cstring(bytes, cursor, bytes.size(), name)) {
            return core::Result<HeaderInfo>::failure(invalid("EXR attribute name is truncated"));
        }
        if (name.empty()) {
            saw_header_end = true;
            break;
        }
        std::string_view type;
        if (!read_cstring(bytes, cursor, bytes.size(), type) ||
            bytes.size() - cursor < 4U) {
            return core::Result<HeaderInfo>::failure(invalid("EXR attribute type is truncated"));
        }
        const std::uint32_t size = read_le32(bytes, cursor);
        cursor += 4U;
        if (size > 16U * 1024U * 1024U || size > bytes.size() - cursor) {
            return core::Result<HeaderInfo>::failure(validation(
                "EXR attribute payload exceeds its bounds"));
        }
        const std::size_t value_end = cursor + size;
        if (name == "dataWindow" && type == "box2i") {
            if (size != 16U) {
                return core::Result<HeaderInfo>::failure(validation(
                    "EXR dataWindow must be a box2i"));
            }
            const std::int32_t minimum_x = static_cast<std::int32_t>(read_le32(bytes, cursor));
            const std::int32_t minimum_y = static_cast<std::int32_t>(read_le32(bytes, cursor + 4U));
            const std::int32_t maximum_x = static_cast<std::int32_t>(read_le32(bytes, cursor + 8U));
            const std::int32_t maximum_y = static_cast<std::int32_t>(read_le32(bytes, cursor + 12U));
            const std::int64_t width =
                static_cast<std::int64_t>(maximum_x) - minimum_x + 1;
            const std::int64_t height =
                static_cast<std::int64_t>(maximum_y) - minimum_y + 1;
            if (width <= 0 || height <= 0 ||
                width > std::numeric_limits<std::uint32_t>::max() ||
                height > std::numeric_limits<std::uint32_t>::max()) {
                return core::Result<HeaderInfo>::failure(validation(
                    "EXR dataWindow dimensions are invalid"));
            }
            info.width = static_cast<std::uint32_t>(width);
            info.height = static_cast<std::uint32_t>(height);
            saw_data_window = true;
        } else if (name == "channels" && type == "chlist") {
            std::size_t channel_cursor = cursor;
            std::uint32_t channels = 0U;
            std::uint32_t bit_depth = 0U;
            while (channel_cursor < value_end) {
                std::string_view channel_name;
                if (!read_cstring(bytes, channel_cursor, value_end, channel_name)) {
                    return core::Result<HeaderInfo>::failure(validation(
                        "EXR channel list is malformed"));
                }
                if (channel_name.empty()) break;
                if (value_end - channel_cursor < 16U || channels == 4U) {
                    return core::Result<HeaderInfo>::failure(validation(
                        "EXR channel list exceeds the public channel bound"));
                }
                const std::uint32_t pixel_type = read_le32(bytes, channel_cursor);
                if (pixel_type > 2U) {
                    return core::Result<HeaderInfo>::failure(validation(
                        "EXR channel pixel type is unsupported"));
                }
                bit_depth = std::max(bit_depth, pixel_type == 1U ? 16U : 32U);
                channel_cursor += 16U;
                ++channels;
            }
            info.channels = channels;
            info.bit_depth = bit_depth;
        }
        cursor = value_end;
    }
    if (!saw_header_end || !saw_data_window || cursor >= bytes.size()) {
        return core::Result<HeaderInfo>::failure(validation(
            "EXR requires a terminated header, dataWindow, and pixel payload"));
    }
    return core::Result<HeaderInfo>::success(info);
}

} // namespace

const char* texture_source_format_name(TextureSourceFormat format) noexcept {
    switch (format) {
    case TextureSourceFormat::png: return "png";
    case TextureSourceFormat::jpeg: return "jpeg";
    case TextureSourceFormat::tga: return "tga";
    case TextureSourceFormat::dds: return "dds";
    case TextureSourceFormat::exr: return "exr";
    case TextureSourceFormat::pfm: return "pfm";
    }
    return "unknown";
}

const char* texture_source_media_type(TextureSourceFormat format) noexcept {
    switch (format) {
    case TextureSourceFormat::png: return "image/png";
    case TextureSourceFormat::jpeg: return "image/jpeg";
    case TextureSourceFormat::tga: return "image/x-tga";
    case TextureSourceFormat::dds: return "image/vnd-ms.dds";
    case TextureSourceFormat::exr: return "image/x-exr";
    case TextureSourceFormat::pfm: return "image/x-portable-floatmap";
    }
    return "application/octet-stream";
}

core::Result<void> TextureSourceLimits::validate() const {
    if (max_source_bytes == 0U || max_dimension == 0U || max_pixels == 0U ||
        max_mip_levels == 0U || max_mip_levels > 32U) {
        return core::Result<void>::failure(invalid(
            "texture source limits must be finite, non-zero, and bounded"));
    }
    return core::Result<void>::success();
}

core::Result<void> TextureSourceAdmission::validate(
    const TextureSourceLimits& limits) const {
    if (auto result = limits.validate(); !result) return result;
    if (stage != TextureSourceStage::container_inspected &&
        stage != TextureSourceStage::decoded) {
        return core::Result<void>::failure(validation("texture source stage is invalid"));
    }
    if (source.bytes == 0U || source.bytes > limits.max_source_bytes ||
        source.digest.is_zero() || source.media_type != texture_source_media_type(format) ||
        width == 0U || height == 0U || width > limits.max_dimension ||
        height > limits.max_dimension || mip_levels == 0U ||
        mip_levels > limits.max_mip_levels || channels > 4U || bit_depth > 32U) {
        return core::Result<void>::failure(validation(
            "texture source admission exceeds its identity, extent, or format bounds"));
    }
    const std::uint64_t pixels = static_cast<std::uint64_t>(width) * height;
    if (pixels == 0U || pixels > limits.max_pixels ||
        (stage == TextureSourceStage::decoded && (channels == 0U || bit_depth == 0U))) {
        return core::Result<void>::failure(validation(
            "texture source pixel count or decoded channel contract is invalid"));
    }
    return core::Result<void>::success();
}

core::Result<TextureSourceAdmission> inspect_texture_source(
    std::span<const std::uint8_t> bytes,
    std::string_view declared_media_type,
    const TextureSourceLimits& limits) {
    if (auto result = limits.validate(); !result) {
        return core::Result<TextureSourceAdmission>::failure(result.error());
    }
    if (bytes.empty() || bytes.size() > limits.max_source_bytes ||
        declared_media_type.size() > 127U ||
        !std::all_of(declared_media_type.begin(), declared_media_type.end(), [](unsigned char value) {
            return value >= 0x21U && value <= 0x7eU;
        })) {
        return core::Result<TextureSourceAdmission>::failure(invalid(
            "texture source bytes or declared media type exceed admission bounds"));
    }

    core::Result<HeaderInfo> inspected = [&]() -> core::Result<HeaderInfo> {
        constexpr std::array<std::uint8_t, 8U> png{
            0x89U, 'P', 'N', 'G', 0x0dU, 0x0aU, 0x1aU, 0x0aU};
        if (bytes.size() >= png.size() && std::equal(png.begin(), png.end(), bytes.begin())) {
            return inspect_png(bytes);
        }
        if (bytes.size() >= 2U && bytes[0U] == 0xffU && bytes[1U] == 0xd8U) {
            return inspect_jpeg(bytes);
        }
        if (bytes.size() >= 4U && bytes[0U] == 'D' && bytes[1U] == 'D' &&
            bytes[2U] == 'S' && bytes[3U] == ' ') {
            return inspect_dds(bytes);
        }
        if (bytes.size() >= 4U && read_le32(bytes, 0U) == 0x01312f76U) {
            return inspect_exr(bytes);
        }
        if (bytes.size() >= 3U && bytes[0]=='P' && bytes[1]=='F' && bytes[2]=='\n') {
            try {
                const auto image=decode_linear_pfm(bytes);
                HeaderInfo info; info.format=TextureSourceFormat::pfm; info.width=image.width; info.height=image.height;
                info.channels=3U; info.bit_depth=32U; info.high_dynamic_range=true;
                return core::Result<HeaderInfo>::success(info);
            } catch(const std::exception& e) {
                return core::Result<HeaderInfo>::failure(invalid(e.what()));
            }
        }
        return inspect_tga(bytes);
    }();
    if (!inspected) return core::Result<TextureSourceAdmission>::failure(inspected.error());
    if (!media_type_matches(inspected.value().format, declared_media_type)) {
        return core::Result<TextureSourceAdmission>::failure(validation(
            "declared texture media type does not match inspected source bytes"));
    }

    TextureSourceAdmission admission;
    admission.format = inspected.value().format;
    admission.stage = TextureSourceStage::container_inspected;
    admission.source = {
        sha256(bytes),
        static_cast<std::uint64_t>(bytes.size()),
        texture_source_media_type(inspected.value().format),
    };
    admission.width = inspected.value().width;
    admission.height = inspected.value().height;
    admission.channels = inspected.value().channels;
    admission.bit_depth = inspected.value().bit_depth;
    admission.mip_levels = inspected.value().mip_levels;
    admission.compressed = inspected.value().compressed;
    admission.high_dynamic_range = inspected.value().high_dynamic_range;
    admission.has_color_encoding_metadata =
        inspected.value().has_color_encoding_metadata;
    if (auto result = admission.validate(limits); !result) {
        return core::Result<TextureSourceAdmission>::failure(result.error());
    }
    return core::Result<TextureSourceAdmission>::success(std::move(admission));
}

core::Result<void> DecodedRgba16Texture::validate(
    const TextureSourceLimits& limits) const {
    if (auto result = admission.validate(limits); !result) return result;
    if (admission.stage != TextureSourceStage::decoded ||
        admission.format != TextureSourceFormat::png || admission.channels != 4U ||
        admission.bit_depth != 16U) {
        return core::Result<void>::failure(validation(
            "decoded RGBA16 texture admission does not match its pixel contract"));
    }
    const std::uint64_t pixels_count =
        static_cast<std::uint64_t>(admission.width) * admission.height;
    if (pixels_count > std::numeric_limits<std::uint64_t>::max() / 4U)
        return core::Result<void>::failure(validation("decoded RGBA16 sample count overflows"));
    const std::uint64_t expected = pixels_count * 4U;
    if (expected != pixels.size()) {
        return core::Result<void>::failure(validation(
            "decoded RGBA16 texture sample count does not match its extent"));
    }
    return core::Result<void>::success();
}

core::Result<void> DecodedRgba8Texture::validate(
    const TextureSourceLimits& limits) const {
    if (auto result = admission.validate(limits); !result) return result;
    const bool supported_decoded_format =
        admission.format == TextureSourceFormat::png ||
        admission.format == TextureSourceFormat::jpeg ||
        admission.format == TextureSourceFormat::tga;
    if (admission.stage != TextureSourceStage::decoded || admission.channels != 4U ||
        admission.bit_depth != 8U || !supported_decoded_format) {
        return core::Result<void>::failure(validation(
            "decoded RGBA8 texture admission does not match its pixel contract"));
    }
    const std::uint64_t expected =
        static_cast<std::uint64_t>(admission.width) * admission.height * 4U;
    if (expected != pixels.size()) {
        return core::Result<void>::failure(validation(
            "decoded RGBA8 texture byte count does not match its extent"));
    }
    return core::Result<void>::success();
}

core::Result<DecodedRgba8Texture> decode_tga_rgba8(
    std::span<const std::uint8_t> bytes,
    const TextureSourceLimits& limits) {
    auto inspected = inspect_texture_source(bytes, "image/x-tga", limits);
    if (!inspected) {
        return core::Result<DecodedRgba8Texture>::failure(inspected.error());
    }
    if (inspected.value().format != TextureSourceFormat::tga) {
        return core::Result<DecodedRgba8Texture>::failure(validation(
            "TGA decoder received a different admitted source format"));
    }
    if (inspected.value().has_color_encoding_metadata) {
        return core::Result<DecodedRgba8Texture>::failure(core::Diagnostic(
            core::ErrorCode::unsupported,
            "TGA color metadata is unsupported by the RGBA8 decode path"));
    }

    const std::size_t source_pixel_bytes = inspected.value().bit_depth / 8U;
    const std::uint64_t pixel_count =
        static_cast<std::uint64_t>(inspected.value().width) * inspected.value().height;
    const std::uint64_t source_bytes = pixel_count * source_pixel_bytes;
    if (source_bytes > std::numeric_limits<std::size_t>::max()) {
        return core::Result<DecodedRgba8Texture>::failure(validation(
            "TGA decoded payload exceeds addressable memory"));
    }
    std::vector<std::uint8_t> source_pixels;
    source_pixels.reserve(static_cast<std::size_t>(source_bytes));
    std::size_t cursor = 18U + bytes[0U];
    if (bytes[2U] == 2U) {
        source_pixels.insert(
            source_pixels.end(),
            bytes.begin() + static_cast<std::ptrdiff_t>(cursor),
            bytes.begin() + static_cast<std::ptrdiff_t>(
                cursor + static_cast<std::size_t>(source_bytes)));
    } else {
        while (source_pixels.size() < source_bytes) {
            const std::uint8_t packet = bytes[cursor++];
            const std::size_t count = (packet & 0x7fU) + 1U;
            if ((packet & 0x80U) != 0U) {
                const auto pixel = bytes.subspan(cursor, source_pixel_bytes);
                cursor += source_pixel_bytes;
                for (std::size_t index = 0U; index < count; ++index) {
                    source_pixels.insert(source_pixels.end(), pixel.begin(), pixel.end());
                }
            } else {
                const std::size_t packet_bytes = count * source_pixel_bytes;
                source_pixels.insert(
                    source_pixels.end(),
                    bytes.begin() + static_cast<std::ptrdiff_t>(cursor),
                    bytes.begin() + static_cast<std::ptrdiff_t>(cursor + packet_bytes));
                cursor += packet_bytes;
            }
        }
    }
    if (source_pixels.size() != source_bytes) {
        return core::Result<DecodedRgba8Texture>::failure(validation(
            "TGA decoder produced an inconsistent source-pixel count"));
    }

    DecodedRgba8Texture decoded;
    decoded.admission = inspected.value();
    decoded.admission.stage = TextureSourceStage::decoded;
    decoded.admission.channels = 4U;
    decoded.admission.bit_depth = 8U;
    decoded.pixels.resize(static_cast<std::size_t>(pixel_count * 4U));
    const bool origin_right = (bytes[17U] & 0x10U) != 0U;
    const bool origin_top = (bytes[17U] & 0x20U) != 0U;
    const bool authored_alpha = source_pixel_bytes == 4U && (bytes[17U] & 0x0fU) == 8U;
    for (std::uint64_t linear = 0U; linear < pixel_count; ++linear) {
        const std::uint32_t row = static_cast<std::uint32_t>(
            linear / inspected.value().width);
        const std::uint32_t column = static_cast<std::uint32_t>(
            linear % inspected.value().width);
        const std::uint32_t x = origin_right
            ? inspected.value().width - 1U - column
            : column;
        const std::uint32_t y = origin_top
            ? row
            : inspected.value().height - 1U - row;
        const std::size_t source_offset =
            static_cast<std::size_t>(linear) * source_pixel_bytes;
        const std::size_t destination_offset =
            (static_cast<std::size_t>(y) * inspected.value().width + x) * 4U;
        decoded.pixels[destination_offset] = source_pixels[source_offset + 2U];
        decoded.pixels[destination_offset + 1U] = source_pixels[source_offset + 1U];
        decoded.pixels[destination_offset + 2U] = source_pixels[source_offset];
        decoded.pixels[destination_offset + 3U] = authored_alpha
            ? source_pixels[source_offset + 3U]
            : 255U;
    }
    if (auto result = decoded.validate(limits); !result) {
        return core::Result<DecodedRgba8Texture>::failure(result.error());
    }
    return core::Result<DecodedRgba8Texture>::success(std::move(decoded));
}

} // namespace carto::assets
