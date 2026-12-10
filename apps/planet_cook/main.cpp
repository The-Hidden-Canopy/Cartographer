// cartographer_planet_cook: boundary shapefiles to a tiled planet package.
//
//   cartographer_planet_cook --out PACKAGE_DIR
//       --set admin0_50m=PATH/ne_50m_admin_0_countries.shp:0:2
//       --set admin0_10m=PATH/ne_10m_admin_0_countries.shp:3:5
//       --set admin1_10m=PATH/ne_10m_admin_1_states_provinces.shp:4:6:1
//
// Each --set is NAME=SHP:MIN_Z:MAX_Z[:ADMIN_LEVEL]. The .dbf beside the .shp is
// read for attributes and a <stem>.VERSION.txt, when present, is recorded.
// Admin level 1 features are coded "<ADM0_A3>/<ISO_3166_2 or ADM1_CODE>".

#include <carto/geo_interchange/planet_cook.hpp>

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

int usage() {
    std::cerr << "usage: cartographer_planet_cook --out DIR --set NAME=SHP:MIN_Z:MAX_Z[:ADMIN_LEVEL] ... "
                 "[--cell-depth N]\n";
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    using namespace carto::geo_interchange;
    std::filesystem::path out;
    std::vector<PlanetSource> sources;
    PlanetCookOptions options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--out" && i + 1 < argc) {
            out = argv[++i];
        } else if (arg == "--cell-depth" && i + 1 < argc) {
            options.cell_depth = std::atoi(argv[++i]);
        } else if (arg == "--set" && i + 1 < argc) {
            const std::string spec = argv[++i];
            const auto eq = spec.find('=');
            if (eq == std::string::npos) return usage();
            PlanetSource src;
            src.set = spec.substr(0, eq);
            std::vector<std::string> parts;
            std::string rest = spec.substr(eq + 1);
            // The path may contain a drive colon (C:/...): split from the right.
            for (int k = 0; k < 4; ++k) {
                const auto colon = rest.rfind(':');
                if (colon == std::string::npos || colon < 2) break;
                const std::string tail = rest.substr(colon + 1);
                if (tail.empty() || tail.find_first_not_of("0123456789") != std::string::npos) break;
                parts.insert(parts.begin(), tail);
                rest = rest.substr(0, colon);
            }
            if (parts.size() < 2) return usage();
            src.shp = rest;
            src.dbf = std::filesystem::path(rest).replace_extension(".dbf");
            const auto version = src.shp.parent_path() / (src.shp.stem().string() + ".VERSION.txt");
            if (std::filesystem::exists(version)) src.version_file = version;
            src.min_z = std::atoi(parts[0].c_str());
            src.max_z = std::atoi(parts[1].c_str());
            src.admin_level = parts.size() > 2 ? std::atoi(parts[2].c_str()) : 0;
            if (src.admin_level > 0) {
                src.code_fields = {"ISO_3166_2", "ADM1_CODE"};
                src.parent_fields = {"ADM0_A3"};
                src.name_fields = {"NAME", "NAME_EN"};
            }
            sources.push_back(std::move(src));
        } else {
            return usage();
        }
    }
    if (out.empty() || sources.empty()) return usage();
    const auto report = cook_planet(sources, out, options);
    if (!report) {
        std::cerr << "refused: " << report.error() << '\n';
        return 1;
    }
    std::cout << "{\n  \"manifest\": \"" << report->manifest.generic_string() << "\",\n"
              << "  \"package_digest\": \"" << report->package_digest << "\",\n"
              << "  \"features\": " << report->features << ",\n  \"tiles\": " << report->tiles << ",\n"
              << "  \"triangles\": " << report->triangles << ",\n  \"line_vertices\": " << report->line_vertices
              << ",\n  \"bytes\": " << report->bytes << ",\n  \"warnings\": " << report->warnings.size() << "\n}\n";
    for (const auto& warning : report->warnings) std::cerr << "warning: " << warning << '\n';
    return 0;
}
