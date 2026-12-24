#include "gltf_material.hpp"
#include <carto/io/texture_png.hpp>
#include <carto/core/filesystem.hpp>
#include <algorithm>
#include <array>
#include <carto/production/authoring_material.hpp>
#include <carto/production/authoring_material_bake.hpp>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <new>
#include <locale>
#include <set>
#include <sstream>
#include <type_traits>

namespace carto::io::detail {
namespace {
using core::Result;
core::Diagnostic unsupported(std::string s) {
    return {core::ErrorCode::validation_failed, "glTF appearance export: " + std::move(s)};
}
std::string quote(std::string_view s) {
    std::string o = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (char raw : s) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == '"' || c == '\\') {
            o += '\\';
            o += char(c);
        } else if (c < 32) {
            o += "\\u00";
            o += hex[c >> 4];
            o += hex[c & 15];
        } else
            o += char(c);
    }
    return o + '"';
}
std::string b64(std::span<const std::uint8_t> v) {
    constexpr char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    o.reserve((v.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < v.size(); i += 3) {
        unsigned x = unsigned(v[i]) << 16;
        if (i + 1 < v.size())
            x |= unsigned(v[i + 1]) << 8;
        if (i + 2 < v.size())
            x |= v[i + 2];
        o += a[(x >> 18) & 63];
        o += a[(x >> 12) & 63];
        o += i + 1 < v.size() ? a[(x >> 6) & 63] : '=';
        o += i + 2 < v.size() ? a[x & 63] : '=';
    }
    return o;
}
void be32(std::vector<std::uint8_t> &o, std::uint32_t n) {
    for (int b = 24; b >= 0; b -= 8)
        o.push_back(std::uint8_t(n >> b));
}
void chunk(std::vector<std::uint8_t> &o, const char *tag, std::span<const std::uint8_t> data) {
    be32(o, static_cast<std::uint32_t>(data.size()));
    auto start = o.size();
    o.insert(o.end(), tag, tag + 4);
    o.insert(o.end(), data.begin(), data.end());
    std::uint32_t crc = 0xffffffff;
    for (auto i = start; i < o.size(); ++i) {
        crc ^= o[i];
        for (unsigned b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0);
    }
    be32(o, ~crc);
}
// One-candidate LZ77 search: a 32-KiB history window, <=258-byte matches, and
// one dictionary update per input byte. Fixed Huffman codes keep both memory
// and matching work bounded without an external compression dependency.
std::vector<std::uint8_t> fixed_deflate(std::span<const std::uint8_t> raw) {
    struct Bits {
        std::vector<std::uint8_t> bytes;
        std::uint32_t pending = 0;
        unsigned count = 0;
        void put(std::uint32_t value, unsigned width) {
            pending |= value << count;
            count += width;
            while (count >= 8) {
                bytes.push_back(static_cast<std::uint8_t>(pending));
                pending >>= 8;
                count -= 8;
            }
        }
        void code(std::uint32_t value, unsigned width) {
            std::uint32_t reversed = 0;
            for (unsigned i = 0; i < width; ++i) {
                reversed = (reversed << 1) | (value & 1U);
                value >>= 1;
            }
            put(reversed, width);
        }
        void literal(unsigned symbol) {
            if (symbol <= 143) code(0x30U + symbol, 8);
            else if (symbol <= 255) code(0x190U + symbol - 144, 9);
            else if (symbol <= 279) code(symbol - 256, 7);
            else code(0xc0U + symbol - 280, 8);
        }
    } bits;
    constexpr std::array<unsigned, 29> length_base{
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    constexpr std::array<unsigned, 29> length_extra{
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    constexpr std::array<unsigned, 30> distance_base{
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    constexpr std::array<unsigned, 30> distance_extra{
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    constexpr auto missing = static_cast<std::size_t>(-1);
    std::vector<std::size_t> last(65536, missing);
    const auto hash = [&](std::size_t i) {
        return ((std::uint32_t(raw[i]) * 251U + raw[i + 1]) * 251U + raw[i + 2]) & 65535U;
    };
    bits.put(3, 3); // Final block, fixed Huffman coding.
    for (std::size_t i = 0; i < raw.size();) {
        std::size_t previous = missing;
        if (raw.size() - i >= 3) {
            auto& entry = last[hash(i)];
            previous = entry;
            entry = i;
        }
        unsigned length = 0;
        if (previous != missing && i - previous <= 32768 &&
            raw[previous] == raw[i] && raw[previous + 1] == raw[i + 1] &&
            raw[previous + 2] == raw[i + 2]) {
            const auto bound = std::min<std::size_t>(258, raw.size() - i);
            length = 3;
            while (length < bound && raw[previous + length] == raw[i + length]) ++length;
        }
        if (length < 3) {
            bits.literal(raw[i++]);
            continue;
        }
        unsigned l = 0, d = 0;
        while (l + 1 < length_base.size() && length >= length_base[l + 1]) ++l;
        const auto distance = static_cast<unsigned>(i - previous);
        while (d + 1 < distance_base.size() && distance >= distance_base[d + 1]) ++d;
        bits.literal(257 + l);
        bits.put(length - length_base[l], length_extra[l]);
        bits.code(d, 5);
        bits.put(distance - distance_base[d], distance_extra[d]);
        for (unsigned j = 1; j < length && raw.size() - (i + j) >= 3; ++j)
            last[hash(i + j)] = i + j;
        i += length;
    }
    bits.literal(256);
    if (bits.count) bits.bytes.push_back(static_cast<std::uint8_t>(bits.pending));
    return std::move(bits.bytes);
}
// Select one of PNG's reversible row predictors with a bounded sample of the
// row. Process rows and bytes backwards so the previous row and left pixels
// remain unfiltered while each residual is formed. This avoids a second image-
// sized buffer for 4K RGBA16 maps. The score estimates compressibility; it is
// not a guarantee that the selected predictor gives the smallest DEFLATE stream.
void filter_png_rows(std::uint32_t width, std::uint32_t height, std::uint8_t depth,
                     std::vector<std::uint8_t> &raw) {
    const std::size_t bpp = depth == 16U ? 8U : 4U;
    const std::size_t stride = std::size_t(width) * bpp;
    const std::size_t row_size = stride + 1U;
    const auto paeth = [](int left, int up, int upper_left) {
        const int p = left + up - upper_left;
        const int dl = std::abs(p - left), du = std::abs(p - up), dul = std::abs(p - upper_left);
        return dl <= du && dl <= dul ? left : (du <= dul ? up : upper_left);
    };
    const auto residual = [&](std::uint8_t filter, std::size_t base, std::size_t x, bool has_previous) {
        const int value = raw[base + x];
        const int left = x >= bpp ? raw[base + x - bpp] : 0;
        const int up = has_previous ? raw[base + x - row_size] : 0;
        const int upper_left = has_previous && x >= bpp ? raw[base + x - row_size - bpp] : 0;
        const int predictor = filter == 1U ? left : filter == 2U ? up :
            filter == 3U ? (left + up) / 2 : filter == 4U ? paeth(left, up, upper_left) : 0;
        return static_cast<std::uint8_t>(value - predictor);
    };
    // Odd step avoids repeatedly sampling the same channel in RGBA rows.
    const std::size_t step = std::max<std::size_t>(1U, (stride / 1024U) | 1U);
    for (std::size_t y = height; y-- > 0U;) {
        const std::size_t base = y * row_size + 1U;
        std::array<std::uint64_t, 5U> scores{};
        for (std::size_t x = 0; x < stride; x += step) {
            for (std::uint8_t filter = 0; filter < scores.size(); ++filter) {
                const unsigned byte = residual(filter, base, x, y != 0U);
                scores[filter] += std::min(byte, 256U - byte);
            }
        }
        const auto best = static_cast<std::uint8_t>(
            std::min_element(scores.begin(), scores.end()) - scores.begin());
        for (std::size_t x = stride; x-- > 0U;)
            raw[base + x] = residual(best, base, x, y != 0U);
        raw[base - 1U] = best;
    }
}
// Lossless PNG rows and DEFLATE, with no color metadata. glTF texture usage
// owns the color interpretation.
std::vector<std::uint8_t> png_filtered(std::uint32_t width, std::uint32_t height,
                                       std::uint8_t depth, std::vector<std::uint8_t> &raw) {
    filter_png_rows(width, height, depth, raw);
    std::vector<std::uint8_t> z{0x78, 0x01};
    auto compressed = fixed_deflate(raw);
    if (compressed.size() < raw.size() + ((raw.size() + 65534) / 65535) * 5) {
        z.insert(z.end(), compressed.begin(), compressed.end());
    } else {
        // Incompressible images retain the old bounded stored-block path.
        for (std::size_t i = 0; i < raw.size();) {
            const auto n = static_cast<std::uint16_t>(std::min<std::size_t>(65535, raw.size() - i));
            z.push_back(i + n == raw.size() ? 1 : 0);
            z.push_back(std::uint8_t(n));
            z.push_back(std::uint8_t(n >> 8));
            z.push_back(std::uint8_t(~n));
            z.push_back(std::uint8_t((~n) >> 8));
            z.insert(z.end(), raw.data() + i, raw.data() + i + n);
            i += n;
        }
    }
    std::uint32_t a = 1, b = 0;
    for (auto v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    be32(z, (b << 16) | a);
    std::vector<std::uint8_t> o{137, 80, 78, 71, 13, 10, 26, 10}, h;
    be32(h, width);
    be32(h, height);
    h.insert(h.end(), {depth, 6, 0, 0, 0});
    chunk(o, "IHDR", h);
    chunk(o, "IDAT", z);
    chunk(o, "IEND", {});
    return o;
}
std::vector<std::uint8_t> png(const assets::Rgba8MipLevel &p) {
    std::vector<std::uint8_t> raw;
    raw.reserve(p.pixels.size() + p.height);
    const auto stride = std::size_t(p.width) * 4;
    for (unsigned y = 0; y < p.height; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), p.pixels.data() + y * stride, p.pixels.data() + (y + 1) * stride);
    }
    return png_filtered(p.width, p.height, 8, raw);
}
bool identity(const render::ChannelMapping &m) { return m == render::ChannelMapping{}; }
// Signed XY permutations preserve the +Z fallback used by normal mip
// generation. Other mappings require an explicit normal bake.
bool normal_xy_signed_permutation(const render::ChannelMapping &mapping) {
    if (mapping.rgba[2] != render::TextureChannel::blue) return false;
    std::array<bool, 2> used{};
    for (std::size_t component = 0; component < 2; ++component) {
        const auto channel = static_cast<unsigned>(mapping.rgba[component]);
        const auto source = channel < 2U ? channel : (channel >= 4U && channel < 6U ? channel - 4U : 2U);
        if (source >= used.size() || used[source]) return false;
        used[source] = true;
    }
    return true;
}
std::uint8_t channel(const std::uint8_t *p, render::TextureChannel c) {
    const auto n = static_cast<unsigned>(c);
    if (n < 4)
        return p[n];
    if (n < 8)
        return std::uint8_t(255 - p[n - 4]);
    return n == 8 ? 0 : 255;
}
std::uint16_t channel16(const std::uint16_t *p, render::TextureChannel c) {
    const auto n = static_cast<unsigned>(c);
    if (n < 4)
        return p[n];
    if (n < 8)
        return std::uint16_t(65535U - p[n - 4]);
    return n == 8 ? 0 : 65535;
}
std::vector<std::uint8_t> png16(std::uint32_t width, std::uint32_t height,
                                std::span<const std::uint16_t> pixels,
                                const render::ChannelMapping &mapping, bool flip_green) {
    std::vector<std::uint8_t> raw;
    raw.reserve(pixels.size() * 2U + height);
    for (std::uint32_t y = 0; y < height; ++y) {
        raw.push_back(0);
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto *src = pixels.data() + (std::size_t(y) * width + x) * 4U;
            for (unsigned c = 0; c < 4; ++c) {
                auto sample = channel16(src, mapping.rgba[c]);
                if (flip_green && c == 1)
                    sample = std::uint16_t(65535U - sample);
                // PNG stores each 16-bit channel in network byte order.
                raw.push_back(std::uint8_t(sample >> 8U));
                raw.push_back(std::uint8_t(sample));
            }
        }
    }
    return png_filtered(width, height, 16, raw);
}
int wrap(project::SamplerAddressMode a) {
    return a == project::SamplerAddressMode::repeat            ? 10497
           : a == project::SamplerAddressMode::mirrored_repeat ? 33648
                                                               : 33071;
}
std::string list(const std::vector<std::string> &v) {
    std::string s = "[";
    for (auto &x : v) {
        if (s.size() > 1)
            s += ',';
        s += x;
    }
    return s + ']';
}
} // namespace
struct GltfMaterialWriter::Impl {
    const project::MaterialCatalog &catalog;
    GltfExportOptions options;
    GltfExportReport &report;
    std::unique_ptr<production::AuthoringTextureLibrary> loaded =
        std::make_unique<production::AuthoringTextureLibrary>();
    std::vector<std::string> materials, images, textures, samplers;
    std::map<std::pair<render::MaterialId, std::optional<project::MaterialVariantId>>,
             GltfMaterialProjection>
        projected;
    std::map<assets::Sha256Digest, std::size_t> image_ids;
    std::map<std::pair<std::size_t, std::size_t>, std::size_t> texture_ids;
    std::map<render::SamplerId, std::size_t> sampler_ids;
    std::set<std::string> extensions;
    std::set<project::MaterialRegionKey> used_assignments;
    std::set<assets::TextureAssetId> loaded_ids;
    std::uint64_t baked_texels = 0;
    std::optional<std::size_t> bake_sampler;
    Impl(const project::ProjectDocument &d, const GltfExportOptions &o, GltfExportReport &r)
        : catalog(d.material_catalog()), options(o), report(r) {}
    Result<std::vector<std::uint8_t>> read_source(const project::TextureSourceRecord &rec) {
        using SourceResult = Result<std::vector<std::uint8_t>>;
        if (options.project_path.empty())
            return SourceResult::failure(
                unsupported("texture pixels unavailable; supply the saved project "
                            "path or admitted texture library"));
        std::error_code e;
        auto parent = options.project_path.parent_path();
        if (parent.empty())
            parent = std::filesystem::current_path(e);
        auto root = std::filesystem::weakly_canonical(parent, e);
        if (e || root.empty())
            return SourceResult::failure(unsupported("saved project directory unavailable"));
        const auto limits = production::authoring_texture_limits();
        assets::BlobStore store(root / ".carto-assets" / "source-blobs",
                                {limits.max_source_bytes, 256});
        const auto expected = store.path_for(rec.content_digest);
        // Resolve through the extended-length spelling so deep project paths
        // stay readable, then compare in the ordinary spelling.
        const auto native_expected = core::native_io_path(expected, e);
        const auto actual = e ? std::filesystem::path{}
                              : core::without_extended_prefix(std::filesystem::canonical(native_expected, e));
        if (e)
            return SourceResult::failure(
                unsupported("texture blob missing from project asset store"));
        auto relative = actual.lexically_relative(root);
        if (actual.lexically_normal() != expected.lexically_normal() || relative.empty() ||
            relative.is_absolute() ||
            std::any_of(relative.begin(), relative.end(),
                        [](const auto &part) { return part == ".."; }))
            return SourceResult::failure(
                unsupported("texture blob must remain at its project-local "
                            "content-addressed path"));
        const auto size = std::filesystem::file_size(native_expected, e);
        if (e || size > limits.max_source_bytes)
            return SourceResult::failure(unsupported("texture blob exceeds source byte bound"));
        auto bytes = store.read(rec.content_digest);
        if (!bytes)
            return SourceResult::failure(bytes.error());
        return bytes;
    }
    Result<void> load(const project::TextureSourceRecord &rec) {
        if (!options.embedded_image_limit || !options.embedded_image_byte_limit)
            return Result<void>::failure(unsupported("embedded image limits must be nonzero"));
        if (rec.format == assets::TextureSourceFormat::pfm)
            return Result<void>::failure(unsupported(
                "scene-linear float PFM material texture cannot be exported to glTF without a lossy conversion"));
        if (options.textures || loaded_ids.contains(rec.id))
            return Result<void>::success();
        auto bytes = read_source(rec);
        if (!bytes) return Result<void>::failure(bytes.error());
        auto admitted = loaded->admit(rec, bytes.value());
        if (!admitted)
            return admitted;
        loaded_ids.insert(rec.id);
        return Result<void>::success();
    }
    Result<std::string> texture(const render::TextureRef &ref, assets::TextureSemantic semantic,
                                GltfMaterialProjection &projection) {
        auto uv = std::find(projection.uv_sets.begin(), projection.uv_sets.end(), ref.uv_set);
        if (uv == projection.uv_sets.end()) {
            if (projection.uv_sets.size() >= 2U)
                return Result<std::string>::failure(
                    unsupported("material uses more than two UV sets; this interchange profile supports TEXCOORD_0/1"));
            projection.uv_sets.push_back(ref.uv_set);
            uv = projection.uv_sets.end() - 1;
        }
        const auto uv_index = static_cast<std::size_t>(uv - projection.uv_sets.begin());
        projection.uv = projection.uv_sets.front();
        const bool color = assets::expected_color_space(semantic) == assets::ColorSpace::srgb;
        const bool normal = semantic == assets::TextureSemantic::normal;
        if ((color && ref.interpretation == render::TextureInterpretation::linear) ||
            (!color && ref.interpretation == render::TextureInterpretation::srgb))
            return Result<std::string>::failure(
                unsupported("texture color-space override cannot be represented "
                            "without a lossy color bake"));
        if (normal) {
            if (!normal_xy_signed_permutation(ref.channels))
                return Result<std::string>::failure(
                    unsupported("normal-map channel mapping is not a signed XY permutation with positive Z and requires a tangent-space bake"));
            // Translation does not alter the frame. Other UV transforms require
            // a normal-frame bake that is deliberately outside this profile.
            if (ref.transform.rotation != 0 || ref.transform.scale.x != 1 ||
                ref.transform.scale.y != 1)
                return Result<std::string>::failure(
                    unsupported("normal-map rotation/scale requires a tangent-frame bake"));
            projection.requires_tangent_frame = true;
        }
        if (color) {
            for (unsigned c = 0; c < 4; ++c) {
                auto n = static_cast<unsigned>(ref.channels.rgba[c]);
                bool okay =
                    c < 3 ? (n < 3 || n == 8 || n == 9) : (n == 3 || n == 7 || n == 8 || n == 9);
                if (!okay)
                    return Result<std::string>::failure(
                        unsupported("color-map channel conversion would change sRGB "
                                    "filtering; bake explicitly"));
            }
        }
        if (!identity(ref.channels) ||
            (normal && ref.normal_convention == render::NormalConvention::directx_y_minus))
            report.warnings.push_back(
                "Loss: texture channel mapping or normal convention is baked into the glTF image; "
                "reimport cannot recover the original binding settings.");
        if (ref.interpretation != render::TextureInterpretation::asset)
            report.warnings.push_back(
                "Loss: the explicit texture interpretation is represented by glTF slot semantics; "
                "its authored override is not retained on reimport.");
        const auto record = catalog.textures().find(ref.asset);
        if (record == catalog.textures().end())
            return Result<std::string>::failure(unsupported("texture source record missing"));
        auto admission = load(record->second);
        if (!admission)
            return Result<std::string>::failure(admission.error());
        const auto *library = options.textures ? options.textures.get() : loaded.get();
        auto high_precision = library->high_precision_png(record->second);
        if (!high_precision)
            return Result<std::string>::failure(high_precision.error().with_context("glTF source image"));
        std::vector<std::uint8_t> generated;
        std::span<const std::uint8_t> encoded;
        std::string_view image_media_type = "image/png";
        if (high_precision.value()) {
            const bool flip_green = normal &&
                ref.normal_convention == render::NormalConvention::directx_y_minus;
            if (identity(ref.channels) && !flip_green) {
                encoded = std::span<const std::uint8_t>(*high_precision.value());
            } else {
                const std::uint64_t pixels = std::uint64_t(record->second.width) * record->second.height;
                const std::uint64_t estimated_work = pixels * 8U * 7U + 32ULL * 1024U * 1024U;
                if (estimated_work > options.high_precision_work_byte_limit)
                    return Result<std::string>::failure(unsupported(
                        "16-bit PNG conversion exceeds its configured temporary-memory budget"));
                auto decoded = assets::decode_png_rgba16(*high_precision.value(),
                                                         production::authoring_texture_limits());
                if (!decoded)
                    return Result<std::string>::failure(decoded.error().with_context(
                        "glTF high-precision texture conversion"));
                generated = png16(decoded.value().admission.width, decoded.value().admission.height,
                                  decoded.value().pixels, ref.channels, flip_green);
                encoded = std::span<const std::uint8_t>(generated);
            }
        } else {
            const bool direct_source = identity(ref.channels) &&
                (!normal || ref.normal_convention != render::NormalConvention::directx_y_minus) &&
                (record->second.format == assets::TextureSourceFormat::png ||
                 record->second.format == assets::TextureSourceFormat::jpeg);
            if (direct_source && !options.project_path.empty()) {
                auto source = read_source(record->second);
                if (source) {
                    auto inspected = assets::inspect_texture_source(source.value(), {},
                                                                     production::authoring_texture_limits());
                    if (!inspected || inspected.value().source.digest != record->second.content_digest ||
                        inspected.value().format != record->second.format ||
                        inspected.value().width != record->second.width ||
                        inspected.value().height != record->second.height)
                        return Result<std::string>::failure(unsupported("texture source changed during glTF export"));
                    if (!inspected.value().has_color_encoding_metadata) {
                        generated = std::move(source.value());
                        encoded = generated;
                        image_media_type = assets::texture_source_media_type(record->second.format);
                    }
                } else {
                    report.warnings.push_back("Loss: original texture bytes were unavailable; glTF export uses the admitted decoded pixels.");
                }
            } else if (direct_source) {
                report.warnings.push_back("Loss: original texture bytes were unavailable; glTF export uses the admitted decoded pixels.");
            }
        }
        if (encoded.empty()) {
            const auto source_metadata = library->source_has_color_metadata(record->second);
            if (!source_metadata)
                return Result<std::string>::failure(source_metadata.error().with_context("glTF source image metadata"));
            if (source_metadata.value())
                report.warnings.push_back("Loss: texture color metadata is not preserved when the source is converted to a glTF PNG.");
            if (record->second.format == assets::TextureSourceFormat::jpeg)
                report.warnings.push_back("Loss: original JPEG bytes are not retained in the exported PNG.");
            auto mip = library->prepare(record->second, semantic,
                                        assets::expected_color_space(semantic));
            if (!mip)
                return Result<std::string>::failure(mip.error().with_context("glTF source pixels"));
            auto pixels = mip.value()->levels.front();
            for (std::size_t p = 0; p < pixels.pixels.size(); p += 4) {
                std::array<std::uint8_t, 4> src{};
                std::copy_n(pixels.pixels.data() + p, 4, src.data());
                for (unsigned c = 0; c < 4; ++c)
                    pixels.pixels[p + c] = channel(src.data(), ref.channels.rgba[c]);
                if (normal && ref.normal_convention == render::NormalConvention::directx_y_minus)
                    pixels.pixels[p + 1] = std::uint8_t(255 - pixels.pixels[p + 1]);
            }
            generated = png(pixels);
            encoded = std::span<const std::uint8_t>(generated);
        }
        auto digest = assets::sha256(encoded);
        std::size_t image;
        if (auto i = image_ids.find(digest); i != image_ids.end())
            image = i->second;
        else {
            if (images.size() >= options.embedded_image_limit ||
                report.embedded_image_bytes > options.embedded_image_byte_limit ||
                encoded.size() > options.embedded_image_byte_limit - report.embedded_image_bytes)
                return Result<std::string>::failure(
                    unsupported("embedded images exceed " + std::to_string(options.embedded_image_limit) +
                        "-image/" + std::to_string(options.embedded_image_byte_limit / 1024 / 1024) + "-MiB bound"));
            image = images.size();
            image_ids.emplace(digest, image);
            report.embedded_image_bytes += encoded.size();
            images.push_back("{\"uri\":\"data:" + std::string(image_media_type) + ";base64," + b64(encoded) + "\"}");
        }
        std::size_t sampler;
        if (auto it = sampler_ids.find(ref.sampler); it != sampler_ids.end())
            sampler = it->second;
        else {
            project::SamplerIntent s;
            if (ref.sampler) {
                auto entry = catalog.samplers().find(ref.sampler);
                if (entry == catalog.samplers().end())
                    return Result<std::string>::failure(unsupported("sampler record missing"));
                s = entry->second;
            }
            const bool lin = s.minification == project::SamplerFilter::linear;
            const bool miplin = s.mip == project::SamplerFilter::linear;
            const int min = s.mip == project::SamplerFilter::none ? (lin ? 9729 : 9728) :
                miplin ? (lin ? 9987 : 9986) : (lin ? 9985 : 9984);
            sampler = samplers.size();
            sampler_ids.emplace(ref.sampler, sampler);
            samplers.push_back(
                "{\"wrapS\":" + std::to_string(wrap(s.address_u)) +
                ",\"wrapT\":" + std::to_string(wrap(s.address_v)) + ",\"magFilter\":" +
                std::to_string(s.magnification == project::SamplerFilter::linear ? 9729 : 9728) +
                ",\"minFilter\":" + std::to_string(min) + "}");
        }
        std::size_t tex;
        auto key = std::pair(image, sampler);
        if (auto it = texture_ids.find(key); it != texture_ids.end())
            tex = it->second;
        else {
            tex = textures.size();
            texture_ids.emplace(key, tex);
            textures.push_back("{\"source\":" + std::to_string(image) +
                               ",\"sampler\":" + std::to_string(sampler) + "}");
        }
        std::ostringstream o;
        o.imbue(std::locale::classic());
        o << std::setprecision(17) << "\"index\":" << tex << ",\"texCoord\":" << uv_index;
        // Image records are content-deduplicated and can be renumbered after
        // editing pixels. Keep the authored source and conversion recipe on
        // the binding, where two bindings may still share one image record.
        const unsigned conversion = normal ? 2U : color ? 1U : 0U;
        std::string source_key = "direct-" + std::to_string(ref.asset) + "-" + std::to_string(conversion);
        for (auto channel : ref.channels.rgba)
            source_key += "-" + std::to_string(static_cast<unsigned>(channel));
        source_key += (normal && ref.normal_convention == render::NormalConvention::directx_y_minus) ? "-1" : "-0";
        o << ",\"extras\":{\"cartographer_texture_key\":" << quote(source_key) << '}';
        const auto &t = ref.transform;
        const bool writes_transform = t.offset.x != 0 || t.offset.y != 0 || t.scale.x != 1 ||
                                      t.scale.y != 1 || t.rotation != 0;
        // The standard extension has no pivot. Reimport uses zero for an
        // extension, or the Cartographer default when no extension is present.
        const double imported_pivot = writes_transform ? 0.0 : 0.5;
        if (t.pivot.x != imported_pivot || t.pivot.y != imported_pivot)
            report.warnings.push_back(
                "Loss: texture pivot is folded into the glTF UV transform; "
                "the sampled coordinates are retained but the authored pivot is not.");
        if (writes_transform) {
            const double c = std::cos(t.rotation), s = std::sin(t.rotation);
            const double x =
                t.pivot.x + t.offset.x - c * t.scale.x * t.pivot.x + s * t.scale.y * t.pivot.y;
            const double y =
                t.pivot.y + t.offset.y - s * t.scale.x * t.pivot.x - c * t.scale.y * t.pivot.y;
            extensions.insert("KHR_texture_transform");
            o << ",\"extensions\":{\"KHR_texture_transform\":{\"offset\":[" << x << ',' << y
              << "],\"scale\":[" << t.scale.x << ',' << t.scale.y << "],\"rotation\":" << t.rotation
              << "}}";
        }
        return Result<std::string>::success(o.str());
    }
    Result<std::string> baked_texture_encoded(std::vector<std::uint8_t> encoded, std::size_t uv_index,
                                               std::string_view source_key) {
        const auto digest=assets::sha256(encoded);
        std::size_t image;
        if(auto i=image_ids.find(digest);i!=image_ids.end())image=i->second;
        else {
            if(images.size()>=options.embedded_image_limit ||
               report.embedded_image_bytes > options.embedded_image_byte_limit ||
               encoded.size() > options.embedded_image_byte_limit - report.embedded_image_bytes)
                return Result<std::string>::failure(unsupported("baked images exceed export image budget"));
            image=images.size();image_ids.emplace(digest,image);report.embedded_image_bytes+=encoded.size();
            images.push_back("{\"uri\":\"data:image/png;base64,"+b64(encoded)+"\"}");
        }
        std::size_t sampler;
        if(bake_sampler)sampler=*bake_sampler;
        else {
            sampler=samplers.size();bake_sampler=sampler;
            samplers.push_back("{\"wrapS\":33071,\"wrapT\":33071,\"magFilter\":9729,\"minFilter\":9729}");
        }
        const auto key=std::pair(image,sampler);std::size_t tex;
        if(auto t=texture_ids.find(key);t!=texture_ids.end())tex=t->second;
        else {tex=textures.size();texture_ids.emplace(key,tex);textures.push_back("{\"source\":"+std::to_string(image)+",\"sampler\":"+std::to_string(sampler)+"}");}
        return Result<std::string>::success("\"index\":" + std::to_string(tex) +
            ",\"texCoord\":" + std::to_string(uv_index) +
            ",\"extras\":{\"cartographer_texture_key\":" + quote(source_key) + "}");
    }
    Result<std::string> baked_texture(const assets::Rgba8MipLevel& pixels, std::size_t uv_index,
                                     std::string_view source_key) {
        return baked_texture_encoded(png(pixels), uv_index, source_key);
    }
    Result<std::string> baked_texture(const assets::Rgba16MipLevel& pixels, std::size_t uv_index,
                                     std::string_view source_key) {
        const std::uint64_t estimate = std::uint64_t(pixels.width) * pixels.height * 8U * 7U +
                                       32ULL * 1024U * 1024U;
        if (estimate > options.high_precision_work_byte_limit)
            return Result<std::string>::failure(unsupported(
                "16-bit baked PNG encoding exceeds its configured temporary-memory budget"));
        return baked_texture_encoded(png16(pixels.width, pixels.height, pixels.pixels, {}, false), uv_index, source_key);
    }
    Result<production::AuthoringMaterialProgram> bake_program(render::MaterialId id,
                                                               std::optional<project::MaterialVariantId> variant) {
        using R=Result<production::AuthoringMaterialProgram>;
        auto base=catalog.resolve_material(id,variant);if(!base)return R::failure(base.error());
        for(const auto& ref:{base.value().base_color,base.value().metallic_roughness,base.value().normal,
                            base.value().occlusion,base.value().emissive,base.value().transmission_map,
                            base.value().thickness_map,base.value().anisotropy_map,
                            base.value().clearcoat_map,base.value().clearcoat_roughness_map,
                            base.value().clearcoat_normal_map})if(ref) {
            const auto entry=catalog.textures().find(ref.asset);
            if(entry==catalog.textures().end())return R::failure(unsupported("graph bake texture source missing"));
            const auto admitted=load(entry->second);if(!admitted)return R::failure(admitted.error());
        }
        return production::compile_authoring_material(catalog,id,variant,options.textures?options.textures.get():loaded.get());
    }
    Result<production::AuthoringMaterialBake> bake(render::MaterialId id, std::optional<project::MaterialVariantId> variant) {
        using R=Result<production::AuthoringMaterialBake>;
        const auto n=options.graph_bake_resolution;
        if(!production::authoring_material_bake_fits_budget(n,baked_texels))
            return R::failure(unsupported("8-bit graph baking requires power-of-two resolution "+
                std::to_string(production::kMinAuthoringMaterialBakeResolution)+".."+
                std::to_string(production::kMaxAuthoringMaterialBakeResolution)+
                " and at most 1M total texels across unique material/variant bakes"));
        auto program=bake_program(id,variant);
        if(!program)return R::failure(program.error());
        auto output=production::bake_authoring_material(program.value(),n);
        if(output)baked_texels+=std::uint64_t(n)*n;
        return output;
    }
    Result<production::AuthoringMaterialBake16> bake16(render::MaterialId id,
                                                        std::optional<project::MaterialVariantId> variant) {
        using R=Result<production::AuthoringMaterialBake16>;
        auto program=bake_program(id,variant);
        if(!program)return R::failure(program.error());
        const auto n=options.graph_bake_resolution;
        const production::AuthoringMaterialBake16Budget budget{
            options.graph_bake_texel_limit, baked_texels, options.graph_bake_work_byte_limit};
        auto output=production::bake_authoring_material16(program.value(),n,{},budget);
        if(output)baked_texels+=std::uint64_t(n)*n;
        return output;
    }
    Result<GltfMaterialProjection> material(std::uint64_t mesh, std::optional<std::uint32_t> slot) {
        render::MaterialId id = 0;
        std::optional<project::MaterialVariantId> variant;
        if (auto a = catalog.assignments().find({mesh, slot.value_or(0)});
            a != catalog.assignments().end()) {
            id = a->second.material;
            variant = a->second.variant;
            used_assignments.insert(a->first);
        }
        return project(id, variant);
    }
    Result<GltfMaterialProjection> project(render::MaterialId id,
                                            std::optional<project::MaterialVariantId> variant) {
        auto key = std::pair(id, variant);
        if (auto it = projected.find(key); it != projected.end())
            return Result<GltfMaterialProjection>::success(it->second);
        if (!options.textures) {
            loaded = std::make_unique<production::AuthoringTextureLibrary>();
            loaded_ids.clear();
        }
        if (materials.size() >= 32)
            return Result<GltfMaterialProjection>::failure(
                unsupported("resolved materials exceed 32-material export bound"));
        render::StandardMaterial m;
        std::optional<production::AuthoringMaterialBake> baked;
        std::optional<production::AuthoringMaterialBake16> baked16;
        if (id) {
            auto r = production::resolve_authoring_material(catalog, id, variant);
            const auto needs_normal_bake = [](const render::TextureRef &ref) {
                return ref && (!normal_xy_signed_permutation(ref.channels) ||
                               ref.transform.rotation != 0 || ref.transform.scale.x != 1 ||
                               ref.transform.scale.y != 1);
            };
            // An explicitly requested bake can also lower transformed normal
            // frames to the exported mesh tangent frame. Direct projection
            // remains conservative for general glTF consumers.
            const bool bake_normal_frame = r && options.graph_bake_resolution &&
                (needs_normal_bake(r.value().normal) || needs_normal_bake(r.value().clearcoat_normal_map));
            if ((!r || bake_normal_frame) && options.graph_bake_resolution) {
                if (options.graph_bake_high_precision) {
                    auto result=bake16(id,variant);
                    if(!result)return Result<GltfMaterialProjection>::failure(result.error());
                    baked16=std::move(result.value());m=baked16->factors;
                } else {
                    auto result=bake(id,variant);
                    if(!result)return Result<GltfMaterialProjection>::failure(result.error());
                    baked=std::move(result.value());m=baked->factors;
                }
                if (bake_normal_frame)
                    report.warnings.push_back("Loss: transformed normal frames are baked into a finite-resolution unit UV tile; authored transform and channel intent cannot be recovered on reimport.");
            } else if (!r)
                return Result<GltfMaterialProjection>::failure(
                    unsupported("material graph requires explicit baking: " + r.error().message));
            else m = r.value();
        }
        if (m.base_color_factor.x > 1 || m.base_color_factor.y > 1 || m.base_color_factor.z > 1)
            return Result<GltfMaterialProjection>::failure(
                unsupported("HDR base-color factors exceed glTF's [0,1] range"));
        if (m.dielectric_f0 >= 1)
            return Result<GltfMaterialProjection>::failure(
                unsupported("dielectric F0=1 has no finite IOR projection"));
        if (!m.clearcoat_normal_map && m.clearcoat_normal_scale != 1.0)
            return Result<GltfMaterialProjection>::failure(
                unsupported("clearcoat normal scale without a normal texture has no glTF representation"));
        GltfMaterialProjection p{materials.size(), {}, false};
        const std::optional<render::UvSetId> baked_uv = baked16 ? std::optional{baked16->uv}
            : baked ? std::optional{baked->uv} : std::nullopt;
        const bool baked_normals = (baked && (baked->normal_mapping || baked->clearcoat_normal_map)) ||
            (baked16 && (baked16->normal_mapping || baked16->clearcoat_normal_map));
        if (m.normal && m.clearcoat_normal_map && m.normal.uv_set != m.clearcoat_normal_map.uv_set)
            return Result<GltfMaterialProjection>::failure(
                unsupported("base and clearcoat normal maps require different tangent UV sets"));
        const auto normal_uv = m.normal ? std::optional{m.normal.uv_set}
            : m.clearcoat_normal_map ? std::optional{m.clearcoat_normal_map.uv_set}
            : baked_normals ? baked_uv : std::nullopt;

        // A graph bake clears map bindings from its factors. Recover the
        // source tangent UV before assigning separate bake coordinates.
        std::optional<render::UvSetId> anisotropy_uv;
        if (m.anisotropy_map) {
            anisotropy_uv = m.anisotropy_tangent_uv();
        } else if (baked16 && baked16->optical_maps[2U]) {
            const auto source = catalog.resolve_material(id, variant);
            if (!source) return Result<GltfMaterialProjection>::failure(source.error());
            anisotropy_uv = source.value().anisotropy_tangent_uv();
        } else if (m.anisotropy != 0.0) {
            anisotropy_uv = m.anisotropy_tangent_uv();
        }
        if (normal_uv && anisotropy_uv && *normal_uv != *anisotropy_uv)
            return Result<GltfMaterialProjection>::failure(
                unsupported("anisotropy and normal maps require different tangent UV sets"));

        const auto tangent_uv = normal_uv ? normal_uv : anisotropy_uv;
        p.requires_tangent_frame = tangent_uv.has_value();
        p.uv = tangent_uv ? tangent_uv : baked_uv;
        if (p.uv) p.uv_sets.push_back(*p.uv);
        const std::size_t baked_uv_index = baked_uv && tangent_uv && *baked_uv != *tangent_uv ? 1U : 0U;
        if (baked_uv_index != 0U) p.uv_sets.push_back(*baked_uv);
        if (baked_uv) p.baked_texcoord = baked_uv_index;
        const std::array refs{m.base_color, m.metallic_roughness, m.normal, m.occlusion,
                              m.emissive};
        const std::array semantics{
            assets::TextureSemantic::base_color, assets::TextureSemantic::metallic_roughness,
            assets::TextureSemantic::normal, assets::TextureSemantic::occlusion,
            assets::TextureSemantic::emissive};
        std::array<std::string, 5> info;
        std::string clearcoat_info, clearcoat_roughness_info, clearcoat_normal_info;
        std::string transmission_info, thickness_info, anisotropy_info;
        const auto embed_bake = [&](const auto& raster, const char* precision) -> Result<void> {
            const std::string source_prefix = "baked-" + std::to_string(id) + "-" +
                std::to_string(variant.value_or(0U)) + "-";
            for(unsigned i=0;i<5;++i) {
                if(i==2&&!raster.normal_mapping)continue;
                auto t=baked_texture(raster.maps[i], baked_uv_index, source_prefix + std::to_string(i));
                if(!t)return Result<void>::failure(t.error());
                info[i]=std::move(t.value());
            }
            auto t=baked_texture(raster.maps[5], baked_uv_index, source_prefix + "clearcoat");
            if(!t)return Result<void>::failure(t.error());
            clearcoat_info=t.value();clearcoat_roughness_info=std::move(t.value());
            if (raster.clearcoat_normal_map) {
                auto normal = baked_texture(*raster.clearcoat_normal_map, baked_uv_index, source_prefix + "clearcoat-normal");
                if (!normal) return Result<void>::failure(normal.error());
                clearcoat_normal_info = std::move(normal.value());
            }
            if constexpr (std::is_same_v<std::decay_t<decltype(raster)>, production::AuthoringMaterialBake16>) {
                const std::array destinations{&transmission_info, &thickness_info, &anisotropy_info};
                constexpr std::array tags{"transmission", "thickness", "anisotropy"};
                for (std::size_t i = 0; i < destinations.size(); ++i) if (raster.optical_maps[i]) {
                    auto optical = baked_texture(*raster.optical_maps[i], baked_uv_index, source_prefix + tags[i]);
                    if (!optical) return Result<void>::failure(optical.error());
                    *destinations[i] = std::move(optical.value());
                }
            }
            report.warnings.push_back("Explicit material graph bake: "+std::to_string(options.graph_bake_resolution)+
                "x"+std::to_string(options.graph_bake_resolution)+" "+precision+", unit UV tile, finite-resolution/channel quantization; program "+raster.program_digest.hex()+". Analytic/minification parity is not implied; the baked sampler disables mipmapping and may alias.");
            return Result<void>::success();
        };
        if (baked) { auto r=embed_bake(*baked,"RGBA8"); if(!r)return Result<GltfMaterialProjection>::failure(r.error()); }
        if (baked16) { auto r=embed_bake(*baked16,"RGBA16"); if(!r)return Result<GltfMaterialProjection>::failure(r.error()); }
        for (unsigned i = 0; i < 5; ++i)
            if (refs[i]) {
                auto t = texture(refs[i], semantics[i], p);
                if (!t)
                    return Result<GltfMaterialProjection>::failure(t.error());
                info[i] = std::move(t.value());
            }
        // Material V5 maps travel as linear data textures.
        for (auto [ref, out] : {std::pair{&m.transmission_map, &transmission_info},
                                std::pair{&m.thickness_map, &thickness_info},
                                std::pair{&m.anisotropy_map, &anisotropy_info},
                                std::pair{&m.clearcoat_map, &clearcoat_info},
                                std::pair{&m.clearcoat_roughness_map, &clearcoat_roughness_info}}) {
            if (!*ref) continue;
            auto t = texture(*ref, assets::TextureSemantic::data, p);
            if (!t) return Result<GltfMaterialProjection>::failure(t.error());
            *out = std::move(t.value());
        }
        if (m.clearcoat_normal_map) {
            auto t = texture(m.clearcoat_normal_map, assets::TextureSemantic::normal, p);
            if (!t) return Result<GltfMaterialProjection>::failure(t.error());
            clearcoat_normal_info = std::move(t.value());
        }
        std::ostringstream o;
        o.imbue(std::locale::classic());
        o << std::setprecision(17) << '{';
        if (id) {
            const auto named = catalog.materials().find(id);
            if (named == catalog.materials().end())
                return Result<GltfMaterialProjection>::failure(unsupported("material name source missing"));
            o << "\"name\":" << quote(named->second.name) << ',';
        }
        o << "\"pbrMetallicRoughness\":{\"baseColorFactor\":["
          << m.base_color_factor.x << ',' << m.base_color_factor.y << ',' << m.base_color_factor.z
          << ',' << m.base_color_factor.w << "],\"metallicFactor\":" << m.metallic
          << ",\"roughnessFactor\":" << m.roughness;
        if (!info[0].empty())
            o << ",\"baseColorTexture\":{" << info[0] << '}';
        if (!info[1].empty())
            o << ",\"metallicRoughnessTexture\":{" << info[1] << '}';
        o << '}';
        if (!info[2].empty())
            o << ",\"normalTexture\":{" << info[2] << ",\"scale\":" << m.normal_scale << '}';
        else if (m.normal_scale != 1.0)
            report.warnings.push_back(
                "Loss: normal scale without a normal texture has no standard glTF representation.");
        if (!info[3].empty())
            o << ",\"occlusionTexture\":{" << info[3] << ",\"strength\":" << m.occlusion_strength
              << '}';
        else if (m.occlusion_strength != 1.0)
            report.warnings.push_back(
                "Loss: occlusion strength without an occlusion texture has no standard glTF representation.");
        if (!info[4].empty())
            o << ",\"emissiveTexture\":{" << info[4] << '}';
        const double emission_scale =
            std::max({1.0, m.emissive_factor.x, m.emissive_factor.y, m.emissive_factor.z});
        const double strength = m.emissive_strength * emission_scale;
        if (!std::isfinite(strength))
            return Result<GltfMaterialProjection>::failure(
                unsupported("emissive product overflows"));
        if (emission_scale != 1.0)
            report.warnings.push_back(
                "Loss: HDR emissive color is normalized into emissive strength for glTF; "
                "the emitted product is retained but the authored factor decomposition changes on reimport.");
        o << ",\"emissiveFactor\":[" << m.emissive_factor.x / emission_scale << ','
          << m.emissive_factor.y / emission_scale << ',' << m.emissive_factor.z / emission_scale
          << ']';
        o << ",\"doubleSided\":true,\"alphaMode\":\""
          << (m.alpha_mode == render::AlphaMode::opaque   ? "OPAQUE"
              : m.alpha_mode == render::AlphaMode::masked ? "MASK"
                                                          : "BLEND")
          << '"';
        // glTF retains this field even when the active mode ignores it.
        if (m.alpha_mode == render::AlphaMode::masked || m.alpha_cutoff != 0.5)
            o << ",\"alphaCutoff\":" << m.alpha_cutoff;
        if (m.alpha_mode == render::AlphaMode::blended)
            report.warnings.push_back(
                "BLEND alpha is exported as authored; the native authoring renderer "
                "does not yet validate blended appearance");
        // Preserve the source IOR whenever it affects transmission or volume,
        // including an explicitly authored value equal to the default. Opaque
        // pre-V5 materials retain their reflectance-derived projection, with
        // an explicit warning when that changes their IOR in standard glTF.
        const bool optical_volume = m.transmission != 0.0 || !transmission_info.empty() ||
            m.thickness != 0.0 || !thickness_info.empty() || m.attenuation_distance != 0.0 ||
            m.attenuation_color.x != 1.0 || m.attenuation_color.y != 1.0 || m.attenuation_color.z != 1.0;
        const bool authored_ior = m.ior != 1.5 || optical_volume;
        const double root = std::sqrt(m.dielectric_f0);
        const double ior = authored_ior ? m.ior : (1 + root) / (1 - root);
        const bool use_ior = authored_ior || m.dielectric_f0 != 0.04;
        if (!authored_ior && m.dielectric_f0 != 0.04)
            report.warnings.push_back("Loss: opaque material IOR is projected from reflectance in standard glTF; "
                                      "Cartographer reimport restores its default source IOR.");
        double specular_factor = 1.0;
        if (authored_ior) {
            const double ior_f0 = std::pow((m.ior - 1.0) / (m.ior + 1.0), 2.0);
            if (ior_f0 > 0.0) specular_factor = m.dielectric_f0 / ior_f0;
            if ((ior_f0 == 0.0 && m.dielectric_f0 > 0.0) || specular_factor > 1.0) {
                report.warnings.push_back("Loss: dielectric reflectance exceeds what IOR " + std::to_string(m.ior) +
                    " implies and KHR_materials_specular cannot raise it; exported reflectance is clamped.");
                specular_factor = 1.0;
            }
        }
        const bool use_specular = authored_ior && specular_factor != 1.0;
        const bool use_transmission = m.transmission != 0.0 || !transmission_info.empty();
        const bool use_volume = m.thickness != 0.0 || !thickness_info.empty() || m.attenuation_distance != 0.0 ||
            m.attenuation_color.x != 1.0 || m.attenuation_color.y != 1.0 || m.attenuation_color.z != 1.0;
        const bool use_anisotropy = m.anisotropy != 0.0 || !anisotropy_info.empty();
        const bool use_clearcoat = m.clearcoat != 0.0 || m.clearcoat_roughness != render::StandardMaterial{}.clearcoat_roughness || !clearcoat_info.empty() ||
            !clearcoat_roughness_info.empty() || !clearcoat_normal_info.empty();
        // Extensions also preserve dormant authored values for a later edit;
        // zero coat or emission still has the same current appearance.
        const bool use_emission_strength = strength != 1.0;
        if (!use_transmission && !use_volume && !use_anisotropy && !use_specular &&
            clearcoat_info.empty() && clearcoat_roughness_info.empty() && clearcoat_normal_info.empty() &&
            std::all_of(info.begin(), info.end(), [](const auto& map) { return map.empty(); })) {
            auto color = m.base_color_factor;
            if (m.alpha_mode == render::AlphaMode::opaque) color.w = 1.0;
            const auto emission = m.emissive_factor * m.emissive_strength;
            constexpr double max_float = std::numeric_limits<float>::max();
            if (emission.finite() && emission.x <= max_float && emission.y <= max_float && emission.z <= max_float &&
                ior <= max_float)
                p.usda_preview = UsdaPreviewSurface{color, emission, m.metallic, m.roughness, ior, m.clearcoat,
                    m.clearcoat_roughness, m.alpha_mode == render::AlphaMode::masked ? m.alpha_cutoff : 0.0};
        }
        if (use_ior || use_clearcoat || use_emission_strength || use_specular || use_transmission ||
            use_volume || use_anisotropy) {
            o << ",\"extensions\":{";
            bool first = true;
            const auto separator = [&] { if (!first) o << ','; first = false; };
            if (use_ior) {
                separator();
                extensions.insert("KHR_materials_ior");
                o << "\"KHR_materials_ior\":{\"ior\":" << ior << '}';
            }
            if (use_clearcoat) {
                separator();
                extensions.insert("KHR_materials_clearcoat");
                o << "\"KHR_materials_clearcoat\":{\"clearcoatFactor\":" << m.clearcoat
                  << ",\"clearcoatRoughnessFactor\":" << m.clearcoat_roughness;
                if(!clearcoat_info.empty())o << ",\"clearcoatTexture\":{" << clearcoat_info << '}';
                if(!clearcoat_roughness_info.empty())o << ",\"clearcoatRoughnessTexture\":{" << clearcoat_roughness_info << '}';
                if(!clearcoat_normal_info.empty())o << ",\"clearcoatNormalTexture\":{" << clearcoat_normal_info << ",\"scale\":" << m.clearcoat_normal_scale << '}';
                o << '}';
            }
            if (use_emission_strength) {
                separator();
                extensions.insert("KHR_materials_emissive_strength");
                o << "\"KHR_materials_emissive_strength\":{\"emissiveStrength\":" << strength << '}';
            }
            if (use_specular) {
                separator();
                extensions.insert("KHR_materials_specular");
                o << "\"KHR_materials_specular\":{\"specularFactor\":" << specular_factor << '}';
            }
            if (use_transmission) {
                separator();
                extensions.insert("KHR_materials_transmission");
                o << "\"KHR_materials_transmission\":{\"transmissionFactor\":" << m.transmission;
                if (!transmission_info.empty()) o << ",\"transmissionTexture\":{" << transmission_info << '}';
                o << '}';
            }
            if (use_volume) {
                separator();
                extensions.insert("KHR_materials_volume");
                o << "\"KHR_materials_volume\":{\"thicknessFactor\":" << m.thickness
                  << ",\"attenuationColor\":[" << m.attenuation_color.x << ',' << m.attenuation_color.y << ','
                  << m.attenuation_color.z << ']';
                // glTF's default attenuation distance is infinity; Cartographer's 0 means none.
                if (m.attenuation_distance > 0.0) o << ",\"attenuationDistance\":" << m.attenuation_distance;
                if (!thickness_info.empty()) o << ",\"thicknessTexture\":{" << thickness_info << '}';
                o << '}';
            }
            if (use_anisotropy) {
                separator();
                extensions.insert("KHR_materials_anisotropy");
                o << "\"KHR_materials_anisotropy\":{\"anisotropyStrength\":" << m.anisotropy
                  << ",\"anisotropyRotation\":" << m.anisotropy_rotation;
                if (!anisotropy_info.empty()) o << ",\"anisotropyTexture\":{" << anisotropy_info << '}';
                o << '}';
            }
            o << '}';
        }
        o << ",\"extras\":{\"cartographer_material_id\":" << id;
        if (authored_ior) o << ",\"cartographer_ior\":" << m.ior;
        if (p.uv)
            o << ",\"cartographer_uv_set\":" << quote(std::to_string(*p.uv));
        if (p.uv_sets.size() > 1U) {
            o << ",\"cartographer_uv_sets\":[";
            for (std::size_t i = 0; i < p.uv_sets.size(); ++i) {
                if (i) o << ',';
                o << quote(std::to_string(p.uv_sets[i]));
            }
            o << ']';
        }
        if (variant)
            o << ",\"cartographer_variant_id\":" << quote(std::to_string(*variant));
        o << "}}";
        materials.push_back(o.str());
        projected.emplace(key, p);
        return Result<GltfMaterialProjection>::success(p);
    }
};
GltfMaterialWriter::GltfMaterialWriter(const project::ProjectDocument &d,
                                       const GltfExportOptions &o, GltfExportReport &r)
    : impl_(std::make_unique<Impl>(d, o, r)) {}
GltfMaterialWriter::~GltfMaterialWriter() = default;
Result<GltfMaterialProjection> GltfMaterialWriter::material(std::uint64_t m,
                                                            std::optional<std::uint32_t> s) {
    return impl_->material(m, s);
}
Result<void> GltfMaterialWriter::prepare_catalog() {
    // Preserve the original complete, sorted index mapping for the old bounded
    // constant-only catalog profile. Extended catalogs project only referenced
    // material/variant pairs, so an unrelated unsupported unused material cannot
    // cause a visual export to fail or masquerade as a placeholder material.
    const auto& catalog = impl_->catalog;
    if (catalog.materials().size() > 32U || !catalog.textures().empty() ||
        !catalog.samplers().empty() || !catalog.variants().empty() ||
        !catalog.material_graphs().empty() || !catalog.material_graph_bindings().empty())
        return Result<void>::success();
    for (const auto& [id, asset] : catalog.materials()) {
        static_cast<void>(id);
        const auto& m = asset.definition;
        if (m.base_color_factor.x > 1.0 || m.base_color_factor.y > 1.0 ||
            m.base_color_factor.z > 1.0 || m.alpha_mode != render::AlphaMode::opaque ||
            m.base_color || m.metallic_roughness || m.normal || m.occlusion || m.emissive ||
            m.normal_scale != 1.0 || m.occlusion_strength != 1.0 || m.dielectric_f0 != 0.04 ||
            m.clearcoat != 0.0 || m.clearcoat_roughness != 0.1 ||
            m.emissive_factor.x != 0.0 || m.emissive_factor.y != 0.0 || m.emissive_factor.z != 0.0 ||
            m.ior != 1.5 || m.transmission != 0.0 || m.thickness != 0.0 || m.attenuation_distance != 0.0 ||
            m.anisotropy != 0.0 || m.transmission_map || m.thickness_map || m.anisotropy_map ||
            m.clearcoat_map || m.clearcoat_roughness_map || m.clearcoat_normal_map || m.clearcoat_normal_scale != 1.0)
            return Result<void>::success();
    }
    for (const auto& [id, material] : catalog.materials()) {
        static_cast<void>(material);
        auto result = impl_->project(id, std::nullopt);
        if (!result) return Result<void>::failure(result.error());
    }
    return Result<void>::success();
}
Result<std::string> GltfMaterialWriter::finish() {
    auto &i = *impl_;
    auto &r = i.report;
    r.materials = i.materials.size();
    r.images = i.images.size();
    r.textures = i.textures.size();
    if (i.used_assignments.size() != i.catalog.assignments().size())
        r.warnings.push_back("Catalog assignments without an exported material-region "
                             "range are not interchange materials");
    for (const auto& [id, material] : i.catalog.materials()) {
        static_cast<void>(material);
        const bool emitted = std::any_of(i.projected.begin(), i.projected.end(),
            [id](const auto& item) { return item.first.first == id; });
        if (!emitted) {
            r.warnings.push_back("Unreferenced catalog materials were omitted from this derived artifact; source material IDs remain in emitted material extras");
            break;
        }
    }
    if (!i.images.empty())
        r.warnings.push_back("Embedded images retain their projected level-zero appearance and "
                             "sampler intent; decoding and consumer-generated mip filtering "
                             "are not rendered parity evidence");
    if (r.embedded_image_bytes > 64ULL * 1024ULL * 1024ULL)
        r.warnings.push_back("Cartographer reimport currently limits total encoded material images to 64 MiB; this export exceeds that limit.");
    std::string o = "\"materials\":" + list(i.materials) + ',';
    if (!i.images.empty())
        o += "\"images\":" + list(i.images) + ",\"textures\":" + list(i.textures) +
             ",\"samplers\":" + list(i.samplers) + ',';
    std::vector<std::string> ext;
    for (auto &e : i.extensions)
        ext.push_back(quote(e));
    if (!ext.empty())
        o += "\"extensionsUsed\":" + list(ext) + ",\"extensionsRequired\":" + list(ext) + ',';
    return Result<std::string>::success(std::move(o));
}
} // namespace carto::io::detail

namespace carto::io {

core::Result<std::vector<std::uint8_t>> encode_rgba16_png(
    std::uint32_t width, std::uint32_t height, std::span<const std::uint16_t> pixels) {
    using Output = core::Result<std::vector<std::uint8_t>>;
    const assets::TextureSourceLimits limits;
    constexpr std::uint64_t max_decoded_bytes = 128ULL * 1024U * 1024U;
    const auto texels = static_cast<std::uint64_t>(width) * height;
    if (width == 0U || height == 0U || width > limits.max_dimension || height > limits.max_dimension ||
        texels > max_decoded_bytes / 8U || pixels.size() != texels * 4U)
        return Output::failure({core::ErrorCode::invalid_argument, "RGBA16 PNG extent or sample count is invalid"});
    try {
        return Output::success(detail::png16(width, height, pixels, {}, false));
    } catch (const std::bad_alloc&) {
        return Output::failure({core::ErrorCode::invalid_state, "RGBA16 PNG could not allocate its bounded buffer"});
    }
}

core::Result<std::vector<std::uint8_t>> encode_rgba8_png(
    std::uint32_t width, std::uint32_t height, std::span<const std::uint8_t> pixels) {
    using Output = core::Result<std::vector<std::uint8_t>>;
    const assets::TextureSourceLimits limits;
    constexpr std::uint64_t max_decoded_bytes = 128ULL * 1024U * 1024U;
    const auto texels = static_cast<std::uint64_t>(width) * height;
    if (width == 0U || height == 0U || width > limits.max_dimension || height > limits.max_dimension ||
        texels > max_decoded_bytes / 4U || pixels.size() != texels * 4U)
        return Output::failure({core::ErrorCode::invalid_argument, "RGBA8 PNG extent or sample count is invalid"});
    try {
        assets::Rgba8MipLevel level;
        level.width = width;
        level.height = height;
        level.pixels.assign(pixels.begin(), pixels.end());
        return Output::success(detail::png(level));
    } catch (const std::bad_alloc&) {
        return Output::failure({core::ErrorCode::invalid_state, "RGBA8 PNG could not allocate its bounded buffer"});
    }
}

} // namespace carto::io
