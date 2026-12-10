#pragma once

// Planet package cook: boundary polygons to lazily loadable globe tiles.
//
// Boundaries (for example Natural Earth admin-0 and admin-1) are clipped down
// an equirectangular quadtree and triangulated inside small cells, so every
// triangle is small enough to follow the curvature of the globe when a
// renderer lifts it onto the ellipsoid. Coordinates stay geographic
// (longitude, latitude in degrees, offset from the tile origin): the package
// is projection-neutral, so a globe, an orbital view and flat map projections
// all draw from the same tiles.
//
// Package layout (format "cartographer.planet_package", version 1):
//
//   manifest.json                 sources with SHA-256, feature table, tile index
//   tiles/<set>/<z>/<x>_<y>.cpt   one binary tile, also SHA-256-bound in the manifest
//
// Tile binary ("CPT1", little-endian):
//   char[4] magic; u32 version (1); u32 vertex_count; u32 index_count; u32 line_vertex_count;
//   f64 lon0, lat0, lon1, lat1;                      // tile bounds, degrees
//   vertex_count      x { f32 dlon, f32 dlat, u32 feature }
//   index_count       x u32                           // counter-clockwise triangles
//   line_vertex_count x { f32 dlon, f32 dlat, u32 feature }  // border segments, in pairs
//
// Level z has 2^(z+1) x 2^z tiles of 180/2^z degrees. Within a tile, polygons
// are triangulated per cell of 180/2^(z+cell_depth) degrees.

#include <carto/geo_interchange/shapefile.hpp>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace carto::geo_interchange {

struct PlanetSource {
    std::string set;                       // e.g. "admin0_50m"
    std::filesystem::path shp;
    std::filesystem::path dbf;
    std::filesystem::path version_file;    // optional, recorded verbatim
    int admin_level{0};                    // 0 countries, 1 first-order subdivisions
    int min_z{0};
    int max_z{2};
    // The first field present and not "-99" gives the feature code. For admin
    // level 1 the code is "<parent>/<code>" so it joins to its country.
    std::vector<std::string> code_fields{"ISO_A3_EH", "ISO_A3", "ADM0_A3"};
    std::vector<std::string> name_fields{"NAME", "ADMIN"};
    std::vector<std::string> parent_fields{};
    std::string licence{"Public domain (Natural Earth)"};
};

struct PlanetCookOptions {
    int cell_depth{4};            // cells per tile edge = 2^cell_depth
    double simplify_divisor{1024.0}; // vertex spacing tolerance = tile size / divisor
};

struct PlanetCookReport {
    std::filesystem::path manifest;
    std::string package_digest;
    std::size_t features{0};
    std::size_t tiles{0};
    std::size_t triangles{0};
    std::size_t line_vertices{0};
    std::size_t bytes{0};
    std::vector<std::string> warnings;
};

// Writes the package into `output`, which must be absent or empty.
[[nodiscard]] std::expected<PlanetCookReport, std::string> cook_planet(const std::vector<PlanetSource>& sources,
                                                                       const std::filesystem::path& output,
                                                                       const PlanetCookOptions& options = {});

// Exposed for tests: triangulate one polygon with holes in the lon/lat plane.
// Returns indices into the concatenation outer + holes (in order).
[[nodiscard]] std::vector<std::uint32_t> triangulate(const std::vector<LonLat>& outer,
                                                     const std::vector<std::vector<LonLat>>& holes);

// Exposed for tests: Sutherland-Hodgman clip of a ring to an axis-aligned rectangle.
[[nodiscard]] std::vector<LonLat> clip_ring(const std::vector<LonLat>& ring, double lon0, double lat0, double lon1,
                                            double lat1);

} // namespace carto::geo_interchange
