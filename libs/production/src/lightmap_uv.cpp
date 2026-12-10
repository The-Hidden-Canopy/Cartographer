#include <carto/production/lightmap_uv.hpp>

#include "uv_surface.hpp"

#include <carto/project/project.hpp>
#include <carto/project/transaction.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>

namespace carto::production {
namespace {

constexpr std::string_view kRecipeMagic = "CARTO_UNIQUE_LIGHTMAP_UV_RECIPE 2";
constexpr std::string_view kOutputMagic = "CARTO_UNIQUE_LIGHTMAP_UV_OUTPUT 2";
constexpr std::string_view kTileOutputMagic = "CARTO_UNIQUE_LIGHTMAP_UV_TILE_OUTPUT 1";
constexpr std::string_view kArtifactMagic = "CARTO_UNIQUE_LIGHTMAP_UV_ARTIFACT 2";
constexpr double kPlanarityRelativeTolerance = 1e-8;
constexpr double kGeometryEpsilon = 1e-12;

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

core::Diagnostic stale(std::string message) {
    return core::Diagnostic(core::ErrorCode::stale_data, std::move(message));
}

bool safe_text(std::string_view value, std::size_t maximum) {
    return !value.empty() && value.size() <= maximum &&
        std::all_of(value.begin(), value.end(), [](unsigned char byte) {
            return byte >= 0x20U && byte != 0x7fU && byte != '\n' && byte != '\r';
        });
}

std::string encode_hex(std::string_view value) {
    constexpr char digits[] = "0123456789abcdef";
    std::string encoded;
    encoded.reserve(value.size() * 2U);
    for (const char character : value) {
        const auto byte = static_cast<unsigned char>(character);
        encoded.push_back(digits[byte >> 4U]);
        encoded.push_back(digits[byte & 0x0fU]);
    }
    return encoded;
}

class CanonicalBytes final {
public:
    void text(std::string_view value) {
        u64(static_cast<std::uint64_t>(value.size()));
        bytes_.insert(bytes_.end(), value.begin(), value.end());
    }

    void u32(std::uint32_t value) {
        for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
            bytes_.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
        }
    }

    void u64(std::uint64_t value) {
        for (std::uint32_t shift = 0U; shift < 64U; shift += 8U) {
            bytes_.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
        }
    }

    void f64(double value) {
        u64(std::bit_cast<std::uint64_t>(value == 0.0 ? 0.0 : value));
    }

    void digest(const assets::Sha256Digest& value) {
        bytes_.insert(bytes_.end(), value.bytes.begin(), value.bytes.end());
    }

    [[nodiscard]] assets::Sha256Digest hash() const { return assets::sha256(bytes_); }

private:
    std::vector<std::uint8_t> bytes_;
};

std::string base64url(const assets::Sha256Digest& digest) {
    constexpr std::string_view alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string encoded;
    encoded.reserve(43U);
    std::uint32_t accumulator = 0U;
    unsigned bits = 0U;
    for (const std::uint8_t byte : digest.bytes) {
        accumulator = (accumulator << 8U) | byte;
        bits += 8U;
        while (bits >= 6U) {
            bits -= 6U;
            encoded.push_back(alphabet[(accumulator >> bits) & 0x3fU]);
        }
    }
    if (bits != 0U) {
        encoded.push_back(alphabet[(accumulator << (6U - bits)) & 0x3fU]);
    }
    return encoded;
}

std::string mesh_identity(std::string_view project_namespace, std::uint64_t mesh_asset) {
    return std::string(project_namespace) + "/mesh/" + std::to_string(mesh_asset);
}

struct FaceChart {
    geometry::FaceId face;
    std::vector<geometry::VertexId> vertices;
    std::vector<core::Vec2d> local_uvs;
    double minimum_u = 0.0;
    double minimum_v = 0.0;
    double width = 0.0;
    double height = 0.0;
};

struct FaceUvCoverage {
    geometry::FaceId face;
    std::size_t pair_checks{};
    std::vector<std::array<core::Vec2d, 3U>> triangles;

    [[nodiscard]] core::Result<void> admit(geometry::FaceId face_id,
        const std::array<core::Vec2d, 3U>& coordinates) {
        const auto a = coordinates[1] - coordinates[0];
        const auto b = coordinates[2] - coordinates[0];
        const double area = a.x * b.y - a.y * b.x;
        if (!std::isfinite(area) || area <= attributes::kDegenerateUvTwiceArea)
            return core::Result<void>::failure(validation("A UV chart has a collapsed or inverted triangle"));
        if (face_id != face) {
            face = face_id;
            triangles.clear();
        }
        for (const auto& prior : triangles) {
            if (pair_checks++ == 1'000'000U)
                return core::Result<void>::failure(validation("UV chart triangle coverage exceeds the pair check limit"));
            if (attributes::uv_triangles_overlap_with_area(prior, coordinates))
                return core::Result<void>::failure(validation("A UV chart overlaps within its source face"));
        }
        triangles.push_back(coordinates);
        return core::Result<void>::success();
    }
};

core::Result<void> validate_chart_padding(std::span<const LightmapUvCorner> corners, double padding) {
    struct Rectangle {
        std::uint32_t tile{};
        core::Vec2d minimum{};
        core::Vec2d maximum{};
    };
    std::map<geometry::FaceId, Rectangle> chart_bounds;
    for (const auto& corner : corners) {
        auto& box = chart_bounds.try_emplace(corner.face,
            Rectangle{corner.udim_tile, corner.uv, corner.uv}).first->second;
        box.minimum.x = std::min(box.minimum.x, corner.uv.x);
        box.minimum.y = std::min(box.minimum.y, corner.uv.y);
        box.maximum.x = std::max(box.maximum.x, corner.uv.x);
        box.maximum.y = std::max(box.maximum.y, corner.uv.y);
    }
    constexpr double tolerance = 1.0e-12;
    std::map<std::uint32_t, std::vector<Rectangle>> tile_bounds;
    for (auto& [face, box] : chart_bounds) {
        static_cast<void>(face);
        const std::uint32_t tile_index = box.tile - 1001U;
        const core::Vec2d origin{static_cast<double>(tile_index % 10U), static_cast<double>(tile_index / 10U)};
        box.minimum = box.minimum - core::Vec2d{padding, padding};
        box.maximum = box.maximum + core::Vec2d{padding, padding};
        if (box.minimum.x < origin.x - tolerance || box.minimum.y < origin.y - tolerance ||
            box.maximum.x > origin.x + 1.0 + tolerance || box.maximum.y > origin.y + 1.0 + tolerance) {
            return core::Result<void>::failure(validation("A lightmap chart crosses its tile padding"));
        }
        tile_bounds[box.tile].push_back(box);
    }
    for (auto& [tile, boxes] : tile_bounds) {
        static_cast<void>(tile);
        std::ranges::sort(boxes, {}, [](const Rectangle& box) { return box.minimum.x; });
        using VerticalKey = std::pair<double, std::size_t>;
        std::map<VerticalKey, double> active_y;
        std::multimap<double, VerticalKey> ends;
        for (std::size_t i = 0U; i < boxes.size(); ++i) {
            const auto& box = boxes[i];
            while (!ends.empty() && ends.begin()->first <= box.minimum.x + tolerance) {
                active_y.erase(ends.begin()->second);
                ends.erase(ends.begin());
            }
            const VerticalKey key{box.minimum.y, i};
            const auto next = active_y.lower_bound(key);
            // Earlier active intervals are already disjoint within tolerance.
            if ((next != active_y.end() && next->first.first < box.maximum.y - tolerance) ||
                (next != active_y.begin() && std::prev(next)->second > box.minimum.y + tolerance)) {
                return core::Result<void>::failure(validation("Lightmap chart padding overlaps another chart"));
            }
            active_y.emplace_hint(next, key, box.maximum.y);
            ends.emplace(box.maximum.x, key);
        }
    }
    return core::Result<void>::success();
}

struct Placement {
    std::uint32_t tile_index = 0U;
    std::uint32_t x = 0U;
    std::uint32_t y = 0U;
};

struct PackState {
    std::uint64_t cursor_x = 0U;
    std::uint64_t cursor_y = 0U;
    std::uint64_t shelf_height = 0U;
};

std::optional<std::vector<Placement>> pack_shelves(
    const std::vector<FaceChart>& charts,
    const std::vector<std::size_t>& order,
    double scale,
    std::uint32_t resolution,
    std::uint32_t padding,
    std::uint32_t maximum_tiles) {
    std::vector<Placement> placements(charts.size());
    std::vector<PackState> states;
    for (const std::size_t chart_index : order) {
        const FaceChart& chart = charts[chart_index];
        const double scaled_width = std::ceil(chart.width * scale);
        const double scaled_height = std::ceil(chart.height * scale);
        if (!std::isfinite(scaled_width) || !std::isfinite(scaled_height) ||
            scaled_width > static_cast<double>(resolution) ||
            scaled_height > static_cast<double>(resolution)) {
            return std::nullopt;
        }
        const std::uint64_t chart_width = std::max<std::uint64_t>(
            1U, static_cast<std::uint64_t>(scaled_width));
        const std::uint64_t chart_height = std::max<std::uint64_t>(
            1U, static_cast<std::uint64_t>(scaled_height));
        const std::uint64_t padded_width = chart_width + 2ULL * padding;
        const std::uint64_t padded_height = chart_height + 2ULL * padding;
        if (padded_width > resolution || padded_height > resolution) {
            return std::nullopt;
        }

        bool placed = false;
        for (std::size_t tile_index = 0U; tile_index < states.size(); ++tile_index) {
            PackState candidate = states[tile_index];
            if (candidate.cursor_x + padded_width > resolution) {
                candidate.cursor_y += candidate.shelf_height;
                candidate.cursor_x = 0U;
                candidate.shelf_height = 0U;
            }
            if (candidate.cursor_y + padded_height > resolution) continue;
            placements[chart_index] = Placement{
                static_cast<std::uint32_t>(tile_index),
                static_cast<std::uint32_t>(candidate.cursor_x + padding),
                static_cast<std::uint32_t>(candidate.cursor_y + padding)};
            candidate.cursor_x += padded_width;
            candidate.shelf_height = std::max(candidate.shelf_height, padded_height);
            states[tile_index] = candidate;
            placed = true;
            break;
        }
        if (placed) continue;
        if (states.size() >= maximum_tiles) return std::nullopt;

        PackState first_chart;
        placements[chart_index] = Placement{
            static_cast<std::uint32_t>(states.size()), padding, padding};
        first_chart.cursor_x = padded_width;
        first_chart.shelf_height = padded_height;
        states.push_back(first_chart);
    }
    return placements;
}

std::uint32_t udim_number(std::uint32_t tile_index) {
    return 1001U + tile_index;
}

bool valid_uv_tile_settings(std::uint32_t resolution, std::uint32_t padding, std::uint32_t maximum_tiles) {
    return resolution >= 16U && resolution <= kMaxBakeTextureExtent && padding > 0U &&
        padding <= resolution / 8U && maximum_tiles > 0U && maximum_tiles <= kMaxUniqueLightmapUdimTiles;
}

} // namespace

core::Result<void> UniqueLightmapUvRecipe::validate() const {
    if (!safe_text(project_namespace, 1024U) || mesh_asset == 0U ||
        source.identity != mesh_identity(project_namespace, mesh_asset)) {
        return core::Result<void>::failure(invalid(
            "lightmap UV recipe requires a stable project namespace and mesh identity"));
    }
    if (auto result = source.validate(); !result) return result;
    if (output_uv_set == 0U || !safe_text(output_name, 128U) ||
        !safe_text(output_layer_id, 128U)) {
        return core::Result<void>::failure(invalid(
            "lightmap UV recipe requires a new UV-set identity, name, and layer id"));
    }
    if (!valid_uv_tile_settings(resolution, padding_texels, maximum_udim_tiles)) {
        return core::Result<void>::failure(invalid(
            "lightmap UV resolution, texel padding, or UDIM tile budget is outside the supported bounds"));
    }
    return core::Result<void>::success();
}

std::string UniqueLightmapUvRecipe::serialize() const {
    if (!validate()) return {};
    std::ostringstream output;
    output << kRecipeMagic << '\n'
           << "version=" << kUniqueLightmapUvVersion << '\n'
           << "project.namespace=" << encode_hex(project_namespace) << '\n'
           << "mesh.asset=" << mesh_asset << '\n'
           << "source.identity=" << encode_hex(source.identity) << '\n'
           << "source.revision=" << source.revision.value() << '\n'
           << "source.digest=" << source.content_digest.hex() << '\n'
           << "output.uv_set=" << output_uv_set << '\n'
           << "output.name=" << encode_hex(output_name) << '\n'
           << "output.layer=" << encode_hex(output_layer_id) << '\n'
           << "resolution=" << resolution << '\n'
           << "padding.texels=" << padding_texels << '\n'
           << "maximum.udim.tiles=" << maximum_udim_tiles << '\n'
           << "chart.strategy=planar-face-v1\n"
           << "packing.strategy=udim-shelf-largest-first-v2\n"
           << "density.policy=uniform-across-used-tiles-v1\n";
    return output.str();
}

core::Result<assets::Sha256Digest> UniqueLightmapUvRecipe::settings_digest() const {
    const std::string serialized = serialize();
    if (serialized.empty()) {
        return core::Result<assets::Sha256Digest>::failure(invalid(
            "cannot digest an invalid unique-lightmap UV recipe"));
    }
    const auto* data = reinterpret_cast<const std::uint8_t*>(serialized.data());
    return core::Result<assets::Sha256Digest>::success(assets::sha256(
        std::span<const std::uint8_t>(data, serialized.size())));
}

core::Result<void> UniqueLightmapUvArtifact::refresh_digests() {
    if (auto result = recipe.validate(); !result) return result;
    if (algorithm != "carto.lightmap.face-planar-udim-pack.v2" ||
        evidence_class != "carto.cpu-reference" ||
        !std::isfinite(texels_per_unit) || texels_per_unit <= 0.0 ||
        corners.empty() || corners.size() > kMaxUniqueLightmapUvCorners) {
        return core::Result<void>::failure(validation(
            "unique-lightmap UV artifact identity or output size is invalid"));
    }
    const auto settings = recipe.settings_digest();
    if (!settings) return core::Result<void>::failure(settings.error());
    settings_digest = settings.value();

    CanonicalBytes output;
    output.text(kOutputMagic);
    output.u64(static_cast<std::uint64_t>(corners.size()));
    geometry::CornerId previous{};
    std::map<std::uint32_t, std::vector<LightmapUvCorner>> corners_by_tile;
    std::map<geometry::FaceId, std::uint32_t> tile_by_face;
    for (const LightmapUvCorner& corner : corners) {
        if (!corner.corner || (previous && !(previous < corner.corner)) ||
            !corner.face || corner.udim_tile < 1001U ||
            corner.udim_tile >= 1001U + recipe.maximum_udim_tiles ||
            !corner.uv.finite()) {
            return core::Result<void>::failure(validation(
                "unique-lightmap UV artifact has duplicate identities or an invalid UDIM address"));
        }
        const std::uint32_t tile_index = corner.udim_tile - 1001U;
        const double tile_u = static_cast<double>(tile_index % 10U);
        const double tile_v = static_cast<double>(tile_index / 10U);
        if (corner.uv.x < tile_u || corner.uv.x >= tile_u + 1.0 ||
            corner.uv.y < tile_v || corner.uv.y >= tile_v + 1.0) {
            return core::Result<void>::failure(validation(
                "unique-lightmap UV coordinate does not belong to its declared UDIM tile"));
        }
        const auto [face_tile, inserted] = tile_by_face.emplace(corner.face, corner.udim_tile);
        if (!inserted && face_tile->second != corner.udim_tile) {
            return core::Result<void>::failure(validation(
                "unique-lightmap face corners span multiple UDIM tiles"));
        }
        previous = corner.corner;
        output.u64(corner.corner.value);
        output.u64(corner.face.value);
        output.u32(corner.udim_tile);
        output.f64(corner.uv.x);
        output.f64(corner.uv.y);
        corners_by_tile[corner.udim_tile].push_back(corner);
    }

    tiles.clear();
    tiles.reserve(corners_by_tile.size());
    for (const auto& [tile_number, tile_corners] : corners_by_tile) {
        CanonicalBytes tile_output;
        tile_output.text(kTileOutputMagic);
        tile_output.u32(tile_number);
        tile_output.u64(static_cast<std::uint64_t>(tile_corners.size()));
        std::set<geometry::FaceId> tile_faces;
        for (const LightmapUvCorner& corner : tile_corners) {
            tile_output.u64(corner.corner.value);
            tile_output.u64(corner.face.value);
            tile_output.f64(corner.uv.x);
            tile_output.f64(corner.uv.y);
            tile_faces.insert(corner.face);
        }
        tiles.push_back(LightmapUvTileReceipt{
            tile_number,
            static_cast<std::uint64_t>(tile_faces.size()),
            static_cast<std::uint64_t>(tile_corners.size()),
            tile_output.hash()});
    }
    if (tiles.empty() || tiles.size() > recipe.maximum_udim_tiles ||
        tiles.front().udim_tile != 1001U) {
        return core::Result<void>::failure(validation(
            "unique-lightmap UDIM output must use a contiguous tile set beginning at 1001"));
    }
    for (std::size_t index = 0U; index < tiles.size(); ++index) {
        if (tiles[index].udim_tile != 1001U + index) {
            return core::Result<void>::failure(validation(
                "unique-lightmap UDIM output contains a gap in its scheduled tile set"));
        }
    }
    byte_size = static_cast<std::uint64_t>(corners.size()) * 36ULL +
        static_cast<std::uint64_t>(tiles.size()) * 52ULL;
    output.u64(static_cast<std::uint64_t>(tiles.size()));
    for (const LightmapUvTileReceipt& tile : tiles) {
        output.u32(tile.udim_tile);
        output.u64(tile.face_count);
        output.u64(tile.corner_count);
        output.digest(tile.output_digest);
    }
    output_digest = output.hash();

    CanonicalBytes artifact;
    artifact.text(kArtifactMagic);
    artifact.text(recipe.serialize());
    artifact.text(algorithm);
    artifact.text(evidence_class);
    artifact.digest(settings_digest);
    artifact.digest(output_digest);
    artifact.u64(byte_size);
    artifact.f64(texels_per_unit);
    artifact.u64(static_cast<std::uint64_t>(corners.size()));
    for (const LightmapUvCorner& corner : corners) {
        artifact.u64(corner.corner.value);
        artifact.u64(corner.face.value);
        artifact.u32(corner.udim_tile);
        artifact.f64(corner.uv.x);
        artifact.f64(corner.uv.y);
    }
    artifact.u64(static_cast<std::uint64_t>(tiles.size()));
    for (const LightmapUvTileReceipt& tile : tiles) {
        artifact.u32(tile.udim_tile);
        artifact.u64(tile.face_count);
        artifact.u64(tile.corner_count);
        artifact.digest(tile.output_digest);
    }
    artifact_digest = artifact.hash();
    return core::Result<void>::success();
}

core::Result<void> UniqueLightmapUvArtifact::validate(
    const geometry::EditableMesh& current_source) const {
    if (auto result = recipe.validate(); !result) return result;
    const auto current_binding = bind_bake_source(recipe.source.identity, current_source);
    if (!current_binding) return core::Result<void>::failure(current_binding.error());
    if (current_binding.value() != recipe.source) {
        return core::Result<void>::failure(stale(
            "unique-lightmap UV artifact source revision or content digest is stale"));
    }
    const auto topology = current_source.topology();
    if (!topology) return core::Result<void>::failure(topology.error());
    if (topology.value().corners.size() != corners.size() || corners.size() > kMaxUniqueLightmapUvCorners) {
        return core::Result<void>::failure(validation(
            "unique-lightmap UV artifact corner count differs from its source mesh"));
    }
    std::map<geometry::CornerId, const geometry::CornerRecord*> expected_by_corner;
    for (const geometry::CornerRecord& corner : topology.value().corners) {
        expected_by_corner.emplace(corner.id, &corner);
    }
    std::map<std::pair<geometry::FaceId, geometry::VertexId>, core::Vec2d> coordinates_by_vertex;
    for (const LightmapUvCorner& corner : corners) {
        const auto expected = expected_by_corner.find(corner.corner);
        if (expected == expected_by_corner.end() || expected->second->face != corner.face ||
            !coordinates_by_vertex.emplace(std::pair{corner.face, expected->second->vertex}, corner.uv).second) {
            return core::Result<void>::failure(validation(
                "unique-lightmap UV artifact contains an unknown corner or mismatched face identity"));
        }
        expected_by_corner.erase(expected);
    }
    if (!expected_by_corner.empty()) {
        return core::Result<void>::failure(validation(
            "unique-lightmap UV artifact omits source corner identities"));
    }
    UniqueLightmapUvArtifact rebuilt = *this;
    if (auto result = rebuilt.refresh_digests(); !result) return result;
    if (rebuilt.settings_digest != settings_digest ||
        rebuilt.output_digest != output_digest || rebuilt.artifact_digest != artifact_digest ||
        rebuilt.tiles != tiles || rebuilt.byte_size != byte_size) {
        return core::Result<void>::failure(validation(
            "unique-lightmap UV artifact digest does not match its recipe and coordinates"));
    }
    if (auto padding = validate_chart_padding(corners, static_cast<double>(recipe.padding_texels) / recipe.resolution);
        !padding) return padding;
    if (!detail::uv_triangulation_work_allowed(current_source.faces_sorted()))
        return core::Result<void>::failure(validation("Lightmap UV polygon triangulation exceeds its work limit"));
    const auto compiled = current_source.compile();
    if (!compiled) return core::Result<void>::failure(compiled.error());
    const auto& surface = compiled.value();
    FaceUvCoverage coverage;
    for (std::size_t i = 0; i < surface.triangle_faces.size(); ++i) {
        const auto face = surface.triangle_faces[i];
        std::array<core::Vec2d, 3U> coordinates;
        for (std::size_t j = 0; j < coordinates.size(); ++j) {
            const auto vertex = surface.vertex_ids[surface.indices[i * 3 + j]];
            const auto found = coordinates_by_vertex.find({face, vertex});
            if (found == coordinates_by_vertex.end())
                return core::Result<void>::failure(validation("Compiled lightmap triangle lost a source corner"));
            coordinates[j] = found->second;
        }
        if (auto accepted = coverage.admit(face, coordinates); !accepted) return accepted;
    }
    return core::Result<void>::success();
}

core::Result<UniqueLightmapUvRecipe> make_unique_lightmap_uv_recipe(
    const project::ProjectDocument& document,
    std::uint64_t mesh_asset,
    attributes::UvSetId output_uv_set,
    std::string output_name,
    std::string output_layer_id,
    std::uint32_t resolution,
    std::uint32_t padding_texels,
    std::uint32_t maximum_udim_tiles) {
    const auto mesh = document.meshes().find(mesh_asset);
    if (mesh == document.meshes().end()) {
        return core::Result<UniqueLightmapUvRecipe>::failure(core::Diagnostic(
            core::ErrorCode::not_found, "lightmap UV target mesh asset does not exist"));
    }
    UniqueLightmapUvRecipe recipe;
    recipe.project_namespace = document.source_namespace();
    recipe.mesh_asset = mesh_asset;
    recipe.source.identity = mesh_identity(recipe.project_namespace, mesh_asset);
    const auto source = bind_bake_source(recipe.source.identity, mesh->second);
    if (!source) return core::Result<UniqueLightmapUvRecipe>::failure(source.error());
    recipe.source = source.value();
    recipe.output_uv_set = output_uv_set;
    recipe.output_name = std::move(output_name);
    recipe.output_layer_id = std::move(output_layer_id);
    recipe.resolution = resolution;
    recipe.padding_texels = padding_texels;
    recipe.maximum_udim_tiles = maximum_udim_tiles;
    if (auto result = recipe.validate(); !result) {
        return core::Result<UniqueLightmapUvRecipe>::failure(result.error());
    }
    return core::Result<UniqueLightmapUvRecipe>::success(std::move(recipe));
}

static core::Result<UniqueLightmapUvArtifact> compile_planar_face_charts(
    const UniqueLightmapUvRecipe& recipe,
    const geometry::EditableMesh& source, bool rechart_existing_faces) {
    if (auto result = recipe.validate(); !result) {
        return core::Result<UniqueLightmapUvArtifact>::failure(result.error());
    }
    const auto current_binding = bind_bake_source(recipe.source.identity, source);
    if (!current_binding) {
        return core::Result<UniqueLightmapUvArtifact>::failure(current_binding.error());
    }
    if (current_binding.value() != recipe.source) {
        return core::Result<UniqueLightmapUvArtifact>::failure(stale(
            "unique-lightmap UV recipe is bound to another mesh revision or content digest"));
    }
    if (source.uv_sets().find(recipe.output_uv_set) != nullptr ||
        source.attributes().find(recipe.output_layer_id) != nullptr) {
        return core::Result<UniqueLightmapUvArtifact>::failure(validation(
            "unique-lightmap UV output set or layer already exists on the source mesh"));
    }
    const auto topology = source.topology();
    if (!topology) {
        return core::Result<UniqueLightmapUvArtifact>::failure(topology.error());
    }
    if (topology.value().corners.empty() ||
        topology.value().corners.size() > kMaxUniqueLightmapUvCorners) {
        return core::Result<UniqueLightmapUvArtifact>::failure(validation(
            "unique-lightmap UV source corner count is outside the supported bound"));
    }

    std::map<std::pair<geometry::FaceId, geometry::VertexId>, geometry::CornerId> corner_ids;
    for (const geometry::CornerRecord& corner : topology.value().corners) {
        if (!corner_ids.emplace(std::make_pair(corner.face, corner.vertex), corner.id).second) {
            return core::Result<UniqueLightmapUvArtifact>::failure(validation(
                "unique-lightmap UV source has ambiguous face-corner identity"));
        }
    }

    std::vector<FaceChart> charts;
    charts.reserve(source.face_count());
    const auto faces = source.faces_sorted();
    std::uint64_t total_corners = 0U;
    for (const geometry::Face& face : faces) {
        if (face.vertices.size() < 3U) {
            return core::Result<UniqueLightmapUvArtifact>::failure(validation(
                "unique-lightmap UV source contains a face with fewer than three vertices"));
        }
        if (face.vertices.size() > kMaxUniqueLightmapUvCorners - total_corners) {
            return core::Result<UniqueLightmapUvArtifact>::failure(validation(
                "unique-lightmap UV source exceeds its bounded corner count"));
        }
        total_corners += static_cast<std::uint64_t>(face.vertices.size());
        std::vector<core::Vec3d> positions;
        positions.reserve(face.vertices.size());
        for (const geometry::VertexId id : face.vertices) {
            const geometry::Vertex* vertex = source.find_vertex(id);
            if (vertex == nullptr || !vertex->position.finite()) {
                return core::Result<UniqueLightmapUvArtifact>::failure(validation(
                    "unique-lightmap UV face references a missing or non-finite vertex"));
            }
            positions.push_back(vertex->position);
        }

        core::Vec3d face_normal{};
        double scale = 0.0;
        std::size_t longest_edge = 0U;
        double longest_edge_squared = 0.0;
        for (std::size_t index = 0U; index < positions.size(); ++index) {
            const core::Vec3d current = positions[index];
            const core::Vec3d next = positions[(index + 1U) % positions.size()];
            face_normal.x += (current.y - next.y) * (current.z + next.z);
            face_normal.y += (current.z - next.z) * (current.x + next.x);
            face_normal.z += (current.x - next.x) * (current.y + next.y);
            const double edge_length_squared = (next - current).length_squared();
            if (edge_length_squared > longest_edge_squared) {
                longest_edge_squared = edge_length_squared;
                longest_edge = index;
            }
            scale = std::max(scale, std::sqrt(edge_length_squared));
        }
        face_normal = face_normal.normalized();
        if (!face_normal.finite() || face_normal.length_squared() <= 0.0 ||
            !std::isfinite(scale) || scale <= std::numeric_limits<double>::min() ||
            longest_edge_squared <= kGeometryEpsilon * scale * scale) {
            return core::Result<UniqueLightmapUvArtifact>::failure(validation(
                "unique-lightmap UV source contains a degenerate planar face"));
        }
        const core::Vec3d anchor = positions.front();
        if (!rechart_existing_faces) {
            for (const core::Vec3d position : positions) {
                if (std::abs(core::dot(position - anchor, face_normal)) >
                    kPlanarityRelativeTolerance * scale) {
                    return core::Result<UniqueLightmapUvArtifact>::failure(core::Diagnostic(
                        core::ErrorCode::unsupported,
                        "unique-lightmap UV generation currently requires planar faces"));
                }
            }
        }

        const core::Vec3d tangent = (positions[(longest_edge + 1U) % positions.size()] -
            positions[longest_edge]).normalized();
        const core::Vec3d bitangent = core::cross(face_normal, tangent).normalized();
        if (!tangent.finite() || tangent.length_squared() <= 0.0 ||
            !bitangent.finite() || bitangent.length_squared() <= 0.0) {
            return core::Result<UniqueLightmapUvArtifact>::failure(validation(
                "unique-lightmap UV face could not produce a stable planar basis"));
        }
        FaceChart chart;
        chart.face = face.id;
        chart.vertices = face.vertices;
        chart.local_uvs.reserve(positions.size());
        chart.minimum_u = std::numeric_limits<double>::infinity();
        chart.minimum_v = std::numeric_limits<double>::infinity();
        double maximum_u = -std::numeric_limits<double>::infinity();
        double maximum_v = -std::numeric_limits<double>::infinity();
        for (const core::Vec3d position : positions) {
            const core::Vec3d relative = position - anchor;
            const core::Vec2d uv{core::dot(relative, tangent), core::dot(relative, bitangent)};
            chart.local_uvs.push_back(uv);
            chart.minimum_u = std::min(chart.minimum_u, uv.x);
            chart.minimum_v = std::min(chart.minimum_v, uv.y);
            maximum_u = std::max(maximum_u, uv.x);
            maximum_v = std::max(maximum_v, uv.y);
        }
        chart.width = maximum_u - chart.minimum_u;
        chart.height = maximum_v - chart.minimum_v;
        if (!std::isfinite(chart.width) || !std::isfinite(chart.height) ||
            chart.width <= kGeometryEpsilon * scale ||
            chart.height <= kGeometryEpsilon * scale) {
            return core::Result<UniqueLightmapUvArtifact>::failure(validation(
                "unique-lightmap UV face projects to a degenerate chart"));
        }
        double signed_area = 0.0;
        for (std::size_t index = 0U; index < chart.local_uvs.size(); ++index) {
            const core::Vec2d a = chart.local_uvs[index];
            const core::Vec2d b = chart.local_uvs[(index + 1U) % chart.local_uvs.size()];
            signed_area += a.x * b.y - b.x * a.y;
        }
        if (!std::isfinite(signed_area) || std::abs(signed_area) <=
            kGeometryEpsilon * scale * scale) {
            return core::Result<UniqueLightmapUvArtifact>::failure(validation(
                "unique-lightmap UV face has zero projected area"));
        }
        charts.push_back(std::move(chart));
    }
    if (charts.empty()) {
        return core::Result<UniqueLightmapUvArtifact>::failure(validation(
            "unique-lightmap UV source contains no charts"));
    }
    const std::uint64_t chart_tile_candidates =
        static_cast<std::uint64_t>(charts.size()) * recipe.maximum_udim_tiles;
    if (chart_tile_candidates > kMaxUniqueLightmapPackCandidates) {
        return core::Result<UniqueLightmapUvArtifact>::failure(core::Diagnostic(
            core::ErrorCode::unsupported,
            "unique-lightmap UDIM packing workload exceeds its bounded chart-tile candidate budget"));
    }

    std::vector<std::size_t> order(charts.size());
    for (std::size_t index = 0U; index < order.size(); ++index) order[index] = index;
    std::stable_sort(order.begin(), order.end(), [&charts](std::size_t left, std::size_t right) {
        const FaceChart& a = charts[left];
        const FaceChart& b = charts[right];
        const double a_long = std::max(a.width, a.height);
        const double b_long = std::max(b.width, b.height);
        if (a_long != b_long) return a_long > b_long;
        const double a_area = a.width * a.height;
        const double b_area = b.width * b.height;
        if (a_area != b_area) return a_area > b_area;
        return a.face < b.face;
    });

    double maximum_extent = 0.0;
    for (const FaceChart& chart : charts) {
        maximum_extent = std::max(maximum_extent, std::max(chart.width, chart.height));
    }
    double high = static_cast<double>(recipe.resolution - 2U * recipe.padding_texels) /
        maximum_extent;
    if (!std::isfinite(high)) high = std::numeric_limits<double>::max() / 4.0;
    double low = 0.0;
    auto placements = pack_shelves(charts, order, low,
        recipe.resolution, recipe.padding_texels, recipe.maximum_udim_tiles);
    if (!placements) {
        return core::Result<UniqueLightmapUvArtifact>::failure(core::Diagnostic(
            core::ErrorCode::unsupported,
            "lightmap charts and required padding cannot fit in the requested UDIM tile budget"));
    }
    auto full_density = pack_shelves(charts, order, high,
        recipe.resolution, recipe.padding_texels, recipe.maximum_udim_tiles);
    if (full_density) {
        low = high;
        placements = std::move(full_density);
    } else {
        for (std::uint32_t iteration = 0U; iteration < 48U; ++iteration) {
            const double middle = low + (high - low) * 0.5;
            auto candidate = pack_shelves(charts, order, middle,
                recipe.resolution, recipe.padding_texels, recipe.maximum_udim_tiles);
            if (candidate) {
                low = middle;
                placements = std::move(candidate);
            } else {
                high = middle;
            }
        }
    }
    if (!placements || !std::isfinite(low) || low <= 0.0) {
        return core::Result<UniqueLightmapUvArtifact>::failure(validation(
            "lightmap chart packing did not produce a positive texel density"));
    }

    std::map<geometry::CornerId, LightmapUvCorner> uv_by_corner;
    for (std::size_t chart_index = 0U; chart_index < charts.size(); ++chart_index) {
        const FaceChart& chart = charts[chart_index];
        const Placement placement = (*placements)[chart_index];
        const std::uint32_t tile_u = placement.tile_index % 10U;
        const std::uint32_t tile_v = placement.tile_index / 10U;
        const std::uint32_t tile_number = udim_number(placement.tile_index);
        for (std::size_t corner_index = 0U; corner_index < chart.vertices.size(); ++corner_index) {
            const auto corner = corner_ids.find(std::make_pair(
                chart.face, chart.vertices[corner_index]));
            if (corner == corner_ids.end()) {
                return core::Result<UniqueLightmapUvArtifact>::failure(validation(
                    "unique-lightmap UV face is missing a stable topology corner"));
            }
            const core::Vec2d local = chart.local_uvs[corner_index];
            const core::Vec2d uv{
                static_cast<double>(tile_u) +
                    (static_cast<double>(placement.x) + (local.x - chart.minimum_u) * low) /
                        recipe.resolution,
                static_cast<double>(tile_v) +
                    (static_cast<double>(placement.y) + (local.y - chart.minimum_v) * low) /
                        recipe.resolution};
            if (!uv_by_corner.emplace(corner->second, LightmapUvCorner{
                    corner->second, chart.face, tile_number, uv}).second) {
                return core::Result<UniqueLightmapUvArtifact>::failure(validation(
                    "unique-lightmap UV generator produced a duplicate corner identity"));
            }
        }
    }

    UniqueLightmapUvArtifact artifact;
    artifact.recipe = recipe;
    artifact.algorithm = "carto.lightmap.face-planar-udim-pack.v2";
    artifact.texels_per_unit = low;
    artifact.corners.reserve(uv_by_corner.size());
    for (const auto& [corner, data] : uv_by_corner) {
        static_cast<void>(corner);
        artifact.corners.push_back(data);
    }
    if (auto result = artifact.refresh_digests(); !result) {
        return core::Result<UniqueLightmapUvArtifact>::failure(result.error());
    }
    if (auto result = artifact.validate(source); !result) {
        return core::Result<UniqueLightmapUvArtifact>::failure(result.error());
    }
    return core::Result<UniqueLightmapUvArtifact>::success(std::move(artifact));
}

core::Result<UniqueLightmapUvArtifact> compile_unique_lightmap_uv(
    const UniqueLightmapUvRecipe& recipe, const geometry::EditableMesh& source) {
    return compile_planar_face_charts(recipe, source, false);
}

core::Result<std::vector<geometry::FaceId>> uv_island_faces(
    const geometry::EditableMesh& source, attributes::UvSetId uv_set, geometry::FaceId seed,
    std::size_t max_source_corners) {
    using Result = core::Result<std::vector<geometry::FaceId>>;
    using Domain = attributes::AttributeDomain;
    using Type = attributes::AttributeType;
    const auto* descriptor = source.uv_sets().find(uv_set);
    const auto* uv = descriptor ? source.attributes().find(descriptor->layer_id) : nullptr;
    if (!source.find_face(seed) || !uv || uv->descriptor.domain != Domain::corner || uv->descriptor.type != Type::vec2)
        return Result::failure(validation("UV island requires a source face and authored corner UVs"));
    if (uv->values.size() > max_source_corners)
        return Result::failure({core::ErrorCode::unsupported, "UV island exceeds the source corner limit"});
    const auto topology = source.topology();
    if (!topology) return Result::failure(topology.error());
    const auto& shape = topology.value();
    if (uv->values.size() != shape.corners.size())
        return Result::failure(validation("UV island requires UV values on all source corners"));
    const auto* seams = source.attributes().find(attributes::uv_seam_attribute_id(uv_set));
    if (seams) {
        if (seams->descriptor.domain != Domain::edge || seams->descriptor.type != Type::boolean)
            return Result::failure(validation("UV island requires a boolean edge seam layer"));
        if (auto valid = seams->validate(shape.edges.size()); !valid)
            return Result::failure(valid.error().with_context("UV island seam layer"));
    }

    std::map<std::pair<geometry::FaceId, geometry::VertexId>, core::Vec2d> coordinates;
    for (std::size_t i = 0U; i < shape.corners.size(); ++i) {
        const auto& corner = shape.corners[i];
        const auto* point = std::get_if<core::Vec2d>(&uv->values[i]);
        if (!point || !point->finite() || !coordinates.emplace(std::pair{corner.face, corner.vertex}, *point).second)
            return Result::failure(validation("UV island has invalid corner data"));
    }
    const auto face_for_half = [&shape](geometry::HalfEdgeId id) {
        const auto side = std::lower_bound(shape.half_edges.begin(), shape.half_edges.end(), id,
            [](const auto& half, auto key) { return half.id < key; });
        return side != shape.half_edges.end() && side->id == id ? side->face : geometry::FaceId{};
    };
    std::map<geometry::FaceId, std::vector<geometry::FaceId>> adjacent;
    for (std::size_t i = 0U; i < shape.edges.size(); ++i) {
        const auto& edge = shape.edges[i];
        if (!edge.second_half_edge || (seams && std::get<bool>(seams->values[i]))) continue;
        const auto first = face_for_half(edge.first_half_edge);
        const auto second = face_for_half(*edge.second_half_edge);
        if (!first || !second) return Result::failure(validation("UV island lost a shared edge side"));
        const auto matches = [&](geometry::VertexId vertex) {
            const auto a = coordinates.find({first, vertex}), b = coordinates.find({second, vertex});
            return a != coordinates.end() && b != coordinates.end() &&
                (a->second - b->second).length_squared() <= attributes::kUvInspectionSeamToleranceSquared;
        };
        if (matches(edge.first) && matches(edge.second)) {
            adjacent[first].push_back(second);
            adjacent[second].push_back(first);
        }
    }
    std::vector<geometry::FaceId> island{seed};
    std::set<geometry::FaceId> visited{seed};
    for (std::size_t i = 0U; i < island.size(); ++i) {
        const auto links = adjacent.find(island[i]);
        if (links == adjacent.end()) continue;
        for (const auto neighbor : links->second) {
            if (visited.insert(neighbor).second) island.push_back(neighbor);
        }
    }
    std::sort(island.begin(), island.end());
    return Result::success(std::move(island));
}

core::Result<DegenerateUvRepairProduct> repair_degenerate_uv_faces(
    const geometry::EditableMesh& source, const DegenerateUvRepairSettings& settings) {
    using Result = core::Result<DegenerateUvRepairProduct>;
    using Domain = attributes::AttributeDomain;
    using Type = attributes::AttributeType;
    const auto* descriptor = source.uv_sets().find(settings.source_uv_set);
    const auto* uv = descriptor ? source.attributes().find(descriptor->layer_id) : nullptr;
    if (!uv || uv->descriptor.domain != Domain::corner || uv->descriptor.type != Type::vec2 ||
        uv->values.empty() || uv->values.size() > DegenerateUvRepairSettings::kMaxSourceCorners)
        return Result::failure(validation("UV repair requires a bounded authored corner UV set"));
    const auto suffix = std::to_string(settings.output_uv_set);
    const auto output_layer = "uv.repaired." + suffix;
    const auto output_seams = attributes::uv_seam_attribute_id(settings.output_uv_set);
    if (settings.output_uv_set == 0U || source.uv_sets().find(settings.output_uv_set) ||
        source.attributes().find(output_layer) || source.attributes().find(output_seams) ||
        settings.maximum_tiles == 0U || settings.maximum_tiles > kMaxUniqueLightmapUdimTiles)
        return Result::failure(validation("UV repair requires a new output identity and a valid tile bound"));
    if (!safe_text(settings.project_namespace, 1024U) || settings.mesh_asset == 0U ||
        !valid_uv_tile_settings(settings.resolution, settings.padding_texels, settings.maximum_tiles))
        return Result::failure(validation("UV repair requires valid source scope and tile settings"));
    const auto topology = source.topology();
    if (!topology) return Result::failure(topology.error());
    const auto& corners = topology.value().corners;
    if (uv->values.size() != corners.size()) return Result::failure(validation("UV repair source corners changed"));
    const auto compiled = source.compile();
    if (!compiled) return Result::failure(compiled.error());

    std::map<std::pair<geometry::FaceId, geometry::VertexId>, std::size_t> coordinate_slots;
    for (std::size_t i = 0U; i < corners.size(); ++i) {
        const auto* point = std::get_if<core::Vec2d>(&uv->values[i]);
        if (!point || !point->finite() || !coordinate_slots.emplace(std::pair{corners[i].face, corners[i].vertex}, i).second)
            return Result::failure(validation("UV repair source has malformed or ambiguous corners"));
    }
    const auto& triangles = compiled.value();
    const auto triangle_uv = [&](const auto& values, std::size_t triangle) {
        const auto face = triangles.triangle_faces[triangle];
        const auto point = [&](std::size_t edge) {
            const auto vertex = triangles.vertex_ids[triangles.indices[triangle * 3U + edge]];
            return std::get<core::Vec2d>(values[coordinate_slots.at({face, vertex})]);
        };
        return std::array{point(0U), point(1U), point(2U)};
    };
    const auto area_twice = [](const std::array<core::Vec2d, 3U>& triangle) {
        const auto a = triangle[1U] - triangle[0U];
        const auto b = triangle[2U] - triangle[0U];
        return a.x * b.y - a.y * b.x;
    };
    const auto& pair = settings.overlap_pair;
    const bool move_island = pair && pair->relocate_island;
    if (pair && (!pair->relocate || !pair->keep || pair->relocate == pair->keep))
        return Result::failure(validation("UV overlap repair requires two distinct source faces"));
    std::set<geometry::FaceId> affected;
    std::vector<std::array<core::Vec2d, 3U>> relocated_uv, retained_uv;
    geometry::FaceId winding_face;
    double previous_uv_area = 0.0;
    for (std::size_t i = 0U; i < triangles.triangle_faces.size(); ++i) {
        const auto face = triangles.triangle_faces[i];
        if (pair && face != pair->relocate && face != pair->keep) continue;
        if (face != winding_face) {
            winding_face = face;
            previous_uv_area = 0.0;
        }
        const auto coordinates = triangle_uv(uv->values, i);
        const double area = area_twice(coordinates);
        if (!std::isfinite(area)) return Result::failure(validation("UV repair cannot measure a source triangle"));
        if (std::abs(area) <= attributes::kDegenerateUvTwiceArea) {
            if (!pair) affected.insert(face);
        } else if (pair) {
            auto& destination = face == pair->relocate ? relocated_uv : retained_uv;
            destination.push_back(coordinates);
        } else {
            if (previous_uv_area != 0.0 && (previous_uv_area > 0.0) != (area > 0.0))
                affected.insert(face);
            previous_uv_area = area;
        }
    }
    if (pair) {
        constexpr std::size_t max_pair_checks = 1'000'000U;
        std::size_t checks = 0U;
        bool observed = false;
        for (const auto& first : relocated_uv) {
            for (const auto& second : retained_uv) {
                if (checks++ == max_pair_checks)
                    return Result::failure(validation("UV overlap repair reached its pair check limit"));
                if (attributes::uv_triangles_overlap_with_area(first, second)) {
                    observed = true;
                    break;
                }
            }
            if (observed) break;
        }
        if (!observed) return Result::failure(validation("The requested faces have no positive-area UV overlap"));
        if (move_island) {
            const auto island = uv_island_faces(source, settings.source_uv_set, pair->relocate,
                DegenerateUvRepairSettings::kMaxSourceCorners);
            if (!island) return Result::failure(island.error());
            if (std::binary_search(island.value().begin(), island.value().end(), pair->keep))
                return Result::failure(validation("An overlap within one island requires moving a face"));
            affected.insert(island.value().begin(), island.value().end());
        } else {
            affected.insert(pair->relocate);
        }
    }
    if (affected.empty()) return Result::failure(validation("The source set has no collapsed or folded UV faces"));

    struct Box { core::Vec2d minimum, maximum; };
    const auto expand = [](Box& box, core::Vec2d point) {
        box.minimum.x = std::min(box.minimum.x, point.x);
        box.minimum.y = std::min(box.minimum.y, point.y);
        box.maximum.x = std::max(box.maximum.x, point.x);
        box.maximum.y = std::max(box.maximum.y, point.y);
    };
    std::optional<Box> island_bounds;
    std::map<geometry::FaceId, Box> preserved;
    for (std::size_t i = 0U; i < corners.size(); ++i) {
        const auto point = std::get<core::Vec2d>(uv->values[i]);
        if (affected.contains(corners[i].face)) {
            if (move_island) {
                if (!island_bounds) island_bounds = Box{point, point};
                else expand(*island_bounds, point);
            }
            continue;
        }
        expand(preserved.try_emplace(corners[i].face, Box{point, point}).first->second, point);
    }
    std::vector<std::uint32_t> empty_tiles;
    for (std::uint32_t i = 0U; i < kMaxUniqueLightmapUdimTiles && empty_tiles.size() < settings.maximum_tiles; ++i) {
        const double u = i % 10U;
        const double v = i / 10U;
        const bool occupied = std::any_of(preserved.begin(), preserved.end(), [&](const auto& face) {
            const auto& box = face.second;
            return box.maximum.x >= u && box.minimum.x <= u + 1.0 &&
                box.maximum.y >= v && box.minimum.y <= v + 1.0;
        });
        if (!occupied) empty_tiles.push_back(i);
    }
    if (empty_tiles.empty()) return Result::failure(validation("No empty standard UDIM tile can hold repaired charts"));

    std::vector<geometry::FaceId> faces(affected.begin(), affected.end());
    const auto output_name = "Repaired UV " + suffix;
    auto output_uvs = uv->values;
    std::vector<std::uint32_t> tiles;
    if (move_island) {
        if (!island_bounds) return Result::failure(validation("UV island has no source coordinates"));
        const double pad = static_cast<double>(settings.padding_texels) / settings.resolution;
        const auto size = island_bounds->maximum - island_bounds->minimum;
        if (!size.finite() || size.x > 1.0 - 2.0 * pad || size.y > 1.0 - 2.0 * pad)
            return Result::failure(validation("UV island cannot fit in one tile at its authored scale and requested padding"));
        const auto tile = empty_tiles.front();
        const core::Vec2d origin{static_cast<double>(tile % 10U) + pad, static_cast<double>(tile / 10U) + pad};
        for (std::size_t i = 0U; i < corners.size(); ++i) {
            if (affected.contains(corners[i].face))
                output_uvs[i] = (std::get<core::Vec2d>(uv->values[i]) - island_bounds->minimum) + origin;
        }
        tiles.push_back(1001U + tile);
    } else {
        auto subset = source.copy_face_topology(faces);
        if (!subset) return Result::failure(subset.error());
        auto binding = bind_bake_source(mesh_identity(settings.project_namespace, settings.mesh_asset), subset.value());
        if (!binding) return Result::failure(binding.error());
        const UniqueLightmapUvRecipe recipe{
            .project_namespace = settings.project_namespace,
            .mesh_asset = settings.mesh_asset,
            .source = std::move(binding).value(),
            .output_uv_set = settings.output_uv_set,
            .output_name = output_name,
            .output_layer_id = output_layer,
            .resolution = settings.resolution,
            .padding_texels = settings.padding_texels,
            .maximum_udim_tiles = static_cast<std::uint32_t>(empty_tiles.size())};
        const auto charts = compile_planar_face_charts(recipe, subset.value(), true);
        if (!charts) return Result::failure(charts.error().with_context("UV repair charts"));
        for (const auto& corner : charts.value().corners) {
            const auto slot = std::lower_bound(corners.begin(), corners.end(), corner.corner,
                [](const auto& record, auto key) { return record.id < key; });
            const auto chart_tile = corner.udim_tile - 1001U;
            if (slot == corners.end() || slot->id != corner.corner || slot->face != corner.face ||
                chart_tile >= empty_tiles.size())
                return Result::failure(validation("Repaired chart lost its source corner or tile"));
            const auto tile = empty_tiles[chart_tile];
            output_uvs[static_cast<std::size_t>(slot - corners.begin())] = corner.uv + core::Vec2d{
                static_cast<double>(tile % 10U) - static_cast<double>(chart_tile % 10U),
                static_cast<double>(tile / 10U) - static_cast<double>(chart_tile / 10U)};
        }
        for (const auto& tile : charts.value().tiles)
            tiles.push_back(1001U + empty_tiles[tile.udim_tile - 1001U]);
    }
    FaceUvCoverage coverage;
    for (std::size_t i = 0U; i < triangles.triangle_faces.size(); ++i) {
        const auto face = triangles.triangle_faces[i];
        if (!affected.contains(face)) continue;
        const auto coordinates = triangle_uv(output_uvs, i);
        if (move_island) {
            const double area = area_twice(coordinates);
            const double original = area_twice(triangle_uv(uv->values, i));
            constexpr auto epsilon = attributes::kDegenerateUvTwiceArea;
            if (!std::isfinite(area) || !std::isfinite(original) || std::abs(area - original) > epsilon ||
                (std::abs(area) <= epsilon) != (std::abs(original) <= epsilon))
                return Result::failure(validation("UV island translation would change the triangle layout"));
            continue;
        }
        if (const auto accepted = coverage.admit(face, coordinates); !accepted)
            return Result::failure(accepted.error());
    }

    auto attribute_set = source.attributes();
    if (auto added = attribute_set.add_layer({{output_layer, Domain::corner, Type::vec2}, std::move(output_uvs)}); !added)
        return Result::failure(added.error());
    if (const auto* seam = source.attributes().find(attributes::uv_seam_attribute_id(settings.source_uv_set))) {
        if (seam->descriptor.domain != Domain::edge || seam->descriptor.type != Type::boolean)
            return Result::failure(validation("UV repair source seam layer has an invalid type"));
        auto carried = *seam;
        carried.descriptor.id = output_seams;
        if (auto added = attribute_set.add_layer(std::move(carried)); !added) return Result::failure(added.error());
    }
    auto uv_sets = source.uv_sets();
    if (auto added = uv_sets.add({settings.output_uv_set, output_name, output_layer, false, false, false, 2U}); !added)
        return Result::failure(added.error());
    auto mesh = source;
    if (auto set = mesh.set_attribute_payload(std::move(attribute_set), std::move(uv_sets)); !set)
        return Result::failure(set.error());
    if (move_island) {
        const auto moved = uv_island_faces(mesh, settings.output_uv_set, pair->relocate,
            DegenerateUvRepairSettings::kMaxSourceCorners);
        if (!moved) return Result::failure(moved.error());
        if (moved.value() != faces)
            return Result::failure(validation("UV island translation would change seam connectivity"));
    }
    return Result::success({std::move(mesh), std::move(faces), std::move(tiles)});
}

core::Result<void> apply_unique_lightmap_uv(
    project::ProjectTransaction& transaction,
    std::uint64_t mesh_asset,
    const UniqueLightmapUvArtifact& artifact) {
    const project::ProjectDocument& staged = transaction.staged_document();
    if (staged.source_namespace() != artifact.recipe.project_namespace ||
        mesh_asset != artifact.recipe.mesh_asset) {
        return core::Result<void>::failure(stale(
            "unique-lightmap UV artifact belongs to another project or mesh asset"));
    }
    const auto mesh = staged.meshes().find(mesh_asset);
    if (mesh == staged.meshes().end()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found, "lightmap UV transaction target mesh does not exist"));
    }
    const auto updated = with_unique_lightmap_uv(mesh->second, artifact);
    if (!updated) return core::Result<void>::failure(updated.error());
    return transaction.replace_mesh(mesh_asset, updated.value());
}

core::Result<geometry::EditableMesh> with_unique_lightmap_uv(
    const geometry::EditableMesh& source,
    const UniqueLightmapUvArtifact& artifact) {
    if (auto result = artifact.validate(source); !result) {
        return core::Result<geometry::EditableMesh>::failure(result.error());
    }
    if (source.uv_sets().find(artifact.recipe.output_uv_set) != nullptr ||
        source.attributes().find(artifact.recipe.output_layer_id) != nullptr) {
        return core::Result<geometry::EditableMesh>::failure(validation(
            "lightmap UV target set or corner layer already exists"));
    }
    const auto topology = source.topology();
    if (!topology) return core::Result<geometry::EditableMesh>::failure(topology.error());
    std::map<geometry::CornerId, core::Vec2d> coordinates;
    for (const LightmapUvCorner& corner : artifact.corners) {
        coordinates.emplace(corner.corner, corner.uv);
    }
    std::vector<attributes::AttributeValue> values;
    values.reserve(topology.value().corners.size());
    for (const geometry::CornerRecord& corner : topology.value().corners) {
        const auto coordinate = coordinates.find(corner.id);
        if (coordinate == coordinates.end()) {
            return core::Result<geometry::EditableMesh>::failure(validation(
                "lightmap UV artifact omits a staged mesh corner"));
        }
        values.emplace_back(coordinate->second);
    }

    attributes::AttributeSet attribute_set({
        {attributes::AttributeDomain::vertex, source.vertex_count()},
        {attributes::AttributeDomain::edge, topology.value().edges.size()},
        {attributes::AttributeDomain::face, source.face_count()},
        {attributes::AttributeDomain::corner, topology.value().corners.size()},
    });
    for (const auto& [ignored, layer] : source.attributes().layers()) {
        static_cast<void>(ignored);
        if (auto result = attribute_set.add_layer(layer); !result) {
            return core::Result<geometry::EditableMesh>::failure(result.error());
        }
    }
    if (auto result = attribute_set.add_layer(attributes::AttributeLayer{
            {artifact.recipe.output_layer_id, attributes::AttributeDomain::corner,
                attributes::AttributeType::vec2},
            std::move(values)}); !result) {
        return core::Result<geometry::EditableMesh>::failure(result.error());
    }
    attributes::UvSetTable uv_sets = source.uv_sets();
    if (auto result = uv_sets.add(attributes::UvSetDescriptor{
            artifact.recipe.output_uv_set,
            artifact.recipe.output_name,
            artifact.recipe.output_layer_id,
            false,
            false,
            true,
             2U}); !result) {
        return core::Result<geometry::EditableMesh>::failure(result.error());
    }
    geometry::EditableMesh updated = source;
    if (auto result = updated.set_attribute_payload(std::move(attribute_set), std::move(uv_sets));
        !result) {
        return core::Result<geometry::EditableMesh>::failure(result.error());
    }
    if (auto result = updated.validate(); !result) {
        return core::Result<geometry::EditableMesh>::failure(result.error());
    }
    return core::Result<geometry::EditableMesh>::success(std::move(updated));
}

std::string lightmap_uv_transaction_operation(const UniqueLightmapUvArtifact& artifact) {
    if (artifact.settings_digest.is_zero() || artifact.output_digest.is_zero()) return {};
    return "uvl1." + base64url(artifact.settings_digest) + "." +
        base64url(artifact.output_digest);
}

} // namespace carto::production
