#include <carto/geo_interchange/shapefile.hpp>

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

namespace carto::geo_interchange {
namespace {

std::expected<std::vector<std::uint8_t>, std::string> read_all(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected("cannot open " + path.string());
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return bytes;
}

std::uint32_t be32(const std::uint8_t* p) noexcept {
    return (std::uint32_t{p[0]} << 24U) | (std::uint32_t{p[1]} << 16U) | (std::uint32_t{p[2]} << 8U) | p[3];
}
std::uint32_t le32(const std::uint8_t* p) noexcept {
    return (std::uint32_t{p[3]} << 24U) | (std::uint32_t{p[2]} << 16U) | (std::uint32_t{p[1]} << 8U) | p[0];
}
std::uint16_t le16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8U));
}
double led(const std::uint8_t* p) noexcept {
    std::uint64_t bits = 0;
    for (int i = 7; i >= 0; --i) bits = (bits << 8U) | p[i];
    return std::bit_cast<double>(bits);
}

std::string trim(std::string value) {
    const auto not_space = [](unsigned char c) { return c != ' ' && c != '\0'; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    return value;
}

std::string upper(std::string value) {
    for (char& c : value) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return value;
}

std::expected<std::vector<std::map<std::string, std::string>>, std::string> read_dbf(
    const std::filesystem::path& path) {
    auto bytes = read_all(path);
    if (!bytes) return std::unexpected(bytes.error());
    const auto& b = *bytes;
    if (b.size() < 32) return std::unexpected(path.string() + ": dBASE header truncated");
    const std::uint32_t records = le32(&b[4]);
    const std::uint16_t header_length = le16(&b[8]);
    const std::uint16_t record_length = le16(&b[10]);
    struct Field {
        std::string name;
        std::size_t offset;
        std::size_t length;
    };
    std::vector<Field> fields;
    std::size_t offset = 1; // deletion flag
    for (std::size_t at = 32; at + 32 <= b.size() && b[at] != 0x0D; at += 32) {
        std::string name(reinterpret_cast<const char*>(&b[at]), 11);
        name = upper(trim(name.substr(0, name.find('\0'))));
        const std::size_t length = b[at + 16];
        fields.push_back({name, offset, length});
        offset += length;
    }
    if (offset > record_length) return std::unexpected(path.string() + ": fields exceed the record length");
    if (static_cast<std::size_t>(header_length) + std::size_t{records} * record_length > b.size())
        return std::unexpected(path.string() + ": fewer record bytes than the header states");
    std::vector<std::map<std::string, std::string>> rows(records);
    for (std::uint32_t r = 0; r < records; ++r) {
        const std::uint8_t* rec = &b[header_length + std::size_t{r} * record_length];
        for (const Field& f : fields)
            rows[r][f.name] = trim(std::string(reinterpret_cast<const char*>(rec + f.offset), f.length));
    }
    return rows;
}

} // namespace

double signed_area(const std::vector<LonLat>& ring) noexcept {
    double area = 0.0;
    for (std::size_t i = 0, n = ring.size(); i < n; ++i) {
        const LonLat& a = ring[i];
        const LonLat& c = ring[(i + 1) % n];
        area += a[0] * c[1] - c[0] * a[1];
    }
    return area * 0.5;
}

bool ring_contains(const std::vector<LonLat>& ring, LonLat point) noexcept {
    bool inside = false;
    for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const LonLat& a = ring[i];
        const LonLat& c = ring[j];
        if ((a[1] > point[1]) != (c[1] > point[1]) &&
            point[0] < (c[0] - a[0]) * (point[1] - a[1]) / (c[1] - a[1]) + a[0])
            inside = !inside;
    }
    return inside;
}

std::expected<ShapeFile, std::string> read_shapefile(const std::filesystem::path& shp,
                                                     const std::filesystem::path& dbf) {
    auto bytes = read_all(shp);
    if (!bytes) return std::unexpected(bytes.error());
    const auto& b = *bytes;
    if (b.size() < 100 || be32(&b[0]) != 9994U) return std::unexpected(shp.string() + ": not a shapefile");
    const std::uint32_t shape_type = le32(&b[32]);
    if (shape_type != 5U && shape_type != 0U)
        return std::unexpected(shp.string() + ": only polygon shapefiles (type 5) are read; found type " +
                               std::to_string(shape_type));
    ShapeFile out;
    out.bounds = {led(&b[36]), led(&b[44]), led(&b[52]), led(&b[60])};

    auto rows = read_dbf(dbf);
    if (!rows) return std::unexpected(rows.error());

    std::size_t at = 100;
    while (at + 8 <= b.size()) {
        const std::size_t content = std::size_t{be32(&b[at + 4])} * 2U;
        const std::size_t start = at + 8;
        if (start + content > b.size()) return std::unexpected(shp.string() + ": record runs past end of file");
        Feature feature;
        if (content >= 4 && le32(&b[start]) == 5U) {
            if (content < 44) return std::unexpected(shp.string() + ": polygon record truncated");
            const std::uint32_t parts = le32(&b[start + 36]);
            const std::uint32_t points = le32(&b[start + 40]);
            const std::size_t need = 44 + std::size_t{parts} * 4 + std::size_t{points} * 16;
            if (need > content) return std::unexpected(shp.string() + ": polygon counts exceed record length");
            const std::uint8_t* part_index = &b[start + 44];
            const std::uint8_t* xy = part_index + std::size_t{parts} * 4;
            std::vector<Ring> rings;
            for (std::uint32_t p = 0; p < parts; ++p) {
                const std::uint32_t first = le32(part_index + p * 4);
                const std::uint32_t last = p + 1 < parts ? le32(part_index + (p + 1) * 4) : points;
                if (first > last || last > points) return std::unexpected(shp.string() + ": bad part index");
                Ring ring;
                for (std::uint32_t i = first; i < last; ++i)
                    ring.points.push_back({led(xy + i * 16), led(xy + i * 16 + 8)});
                if (ring.points.size() > 1 && ring.points.front() == ring.points.back()) ring.points.pop_back();
                if (ring.points.size() >= 3) rings.push_back(std::move(ring));
            }
            // Shapefile convention: outer rings are clockwise, holes counter-clockwise.
            for (Ring& ring : rings)
                if (signed_area(ring.points) < 0.0) feature.polygons.push_back({std::move(ring), {}});
            for (Ring& ring : rings) {
                if (ring.points.empty() || signed_area(ring.points) < 0.0) continue;
                auto owner = std::find_if(feature.polygons.begin(), feature.polygons.end(), [&](const Polygon& poly) {
                    return ring_contains(poly.outer.points, ring.points.front());
                });
                if (owner != feature.polygons.end()) {
                    owner->holes.push_back(std::move(ring));
                } else {
                    // A counter-clockwise ring outside every outer ring: some
                    // datasets wind outer rings the other way. Keep it as an outer.
                    feature.polygons.push_back({std::move(ring), {}});
                }
            }
            for (Polygon& poly : feature.polygons) {
                // Store outers counter-clockwise and holes clockwise (y up).
                if (signed_area(poly.outer.points) < 0.0) std::reverse(poly.outer.points.begin(), poly.outer.points.end());
                for (Ring& hole : poly.holes)
                    if (signed_area(hole.points) > 0.0) std::reverse(hole.points.begin(), hole.points.end());
            }
        }
        out.features.push_back(std::move(feature));
        at = start + content;
    }
    if (out.features.size() != rows->size())
        return std::unexpected(shp.string() + ": " + std::to_string(out.features.size()) + " shapes but " +
                               std::to_string(rows->size()) + " attribute rows");
    for (std::size_t i = 0; i < rows->size(); ++i) out.features[i].attributes = std::move((*rows)[i]);
    return out;
}

} // namespace carto::geo_interchange
