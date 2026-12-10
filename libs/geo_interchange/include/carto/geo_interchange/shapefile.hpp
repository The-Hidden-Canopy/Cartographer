#pragma once

// ESRI shapefile (.shp + .dbf) reader for polygon boundary interchange.
//
// Reads exactly what boundary datasets such as Natural Earth publish: polygon
// shapes (type 5) in geographic coordinates and a dBASE attribute table. It
// performs no reprojection and no repair; a ring is returned as stored. The
// reader is bounded: every length in the file is checked against the bytes
// actually present before it is used.

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace carto::geo_interchange {

// Longitude, latitude in degrees, as stored.
using LonLat = std::array<double, 2>;

struct Ring {
    std::vector<LonLat> points; // closed implicitly; a repeated closing point is removed
};

// One outer ring and the holes inside it.
struct Polygon {
    Ring outer;
    std::vector<Ring> holes;
};

struct Feature {
    std::vector<Polygon> polygons;               // empty for a null shape
    std::map<std::string, std::string> attributes; // keys upper-cased, values trimmed
};

struct ShapeFile {
    std::vector<Feature> features;
    std::array<double, 4> bounds{}; // min lon, min lat, max lon, max lat
};

[[nodiscard]] std::expected<ShapeFile, std::string> read_shapefile(const std::filesystem::path& shp,
                                                                   const std::filesystem::path& dbf);

// Signed area in the lon/lat plane: positive for counter-clockwise rings.
[[nodiscard]] double signed_area(const std::vector<LonLat>& ring) noexcept;

// Even-odd point-in-ring test in the lon/lat plane.
[[nodiscard]] bool ring_contains(const std::vector<LonLat>& ring, LonLat point) noexcept;

} // namespace carto::geo_interchange
