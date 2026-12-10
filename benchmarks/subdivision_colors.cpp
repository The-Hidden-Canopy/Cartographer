#include <carto/attributes/set.hpp>
#include <carto/geometry/subdivision.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

int main() {
    using namespace carto;
    try {
        constexpr std::size_t side = 32, layers = 8, runs = 7;
        std::vector<geometry::Vertex> vertices;
        std::vector<geometry::Face> faces;
        for (std::size_t y = 0; y <= side; ++y) for (std::size_t x = 0; x <= side; ++x)
            vertices.push_back({geometry::VertexId{static_cast<std::uint64_t>(1 + y * (side+1) + x)},
                {static_cast<double>(x), static_cast<double>(y), 0.0}});
        for (std::size_t y = 0; y < side; ++y) for (std::size_t x = 0; x < side; ++x) {
            const auto id = static_cast<std::uint64_t>(1 + y * (side+1) + x);
            faces.push_back({geometry::FaceId{static_cast<std::uint64_t>(1 + y * side + x)},
                {geometry::VertexId{id}, geometry::VertexId{id+1},
                 geometry::VertexId{id+side+2}, geometry::VertexId{id+side+1}}});
        }
        geometry::EditableMesh mesh;
        if (!mesh.insert_bulk(std::move(vertices), std::move(faces))) throw std::runtime_error("grid fixture failed");
        attributes::AttributeSet payload({{attributes::AttributeDomain::corner, side * side * 4}});
        for (std::size_t layer = 0; layer < layers; ++layer) {
            std::vector<attributes::AttributeValue> colors;
            colors.reserve(side * side * 4);
            for (std::size_t i = 0; i < side * side * 4; ++i)
                colors.emplace_back(core::Vec4d{static_cast<double>(i % 7) / 7.0,
                    static_cast<double>(layer) / 8.0, static_cast<double>(i % 13) / 13.0, 1.0});
            if (!payload.add_layer({{"color." + std::to_string(layer), attributes::AttributeDomain::corner,
                attributes::AttributeType::color4}, std::move(colors)})) throw std::runtime_error("color fixture failed");
        }
        if (!mesh.set_attribute_payload(std::move(payload), {})) throw std::runtime_error("attribute fixture failed");
        std::vector<double> milliseconds;
        std::uint64_t expected_digest = 0;
        for (std::size_t run = 0; run <= runs; ++run) {
            const auto start = std::chrono::steady_clock::now();
            auto result = geometry::subdivide_mesh(mesh, {});
            const auto end = std::chrono::steady_clock::now();
            if (!result || result.value().face_count() != 4 * side * side || result.value().attributes().layer_count() != layers)
                throw std::runtime_error("subdivision result invalid");
            std::uint64_t digest = 14695981039346656037ULL;
            const auto add = [&](double value) {
                auto bits = std::bit_cast<std::uint64_t>(value);
                for (unsigned i = 0; i < 8; ++i) {
                    digest = (digest ^ (bits & 0xffU)) * 1099511628211ULL;
                    bits >>= 8U;
                }
            };
            for (const auto& vertex : result.value().vertices_sorted()) {
                add(vertex.position.x); add(vertex.position.y); add(vertex.position.z);
            }
            for (const auto& [name, layer] : result.value().attributes().layers()) {
                (void)name;
                for (const auto& item : layer.values) {
                    const auto color = std::get<core::Vec4d>(item);
                    add(color.x); add(color.y); add(color.z); add(color.w);
                }
            }
            if (run && digest != expected_digest) throw std::runtime_error("subdivision result changed across runs");
            expected_digest = digest;
            if (run) milliseconds.push_back(std::chrono::duration<double, std::milli>(end-start).count());
        }
        std::sort(milliseconds.begin(), milliseconds.end());
        std::cout << "grid=" << side << "x" << side << " color_layers=" << layers
                  << " runs=" << runs << " median_ms=" << milliseconds[runs/2]
                  << " min_ms=" << milliseconds.front() << " max_ms=" << milliseconds.back()
                  << " fixture_digest_fnv64=" << expected_digest << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
