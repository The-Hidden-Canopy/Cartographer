#include <carto/assets/texture_source.hpp>
#include <carto/assets/texture_image_decoder.hpp>
#include <carto/assets/texture_mip.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <initializer_list>
#include <cmath>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void append_be32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xffU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xffU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xffU));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xffU));
}

void append_le32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    for (unsigned shift = 0U; shift < 32U; shift += 8U) {
        bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

void append_cstring(std::vector<std::uint8_t>& bytes, std::string_view value) {
    bytes.insert(bytes.end(), value.begin(), value.end());
    bytes.push_back(0U);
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

void append_png_chunk(
    std::vector<std::uint8_t>& bytes,
    std::string_view type,
    std::span<const std::uint8_t> payload) {
    require(type.size() == 4U, "PNG test chunk type is four bytes");
    append_be32(bytes, static_cast<std::uint32_t>(payload.size()));
    const std::size_t crc_begin = bytes.size();
    bytes.insert(bytes.end(), type.begin(), type.end());
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    append_be32(bytes, png_crc32(std::span<const std::uint8_t>{bytes}.subspan(crc_begin)));
}

std::vector<std::uint8_t> png_fixture() {
    std::vector<std::uint8_t> bytes{
        0x89U, 'P', 'N', 'G', 0x0dU, 0x0aU, 0x1aU, 0x0aU};
    std::array<std::uint8_t, 13U> ihdr{};
    ihdr[3U] = 2U;
    ihdr[7U] = 1U;
    ihdr[8U] = 8U;
    ihdr[9U] = 6U;
    append_png_chunk(bytes, "IHDR", ihdr);
    constexpr std::array<std::uint8_t, 1U> idat{0U};
    append_png_chunk(bytes, "IDAT", idat);
    append_png_chunk(bytes, "IEND", std::span<const std::uint8_t>{});
    return bytes;
}

std::vector<std::uint8_t> png_fixture_with_chunks(
    std::uint8_t color_type,
    std::span<const std::pair<std::string_view, std::span<const std::uint8_t>>> before_idat,
    std::span<const std::pair<std::string_view, std::span<const std::uint8_t>>> after_idat = {}) {
    std::vector<std::uint8_t> bytes{
        0x89U, 'P', 'N', 'G', 0x0dU, 0x0aU, 0x1aU, 0x0aU};
    std::array<std::uint8_t, 13U> ihdr{};
    ihdr[3U] = 2U;
    ihdr[7U] = 1U;
    ihdr[8U] = 8U;
    ihdr[9U] = color_type;
    append_png_chunk(bytes, "IHDR", ihdr);
    for (const auto& [type, payload] : before_idat) {
        append_png_chunk(bytes, type, payload);
    }
    constexpr std::array<std::uint8_t, 1U> idat{0U};
    append_png_chunk(bytes, "IDAT", idat);
    for (const auto& [type, payload] : after_idat) {
        append_png_chunk(bytes, type, payload);
    }
    append_png_chunk(bytes, "IEND", std::span<const std::uint8_t>{});
    return bytes;
}

std::vector<std::uint8_t> inspection_jpeg_fixture(bool include_scan = true) {
    std::vector<std::uint8_t> bytes{
        0xffU, 0xd8U,
        0xffU, 0xc0U, 0x00U, 0x11U,
        0x08U, 0x00U, 0x01U, 0x00U, 0x02U, 0x03U,
        0x01U, 0x11U, 0x00U,
        0x02U, 0x11U, 0x00U,
        0x03U, 0x11U, 0x00U,
    };
    if (include_scan) {
        bytes.insert(bytes.end(), {
            0xffU, 0xdaU, 0x00U, 0x0cU,
            0x03U, 0x01U, 0x00U, 0x02U, 0x11U, 0x03U, 0x11U,
            0x00U, 0x3fU, 0x00U, 0x00U,
        });
    }
    bytes.insert(bytes.end(), {0xffU, 0xd9U});
    return bytes;
}

std::vector<std::uint8_t> jpeg_fixture() {
    // One 8-bit grayscale block: zero DC difference and EOB, padded with ones.
    std::vector<std::uint8_t> bytes{0xffU, 0xd8U, 0xffU, 0xdbU, 0U, 67U, 0U};
    bytes.insert(bytes.end(), 64U, 1U);
    bytes.insert(bytes.end(), {
        0xffU, 0xc0U, 0U, 11U, 8U, 0U, 1U, 0U, 1U, 1U, 1U, 0x11U, 0U,
        0xffU, 0xc4U, 0U, 38U,
        0U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
        0x10U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
        0xffU, 0xdaU, 0U, 8U, 1U, 1U, 0U, 0U, 63U, 0U, 0x3fU, 0xffU, 0xd9U,
    });
    return bytes;
}

std::vector<std::uint8_t> decodable_png_fixture() {
    std::vector<std::uint8_t> bytes{0x89U, 'P', 'N', 'G', 0x0dU, 0x0aU, 0x1aU, 0x0aU};
    std::array<std::uint8_t, 13U> ihdr{};
    ihdr[3U] = 1U;
    ihdr[7U] = 1U;
    ihdr[8U] = 8U;
    ihdr[9U] = 6U;
    append_png_chunk(bytes, "IHDR", ihdr);
    // Zlib stored block: filter byte followed by one opaque red RGBA pixel.
    constexpr std::array<std::uint8_t, 16U> idat{
        0x78U, 0x01U, 0x01U, 0x05U, 0x00U, 0xfaU, 0xffU, 0x00U,
        0xffU, 0x00U, 0x00U, 0xffU, 0x05U, 0x00U, 0x01U, 0xffU};
    append_png_chunk(bytes, "IDAT", idat);
    append_png_chunk(bytes, "IEND", std::span<const std::uint8_t>{});
    return bytes;
}

std::vector<std::uint8_t> png16_fixture(
    std::uint8_t width, std::uint8_t height, std::uint8_t color_type,
    std::span<const std::uint8_t> rows, std::span<const std::uint8_t> transparency = {},
    bool adam7 = false, bool late_transparency = false) {
    std::vector<std::uint8_t> bytes{0x89U, 'P', 'N', 'G', 0x0dU, 0x0aU, 0x1aU, 0x0aU};
    const std::array<std::uint8_t, 13U> ihdr{
        0U, 0U, 0U, width, 0U, 0U, 0U, height, 16U, color_type,
        0U, 0U, static_cast<std::uint8_t>(adam7)};
    append_png_chunk(bytes, "IHDR", ihdr);
    if (!transparency.empty() && !late_transparency) {
        append_png_chunk(bytes, "tRNS", transparency);
    }
    require(rows.size() <= 255U, "fixture fits a single short stored block");
    const auto len = static_cast<std::uint8_t>(rows.size());
    std::vector<std::uint8_t> idat{0x78U, 0x01U, 0x01U, len, 0U,
        static_cast<std::uint8_t>(len ^ 0xffU), 0xffU};
    idat.insert(idat.end(), rows.begin(), rows.end());
    std::uint32_t sum = 1U;
    std::uint32_t rolling_sum = 0U;
    for (const auto byte : rows) {
        sum = (sum + byte) % 65521U;
        rolling_sum = (rolling_sum + sum) % 65521U;
    }
    append_be32(idat, (rolling_sum << 16U) | sum);
    append_png_chunk(bytes, "IDAT", idat);
    if (late_transparency) append_png_chunk(bytes, "tRNS", transparency);
    append_png_chunk(bytes, "IEND", std::span<const std::uint8_t>{});
    return bytes;
}

void png16_decoding_preserves_sample_codes_and_source_binding() {
    using namespace carto::assets;
    // Two grayscale-alpha samples per row, filtered with Sub, Up, Average, and Paeth.
    constexpr std::array<std::uint8_t, 36U> gray_alpha_rows{
        1U, 0x12U, 0x34U, 0xffU, 0U, 0U, 1U, 1U, 0xffU,
        2U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U,
        3U, 9U, 0x18U, 0U, 2U, 0U, 2U, 0xffU, 0xfdU,
        4U, 0U, 0U, 0U, 0U, 1U, 1U, 1U, 1U,
    };
    const auto gray_alpha = png16_fixture(2U, 4U, 4U, gray_alpha_rows);
    const auto source = inspect_texture_source(gray_alpha);
    const auto decoded = decode_png_rgba16(gray_alpha);
    require(source && decoded && decoded.value().admission.source.digest == source.value().source.digest &&
            decoded.value().pixels == std::vector<std::uint16_t>{
                0x1234U, 0x1234U, 0x1234U, 0xff00U, 0x1235U, 0x1235U, 0x1235U, 0x00ffU,
                0x1335U, 0x1335U, 0x1335U, 0x0001U, 0x1336U, 0x1336U, 0x1336U, 0x0100U,
                0x1232U, 0x1232U, 0x1232U, 0x0002U, 0x1236U, 0x1236U, 0x1236U, 0xfffeU,
                0x1232U, 0x1232U, 0x1232U, 0x0002U, 0x1337U, 0x1337U, 0x1337U, 0x00ffU},
            "16-bit byte filters preserve grayscale and alpha sample codes and source identity");
#ifndef _WIN32
    const auto preview = decode_texture_image_rgba8(gray_alpha, source.value().source.digest, 2U, 4U);
    constexpr std::array<std::uint8_t, 8U> first_preview_row{18U, 18U, 18U, 254U, 18U, 18U, 18U, 1U};
    require(preview && preview.value().pixels.size() == 32U && std::equal(
                first_preview_row.begin(), first_preview_row.end(), preview.value().pixels.begin()),
            "portable preview explicitly quantizes exact source samples to RGBA8");
    require(!decode_texture_image_rgba8(gray_alpha, {}, 2U, 4U),
            "portable preview rejects a foreign source digest");
#endif

    constexpr std::array<std::uint8_t, 13U> rgb_row{0U, 0U, 1U, 0U, 2U, 0U, 3U,
        0U, 1U, 0U, 2U, 0U, 4U};
    constexpr std::array<std::uint8_t, 6U> rgb_key{0U, 1U, 0U, 2U, 0U, 3U};
    const auto keyed = decode_png_rgba16(png16_fixture(2U, 1U, 2U, rgb_row, rgb_key));
    require(keyed && keyed.value().pixels == std::vector<std::uint16_t>{1U, 2U, 3U, 0U, 1U, 2U, 4U, 65535U},
            "RGB transparency matches all sixteen bits and preserves the hidden color");
    require(!decode_png_rgba16(png16_fixture(2U, 1U, 2U, rgb_row, std::span{rgb_key}.first(2U))),
            "short truecolor transparency keys are rejected");
    require(!decode_png_rgba16(png16_fixture(2U, 1U, 2U, rgb_row, rgb_key, false, true)),
            "transparency keys after image data are rejected");

    // Only Adam7 passes 1, 6 and 7 carry samples in this 2x2 image.
    constexpr std::array<std::uint8_t, 11U> interlaced_rows{
        0U, 0x12U, 0x34U, 2U, 0x23U, 0x45U, 1U, 0x34U, 0x56U, 0x11U, 0x11U};
    constexpr std::array<std::uint8_t, 2U> gray_key{0x23U, 0x45U};
    const auto adam7 = decode_png_rgba16(png16_fixture(2U, 2U, 0U, interlaced_rows, gray_key, true));
    require(adam7 && adam7.value().pixels == std::vector<std::uint16_t>{
                0x1234U, 0x1234U, 0x1234U, 65535U, 0x2345U, 0x2345U, 0x2345U, 0U,
                0x3456U, 0x3456U, 0x3456U, 65535U, 0x4567U, 0x4567U, 0x4567U, 65535U},
            "Adam7 reassembles row-major pixels and resets previous-row state between passes");
}

std::vector<std::uint8_t> tga_fixture() {
    std::vector<std::uint8_t> bytes(18U, 0U);
    bytes[2U] = 2U;
    bytes[12U] = 2U;
    bytes[14U] = 1U;
    bytes[16U] = 24U;
    bytes.insert(bytes.end(), {0U, 0U, 255U, 0U, 255U, 0U});
    return bytes;
}

std::vector<std::uint8_t> tga_fixture_with_extension(bool has_color_metadata) {
    auto bytes = tga_fixture();
    const std::uint32_t extension_offset = static_cast<std::uint32_t>(bytes.size());
    const std::size_t extension_begin = bytes.size();
    bytes.resize(bytes.size() + 495U, 0U);
    bytes[extension_begin] = 0xefU;
    bytes[extension_begin + 1U] = 0x01U;
    if (has_color_metadata) {
        bytes[extension_begin + 478U] = 22U;
        bytes[extension_begin + 480U] = 10U;
    }
    append_le32(bytes, extension_offset);
    append_le32(bytes, 0U);
    constexpr std::array<std::uint8_t, 18U> signature{
        'T', 'R', 'U', 'E', 'V', 'I', 'S', 'I', 'O', 'N', '-',
        'X', 'F', 'I', 'L', 'E', '.', 0U};
    bytes.insert(bytes.end(), signature.begin(), signature.end());
    return bytes;
}

std::vector<std::uint8_t> rgba_tga_fixture(
    std::uint16_t width,
    std::uint16_t height,
    std::span<const std::uint8_t> rgba) {
    require(rgba.size() == static_cast<std::size_t>(width) * height * 4U,
            "RGBA TGA fixture has the declared pixel count");
    std::vector<std::uint8_t> bytes(18U, 0U);
    bytes[2U] = 2U;
    bytes[12U] = static_cast<std::uint8_t>(width & 0xffU);
    bytes[13U] = static_cast<std::uint8_t>(width >> 8U);
    bytes[14U] = static_cast<std::uint8_t>(height & 0xffU);
    bytes[15U] = static_cast<std::uint8_t>(height >> 8U);
    bytes[16U] = 32U;
    bytes[17U] = 0x28U;
    for (std::size_t offset = 0U; offset < rgba.size(); offset += 4U) {
        bytes.insert(bytes.end(), {
            rgba[offset + 2U], rgba[offset + 1U], rgba[offset], rgba[offset + 3U]});
    }
    return bytes;
}

std::vector<std::uint8_t> dds_fixture() {
    std::vector<std::uint8_t> bytes(128U, 0U);
    bytes[0U] = 'D'; bytes[1U] = 'D'; bytes[2U] = 'S'; bytes[3U] = ' ';
    const auto write = [&bytes](std::size_t offset, std::uint32_t value) {
        for (unsigned shift = 0U; shift < 32U; shift += 8U) {
            bytes[offset++] = static_cast<std::uint8_t>((value >> shift) & 0xffU);
        }
    };
    write(4U, 124U);
    write(12U, 4U);
    write(16U, 4U);
    write(28U, 1U);
    write(76U, 32U);
    write(80U, 0x41U);
    write(88U, 32U);
    bytes.push_back(0U);
    return bytes;
}

std::vector<std::uint8_t> exr_fixture() {
    std::vector<std::uint8_t> bytes;
    append_le32(bytes, 0x01312f76U);
    append_le32(bytes, 2U);

    append_cstring(bytes, "dataWindow");
    append_cstring(bytes, "box2i");
    append_le32(bytes, 16U);
    append_le32(bytes, 0U);
    append_le32(bytes, 0U);
    append_le32(bytes, 1U);
    append_le32(bytes, 0U);

    std::vector<std::uint8_t> channels;
    for (const std::string_view name : {"R", "G", "B"}) {
        append_cstring(channels, name);
        append_le32(channels, 1U);
        channels.insert(channels.end(), {0U, 0U, 0U, 0U});
        append_le32(channels, 1U);
        append_le32(channels, 1U);
    }
    channels.push_back(0U);
    append_cstring(bytes, "channels");
    append_cstring(bytes, "chlist");
    append_le32(bytes, static_cast<std::uint32_t>(channels.size()));
    bytes.insert(bytes.end(), channels.begin(), channels.end());
    bytes.push_back(0U);
    bytes.push_back(0U);
    return bytes;
}

void supported_sources_are_digest_bound_without_decode_claims() {
    using namespace carto::assets;
    const struct Case {
        std::vector<std::uint8_t> bytes;
        TextureSourceFormat format;
        const char* media_type;
        std::uint32_t width;
        std::uint32_t height;
    } cases[] = {
        {png_fixture(), TextureSourceFormat::png, "image/png", 2U, 1U},
        {jpeg_fixture(), TextureSourceFormat::jpeg, "image/jpeg", 1U, 1U},
        {tga_fixture(), TextureSourceFormat::tga, "image/x-tga", 2U, 1U},
        {dds_fixture(), TextureSourceFormat::dds, "image/vnd-ms.dds", 4U, 4U},
        {exr_fixture(), TextureSourceFormat::exr, "image/x-exr", 2U, 1U},
    };
    for (const auto& test : cases) {
        const auto first = inspect_texture_source(test.bytes, test.media_type);
        const auto second = inspect_texture_source(test.bytes, test.media_type);
        require(first && second, "supported texture source is structurally admitted");
        require(first.value().format == test.format &&
                    first.value().stage == TextureSourceStage::container_inspected &&
                    first.value().width == test.width && first.value().height == test.height &&
                    first.value().source.bytes == test.bytes.size() &&
                    first.value().source.digest == second.value().source.digest &&
                    first.value().source.media_type == test.media_type,
                "texture admission records deterministic bounded source evidence");
        require(static_cast<bool>(first.value().validate()),
                "texture admission validates without claiming decoded pixels");
    }
}

void malformed_and_mislabeled_sources_fail_closed() {
    using namespace carto::assets;
    const auto png = png_fixture();
    require(!inspect_texture_source({}, "image/png"), "empty texture source is rejected");
    require(!inspect_texture_source(png, "image/jpeg"),
            "declared media type cannot disagree with inspected bytes");
    require(!inspect_texture_source(png, "image/png\nprivate"),
            "unsafe declared media type is rejected");

    auto bad_crc = png;
    bad_crc[24U] ^= 1U;
    require(!inspect_texture_source(bad_crc), "PNG CRC corruption is rejected");
    auto trailing_png = png;
    trailing_png.push_back(0U);
    require(!inspect_texture_source(trailing_png), "PNG polyglot trailing data is rejected");

    auto jpeg = jpeg_fixture();
    jpeg.pop_back();
    require(!inspect_texture_source(jpeg), "JPEG without a complete EOI is rejected");
    require(!inspect_texture_source(inspection_jpeg_fixture(false)),
            "JPEG frame headers without a scan are not admitted as image data");
    auto malformed_scan = inspection_jpeg_fixture();
    malformed_scan[24U] = 8U;
    require(!inspect_texture_source(malformed_scan),
            "JPEG scan component count must agree with its segment length");
    auto tga = tga_fixture();
    tga.resize(18U);
    require(!inspect_texture_source(tga), "truncated TGA pixel payload is rejected");
    auto dds = dds_fixture();
    dds.resize(128U);
    require(!inspect_texture_source(dds), "DDS without image payload is rejected");
    auto exr = exr_fixture();
    exr.resize(8U);
    require(!inspect_texture_source(exr), "EXR without bounded attributes is rejected");
    const std::array<std::uint8_t, 32U> random{};
    require(!inspect_texture_source(random), "unknown zero-filled source is rejected");

    const TextureSourceLimits tiny{
        .max_source_bytes = 1024U,
        .max_dimension = 1U,
        .max_pixels = 1U,
        .max_mip_levels = 1U,
    };
    require(!inspect_texture_source(png, "image/png", tiny),
            "source dimensions beyond configured admission limits are rejected");

    auto inspected = inspect_texture_source(png);
    require(static_cast<bool>(inspected), "decoded-stage adversarial fixture begins valid");
    inspected.value().stage = TextureSourceStage::decoded;
    inspected.value().channels = 0U;
    require(!inspected.value().validate(),
            "container inspection cannot be relabeled as decoded evidence without channels");
}

void png_transparency_is_validated_at_container_admission() {
    using namespace carto::assets;
    using Chunk = std::pair<std::string_view, std::span<const std::uint8_t>>;
    constexpr std::array<std::uint8_t, 6U> key{0U, 1U, 0U, 2U, 0U, 3U};
    constexpr std::array<std::uint8_t, 3U> palette{255U, 0U, 0U};
    constexpr std::array<std::uint8_t, 1U> alpha{19U};
    const std::array rgb_key{Chunk{"tRNS", key}};
    require(static_cast<bool>(inspect_texture_source(png_fixture_with_chunks(2U, rgb_key))),
            "a single truecolor key is valid inspected metadata");
    const std::array duplicate{rgb_key[0], rgb_key[0]};
    require(!inspect_texture_source(png_fixture_with_chunks(2U, duplicate)),
            "duplicate truecolor keys fail at source admission");
    const std::array empty_key{Chunk{"tRNS", {}}};
    require(!inspect_texture_source(png_fixture_with_chunks(2U, empty_key)),
            "empty truecolor keys cannot grant an opaque fallback");
    require(!inspect_texture_source(png_fixture_with_chunks(6U, rgb_key)),
            "explicit alpha formats cannot also declare a key");
    require(!inspect_texture_source(png_fixture_with_chunks(2U, {}, rgb_key)),
            "a key after image data fails at source admission");
    const std::array palette_alpha{Chunk{"PLTE", palette}, Chunk{"tRNS", alpha}};
    require(static_cast<bool>(inspect_texture_source(png_fixture_with_chunks(3U, palette_alpha))),
            "indexed transparency can follow its palette");
    const std::array misplaced{palette_alpha[1], palette_alpha[0]};
    require(!inspect_texture_source(png_fixture_with_chunks(3U, misplaced)),
            "indexed transparency must follow its palette");
    const std::array oversized{palette_alpha[0], Chunk{"tRNS", key}};
    require(!inspect_texture_source(png_fixture_with_chunks(3U, oversized)),
            "indexed alpha cannot outnumber palette entries");
}

void png_chunk_semantics_fail_closed_and_keep_legal_metadata() {
    using namespace carto::assets;
    constexpr std::array<std::uint8_t, 1U> payload{0U};
    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 1U>
        unknown_critical{{{"ABCD", payload}}};
    require(!inspect_texture_source(png_fixture_with_chunks(6U, unknown_critical)),
            "unknown critical PNG chunks are rejected before codec interpretation");

    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 1U>
        invalid_reserved_bit{{{"abca", payload}}};
    require(!inspect_texture_source(png_fixture_with_chunks(6U, invalid_reserved_bit)),
            "PNG chunk types with a lowercase reserved bit are rejected");

    constexpr std::array<std::uint8_t, 8U> animation_control{
        0U, 0U, 0U, 2U, 0U, 0U, 0U, 0U};
    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 1U>
        animated_control{{{"acTL", animation_control}}};
    require(!inspect_texture_source(png_fixture_with_chunks(6U, animated_control)),
            "APNG animation control cannot be flattened into a static texture source");

    constexpr std::array<std::uint8_t, 26U> frame_control{
        0U, 0U, 0U, 0U, 0U, 0U, 0U, 2U, 0U, 0U, 0U, 1U,
        0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 0U, 10U, 0U, 0U};
    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 1U>
        animated_frame{{{"fcTL", frame_control}}};
    require(!inspect_texture_source(png_fixture_with_chunks(6U, animated_frame)),
            "APNG frame controls cannot silently select a decoder-dependent frame");

    constexpr std::array<std::uint8_t, 5U> frame_data{0U, 0U, 0U, 1U, 0U};
    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 1U>
        animated_data{{{"fdAT", frame_data}}};
    require(!inspect_texture_source(png_fixture_with_chunks(6U, {}, animated_data)),
            "APNG frame data is refused when the source contract is single-frame");

    constexpr std::array<std::uint8_t, 3U> text_payload{'k', 0U, 'v'};
    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 2U>
        interleaved_idat{{{"tEXt", text_payload}, {"IDAT", payload}}};
    require(!inspect_texture_source(png_fixture_with_chunks(6U, {}, interleaved_idat)),
            "PNG image-data chunks must remain contiguous");

    constexpr std::array<std::uint8_t, 3U> palette{0U, 0U, 0U};
    require(!inspect_texture_source(png_fixture_with_chunks(3U, {})),
            "indexed PNG sources require a palette before image data");
    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 1U>
        forbidden_palette{{{"PLTE", palette}}};
    require(!inspect_texture_source(png_fixture_with_chunks(0U, forbidden_palette)),
            "grayscale PNG sources cannot contain a palette chunk");
    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 2U>
        duplicate_palette{{{"PLTE", palette}, {"PLTE", palette}}};
    require(!inspect_texture_source(png_fixture_with_chunks(3U, duplicate_palette)),
            "PNG sources cannot contain duplicate palettes");
    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 1U>
        valid_palette{{{"PLTE", palette}}};
    require(static_cast<bool>(inspect_texture_source(
                png_fixture_with_chunks(3U, valid_palette))),
            "indexed PNG sources with a legal palette remain admitted");

    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 1U>
        legal_text{{{"tEXt", text_payload}}};
    const auto text_source = inspect_texture_source(
        png_fixture_with_chunks(6U, {}, legal_text));
    require(static_cast<bool>(text_source),
            "legal ancillary metadata after contiguous image data remains admitted");
    require(!text_source.value().has_color_encoding_metadata,
            "descriptive text metadata is not classified as color encoding");

    const std::array<std::pair<std::string_view, std::span<const std::uint8_t>>, 1U>
        srgb_metadata{{{"sRGB", payload}}};
    const auto srgb_source = inspect_texture_source(
        png_fixture_with_chunks(6U, srgb_metadata));
    require(srgb_source && srgb_source.value().has_color_encoding_metadata,
            "PNG color encoding metadata is surfaced for caller policy");
}

void jpeg_marker_walk_fails_closed_and_preserves_binding() {
    using namespace carto::assets;
    const auto source = jpeg_fixture();
    const auto admission = inspect_texture_source(source, "image/jpeg");
    require(admission && admission.value().source.digest == sha256(source),
            "JPEG admission binds the exact source bytes");
    const auto decoded = decode_texture_image_rgba8(source, sha256(source), 1U, 1U);
#ifdef _WIN32
    require(decoded && decoded.value().admission.source.digest == sha256(source) &&
                decoded.value().pixels.size() == 4U &&
                decoded.value().pixels[0U] == 128U && decoded.value().pixels[1U] == 128U &&
                decoded.value().pixels[2U] == 128U && decoded.value().pixels[3U] == 255U,
            "valid grayscale JPEG decodes its authored pixel with the same source identity");
#else
    require(!decoded, "non-Windows JPEG decode remains explicitly unsupported");
#endif
    const auto wrong_digest = sha256(std::span<const std::uint8_t>{});
    require(!decode_texture_image_rgba8(source, wrong_digest, 1U, 1U) &&
                !decode_texture_image_rgba8(source, sha256(source), 2U, 1U),
            "stale digest and dimensions refuse before pixels are returned");

    const auto with_tail = [&](std::initializer_list<std::uint8_t> tail) {
        auto bytes = source;
        bytes.insert(bytes.end() - 2, tail.begin(), tail.end());
        return bytes;
    };
    const std::vector<std::vector<std::uint8_t>> malformed{
        with_tail({0xffU, 0xe1U, 0U, 1U}), // invalid segment length
        with_tail({0xffU, 0xe1U, 0U, 9U, 1U}), // segment exceeds terminal EOI
        with_tail({0xffU, 0xe1U, 0U}), // truncated length
        with_tail({0xffU, 0xd9U, 0x11U}), // premature EOI
        with_tail({0xffU, 0xd8U}), // nested SOI
        with_tail({0xffU, 0xc0U, 0U, 2U}), // duplicate frame
        with_tail({0xffU, 0xdaU, 0U, 8U, 1U, 2U, 0U, 0U, 63U, 0U, 0x3fU}),
        with_tail({0xffU, 0xdaU, 0U, 8U, 1U, 1U, 0U, 0U, 63U, 0U}), // empty scan
        with_tail({0xffU, 0xe0U, 0U, 2U, 0x11U}), // entropy outside a scan
        with_tail({0xffU, 0xe2U, 0U, 14U, 'I', 'C', 'C', '_', 'P', 'R', 'O', 'F',
                   'I', 'L', 'E', 0U, 0xffU, 0xe1U, 0U, 1U}), // bad after ICC
    };
    for (const auto& bytes : malformed) {
        require(!inspect_texture_source(bytes, "image/jpeg"),
                "malformed post-scan markers fail source admission");
        require(!decode_texture_image_rgba8(bytes, sha256(bytes), 1U, 1U),
                "malformed JPEG cannot return decoded pixels even with a matching digest");
    }
    auto no_scan = source;
    no_scan.erase(no_scan.end() - 13, no_scan.end() - 2);
    require(!inspect_texture_source(no_scan), "frame without a scan is refused");
    auto bad_first_selector = source;
    bad_first_selector[bad_first_selector.size() - 8U] = 2U;
    require(!inspect_texture_source(bad_first_selector) &&
                !decode_texture_image_rgba8(bad_first_selector, sha256(bad_first_selector), 1U, 1U),
            "unknown first scan component is refused by inspection and decode");
    auto stuffed = with_tail({0xffU, 0x00U, 0x3fU});
    require(static_cast<bool>(inspect_texture_source(stuffed)),
            "stuffed entropy bytes remain structurally admitted");
    auto two_scans = with_tail({0xffU, 0xdaU, 0U, 8U, 1U, 1U, 0U, 0U, 63U, 0U, 0x3fU});
    require(static_cast<bool>(inspect_texture_source(two_scans)),
            "bounded later scan headers are walked structurally");
    const auto icc = with_tail({0xffU, 0xe2U, 0U, 14U, 'I', 'C', 'C', '_', 'P', 'R', 'O', 'F',
                                'I', 'L', 'E', 0U});
    const auto profiled = inspect_texture_source(icc);
    require(profiled && profiled.value().has_color_encoding_metadata &&
                !decode_texture_image_rgba8(icc, sha256(icc), 1U, 1U),
            "post-scan color metadata remains identified and decode refuses it");
    TextureSourceLimits limits;
    limits.max_source_bytes = source.size() - 1U;
    require(!inspect_texture_source(source, "image/jpeg", limits) &&
                !decode_texture_image_rgba8(source, sha256(source), 1U, 1U, limits),
            "source byte limit is enforced by inspection and decode");

    const auto png = decodable_png_fixture();
    const auto png_decoded = decode_texture_image_rgba8(png, sha256(png), 1U, 1U);
#ifdef _WIN32
    require(png_decoded && png_decoded.value().admission.source.digest == sha256(png) &&
                png_decoded.value().pixels == std::vector<std::uint8_t>({255U, 0U, 0U, 255U}),
            "valid PNG still decodes exact source-bound pixels");
#else
    require(!png_decoded, "non-Windows PNG decode remains explicitly unsupported");
#endif
}

void tga_decode_advances_evidence_and_canonicalizes_orientation() {
    using namespace carto::assets;
    const auto source = tga_fixture();
    const auto decoded = decode_tga_rgba8(source);
    require(decoded && decoded.value().admission.stage == TextureSourceStage::decoded &&
                decoded.value().admission.source.digest ==
                    inspect_texture_source(source).value().source.digest,
            "TGA decode advances evidence while preserving source identity");
    const std::vector<std::uint8_t> expected{
        255U, 0U, 0U, 255U,
        0U, 255U, 0U, 255U,
    };
    require(decoded.value().pixels == expected,
            "TGA BGR pixels decode to canonical RGBA8 ordering");

    std::vector<std::uint8_t> oriented(18U, 0U);
    oriented[2U] = 2U;
    oriented[12U] = 2U;
    oriented[14U] = 2U;
    oriented[16U] = 32U;
    oriented[17U] = 0x38U;
    // Right-to-left, top-to-bottom file order: green, red, white, blue.
    oriented.insert(oriented.end(), {
        0U, 255U, 0U, 64U,
        0U, 0U, 255U, 128U,
        255U, 255U, 255U, 192U,
        255U, 0U, 0U, 255U,
    });
    const auto canonical = decode_tga_rgba8(oriented);
    const std::vector<std::uint8_t> canonical_expected{
        255U, 0U, 0U, 128U,
        0U, 255U, 0U, 64U,
        0U, 0U, 255U, 255U,
        255U, 255U, 255U, 192U,
    };
    require(canonical && canonical.value().pixels == canonical_expected,
            "TGA origin flags and authored alpha canonicalize without ambiguity");

    std::vector<std::uint8_t> rle(18U, 0U);
    rle[2U] = 10U;
    rle[12U] = 2U;
    rle[14U] = 2U;
    rle[16U] = 24U;
    rle[17U] = 0x20U;
    rle.insert(rle.end(), {0x83U, 32U, 64U, 128U});
    const auto rle_decoded = decode_tga_rgba8(rle);
    const std::vector<std::uint8_t> rle_expected{
        128U, 64U, 32U, 255U,
        128U, 64U, 32U, 255U,
        128U, 64U, 32U, 255U,
        128U, 64U, 32U, 255U,
    };
    require(rle_decoded && rle_decoded.value().admission.compressed &&
                rle_decoded.value().pixels == rle_expected,
            "TGA RLE packets decode to the exact canonical pixel count");

    auto malformed_decoded = decoded.value();
    malformed_decoded.pixels.pop_back();
    require(!malformed_decoded.validate(),
            "decoded RGBA8 evidence rejects a mismatched byte count");
    require(!decode_tga_rgba8(png_fixture()),
            "TGA decoder rejects a different admitted container format");
}

void tga_color_metadata_is_exposed_and_not_silently_decoded() {
    using namespace carto::assets;
    const auto descriptive = inspect_texture_source(
        tga_fixture_with_extension(false), "image/x-tga");
    require(descriptive && !descriptive.value().has_color_encoding_metadata,
        "TGA 2.0 descriptive extension without gamma or correction remains ordinary");

    const auto gamma_bytes = tga_fixture_with_extension(true);
    const auto gamma = inspect_texture_source(gamma_bytes, "image/x-tga");
    require(gamma && gamma.value().has_color_encoding_metadata,
        "TGA 2.0 gamma metadata is surfaced for caller policy");
    const auto decoded = decode_tga_rgba8(gamma_bytes);
    require(!decoded && decoded.error().code == carto::core::ErrorCode::unsupported,
        "TGA pixel decode refuses gamma metadata it cannot transform");
    const auto generic_decoded = decode_texture_image_rgba8(
        gamma_bytes, gamma.value().source.digest, 2U, 1U);
    require(!generic_decoded &&
            generic_decoded.error().code == carto::core::ErrorCode::unsupported,
        "shared RGBA8 decoder refuses TGA gamma metadata before texture use");

    auto invalid_offset = gamma_bytes;
    const std::size_t footer_offset = invalid_offset.size() - 26U;
    invalid_offset[footer_offset] = 1U;
    invalid_offset[footer_offset + 1U] = 0U;
    invalid_offset[footer_offset + 2U] = 0U;
    invalid_offset[footer_offset + 3U] = 0U;
    require(!inspect_texture_source(invalid_offset, "image/x-tga"),
        "TGA 2.0 extension area cannot overlap the image payload");
}

void mip_generation_is_semantic_and_color_space_correct() {
    using namespace carto::assets;
    const std::array<std::uint8_t, 8U> black_white{
        0U, 0U, 0U, 255U,
        255U, 255U, 255U, 255U,
    };
    const auto decoded = decode_tga_rgba8(rgba_tga_fixture(2U, 1U, black_white));
    require(static_cast<bool>(decoded), "mip color fixture decodes");

    const auto srgb = generate_rgba8_mips(decoded.value(), {
        .semantic = TextureSemantic::base_color,
        .color_space = ColorSpace::srgb,
    });
    require(srgb && srgb.value().levels.size() == 2U &&
                srgb.value().levels.back().pixels[0U] == 188U &&
                srgb.value().levels.back().pixels[1U] == 188U &&
                srgb.value().levels.back().pixels[2U] == 188U &&
                srgb.value().levels.back().pixels[3U] == 255U,
            "sRGB channels filter in linear light while alpha stays linear");

    const auto linear = generate_rgba8_mips(decoded.value(), {
        .semantic = TextureSemantic::data,
        .color_space = ColorSpace::linear,
    });
    require(linear && linear.value().levels.back().pixels[0U] == 128U,
            "linear data channels use an arithmetic box filter");
    require(linear.value().resident_bytes() == 12U,
            "mip resident byte count includes every canonical level");
    require(!generate_rgba8_mips(decoded.value(), {
                .semantic = TextureSemantic::base_color,
                .color_space = ColorSpace::linear,
            }),
            "semantic/color-space disagreement fails closed");
}

void mip_generation_preserves_normals_alpha_and_odd_edges() {
    using namespace carto::assets;
    const std::array<std::uint8_t, 16U> normals{
        255U, 128U, 128U, 255U,
        128U, 255U, 128U, 255U,
        128U, 128U, 255U, 255U,
        128U, 128U, 255U, 255U,
    };
    const auto decoded_normals = decode_tga_rgba8(rgba_tga_fixture(2U, 2U, normals));
    const auto normal_mips = generate_rgba8_mips(decoded_normals.value(), {
        .semantic = TextureSemantic::normal,
        .color_space = ColorSpace::linear,
    });
    require(static_cast<bool>(normal_mips), "normal-map mip generation succeeds");
    const auto& normal = normal_mips.value().levels.back().pixels;
    const double nx = normal[0U] / 127.5 - 1.0;
    const double ny = normal[1U] / 127.5 - 1.0;
    const double nz = normal[2U] / 127.5 - 1.0;
    require(std::abs(std::sqrt(nx * nx + ny * ny + nz * nz) - 1.0) < 0.015,
            "filtered normal is renormalized rather than darkened");

    const std::array<std::uint8_t, 16U> cutout{
        255U, 255U, 255U, 255U,
        255U, 255U, 255U, 0U,
        255U, 255U, 255U, 0U,
        255U, 255U, 255U, 0U,
    };
    const auto decoded_cutout = decode_tga_rgba8(rgba_tga_fixture(2U, 2U, cutout));
    const auto ordinary = generate_rgba8_mips(decoded_cutout.value(), {
        .semantic = TextureSemantic::mask,
        .color_space = ColorSpace::linear,
    });
    const auto preserved = generate_rgba8_mips(decoded_cutout.value(), {
        .semantic = TextureSemantic::mask,
        .color_space = ColorSpace::linear,
        .preserve_alpha_coverage = true,
        .alpha_cutoff = 128U,
    });
    require(ordinary && ordinary.value().levels.back().pixels[3U] == 64U &&
                preserved && preserved.value().levels.back().pixels[3U] == 128U,
            "optional alpha coverage retains a sparse cutout at terminal mip");
    require(!generate_rgba8_mips(decoded_cutout.value(), {
                .semantic = TextureSemantic::mask,
                .color_space = ColorSpace::linear,
                .preserve_alpha_coverage = true,
                .alpha_cutoff = 0U,
            }),
            "coverage preservation rejects an ambiguous zero cutoff");

    const std::array<std::uint8_t, 12U> odd_row{
        0U, 0U, 0U, 255U,
        0U, 0U, 0U, 255U,
        255U, 255U, 255U, 255U,
    };
    const auto decoded_odd = decode_tga_rgba8(rgba_tga_fixture(3U, 1U, odd_row));
    const auto odd_mips = generate_rgba8_mips(decoded_odd.value(), {
        .semantic = TextureSemantic::data,
        .color_space = ColorSpace::linear,
    });
    require(odd_mips && odd_mips.value().levels.back().pixels[0U] == 85U,
            "odd extents account for the terminal source texel");
}

void odd_mip_footprints_preserve_fractional_source_coverage() {
    using namespace carto::assets;
    // Each destination texel covers 2.5 source texels. The middle source
    // texel contributes one half to each footprint, not all to one side.
    const std::array<std::uint8_t, 20U> impulse{
        0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 255U, 255U, 255U, 255U,
        0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
    };
    const auto row = decode_tga_rgba8(rgba_tga_fixture(5U, 1U, impulse));
    require(static_cast<bool>(row), "odd-area row decodes");
    const auto linear = generate_rgba8_mips(row.value(), {
        .semantic = TextureSemantic::data, .color_space = ColorSpace::linear,
    });
    require(linear && linear.value().levels[1U].pixels ==
                std::vector<std::uint8_t>{51U, 51U, 51U, 51U, 51U, 51U, 51U, 51U},
            "fractional horizontal footprints conserve color and alpha symmetrically");
    require(linear.value().levels.back().pixels ==
                std::vector<std::uint8_t>{51U, 51U, 51U, 51U},
            "terminal mip preserves the source average");

    const auto column = decode_tga_rgba8(rgba_tga_fixture(1U, 5U, impulse));
    require(static_cast<bool>(column), "odd-area column decodes");
    const auto vertical = generate_rgba8_mips(column.value(), {
        .semantic = TextureSemantic::data, .color_space = ColorSpace::linear,
    });
    require(vertical && vertical.value().levels[1U].pixels == linear.value().levels[1U].pixels,
            "fractional vertical footprints match the transposed row");

    std::array<std::uint8_t, 60U> image{};
    std::fill_n(image.begin() + (1U * 5U + 2U) * 4U, 4U, 255U);
    const auto image_source = decode_tga_rgba8(rgba_tga_fixture(5U, 3U, image));
    require(static_cast<bool>(image_source), "odd two-dimensional fixture decodes");
    const auto image_mips = generate_rgba8_mips(image_source.value(), {
        .semantic = TextureSemantic::data, .color_space = ColorSpace::linear,
    });
    require(image_mips && image_mips.value().levels[1U].pixels ==
                std::vector<std::uint8_t>{17U, 17U, 17U, 17U, 17U, 17U, 17U, 17U},
            "two-dimensional area weights conserve the centered impulse");

    const auto srgb = generate_rgba8_mips(row.value(), {
        .semantic = TextureSemantic::base_color, .color_space = ColorSpace::srgb,
    });
    require(srgb && srgb.value().levels[1U].pixels[0U] == 124U &&
                srgb.value().levels[1U].pixels[4U] == 124U &&
                srgb.value().levels[1U].pixels[3U] == 51U,
            "odd sRGB footprints filter in linear light and preserve linear alpha");

    const std::array<std::uint8_t, 20U> normals{
        128U, 128U, 255U, 255U, 128U, 128U, 255U, 255U, 255U, 128U, 128U, 255U,
        128U, 128U, 255U, 255U, 128U, 128U, 255U, 255U,
    };
    const auto normal_source = decode_tga_rgba8(rgba_tga_fixture(5U, 1U, normals));
    require(static_cast<bool>(normal_source), "odd normal-map fixture decodes");
    const auto normal = generate_rgba8_mips(normal_source.value(), {
        .semantic = TextureSemantic::normal, .color_space = ColorSpace::linear,
    });
    require(normal && normal.value().levels[1U].pixels[0U] > 150U &&
                std::equal(normal.value().levels[1U].pixels.begin(),
                           normal.value().levels[1U].pixels.begin() + 4,
                           normal.value().levels[1U].pixels.begin() + 4),
            "normal-map reduction weights the center vector equally on both sides");

    const std::array<std::uint8_t, 20U> axes{
        128U, 255U, 255U, 255U, 128U, 255U, 255U, 255U, 255U, 128U, 255U, 255U,
        128U, 255U, 255U, 255U, 128U, 255U, 255U, 255U,
    };
    const auto axis_source = decode_tga_rgba8(rgba_tga_fixture(5U, 1U, axes));
    require(static_cast<bool>(axis_source), "odd anisotropy fixture decodes");
    const auto axis = generate_rgba8_mips(axis_source.value(), {
        .semantic = TextureSemantic::anisotropy, .color_space = ColorSpace::linear,
    });
    require(axis && axis.value().levels[1U].pixels[2U] >= 152U &&
                axis.value().levels[1U].pixels[2U] <= 154U &&
                std::equal(axis.value().levels[1U].pixels.begin(),
                           axis.value().levels[1U].pixels.begin() + 4,
                           axis.value().levels[1U].pixels.begin() + 4),
            "anisotropy coherence accounts for fractional source coverage");

    auto legacy = linear.value();
    legacy.algorithm = kRgba8LegacyMipAlgorithm;
    legacy.levels[1U].pixels = {0U, 0U, 0U, 0U, 85U, 85U, 85U, 85U};
    legacy.levels[2U].pixels = {43U, 43U, 43U, 43U};
    require(static_cast<bool>(legacy.refresh_digest()), "legacy mip algorithm remains valid");
    const auto bytes = serialize_rgba8_mip_chain(legacy);
    require(static_cast<bool>(bytes), "legacy mip artifact serializes");
    const auto restored = deserialize_rgba8_mip_chain(bytes.value());
    require(restored && restored.value().levels[1U].pixels == legacy.levels[1U].pixels,
            "legacy mip pixels and identity survive a digest-verified round trip");
    const auto recooked = recook_rgba8_mips(restored.value(), {
        .semantic = TextureSemantic::data, .color_space = ColorSpace::linear,
    });
    require(recooked && recooked.value().algorithm == kRgba8MipAlgorithm &&
                recooked.value().levels[1U].pixels == linear.value().levels[1U].pixels &&
                recooked.value().artifact_digest == linear.value().artifact_digest,
            "recooking a legacy artifact uses the corrected filter and algorithm identity");

    auto legacy_axis = axis.value();
    legacy_axis.algorithm = kRgba8LegacyAnisotropyMipAlgorithm;
    require(static_cast<bool>(legacy_axis.refresh_digest()), "legacy anisotropy identity remains valid");
    const auto axis_bytes = serialize_rgba8_mip_chain(legacy_axis);
    require(static_cast<bool>(axis_bytes), "legacy anisotropy artifact serializes");
    const auto restored_axis = deserialize_rgba8_mip_chain(axis_bytes.value());
    require(restored_axis && restored_axis.value().algorithm == kRgba8LegacyAnisotropyMipAlgorithm,
            "legacy anisotropy identity survives serialization");
    auto mislabeled_axis = legacy_axis;
    mislabeled_axis.algorithm = kRgba8LegacyMipAlgorithm;
    require(!mislabeled_axis.refresh_digest(), "legacy data filtering cannot label anisotropy artifacts");
}

void mip_footprints_match_independent_area_reference() {
    using namespace carto::assets;
    for (std::uint32_t height = 1U; height <= 9U; ++height) {
        for (std::uint32_t width = 1U; width <= 9U; ++width) {
            if (width == 1U && height == 1U) continue;
            std::vector<std::uint8_t> pixels(width * height * 4U);
            for (std::size_t i = 0U; i < pixels.size(); ++i)
                pixels[i] = static_cast<std::uint8_t>((i * 73U + width * 19U + height * 31U) % 256U);
            const auto source = decode_tga_rgba8(rgba_tga_fixture(
                static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height), pixels));
            require(static_cast<bool>(source), "reference fixture decodes");
            const auto chain = generate_rgba8_mips(source.value(), {
                .semantic = TextureSemantic::data, .color_space = ColorSpace::linear,
            });
            require(static_cast<bool>(chain), "reference fixture produces mips");
            const auto& level = chain.value().levels[1U];
            for (std::uint32_t y = 0U; y < level.height; ++y) {
                for (std::uint32_t x = 0U; x < level.width; ++x) {
                    const double x0 = static_cast<double>(x) * width / level.width;
                    const double x1 = static_cast<double>(x + 1U) * width / level.width;
                    const double y0 = static_cast<double>(y) * height / level.height;
                    const double y1 = static_cast<double>(y + 1U) * height / level.height;
                    std::array<double, 4U> sum{};
                    for (std::uint32_t sy = 0U; sy < height; ++sy) {
                        const double dy = std::max(0.0, std::min(y1, static_cast<double>(sy + 1U)) -
                                                          std::max(y0, static_cast<double>(sy)));
                        for (std::uint32_t sx = 0U; sx < width; ++sx) {
                            const double dx = std::max(0.0, std::min(x1, static_cast<double>(sx + 1U)) -
                                                              std::max(x0, static_cast<double>(sx)));
                            for (std::size_t channel = 0U; channel < 4U; ++channel)
                                sum[channel] += pixels[(sy * width + sx) * 4U + channel] * dx * dy;
                        }
                    }
                    for (std::size_t channel = 0U; channel < 4U; ++channel) {
                        const auto expected = std::lround(sum[channel] / ((x1 - x0) * (y1 - y0)));
                        const auto actual = level.pixels[(y * level.width + x) * 4U + channel];
                        require(std::abs(static_cast<long>(actual) - expected) <= 1L,
                                "mip matches an independently computed area integral");
                    }
                }
            }
        }
    }
}

void masked_color_mips_keep_coverage_correction_out_of_color_filtering() {
    using namespace carto::assets;
    std::array<std::uint8_t, 64U> pixels{};
    for (std::size_t i = 0U; i < pixels.size(); i += 4U) {
        pixels[i] = pixels[i + 1U] = pixels[i + 2U] = 255U;
    }
    pixels[1U] = pixels[2U] = pixels[8U] = pixels[10U] = 0U;
    pixels[3U] = pixels[11U] = 255U;
    const Rgba8MipOptions options{
        .semantic = TextureSemantic::base_color,
        .color_space = ColorSpace::srgb,
        .preserve_alpha_coverage = true,
        .alpha_cutoff = 128U,
        .filter_masked_color = true,
    };
    const auto decoded = decode_tga_rgba8(rgba_tga_fixture(4U, 4U, pixels));
    require(static_cast<bool>(decoded), "masked-color fixture decodes");
    const auto chain = generate_rgba8_mips(decoded.value(), options);
    require(chain && chain.value().algorithm == kRgba8MaskedColorMipAlgorithm &&
                chain.value().levels.front().pixels == decoded.value().pixels,
            "masked color mip v2 preserves exact source pixels");
    const auto& middle = chain.value().levels[1U].pixels;
    const auto& tail = chain.value().levels.back().pixels;
    require(middle[3U] == 128U && middle[7U] == 64U &&
                tail[0U] == 188U && tail[1U] == 188U && tail[2U] == 0U && tail[3U] == 128U,
            "equal red and green coverage survives the cutoff correction at the previous mip");

    const std::array<std::uint8_t, 20U> odd_row{
        255U, 255U, 255U, 0U, 255U, 255U, 255U, 0U, 255U, 0U, 0U, 255U,
        255U, 255U, 255U, 0U, 255U, 255U, 255U, 0U,
    };
    const auto odd = decode_tga_rgba8(rgba_tga_fixture(5U, 1U, odd_row));
    require(static_cast<bool>(odd), "odd masked-color fixture decodes");
    const auto odd_mips = generate_rgba8_mips(odd.value(), options);
    require(static_cast<bool>(odd_mips), "odd masked-color mip generation succeeds");
    const auto& split = odd_mips.value().levels[1U].pixels;
    require(split == std::vector<std::uint8_t>{255U, 0U, 0U, 128U, 255U, 0U, 0U, 51U},
            "both fractional footprints include the center texel and coverage ties prefer raster order");

    std::vector<std::uint8_t> sparse_pixels(64U * 64U * 4U);
    sparse_pixels[sparse_pixels.size() - 2U] = sparse_pixels.back() = 255U;
    const auto sparse = decode_tga_rgba8(rgba_tga_fixture(64U, 64U, sparse_pixels));
    require(static_cast<bool>(sparse), "single covered texel fixture decodes");
    const auto sparse_mips = generate_rgba8_mips(sparse.value(), options);
    require(sparse_mips &&
                sparse_mips.value().levels.back().pixels == std::vector<std::uint8_t>{0U, 0U, 255U, 128U},
            "coverage below one alpha code still carries the lone strand's color to the final mip");
    const auto& sparse_middle = sparse_mips.value().levels[5U].pixels;
    require(sparse_middle[3U] == 0U && sparse_middle.back() == 128U,
            "a sub-quantization footprint can win coverage only where the strand exists");

    auto legacy = chain.value();
    legacy.algorithm = kRgba8LegacyMaskedColorMipAlgorithm;
    require(static_cast<bool>(legacy.refresh_digest()), "legacy masked-color artifact ID is admitted");
    const auto encoded = serialize_rgba8_mip_chain(legacy);
    require(encoded && deserialize_rgba8_mip_chain(encoded.value()),
            "legacy masked-color ID survives a digest-verified round trip");
}

void anisotropy_mips_filter_reflection_axes() {
    using namespace carto::assets;
    std::array<std::uint8_t, 12U> directions{
        255U, 128U, 255U, 255U,
        0U, 127U, 255U, 127U,
        128U, 128U, 255U, 2U,
    };
    constexpr Rgba8MipOptions options{.semantic = TextureSemantic::anisotropy, .color_space = ColorSpace::linear};
    const auto decoded = decode_tga_rgba8(rgba_tga_fixture(3U, 1U, directions));
    require(static_cast<bool>(decoded), "axis fixture admits exact source pixels");
    const auto chain = generate_rgba8_mips(decoded.value(), options);
    require(chain && chain.value().algorithm == kRgba8AnisotropyMipAlgorithm &&
            chain.value().levels.front().pixels == decoded.value().pixels,
            "direction artifact identifies its own reducer and preserves original texels");
    const auto& tail = chain.value().levels.back().pixels;
    require(tail[0U] == 255U && tail[1U] == 128U && tail[2U] == 170U && tail[3U] == 128U,
            "opposite vectors reinforce the axis while the neutral odd edge dilutes strength");
    const auto bytes = serialize_rgba8_mip_chain(chain.value());
    require(static_cast<bool>(bytes), "axis artifacts can be serialized");
    const auto restored = deserialize_rgba8_mip_chain(bytes.value());
    require(restored && restored.value().semantic == TextureSemantic::anisotropy &&
            restored.value().artifact_digest == chain.value().artifact_digest,
            "axis semantic and bytes survive the mip artifact round trip");
    auto legacy = chain.value(); // A 3-to-1 footprint has identical weights in both reducers.
    legacy.algorithm = kRgba8LegacyAnisotropyMipAlgorithm;
    require(static_cast<bool>(legacy.refresh_digest()), "legacy axis artifact still validates");
    const auto legacy_bytes = serialize_rgba8_mip_chain(legacy);
    require(legacy_bytes && deserialize_rgba8_mip_chain(legacy_bytes.value()),
            "the prior digest-bound identity remains readable");
    auto mislabeled = chain.value();
    mislabeled.algorithm = kRgba8MipAlgorithm;
    require(!mislabeled.refresh_digest(), "the data algorithm cannot identify axis-filtered levels");

    directions[4U] = 127U;
    directions[5U] = 255U;
    const auto crossed = decode_tga_rgba8(rgba_tga_fixture(3U, 1U, directions));
    require(static_cast<bool>(crossed), "crossed axes fixture admits source pixels");
    const auto incoherent = generate_rgba8_mips(crossed.value(), options);
    require(incoherent && incoherent.value().levels.back().pixels == std::vector<std::uint8_t>{128U, 128U, 0U, 128U},
            "equal orthogonal axes resolve to an isotropic lobe");

    std::array<std::uint8_t, 5U * 5U * 4U> odd{};
    const std::array<std::uint8_t, 4U> center{255U, 128U, 255U, 125U};
    std::copy(center.begin(), center.end(), odd.begin() + 12U * 4U);
    const auto odd_source = decode_tga_rgba8(rgba_tga_fixture(5U, 5U, odd));
    require(static_cast<bool>(odd_source), "odd sparse axis decodes");
    const auto split = generate_rgba8_mips(odd_source.value(), options);
    require(split && split.value().levels[1U].pixels ==
                std::vector<std::uint8_t>{255U, 128U, 10U, 5U, 255U, 128U, 10U, 5U,
                                          255U, 128U, 10U, 5U, 255U, 128U, 10U, 5U},
            "a center strand contributes its area independently to all four direction footprints");
}

void rgba16_unmasked_odd_mips_preserve_fractional_coverage() {
    using namespace carto::assets;
    constexpr std::array<std::uint8_t, 4U> source_tag{16U, 5U, 1U, 1U};
    DecodedRgba16Texture decoded{
        .admission = {.format = TextureSourceFormat::png, .stage = TextureSourceStage::decoded,
                      .source = {sha256(source_tag), source_tag.size(), "image/png"},
                      .width = 5U, .height = 1U, .channels = 4U, .bit_depth = 16U},
        .pixels = {0U,0U,0U,0U, 0U,0U,0U,0U, 65535U,65535U,65535U,65535U,
                   0U,0U,0U,0U, 0U,0U,0U,0U}};
    const auto result = generate_rgba16_mips(decoded, {
        .semantic = TextureSemantic::data, .color_space = ColorSpace::linear});
    require(result && result.value().validate() && result.value().levels[1U].pixels ==
                std::vector<std::uint16_t>{13107U,13107U,13107U,13107U,
                                           13107U,13107U,13107U,13107U},
            "RGBA16 unmasked odd footprints share the center impulse equally");
    auto legacy = result.value();
    legacy.levels[1U].pixels = {0U,0U,0U,0U, 21845U,21845U,21845U,21845U};
    legacy.levels[2U].pixels = {10923U,10923U,10923U,10923U};
    const auto old_digest = Sha256Digest::from_hex(
        "a96f8aa424e20f9e0f9213e255747eb4b9580a23caefcb19434aeda662a910ca");
    require(static_cast<bool>(old_digest), "legacy RGBA16 digest parses");
    legacy.artifact_digest = old_digest.value();
    require(static_cast<bool>(legacy.validate()), "legacy RGBA16 area-box artifacts remain valid");
    require(legacy.artifact_digest != result.value().artifact_digest,
            "revised odd-footprint output has a distinct artifact identity");
    const auto recooked = recook_rgba16_mips(legacy, {
        .semantic = TextureSemantic::data, .color_space = ColorSpace::linear});
    require(recooked && recooked.value().artifact_digest == result.value().artifact_digest,
            "legacy source recooks to the revised area-weighted artifact");
    legacy.levels[1U].pixels[0U] ^= 1U;
    require(!legacy.validate(), "legacy identity still rejects modified pixels");
}

void rgba16_masked_color_mips_preserve_fractional_coverage() {
    using namespace carto::assets;
    // Decoded fixtures isolate high-precision reduction from PNG decoding.
    constexpr std::array<std::uint8_t, 4U> source_tag{16U, 4U, 4U, 1U};
    DecodedRgba16Texture decoded{
        .admission = {.format = TextureSourceFormat::png, .stage = TextureSourceStage::decoded,
                      .source = {sha256(source_tag), source_tag.size(), "image/png"},
                      .width = 4U, .height = 4U, .channels = 4U, .bit_depth = 16U},
        .pixels = std::vector<std::uint16_t>(64U, 65535U)};
    for (std::size_t i = 3U; i < decoded.pixels.size(); i += 4U) decoded.pixels[i] = 0U;
    decoded.pixels[1U] = decoded.pixels[2U] = decoded.pixels[8U] = decoded.pixels[10U] = 0U;
    decoded.pixels[3U] = decoded.pixels[11U] = 65535U;
    constexpr Rgba16MipOptions options{
        .semantic = TextureSemantic::base_color, .color_space = ColorSpace::srgb,
        .alpha_cutoff = 32768U, .masked_color = true};
    const auto chain = generate_rgba16_mips(decoded, options);
    require(chain && chain.value().validate() && chain.value().levels.front().pixels == decoded.pixels,
            "RGBA16 masked derivation preserves exact source level and has a valid digest");
    const auto& middle = chain.value().levels[1U].pixels;
    const auto& tail = chain.value().levels.back().pixels;
    require(middle[3U] == 32768U && middle[7U] == 16384U &&
                tail == std::vector<std::uint16_t>{48192U, 48192U, 0U, 32768U},
            "equal red and green fibers must keep equal color after one receives cutoff correction");

    auto odd = decoded;
    odd.admission.width = 5U;
    odd.admission.height = 1U;
    odd.pixels = {65535U,65535U,65535U,0U, 65535U,65535U,65535U,0U, 65535U,0U,0U,65535U,
                  65535U,65535U,65535U,0U, 65535U,65535U,65535U,0U};
    const auto split = generate_rgba16_mips(odd, options);
    require(split && split.value().levels[1U].pixels ==
                std::vector<std::uint16_t>{65535U,0U,0U,32768U,65535U,0U,0U,13107U},
            "fractional footprints must share the odd-size center fiber without white matte bleed");

    auto sparse = decoded;
    sparse.admission.width = sparse.admission.height = 512U;
    sparse.pixels.assign(512U * 512U * 4U, 0U);
    sparse.pixels[0U] = sparse.pixels[3U] = 65535U;
    sparse.pixels[sparse.pixels.size()-3U] = sparse.pixels.back() = 65535U;
    const auto sparse_chain = generate_rgba16_mips(sparse, options);
    require(sparse_chain && sparse_chain.value().levels.back().pixels ==
                std::vector<std::uint16_t>{48192U,48192U,0U,32768U},
            "coverage below one 16-bit alpha code still carries both fibers' colors to the final mip");
}

void anisotropy_mips_keep_rgba16_direction_and_strength() {
    using namespace carto::assets;
    // Synthetic decoded input isolates the reducer from the PNG platform decoder.
    constexpr std::array<std::uint8_t, 3> source_tag{16U, 2U, 1U};
    DecodedRgba16Texture decoded{
        .admission = {.format = TextureSourceFormat::png, .stage = TextureSourceStage::decoded,
                      .source = {sha256(source_tag), source_tag.size(), "image/png"},
                      .width = 2U, .height = 1U, .channels = 4U, .bit_depth = 16U},
        .pixels = {65535U, 32768U, 50001U, 60000U, 0U, 32767U, 50001U, 20000U}};
    const Rgba16MipOptions options{.semantic = TextureSemantic::anisotropy, .color_space = ColorSpace::linear};
    const auto opposite = generate_rgba16_mips(decoded, options);
    require(opposite && opposite.value().levels.front().pixels == decoded.pixels &&
                opposite.value().levels.back().pixels == std::vector<std::uint16_t>{65535U, 32768U, 50001U, 40000U},
            "high-precision mips keep the original texels and reinforce reversed directions");
    auto crossed = decoded;
    crossed.pixels[4] = 32767U;
    crossed.pixels[5] = 65535U;
    const auto perpendicular = generate_rgba16_mips(crossed, options);
    require(perpendicular &&
                perpendicular.value().levels.back().pixels == std::vector<std::uint16_t>{32768U, 32768U, 0U, 40000U},
            "perpendicular axes cancel while alpha remains independent");
    auto invalid_options = options;
    invalid_options.alpha_cutoff = 40000U;
    require(!generate_rgba16_mips(decoded, invalid_options),
            "direction mips refuse color coverage correction");

    constexpr std::array<std::uint8_t, 3U> odd_tag{16U, 5U, 5U};
    auto odd = decoded;
    odd.admission.width = odd.admission.height = 5U;
    odd.admission.source = {sha256(odd_tag), odd_tag.size(), "image/png"};
    odd.pixels.assign(5U * 5U * 4U, 0U);
    const std::array<std::uint16_t, 4U> center{65535U, 32768U, 65535U, 12345U};
    std::copy(center.begin(), center.end(), odd.pixels.begin() + 12U * 4U);
    const auto split = generate_rgba16_mips(odd, options);
    const std::vector<std::uint16_t> expected{65535U, 32768U, 2621U, 494U, 65535U, 32768U, 2621U, 494U,
                                              65535U, 32768U, 2621U, 494U, 65535U, 32768U, 2621U, 494U};
    require(split && split.value().validate() && split.value().levels.front().pixels == odd.pixels &&
                split.value().levels[1U].pixels == expected,
            "RGBA16 preserves the same odd footprint in high-precision strength and separate alpha");
    const auto recooked = recook_rgba16_mips(split.value(), options);
    require(recooked && recooked.value().artifact_digest == split.value().artifact_digest,
            "recooking the verified level zero reproduces the same direction artifact");
}

void malformed_mip_chains_fail_closed() {
    using namespace carto::assets;
    const std::array<std::uint8_t, 16U> pixels{
        1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U,
        9U, 10U, 11U, 12U, 13U, 14U, 15U, 16U,
    };
    const auto decoded = decode_tga_rgba8(rgba_tga_fixture(2U, 2U, pixels));
    const auto generated = generate_rgba8_mips(decoded.value(), {
        .semantic = TextureSemantic::data,
        .color_space = ColorSpace::linear,
    });
    require(generated && generated.value().validate(),
            "generated canonical mip chain validates");

    auto wrong_bytes = generated.value();
    wrong_bytes.levels.front().pixels.pop_back();
    require(!wrong_bytes.validate(), "mip chain rejects a truncated level");
    auto missing_terminal = generated.value();
    missing_terminal.levels.pop_back();
    require(!missing_terminal.validate(), "mip chain requires a terminal texel");
    auto duplicate_terminal = generated.value();
    duplicate_terminal.levels.push_back(duplicate_terminal.levels.back());
    require(!duplicate_terminal.validate(), "mip chain rejects duplicate terminal levels");
    auto forged_space = generated.value();
    forged_space.color_space = ColorSpace::srgb;
    require(!forged_space.validate(), "mip chain rejects forged semantic color space");

    const auto regenerated = generate_rgba8_mips(decoded.value(), {
        .semantic = TextureSemantic::data,
        .color_space = ColorSpace::linear,
    });
    require(regenerated &&
                regenerated.value().artifact_digest == generated.value().artifact_digest &&
                !generated.value().artifact_digest.is_zero(),
            "identical mip inputs produce a stable non-zero artifact digest");
    const auto serialized = serialize_rgba8_mip_chain(generated.value());
    require(static_cast<bool>(serialized), "canonical mip artifact serializes");
    const auto reopened = deserialize_rgba8_mip_chain(serialized.value());
    require(reopened && reopened.value().artifact_digest == generated.value().artifact_digest &&
                reopened.value().source.digest == generated.value().source.digest &&
                reopened.value().levels.size() == generated.value().levels.size() &&
                reopened.value().levels.front().pixels == generated.value().levels.front().pixels,
            "mip artifact survives a digest-verified save/reopen round trip");
    TextureSourceLimits base_extent_limits;
    base_extent_limits.max_pixels = 4U;
    const auto reopened_with_base_extent_limit =
        deserialize_rgba8_mip_chain(serialized.value(), base_extent_limits);
    require(reopened_with_base_extent_limit &&
                reopened_with_base_extent_limit.value().resident_bytes() == 20U,
            "mip decode applies max_pixels to the base extent rather than the full chain");

    auto tampered = serialized.value();
    tampered[tampered.size() / 2U] ^= 1U;
    require(!deserialize_rgba8_mip_chain(tampered),
            "tampered mip artifact is rejected by structure or digest evidence");
    auto truncated = serialized.value();
    truncated.pop_back();
    require(!deserialize_rgba8_mip_chain(truncated),
            "truncated mip artifact fails closed");
    auto trailing = serialized.value();
    trailing.push_back(0U);
    require(!deserialize_rgba8_mip_chain(trailing),
            "mip artifact rejects unbound trailing bytes");
    auto wrong_magic = serialized.value();
    wrong_magic.front() = 'X';
    require(!deserialize_rgba8_mip_chain(wrong_magic),
            "mip artifact rejects an unknown container identity");
}

} // namespace

int main() {
    supported_sources_are_digest_bound_without_decode_claims();
    malformed_and_mislabeled_sources_fail_closed();
    png_chunk_semantics_fail_closed_and_keep_legal_metadata();
    png_transparency_is_validated_at_container_admission();
    png16_decoding_preserves_sample_codes_and_source_binding();
    jpeg_marker_walk_fails_closed_and_preserves_binding();
    tga_decode_advances_evidence_and_canonicalizes_orientation();
    tga_color_metadata_is_exposed_and_not_silently_decoded();
    mip_generation_is_semantic_and_color_space_correct();
    mip_generation_preserves_normals_alpha_and_odd_edges();
    odd_mip_footprints_preserve_fractional_source_coverage();
    mip_footprints_match_independent_area_reference();
    masked_color_mips_keep_coverage_correction_out_of_color_filtering();
    anisotropy_mips_filter_reflection_axes();
    rgba16_unmasked_odd_mips_preserve_fractional_coverage();
    rgba16_masked_color_mips_preserve_fractional_coverage();
    anisotropy_mips_keep_rgba16_direction_and_strength();
    malformed_mip_chains_fail_closed();
    std::cout << "texture source tests passed\n";
    return EXIT_SUCCESS;
}
