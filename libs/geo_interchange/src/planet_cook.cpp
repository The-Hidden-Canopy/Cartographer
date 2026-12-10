#include <carto/geo_interchange/planet_cook.hpp>

#include <carto/assets/blob_store.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <tuple>

namespace carto::geo_interchange {
namespace {

constexpr double kEps = 1e-12;

double cross(const LonLat& o, const LonLat& a, const LonLat& b) noexcept {
    return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);
}

// Drop repeated and collinear points; a ring that collapses becomes empty.
std::vector<LonLat> clean(std::vector<LonLat> ring) {
    std::vector<LonLat> out;
    out.reserve(ring.size());
    for (const LonLat& p : ring)
        if (out.empty() || std::abs(p[0] - out.back()[0]) > kEps || std::abs(p[1] - out.back()[1]) > kEps)
            out.push_back(p);
    while (out.size() > 1 && std::abs(out.front()[0] - out.back()[0]) <= kEps &&
           std::abs(out.front()[1] - out.back()[1]) <= kEps)
        out.pop_back();
    bool changed = true;
    while (changed && out.size() >= 3) {
        changed = false;
        for (std::size_t i = 0; i < out.size() && out.size() >= 3; ++i) {
            const LonLat& a = out[(i + out.size() - 1) % out.size()];
            const LonLat& c = out[(i + 1) % out.size()];
            if (std::abs(cross(a, out[i], c)) <= kEps) {
                out.erase(out.begin() + static_cast<std::ptrdiff_t>(i));
                changed = true;
            }
        }
    }
    if (out.size() < 3) out.clear();
    return out;
}

// Keep a vertex only when it is at least `tolerance` from the last kept one.
std::vector<LonLat> thin(const std::vector<LonLat>& ring, double tolerance) {
    if (tolerance <= 0.0 || ring.size() <= 8) return ring;
    std::vector<LonLat> out;
    const double t2 = tolerance * tolerance;
    for (const LonLat& p : ring) {
        if (out.empty()) {
            out.push_back(p);
            continue;
        }
        const double dx = p[0] - out.back()[0];
        const double dy = p[1] - out.back()[1];
        if (dx * dx + dy * dy >= t2) out.push_back(p);
    }
    return out.size() >= 3 ? out : std::vector<LonLat>{};
}

std::array<double, 4> bbox(const std::vector<LonLat>& ring) noexcept {
    std::array<double, 4> b{1e300, 1e300, -1e300, -1e300};
    for (const LonLat& p : ring) {
        b[0] = std::min(b[0], p[0]);
        b[1] = std::min(b[1], p[1]);
        b[2] = std::max(b[2], p[0]);
        b[3] = std::max(b[3], p[1]);
    }
    return b;
}

bool point_in_triangle(const LonLat& p, const LonLat& a, const LonLat& b, const LonLat& c) noexcept {
    return cross(a, b, p) >= -kEps && cross(b, c, p) >= -kEps && cross(c, a, p) >= -kEps;
}

std::string json_escape(const std::string& value) {
    std::string out;
    for (const char ch : value) {
        const auto c = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\') {
            out += '\\';
            out += ch;
        } else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            out += buf;
        } else {
            out += ch;
        }
    }
    return out;
}

std::string field(const Feature& feature, const std::vector<std::string>& names) {
    for (const std::string& name : names) {
        auto it = feature.attributes.find(name);
        if (it != feature.attributes.end() && !it->second.empty() && it->second != "-99" && it->second != "-1")
            return it->second;
    }
    return {};
}

struct TileKey {
    int set;
    int z;
    int x;
    int y;
    auto operator<=>(const TileKey&) const = default;
};

struct Vertex {
    float dlon;
    float dlat;
    std::uint32_t feature;
};

struct TileBuilder {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<Vertex> lines;
};

struct Rect {
    double lon0, lat0, lon1, lat1;
};

Rect node_rect(int depth, int x, int y) noexcept {
    const double w = 180.0 / static_cast<double>(1 << depth);
    return {-180.0 + x * w, -90.0 + y * w, -180.0 + (x + 1) * w, -90.0 + (y + 1) * w};
}

class Cook {
public:
    Cook(const PlanetCookOptions& options) : options_(options) {}

    std::map<TileKey, TileBuilder> tiles;
    std::size_t triangles = 0;
    std::vector<std::string> warnings;

    void add_polygon(int set, int z, std::uint32_t feature, const Polygon& polygon) {
        const double tile = 180.0 / static_cast<double>(1 << z);
        const double tolerance = tile / options_.simplify_divisor;
        std::vector<LonLat> outer = clean(thin(polygon.outer.points, tolerance));
        if (outer.empty()) return;
        std::vector<std::vector<LonLat>> holes;
        for (const Ring& hole : polygon.holes) {
            auto h = clean(thin(hole.points, tolerance));
            if (!h.empty()) holes.push_back(std::move(h));
        }
        const int leaf = z + options_.cell_depth;
        for (int root = 0; root < 2; ++root) descend(set, z, leaf, 0, root, 0, feature, outer, holes);
        add_lines(set, z, feature, outer);
        for (const auto& h : holes) add_lines(set, z, feature, h);
    }

private:
    PlanetCookOptions options_;

    void descend(int set, int z, int leaf, int depth, int x, int y, std::uint32_t feature,
                 const std::vector<LonLat>& outer, const std::vector<std::vector<LonLat>>& holes) {
        const Rect r = node_rect(depth, x, y);
        const auto b = bbox(outer);
        if (b[2] < r.lon0 || b[0] > r.lon1 || b[3] < r.lat0 || b[1] > r.lat1) return;
        const bool inside = b[0] >= r.lon0 && b[2] <= r.lon1 && b[1] >= r.lat0 && b[3] <= r.lat1;
        std::vector<LonLat> clipped_outer = inside ? outer : clean(clip_ring(outer, r.lon0, r.lat0, r.lon1, r.lat1));
        if (clipped_outer.empty()) return;
        std::vector<std::vector<LonLat>> clipped_holes;
        for (const auto& hole : holes) {
            const auto hb = bbox(hole);
            if (hb[2] < r.lon0 || hb[0] > r.lon1 || hb[3] < r.lat0 || hb[1] > r.lat1) continue;
            const bool hole_inside = hb[0] >= r.lon0 && hb[2] <= r.lon1 && hb[1] >= r.lat0 && hb[3] <= r.lat1;
            auto h = hole_inside ? hole : clean(clip_ring(hole, r.lon0, r.lat0, r.lon1, r.lat1));
            if (!h.empty()) clipped_holes.push_back(std::move(h));
        }
        if (depth < leaf) {
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx)
                    descend(set, z, leaf, depth + 1, x * 2 + dx, y * 2 + dy, feature, clipped_outer, clipped_holes);
            return;
        }
        const int shift = leaf - z;
        const TileKey key{set, z, x >> shift, y >> shift};
        const Rect tile = node_rect(z, key.x, key.y);
        TileBuilder& builder = tiles[key];
        const auto indices = triangulate(clipped_outer, clipped_holes);
        const auto base = static_cast<std::uint32_t>(builder.vertices.size());
        auto push = [&](const LonLat& p) {
            builder.vertices.push_back({static_cast<float>(p[0] - tile.lon0), static_cast<float>(p[1] - tile.lat0),
                                        feature});
        };
        for (const LonLat& p : clipped_outer) push(p);
        for (const auto& h : clipped_holes)
            for (const LonLat& p : h) push(p);
        for (const std::uint32_t i : indices) builder.indices.push_back(base + i);
        triangles += indices.size() / 3;
    }

    // Border segments, clipped to each tile at level z. Edges lying on the
    // antimeridian or the south pole are cuts in the source, not borders.
    void add_lines(int set, int z, std::uint32_t feature, const std::vector<LonLat>& ring) {
        const double w = 180.0 / static_cast<double>(1 << z);
        for (std::size_t i = 0, n = ring.size(); i < n; ++i) {
            LonLat a = ring[i];
            LonLat c = ring[(i + 1) % n];
            const bool cut = (std::abs(std::abs(a[0]) - 180.0) < 1e-9 && std::abs(a[0] - c[0]) < 1e-9) ||
                             (a[1] <= -89.99 && c[1] <= -89.99);
            if (cut) continue;
            const int x0 = std::clamp(static_cast<int>(std::floor((std::min(a[0], c[0]) + 180.0) / w)), 0, (2 << z) - 1);
            const int x1 = std::clamp(static_cast<int>(std::floor((std::max(a[0], c[0]) + 180.0) / w)), 0, (2 << z) - 1);
            const int y0 = std::clamp(static_cast<int>(std::floor((std::min(a[1], c[1]) + 90.0) / w)), 0, (1 << z) - 1);
            const int y1 = std::clamp(static_cast<int>(std::floor((std::max(a[1], c[1]) + 90.0) / w)), 0, (1 << z) - 1);
            for (int ty = y0; ty <= y1; ++ty)
                for (int tx = x0; tx <= x1; ++tx) {
                    const Rect r = node_rect(z, tx, ty);
                    // Liang-Barsky
                    double t0 = 0.0, t1 = 1.0;
                    const double dx = c[0] - a[0], dy = c[1] - a[1];
                    const double p[4] = {-dx, dx, -dy, dy};
                    const double q[4] = {a[0] - r.lon0, r.lon1 - a[0], a[1] - r.lat0, r.lat1 - a[1]};
                    bool visible = true;
                    for (int k = 0; k < 4 && visible; ++k) {
                        if (std::abs(p[k]) < kEps) {
                            if (q[k] < 0) visible = false;
                        } else {
                            const double t = q[k] / p[k];
                            if (p[k] < 0) t0 = std::max(t0, t);
                            else t1 = std::min(t1, t);
                            if (t0 > t1) visible = false;
                        }
                    }
                    if (!visible || t1 - t0 < kEps) continue;
                    TileBuilder& builder = tiles[TileKey{set, z, tx, ty}];
                    for (const double t : {t0, t1})
                        builder.lines.push_back({static_cast<float>(a[0] + t * dx - r.lon0),
                                                 static_cast<float>(a[1] + t * dy - r.lat0), feature});
                }
        }
    }
};

template <typename T>
void put(std::vector<std::uint8_t>& out, const T& value) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(&value);
    out.insert(out.end(), p, p + sizeof(T));
}

std::vector<std::uint8_t> encode_tile(const TileBuilder& tile, const Rect& r) {
    std::vector<std::uint8_t> out;
    out.reserve(40 + tile.vertices.size() * 12 + tile.indices.size() * 4 + tile.lines.size() * 12);
    out.insert(out.end(), {'C', 'P', 'T', '1'});
    put(out, std::uint32_t{1});
    put(out, static_cast<std::uint32_t>(tile.vertices.size()));
    put(out, static_cast<std::uint32_t>(tile.indices.size()));
    put(out, static_cast<std::uint32_t>(tile.lines.size()));
    put(out, r.lon0);
    put(out, r.lat0);
    put(out, r.lon1);
    put(out, r.lat1);
    for (const Vertex& v : tile.vertices) {
        put(out, v.dlon);
        put(out, v.dlat);
        put(out, v.feature);
    }
    for (const std::uint32_t i : tile.indices) put(out, i);
    for (const Vertex& v : tile.lines) {
        put(out, v.dlon);
        put(out, v.dlat);
        put(out, v.feature);
    }
    return out;
}

std::expected<std::string, std::string> file_sha256(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected("cannot read " + path.string());
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return assets::sha256(bytes).hex();
}

} // namespace

std::vector<LonLat> clip_ring(const std::vector<LonLat>& ring, double lon0, double lat0, double lon1, double lat1) {
    std::vector<LonLat> current = ring;
    for (int edge = 0; edge < 4 && !current.empty(); ++edge) {
        const auto inside = [&](const LonLat& p) {
            switch (edge) {
            case 0: return p[0] >= lon0;
            case 1: return p[0] <= lon1;
            case 2: return p[1] >= lat0;
            default: return p[1] <= lat1;
            }
        };
        const auto intersect = [&](const LonLat& a, const LonLat& b) {
            const double bound = edge == 0 ? lon0 : edge == 1 ? lon1 : edge == 2 ? lat0 : lat1;
            const std::size_t axis = edge < 2 ? 0U : 1U;
            const double t = (bound - a[axis]) / (b[axis] - a[axis]);
            LonLat p{a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1])};
            p[axis] = bound;
            return p;
        };
        std::vector<LonLat> next;
        next.reserve(current.size() + 4);
        for (std::size_t i = 0, n = current.size(); i < n; ++i) {
            const LonLat& a = current[(i + n - 1) % n];
            const LonLat& b = current[i];
            const bool ain = inside(a), bin = inside(b);
            if (bin) {
                if (!ain) next.push_back(intersect(a, b));
                next.push_back(b);
            } else if (ain) {
                next.push_back(intersect(a, b));
            }
        }
        current = std::move(next);
    }
    return current;
}

std::vector<std::uint32_t> triangulate(const std::vector<LonLat>& outer,
                                       const std::vector<std::vector<LonLat>>& holes) {
    if (outer.size() < 3) return {};
    // Vertices of the merged ring refer back to the input by index.
    std::vector<LonLat> points = outer;
    std::vector<std::uint32_t> ring(outer.size());
    for (std::uint32_t i = 0; i < ring.size(); ++i) ring[i] = i;
    if (signed_area(outer) < 0.0) std::reverse(ring.begin(), ring.end());

    // Bridge each hole (rightmost first) into the outer ring.
    std::vector<std::pair<double, std::size_t>> order;
    std::vector<std::uint32_t> hole_base;
    for (std::size_t h = 0; h < holes.size(); ++h) {
        hole_base.push_back(static_cast<std::uint32_t>(points.size()));
        points.insert(points.end(), holes[h].begin(), holes[h].end());
        double max_x = -1e300;
        for (const LonLat& p : holes[h]) max_x = std::max(max_x, p[0]);
        order.push_back({max_x, h});
    }
    std::sort(order.begin(), order.end(), std::greater<>());
    for (const auto& [unused, h] : order) {
        const auto& hole = holes[h];
        std::size_t m = 0;
        for (std::size_t i = 1; i < hole.size(); ++i)
            if (hole[i][0] > hole[m][0]) m = i;
        const LonLat hm = hole[m];
        // Nearest ring edge crossed by a ray to +x; bridge to its rightmost endpoint.
        double best = 1e300;
        std::size_t bridge = 0;
        bool found = false;
        for (std::size_t i = 0, n = ring.size(); i < n; ++i) {
            const LonLat& a = points[ring[i]];
            const LonLat& b = points[ring[(i + 1) % n]];
            if ((a[1] > hm[1]) == (b[1] > hm[1])) continue;
            const double x = a[0] + (hm[1] - a[1]) * (b[0] - a[0]) / (b[1] - a[1]);
            if (x >= hm[0] && x - hm[0] < best) {
                best = x - hm[0];
                bridge = a[0] > b[0] ? i : (i + 1) % n;
                found = true;
            }
        }
        if (!found) continue; // a hole outside the ring after clipping: nothing to cut
        std::vector<std::uint32_t> hole_ring(hole.size());
        for (std::size_t i = 0; i < hole.size(); ++i)
            hole_ring[i] = hole_base[h] + static_cast<std::uint32_t>((m + i) % hole.size());
        if (signed_area(hole) > 0.0) std::reverse(hole_ring.begin() + 1, hole_ring.end());
        std::vector<std::uint32_t> merged;
        merged.reserve(ring.size() + hole_ring.size() + 2);
        merged.insert(merged.end(), ring.begin(), ring.begin() + static_cast<std::ptrdiff_t>(bridge) + 1);
        merged.insert(merged.end(), hole_ring.begin(), hole_ring.end());
        merged.push_back(hole_ring.front());
        merged.push_back(ring[bridge]);
        merged.insert(merged.end(), ring.begin() + static_cast<std::ptrdiff_t>(bridge) + 1, ring.end());
        ring = std::move(merged);
    }

    // Ear clipping. When no ear is found (a self-touching ring after
    // clipping and thinning), the most convex vertex is clipped so the
    // routine always terminates.
    std::vector<std::uint32_t> out;
    out.reserve((ring.size() - 2) * 3);
    std::vector<std::uint32_t> v = ring;
    std::size_t guard = 0;
    std::size_t i = 0;
    while (v.size() > 3 && guard < v.size() * 4) {
        const std::size_t n = v.size();
        const std::size_t ip = (i + n - 1) % n, in = (i + 1) % n;
        const LonLat& a = points[v[ip]];
        const LonLat& b = points[v[i]];
        const LonLat& c = points[v[in]];
        bool ear = cross(a, b, c) > kEps;
        if (ear) {
            for (std::size_t k = 0; k < n && ear; ++k) {
                if (k == ip || k == i || k == in) continue;
                const LonLat& p = points[v[k]];
                if ((p == a) || (p == b) || (p == c)) continue;
                if (point_in_triangle(p, a, b, c)) ear = false;
            }
        }
        if (ear) {
            out.insert(out.end(), {v[ip], v[i], v[in]});
            v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
            guard = 0;
            if (i >= v.size()) i = 0;
            continue;
        }
        ++guard;
        i = (i + 1) % n;
        if (guard >= n * 4 - 1) {
            std::size_t best = 0;
            double best_cross = -1e300;
            for (std::size_t k = 0; k < n; ++k) {
                const double cr = cross(points[v[(k + n - 1) % n]], points[v[k]], points[v[(k + 1) % n]]);
                if (cr > best_cross) {
                    best_cross = cr;
                    best = k;
                }
            }
            if (best_cross > kEps)
                out.insert(out.end(), {v[(best + n - 1) % n], v[best], v[(best + 1) % n]});
            v.erase(v.begin() + static_cast<std::ptrdiff_t>(best));
            guard = 0;
            i = 0;
        }
    }
    if (v.size() == 3 && cross(points[v[0]], points[v[1]], points[v[2]]) > kEps)
        out.insert(out.end(), {v[0], v[1], v[2]});
    return out;
}

std::expected<PlanetCookReport, std::string> cook_planet(const std::vector<PlanetSource>& sources,
                                                         const std::filesystem::path& output,
                                                         const PlanetCookOptions& options) {
    namespace fs = std::filesystem;
    if (options.cell_depth < 0 || options.cell_depth > 6) return std::unexpected("cell_depth must be 0-6");
    std::error_code ec;
    if (fs::exists(output, ec) && !fs::is_empty(output, ec))
        return std::unexpected("output directory is not empty: " + output.string());
    fs::create_directories(output / "tiles", ec);
    if (ec) return std::unexpected("cannot create " + output.string() + ": " + ec.message());

    Cook cook(options);
    struct FeatureRow {
        std::string set, code, name, parent;
        int admin_level;
    };
    std::vector<FeatureRow> features;
    std::ostringstream source_json;
    for (std::size_t s = 0; s < sources.size(); ++s) {
        const PlanetSource& src = sources[s];
        if (src.min_z < 0 || src.max_z > 10 || src.min_z > src.max_z)
            return std::unexpected("set " + src.set + ": zoom range must be within 0-10");
        auto shape = read_shapefile(src.shp, src.dbf);
        if (!shape) return std::unexpected(shape.error());
        auto shp_digest = file_sha256(src.shp);
        auto dbf_digest = file_sha256(src.dbf);
        if (!shp_digest || !dbf_digest) return std::unexpected("cannot hash source files for set " + src.set);
        std::string version;
        if (!src.version_file.empty()) {
            std::ifstream in(src.version_file);
            std::getline(in, version);
        }
        std::size_t kept = 0;
        for (const Feature& feature : shape->features) {
            std::string code = field(feature, src.code_fields);
            const std::string name = field(feature, src.name_fields);
            const std::string parent = field(feature, src.parent_fields);
            if (code.empty()) {
                cook.warnings.push_back(src.set + ": feature '" + name + "' has no code and is skipped");
                continue;
            }
            if (src.admin_level > 0 && !parent.empty()) code = parent + "/" + code;
            const auto index = static_cast<std::uint32_t>(features.size());
            features.push_back({src.set, code, name, parent, src.admin_level});
            for (int z = src.min_z; z <= src.max_z; ++z)
                for (const Polygon& polygon : feature.polygons) cook.add_polygon(static_cast<int>(s), z, index, polygon);
            ++kept;
        }
        source_json << (s ? ",\n" : "") << "    {\"set\": \"" << json_escape(src.set) << "\", \"admin_level\": "
                    << src.admin_level << ", \"min_z\": " << src.min_z << ", \"max_z\": " << src.max_z
                    << ", \"shp\": \"" << json_escape(src.shp.filename().string()) << "\", \"shp_sha256\": \""
                    << *shp_digest << "\", \"dbf\": \"" << json_escape(src.dbf.filename().string())
                    << "\", \"dbf_sha256\": \"" << *dbf_digest << "\", \"source_version\": \"" << json_escape(version)
                    << "\", \"licence\": \"" << json_escape(src.licence) << "\", \"features\": " << kept << "}";
    }

    PlanetCookReport report;
    std::ostringstream tile_json;
    std::ostringstream digest_input;
    bool first = true;
    for (const auto& [key, tile] : cook.tiles) {
        if (tile.indices.empty() && tile.lines.empty()) continue;
        const Rect r = node_rect(key.z, key.x, key.y);
        const auto bytes = encode_tile(tile, r);
        const std::string& set = sources[static_cast<std::size_t>(key.set)].set;
        const fs::path rel = fs::path("tiles") / set / std::to_string(key.z) /
                             (std::to_string(key.x) + "_" + std::to_string(key.y) + ".cpt");
        fs::create_directories((output / rel).parent_path(), ec);
        std::ofstream out(output / rel, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) return std::unexpected("cannot write " + (output / rel).string());
        const std::string sha = assets::sha256(bytes).hex();
        tile_json << (first ? "" : ",\n") << "    {\"set\": \"" << json_escape(set) << "\", \"z\": " << key.z
                  << ", \"x\": " << key.x << ", \"y\": " << key.y << ", \"file\": \"" << rel.generic_string()
                  << "\", \"sha256\": \"" << sha << "\", \"bytes\": " << bytes.size()
                  << ", \"triangles\": " << tile.indices.size() / 3 << ", \"line_vertices\": " << tile.lines.size()
                  << "}";
        digest_input << rel.generic_string() << ' ' << sha << '\n';
        first = false;
        ++report.tiles;
        report.triangles += tile.indices.size() / 3;
        report.line_vertices += tile.lines.size();
        report.bytes += bytes.size();
    }
    std::ostringstream feature_json;
    for (std::size_t i = 0; i < features.size(); ++i) {
        const FeatureRow& f = features[i];
        feature_json << (i ? ",\n" : "") << "    {\"index\": " << i << ", \"set\": \"" << json_escape(f.set)
                     << "\", \"admin_level\": " << f.admin_level << ", \"code\": \"" << json_escape(f.code)
                     << "\", \"name\": \"" << json_escape(f.name) << "\", \"parent\": \"" << json_escape(f.parent)
                     << "\"}";
        digest_input << "feature " << i << ' ' << f.code << '\n';
    }
    const std::string text = digest_input.str();
    report.package_digest =
        assets::sha256(std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size())).hex();

    std::ofstream manifest(output / "manifest.json", std::ios::binary);
    manifest << "{\n  \"format\": \"cartographer.planet_package\",\n  \"version\": 1,\n"
             << "  \"package_digest\": \"" << report.package_digest << "\",\n"
             << "  \"coordinates\": {\"crs\": \"EPSG:4326\", \"order\": \"lon,lat\", \"unit\": \"degree\", "
                "\"ellipsoid\": \"WGS84\", \"semi_major_metres\": 6378137.0, \"inverse_flattening\": 298.257223563, "
                "\"tile_vertex\": \"float32 offset from the tile's south-west corner\"},\n"
             << "  \"tiling\": {\"scheme\": \"equirectangular_quadtree\", \"root_columns\": 2, \"root_rows\": 1, "
                "\"tile_degrees_at_z0\": 180.0, \"cell_depth\": "
             << options.cell_depth << ", \"simplify_divisor\": " << options.simplify_divisor << "},\n"
             << "  \"sources\": [\n" << source_json.str() << "\n  ],\n"
             << "  \"features\": [\n" << feature_json.str() << "\n  ],\n"
             << "  \"tiles\": [\n" << tile_json.str() << "\n  ]\n}\n";
    if (!manifest) return std::unexpected("cannot write the manifest");
    report.manifest = output / "manifest.json";
    report.features = features.size();
    report.triangles = cook.triangles;
    report.warnings = std::move(cook.warnings);
    return report;
}

} // namespace carto::geo_interchange
