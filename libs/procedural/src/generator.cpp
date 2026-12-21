#include <carto/procedural/generator.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace carto::procedural {
namespace {

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic failed(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

bool is_whole(double value) noexcept {
    return std::isfinite(value) && std::floor(value) == value &&
           std::fabs(value) <= 9007199254740992.0;
}

} // namespace

bool is_recipe_token(std::string_view value) noexcept {
    if (value.empty() || value.size() > 64U) return false;
    return std::all_of(value.begin(), value.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
               c == '.' || c == '-';
    });
}

core::Result<void> ParameterDeclaration::validate() const {
    if (!is_recipe_token(name)) {
        return core::Result<void>::failure(invalid("parameter name must be a recipe token"));
    }
    switch (kind) {
    case ParameterKind::real:
    case ParameterKind::integer: {
        if (!std::isfinite(minimum) || !std::isfinite(maximum) ||
            !std::isfinite(default_number) || minimum > maximum ||
            default_number < minimum || default_number > maximum) {
            return core::Result<void>::failure(
                invalid("parameter range and default must be finite and ordered")
                    .with_context(name));
        }
        if (kind == ParameterKind::integer &&
            (!is_whole(minimum) || !is_whole(maximum) || !is_whole(default_number))) {
            return core::Result<void>::failure(
                invalid("integer parameter bounds and default must be whole")
                    .with_context(name));
        }
        if (!choices.empty() || !default_choice.empty()) {
            return core::Result<void>::failure(
                invalid("numeric parameter must not declare choices").with_context(name));
        }
        break;
    }
    case ParameterKind::choice: {
        if (choices.empty() || choices.size() > kMaxChoices) {
            return core::Result<void>::failure(
                invalid("choice parameter needs 1 to 64 choices").with_context(name));
        }
        std::set<std::string_view> seen;
        for (const auto& choice : choices) {
            if (!is_recipe_token(choice) || !seen.insert(choice).second) {
                return core::Result<void>::failure(
                    invalid("choices must be unique recipe tokens").with_context(name));
            }
        }
        if (!seen.contains(default_choice)) {
            return core::Result<void>::failure(
                invalid("choice default must be one of the choices").with_context(name));
        }
        break;
    }
    default:
        return core::Result<void>::failure(invalid("unknown parameter kind").with_context(name));
    }
    return core::Result<void>::success();
}

core::Result<void> GeneratorDescriptor::validate() const {
    if (!is_recipe_token(id)) {
        return core::Result<void>::failure(invalid("generator id must be a recipe token"));
    }
    if (version == 0U) {
        return core::Result<void>::failure(invalid("generator version must be positive"));
    }
    if (!is_recipe_token(family)) {
        return core::Result<void>::failure(invalid("generator family must be a recipe token"));
    }
    if (parameters.size() > kMaxParameters) {
        return core::Result<void>::failure(invalid("generator declares too many parameters"));
    }
    std::set<std::string_view> names;
    for (const auto& parameter : parameters) {
        if (auto result = parameter.validate(); !result) {
            return core::Result<void>::failure(result.error().with_context(id));
        }
        if (!names.insert(parameter.name).second) {
            return core::Result<void>::failure(
                invalid("generator declares a parameter twice").with_context(parameter.name));
        }
    }
    return core::Result<void>::success();
}

const ParameterDeclaration* GeneratorDescriptor::find(std::string_view name) const noexcept {
    for (const auto& parameter : parameters) {
        if (parameter.name == name) return &parameter;
    }
    return nullptr;
}

double ResolvedParameters::number(std::string_view name, double fallback) const {
    const auto found = numbers.find(name);
    return found == numbers.end() ? fallback : found->second;
}

std::string_view ResolvedParameters::choice(std::string_view name) const {
    const auto found = choices.find(name);
    return found == choices.end() ? std::string_view{} : std::string_view{found->second};
}

core::Result<MeshMeasurement> measure_mesh(
    const GeneratedMesh& mesh,
    const GenerationLimits& limits) {
    const auto& positions = mesh.positions;
    const auto& triangles = mesh.triangles;
    if (positions.empty() || triangles.empty()) {
        return core::Result<MeshMeasurement>::failure(failed("generated mesh is empty"));
    }
    if (positions.size() > limits.max_vertices || triangles.size() > limits.max_triangles ||
        positions.size() > std::numeric_limits<std::uint32_t>::max()) {
        return core::Result<MeshMeasurement>::failure(
            failed("generated mesh exceeds the vertex or triangle limit"));
    }
    if (!mesh.colors.empty() && mesh.colors.size() != positions.size()) {
        return core::Result<MeshMeasurement>::failure(
            failed("generated colours must match the vertex count"));
    }

    MeshMeasurement measurement;
    measurement.vertices = positions.size();
    measurement.triangles = triangles.size();
    measurement.minimum = positions.front();
    measurement.maximum = positions.front();
    for (std::size_t index = 0U; index < positions.size(); ++index) {
        const auto& p = positions[index];
        if (!p.finite() || std::fabs(p.x) > limits.max_coordinate ||
            std::fabs(p.y) > limits.max_coordinate || std::fabs(p.z) > limits.max_coordinate) {
            return core::Result<MeshMeasurement>::failure(
                failed("generated vertex is not finite or is out of bounds")
                    .with_context("vertex " + std::to_string(index)));
        }
        measurement.minimum = {std::min(measurement.minimum.x, p.x),
                               std::min(measurement.minimum.y, p.y),
                               std::min(measurement.minimum.z, p.z)};
        measurement.maximum = {std::max(measurement.maximum.x, p.x),
                               std::max(measurement.maximum.y, p.y),
                               std::max(measurement.maximum.z, p.z)};
    }
    for (std::size_t index = 0U; index < mesh.colors.size(); ++index) {
        const auto& c = mesh.colors[index];
        if (!c.finite() || c.x < 0.0 || c.x > 1.0 || c.y < 0.0 || c.y > 1.0 ||
            c.z < 0.0 || c.z > 1.0) {
            return core::Result<MeshMeasurement>::failure(
                failed("generated colour is outside [0, 1]")
                    .with_context("vertex " + std::to_string(index)));
        }
    }

    // Directed edge use per undirected edge: (forward uses, backward uses).
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::pair<std::uint32_t, std::uint32_t>> edges;
    measurement.smallest_triangle_area = std::numeric_limits<double>::infinity();
    const auto vertex_count = static_cast<std::uint32_t>(positions.size());
    for (std::size_t index = 0U; index < triangles.size(); ++index) {
        const auto& t = triangles[index];
        if (t[0] >= vertex_count || t[1] >= vertex_count || t[2] >= vertex_count ||
            t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) {
            return core::Result<MeshMeasurement>::failure(
                failed("generated triangle has an index out of range or a repeated corner")
                    .with_context("triangle " + std::to_string(index)));
        }
        const auto& a = positions[t[0]];
        const auto& b = positions[t[1]];
        const auto& c = positions[t[2]];
        const auto n = core::cross(b - a, c - a);
        const double area = 0.5 * n.length();
        if (!(area > 0.0)) {
            return core::Result<MeshMeasurement>::failure(
                failed("generated triangle has zero area")
                    .with_context("triangle " + std::to_string(index)));
        }
        measurement.surface_area += area;
        measurement.smallest_triangle_area = std::min(measurement.smallest_triangle_area, area);
        measurement.enclosed_volume += core::dot(a, core::cross(b, c)) / 6.0;
        for (int corner = 0; corner < 3; ++corner) {
            const auto from = t[corner];
            const auto to = t[(corner + 1) % 3];
            if (from < to) {
                ++edges[{from, to}].first;
            } else {
                ++edges[{to, from}].second;
            }
        }
    }
    for (const auto& [edge, uses] : edges) {
        const auto total = uses.first + uses.second;
        if (total == 1U) {
            ++measurement.boundary_edges;
        } else if (total > 2U) {
            ++measurement.non_manifold_edges;
        } else if (uses.first != 1U) {
            ++measurement.inconsistent_edges;
        }
    }
    measurement.closed = measurement.boundary_edges == 0U &&
                         measurement.non_manifold_edges == 0U &&
                         measurement.inconsistent_edges == 0U;
    if (!measurement.closed) measurement.enclosed_volume = 0.0;
    return core::Result<MeshMeasurement>::success(measurement);
}

} // namespace carto::procedural
