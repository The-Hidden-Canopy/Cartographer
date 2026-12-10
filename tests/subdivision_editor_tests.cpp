#include <carto/application/application.hpp>
#include <carto/attributes/set.hpp>
#include <carto/io/gltf_export.hpp>
#include <carto/io/gltf_scene_import.hpp>
#include <carto/journal/journal.hpp>
#include <carto/project/project.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <variant>

namespace {
using namespace carto;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

geometry::EditableMesh colored_quad(bool vertex_color) {
    geometry::EditableMesh mesh;
    check(static_cast<bool>(mesh.insert_bulk(
        {{geometry::VertexId{1},{0,0,0}}, {geometry::VertexId{2},{1,0,0}},
         {geometry::VertexId{3},{1,1,0}}, {geometry::VertexId{4},{0,1,0}}},
        {{geometry::FaceId{1},{geometry::VertexId{1},geometry::VertexId{2},geometry::VertexId{3},geometry::VertexId{4}}}})), "quad");
    const auto domain = vertex_color ? attributes::AttributeDomain::vertex : attributes::AttributeDomain::corner;
    attributes::AttributeSet layers({{domain, 4}});
    check(static_cast<bool>(layers.add_layer({{"gltf.color0", domain,
        attributes::AttributeType::color4}, {core::Vec4d{1,0,0,1},core::Vec4d{0,1,0,1},
        core::Vec4d{0,0,1,1},core::Vec4d{1,1,1,1}}})), "colors");
    check(static_cast<bool>(mesh.set_attribute_payload(std::move(layers), {})), "color payload");
    return mesh;
}

void workflow(const std::filesystem::path& path, bool vertex_color) {
    application::ApplicationSession session;
    const auto dispatch = [&](const auto& action) { return application::HumanApplicationAccess::dispatch(session, action); };
    check(static_cast<bool>(dispatch(application::CreateMeshObjectAction{"Color source", colored_quad(vertex_color)})), "create source");
    check(static_cast<bool>(dispatch(application::SaveProjectAction{path})), "save source");
    const auto initial = session.snapshot();
    check(initial.objects.size() == 1 && initial.objects[0].object.mesh_asset && initial.objects[0].mesh_revision,
        "source identity");
    application::SubdivideMeshCopyAction action{{initial.objects[0].object.id, *initial.objects[0].object.mesh_asset,
        *initial.objects[0].mesh_revision, initial.project_generation, initial.project_revision}, {1, true}, {}};
    const auto review = session.review_subdivided_mesh_copy(action);
    check(review && review.value().face_count == 4, "review colored subdivision");
    action.reviewed_mesh_digest = review.value().result_digest;
    auto stale = action;
    stale.basis.expected_project_revision = stale.basis.expected_project_revision.next();
    check(!dispatch(stale) && session.snapshot().objects.size() == 1, "stale action refuses without mutation");
    check(static_cast<bool>(dispatch(action)), "commit reviewed subdivision");
    const auto journal_path = std::filesystem::path(path.string() + ".journal");
    const auto entries = journal::Journal(journal_path).read_all();
    check(static_cast<bool>(entries), "read subdivision history");
    bool recorded_lineage = false;
    for (const auto& entry : entries.value()) {
        const std::string payload(entry.payload.begin(), entry.payload.end());
        if (payload.find("Create Subdivided Mesh Copy") != std::string::npos &&
            payload.find("source=" + std::to_string(action.basis.source.value)) != std::string::npos &&
            payload.find("mesh=" + std::to_string(action.basis.source_mesh)) != std::string::npos &&
            payload.find("levels=1 sharp=1") != std::string::npos &&
            payload.find("reviewed=" + action.reviewed_mesh_digest.hex()) != std::string::npos) recorded_lineage = true;
    }
    check(recorded_lineage, "subdivision journal records source, settings and reviewed result");
    const auto after = session.snapshot();
    check(after.objects.size() == 2, "subdivision creates editable object");
    const auto document = session.authoring_viewport_source(after.project_revision);
    check(static_cast<bool>(document), "inspect committed document");
    const auto result_id = *after.objects[1].object.mesh_asset;
    const auto& product = document.value().meshes().at(result_id);
    check(project::canonical_mesh_snapshot_digest(product) == review.value().result_digest, "review binds committed mesh");
    const auto* layer = product.attributes().find("gltf.color0");
    check(layer && layer->values.size() == (vertex_color ? 9U : 16U), "committed mesh retains colors");
    check(static_cast<bool>(dispatch(application::UndoAction{})) && session.snapshot().objects.size() == 1, "undo removes copy");
    check(static_cast<bool>(dispatch(application::RedoAction{})) && session.snapshot().objects.size() == 2, "redo restores copy");
    const auto redone = session.snapshot();
    const auto redo_document = session.authoring_viewport_source(redone.project_revision);
    check(redo_document && project::canonical_mesh_snapshot_digest(redo_document.value().meshes().at(result_id)) == review.value().result_digest,
        "redo restores exact color and topology");
    check(static_cast<bool>(dispatch(application::SaveProjectAction{})), "save result");
    const auto reopened = project::ProjectDocument::load(path);
    check(reopened && project::canonical_mesh_snapshot_digest(reopened.value().meshes().at(result_id)) == review.value().result_digest,
        "native reopen retains exact color and topology");
    auto glb_path = path;
    glb_path.replace_extension(".glb");
    io::GltfExportOptions options;
    options.project_path = path;
    check(static_cast<bool>(io::export_glb(reopened.value(), glb_path, options)), "export subdivided project to GLB");
    std::ifstream input(glb_path, std::ios::binary);
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    const auto imported = io::import_gltf_scene(bytes);
    check(static_cast<bool>(imported), "reimport exported GLB");
    bool found_center = false;
    for (const auto& mesh : imported.value().meshes) {
        const auto* colors = mesh.attributes().find("gltf.color0");
        if (!colors) continue;
        for (const auto& item : colors->values) {
            const auto color = std::get<core::Vec4d>(item);
            if (color.x == 0.5 && color.y == 0.5 && color.z == 0.5 && color.w == 1.0) found_center = true;
        }
    }
    check(found_center, "GLB reimport retains interpolated face-center color");
}
}

int main() {
    try {
        const auto base = std::filesystem::canonical(std::filesystem::temp_directory_path());
        const auto name = "carto-subdivision-editor-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        const auto directory = base / name;
        check(std::filesystem::create_directory(directory), "create exclusive fixture directory");
        workflow(directory / "corner.carto", false);
        workflow(directory / "vertex.carto", true);
        const auto resolved = std::filesystem::canonical(directory);
        check(resolved.parent_path() == base && resolved.filename() == name, "verify fixture cleanup boundary");
        std::filesystem::remove_all(resolved);
        std::cout << "subdivision editor tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
