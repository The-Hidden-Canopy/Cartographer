#pragma once

#include <carto/geometry/mesh.hpp>

#include <functional>

namespace carto::geometry {

enum class MeshBooleanOperation { subtract, unite, intersect };

struct MeshSubtractOptions {
    core::Transform target_world{};
    core::Transform cutter_world{};
    std::uint32_t cut_material_region = 0U;
    // Optional UV projection for second-operand faces, in target-local space.
    std::function<core::Vec2d(core::Vec3d position, core::Vec3d normal)> project_cut_uv{};
};

// Surfaces contributed by the second operand take the selected target
// material region and projected target UVs. Its mesh remains untouched.
// When requested, first_operand_faces maps each result face (ID minus one)
// to its first-operand face ID. A zero ID denotes the second operand.
[[nodiscard]] core::Result<EditableMesh> boolean_mesh(
    const EditableMesh& target, const EditableMesh& second, MeshBooleanOperation operation,
    const MeshSubtractOptions& options = {}, std::vector<FaceId>* first_operand_faces = nullptr);

// Returns a new closed shell in target-local space. Operands must be
// outward-wound, non-self-intersecting solids. Refuses an empty or unchanged
// result and targets with attributes that lack a transfer rule.
[[nodiscard]] core::Result<EditableMesh> subtract_mesh(
    const EditableMesh& target, const EditableMesh& cutter, const MeshSubtractOptions& options = {});

} // namespace carto::geometry
