#include <carto/geo_interchange/planet_cook.hpp>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

using namespace carto::geo_interchange;

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

double triangulated_area(const std::vector<LonLat>& points, const std::vector<std::uint32_t>& indices) {
    double area = 0.0;
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const LonLat& a = points[indices[i]];
        const LonLat& b = points[indices[i + 1]];
        const LonLat& c = points[indices[i + 2]];
        const double cr = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
        require(cr > 0.0, "every triangle is counter-clockwise and non-degenerate");
        area += cr * 0.5;
    }
    return area;
}

void concave_polygon_area_is_preserved() {
    // An L shape: area 3.
    const std::vector<LonLat> outer{{0, 0}, {2, 0}, {2, 1}, {1, 1}, {1, 2}, {0, 2}};
    const auto idx = triangulate(outer, {});
    require(idx.size() == 12, "an L of six vertices makes four triangles");
    require(std::abs(triangulated_area(outer, idx) - 3.0) < 1e-12, "L area preserved");
}

void a_hole_is_cut_out() {
    const std::vector<LonLat> outer{{0, 0}, {4, 0}, {4, 4}, {0, 4}};
    const std::vector<LonLat> hole{{1, 1}, {1, 3}, {3, 3}, {3, 1}}; // clockwise
    std::vector<LonLat> all = outer;
    all.insert(all.end(), hole.begin(), hole.end());
    const auto idx = triangulate(outer, {hole});
    require(std::abs(triangulated_area(all, idx) - 12.0) < 1e-9, "16 minus the 4 of the hole");
}

void clipping_keeps_the_part_inside() {
    const std::vector<LonLat> square{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    const auto clipped = clip_ring(square, 0, 0, 5, 5);
    require(std::abs(signed_area(clipped) - 1.0) < 1e-12, "a quarter of the square remains");
    require(clip_ring(square, 3, 3, 5, 5).empty(), "nothing remains outside");
}

} // namespace

int main() {
    concave_polygon_area_is_preserved();
    a_hole_is_cut_out();
    clipping_keeps_the_part_inside();
    std::cout << "geo_interchange tests passed\n";
    return 0;
}
