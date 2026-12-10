#include <carto/mesh_attributes/provenance.hpp>
#include <carto/attributes/transfer.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace carto::mesh_attributes {

namespace {

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

std::optional<std::size_t> find_index(const attributes::StableTopologySnapshot& snapshot,
                                      attributes::AttributeDomain domain, std::uint64_t id) {
    const auto domain_ids = snapshot.element_ids.find(domain);
    if (domain_ids == snapshot.element_ids.end()) return std::nullopt;
    const auto& ids = domain_ids->second;
    const auto found = std::lower_bound(ids.begin(), ids.end(), id);
    if (found == ids.end() || *found != id) return std::nullopt;
    return static_cast<std::size_t>(std::distance(ids.begin(), found));
}

template <typename Record, typename IdSelector>
std::vector<std::uint64_t> sorted_ids(
    const std::vector<Record>& records,
    IdSelector selector) {
    std::vector<std::uint64_t> ids;
    ids.reserve(records.size());
    for (const auto& record : records) ids.push_back(selector(record));
    std::sort(ids.begin(), ids.end());
    return ids;
}

bool supports_interpolation(attributes::AttributeType type) noexcept {
    switch (type) {
    case attributes::AttributeType::float32:
    case attributes::AttributeType::float64:
    case attributes::AttributeType::vec2:
    case attributes::AttributeType::vec3:
    case attributes::AttributeType::vec4:
    case attributes::AttributeType::color4:
        return true;
    default:
        return false;
    }
}

bool same_attribute_value(
    attributes::AttributeType type,
    const attributes::AttributeValue& left,
    const attributes::AttributeValue& right) noexcept {
    switch (type) {
    case attributes::AttributeType::boolean:
        return std::get<bool>(left) == std::get<bool>(right);
    case attributes::AttributeType::int32:
        return std::get<std::int32_t>(left) == std::get<std::int32_t>(right);
    case attributes::AttributeType::uint32:
        return std::get<std::uint32_t>(left) == std::get<std::uint32_t>(right);
    case attributes::AttributeType::float32:
        return std::get<float>(left) == std::get<float>(right);
    case attributes::AttributeType::float64:
        return std::get<double>(left) == std::get<double>(right);
    case attributes::AttributeType::vec2: {
        const auto& a = std::get<core::Vec2d>(left);
        const auto& b = std::get<core::Vec2d>(right);
        return a.x == b.x && a.y == b.y;
    }
    case attributes::AttributeType::vec3: {
        const auto& a = std::get<core::Vec3d>(left);
        const auto& b = std::get<core::Vec3d>(right);
        return a.x == b.x && a.y == b.y && a.z == b.z;
    }
    case attributes::AttributeType::vec4:
    case attributes::AttributeType::color4: {
        const auto& a = std::get<core::Vec4d>(left);
        const auto& b = std::get<core::Vec4d>(right);
        return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
    }
    case attributes::AttributeType::string_id:
    case attributes::AttributeType::object_id:
    case attributes::AttributeType::vertex_id:
        return std::get<std::uint64_t>(left) == std::get<std::uint64_t>(right);
    default:
        return false;
    }
}

core::Result<void> remap_vertex_reference_layers(
    attributes::AttributeSet& source,
    const geometry::EditableMesh& source_mesh,
    const geometry::TopologyEditReceipt& receipt) {
    std::vector<std::string> layer_ids;
    for (const auto& [id, layer] : source.layers()) {
        if (layer.descriptor.type == attributes::AttributeType::vertex_id) {
            layer_ids.push_back(id);
        }
    }
    for (const auto& id : layer_ids) {
        const auto* layer = source.find(id);
        if (layer == nullptr) {
            return core::Result<void>::failure(core::Diagnostic(
                core::ErrorCode::stale_data,
                "vertex-reference layer disappeared during transfer preparation"));
        }
        std::vector<attributes::AttributeValue> values = layer->values;
        for (auto& value : values) {
            auto& referenced_id = std::get<std::uint64_t>(value);
            if (referenced_id == 0U) continue;
            const geometry::VertexId source_id{referenced_id};
            if (source_mesh.find_vertex(source_id) == nullptr) {
                return core::Result<void>::failure(core::Diagnostic(
                    core::ErrorCode::stale_data,
                    "vertex-reference attribute points to a missing source vertex"));
            }
            const auto replacement = receipt.merged_vertices.find(source_id);
            if (replacement != receipt.merged_vertices.end()) {
                referenced_id = replacement->second.value;
            }
        }
        const attributes::AttributeLayerDescriptor descriptor = layer->descriptor;
        if (auto result = source.remove_layer(id); !result) return result;
        if (auto result = source.add_layer({descriptor, std::move(values)}); !result) {
            return result;
        }
    }
    return core::Result<void>::success();
}

core::Result<void> restrict_merge_provenance_to_source_domains(
    const attributes::AttributeSet& source,
    attributes::TopologyProvenance& provenance) {
    for (auto iterator = provenance.source_indices.begin();
         iterator != provenance.source_indices.end();) {
        if (source.domain_count(iterator->first).has_value()) {
            ++iterator;
        } else {
            iterator = provenance.source_indices.erase(iterator);
        }
    }
    for (auto iterator = provenance.source_weights.begin();
         iterator != provenance.source_weights.end();) {
        if (source.domain_count(iterator->first).has_value()) {
            ++iterator;
        } else {
            iterator = provenance.source_weights.erase(iterator);
        }
    }
    for (auto iterator = provenance.invalidated_destinations.begin();
         iterator != provenance.invalidated_destinations.end();) {
        if (source.domain_count(iterator->first).has_value()) {
            ++iterator;
        } else {
            iterator = provenance.invalidated_destinations.erase(iterator);
        }
    }
    for (const auto& [domain, count] : source.domain_counts()) {
        switch (domain) {
        case attributes::AttributeDomain::vertex:
        case attributes::AttributeDomain::edge:
        case attributes::AttributeDomain::face:
        case attributes::AttributeDomain::corner:
            if (!provenance.source_indices.contains(domain)) {
                return core::Result<void>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "mesh merge provenance is missing a topology domain"));
            }
            break;
        case attributes::AttributeDomain::object:
            if (count > 1U) {
                return core::Result<void>::failure(core::Diagnostic(
                    core::ErrorCode::unsupported,
                    "mesh merge requires a single-element object attribute domain"));
            }
            provenance.source_indices.insert_or_assign(
                domain,
                count == 1U
                    ? std::vector<std::vector<std::size_t>>{{0U}}
                    : std::vector<std::vector<std::size_t>>{});
            break;
        default:
            if (count != 0U) {
                return core::Result<void>::failure(core::Diagnostic(
                    core::ErrorCode::unsupported,
                    "mesh merge cannot transfer a non-empty non-mesh attribute domain"));
            }
            provenance.source_indices.insert_or_assign(
                domain, std::vector<std::vector<std::size_t>>{});
            break;
        }
    }

    return core::Result<void>::success();
}

core::Result<void> configure_merge_attribute_transfer(
    const attributes::AttributeSet& source,
    attributes::TopologyProvenance& provenance,
    attributes::AttributeTransferPolicy& policy) {
    if (auto scoped = restrict_merge_provenance_to_source_domains(source, provenance); !scoped) return scoped;
    const auto vertex_sources = provenance.source_indices.find(
        attributes::AttributeDomain::vertex);
    const auto edge_sources = provenance.source_indices.find(
        attributes::AttributeDomain::edge);
    const auto face_sources = provenance.source_indices.find(
        attributes::AttributeDomain::face);
    const auto corner_sources = provenance.source_indices.find(
        attributes::AttributeDomain::corner);
    for (const auto& [id, layer] : source.layers()) {
        const auto domain = layer.descriptor.domain;
        if (domain == attributes::AttributeDomain::vertex &&
            supports_interpolation(layer.descriptor.type)) {
            policy.per_layer.emplace(id, attributes::TransferMode::interpolate);
            continue;
        }
        if (domain == attributes::AttributeDomain::vertex) {
            if (vertex_sources == provenance.source_indices.end()) {
                return core::Result<void>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "discrete vertex transfer has no topology provenance"));
            }
            for (const auto& sources : vertex_sources->second) {
                if (sources.empty()) {
                    return core::Result<void>::failure(core::Diagnostic(
                        core::ErrorCode::unsupported,
                        "discrete vertex transfer cannot invent a value for a created vertex"));
                }
                const std::size_t first_index = sources.front();
                if (first_index >= layer.values.size()) {
                    return core::Result<void>::failure(core::Diagnostic(
                        core::ErrorCode::validation_failed,
                        "discrete vertex provenance exceeds the source layer"));
                }
                const auto& first_value = layer.values[first_index];
                for (const std::size_t source_index : sources) {
                    if (source_index >= layer.values.size()) {
                        return core::Result<void>::failure(core::Diagnostic(
                            core::ErrorCode::validation_failed,
                            "discrete vertex provenance exceeds the source layer"));
                    }
                    if (!same_attribute_value(
                            layer.descriptor.type, first_value, layer.values[source_index])) {
                        return core::Result<void>::failure(core::Diagnostic(
                            core::ErrorCode::unsupported,
                            "mesh merge cannot combine conflicting discrete vertex values"));
                    }
                }
            }
            // `duplicate` selects one source value. The equality check above
            // proves every merged source carries that same authored value.
            policy.per_layer.emplace(id, attributes::TransferMode::duplicate);
            continue;
        }
        if (domain == attributes::AttributeDomain::edge) {
            if (edge_sources == provenance.source_indices.end()) {
                return core::Result<void>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "edge attribute transfer has no topology provenance"));
            }
            for (const auto& sources : edge_sources->second) {
                if (sources.empty()) {
                    return core::Result<void>::failure(core::Diagnostic(
                        core::ErrorCode::unsupported,
                        "edge attribute transfer cannot invent a value for a created edge"));
                }
                const std::size_t first_index = sources.front();
                if (first_index >= layer.values.size()) {
                    return core::Result<void>::failure(core::Diagnostic(
                        core::ErrorCode::validation_failed,
                        "edge provenance exceeds the source layer"));
                }
                const auto& first_value = layer.values[first_index];
                for (const std::size_t source_index : sources) {
                    if (source_index >= layer.values.size()) {
                        return core::Result<void>::failure(core::Diagnostic(
                            core::ErrorCode::validation_failed,
                            "edge provenance exceeds the source layer"));
                    }
                    if (!same_attribute_value(
                            layer.descriptor.type, first_value, layer.values[source_index])) {
                        return core::Result<void>::failure(core::Diagnostic(
                            core::ErrorCode::unsupported,
                            "mesh merge cannot combine conflicting edge attribute values"));
                    }
                }
            }
            policy.per_layer.emplace(id, attributes::TransferMode::duplicate);
            continue;
        }
        const auto require_one_source = [&](
            const auto& mappings, const char* label) -> core::Result<void> {
            if (mappings == provenance.source_indices.end()) {
                return core::Result<void>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    std::string(label) + " attribute transfer has no topology provenance"));
            }
            for (const auto& sources : mappings->second) {
                if (sources.size() != 1U || sources.front() >= layer.values.size()) {
                    return core::Result<void>::failure(core::Diagnostic(
                        core::ErrorCode::unsupported,
                        std::string(label) +
                            " attribute transfer requires exactly one source element"));
                }
            }
            return core::Result<void>::success();
        };
        if (domain == attributes::AttributeDomain::face) {
            if (auto result = require_one_source(face_sources, "face"); !result) return result;
        } else if (domain == attributes::AttributeDomain::corner) {
            if (auto result = require_one_source(corner_sources, "corner"); !result) return result;
        } else if (domain == attributes::AttributeDomain::object) {
            const auto object_sources = provenance.source_indices.find(domain);
            if (auto result = require_one_source(object_sources, "object"); !result) return result;
        }
        policy.per_layer.emplace(id, attributes::TransferMode::preserve);
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<attributes::StableTopologySnapshot> stable_topology_snapshot(
    const geometry::EditableMesh& mesh) {
    if (auto result = mesh.validate(); !result) {
        return core::Result<attributes::StableTopologySnapshot>::failure(
            result.error().with_context("mesh topology snapshot"));
    }
    const auto topology = mesh.topology();
    if (!topology) {
        return core::Result<attributes::StableTopologySnapshot>::failure(
            topology.error().with_context("mesh topology snapshot"));
    }

    attributes::StableTopologySnapshot snapshot;
    const auto vertices = mesh.vertices_sorted();
    std::vector<std::uint64_t> vertex_ids;
    vertex_ids.reserve(vertices.size());
    for (const auto& vertex : vertices) vertex_ids.push_back(vertex.id.value);
    snapshot.element_ids.emplace(attributes::AttributeDomain::vertex, std::move(vertex_ids));

    const auto faces = mesh.faces_sorted();
    std::vector<std::uint64_t> face_ids;
    face_ids.reserve(faces.size());
    for (const auto& face : faces) face_ids.push_back(face.id.value);
    snapshot.element_ids.emplace(attributes::AttributeDomain::face, std::move(face_ids));

    snapshot.element_ids.emplace(
        attributes::AttributeDomain::edge,
        sorted_ids(topology.value().edges, [](const geometry::EdgeRecord& edge) {
            return edge.id.value;
        }));
    snapshot.element_ids.emplace(
        attributes::AttributeDomain::corner,
        sorted_ids(topology.value().corners, [](const geometry::CornerRecord& corner) {
            return corner.id.value;
        }));

    if (auto result = snapshot.validate(); !result) {
        return core::Result<attributes::StableTopologySnapshot>::failure(
            invalid("mesh topology snapshot contains invalid stable identities"));
    }
    return core::Result<attributes::StableTopologySnapshot>::success(std::move(snapshot));
}

core::Result<attributes::TopologyProvenance> derive_provenance(
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& destination) {
    const auto source_snapshot = stable_topology_snapshot(source);
    if (!source_snapshot) {
        return core::Result<attributes::TopologyProvenance>::failure(source_snapshot.error());
    }
    const auto destination_snapshot = stable_topology_snapshot(destination);
    if (!destination_snapshot) {
        return core::Result<attributes::TopologyProvenance>::failure(
            destination_snapshot.error());
    }
    return attributes::derive_provenance(source_snapshot.value(), destination_snapshot.value());
}

core::Result<attributes::TopologyProvenance> provenance_from_receipt(
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& destination,
    const geometry::TopologyEditReceipt& receipt) {
    if (auto result = receipt.validate(); !result) {
        return core::Result<attributes::TopologyProvenance>::failure(
            result.error().with_context("mesh topology receipt"));
    }
    if (source.revision() != receipt.revision_before ||
        destination.revision() != receipt.revision_after) {
        return core::Result<attributes::TopologyProvenance>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "mesh topology receipt revisions do not match source and destination"));
    }

    const auto source_snapshot = stable_topology_snapshot(source);
    if (!source_snapshot) {
        return core::Result<attributes::TopologyProvenance>::failure(source_snapshot.error());
    }
    const auto destination_snapshot = stable_topology_snapshot(destination);
    if (!destination_snapshot) {
        return core::Result<attributes::TopologyProvenance>::failure(
            destination_snapshot.error());
    }
    auto provenance = attributes::derive_provenance(
        source_snapshot.value(), destination_snapshot.value());
    if (!provenance) {
        return provenance;
    }
    const auto source_topology = source.topology();
    if (!source_topology) {
        return core::Result<attributes::TopologyProvenance>::failure(
            source_topology.error());
    }
    const auto destination_topology = destination.topology();
    if (!destination_topology) {
        return core::Result<attributes::TopologyProvenance>::failure(
            destination_topology.error());
    }

    const auto two_source_weights = [](core::Vec3d first, core::Vec3d second,
                                       core::Vec3d destination_position)
        -> std::optional<std::vector<double>> {
        const core::Vec3d direction = second - first;
        const double length_squared = core::dot(direction, direction);
        if (!std::isfinite(length_squared) || length_squared <= 0.0) return std::nullopt;
        double factor = core::dot(destination_position - first, direction) / length_squared;
        if (!std::isfinite(factor)) return std::nullopt;
        const double length = std::sqrt(length_squared);
        const double coordinate_scale = std::max({
            1.0, length, first.length(), second.length(), destination_position.length()});
        const double coordinate_tolerance = 1e-9 * coordinate_scale;
        const double factor_tolerance = coordinate_tolerance / length;
        if (factor < -factor_tolerance || factor > 1.0 + factor_tolerance) {
            return std::nullopt;
        }
        factor = std::clamp(factor, 0.0, 1.0);
        const core::Vec3d projected = first + direction * factor;
        if ((projected - destination_position).length() > coordinate_tolerance) {
            return std::nullopt;
        }
        return std::vector<double>{1.0 - factor, factor};
    };

    const auto verify_delta = [&](attributes::AttributeDomain domain,
                                  const auto& created_ids,
                                  const auto& removed_ids) -> core::Result<void> {
        const auto source_ids = source_snapshot.value().element_ids.find(domain);
        const auto destination_ids = destination_snapshot.value().element_ids.find(domain);
        if (source_ids == source_snapshot.value().element_ids.end() ||
            destination_ids == destination_snapshot.value().element_ids.end()) {
            return core::Result<void>::failure(core::Diagnostic(
                core::ErrorCode::validation_failed,
                "mesh topology receipt references an unavailable delta domain"));
        }
        const auto as_values = [](const auto& ids) {
            std::vector<std::uint64_t> values;
            values.reserve(ids.size());
            for (const auto id : ids) values.push_back(id.value);
            return values;
        };
        const auto expected_created = [&]() {
            std::vector<std::uint64_t> values;
            std::set_difference(
                destination_ids->second.begin(), destination_ids->second.end(),
                source_ids->second.begin(), source_ids->second.end(),
                std::back_inserter(values));
            return values;
        }();
        const auto expected_removed = [&]() {
            std::vector<std::uint64_t> values;
            std::set_difference(
                source_ids->second.begin(), source_ids->second.end(),
                destination_ids->second.begin(), destination_ids->second.end(),
                std::back_inserter(values));
            return values;
        }();
        if (as_values(created_ids) != expected_created ||
            as_values(removed_ids) != expected_removed) {
            return core::Result<void>::failure(core::Diagnostic(
                core::ErrorCode::validation_failed,
                "mesh topology receipt delta does not match source and destination identities"));
        }
        return core::Result<void>::success();
    };
    if (auto result = verify_delta(
            attributes::AttributeDomain::vertex,
            receipt.created_vertices, receipt.removed_vertices); !result) {
        return core::Result<attributes::TopologyProvenance>::failure(result.error());
    }
    if (auto result = verify_delta(
            attributes::AttributeDomain::edge,
            receipt.created_edges, receipt.removed_edges); !result) {
        return core::Result<attributes::TopologyProvenance>::failure(result.error());
    }
    if (auto result = verify_delta(
            attributes::AttributeDomain::face,
            receipt.created_faces, receipt.removed_faces); !result) {
        return core::Result<attributes::TopologyProvenance>::failure(result.error());
    }
    if (auto result = verify_delta(
            attributes::AttributeDomain::corner,
            receipt.created_corners, receipt.removed_corners); !result) {
        return core::Result<attributes::TopologyProvenance>::failure(result.error());
    }

    const auto apply_origins = [&](
        attributes::AttributeDomain domain,
        const auto& origins) -> core::Result<void> {
        if (origins.empty()) return core::Result<void>::success();
        const auto source_ids = source_snapshot.value().element_ids.find(domain);
        const auto destination_ids = destination_snapshot.value().element_ids.find(domain);
        if (source_ids == source_snapshot.value().element_ids.end() ||
            destination_ids == destination_snapshot.value().element_ids.end()) {
            return core::Result<void>::failure(core::Diagnostic(
                core::ErrorCode::validation_failed,
                "mesh topology receipt references an unavailable attribute domain"));
        }
        const auto mapping = provenance.value().source_indices.find(domain);
        if (mapping == provenance.value().source_indices.end() ||
            mapping->second.size() != destination_ids->second.size()) {
            return core::Result<void>::failure(core::Diagnostic(
                core::ErrorCode::validation_failed,
                "mesh topology receipt provenance has an inconsistent destination cardinality"));
        }

        std::map<std::uint64_t, std::size_t> source_indices;
        for (std::size_t index = 0U; index < source_ids->second.size(); ++index) {
            source_indices.emplace(source_ids->second[index], index);
        }
        std::map<std::uint64_t, std::size_t> destination_indices;
        for (std::size_t index = 0U; index < destination_ids->second.size(); ++index) {
            destination_indices.emplace(destination_ids->second[index], index);
        }
        for (const auto& [destination_id, origin] : origins) {
            const auto destination_index = destination_indices.find(destination_id.value);
            if (destination_index == destination_indices.end()) {
                return core::Result<void>::failure(core::Diagnostic(
                    core::ErrorCode::stale_data,
                    "mesh topology receipt references a missing destination identity"));
            }
            std::vector<std::size_t> source_mapping;
            source_mapping.reserve(origin.source_ids.size());
            for (const std::uint64_t source_id : origin.source_ids) {
                const auto source_index = source_indices.find(source_id);
                if (source_index == source_indices.end()) {
                    return core::Result<void>::failure(core::Diagnostic(
                        core::ErrorCode::validation_failed,
                        "mesh topology receipt references a missing source identity"));
                }
                source_mapping.push_back(source_index->second);
            }
            mapping->second[destination_index->second] = std::move(source_mapping);

            if ((domain == attributes::AttributeDomain::vertex ||
                 domain == attributes::AttributeDomain::edge ||
                 domain == attributes::AttributeDomain::corner) &&
                origin.kind == geometry::OriginKind::generated_from_face) {
                provenance.value().invalidated_destinations[domain].insert(
                    destination_index->second);
            }

            if (origin.kind != geometry::OriginKind::interpolated_from ||
                origin.source_ids.size() != 2U ||
                (domain != attributes::AttributeDomain::vertex &&
                 domain != attributes::AttributeDomain::corner)) {
                continue;
            }

            std::array<core::Vec3d, 2U> source_positions{};
            core::Vec3d destination_position{};
            if (domain == attributes::AttributeDomain::vertex) {
                for (std::size_t index = 0U; index < source_positions.size(); ++index) {
                    const auto* vertex = source.find_vertex(
                        geometry::VertexId{origin.source_ids[index]});
                    if (!vertex) {
                        return core::Result<void>::failure(core::Diagnostic(
                            core::ErrorCode::stale_data,
                            "interpolated vertex receipt references a missing source position"));
                    }
                    source_positions[index] = vertex->position;
                }
                const auto* vertex = destination.find_vertex(
                    geometry::VertexId{destination_id.value});
                if (!vertex) {
                    return core::Result<void>::failure(core::Diagnostic(
                        core::ErrorCode::stale_data,
                        "interpolated vertex receipt references a missing destination position"));
                }
                destination_position = vertex->position;
            } else {
                const auto find_corner = [](const auto& corners, std::uint64_t id)
                    -> const geometry::CornerRecord* {
                    const auto found = std::find_if(corners.begin(), corners.end(),
                        [id](const geometry::CornerRecord& corner) {
                            return corner.id.value == id;
                        });
                    return found == corners.end() ? nullptr : &*found;
                };
                for (std::size_t index = 0U; index < source_positions.size(); ++index) {
                    const auto* corner = find_corner(
                        source_topology.value().corners, origin.source_ids[index]);
                    const auto* vertex = corner ? source.find_vertex(corner->vertex) : nullptr;
                    if (!vertex) {
                        return core::Result<void>::failure(core::Diagnostic(
                            core::ErrorCode::stale_data,
                            "interpolated corner receipt references a missing source position"));
                    }
                    source_positions[index] = vertex->position;
                }
                const auto* corner = find_corner(
                    destination_topology.value().corners, destination_id.value);
                const auto* vertex = corner ? destination.find_vertex(corner->vertex) : nullptr;
                if (!vertex) {
                    return core::Result<void>::failure(core::Diagnostic(
                        core::ErrorCode::stale_data,
                        "interpolated corner receipt references a missing destination position"));
                }
                destination_position = vertex->position;
            }
            auto weights = two_source_weights(
                source_positions[0U], source_positions[1U], destination_position);
            if (!weights.has_value()) {
                return core::Result<void>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "two-source interpolation receipt does not match its geometric position"));
            }
            auto& domain_weights = provenance.value().source_weights[domain];
            if (domain_weights.empty()) {
                domain_weights.resize(destination_ids->second.size());
            }
            domain_weights[destination_index->second] = std::move(*weights);
        }
        return core::Result<void>::success();
    };

    if (auto result = apply_origins(
            attributes::AttributeDomain::vertex, receipt.vertex_origins); !result) {
        return core::Result<attributes::TopologyProvenance>::failure(result.error());
    }
    if (auto result = apply_origins(
            attributes::AttributeDomain::edge, receipt.edge_origins); !result) {
        return core::Result<attributes::TopologyProvenance>::failure(result.error());
    }
    if (auto result = apply_origins(
            attributes::AttributeDomain::face, receipt.face_origins); !result) {
        return core::Result<attributes::TopologyProvenance>::failure(result.error());
    }
    if (auto result = apply_origins(
            attributes::AttributeDomain::corner, receipt.corner_origins); !result) {
        return core::Result<attributes::TopologyProvenance>::failure(result.error());
    }

    if (!receipt.merged_vertices.empty()) {
        const auto source_edge_ids = source_snapshot.value().element_ids.find(
            attributes::AttributeDomain::edge);
        const auto destination_edge_ids = destination_snapshot.value().element_ids.find(
            attributes::AttributeDomain::edge);
        auto edge_mappings = provenance.value().source_indices.find(
            attributes::AttributeDomain::edge);
        if (source_edge_ids == source_snapshot.value().element_ids.end() ||
            destination_edge_ids == destination_snapshot.value().element_ids.end() ||
            edge_mappings == provenance.value().source_indices.end() ||
            edge_mappings->second.size() != destination_edge_ids->second.size()) {
            return core::Result<attributes::TopologyProvenance>::failure(core::Diagnostic(
                core::ErrorCode::validation_failed,
                "mesh vertex merge has incomplete edge provenance"));
        }

        const auto edge_key = [](geometry::VertexId first, geometry::VertexId second) {
            if (second < first) std::swap(first, second);
            return std::pair{first.value, second.value};
        };
        std::map<std::pair<std::uint64_t, std::uint64_t>, std::size_t>
            destination_edges_by_vertices;
        for (const auto& edge : destination_topology.value().edges) {
            const auto edge_index = std::lower_bound(
                destination_edge_ids->second.begin(), destination_edge_ids->second.end(),
                edge.id.value);
            if (edge_index == destination_edge_ids->second.end() ||
                *edge_index != edge.id.value) {
                return core::Result<attributes::TopologyProvenance>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "destination edge is missing from stable topology identities"));
            }
            const std::size_t index = static_cast<std::size_t>(
                std::distance(destination_edge_ids->second.begin(), edge_index));
            if (!destination_edges_by_vertices.emplace(
                    edge_key(edge.first, edge.second), index).second) {
                return core::Result<attributes::TopologyProvenance>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "destination topology contains duplicate edge endpoints"));
            }
        }

        std::map<std::uint64_t, std::size_t> source_edge_indices;
        for (std::size_t index = 0U; index < source_edge_ids->second.size(); ++index) {
            source_edge_indices.emplace(source_edge_ids->second[index], index);
        }
        std::vector<std::vector<std::size_t>> merged_edge_sources(
            destination_edge_ids->second.size());
        for (const auto& edge : source_topology.value().edges) {
            const auto source_index = source_edge_indices.find(edge.id.value);
            if (source_index == source_edge_indices.end()) {
                return core::Result<attributes::TopologyProvenance>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "source edge is missing from stable topology identities"));
            }
            const auto map_vertex = [&receipt](geometry::VertexId vertex) {
                const auto replacement = receipt.merged_vertices.find(vertex);
                return replacement == receipt.merged_vertices.end()
                    ? vertex : replacement->second;
            };
            const geometry::VertexId first = map_vertex(edge.first);
            const geometry::VertexId second = map_vertex(edge.second);
            if (first == second) continue;
            const auto destination_edge = destination_edges_by_vertices.find(
                edge_key(first, second));
            if (destination_edge == destination_edges_by_vertices.end()) continue;
            merged_edge_sources[destination_edge->second].push_back(source_index->second);
        }
        for (auto& sources : merged_edge_sources) {
            std::sort(sources.begin(), sources.end());
            sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
        }
        edge_mappings->second = std::move(merged_edge_sources);
    }

    const auto source_vertex_ids = source_snapshot.value().element_ids.find(
        attributes::AttributeDomain::vertex);
    const auto destination_vertex_ids = destination_snapshot.value().element_ids.find(
        attributes::AttributeDomain::vertex);
    const auto vertex_mapping = provenance.value().source_indices.find(
        attributes::AttributeDomain::vertex);
    if (source_vertex_ids == source_snapshot.value().element_ids.end() ||
        destination_vertex_ids == destination_snapshot.value().element_ids.end() ||
        vertex_mapping == provenance.value().source_indices.end() ||
        vertex_mapping->second.size() != destination_vertex_ids->second.size()) {
        return core::Result<attributes::TopologyProvenance>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "mesh topology receipt has incomplete vertex merge provenance"));
    }
    for (const auto& [source_vertex, target_vertex] : receipt.merged_vertices) {
        const auto source_id = std::lower_bound(
            source_vertex_ids->second.begin(), source_vertex_ids->second.end(),
            source_vertex.value);
        const auto target_id = std::lower_bound(
            destination_vertex_ids->second.begin(), destination_vertex_ids->second.end(),
            target_vertex.value);
        if (source_id == source_vertex_ids->second.end() ||
            *source_id != source_vertex.value ||
            target_id == destination_vertex_ids->second.end() ||
            *target_id != target_vertex.value) {
            return core::Result<attributes::TopologyProvenance>::failure(core::Diagnostic(
                core::ErrorCode::stale_data,
                "mesh topology receipt merge mapping references a missing vertex"));
        }
        const std::size_t source_index = static_cast<std::size_t>(
            std::distance(source_vertex_ids->second.begin(), source_id));
        const std::size_t target_index = static_cast<std::size_t>(
            std::distance(destination_vertex_ids->second.begin(), target_id));
        auto& target_sources = vertex_mapping->second[target_index];
        target_sources.push_back(source_index);
        std::sort(target_sources.begin(), target_sources.end());
        if (std::adjacent_find(target_sources.begin(), target_sources.end()) !=
            target_sources.end()) {
            return core::Result<attributes::TopologyProvenance>::failure(core::Diagnostic(
                core::ErrorCode::validation_failed,
                "mesh topology receipt duplicates a merged vertex source"));
        }
    }
    return provenance;
}

core::Result<geometry::TopologyEditReceipt> remove_unreferenced_vertices_with_attribute_transfer(
    geometry::EditableMesh& mesh, const geometry::UnreferencedVertexRemovalPatch& patch) {
    using Result = core::Result<geometry::TopologyEditReceipt>;
    if (auto valid = patch.validate(); !valid) return Result::failure(valid.error());
    if (patch.expected_revision != mesh.revision())
        return Result::failure(core::Diagnostic(core::ErrorCode::stale_data, "vertex removal source revision is stale"));
    if (auto valid = mesh.validate(); !valid) return Result::failure(valid.error());
    geometry::EditableMesh after = mesh;
    if (!mesh.has_attribute_payload()) {
        auto removed = after.apply_unreferenced_vertex_removal_patch(patch);
        if (!removed) return Result::failure(removed.error());
        mesh = std::move(after);
        return Result::success(std::move(removed.value()));
    }
    const attributes::AttributeSet source_attributes = mesh.attributes();
    const attributes::UvSetTable source_uv_sets = mesh.uv_sets();
    const auto source_vertices = mesh.vertices_sorted();
    if (auto cleared = after.clear_attribute_payload(); !cleared) return Result::failure(cleared.error());
    const geometry::EditableMesh geometry_source = after;
    auto removed = after.remove_unreferenced_vertices(patch.vertices);
    if (!removed) return Result::failure(removed.error());
    geometry::TopologyEditReceipt receipt = std::move(removed.value());
    for (const auto& [id, layer] : source_attributes.layers()) {
        if (layer.descriptor.type != attributes::AttributeType::vertex_id) continue;
        if (layer.descriptor.domain == attributes::AttributeDomain::vertex &&
            layer.values.size() != source_vertices.size())
            return Result::failure(invalid("vertex-reference layer does not match source vertices"));
        for (std::size_t i = 0U; i < layer.values.size(); ++i) {
            if (layer.descriptor.domain == attributes::AttributeDomain::vertex &&
                std::binary_search(receipt.removed_vertices.begin(), receipt.removed_vertices.end(), source_vertices[i].id))
                continue; // This value is explicitly removed with its vertex.
            const std::uint64_t value = std::get<std::uint64_t>(layer.values[i]);
            if (value == 0U) continue;
            const geometry::VertexId referenced{value};
            const bool missing = geometry_source.find_vertex(referenced) == nullptr;
            const bool removing = std::binary_search(
                receipt.removed_vertices.begin(), receipt.removed_vertices.end(), referenced);
            if (missing || removing) {
                const std::string source = layer.descriptor.domain == attributes::AttributeDomain::vertex
                    ? "vertex " + std::to_string(source_vertices[i].id.value)
                    : "domain value index " + std::to_string(i);
                return Result::failure(core::Diagnostic(core::ErrorCode::stale_data,
                    "surviving attribute layer '" + id + "' at " + source +
                    " references " + (missing ? "missing" : "removed") +
                    " vertex " + std::to_string(value)));
            }
        }
    }
    auto provenance = provenance_from_receipt(geometry_source, after, receipt);
    if (!provenance) return Result::failure(provenance.error());
    if (auto scoped = restrict_merge_provenance_to_source_domains(source_attributes, provenance.value()); !scoped)
        return Result::failure(scoped.error());
    for (const auto& [id, layer] : source_attributes.layers()) {
        static_cast<void>(id);
        const auto mapping = provenance.value().source_indices.find(layer.descriptor.domain);
        if (mapping == provenance.value().source_indices.end())
            return Result::failure(invalid("vertex removal attribute domain has no provenance"));
        const auto invalidated = provenance.value().invalidated_destinations.find(layer.descriptor.domain);
        if (invalidated != provenance.value().invalidated_destinations.end() && !invalidated->second.empty())
            return Result::failure(invalid("vertex removal cannot invalidate surviving attribute values"));
        for (const auto& source : mapping->second)
            if (source.size() != 1U || source.front() >= layer.values.size())
                return Result::failure(invalid("vertex removal requires exact one-source attribute provenance"));
    }
    attributes::AttributeTransferPolicy policy;
    policy.default_mode = attributes::TransferMode::preserve;
    auto transferred = attributes::transfer(source_attributes, std::move(provenance.value()), policy);
    if (!transferred) return Result::failure(transferred.error());
    if (auto set = after.set_attribute_payload(std::move(transferred.value()), source_uv_sets); !set)
        return Result::failure(set.error());
    receipt.revision_before = mesh.revision();
    receipt.revision_after = after.revision();
    if (auto valid = receipt.validate(); !valid) return Result::failure(valid.error());
    mesh = std::move(after);
    return Result::success(std::move(receipt));
}

static core::Result<void> preserve_face_subset_attributes(
    const geometry::EditableMesh& source, geometry::EditableMesh& after,
    attributes::TopologyProvenance provenance) {
    using Result = core::Result<void>;
    const auto& source_attributes = source.attributes();
    if (auto scoped = restrict_merge_provenance_to_source_domains(source_attributes, provenance); !scoped)
        return Result::failure(scoped.error());
    for (const auto& [id, layer] : source_attributes.layers()) {
        const auto mapping = provenance.source_indices.find(layer.descriptor.domain);
        if (mapping == provenance.source_indices.end())
            return Result::failure(invalid("face removal attribute domain has no provenance"));
        const auto invalidated = provenance.invalidated_destinations.find(layer.descriptor.domain);
        if (invalidated != provenance.invalidated_destinations.end() && !invalidated->second.empty())
            return Result::failure(invalid("face removal cannot invalidate surviving attribute values"));
        for (const auto& sources : mapping->second) {
            if (sources.size() != 1U || sources.front() >= layer.values.size())
                return Result::failure(invalid("face removal requires exact one-source attribute provenance"));
            if (layer.descriptor.type == attributes::AttributeType::vertex_id) {
                const auto* value = std::get_if<std::uint64_t>(&layer.values[sources.front()]);
                if (value == nullptr) return Result::failure(invalid("invalid vertex-reference attribute value"));
                if (*value != 0U && after.find_vertex(geometry::VertexId{*value}) == nullptr)
                    return Result::failure(core::Diagnostic(core::ErrorCode::stale_data,
                        "surviving attribute layer '" + id + "' references removed or missing vertex " +
                        std::to_string(*value)));
            }
        }
    }
    attributes::AttributeTransferPolicy policy;
    policy.default_mode = attributes::TransferMode::preserve;
    auto transferred = attributes::transfer(source_attributes, std::move(provenance), policy);
    if (!transferred) return Result::failure(transferred.error());
    return after.set_attribute_payload(std::move(transferred.value()), source.uv_sets());
}

static core::Result<geometry::TopologyEditReceipt> delete_faces_transfer_impl(
    geometry::EditableMesh& mesh, const std::vector<geometry::FaceId>& faces,
    bool remove_orphaned_vertices) {
    using Result = core::Result<geometry::TopologyEditReceipt>;
    if (faces.empty()) return Result::failure(invalid("face deletion requires at least one face"));
    const auto remove = [&](geometry::EditableMesh& target) {
        return faces.size() == 1U ? target.delete_face(faces.front(), remove_orphaned_vertices)
                                  : target.delete_faces(faces, remove_orphaned_vertices);
    };
    if (auto valid = mesh.validate(); !valid) return Result::failure(valid.error());
    geometry::EditableMesh after = mesh;
    if (!mesh.has_attribute_payload()) {
        auto deleted = remove(after);
        if (!deleted) return Result::failure(deleted.error());
        mesh = std::move(after);
        return Result::success(std::move(deleted.value()));
    }
    if (auto cleared = after.clear_attribute_payload(); !cleared) return Result::failure(cleared.error());
    const geometry::EditableMesh geometry_source = after;
    auto deleted = remove(after);
    if (!deleted) return Result::failure(deleted.error());
    geometry::TopologyEditReceipt receipt = std::move(deleted.value());
    auto provenance = provenance_from_receipt(geometry_source, after, receipt);
    if (!provenance) return Result::failure(provenance.error());
    if (auto set = preserve_face_subset_attributes(mesh, after, std::move(provenance.value())); !set)
        return Result::failure(set.error());
    receipt.revision_before = mesh.revision();
    receipt.revision_after = after.revision();
    if (auto valid = receipt.validate(); !valid) return Result::failure(valid.error());
    mesh = std::move(after);
    return Result::success(std::move(receipt));
}

core::Result<geometry::TopologyEditReceipt> delete_face_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::FaceId face, bool remove_orphaned_vertices) {
    return delete_faces_transfer_impl(mesh, std::vector<geometry::FaceId>{face}, remove_orphaned_vertices);
}

core::Result<geometry::TopologyEditReceipt> delete_faces_with_attribute_transfer(
    geometry::EditableMesh& mesh, const std::vector<geometry::FaceId>& faces,
    bool remove_orphaned_vertices) {
    if (faces.size() < 2U)
        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("batch face deletion requires multiple faces"));
    return delete_faces_transfer_impl(mesh, faces, remove_orphaned_vertices);
}

core::Result<geometry::EditableMesh> copy_faces_with_attribute_transfer(
    const geometry::EditableMesh& source, std::span<const geometry::FaceId> faces) {
    using Result = core::Result<geometry::EditableMesh>;
    auto copy = source.copy_face_topology(faces);
    if (!copy || !source.has_attribute_payload()) return copy;
    auto provenance = derive_provenance(source, copy.value());
    if (!provenance) return Result::failure(provenance.error());
    if (auto set = preserve_face_subset_attributes(source, copy.value(), std::move(provenance.value())); !set)
        return Result::failure(set.error());
    return copy;
}

core::Result<geometry::TopologyEditReceipt> merge_vertices_with_attribute_transfer(
    geometry::EditableMesh& mesh,
    geometry::VertexId target,
    geometry::VertexId source,
    geometry::VertexMergeMode mode) {
    geometry::EditableMesh after = mesh;
    if (!mesh.has_attribute_payload()) {
        auto merged = after.merge_vertices(target, source, mode);
        if (!merged) {
            return core::Result<geometry::TopologyEditReceipt>::failure(merged.error());
        }
        mesh = std::move(after);
        return core::Result<geometry::TopologyEditReceipt>::success(
            std::move(merged.value()));
    }

    attributes::AttributeSet source_attributes = mesh.attributes();
    const attributes::UvSetTable source_uv_sets = mesh.uv_sets();
    if (auto result = after.clear_attribute_payload(); !result) {
        return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
    }
    const geometry::EditableMesh geometry_source = after;
    auto merged = after.merge_vertices(target, source, mode);
    if (!merged) {
        return core::Result<geometry::TopologyEditReceipt>::failure(merged.error());
    }
    geometry::TopologyEditReceipt receipt = std::move(merged.value());
    auto provenance = provenance_from_receipt(geometry_source, after, receipt);
    if (!provenance) {
        return core::Result<geometry::TopologyEditReceipt>::failure(provenance.error());
    }
    if (auto remapped = remap_vertex_reference_layers(
            source_attributes, geometry_source, receipt); !remapped) {
        return core::Result<geometry::TopologyEditReceipt>::failure(remapped.error());
    }

    attributes::AttributeTransferPolicy policy;
    policy.default_mode = attributes::TransferMode::preserve;
    if (auto configured = configure_merge_attribute_transfer(
            source_attributes, provenance.value(), policy); !configured) {
        return core::Result<geometry::TopologyEditReceipt>::failure(configured.error());
    }
    auto transferred = attributes::transfer(
        source_attributes, std::move(provenance.value()), policy);
    if (!transferred) {
        return core::Result<geometry::TopologyEditReceipt>::failure(transferred.error());
    }
    if (auto result = after.set_attribute_payload(
            std::move(transferred.value()), source_uv_sets); !result) {
        return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
    }
    receipt.revision_before = mesh.revision();
    receipt.revision_after = after.revision();
    if (auto result = receipt.validate(); !result) {
        return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
    }
    mesh = std::move(after);
    return core::Result<geometry::TopologyEditReceipt>::success(std::move(receipt));
}

core::Result<geometry::TopologyEditReceipt> merge_by_distance_with_attribute_transfer(
    geometry::EditableMesh& mesh,
    const std::vector<geometry::VertexId>& candidates,
    double distance) {
    geometry::EditableMesh after = mesh;
    if (!mesh.has_attribute_payload()) {
        auto merged = after.merge_by_distance(candidates, distance);
        if (!merged) {
            return core::Result<geometry::TopologyEditReceipt>::failure(merged.error());
        }
        mesh = std::move(after);
        return core::Result<geometry::TopologyEditReceipt>::success(
            std::move(merged.value()));
    }

    attributes::AttributeSet source_attributes = mesh.attributes();
    const attributes::UvSetTable source_uv_sets = mesh.uv_sets();
    if (auto result = after.clear_attribute_payload(); !result) {
        return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
    }
    const geometry::EditableMesh geometry_source = after;
    auto merged = after.merge_by_distance(candidates, distance);
    if (!merged) {
        return core::Result<geometry::TopologyEditReceipt>::failure(merged.error());
    }
    geometry::TopologyEditReceipt receipt = std::move(merged.value());
    auto provenance = provenance_from_receipt(geometry_source, after, receipt);
    if (!provenance) {
        return core::Result<geometry::TopologyEditReceipt>::failure(provenance.error());
    }
    if (auto remapped = remap_vertex_reference_layers(
            source_attributes, geometry_source, receipt); !remapped) {
        return core::Result<geometry::TopologyEditReceipt>::failure(remapped.error());
    }

    attributes::AttributeTransferPolicy policy;
    policy.default_mode = attributes::TransferMode::preserve;
    if (auto configured = configure_merge_attribute_transfer(
            source_attributes, provenance.value(), policy); !configured) {
        return core::Result<geometry::TopologyEditReceipt>::failure(configured.error());
    }
    auto transferred = attributes::transfer(
        source_attributes, std::move(provenance.value()), policy);
    if (!transferred) {
        return core::Result<geometry::TopologyEditReceipt>::failure(transferred.error());
    }
    if (auto result = after.set_attribute_payload(
            std::move(transferred.value()), source_uv_sets); !result) {
        return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
    }
    receipt.revision_before = mesh.revision();
    receipt.revision_after = after.revision();
    if (auto result = receipt.validate(); !result) {
        return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
    }
    mesh = std::move(after);
    return core::Result<geometry::TopologyEditReceipt>::success(std::move(receipt));
}

// Derive explicit weights for the three neighboring face vertices/corners
// named by the inset receipt. Never silently use equal weights or extrapolate.
static core::Result<void> apply_inset_weights(
    const geometry::EditableMesh& source, const geometry::EditableMesh& destination,
    const geometry::TopologyEditReceipt& receipt, const attributes::AttributeSet& source_attributes,
    attributes::TopologyProvenance& provenance) {
    const auto source_topology = source.topology();
    const auto destination_topology = destination.topology();
    const auto destination_ids = stable_topology_snapshot(destination);
    if (!source_topology || !destination_topology || !destination_ids) {
        return core::Result<void>::failure(invalid("inset attribute topology is unavailable"));
    }
    std::map<std::uint64_t, geometry::VertexId> source_corners, destination_corners;
    for (const auto& corner : source_topology.value().corners) source_corners.emplace(corner.id.value, corner.vertex);
    for (const auto& corner : destination_topology.value().corners) destination_corners.emplace(corner.id.value, corner.vertex);
    const auto weights_for = [](const std::array<core::Vec3d, 3U>& points, core::Vec3d point)
        -> std::optional<std::vector<double>> {
        const auto a = points[1] - points[0];
        const auto b = points[2] - points[0];
        const auto p = point - points[0];
        const double aa = core::dot(a, a), ab = core::dot(a, b), bb = core::dot(b, b);
        const double ap = core::dot(a, p), bp = core::dot(b, p);
        const double denominator = aa * bb - ab * ab;
        if (!std::isfinite(denominator) || denominator <= 1e-14 * aa * bb) return std::nullopt;
        const double v = (bb * ap - ab * bp) / denominator;
        const double w = (aa * bp - ab * ap) / denominator;
        std::array<double, 3U> weights{1.0 - v - w, v, w};
        const double scale = std::max({1.0, a.length(), b.length(), p.length()});
        const auto projected = points[0] + a * v + b * w;
        if (!projected.finite() || (projected - point).length() > 1e-9 * scale) return std::nullopt;
        double total = 0.0;
        for (auto& weight : weights) {
            if (!std::isfinite(weight) || weight < -1e-9 || weight > 1.0 + 1e-9) return std::nullopt;
            weight = std::clamp(weight, 0.0, 1.0);
            total += weight;
        }
        if (!std::isfinite(total) || total <= 0.0) return std::nullopt;
        return std::vector<double>{weights[0] / total, weights[1] / total, weights[2] / total};
    };
    const auto apply = [&](attributes::AttributeDomain domain, const auto& origins) -> core::Result<void> {
        if (!source_attributes.domain_count(domain)) return core::Result<void>::success();
        const auto ids = destination_ids.value().element_ids.find(domain);
        const auto mappings = provenance.source_indices.find(domain);
        if (ids == destination_ids.value().element_ids.end() || mappings == provenance.source_indices.end() ||
            ids->second.size() != mappings->second.size()) {
            return core::Result<void>::failure(invalid("inset attribute destination domain is unavailable"));
        }
        auto& weights = provenance.source_weights[domain];
        if (weights.empty()) weights.resize(ids->second.size());
        for (const auto& [id, origin] : origins) {
            if (origin.kind != geometry::OriginKind::interpolated_from) continue;
            if (origin.source_ids.size() != 3U) {
                return core::Result<void>::failure(invalid("inset interpolation requires three source identities"));
            }
            const auto found = std::lower_bound(ids->second.begin(), ids->second.end(), id.value);
            if (found == ids->second.end() || *found != id.value) {
                return core::Result<void>::failure(invalid("inset interpolation destination is missing"));
            }
            const std::size_t index = static_cast<std::size_t>(found - ids->second.begin());
            if (mappings->second[index].size() != 3U) {
                return core::Result<void>::failure(invalid("inset interpolation source mapping is incomplete"));
            }
            std::array<core::Vec3d, 3U> positions{};
            for (std::size_t i = 0U; i < positions.size(); ++i) {
                geometry::VertexId vertex{origin.source_ids[i]};
                if (domain == attributes::AttributeDomain::corner) {
                    const auto corner = source_corners.find(origin.source_ids[i]);
                    if (corner == source_corners.end()) return core::Result<void>::failure(invalid("inset source corner is missing"));
                    vertex = corner->second;
                }
                const auto* value = source.find_vertex(vertex);
                if (!value) return core::Result<void>::failure(invalid("inset source vertex is missing"));
                positions[i] = value->position;
            }
            geometry::VertexId vertex{id.value};
            if (domain == attributes::AttributeDomain::corner) {
                const auto corner = destination_corners.find(id.value);
                if (corner == destination_corners.end()) return core::Result<void>::failure(invalid("inset destination corner is missing"));
                vertex = corner->second;
            }
            const auto* value = destination.find_vertex(vertex);
            if (!value) return core::Result<void>::failure(invalid("inset destination vertex is missing"));
            auto result = weights_for(positions, value->position);
            if (!result) return core::Result<void>::failure(core::Diagnostic(
                core::ErrorCode::unsupported, "inset point is outside or ambiguous in its source triangle"));
            weights[index] = std::move(*result);
        }
        return core::Result<void>::success();
    };
    if (auto result = apply(attributes::AttributeDomain::vertex, receipt.vertex_origins); !result) return result;
    return apply(attributes::AttributeDomain::corner, receipt.corner_origins);
}

// Reuse the checked three-point interpolation only when every generated
// interior names the exact source triangle (including its face-local corners).
static core::Result<void> apply_knife_triangle_weights(
    const geometry::EditableMesh& source, const geometry::EditableMesh& destination,
    geometry::FaceId face, const geometry::TopologyEditReceipt& receipt,
    const attributes::AttributeSet& source_attributes, attributes::TopologyProvenance& provenance) {
    const auto* source_face = source.find_face(face);
    const auto source_topology = source.topology();
    const auto destination_ids = stable_topology_snapshot(destination);
    if (!source_face || source_face->vertices.size() != 3U || !source_topology || !destination_ids) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::unsupported, "knife barycentric transfer requires one source triangle"));
    }
    std::vector<std::uint64_t> vertices, corners;
    for (const auto vertex : source_face->vertices) vertices.push_back(vertex.value);
    for (const auto& corner : source_topology.value().corners)
        if (corner.face == face) corners.push_back(corner.id.value);
    std::sort(vertices.begin(), vertices.end());
    std::sort(corners.begin(), corners.end());
    if (corners.size() != 3U) return core::Result<void>::failure(invalid("knife source triangle corners are incomplete"));
    geometry::TopologyEditReceipt weighted;
    const auto collect = [&](const auto& origins, const auto& expected, auto& target) -> core::Result<void> {
        for (const auto& [id, origin] : origins) {
            if (origin.kind != geometry::OriginKind::generated_from_face) continue;
            if (origin.source_ids != expected)
                return core::Result<void>::failure(invalid("knife interior provenance does not match its source triangle"));
            auto interpolation = origin;
            interpolation.kind = geometry::OriginKind::interpolated_from;
            target.emplace(id, std::move(interpolation));
        }
        return core::Result<void>::success();
    };
    if (auto result = collect(receipt.vertex_origins, vertices, weighted.vertex_origins); !result) return result;
    if (auto result = collect(receipt.corner_origins, corners, weighted.corner_origins); !result) return result;
    if (auto result = apply_inset_weights(source, destination, weighted, source_attributes, provenance); !result) return result;
    const auto enable = [&](attributes::AttributeDomain domain, const auto& origins) -> core::Result<void> {
        if (!source_attributes.domain_count(domain)) return core::Result<void>::success();
        const auto ids = destination_ids.value().element_ids.find(domain);
        auto invalidated = provenance.invalidated_destinations.find(domain);
        if (ids == destination_ids.value().element_ids.end() || invalidated == provenance.invalidated_destinations.end()) {
            if (origins.empty()) return core::Result<void>::success();
            return core::Result<void>::failure(invalid("knife interior destination provenance is unavailable"));
        }
        for (const auto& [id, ignored] : origins) {
            static_cast<void>(ignored);
            const auto found = std::lower_bound(ids->second.begin(), ids->second.end(), id.value);
            if (found == ids->second.end() || *found != id.value ||
                invalidated->second.erase(static_cast<std::size_t>(found - ids->second.begin())) != 1U)
                return core::Result<void>::failure(invalid("knife interior destination is not uniquely invalidated"));
        }
        return core::Result<void>::success();
    };
    if (auto result = enable(attributes::AttributeDomain::vertex, weighted.vertex_origins); !result) return result;
    return enable(attributes::AttributeDomain::corner, weighted.corner_origins);
}

// Use the exact source compiler triangulation, never a newly guessed diagonal.
// A shared edge is usable only when its source identities and exact geometric
// position prove one common two-source interpolation. Other overlaps refuse.
static core::Result<void> apply_knife_polygon_weights(
    const geometry::EditableMesh& source, const geometry::EditableMesh& destination,
    geometry::FaceId face, const geometry::TopologyEditReceipt& receipt,
    const attributes::AttributeSet& source_attributes, attributes::TopologyProvenance& provenance) {
    const auto* source_face = source.find_face(face);
    if (!source_face || source_face->vertices.size() < 3U || source_face->vertices.size() > 64U ||
        source.vertex_count() > 65'536U || source.face_count() > 65'536U || source.edge_count() > 131'072U)
        return core::Result<void>::failure(core::Diagnostic(core::ErrorCode::unsupported,
            "knife polygon interpolation exceeds its source bounds"));
    const auto compiled = source.compile();
    const auto before = source.topology();
    const auto after = destination.topology();
    const auto source_ids = stable_topology_snapshot(source);
    const auto destination_ids = stable_topology_snapshot(destination);
    if (!compiled || !before || !after || !source_ids || !destination_ids)
        return core::Result<void>::failure(invalid("knife polygon source triangulation is unavailable"));

    std::map<geometry::VertexId, geometry::CornerId> face_corners;
    std::map<std::uint64_t, geometry::VertexId> destination_corners;
    for (const auto& corner : before.value().corners) {
        if (corner.face == face && !face_corners.emplace(corner.vertex, corner.id).second)
            return core::Result<void>::failure(invalid("knife source face has ambiguous corners"));
    }
    for (const auto& corner : after.value().corners) destination_corners.emplace(corner.id.value, corner.vertex);
    if (face_corners.size() != source_face->vertices.size())
        return core::Result<void>::failure(invalid("knife source face corners are incomplete"));

    struct Triangle {
        std::array<geometry::VertexId, 3U> vertices;
        std::array<geometry::CornerId, 3U> corners;
        std::array<core::Vec3d, 3U> positions;
    };
    std::vector<Triangle> triangles;
    const auto& mesh = compiled.value();
    if (mesh.source_revision != source.revision() || mesh.indices.size() != mesh.triangle_faces.size() * 3U)
        return core::Result<void>::failure(invalid("knife compiled source identity is invalid"));
    for (std::size_t index = 0U; index < mesh.triangle_faces.size(); ++index) {
        if (mesh.triangle_faces[index] != face) continue;
        Triangle triangle{};
        for (std::size_t corner = 0U; corner < 3U; ++corner) {
            const auto vertex_index = mesh.indices[index * 3U + corner];
            if (vertex_index >= mesh.vertex_ids.size() || vertex_index >= mesh.positions.size())
                return core::Result<void>::failure(invalid("knife compiled triangle is invalid"));
            triangle.vertices[corner] = mesh.vertex_ids[vertex_index];
            const auto found = face_corners.find(triangle.vertices[corner]);
            if (found == face_corners.end())
                return core::Result<void>::failure(invalid("knife triangle is outside its source face"));
            triangle.corners[corner] = found->second;
            triangle.positions[corner] = mesh.positions[vertex_index];
        }
        if (triangle.vertices[0U] == triangle.vertices[1U] || triangle.vertices[0U] == triangle.vertices[2U] ||
            triangle.vertices[1U] == triangle.vertices[2U])
            return core::Result<void>::failure(invalid("knife source triangle repeats a vertex"));
        const auto edge_a = triangle.positions[1U] - triangle.positions[0U];
        const auto edge_b = triangle.positions[2U] - triangle.positions[0U];
        const double aa = core::dot(edge_a, edge_a), bb = core::dot(edge_b, edge_b), ab = core::dot(edge_a, edge_b);
        const double denominator = aa * bb - ab * ab;
        if (!std::isfinite(denominator) || denominator <= 1e-14 * aa * bb)
            return core::Result<void>::failure(invalid("knife source triangulation is degenerate"));
        triangles.push_back(triangle);
    }
    if (triangles.size() != source_face->vertices.size() - 2U)
        return core::Result<void>::failure(invalid("knife source triangulation is incomplete"));

    const auto weights_for = [](const Triangle& triangle, core::Vec3d point)
            -> std::optional<std::array<double, 3U>> {
        const auto a = triangle.positions[1U] - triangle.positions[0U];
        const auto b = triangle.positions[2U] - triangle.positions[0U];
        const auto p = point - triangle.positions[0U];
        const double aa = core::dot(a, a), ab = core::dot(a, b), bb = core::dot(b, b);
        const double ap = core::dot(a, p), bp = core::dot(b, p);
        const double denominator = aa * bb - ab * ab;
        if (!std::isfinite(denominator) || denominator <= 1e-14 * aa * bb) return std::nullopt;
        const double v = (bb * ap - ab * bp) / denominator;
        const double w = (aa * bp - ab * ap) / denominator;
        const auto projected = triangle.positions[0U] + a * v + b * w;
        const double scale = std::max({1.0, a.length(), b.length(), p.length()});
        if (!projected.finite() || (projected - point).length() > 1e-9 * scale) return std::nullopt;
        std::array<double, 3U> weights{1.0 - v - w, v, w};
        double sum = 0.0;
        for (auto& value : weights) {
            if (!std::isfinite(value) || value < -1e-9 || value > 1.0 + 1e-9) return std::nullopt;
            value = std::clamp(value, 0.0, 1.0);
            sum += value;
        }
        if (!std::isfinite(sum) || sum <= 0.0) return std::nullopt;
        for (auto& value : weights) value /= sum;
        return weights;
    };

    std::vector<std::uint64_t> vertex_ids, corner_ids;
    for (const auto vertex : source_face->vertices) vertex_ids.push_back(vertex.value);
    for (const auto& [vertex, corner] : face_corners) { static_cast<void>(vertex); corner_ids.push_back(corner.value); }
    std::sort(vertex_ids.begin(), vertex_ids.end());
    std::sort(corner_ids.begin(), corner_ids.end());
    const auto apply = [&](attributes::AttributeDomain domain, const auto& origins,
                           const auto& expected) -> core::Result<void> {
        if (!source_attributes.domain_count(domain)) return core::Result<void>::success();
        const auto ids = destination_ids.value().element_ids.find(domain);
        const auto mappings = provenance.source_indices.find(domain);
        auto invalidated = provenance.invalidated_destinations.find(domain);
        if (ids == destination_ids.value().element_ids.end() || mappings == provenance.source_indices.end() ||
            ids->second.size() != mappings->second.size())
            return core::Result<void>::failure(invalid("knife destination attribute domain is unavailable"));
        auto& weights = provenance.source_weights[domain];
        if (weights.empty()) weights.resize(ids->second.size());
        if (weights.size() != ids->second.size()) return core::Result<void>::failure(invalid("knife weights have invalid size"));
        for (const auto& [id, origin] : origins) {
            if (origin.kind != geometry::OriginKind::generated_from_face) continue;
            if (origin.source_ids != expected || invalidated == provenance.invalidated_destinations.end())
                return core::Result<void>::failure(invalid("knife polygon interior provenance is incomplete"));
            const auto destination_index = find_index(destination_ids.value(), domain, id.value);
            if (!destination_index || !invalidated->second.contains(*destination_index))
                return core::Result<void>::failure(invalid("knife polygon destination is not uniquely invalidated"));
            geometry::VertexId vertex{id.value};
            if (domain == attributes::AttributeDomain::corner) {
                const auto found = destination_corners.find(id.value);
                if (found == destination_corners.end()) return core::Result<void>::failure(invalid("knife destination corner is missing"));
                vertex = found->second;
            }
            const auto* point = destination.find_vertex(vertex);
            if (!point) return core::Result<void>::failure(invalid("knife destination vertex is missing"));
            std::vector<std::pair<std::size_t, std::array<double, 3U>>> covering;
            for (std::size_t index = 0U; index < triangles.size(); ++index) {
                const auto candidate = weights_for(triangles[index], point->position);
                if (!candidate) continue;
                covering.emplace_back(index, *candidate);
                if (covering.size() > 2U)
                    return core::Result<void>::failure(invalid("knife point has ambiguous source triangles"));
            }
            if (covering.empty()) return core::Result<void>::failure(invalid("knife point is outside its source triangulation"));
            std::vector<std::size_t> source_indices;
            std::vector<double> source_weights;
            if (covering.size() == 1U) {
                const auto& triangle = triangles[covering.front().first];
                for (std::size_t j = 0U; j < 3U; ++j) {
                    const auto identity = domain == attributes::AttributeDomain::vertex
                        ? triangle.vertices[j].value : triangle.corners[j].value;
                    const auto source_index = find_index(source_ids.value(), domain, identity);
                    if (!source_index) return core::Result<void>::failure(invalid("knife triangle attribute source is missing"));
                    source_indices.push_back(*source_index);
                    source_weights.push_back(covering.front().second[j]);
                }
            } else {
                const auto& first = triangles[covering[0U].first];
                const auto& second = triangles[covering[1U].first];
                std::vector<geometry::VertexId> shared;
                for (const auto candidate : first.vertices) {
                    if (std::find(second.vertices.begin(), second.vertices.end(), candidate) != second.vertices.end())
                        shared.push_back(candidate);
                }
                std::sort(shared.begin(), shared.end());
                if (shared.size() != 2U || shared[0U] == shared[1U])
                    return core::Result<void>::failure(invalid("knife point has ambiguous source triangles"));
                const auto* start = source.find_vertex(shared[0U]);
                const auto* end = source.find_vertex(shared[1U]);
                if (!start || !end) return core::Result<void>::failure(invalid("knife shared edge source is missing"));
                const auto edge = end->position - start->position;
                const double length_squared = core::dot(edge, edge);
                if (!std::isfinite(length_squared) || length_squared <= 0.0)
                    return core::Result<void>::failure(invalid("knife shared edge is degenerate"));
                const double factor = core::dot(point->position - start->position, edge) / length_squared;
                if (!std::isfinite(factor) || factor < 0.0 || factor > 1.0)
                    return core::Result<void>::failure(invalid("knife point is outside the shared edge"));
                const auto projected = start->position + edge * factor;
                // No epsilon-based snapping: distinct attributes can amplify an
                // arbitrarily small off-edge displacement into a large error.
                if (!projected.finite() || projected.x != point->position.x ||
                    projected.y != point->position.y || projected.z != point->position.z)
                    return core::Result<void>::failure(invalid("knife point has ambiguous source triangles"));
                for (const auto source_vertex : shared) {
                    std::uint64_t identity = source_vertex.value;
                    if (domain == attributes::AttributeDomain::corner) {
                        const auto corner = face_corners.find(source_vertex);
                        if (corner == face_corners.end())
                            return core::Result<void>::failure(invalid("knife shared edge corner is missing"));
                        identity = corner->second.value;
                    }
                    const auto source_index = find_index(source_ids.value(), domain, identity);
                    if (!source_index) return core::Result<void>::failure(invalid("knife shared edge attribute source is missing"));
                    source_indices.push_back(*source_index);
                }
                source_weights = {1.0 - factor, factor};
            }
            mappings->second[*destination_index] = std::move(source_indices);
            weights[*destination_index] = std::move(source_weights);
            invalidated->second.erase(*destination_index);
        }
        return core::Result<void>::success();
    };
    if (auto result = apply(attributes::AttributeDomain::vertex, receipt.vertex_origins, vertex_ids); !result) return result;
    return apply(attributes::AttributeDomain::corner, receipt.corner_origins, corner_ids);
}

// Derive ring and spoke identities from the actual staged inset topology.
// Refuse rather than guess if any expected boundary correspondence is absent.
static core::Result<std::set<geometry::EdgeId>> map_inset_ring_edges(
    const geometry::EditableMesh& source, const geometry::EditableMesh& destination,
    geometry::FaceId face, geometry::TopologyEditReceipt& receipt) {
    const auto* source_face = source.find_face(face);
    const auto before = source.topology();
    const auto after = destination.topology();
    const auto failure = [] {
        return core::Result<std::set<geometry::EdgeId>>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed, "inset ring/spoke boundary correspondence is incomplete or ambiguous"));
    };
    if (!source_face || !before || !after) return failure();
    const auto& vertices = source_face->vertices;
    const std::size_t n = vertices.size();
    if (n < 3U || n > 64U || receipt.created_vertices.size() != n || receipt.created_edges.size() != 2U * n)
        return failure();
    const auto pair = [](geometry::VertexId a, geometry::VertexId b) {
        return a < b ? std::make_pair(a, b) : std::make_pair(b, a);
    };
    std::map<std::pair<geometry::VertexId, geometry::VertexId>, geometry::EdgeId> source_edges;
    for (const auto& edge : before.value().edges)
        if (!source_edges.emplace(pair(edge.first, edge.second), edge.id).second) return failure();
    std::map<geometry::VertexId, std::size_t> boundary_index;
    std::vector<geometry::EdgeId> boundary_edges;
    for (std::size_t i = 0U; i < n; ++i) {
        if (!boundary_index.emplace(vertices[i], i).second) return failure();
        const auto found = source_edges.find(pair(vertices[i], vertices[(i + 1U) % n]));
        if (found == source_edges.end()) return failure();
        boundary_edges.push_back(found->second);
    }
    const std::set<geometry::VertexId> created_vertices(receipt.created_vertices.begin(), receipt.created_vertices.end());
    const std::set<geometry::EdgeId> created_edges(receipt.created_edges.begin(), receipt.created_edges.end());
    if (created_vertices.size() != n || created_edges.size() != 2U * n) return failure();
    std::map<geometry::VertexId, std::size_t> inset_vertex_source;
    std::set<std::size_t> mapped_boundary;
    std::set<geometry::EdgeId> spokes;
    for (const auto& edge : after.value().edges) {
        if (!created_edges.contains(edge.id)) continue;
        const auto first = boundary_index.find(edge.first), second = boundary_index.find(edge.second);
        const bool first_boundary = first != boundary_index.end(), second_boundary = second != boundary_index.end();
        if (first_boundary == second_boundary) continue;
        const auto inset = first_boundary ? edge.second : edge.first;
        const auto index = first_boundary ? first->second : second->second;
        if (!created_vertices.contains(inset) || !inset_vertex_source.emplace(inset, index).second ||
            !mapped_boundary.insert(index).second || !spokes.insert(edge.id).second) return failure();
    }
    if (spokes.size() != n || inset_vertex_source.size() != n) return failure();
    std::size_t rings = 0U;
    for (const auto& edge : after.value().edges) {
        if (!created_edges.contains(edge.id)) continue;
        if (spokes.contains(edge.id)) {
            const auto boundary = boundary_index.find(edge.first) != boundary_index.end()
                ? boundary_index.find(edge.first) : boundary_index.find(edge.second);
            if (boundary == boundary_index.end()) return failure();
            const auto i = boundary->second;
            std::vector<std::uint64_t> origins{boundary_edges[(i + n - 1U) % n].value, boundary_edges[i].value};
            std::sort(origins.begin(), origins.end());
            if (origins[0] == origins[1]) return failure();
            receipt.edge_origins.insert_or_assign(edge.id,
                geometry::ElementOrigin{geometry::OriginKind::generated_from_edge, std::move(origins)});
        } else {
            const auto first = inset_vertex_source.find(edge.first), second = inset_vertex_source.find(edge.second);
            if (first == inset_vertex_source.end() || second == inset_vertex_source.end()) return failure();
            const auto a = first->second, b = second->second;
            const auto source_index = (a + 1U) % n == b ? a : (b + 1U) % n == a ? b : n;
            if (source_index == n) return failure();
            receipt.edge_origins.insert_or_assign(edge.id, geometry::ElementOrigin{
                geometry::OriginKind::generated_from_edge, {boundary_edges[source_index].value}});
            ++rings;
        }
    }
    if (rings != n) return failure();
    return core::Result<std::set<geometry::EdgeId>>::success(std::move(spokes));
}

enum class FaceGeneratedGeometry { none, loop_cut, poke, knife };

template <typename Operation>
static core::Result<geometry::TopologyEditReceipt> interpolate_topology_attributes(
    geometry::EditableMesh& mesh, Operation operation, const char* operation_name,
    FaceGeneratedGeometry generated_geometry = FaceGeneratedGeometry::none, bool inset_weights = false,
    geometry::FaceId inset_face = {},
    geometry::InsetEdgeTransferPolicy inset_edge_policy = geometry::InsetEdgeTransferPolicy::refuse,
    geometry::KnifeInteriorTransferPolicy knife_transfer = geometry::KnifeInteriorTransferPolicy::typed_defaults,
    geometry::FaceId knife_face = {}) {
    geometry::EditableMesh after = mesh;
    if (!mesh.has_attribute_payload()) {
        auto cut = operation(after);
        if (!cut) {
            return core::Result<geometry::TopologyEditReceipt>::failure(cut.error());
        }
        if (inset_weights && inset_edge_policy == geometry::InsetEdgeTransferPolicy::boundary_ring_spokes_default) {
            auto mapped = map_inset_ring_edges(mesh, after, inset_face, cut.value());
            if (!mapped) return core::Result<geometry::TopologyEditReceipt>::failure(mapped.error());
            if (auto valid = cut.value().validate(); !valid)
                return core::Result<geometry::TopologyEditReceipt>::failure(valid.error());
        }
        mesh = std::move(after);
        return core::Result<geometry::TopologyEditReceipt>::success(std::move(cut.value()));
    }

    const attributes::AttributeSet source_attributes = mesh.attributes();
    const attributes::UvSetTable source_uv_sets = mesh.uv_sets();
    if (auto valid = source_attributes.validate(); !valid) {
        return core::Result<geometry::TopologyEditReceipt>::failure(valid.error());
    }
    if (inset_weights && inset_edge_policy == geometry::InsetEdgeTransferPolicy::refuse) {
        for (const auto& [id, layer] : source_attributes.layers()) {
            static_cast<void>(id);
            if (layer.descriptor.domain == attributes::AttributeDomain::edge) {
                return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                    core::ErrorCode::unsupported, "face inset requires an explicit new-edge attribute policy"));
            }
        }
    }
    if (auto result = after.clear_attribute_payload(); !result) {
        return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
    }
    const geometry::EditableMesh geometry_source = after;
    auto cut = operation(after);
    if (!cut) {
        return core::Result<geometry::TopologyEditReceipt>::failure(cut.error());
    }
    geometry::TopologyEditReceipt receipt = std::move(cut.value());
    std::set<geometry::EdgeId> inset_default_spokes;
    if (inset_weights && inset_edge_policy == geometry::InsetEdgeTransferPolicy::boundary_ring_spokes_default) {
        auto mapped = map_inset_ring_edges(geometry_source, after, inset_face, receipt);
        if (!mapped) return core::Result<geometry::TopologyEditReceipt>::failure(mapped.error());
        if (source_attributes.domain_count(attributes::AttributeDomain::edge).has_value())
            inset_default_spokes = std::move(mapped.value());
    }
    if (inset_weights && inset_edge_policy == geometry::InsetEdgeTransferPolicy::uniform_boundary &&
        source_attributes.domain_count(attributes::AttributeDomain::edge).has_value()) {
        const auto* source_face = geometry_source.find_face(inset_face);
        const auto topology = geometry_source.topology();
        if (source_face == nullptr || !topology) {
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::validation_failed, "face inset boundary provenance is unavailable"));
        }
        std::vector<std::uint64_t> boundary;
        for (const auto& half_edge : topology.value().half_edges)
            if (half_edge.face == inset_face) boundary.push_back(half_edge.edge.value);
        std::sort(boundary.begin(), boundary.end());
        if (boundary.size() != source_face->vertices.size() || boundary.size() < 3U || boundary.size() > 64U ||
            boundary.front() == 0U || std::adjacent_find(boundary.begin(), boundary.end()) != boundary.end()) {
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::validation_failed,
                "face inset boundary must contain 3 to 64 distinct, complete edge identities"));
        }
        // The kernel's edge origin currently chooses an arbitrary adjacent
        // edge. The explicit policy instead records every boundary edge that
        // must agree; no arbitrary edge is represented as the sole source.
        for (const auto edge : receipt.created_edges) {
            receipt.edge_origins.insert_or_assign(
                edge, geometry::ElementOrigin{geometry::OriginKind::generated_from_edge, boundary});
        }
    }
    // Generated connectors and spokes name their source faces. The copy used
    // for attribute transfer maps those origins to the corresponding boundary
    // edges. Generated edge values are invalidated by the provenance adapter.
    geometry::TopologyEditReceipt transfer_receipt = receipt;
    if (generated_geometry == FaceGeneratedGeometry::loop_cut || generated_geometry == FaceGeneratedGeometry::poke) {
        const auto topology = geometry_source.topology();
        if (!topology) return core::Result<geometry::TopologyEditReceipt>::failure(topology.error());
        std::map<geometry::FaceId, std::vector<std::uint64_t>> boundary_edges;
        for (const auto& [ignored, origin] : transfer_receipt.edge_origins) {
            static_cast<void>(ignored);
            if (origin.kind != geometry::OriginKind::generated_from_face) continue;
            if (origin.source_ids.size() != 1U ||
                geometry_source.find_face(geometry::FaceId{origin.source_ids.front()}) == nullptr) {
                return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed, std::string(operation_name) + " has invalid generated edge lineage"));
            }
            boundary_edges.try_emplace(geometry::FaceId{origin.source_ids.front()});
        }
        for (const auto& half_edge : topology.value().half_edges) {
            const auto face = boundary_edges.find(half_edge.face);
            if (face == boundary_edges.end()) continue;
            constexpr std::size_t kMaxGeneratedEdgeBoundary = 512U;
            if (face->second.size() >= kMaxGeneratedEdgeBoundary) {
                return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                    core::ErrorCode::unsupported, std::string(operation_name) + " source face exceeds the attribute boundary budget"));
            }
            face->second.push_back(half_edge.edge.value);
        }
        for (auto& [face, source_edges] : boundary_edges) {
            std::sort(source_edges.begin(), source_edges.end());
            source_edges.erase(std::unique(source_edges.begin(), source_edges.end()), source_edges.end());
            const auto* source_face = geometry_source.find_face(face);
            if (!source_face || source_edges.size() != source_face->vertices.size() || source_edges.size() < 3U ||
                (generated_geometry == FaceGeneratedGeometry::loop_cut && source_edges.size() != 4U)) {
                return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed, std::string(operation_name) + " has incomplete source edge lineage"));
            }
        }
        for (auto& [ignored, origin] : transfer_receipt.edge_origins) {
            static_cast<void>(ignored);
            if (origin.kind == geometry::OriginKind::generated_from_face) {
                origin.source_ids = boundary_edges.at(geometry::FaceId{origin.source_ids.front()});
            }
        }
    }
    auto provenance = provenance_from_receipt(geometry_source, after, transfer_receipt);
    if (!provenance) {
        return core::Result<geometry::TopologyEditReceipt>::failure(provenance.error());
    }
    if (!inset_default_spokes.empty()) {
        const auto snapshot = stable_topology_snapshot(after);
        if (!snapshot) return core::Result<geometry::TopologyEditReceipt>::failure(snapshot.error());
        const auto ids = snapshot.value().element_ids.find(attributes::AttributeDomain::edge);
        if (ids == snapshot.value().element_ids.end())
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("inset destination edge identities are unavailable"));
        for (const auto edge : inset_default_spokes) {
            const auto found = std::lower_bound(ids->second.begin(), ids->second.end(), edge.value);
            if (found == ids->second.end() || *found != edge.value)
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("inset spoke is missing from destination topology"));
            provenance.value().invalidated_destinations[attributes::AttributeDomain::edge].insert(
                static_cast<std::size_t>(std::distance(ids->second.begin(), found)));
        }
    }
    if (inset_weights) {
        if (auto weighted = apply_inset_weights(geometry_source, after, receipt, source_attributes, provenance.value());
            !weighted) return core::Result<geometry::TopologyEditReceipt>::failure(weighted.error());
    }

    attributes::AttributeTransferPolicy policy;
    policy.default_mode = attributes::TransferMode::invalidate;
    std::map<std::string, std::vector<std::pair<std::size_t, std::size_t>>> knife_discrete_copies;
    for (const auto& [id, layer] : source_attributes.layers()) {
        switch (layer.descriptor.domain) {
        case attributes::AttributeDomain::vertex:
        case attributes::AttributeDomain::corner:
            if (supports_interpolation(layer.descriptor.type)) {
                policy.per_layer.emplace(id, attributes::TransferMode::interpolate);
                break;
            }
            {
                const auto mappings = provenance.value().source_indices.find(layer.descriptor.domain);
                if (mappings == provenance.value().source_indices.end()) {
                    return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                        core::ErrorCode::validation_failed,
                        std::string(operation_name) + " has no provenance for a discrete layer"));
                }
                const auto invalidated = provenance.value().invalidated_destinations.find(layer.descriptor.domain);
                for (std::size_t destination = 0U; destination < mappings->second.size(); ++destination) {
                    const auto& sources = mappings->second[destination];
                    const bool generated_from_face = invalidated != provenance.value().invalidated_destinations.end() &&
                        invalidated->second.contains(destination);
                    if (sources.empty() || (generated_from_face && generated_geometry != FaceGeneratedGeometry::knife)) {
                        return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                            core::ErrorCode::unsupported,
                            std::string(operation_name) + " cannot invent a discrete value for generated geometry"));
                    }
                    if (sources.front() >= layer.values.size()) {
                        return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                            core::ErrorCode::validation_failed,
                            std::string(operation_name) + " discrete provenance is outside the source layer"));
                    }
                    const auto& value = layer.values[sources.front()];
                    for (const auto source : sources) {
                        if (source >= layer.values.size()) {
                            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                                core::ErrorCode::validation_failed,
                                std::string(operation_name) + " discrete provenance is outside the source layer"));
                        }
                        if (!same_attribute_value(layer.descriptor.type, value, layer.values[source])) {
                            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                                core::ErrorCode::unsupported,
                                std::string(operation_name) + " has conflicting discrete source values"));
                        }
                    }
                    if (layer.descriptor.type == attributes::AttributeType::vertex_id) {
                        const auto reference = std::get<std::uint64_t>(value);
                        if (reference != 0U &&
                            (geometry_source.find_vertex(geometry::VertexId{reference}) == nullptr ||
                             after.find_vertex(geometry::VertexId{reference}) == nullptr)) {
                            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                                core::ErrorCode::stale_data,
                                std::string(operation_name) + " would retain a missing vertex reference"));
                        }
                    }
                    if (generated_from_face) knife_discrete_copies[id].emplace_back(destination, sources.front());
                }
                // Every contributor has the same authored value, so the
                // transfer's first-source copy cannot choose a winner.
                policy.per_layer.emplace(id, attributes::TransferMode::duplicate);
            }
            break;
        case attributes::AttributeDomain::edge:
            if (inset_weights && (inset_edge_policy == geometry::InsetEdgeTransferPolicy::uniform_boundary ||
                                  inset_edge_policy == geometry::InsetEdgeTransferPolicy::boundary_ring_spokes_default)) {
                const auto mappings = provenance.value().source_indices.find(attributes::AttributeDomain::edge);
                if (mappings == provenance.value().source_indices.end()) {
                    return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                        core::ErrorCode::validation_failed, "face inset edge provenance is unavailable"));
                }
                const auto invalidated = provenance.value().invalidated_destinations.find(attributes::AttributeDomain::edge);
                for (std::size_t destination = 0U; destination < mappings->second.size(); ++destination) {
                    if (invalidated != provenance.value().invalidated_destinations.end() &&
                        invalidated->second.contains(destination)) continue;
                    const auto& sources = mappings->second[destination];
                    if (sources.empty() || sources.front() >= layer.values.size()) {
                        return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                            core::ErrorCode::validation_failed, "face inset edge provenance is incomplete"));
                    }
                    if (inset_edge_policy == geometry::InsetEdgeTransferPolicy::boundary_ring_spokes_default &&
                        sources.size() != 1U) {
                        return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                            core::ErrorCode::validation_failed, "inset ring edge has ambiguous source provenance"));
                    }
                    const auto& value = layer.values[sources.front()];
                    for (const auto source : sources) {
                        if (source >= layer.values.size() ||
                            !same_attribute_value(layer.descriptor.type, value, layer.values[source])) {
                            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                                core::ErrorCode::unsupported, "face inset boundary edge values do not agree"));
                        }
                    }
                    if (layer.descriptor.type == attributes::AttributeType::vertex_id) {
                        const auto reference = std::get<std::uint64_t>(value);
                        if (reference != 0U &&
                            (geometry_source.find_vertex(geometry::VertexId{reference}) == nullptr ||
                             after.find_vertex(geometry::VertexId{reference}) == nullptr)) {
                            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                                core::ErrorCode::stale_data, "face inset edge value references a missing vertex"));
                        }
                    }
                }
            }
            policy.per_layer.emplace(id, attributes::TransferMode::duplicate);
            break;
        case attributes::AttributeDomain::face:
        case attributes::AttributeDomain::object:
            policy.per_layer.emplace(id, attributes::TransferMode::duplicate);
            break;
        default:
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::unsupported,
                std::string(operation_name) + " cannot transfer this non-mesh attribute domain"));
        }
    }

    const auto object_count = source_attributes.domain_count(attributes::AttributeDomain::object);
    if (object_count.has_value()) {
        if (*object_count > 1U) {
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::unsupported,
                std::string(operation_name) + " requires a single-element object attribute domain"));
        }
        provenance.value().source_indices.insert_or_assign(
            attributes::AttributeDomain::object,
            *object_count == 1U
                ? std::vector<std::vector<std::size_t>>{{0U}}
                : std::vector<std::vector<std::size_t>>{});
    }
    for (const auto& [domain, count] : source_attributes.domain_counts()) {
        if (domain == attributes::AttributeDomain::object ||
            domain == attributes::AttributeDomain::vertex ||
            domain == attributes::AttributeDomain::edge ||
            domain == attributes::AttributeDomain::face ||
            domain == attributes::AttributeDomain::corner) {
            continue;
        }
        if (count != 0U) {
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::unsupported,
                std::string(operation_name) + " cannot transfer a non-empty non-mesh attribute domain"));
        }
        provenance.value().source_indices.emplace(domain,
            std::vector<std::vector<std::size_t>>{});
    }

    // The geometry receipt naturally describes all topology domains, while a
    // sparse AttributeSet may only carry vertex/corner payloads. Keep the
    // transfer contract limited to domains the source payload actually owns.
    for (auto iterator = provenance.value().source_indices.begin();
         iterator != provenance.value().source_indices.end();) {
        if (source_attributes.domain_count(iterator->first).has_value()) {
            ++iterator;
        } else {
            iterator = provenance.value().source_indices.erase(iterator);
        }
    }
    for (auto iterator = provenance.value().source_weights.begin();
         iterator != provenance.value().source_weights.end();) {
        if (source_attributes.domain_count(iterator->first).has_value()) {
            ++iterator;
        } else {
            iterator = provenance.value().source_weights.erase(iterator);
        }
    }
    for (auto iterator = provenance.value().invalidated_destinations.begin();
         iterator != provenance.value().invalidated_destinations.end();) {
        if (source_attributes.domain_count(iterator->first).has_value()) {
            ++iterator;
        } else {
            iterator = provenance.value().invalidated_destinations.erase(iterator);
        }
    }

    if (knife_transfer == geometry::KnifeInteriorTransferPolicy::triangle_barycentric) {
        if (auto weighted = apply_knife_triangle_weights(geometry_source, after, knife_face, receipt,
                                                         source_attributes, provenance.value()); !weighted)
            return core::Result<geometry::TopologyEditReceipt>::failure(weighted.error());
    } else if (knife_transfer == geometry::KnifeInteriorTransferPolicy::polygon_piecewise) {
        if (auto weighted = apply_knife_polygon_weights(geometry_source, after, knife_face, receipt,
                                                        source_attributes, provenance.value()); !weighted)
            return core::Result<geometry::TopologyEditReceipt>::failure(weighted.error());
    }
    auto transferred = attributes::transfer(
        source_attributes, std::move(provenance.value()), policy);
    if (!transferred) {
        return core::Result<geometry::TopologyEditReceipt>::failure(transferred.error());
    }
    // Restore only proven discrete values at generated knife interiors. The
    // default policy keeps continuous typed defaults; the opt-in policy has
    // already supplied weights for those destinations.
    for (const auto& [id, copies] : knife_discrete_copies) {
        const auto* initial_layer = source_attributes.find(id);
        const auto* transferred_layer = transferred.value().find(id);
        if (initial_layer == nullptr || transferred_layer == nullptr) {
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("knife discrete layer is missing"));
        }
        auto restored = *transferred_layer;
        for (const auto& [destination, source] : copies) {
            restored.values[destination] = initial_layer->values[source];
        }
        if (auto removed = transferred.value().remove_layer(id); !removed)
            return core::Result<geometry::TopologyEditReceipt>::failure(removed.error());
        if (auto added = transferred.value().add_layer(std::move(restored)); !added)
            return core::Result<geometry::TopologyEditReceipt>::failure(added.error());
    }
    if (auto result = after.set_attribute_payload(
            std::move(transferred.value()), source_uv_sets); !result) {
        return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
    }
    receipt.revision_before = mesh.revision();
    receipt.revision_after = after.revision();
    if (auto result = receipt.validate(); !result) {
        return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
    }
    mesh = std::move(after);
    return core::Result<geometry::TopologyEditReceipt>::success(std::move(receipt));
}

core::Result<geometry::TopologyEditReceipt> knife_cut_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::FaceId face,
    const std::vector<core::Vec3d>& path, geometry::KnifeInteriorTransferPolicy interior_transfer) {
    if (interior_transfer != geometry::KnifeInteriorTransferPolicy::typed_defaults &&
        interior_transfer != geometry::KnifeInteriorTransferPolicy::triangle_barycentric &&
        interior_transfer != geometry::KnifeInteriorTransferPolicy::polygon_piecewise)
        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("knife interior transfer policy is invalid"));
    if (interior_transfer == geometry::KnifeInteriorTransferPolicy::triangle_barycentric) {
        const auto* source_face = mesh.find_face(face);
        if (!source_face || source_face->vertices.size() != 3U)
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::unsupported, "knife barycentric transfer requires one source triangle"));
    }
    if (interior_transfer == geometry::KnifeInteriorTransferPolicy::polygon_piecewise) {
        const auto* source_face = mesh.find_face(face);
        if (!source_face || source_face->vertices.size() < 3U || source_face->vertices.size() > 64U ||
            mesh.vertex_count() > 65'536U || mesh.face_count() > 65'536U || mesh.edge_count() > 131'072U)
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::unsupported, "knife polygon interpolation exceeds its source bounds"));
    }
    return interpolate_topology_attributes(mesh,
        [face, &path](geometry::EditableMesh& candidate) { return candidate.knife_cut(face, path); },
        "knife cut", FaceGeneratedGeometry::knife, false, {}, geometry::InsetEdgeTransferPolicy::refuse,
        interior_transfer, face);
}

core::Result<geometry::TopologyEditReceipt> split_edge_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::EdgeId edge, double factor) {
    return interpolate_topology_attributes(mesh,
        [edge, factor](geometry::EditableMesh& candidate) { return candidate.split_edge(edge, factor); },
        "edge split");
}

core::Result<geometry::TopologyEditReceipt> poke_face_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::FaceId face) {
    return interpolate_topology_attributes(mesh,
        [face](geometry::EditableMesh& candidate) { return candidate.poke_face(face); },
        "face poke", FaceGeneratedGeometry::poke);
}

template <typename Operation>
static core::Result<geometry::TopologyEditReceipt> merge_faces_with_attribute_transfer(
    geometry::EditableMesh& mesh, Operation operation) {
    using Result = core::Result<geometry::TopologyEditReceipt>;
    using Domain = attributes::AttributeDomain;
    using Face = geometry::FaceId;
    if (!mesh.has_attribute_payload()) return operation(mesh);

    const auto original = stable_topology_snapshot(mesh);
    if (!original) return Result::failure(original.error());
    const auto source_topology = mesh.topology();
    if (!source_topology) return Result::failure(source_topology.error());
    const auto& source_attributes = mesh.attributes();
    const auto& source_uv_sets = mesh.uv_sets();
    auto after = mesh;
    if (auto cleared = after.clear_attribute_payload(); !cleared) return Result::failure(cleared.error());
    auto converted = operation(after);
    if (!converted) return converted;
    auto& receipt = converted.value();
    if (receipt.removed_edges.empty() || receipt.removed_faces.size() != receipt.removed_edges.size() ||
        !receipt.removed_vertices.empty() || !receipt.created_vertices.empty() || !receipt.created_faces.empty()) {
        return Result::failure(invalid("face merge has an ambiguous topology receipt"));
    }

    const auto destination = stable_topology_snapshot(after);
    if (!destination) return Result::failure(destination.error());
    auto mapped = attributes::derive_provenance(original.value(), destination.value());
    if (!mapped) return Result::failure(mapped.error());
    std::map<geometry::HalfEdgeId, Face> incident_faces;
    for (const auto& side : source_topology.value().half_edges) incident_faces.emplace(side.id, side.face);
    std::map<Face, std::vector<Face>> joins;
    std::vector<std::size_t> dissolved_slots;
    for (const auto id : receipt.removed_edges) {
        const auto* edge = mesh.find_edge(id);
        const auto slot = find_index(original.value(), Domain::edge, id.value);
        if (!edge || !edge->second_half_edge || !slot) {
            return Result::failure(invalid("face merge lost an internal source edge"));
        }
        const auto first = incident_faces.find(edge->first_half_edge);
        const auto second = incident_faces.find(*edge->second_half_edge);
        if (first == incident_faces.end() || second == incident_faces.end() || first->second == second->second) {
            return Result::failure(invalid("face merge has invalid source incidence"));
        }
        joins[first->second].push_back(second->second);
        joins[second->second].push_back(first->second);
        dissolved_slots.push_back(*slot);
    }

    std::map<Face, std::vector<Face>> source_faces;
    std::set<Face> visited;
    std::size_t removed_count = 0U;
    for (const auto& [root, adjacent] : joins) {
        static_cast<void>(adjacent);
        if (!visited.insert(root).second) continue;
        std::vector<Face> members{root};
        Face survivor{};
        for (std::size_t i = 0U; i < members.size(); ++i) {
            const auto face = members[i];
            if (after.find_face(face)) {
                if (survivor) return Result::failure(invalid("face merge retained multiple faces in one component"));
                survivor = face;
            } else {
                ++removed_count;
            }
            for (const auto neighbor : joins.at(face)) {
                if (visited.insert(neighbor).second) members.push_back(neighbor);
            }
        }
        if (!survivor) return Result::failure(invalid("face merge has no surviving face"));
        source_faces.emplace(survivor, std::move(members));
    }
    if (removed_count != receipt.removed_faces.size()) {
        return Result::failure(invalid("face merge has incomplete source lineage"));
    }

    const auto agree = [&source_attributes](Domain domain, std::size_t first, std::size_t second) {
        for (const auto& [id, layer] : source_attributes.layers()) {
            if (layer.descriptor.domain == domain && !same_attribute_value(
                layer.descriptor.type, layer.values[first], layer.values[second])) return id;
        }
        return std::string{};
    };
    bool transfer_corners = false;
    for (const auto& [id, layer] : source_attributes.layers()) {
        if (layer.descriptor.type == attributes::AttributeType::vertex_id) {
            for (const auto& value : layer.values) {
                const auto vertex = std::get<std::uint64_t>(value);
                if (vertex != 0U && mesh.find_vertex(geometry::VertexId{vertex}) == nullptr) {
                    return Result::failure(invalid("face merge found an invalid vertex reference in " + id));
                }
            }
        }
        if (layer.descriptor.domain == Domain::edge) {
            const auto& sets = source_uv_sets.descriptors();
            const bool uv_seam = std::any_of(sets.begin(), sets.end(), [&id](const auto& set) {
                return id == attributes::uv_seam_attribute_id(set.first);
            });
            const bool known_edge_flag = uv_seam || id == geometry::kEdgeSharpLayerId;
            if (!known_edge_flag || layer.descriptor.type != attributes::AttributeType::boolean ||
                std::any_of(dissolved_slots.begin(), dissolved_slots.end(), [&layer](std::size_t slot) {
                    return std::get<bool>(layer.values[slot]);
                })) {
                return Result::failure(invalid("face merge cannot remove an authored edge value in " + id));
            }
        }
        transfer_corners |= layer.descriptor.domain == Domain::corner;
    }
    for (const auto& [survivor, members] : source_faces) {
        const auto kept = find_index(original.value(), Domain::face, survivor.value);
        if (!kept) return Result::failure(invalid("face merge lost the surviving face's source value"));
        for (const auto member : members) {
            const auto index = find_index(original.value(), Domain::face, member.value);
            if (!index) return Result::failure(invalid("face merge lost a source face value"));
            const auto conflict = agree(Domain::face, *kept, *index);
            if (!conflict.empty()) return Result::failure(invalid("face merge cannot combine different face values in " + conflict));
        }
    }

    if (transfer_corners) {
        const auto after_topology = after.topology();
        if (!after_topology) return Result::failure(after_topology.error());
        std::map<Face, Face> target_face;
        for (const auto& [survivor, members] : source_faces) {
            for (const auto member : members) target_face.emplace(member, survivor);
        }
        std::map<std::pair<Face, geometry::VertexId>, std::size_t> merged_corners;
        for (const auto& original_corner : source_topology.value().corners) {
            const auto index = find_index(original.value(), Domain::corner, original_corner.id.value);
            if (!index) return Result::failure(invalid("face merge lost a source corner index"));
            const auto found = target_face.find(original_corner.face);
            const auto face = found == target_face.end() ? original_corner.face : found->second;
            const auto [corner, inserted] = merged_corners.emplace(std::pair{face, original_corner.vertex}, *index);
            if (!inserted) {
                const auto conflict = agree(Domain::corner, corner->second, *index);
                if (!conflict.empty()) return Result::failure(invalid("face merge cannot combine different shared corner values in " + conflict));
                if (original_corner.face == face) corner->second = *index;
            }
        }
        if (merged_corners.size() != after_topology.value().corners.size()) {
            return Result::failure(invalid("face merge would discard an authored interior corner"));
        }
        auto& corner_sources = mapped.value().source_indices.at(Domain::corner);
        for (const auto& corner : after_topology.value().corners) {
            const auto target = find_index(destination.value(), Domain::corner, corner.id.value);
            const auto source = merged_corners.find({corner.face, corner.vertex});
            if (!target || source == merged_corners.end()) {
                return Result::failure(invalid("face merge could not trace a retained corner"));
            }
            corner_sources[*target] = {source->second};
        }
    }

    attributes::AttributeTransferPolicy policy;
    policy.default_mode = attributes::TransferMode::preserve;
    if (auto scoped = restrict_merge_provenance_to_source_domains(source_attributes, mapped.value()); !scoped) {
        return Result::failure(scoped.error());
    }
    auto transferred = attributes::transfer(source_attributes, std::move(mapped.value()), policy);
    if (!transferred) return Result::failure(transferred.error());
    if (auto attached = after.set_attribute_payload(std::move(transferred.value()), source_uv_sets); !attached) {
        return Result::failure(attached.error());
    }
    receipt.revision_before = mesh.revision();
    receipt.revision_after = after.revision();
    if (auto valid = receipt.validate(); !valid) return Result::failure(valid.error());
    mesh = std::move(after);
    return converted;
}

core::Result<geometry::TopologyEditReceipt> tri_to_quad_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::FaceId first, geometry::FaceId second) {
    return merge_faces_with_attribute_transfer(mesh, [first, second](geometry::EditableMesh& candidate) {
        return candidate.tri_to_quad(first, second);
    });
}

core::Result<geometry::TopologyEditReceipt> dissolve_edges_with_attribute_transfer(
    geometry::EditableMesh& mesh, const std::vector<geometry::EdgeId>& edges) {
    return merge_faces_with_attribute_transfer(mesh, [&edges](geometry::EditableMesh& candidate) {
        return candidate.dissolve_edges(edges);
    });
}

core::Result<geometry::TopologyEditReceipt> loop_cut_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::EdgeId edge, double factor) {
    return interpolate_topology_attributes(mesh,
        [edge, factor](geometry::EditableMesh& candidate) { return candidate.loop_cut(edge, factor); },
        "loop cut", FaceGeneratedGeometry::loop_cut);
}

// The strip lives in a separate island. Each quad uses the same longitudinal
// coordinate and advances by the mean distance across its two end profiles.
static core::Result<std::map<std::pair<geometry::FaceId, geometry::VertexId>, core::Vec2d>>
bevel_strip_chart(const geometry::EditableMesh& mesh, const geometry::TopologyEditReceipt& receipt,
                  double length, std::uint32_t segments) {
    using Chart = std::map<std::pair<geometry::FaceId, geometry::VertexId>, core::Vec2d>;
    using Result = core::Result<Chart>;
    if (!std::isfinite(length) || length <= 0.0 || segments == 0U ||
        receipt.created_faces.size() < segments || receipt.created_faces.size() - segments > 2U)
        return Result::failure(invalid("bevel strip has no UV extent"));
    Chart chart;
    const geometry::Face* previous = nullptr;
    double offset = 0.0;
    for (std::size_t segment = 0U; segment < segments; ++segment) {
        const auto id = receipt.created_faces[segment];
        const auto* face = mesh.find_face(id);
        if (!face || face->vertices.size() != 4U ||
            (previous && (previous->vertices[2U] != face->vertices[1U] ||
                          previous->vertices[3U] != face->vertices[0U])))
            return Result::failure(invalid("bevel strip UV order is inconsistent"));
        std::array<core::Vec3d, 4U> points;
        for (std::size_t i = 0U; i < points.size(); ++i) {
            const auto* vertex = mesh.find_vertex(face->vertices[i]);
            if (!vertex) return Result::failure(invalid("bevel strip UV corner has no vertex"));
            points[i] = vertex->position;
        }
        const double next = offset + ((points[2U] - points[1U]).length() + (points[3U] - points[0U]).length()) * 0.5;
        if (!std::isfinite(next) || next <= offset)
            return Result::failure(invalid("bevel strip UV width collapsed"));
        const std::array<core::Vec2d, 4U> uv{{{length, offset}, {0.0, offset}, {0.0, next}, {length, next}}};
        for (std::size_t i = 0U; i < uv.size(); ++i) chart.emplace(std::pair{id, face->vertices[i]}, uv[i]);
        offset = next;
        previous = face;
    }
    const double scale = 0.96 / std::max(length, offset);
    for (auto& [key, uv] : chart) {
        static_cast<void>(key);
        uv = uv * scale + core::Vec2d{0.02, 0.02};
    }
    // Caps have their own planar islands on rows immediately above the strip.
    for (std::size_t i = segments; i < receipt.created_faces.size(); ++i) {
        const auto id = receipt.created_faces[i];
        const auto* face = mesh.find_face(id);
        if (!face || face->vertices.size() != static_cast<std::size_t>(segments) + 2U)
            return Result::failure(invalid("bevel UV cap topology is inconsistent"));
        const auto* anchor = mesh.find_vertex(face->vertices.front());
        const auto* a = mesh.find_vertex(face->vertices[1U]);
        const auto* b = mesh.find_vertex(face->vertices.back());
        if (!anchor || !a || !b) return Result::failure(invalid("bevel UV cap lost a vertex"));
        const auto u = (a->position - anchor->position).normalized();
        const auto normal = core::cross(u, b->position - anchor->position).normalized();
        const auto v = core::cross(normal, u);
        if (!u.finite() || !normal.finite() || !v.finite())
            return Result::failure(invalid("bevel UV cap has no planar basis"));
        std::vector<core::Vec2d> coords;
        coords.reserve(face->vertices.size());
        core::Vec2d low{}, high{};
        for (const auto vertex_id : face->vertices) {
            const auto* vertex = mesh.find_vertex(vertex_id);
            if (!vertex) return Result::failure(invalid("bevel UV cap corner has no vertex"));
            const auto delta = vertex->position - anchor->position;
            const core::Vec2d uv{core::dot(delta, u), core::dot(delta, v)};
            if (!uv.finite()) return Result::failure(invalid("bevel UV cap coordinates exceed range"));
            low = {std::min(low.x, uv.x), std::min(low.y, uv.y)};
            high = {std::max(high.x, uv.x), std::max(high.y, uv.y)};
            coords.push_back(uv);
        }
        const auto extent = std::max(high.x - low.x, high.y - low.y);
        if (!std::isfinite(extent) || extent <= 0.0)
            return Result::failure(invalid("bevel UV cap has no usable extent"));
        const auto row = static_cast<double>(i - segments + 1U);
        for (std::size_t corner = 0U; corner < coords.size(); ++corner) {
            chart.emplace(std::pair{id, face->vertices[corner]},
                (coords[corner] - low) * (0.96 / extent) + core::Vec2d{0.02, row + 0.02});
        }
    }
    return Result::success(std::move(chart));
}

static std::optional<std::array<double, 3U>> bevel_uv_triangle_weights(
    core::Vec3d point, const std::array<core::Vec3d, 3U>& source) {
    const auto edge_a = source[1U] - source[0U];
    const auto edge_b = source[2U] - source[0U];
    const auto scale = std::max(edge_a.length(), edge_b.length());
    if (!std::isfinite(scale) || scale <= 0.0) return std::nullopt;
    const auto a = edge_a * (1.0 / scale);
    const auto b = edge_b * (1.0 / scale);
    const auto p = (point - source[0U]) * (1.0 / scale);
    const auto aa = core::dot(a, a), bb = core::dot(b, b), ab = core::dot(a, b);
    const auto determinant = aa * bb - ab * ab;
    if (!std::isfinite(determinant) || determinant <= 1e-18) return std::nullopt;
    const auto pa = core::dot(p, a), pb = core::dot(p, b);
    const auto wb = (aa * pb - ab * pa) / determinant;
    const auto wa = (bb * pa - ab * pb) / determinant;
    if ((p - a * wa - b * wb).length_squared() > 1e-16) return std::nullopt;
    std::array<double, 3U> weights{1.0 - wa - wb, wa, wb};
    double total = 0.0;
    for (auto& weight : weights) {
        if (!std::isfinite(weight) || weight < -1e-8 || weight > 1.0 + 1e-8) return std::nullopt;
        weight = std::clamp(weight, 0.0, 1.0);
        total += weight;
    }
    for (auto& weight : weights) weight /= total;
    return weights;
}

template <typename Operation>
static core::Result<geometry::TopologyEditReceipt> bevel_with_vertex_attributes(
    geometry::EditableMesh& mesh, std::optional<geometry::EdgeId> source_edge,
    std::optional<geometry::VertexId> source_vertex, bool close_ends,
    std::optional<std::uint32_t> material_region, bool isolate_strip_uv,
    std::uint32_t segments, Operation operation) {
    using Result = core::Result<geometry::TopologyEditReceipt>;
    if (material_region && (!source_edge || !close_ends || !mesh.has_attribute_payload())) {
        return Result::failure(invalid("a bevel material region requires a closed edge bevel on a mesh with material regions"));
    }
    if (isolate_strip_uv && (!source_edge || !close_ends || mesh.uv_sets().descriptors().empty())) {
        return Result::failure(invalid("a separate bevel UV island requires a closed edge bevel and an existing UV set"));
    }
    geometry::EditableMesh after = mesh;
    if (!mesh.has_attribute_payload()) {
        auto result = operation(after);
        if (!result) return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
        mesh = std::move(after);
        return core::Result<geometry::TopologyEditReceipt>::success(std::move(result.value()));
    }
    const auto source_attributes = mesh.attributes();
    const auto source_uv_sets = mesh.uv_sets();
    const auto isolated_uv_layer = [&](const std::string& id) {
        const auto& sets = source_uv_sets.descriptors();
        return isolate_strip_uv && std::any_of(sets.begin(), sets.end(),
            [&](const auto& entry) { return entry.second.layer_id == id; });
    };
    if (auto valid = source_attributes.validate(); !valid)
        return core::Result<geometry::TopologyEditReceipt>::failure(valid.error());
    if (isolate_strip_uv) {
        if (auto valid = source_uv_sets.validate(source_attributes); !valid)
            return Result::failure(valid.error());
    }
    const attributes::AttributeLayer* material_layer = nullptr;
    if (material_region) {
        const auto* native = source_attributes.find("cartographer.material_slot");
        const auto* condition = source_attributes.find("condition.material_region");
        if (native && condition) return Result::failure(invalid("the mesh has ambiguous material region layers"));
        material_layer = native ? native : condition;
        if (!material_layer || material_layer->descriptor.domain != attributes::AttributeDomain::face ||
            material_layer->descriptor.type != attributes::AttributeType::uint32 ||
            std::none_of(material_layer->values.begin(), material_layer->values.end(),
                [&](const auto& value) { return std::get<std::uint32_t>(value) == *material_region; })) {
            return Result::failure(invalid("the requested bevel material region does not exist on this mesh"));
        }
    }
    for (const auto& [id, layer] : source_attributes.layers()) {
        static_cast<void>(id);
        if (layer.descriptor.domain != attributes::AttributeDomain::vertex &&
            layer.descriptor.domain != attributes::AttributeDomain::object &&
            layer.descriptor.domain != attributes::AttributeDomain::face &&
            layer.descriptor.domain != attributes::AttributeDomain::edge &&
            layer.descriptor.domain != attributes::AttributeDomain::corner) {
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::unsupported, "bevel cannot yet transfer this attribute domain"));
        }
    }
    if (auto cleared = after.clear_attribute_payload(); !cleared)
        return core::Result<geometry::TopologyEditReceipt>::failure(cleared.error());
    const geometry::EditableMesh source = after;
    auto edited = operation(after);
    if (!edited) return core::Result<geometry::TopologyEditReceipt>::failure(edited.error());
    auto receipt = std::move(edited.value());
    if (auto valid = receipt.validate(); !valid)
        return core::Result<geometry::TopologyEditReceipt>::failure(valid.error());
    const auto before = stable_topology_snapshot(source);
    const auto destination = stable_topology_snapshot(after);
    if (!before) return core::Result<geometry::TopologyEditReceipt>::failure(before.error());
    if (!destination) return core::Result<geometry::TopologyEditReceipt>::failure(destination.error());
    auto provenance = attributes::derive_provenance(before.value(), destination.value());
    if (!provenance) return core::Result<geometry::TopologyEditReceipt>::failure(provenance.error());
    const auto domain = attributes::AttributeDomain::vertex;
    const auto& old_ids = before.value().element_ids.at(domain);
    const auto& new_ids = destination.value().element_ids.at(domain);
    auto& vertices = provenance.value().source_indices.at(domain);
    std::vector<std::uint64_t> created;
    std::set_difference(new_ids.begin(), new_ids.end(), old_ids.begin(), old_ids.end(),
                        std::back_inserter(created));
    if (created.size() != receipt.created_vertices.size() || created.size() != receipt.vertex_origins.size())
        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel vertex receipt is incomplete"));
    // Multi-segment caps can name earlier generated cut vertices as parents.
    // Follow that receipt DAG back to original vertices without changing the
    // kernel receipt.
    std::map<std::uint64_t, std::vector<std::size_t>> resolved_sources;
    std::set<std::uint64_t> visiting;
    const std::set<std::uint64_t> created_set(created.begin(), created.end());
    std::function<std::optional<std::vector<std::size_t>>(std::uint64_t)> resolve =
        [&](std::uint64_t id) -> std::optional<std::vector<std::size_t>> {
        const auto original = std::lower_bound(old_ids.begin(), old_ids.end(), id);
        if (original != old_ids.end() && *original == id)
            return std::vector<std::size_t>{static_cast<std::size_t>(std::distance(old_ids.begin(), original))};
        if (const auto cached = resolved_sources.find(id); cached != resolved_sources.end()) return cached->second;
        if (!created_set.contains(id) || !visiting.insert(id).second) return std::nullopt;
        const auto origin = receipt.vertex_origins.find(geometry::VertexId{id});
        if (origin == receipt.vertex_origins.end() || origin->second.source_ids.empty() ||
            (origin->second.kind != geometry::OriginKind::interpolated_from &&
             origin->second.kind != geometry::OriginKind::generated_from_vertex &&
             origin->second.kind != geometry::OriginKind::duplicated_from)) return std::nullopt;
        std::vector<std::size_t> all;
        for (const auto parent : origin->second.source_ids) {
            const auto source_indices = resolve(parent);
            if (!source_indices.has_value()) return std::nullopt;
            all.insert(all.end(), source_indices->begin(), source_indices->end());
        }
        visiting.erase(id);
        std::sort(all.begin(), all.end());
        all.erase(std::unique(all.begin(), all.end()), all.end());
        if (all.empty()) return std::nullopt;
        resolved_sources.emplace(id, all);
        return all;
    };
    for (std::size_t i = 0U; i < created.size(); ++i) {
        if (receipt.created_vertices[i].value != created[i])
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel vertex receipt identity mismatch"));
        const auto sources = resolve(created[i]);
        if (!sources.has_value())
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel vertex lineage is unavailable"));
        const auto target = std::lower_bound(new_ids.begin(), new_ids.end(), created[i]);
        vertices[static_cast<std::size_t>(std::distance(new_ids.begin(), target))] = *sources;
    }
    const auto face_domain = attributes::AttributeDomain::face;
    const auto corner_domain = attributes::AttributeDomain::corner;
    const bool has_face_layers = std::any_of(source_attributes.layers().begin(), source_attributes.layers().end(),
        [face_domain](const auto& entry) { return entry.second.descriptor.domain == face_domain; });
    const bool has_corner_layers = std::any_of(source_attributes.layers().begin(), source_attributes.layers().end(),
        [corner_domain](const auto& entry) { return entry.second.descriptor.domain == corner_domain; });
    if (has_face_layers || has_corner_layers) {
        if (source_edge.has_value() == source_vertex.has_value())
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel source identity is ambiguous"));
        const auto& old_faces = before.value().element_ids.at(face_domain);
        const auto& new_faces = destination.value().element_ids.at(face_domain);
        auto& face_mappings = provenance.value().source_indices.at(face_domain);
        std::vector<std::uint64_t> created_faces;
        std::set_difference(new_faces.begin(), new_faces.end(), old_faces.begin(), old_faces.end(),
                            std::back_inserter(created_faces));
        if (created_faces.size() != receipt.created_faces.size() || created_faces.size() != receipt.face_origins.size())
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel face receipt is incomplete"));
        std::vector<std::uint64_t> incident_faces;
        if (source_edge.has_value()) {
            const auto topology = source.topology();
            if (!topology) return core::Result<geometry::TopologyEditReceipt>::failure(topology.error());
            for (const auto& half_edge : topology.value().half_edges)
                if (half_edge.edge == *source_edge) incident_faces.push_back(half_edge.face.value);
        } else {
            for (const auto& face : source.faces_sorted())
                if (std::find(face.vertices.begin(), face.vertices.end(), *source_vertex) != face.vertices.end())
                    incident_faces.push_back(face.id.value);
        }
        std::sort(incident_faces.begin(), incident_faces.end());
        if (std::adjacent_find(incident_faces.begin(), incident_faces.end()) != incident_faces.end() ||
            (source_edge.has_value() && incident_faces.size() != 2U) ||
            (source_vertex.has_value() && (incident_faces.size() < 3U || incident_faces.size() > 64U)))
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel incident face lineage is invalid"));
        for (std::size_t i = 0U; i < created_faces.size(); ++i) {
            if (receipt.created_faces[i].value != created_faces[i])
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel face receipt identity mismatch"));
            const auto origin = receipt.face_origins.find(geometry::FaceId{created_faces[i]});
            if (origin == receipt.face_origins.end() || origin->second.source_ids.size() != 1U)
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel face origin is incomplete"));
            const auto origin_id = origin->second.source_ids.front();
            std::vector<std::uint64_t> parents;
            if (origin->second.kind == geometry::OriginKind::generated_from_face &&
                std::binary_search(incident_faces.begin(), incident_faces.end(), origin_id)) {
                parents.push_back(origin_id);
            } else if ((source_edge.has_value() && origin->second.kind == geometry::OriginKind::generated_from_edge &&
                        origin_id == source_edge->value) ||
                       (source_vertex.has_value() && origin->second.kind == geometry::OriginKind::generated_from_vertex &&
                        origin_id == source_vertex->value)) {
                parents = incident_faces;
            } else {
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel face origin does not match its source"));
            }
            const auto target = std::lower_bound(new_faces.begin(), new_faces.end(), created_faces[i]);
            auto& mapping = face_mappings[static_cast<std::size_t>(std::distance(new_faces.begin(), target))];
            for (const auto parent : parents) {
                const auto original = std::lower_bound(old_faces.begin(), old_faces.end(), parent);
                if (original == old_faces.end() || *original != parent)
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel source face is missing"));
                mapping.push_back(static_cast<std::size_t>(std::distance(old_faces.begin(), original)));
            }
        }
    }
    // Every generated bevel edge is derived from the selected edge or vertex,
    // but that alone does not identify a single source edge. Accept only when
    // all edges in the affected source faces agree for each edge layer.
    const auto edge_domain = attributes::AttributeDomain::edge;
    const bool has_edge_layers = std::any_of(source_attributes.layers().begin(), source_attributes.layers().end(),
        [edge_domain](const auto& entry) { return entry.second.descriptor.domain == edge_domain; });
    std::vector<std::size_t> derived_edge_slots;
    std::set<geometry::EdgeId> shortened_edge_parents;
    if (has_edge_layers) {
        if (source_edge.has_value() == source_vertex.has_value())
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel source identity is ambiguous"));
        const auto topology = source.topology();
        if (!topology) return core::Result<geometry::TopologyEditReceipt>::failure(topology.error());
        std::set<geometry::FaceId> incident_faces;
        if (source_edge.has_value()) {
            for (const auto& half_edge : topology.value().half_edges)
                if (half_edge.edge == *source_edge) incident_faces.insert(half_edge.face);
        } else {
            for (const auto& face : source.faces_sorted())
                if (std::find(face.vertices.begin(), face.vertices.end(), *source_vertex) != face.vertices.end())
                    incident_faces.insert(face.id);
        }
        if ((source_edge.has_value() && incident_faces.size() != 2U) ||
            (source_vertex.has_value() && (incident_faces.size() < 3U || incident_faces.size() > 64U)))
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel edge support faces are invalid"));
        std::set<std::uint64_t> support_edges;
        for (const auto& half_edge : topology.value().half_edges)
            if (incident_faces.contains(half_edge.face)) support_edges.insert(half_edge.edge.value);
        constexpr std::size_t kMaxBevelSupportEdges = 256U;
        constexpr std::size_t kMaxBevelEdgeMappings = 1'000'000U;
        if (support_edges.empty() || support_edges.size() > kMaxBevelSupportEdges)
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::unsupported, "bevel edge support must contain 1 to 256 source edges"));
        const auto& old_edges = before.value().element_ids.at(edge_domain);
        const auto& new_edges = destination.value().element_ids.at(edge_domain);
        auto& mappings = provenance.value().source_indices.at(edge_domain);
        std::vector<std::size_t> support_indices;
        support_indices.reserve(support_edges.size());
        for (const auto id : support_edges) {
            const auto original = std::lower_bound(old_edges.begin(), old_edges.end(), id);
            if (original == old_edges.end() || *original != id)
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel support edge is missing"));
            support_indices.push_back(static_cast<std::size_t>(std::distance(old_edges.begin(), original)));
        }
        std::vector<std::uint64_t> created_edges;
        std::set_difference(new_edges.begin(), new_edges.end(), old_edges.begin(), old_edges.end(),
                            std::back_inserter(created_edges));
        if (created_edges.size() != receipt.created_edges.size() || created_edges.size() != receipt.edge_origins.size())
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel edge receipt is incomplete"));
        if (created_edges.size() > kMaxBevelEdgeMappings / support_indices.size())
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::unsupported, "bevel edge attribute mapping exceeds its source budget"));
        for (std::size_t i = 0U; i < created_edges.size(); ++i) {
            if (receipt.created_edges[i].value != created_edges[i])
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel edge receipt identity mismatch"));
            const auto origin = receipt.edge_origins.find(geometry::EdgeId{created_edges[i]});
            if (origin == receipt.edge_origins.end() || origin->second.source_ids.size() != 1U)
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel edge origin is incomplete"));
            const auto target = std::lower_bound(new_edges.begin(), new_edges.end(), created_edges[i]);
            const auto target_slot = static_cast<std::size_t>(std::distance(new_edges.begin(), target));
            if (close_ends && origin->second.kind == geometry::OriginKind::split_from) {
                const geometry::EdgeId parent{origin->second.source_ids.front()};
                const auto slot = find_index(before.value(), edge_domain, parent.value);
                if (!slot || !source_edge || parent == *source_edge || !support_edges.contains(parent.value) ||
                    !std::binary_search(receipt.removed_edges.begin(), receipt.removed_edges.end(), parent) ||
                    !shortened_edge_parents.insert(parent).second)
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("closed bevel edge lineage is ambiguous"));
                mappings[target_slot] = {*slot};
                continue;
            }
            if (!((source_edge.has_value() && origin->second.kind == geometry::OriginKind::generated_from_edge &&
                   origin->second.source_ids.front() == source_edge->value) ||
                  (source_vertex.has_value() && origin->second.kind == geometry::OriginKind::generated_from_vertex &&
                   origin->second.source_ids.front() == source_vertex->value)))
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel edge origin does not match its source"));
            mappings[target_slot] = support_indices;
            if (close_ends) derived_edge_slots.push_back(target_slot);
        }
    }
    const auto closed_edge_flag = [&](const attributes::AttributeLayer& layer) {
        if (!close_ends || layer.descriptor.domain != edge_domain ||
            layer.descriptor.type != attributes::AttributeType::boolean) return false;
        const auto& id = layer.descriptor.id;
        if (id == geometry::kEdgeSharpLayerId) return true;
        const auto& sets = source_uv_sets.descriptors();
        return std::any_of(sets.begin(), sets.end(),
            [&id](const auto& set) { return id == attributes::uv_seam_attribute_id(set.first); });
    };
    // Interpolate only where each two-parent step lies on its recorded
    // segment. Three-parent rounded arcs do not imply barycentric weights.
    using Weights = std::map<std::size_t, double>;
    std::map<std::uint64_t, std::optional<Weights>> resolved_weights;
    std::set<std::uint64_t> weight_visiting;
    const auto position = [&](std::uint64_t id) -> const geometry::Vertex* {
        if (const auto* original = source.find_vertex(geometry::VertexId{id})) return original;
        return after.find_vertex(geometry::VertexId{id});
    };
    std::function<std::optional<Weights>(std::uint64_t)> weights_for =
        [&](std::uint64_t id) -> std::optional<Weights> {
        const auto original = std::lower_bound(old_ids.begin(), old_ids.end(), id);
        if (original != old_ids.end() && *original == id)
            return Weights{{static_cast<std::size_t>(std::distance(old_ids.begin(), original)), 1.0}};
        if (const auto cached = resolved_weights.find(id); cached != resolved_weights.end()) return cached->second;
        if (!weight_visiting.insert(id).second) return std::nullopt;
        std::optional<Weights> result;
        const auto found = receipt.vertex_origins.find(geometry::VertexId{id});
        if (found != receipt.vertex_origins.end()) {
            const auto& origin = found->second;
            if ((origin.kind == geometry::OriginKind::generated_from_vertex ||
                 origin.kind == geometry::OriginKind::duplicated_from) && origin.source_ids.size() == 1U) {
                result = weights_for(origin.source_ids.front());
            } else if (origin.kind == geometry::OriginKind::interpolated_from && origin.source_ids.size() == 2U) {
                const auto first_weights = weights_for(origin.source_ids[0]);
                const auto second_weights = weights_for(origin.source_ids[1]);
                const auto* first = position(origin.source_ids[0]);
                const auto* second = position(origin.source_ids[1]);
                const auto* point = after.find_vertex(geometry::VertexId{id});
                if (first_weights && second_weights && first && second && point) {
                    const auto direction = second->position - first->position;
                    const double length_squared = core::dot(direction, direction);
                    if (std::isfinite(length_squared) && length_squared > 0.0) {
                        const double length = std::sqrt(length_squared);
                        double factor = core::dot(point->position - first->position, direction) / length_squared;
                        const double scale = std::max({1.0, length, first->position.length(),
                                                       second->position.length(), point->position.length()});
                        const double tolerance = 1e-9 * scale;
                        const double relative_tolerance = tolerance / length;
                        if (std::isfinite(factor) && std::isfinite(scale) && std::isfinite(relative_tolerance) &&
                            relative_tolerance <= 1e-5 && factor >= -relative_tolerance &&
                            factor <= 1.0 + relative_tolerance) {
                            factor = std::clamp(factor, 0.0, 1.0);
                            const auto projected = first->position + direction * factor;
                            if ((projected - point->position).length() <= tolerance) {
                                Weights combined;
                                for (const auto& [index, weight] : *first_weights) combined[index] += weight * (1.0 - factor);
                                for (const auto& [index, weight] : *second_weights) combined[index] += weight * factor;
                                result = std::move(combined);
                            }
                        }
                    }
                }
            }
        }
        weight_visiting.erase(id);
        resolved_weights.emplace(id, result);
        return result;
    };
    std::vector<std::vector<double>> vertex_weights(vertices.size());
    for (std::size_t index = 0U; index < new_ids.size(); ++index) {
        const auto weights = weights_for(new_ids[index]);
        if (!weights.has_value()) continue;
        double total = 0.0;
        for (const auto source_index : vertices[index]) {
            const auto found = weights->find(source_index);
            const double value = found == weights->end() ? 0.0 : found->second;
            if (!std::isfinite(value) || value < 0.0 || value > 1.0) {
                vertex_weights[index].clear();
                break;
            }
            vertex_weights[index].push_back(value);
            total += value;
        }
        if (!std::isfinite(total) || std::abs(total - 1.0) > 1e-9) vertex_weights[index].clear();
    }
    // Build face-local corner sources. A source vertex may have one corner
    // per incident face; layers must agree across those corners before their
    // geometric vertex weight can be shared. Never collapse an authored seam.
    std::vector<std::vector<std::vector<std::size_t>>> corner_groups;
    std::vector<std::vector<double>> corner_weights;
    std::map<std::size_t, core::Vec2d> strip_uv;
    std::map<std::size_t, std::vector<std::pair<std::size_t, double>>> retained_uv;
    std::vector<std::size_t> strip_seam_slots;
    std::size_t expected_uv_corners = 0U;
    if (has_corner_layers) {
        const auto source_topology = source.topology();
        const auto target_topology = after.topology();
        if (!source_topology) return core::Result<geometry::TopologyEditReceipt>::failure(source_topology.error());
        if (!target_topology) return core::Result<geometry::TopologyEditReceipt>::failure(target_topology.error());
        const auto& old_edges = before.value().element_ids.at(attributes::AttributeDomain::edge);
        for (const auto& [set_id, descriptor] : source_uv_sets.descriptors()) {
            static_cast<void>(descriptor);
            const auto* seam = source_attributes.find(attributes::uv_seam_attribute_id(set_id));
            if (!seam) continue;
            if (seam->descriptor.domain != attributes::AttributeDomain::edge ||
                seam->descriptor.type != attributes::AttributeType::boolean)
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel UV seam layer has invalid semantics"));
            for (const auto& edge : source_topology.value().edges) {
                const bool crosses = source_edge.has_value() ? edge.id == *source_edge :
                    source_vertex.has_value() && (edge.first == *source_vertex || edge.second == *source_vertex);
                if (!crosses) continue;
                const auto found = std::lower_bound(old_edges.begin(), old_edges.end(), edge.id.value);
                if (found == old_edges.end() || *found != edge.id.value)
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel UV seam edge is missing"));
                const auto index = static_cast<std::size_t>(std::distance(old_edges.begin(), found));
                if (index >= seam->values.size())
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel UV seam value is missing"));
                if (!isolate_strip_uv && std::get<bool>(seam->values[index]))
                    return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                        core::ErrorCode::unsupported, "bevel cannot merge an explicitly marked UV seam"));
            }
        }
        const auto& old_corners = before.value().element_ids.at(corner_domain);
        const auto& new_corners = destination.value().element_ids.at(corner_domain);
        const auto& old_faces = before.value().element_ids.at(face_domain);
        const auto& new_faces = destination.value().element_ids.at(face_domain);
        const auto& face_mappings = provenance.value().source_indices.at(face_domain);
        auto& mappings = provenance.value().source_indices.at(corner_domain);
        std::map<std::pair<geometry::FaceId, geometry::VertexId>, core::Vec2d> chart;
        if (isolate_strip_uv) {
            const auto* edge = source.find_edge(*source_edge);
            if (!edge) return Result::failure(invalid("bevel UV source edge is missing"));
            const auto* a = source.find_vertex(edge->first);
            const auto* b = source.find_vertex(edge->second);
            if (!a || !b) return Result::failure(invalid("bevel UV source endpoints are missing"));
            auto mapped = bevel_strip_chart(after, receipt, (b->position - a->position).length(), segments);
            if (!mapped) return Result::failure(mapped.error());
            chart = std::move(mapped).value();
            expected_uv_corners = chart.size();
            std::map<geometry::HalfEdgeId, geometry::FaceId> face_of;
            for (const auto& side : target_topology.value().half_edges) face_of.emplace(side.id, side.face);
            for (const auto& side : target_topology.value().edges) {
                if (!side.second_half_edge) return Result::failure(invalid("bevel UV island needs a closed strip"));
                const auto island = [&](geometry::HalfEdgeId half) -> std::size_t {
                    const auto face = face_of.at(half);
                    const auto found = std::lower_bound(receipt.created_faces.begin(), receipt.created_faces.end(), face);
                    if (found == receipt.created_faces.end() || *found != face) return 0U;
                    const auto index = static_cast<std::size_t>(found - receipt.created_faces.begin());
                    return index < segments ? 1U : index - segments + 2U;
                };
                if (island(side.first_half_edge) == island(*side.second_half_edge)) continue;
                const auto slot = find_index(destination.value(), edge_domain, side.id.value);
                if (!slot) return Result::failure(invalid("bevel UV boundary is missing"));
                strip_seam_slots.push_back(*slot);
            }
        }
        std::map<std::pair<std::uint64_t, std::uint64_t>, std::size_t> corner_by_face_vertex;
        for (const auto& corner : source_topology.value().corners) {
            const auto found = std::lower_bound(old_corners.begin(), old_corners.end(), corner.id.value);
            if (found == old_corners.end() || *found != corner.id.value ||
                !corner_by_face_vertex.emplace(std::make_pair(corner.face.value, corner.vertex.value),
                    static_cast<std::size_t>(std::distance(old_corners.begin(), found))).second)
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel source corner identity is ambiguous"));
        }
        std::vector<std::uint64_t> created_corners;
        std::set_difference(new_corners.begin(), new_corners.end(), old_corners.begin(), old_corners.end(),
                            std::back_inserter(created_corners));
        if (created_corners.size() != receipt.created_corners.size())
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel corner receipt is incomplete"));
        for (std::size_t i = 0U; i < created_corners.size(); ++i)
            if (created_corners[i] != receipt.created_corners[i].value)
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel corner receipt identity mismatch"));
        corner_groups.resize(new_corners.size());
        corner_weights.resize(new_corners.size());
        std::size_t source_count = 0U;
        constexpr std::size_t kMaxBevelCornerSources = 1'000'000U;
        for (const auto& corner : target_topology.value().corners) {
            const auto target = std::lower_bound(new_corners.begin(), new_corners.end(), corner.id.value);
            if (target == new_corners.end() || *target != corner.id.value)
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel destination corner is missing"));
            const auto target_index = static_cast<std::size_t>(std::distance(new_corners.begin(), target));
            auto& target_mapping = mappings[target_index];
            if (!target_mapping.empty()) {
                corner_groups[target_index].push_back(target_mapping);
                corner_weights[target_index] = {1.0};
                continue;
            }
            const auto face = std::lower_bound(new_faces.begin(), new_faces.end(), corner.face.value);
            const auto vertex = std::lower_bound(new_ids.begin(), new_ids.end(), corner.vertex.value);
            if (face == new_faces.end() || *face != corner.face.value || vertex == new_ids.end() || *vertex != corner.vertex.value)
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel corner owner is missing"));
            const auto face_index = static_cast<std::size_t>(std::distance(new_faces.begin(), face));
            const auto vertex_index = static_cast<std::size_t>(std::distance(new_ids.begin(), vertex));
            const auto& vertex_mapping = vertices[vertex_index];
            const bool weighted = !vertex_weights[vertex_index].empty();
            if (face_mappings[face_index].empty() || vertex_mapping.empty())
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel corner lineage is incomplete"));
            if (isolate_strip_uv) {
                const auto projected = chart.find({corner.face, corner.vertex});
                if (projected != chart.end()) {
                    strip_uv.emplace(target_index, projected->second);
                } else {
                    if (std::any_of(vertex_mapping.begin(), vertex_mapping.end(),
                            [&](std::size_t index) { return index >= old_ids.size(); }))
                        return Result::failure(invalid("bevel UV source vertex index is invalid"));
                    std::vector<double> weights = vertex_weights[vertex_index];
                    if (weights.empty() && vertex_mapping.size() == 3U) {
                        const auto* point = after.find_vertex(corner.vertex);
                        std::array<core::Vec3d, 3U> points;
                        for (std::size_t i = 0U; i < points.size(); ++i) {
                            const auto* parent = source.find_vertex(geometry::VertexId{old_ids[vertex_mapping[i]]});
                            if (!parent) return Result::failure(invalid("bevel UV parent vertex is missing"));
                            points[i] = parent->position;
                        }
                        if (!point) return Result::failure(invalid("bevel UV destination vertex is missing"));
                        const auto proved = bevel_uv_triangle_weights(point->position, points);
                        if (proved) weights.assign(proved->begin(), proved->end());
                    }
                    if (weights.size() != vertex_mapping.size())
                        return Result::failure(invalid("bevel cannot preserve neighboring UVs without local weights"));
                    auto& contributors = retained_uv[target_index];
                    for (std::size_t i = 0U; i < weights.size(); ++i) {
                        const auto found = corner_by_face_vertex.find({corner.face.value, old_ids[vertex_mapping[i]]});
                        if (found == corner_by_face_vertex.end())
                            return Result::failure(invalid("bevel UV source is outside its original face chart"));
                        contributors.emplace_back(found->second, weights[i]);
                    }
                }
            }
            for (std::size_t v = 0U; v < vertex_mapping.size(); ++v) {
                if (vertex_mapping[v] >= old_ids.size())
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel corner vertex source is invalid"));
                std::vector<std::size_t> group;
                for (const auto f : face_mappings[face_index]) {
                    if (f >= old_faces.size())
                        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel corner face source is invalid"));
                    const auto found = corner_by_face_vertex.find({old_faces[f], old_ids[vertex_mapping[v]]});
                    if (found != corner_by_face_vertex.end()) group.push_back(found->second);
                }
                if (group.empty() || group.size() > kMaxBevelCornerSources - source_count)
                    return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                        core::ErrorCode::unsupported, "bevel corner sources are incomplete or exceed their budget"));
                source_count += group.size();
                target_mapping.insert(target_mapping.end(), group.begin(), group.end());
                if (weighted) {
                    const double weight = vertex_weights[vertex_index][v] / static_cast<double>(group.size());
                    corner_weights[target_index].insert(corner_weights[target_index].end(), group.size(), weight);
                }
                corner_groups[target_index].push_back(std::move(group));
            }
        }
    }
    if (isolate_strip_uv && (strip_uv.size() != expected_uv_corners || strip_seam_slots.empty()))
        return Result::failure(invalid("bevel UV chart did not cover the whole strip"));
    bool reset_generated_sharp = false;
    for (const auto& [id, layer] : source_attributes.layers()) {
        if (layer.descriptor.type == attributes::AttributeType::vertex_id) {
            for (const auto& value : layer.values) {
                const auto referenced = std::get<std::uint64_t>(value);
                if (referenced != 0U && (source.find_vertex(geometry::VertexId{referenced}) == nullptr ||
                                         after.find_vertex(geometry::VertexId{referenced}) == nullptr))
                    return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                        core::ErrorCode::unsupported, "bevel cannot preserve a missing or removed vertex reference"));
            }
        }
        if (layer.descriptor.domain == face_domain || layer.descriptor.domain == edge_domain) {
            if (&layer == material_layer) continue;
            const bool edge_layer = layer.descriptor.domain == edge_domain;
            const bool sharp_flags = edge_layer && id == geometry::kEdgeSharpLayerId &&
                layer.descriptor.type == attributes::AttributeType::boolean;
            if (closed_edge_flag(layer)) {
                for (const auto edge : receipt.removed_edges) {
                    if (shortened_edge_parents.contains(edge)) continue;
                    const auto slot = find_index(before.value(), edge_domain, edge.value);
                    if (!slot || *slot >= layer.values.size())
                        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("closed bevel removed edge is missing"));
                    if (std::get<bool>(layer.values[*slot]) &&
                        !((sharp_flags || isolate_strip_uv) && source_edge && edge == *source_edge))
                        return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                            core::ErrorCode::unsupported, "closed bevel would discard a marked support edge"));
                }
                continue;
            }
            const auto& mappings = provenance.value().source_indices.at(layer.descriptor.domain);
            for (const auto& sources : mappings) {
                if (sources.empty() || sources.front() >= layer.values.size())
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel edge or face attribute lineage is incomplete"));
                for (const auto index : sources) {
                    if (index >= layer.values.size())
                        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel attribute source is out of bounds"));
                    if (same_attribute_value(layer.descriptor.type, layer.values[sources.front()], layer.values[index])) continue;
                    if (!sharp_flags)
                        return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                            core::ErrorCode::unsupported, edge_layer ? "bevel support edge attributes disagree" :
                                                                     "bevel incident face attributes disagree"));
                    reset_generated_sharp = true;
                }
            }
            if (sharp_flags && reset_generated_sharp) {
                // Mixed marks were previously refused. Permit smooth generated
                // edges only when every existing marked edge retains its ID.
                for (const auto edge : receipt.removed_edges) {
                    const auto slot = find_index(before.value(), edge_domain, edge.value);
                    if (!slot || *slot >= layer.values.size())
                        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel removed edge is missing from its source layer"));
                    if (std::get<bool>(layer.values[*slot]))
                        return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                            core::ErrorCode::unsupported, "bevel cannot remove an authored sharp edge from mixed support"));
                }
            }
            continue;
        }
        if (layer.descriptor.domain == corner_domain) {
            if (isolated_uv_layer(id)) continue;
            const auto& mappings = provenance.value().source_indices.at(corner_domain);
            for (std::size_t index = 0U; index < mappings.size(); ++index) {
                const auto& sources = mappings[index];
                if (sources.empty() || sources.front() >= layer.values.size() || corner_groups[index].empty())
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel corner attribute lineage is incomplete"));
                for (const auto& group : corner_groups[index]) {
                    if (group.empty() || group.front() >= layer.values.size())
                        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel corner group is invalid"));
                    for (const auto source_index : group)
                        if (source_index >= layer.values.size() ||
                            !same_attribute_value(layer.descriptor.type, layer.values[group.front()], layer.values[source_index]))
                            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                                core::ErrorCode::unsupported, "bevel corner sources disagree across a boundary"));
                }
                const auto& first = layer.values[sources.front()];
                const bool unanimous = std::all_of(sources.begin(), sources.end(), [&](std::size_t source_index) {
                    return same_attribute_value(layer.descriptor.type, first, layer.values[source_index]);
                });
                if (!unanimous && (!supports_interpolation(layer.descriptor.type) || corner_weights[index].empty()))
                    return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                        core::ErrorCode::unsupported, "bevel corner values need agreement or proven interpolation weights"));
            }
            continue;
        }
        if (layer.descriptor.domain != domain) continue;
        for (std::size_t destination_index = 0U; destination_index < vertices.size(); ++destination_index) {
            const auto& sources = vertices[destination_index];
            if (sources.empty() || sources.front() >= layer.values.size())
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel vertex attribute lineage is incomplete"));
            bool unanimous = true;
            for (const auto index : sources) {
                if (index >= layer.values.size())
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel attribute source is out of bounds"));
                unanimous = unanimous && same_attribute_value(layer.descriptor.type, layer.values[sources.front()], layer.values[index]);
            }
            if (!unanimous && (!supports_interpolation(layer.descriptor.type) || vertex_weights[destination_index].empty()))
                return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                    core::ErrorCode::unsupported, "bevel attribute needs unanimous contributors or proven interpolation weights"));
        }
    }
    const auto vertex_sources = vertices;
    const auto corner_sources = has_corner_layers
        ? provenance.value().source_indices.at(corner_domain) : std::vector<std::vector<std::size_t>>{};
    for (auto it = provenance.value().source_indices.begin(); it != provenance.value().source_indices.end();) {
        if (!source_attributes.domain_count(it->first).has_value()) it = provenance.value().source_indices.erase(it);
        else ++it;
    }
    for (const auto& [source_domain, count] : source_attributes.domain_counts()) {
        if (source_domain == attributes::AttributeDomain::object) {
            if (count > 1U) return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel object domain exceeds one value"));
            provenance.value().source_indices.insert_or_assign(source_domain,
                count == 1U ? std::vector<std::vector<std::size_t>>{{0U}} : std::vector<std::vector<std::size_t>>{});
        } else if (!provenance.value().source_indices.contains(source_domain)) {
            if (count != 0U) return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel has an unsupported attribute domain"));
            provenance.value().source_indices.emplace(source_domain, std::vector<std::vector<std::size_t>>{});
        }
    }
    if (source_attributes.domain_count(domain).has_value()) {
        provenance.value().source_weights.emplace(domain, vertex_weights);
    }
    if (has_corner_layers) provenance.value().source_weights.emplace(corner_domain, corner_weights);
    if (auto valid = provenance.value().validate(source_attributes); !valid)
        return core::Result<geometry::TopologyEditReceipt>::failure(valid.error());
    std::map<attributes::AttributeDomain, std::size_t> destination_counts;
    for (const auto& [mapped_domain, mappings] : provenance.value().source_indices)
        destination_counts.emplace(mapped_domain, mappings.size());
    attributes::AttributeSet transferred(std::move(destination_counts));
    // Each layer gets its own weights so unanimous values remain bit-for-bit
    // copies, even when another layer requires interpolation at that vertex.
    for (const auto& [id, layer] : source_attributes.layers()) {
        attributes::AttributeSet single_layer(source_attributes.domain_counts());
        if (auto added = single_layer.add_layer(layer); !added)
            return core::Result<geometry::TopologyEditReceipt>::failure(added.error());
        auto layer_provenance = provenance.value();
        attributes::AttributeTransferPolicy policy;
        policy.default_mode = attributes::TransferMode::duplicate;
        if (closed_edge_flag(layer)) {
            auto& reset = layer_provenance.invalidated_destinations[edge_domain];
            reset.insert(derived_edge_slots.begin(), derived_edge_slots.end());
        }
        if (reset_generated_sharp && id == geometry::kEdgeSharpLayerId) {
            for (const auto edge : receipt.created_edges) {
                const auto slot = find_index(destination.value(), edge_domain, edge.value);
                if (!slot)
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel generated edge is missing from its destination layer"));
                layer_provenance.invalidated_destinations[edge_domain].insert(*slot);
            }
        }
        if (!isolated_uv_layer(id) && (layer.descriptor.domain == domain || layer.descriptor.domain == corner_domain) &&
            supports_interpolation(layer.descriptor.type)) {
            policy.default_mode = attributes::TransferMode::interpolate;
            const auto& layer_sources = layer.descriptor.domain == domain ? vertex_sources : corner_sources;
            auto& layer_weights = layer_provenance.source_weights.at(layer.descriptor.domain);
            for (std::size_t index = 0U; index < layer_sources.size(); ++index) {
                const auto& sources = layer_sources[index];
                const auto& first = layer.values[sources.front()];
                const bool unanimous = std::all_of(sources.begin(), sources.end(), [&](std::size_t source_index) {
                    return same_attribute_value(layer.descriptor.type, first, layer.values[source_index]);
                });
                if (unanimous) {
                    layer_weights[index].assign(sources.size(), 0.0);
                    layer_weights[index].front() = 1.0;
                }
            }
        }
        auto single = attributes::transfer(single_layer, std::move(layer_provenance), policy);
        if (!single) return core::Result<geometry::TopologyEditReceipt>::failure(single.error());
        const auto* output = single.value().find(id);
        if (output == nullptr) return core::Result<geometry::TopologyEditReceipt>::failure(invalid("bevel transferred layer is missing"));
        auto restored = *output;
        if (&layer == material_layer) {
            for (const auto face : receipt.created_faces) {
                const auto slot = find_index(destination.value(), face_domain, face.value);
                if (!slot || *slot >= restored.values.size())
                    return Result::failure(invalid("the bevel face is missing from its material region layer"));
                restored.values[*slot] = *material_region;
            }
        }
        if (isolated_uv_layer(id)) {
            double max_v = -1.0;
            for (const auto& value : layer.values) max_v = std::max(max_v, std::get<core::Vec2d>(value).y);
            const double next_row = std::floor(max_v) + 1.0;
            const double last_row = next_row + static_cast<double>(receipt.created_faces.size() - segments);
            if (!std::isfinite(last_row) || next_row <= max_v || last_row + 0.02 == last_row ||
                last_row + 0.98 >= last_row + 1.0)
                return Result::failure(invalid("bevel UV island has no representable empty tile"));
            for (const auto& [slot, uv] : strip_uv)
                restored.values.at(slot) = uv + core::Vec2d{0.0, next_row};
            for (const auto& [slot, contributors] : retained_uv) {
                core::Vec2d uv{};
                for (const auto& [parent, weight] : contributors)
                    uv = uv + std::get<core::Vec2d>(layer.values.at(parent)) * weight;
                if (!uv.finite()) return Result::failure(invalid("bevel UV interpolation is non-finite"));
                restored.values.at(slot) = uv;
            }
        } else if ((layer.descriptor.domain == domain || layer.descriptor.domain == corner_domain) &&
            supports_interpolation(layer.descriptor.type)) {
            const auto& layer_sources = layer.descriptor.domain == domain ? vertex_sources : corner_sources;
            for (std::size_t index = 0U; index < layer_sources.size(); ++index) {
                const auto& sources = layer_sources[index];
                const auto& first = layer.values[sources.front()];
                if (std::all_of(sources.begin(), sources.end(), [&](std::size_t source_index) {
                        return same_attribute_value(layer.descriptor.type, first, layer.values[source_index]);
                    })) restored.values[index] = first;
            }
        }
        if (auto added = transferred.add_layer(std::move(restored)); !added)
            return core::Result<geometry::TopologyEditReceipt>::failure(added.error());
    }
    if (isolate_strip_uv) {
        const auto edge_count = destination.value().element_ids.at(edge_domain).size();
        if (!transferred.domain_count(edge_domain)) {
            if (auto counted = transferred.set_domain_count(edge_domain, edge_count); !counted)
                return Result::failure(counted.error());
        }
        for (const auto& [set_id, descriptor] : source_uv_sets.descriptors()) {
            static_cast<void>(descriptor);
            const auto seam_id = attributes::uv_seam_attribute_id(set_id);
            const auto* existing = transferred.find(seam_id);
            auto seam = existing ? *existing : attributes::AttributeLayer{
                {seam_id, edge_domain, attributes::AttributeType::boolean},
                std::vector<attributes::AttributeValue>(edge_count, false)};
            for (const auto slot : strip_seam_slots) seam.values.at(slot) = true;
            if (existing) {
                if (auto removed = transferred.remove_layer(seam_id); !removed) return Result::failure(removed.error());
            }
            if (auto added = transferred.add_layer(std::move(seam)); !added) return Result::failure(added.error());
        }
    }
    if (auto set = after.set_attribute_payload(std::move(transferred), source_uv_sets); !set)
        return core::Result<geometry::TopologyEditReceipt>::failure(set.error());
    receipt.revision_before = mesh.revision();
    receipt.revision_after = after.revision();
    if (auto valid = receipt.validate(); !valid)
        return core::Result<geometry::TopologyEditReceipt>::failure(valid.error());
    mesh = std::move(after);
    return core::Result<geometry::TopologyEditReceipt>::success(std::move(receipt));
}

core::Result<geometry::TopologyEditReceipt> bevel_edge_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::EdgeId edge, double width, std::uint32_t segments, double profile,
    bool close_ends, std::optional<std::uint32_t> material_region, bool isolate_strip_uv) {
    return bevel_with_vertex_attributes(mesh, edge, std::nullopt, close_ends, material_region, isolate_strip_uv, segments,
                                       [=](geometry::EditableMesh& candidate) {
        return candidate.bevel_edge(edge, width, segments, profile, close_ends);
    });
}

core::Result<geometry::TopologyEditReceipt> bevel_vertex_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::VertexId vertex, double width, std::uint32_t segments, double profile,
    bool fit_cap_plane) {
    return bevel_with_vertex_attributes(mesh, std::nullopt, vertex, false, std::nullopt, false, segments,
                                       [=](geometry::EditableMesh& candidate) {
        return candidate.bevel_vertex(vertex, width, segments, profile, fit_cap_plane);
    });
}

core::Result<geometry::TopologyEditReceipt> inset_face_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::FaceId face, double distance,
    geometry::InsetEdgeTransferPolicy edge_policy) {
    if (edge_policy != geometry::InsetEdgeTransferPolicy::refuse &&
        edge_policy != geometry::InsetEdgeTransferPolicy::uniform_boundary &&
        edge_policy != geometry::InsetEdgeTransferPolicy::boundary_ring_spokes_default) {
        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("face inset edge policy is invalid"));
    }
    return interpolate_topology_attributes(mesh,
        [face, distance](geometry::EditableMesh& candidate) { return candidate.inset_face(face, distance); },
        "face inset", FaceGeneratedGeometry::none, true, face, edge_policy);
}

struct ExtrusionDefaultDestinations {
    std::set<geometry::EdgeId> vertical_edges;
    std::set<geometry::CornerId> side_corners;
    std::map<geometry::CornerId, core::Vec2d> projected_side_uv;
    // Boundary, cap and vertical edges delimit the reset side surfaces.
    std::set<geometry::EdgeId> side_boundary_edges;
};

static core::Result<ExtrusionDefaultDestinations> map_extrusion_cap_and_sides(
    const geometry::EditableMesh& source, const geometry::EditableMesh& destination,
    geometry::FaceId face, geometry::TopologyEditReceipt& receipt, std::optional<double> uv_height, double uv_scale) {
    const auto failure = [] { return core::Result<ExtrusionDefaultDestinations>::failure(core::Diagnostic(
        core::ErrorCode::validation_failed, "extrusion cap/side correspondence is incomplete or ambiguous")); };
    const auto* original = source.find_face(face);
    const auto before = source.topology();
    const auto after = destination.topology();
    if (!original || !before || !after) return failure();
    const auto& vertices = original->vertices;
    const std::size_t n = vertices.size();
    if (n < 3U || n > 64U || receipt.created_vertices.size() != n ||
        receipt.created_edges.size() != n * 2U || receipt.created_faces.size() != n + 1U) return failure();
    const auto pair = [](geometry::VertexId a, geometry::VertexId b) {
        return a < b ? std::make_pair(a, b) : std::make_pair(b, a);
    };
    std::map<geometry::VertexId, std::size_t> boundary;
    std::map<std::pair<geometry::VertexId, geometry::VertexId>, geometry::EdgeId> edge_by_vertices;
    for (const auto& edge : before.value().edges)
        if (!edge_by_vertices.emplace(pair(edge.first, edge.second), edge.id).second) return failure();
    std::vector<geometry::EdgeId> boundary_edges;
    for (std::size_t i = 0U; i < n; ++i) {
        if (!boundary.emplace(vertices[i], i).second) return failure();
        const auto found = edge_by_vertices.find(pair(vertices[i], vertices[(i + 1U) % n]));
        if (found == edge_by_vertices.end()) return failure();
        boundary_edges.push_back(found->second);
    }
    std::map<geometry::VertexId, std::size_t> cap_vertex;
    std::set<std::size_t> mapped;
    for (const auto created : receipt.created_vertices) {
        const auto origin = receipt.vertex_origins.find(created);
        if (origin == receipt.vertex_origins.end() || origin->second.kind != geometry::OriginKind::duplicated_from ||
            origin->second.source_ids.size() != 1U) return failure();
        const auto source_vertex = boundary.find(geometry::VertexId{origin->second.source_ids.front()});
        if (source_vertex == boundary.end() || !cap_vertex.emplace(created, source_vertex->second).second ||
            !mapped.insert(source_vertex->second).second) return failure();
    }
    if (cap_vertex.size() != n) return failure();
    std::set<geometry::FaceId> sides;
    std::set<std::size_t> side_indices;
    std::map<geometry::FaceId, std::size_t> side_index_by_face;
    std::optional<geometry::FaceId> cap;
    for (const auto created : receipt.created_faces) {
        const auto* generated = destination.find_face(created);
        if (!generated) return failure();
        if (generated->vertices.size() == n && std::all_of(generated->vertices.begin(), generated->vertices.end(),
                [&](const auto v) { return cap_vertex.contains(v); })) {
            if (cap) return failure();
            for (std::size_t i = 0U; i < n; ++i)
                if (cap_vertex.at(generated->vertices[i]) != i) return failure();
            cap = created;
        } else {
            if (generated->vertices.size() != 4U) return failure();
            const auto a = boundary.find(generated->vertices[0]);
            const auto b = boundary.find(generated->vertices[1]);
            const auto c = cap_vertex.find(generated->vertices[2]);
            const auto d = cap_vertex.find(generated->vertices[3]);
            if (a == boundary.end() || b == boundary.end() || c == cap_vertex.end() || d == cap_vertex.end() ||
                b->second != (a->second + 1U) % n || c->second != b->second || d->second != a->second ||
                !side_indices.insert(a->second).second || !sides.insert(created).second) return failure();
            side_index_by_face.emplace(created, a->second);
        }
    }
    if (!cap || sides.size() != n) return failure();
    ExtrusionDefaultDestinations defaults;
    defaults.side_boundary_edges.insert(boundary_edges.begin(), boundary_edges.end());
    const std::set<geometry::EdgeId> created_edges(receipt.created_edges.begin(), receipt.created_edges.end());
    if (created_edges.size() != 2U * n) return failure();
    std::set<std::size_t> cap_edges, vertical_indices;
    for (const auto& edge : after.value().edges) {
        if (!created_edges.contains(edge.id)) continue;
        const auto ca = cap_vertex.find(edge.first), cb = cap_vertex.find(edge.second);
        if (ca != cap_vertex.end() && cb != cap_vertex.end()) {
            const auto a = ca->second, b = cb->second;
            const auto index = (a + 1U) % n == b ? a : (b + 1U) % n == a ? b : n;
            if (index == n || !cap_edges.insert(index).second) return failure();
            receipt.edge_origins.insert_or_assign(edge.id, geometry::ElementOrigin{
                geometry::OriginKind::generated_from_edge, {boundary_edges[index].value}});
            defaults.side_boundary_edges.insert(edge.id);
        } else {
            const auto outer = ca != cap_vertex.end() ? boundary.find(edge.second) : boundary.find(edge.first);
            const auto inner = ca != cap_vertex.end() ? ca : cb;
            if (outer == boundary.end() || inner == cap_vertex.end() || outer->second != inner->second ||
                !vertical_indices.insert(outer->second).second) return failure();
            const auto i = outer->second;
            std::vector<std::uint64_t> origins{boundary_edges[(i + n - 1U) % n].value, boundary_edges[i].value};
            std::sort(origins.begin(), origins.end());
            if (origins[0] == origins[1] || !defaults.vertical_edges.insert(edge.id).second) return failure();
            defaults.side_boundary_edges.insert(edge.id);
            receipt.edge_origins.insert_or_assign(edge.id,
                geometry::ElementOrigin{geometry::OriginKind::generated_from_edge, std::move(origins)});
        }
    }
    if (cap_edges.size() != n || defaults.vertical_edges.size() != n ||
        defaults.side_boundary_edges.size() != 3U * n) return failure();
    std::map<geometry::VertexId, geometry::CornerId> source_corners;
    for (const auto& corner : before.value().corners)
        if (corner.face == face && !source_corners.emplace(corner.vertex, corner.id).second) return failure();
    if (source_corners.size() != n) return failure();
    for (const auto& corner : after.value().corners) {
        if (corner.face != *cap && !sides.contains(corner.face)) continue;
        const auto inner = cap_vertex.find(corner.vertex);
        const auto outer = boundary.find(corner.vertex);
        if (inner == cap_vertex.end() && outer == boundary.end()) return failure();
        const auto index = inner != cap_vertex.end() ? inner->second : outer->second;
        const auto source_corner = source_corners.find(vertices[index]);
        if (source_corner == source_corners.end()) return failure();
        receipt.corner_origins.insert_or_assign(corner.id, geometry::ElementOrigin{
            geometry::OriginKind::duplicated_from, {source_corner->second.value}});
        if (sides.contains(corner.face)) {
            defaults.side_corners.insert(corner.id);
            if (uv_height) {
                const auto side = side_index_by_face.find(corner.face);
                if (side == side_index_by_face.end() || !std::isfinite(*uv_height) || *uv_height <= 0.0) return failure();
                const auto first = source.find_vertex(vertices[side->second]);
                const auto second = source.find_vertex(vertices[(side->second + 1U) % n]);
                if (!first || !second) return failure();
                const double length = (second->position - first->position).length();
                if (!std::isfinite(length) || length <= 0.0 ||
                    (index != side->second && index != (side->second + 1U) % n)) return failure();
                const double width_uv = length * uv_scale, height_uv = *uv_height * uv_scale;
                if (!std::isfinite(width_uv) || !std::isfinite(height_uv) || width_uv <= 0.0 || height_uv <= 0.0)
                    return failure();
                const core::Vec2d uv{index == side->second ? 0.0 : width_uv,
                                     inner != cap_vertex.end() ? height_uv : 0.0};
                if (!uv.finite() || !defaults.projected_side_uv.emplace(corner.id, uv).second) return failure();
            }
        }
    }
    if (defaults.side_corners.size() != n * 4U) return failure();
    if (uv_height && defaults.projected_side_uv.size() != defaults.side_corners.size()) return failure();
    return core::Result<ExtrusionDefaultDestinations>::success(std::move(defaults));
}

core::Result<geometry::TopologyEditReceipt> extrude_face_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::FaceId face, double distance,
    geometry::ExtrusionAttributePolicy attribute_policy, double uv_scale) {
    if (attribute_policy != geometry::ExtrusionAttributePolicy::refuse &&
        attribute_policy != geometry::ExtrusionAttributePolicy::cap_source_sides_default &&
        attribute_policy != geometry::ExtrusionAttributePolicy::cap_source_sides_default_mark_seams &&
        attribute_policy != geometry::ExtrusionAttributePolicy::cap_source_sides_project_uv_mark_seams)
        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("face extrusion attribute policy is invalid"));
    if (!std::isfinite(uv_scale) || uv_scale < geometry::kMinExtrusionUvScale ||
        uv_scale > geometry::kMaxExtrusionUvScale ||
        (attribute_policy != geometry::ExtrusionAttributePolicy::cap_source_sides_project_uv_mark_seams && uv_scale != 1.0))
        return core::Result<geometry::TopologyEditReceipt>::failure(invalid("face extrusion UV scale is invalid for its policy"));
    if (attribute_policy == geometry::ExtrusionAttributePolicy::cap_source_sides_project_uv_mark_seams &&
        mesh.uv_sets().descriptors().empty())
        return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
            core::ErrorCode::unsupported, "side UV projection requires at least one existing UV set"));
    geometry::EditableMesh after = mesh;
    if (!mesh.has_attribute_payload()) {
        auto result = after.extrude_face_with_receipt(face, distance);
        if (!result) return core::Result<geometry::TopologyEditReceipt>::failure(result.error());
        if (attribute_policy != geometry::ExtrusionAttributePolicy::refuse) {
            auto mapped = map_extrusion_cap_and_sides(mesh, after, face, result.value(),
                attribute_policy == geometry::ExtrusionAttributePolicy::cap_source_sides_project_uv_mark_seams
                    ? std::optional<double>{distance} : std::nullopt, uv_scale);
            if (!mapped) return core::Result<geometry::TopologyEditReceipt>::failure(mapped.error());
            if (auto valid = result.value().validate(); !valid)
                return core::Result<geometry::TopologyEditReceipt>::failure(valid.error());
        }
        mesh = std::move(after);
        return core::Result<geometry::TopologyEditReceipt>::success(std::move(result.value()));
    }
    const attributes::AttributeSet source_attributes = mesh.attributes();
    const attributes::UvSetTable source_uv_sets = mesh.uv_sets();
    if (auto valid = source_attributes.validate(); !valid)
        return core::Result<geometry::TopologyEditReceipt>::failure(valid.error());
    if (attribute_policy == geometry::ExtrusionAttributePolicy::cap_source_sides_default_mark_seams ||
        attribute_policy == geometry::ExtrusionAttributePolicy::cap_source_sides_project_uv_mark_seams) {
        if (auto valid = source_uv_sets.validate(source_attributes); !valid)
            return core::Result<geometry::TopologyEditReceipt>::failure(valid.error());
    }
    for (const auto& [id, layer] : source_attributes.layers()) {
        static_cast<void>(id);
        if (attribute_policy == geometry::ExtrusionAttributePolicy::refuse &&
            (layer.descriptor.domain == attributes::AttributeDomain::edge ||
             layer.descriptor.domain == attributes::AttributeDomain::corner)) {
            return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                core::ErrorCode::unsupported,
                "face extrusion requires an explicit side-edge and corner attribute policy"));
        }
    }
    if (auto cleared = after.clear_attribute_payload(); !cleared) {
        return core::Result<geometry::TopologyEditReceipt>::failure(cleared.error());
    }
    const geometry::EditableMesh geometry_source = after;
    auto extruded = after.extrude_face_with_receipt(face, distance);
    if (!extruded) return core::Result<geometry::TopologyEditReceipt>::failure(extruded.error());
    auto receipt = std::move(extruded.value());
    ExtrusionDefaultDestinations defaults;
    if (attribute_policy != geometry::ExtrusionAttributePolicy::refuse) {
        auto mapped = map_extrusion_cap_and_sides(geometry_source, after, face, receipt,
            attribute_policy == geometry::ExtrusionAttributePolicy::cap_source_sides_project_uv_mark_seams
                ? std::optional<double>{distance} : std::nullopt, uv_scale);
        if (!mapped) return core::Result<geometry::TopologyEditReceipt>::failure(mapped.error());
        defaults = std::move(mapped.value());
    }
    // Transfer never reads vertical-edge source values: these destinations are
    // explicitly invalidated below. Keep both contributors in the real receipt.
    auto transfer_receipt = receipt;
    for (const auto edge : defaults.vertical_edges) {
        auto found = transfer_receipt.edge_origins.find(edge);
        if (found == transfer_receipt.edge_origins.end() || found->second.source_ids.size() != 2U)
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("extrusion vertical edge provenance is incomplete"));
        found->second.source_ids.resize(1U);
    }
    auto provenance = provenance_from_receipt(geometry_source, after, transfer_receipt);
    if (!provenance) return core::Result<geometry::TopologyEditReceipt>::failure(provenance.error());
    attributes::AttributeTransferPolicy policy;
    policy.default_mode = attributes::TransferMode::preserve;
    if (auto configured = configure_merge_attribute_transfer(source_attributes, provenance.value(), policy);
        !configured) return core::Result<geometry::TopologyEditReceipt>::failure(configured.error());
    if (attribute_policy != geometry::ExtrusionAttributePolicy::refuse) {
        const auto snapshot = stable_topology_snapshot(after);
        if (!snapshot) return core::Result<geometry::TopologyEditReceipt>::failure(snapshot.error());
        const auto mark_defaults = [&](attributes::AttributeDomain domain, const auto& elements) -> core::Result<void> {
            if (!source_attributes.domain_count(domain).has_value()) return core::Result<void>::success();
            const auto found = snapshot.value().element_ids.find(domain);
            if (found == snapshot.value().element_ids.end()) return core::Result<void>::failure(invalid("extrusion destination identities are unavailable"));
            for (const auto element : elements) {
                const auto id = std::lower_bound(found->second.begin(), found->second.end(), element.value);
                if (id == found->second.end() || *id != element.value)
                    return core::Result<void>::failure(invalid("extrusion default destination is missing"));
                provenance.value().invalidated_destinations[domain].insert(
                    static_cast<std::size_t>(std::distance(found->second.begin(), id)));
            }
            return core::Result<void>::success();
        };
        if (auto marked = mark_defaults(attributes::AttributeDomain::edge, defaults.vertical_edges); !marked)
            return core::Result<geometry::TopologyEditReceipt>::failure(marked.error());
        if (auto marked = mark_defaults(attributes::AttributeDomain::corner, defaults.side_corners); !marked)
            return core::Result<geometry::TopologyEditReceipt>::failure(marked.error());
        for (const auto& [id, layer] : source_attributes.layers()) {
            static_cast<void>(id);
            const auto domain = layer.descriptor.domain;
            if (layer.descriptor.type != attributes::AttributeType::vertex_id ||
                (domain != attributes::AttributeDomain::edge && domain != attributes::AttributeDomain::corner)) continue;
            const auto mappings = provenance.value().source_indices.find(domain);
            if (mappings == provenance.value().source_indices.end())
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("extrusion reference provenance is unavailable"));
            const auto invalidated = provenance.value().invalidated_destinations.find(domain);
            for (std::size_t index = 0U; index < mappings->second.size(); ++index) {
                if (invalidated != provenance.value().invalidated_destinations.end() && invalidated->second.contains(index)) continue;
                const auto& sources = mappings->second[index];
                if (sources.size() != 1U || sources.front() >= layer.values.size())
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("extrusion vertex reference provenance is ambiguous"));
                const auto reference = std::get<std::uint64_t>(layer.values[sources.front()]);
                if (reference != 0U && (!geometry_source.find_vertex(geometry::VertexId{reference}) ||
                                        !after.find_vertex(geometry::VertexId{reference})))
                    return core::Result<geometry::TopologyEditReceipt>::failure(core::Diagnostic(
                        core::ErrorCode::stale_data, "extrusion would retain a missing vertex reference"));
            }
        }
    }
    auto transferred = attributes::transfer(source_attributes, std::move(provenance.value()), policy);
    if (!transferred) return core::Result<geometry::TopologyEditReceipt>::failure(transferred.error());
    if ((attribute_policy == geometry::ExtrusionAttributePolicy::cap_source_sides_default_mark_seams ||
         attribute_policy == geometry::ExtrusionAttributePolicy::cap_source_sides_project_uv_mark_seams) &&
        !source_uv_sets.descriptors().empty()) {
        const auto snapshot = stable_topology_snapshot(after);
        if (!snapshot) return core::Result<geometry::TopologyEditReceipt>::failure(snapshot.error());
        const auto edge_ids = snapshot.value().element_ids.find(attributes::AttributeDomain::edge);
        if (edge_ids == snapshot.value().element_ids.end())
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("extrusion seam edge identities are unavailable"));
        for (const auto& [set_id, descriptor] : source_uv_sets.descriptors()) {
            static_cast<void>(descriptor);
            const auto seam_id = attributes::uv_seam_attribute_id(set_id);
            const auto* existing = transferred.value().find(seam_id);
            // An absent seam layer remains absent; no default layer is invented.
            if (!existing) continue;
            if (existing->descriptor.domain != attributes::AttributeDomain::edge ||
                existing->descriptor.type != attributes::AttributeType::boolean ||
                existing->values.size() != edge_ids->second.size())
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("extrusion UV seam layer is incompatible"));
            auto updated = *existing;
            for (const auto edge : defaults.side_boundary_edges) {
                const auto position = std::lower_bound(edge_ids->second.begin(), edge_ids->second.end(), edge.value);
                if (position == edge_ids->second.end() || *position != edge.value)
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("extrusion UV seam boundary is missing"));
                updated.values[static_cast<std::size_t>(std::distance(edge_ids->second.begin(), position))] = true;
            }
            if (auto removed = transferred.value().remove_layer(seam_id); !removed)
                return core::Result<geometry::TopologyEditReceipt>::failure(removed.error());
            if (auto added = transferred.value().add_layer(std::move(updated)); !added)
                return core::Result<geometry::TopologyEditReceipt>::failure(added.error());
        }
    }
    if (attribute_policy == geometry::ExtrusionAttributePolicy::cap_source_sides_project_uv_mark_seams) {
        const auto snapshot = stable_topology_snapshot(after);
        if (!snapshot) return core::Result<geometry::TopologyEditReceipt>::failure(snapshot.error());
        const auto corner_ids = snapshot.value().element_ids.find(attributes::AttributeDomain::corner);
        if (corner_ids == snapshot.value().element_ids.end() ||
            defaults.projected_side_uv.size() != defaults.side_corners.size())
            return core::Result<geometry::TopologyEditReceipt>::failure(invalid("extrusion side UV correspondence is incomplete"));
        for (const auto& [set_id, descriptor] : source_uv_sets.descriptors()) {
            static_cast<void>(set_id);
            const auto* existing = transferred.value().find(descriptor.layer_id);
            if (!existing || existing->descriptor.domain != attributes::AttributeDomain::corner ||
                existing->descriptor.type != attributes::AttributeType::vec2 ||
                existing->values.size() != corner_ids->second.size())
                return core::Result<geometry::TopologyEditReceipt>::failure(invalid("extrusion UV set layer is incompatible"));
            auto updated = *existing;
            for (const auto& [corner, uv] : defaults.projected_side_uv) {
                const auto position = std::lower_bound(corner_ids->second.begin(), corner_ids->second.end(), corner.value);
                if (position == corner_ids->second.end() || *position != corner.value || !uv.finite())
                    return core::Result<geometry::TopologyEditReceipt>::failure(invalid("extrusion projected UV corner is missing or invalid"));
                updated.values[static_cast<std::size_t>(std::distance(corner_ids->second.begin(), position))] = uv;
            }
            if (auto removed = transferred.value().remove_layer(descriptor.layer_id); !removed)
                return core::Result<geometry::TopologyEditReceipt>::failure(removed.error());
            if (auto added = transferred.value().add_layer(std::move(updated)); !added)
                return core::Result<geometry::TopologyEditReceipt>::failure(added.error());
        }
    }
    if (auto attached = after.set_attribute_payload(std::move(transferred.value()), source_uv_sets); !attached) {
        return core::Result<geometry::TopologyEditReceipt>::failure(attached.error());
    }
    receipt.revision_before = mesh.revision();
    receipt.revision_after = after.revision();
    if (auto valid = receipt.validate(); !valid) {
        return core::Result<geometry::TopologyEditReceipt>::failure(valid.error());
    }
    mesh = std::move(after);
    return core::Result<geometry::TopologyEditReceipt>::success(std::move(receipt));
}

} // namespace carto::mesh_attributes
