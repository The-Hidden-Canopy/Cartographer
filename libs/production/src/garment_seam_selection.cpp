#include <carto/production/garment_seam_selection.hpp>
#include <carto/production/garment_asset.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace carto::production {

bool garment_seam_matches_chains(const GarmentSeam& seam, const GarmentSeamChains& chains) noexcept {
    if (chains.vertices[0].size() < 2U || chains.vertices[0].size() != chains.vertices[1].size()) return false;
    const auto matches = [](const auto& actual, const auto& selected) {
        return actual.size() == selected.size() &&
            (std::equal(actual.begin(), actual.end(), selected.begin()) ||
             std::equal(actual.begin(), actual.end(), selected.rbegin()));
    };
    return (matches(seam.first_chain, chains.vertices[0]) && matches(seam.second_chain, chains.vertices[1])) ||
        (matches(seam.first_chain, chains.vertices[1]) && matches(seam.second_chain, chains.vertices[0]));
}

core::Result<GarmentSeamChains> garment_seam_chains_from_edges(
    const geometry::EditableMesh& mesh, std::span<const geometry::EdgeId> edges) {
    const auto fail = [](std::string message) {
        return core::Result<GarmentSeamChains>::failure(
            core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message)));
    };
    if (edges.size() < 2U || edges.size() > kMaxGarmentSeamSelectedEdges ||
        !std::is_sorted(edges.begin(), edges.end()) ||
        std::adjacent_find(edges.begin(), edges.end()) != edges.end())
        return fail("garment seam selection must contain bounded sorted unique edges");
    if (auto valid = mesh.validate(); !valid)
        return core::Result<GarmentSeamChains>::failure(valid.error().with_context("garment seam mesh"));

    std::map<geometry::VertexId, std::vector<geometry::VertexId>> adjacency;
    for (const auto edge_id : edges) {
        const auto* edge = mesh.find_edge(edge_id);
        if (!edge || edge->second_half_edge || !edge->first || !edge->second || edge->first == edge->second)
            return fail("garment seam selection contains a missing or non-boundary edge");
        adjacency[edge->first].push_back(edge->second);
        adjacency[edge->second].push_back(edge->first);
    }
    for (auto& [vertex, neighbors] : adjacency) {
        static_cast<void>(vertex);
        std::sort(neighbors.begin(), neighbors.end());
        if (neighbors.empty() || neighbors.size() > 2U ||
            std::adjacent_find(neighbors.begin(), neighbors.end()) != neighbors.end())
            return fail("garment seam selection branches or repeats a boundary connection");
    }

    GarmentSeamChains result;
    std::set<geometry::VertexId> visited;
    std::size_t count = 0U;
    for (const auto& [start, neighbors] : adjacency) {
        if (neighbors.size() != 1U || visited.contains(start)) continue;
        if (count == result.vertices.size()) return fail("garment seam selection has more than two chains");
        auto& chain = result.vertices[count++];
        std::optional<geometry::VertexId> previous;
        geometry::VertexId current = start;
        while (true) {
            if (!visited.insert(current).second) return fail("garment seam selection contains a cycle");
            chain.push_back(current);
            const auto& links = adjacency.at(current);
            std::optional<geometry::VertexId> next;
            for (const auto vertex : links) if (!previous || vertex != *previous) next = vertex;
            if (!next) break;
            previous = current;
            current = *next;
        }
    }
    if (count != 2U || visited.size() != adjacency.size() ||
        result.vertices[0].size() < 2U || result.vertices[0].size() != result.vertices[1].size())
        return fail("garment seam needs two open disjoint chains with equal vertex counts");
    return core::Result<GarmentSeamChains>::success(std::move(result));
}

core::Result<std::vector<geometry::EdgeId>> garment_seam_edges(
    const geometry::EditableMesh& mesh, const GarmentSeam& seam) {
    const auto fail = [](std::string message) {
        return core::Result<std::vector<geometry::EdgeId>>::failure(
            core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message)));
    };
    const std::size_t count = seam.first_chain.size();
    if (count < 2U || count != seam.second_chain.size() || count > kMaxGarmentSeamSelectedEdges / 2U + 1U)
        return fail("stored garment seam exceeds the supported boundary review limits");

    using EdgeVertices = std::pair<geometry::VertexId, geometry::VertexId>;
    std::set<EdgeVertices> pending;
    for (const auto* chain : {&seam.first_chain, &seam.second_chain}) {
        for (std::size_t index = 1U; index < count; ++index) {
            const auto [first, second] = std::minmax((*chain)[index - 1U], (*chain)[index]);
            if (!pending.emplace(first, second).second)
                return fail("stored garment seam repeats a boundary edge");
        }
    }
    std::vector<geometry::EdgeId> edges;
    edges.reserve(pending.size());
    for (const auto& edge : mesh.edges_sorted(mesh.edge_count())) {
        if (edge.second_half_edge.has_value()) continue;
        const auto [first, second] = std::minmax(edge.first, edge.second);
        if (pending.erase(EdgeVertices{first, second}) != 0U) edges.push_back(edge.id);
        if (pending.empty()) break;
    }
    if (!pending.empty()) return fail("stored garment seam lost a boundary edge");

    std::sort(edges.begin(), edges.end());
    const auto chains = garment_seam_chains_from_edges(mesh, edges);
    if (!chains) return core::Result<std::vector<geometry::EdgeId>>::failure(chains.error());
    if (!garment_seam_matches_chains(seam, chains.value()))
        return fail("stored garment seam does not resolve to the same two boundary chains");
    return core::Result<std::vector<geometry::EdgeId>>::success(std::move(edges));
}

} // namespace carto::production
