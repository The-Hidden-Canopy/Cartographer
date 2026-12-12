#include <carto/application/application.hpp>
#include <carto/assets/blob_store.hpp>
#include <carto/core/filesystem.hpp>
#include <carto/journal/journal.hpp>
#include <carto/io/gltf_export.hpp>
#include <carto/project/package.hpp>
#include <carto/production/preparation_operation.hpp>
#include <carto/production/prepared_publication.hpp>
#include <carto/ui/ui.hpp>

#include "prepared_publication_feedback.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Plain paths under a deep build root pass MAX_PATH; route test file I/O
// through the same extended-length spelling the product uses.
static std::filesystem::path test_native_path(const std::filesystem::path& path) {
    std::error_code error;
    auto native = carto::core::native_io_path(path, error);
    return error ? path : native;
}


namespace {
using namespace carto;
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void u32(std::vector<std::uint8_t>& out, std::uint32_t n) {
    for (unsigned shift = 0; shift < 32; shift += 8) out.push_back(static_cast<std::uint8_t>(n >> shift));
}
std::vector<std::uint8_t> fixture(std::string_view extra = {}, std::string_view node_extras = {},
                                  std::string_view primitive_extras = {}, bool missing_materials = false) {
    std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"name":"parent","children":[1,2]},{"name":"first","mesh":0},{"name":"second","mesh":1}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]},{"primitives":[{"attributes":{"POSITION":0},"material":1}]}],"materials":[{"name":"red","doubleSided":true,"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}},{"name":"green","doubleSided":true,"pbrMetallicRoughness":{"baseColorFactor":[0,1,0,1]}}],"buffers":[{"byteLength":36}],"bufferViews":[{"buffer":0,"byteLength":36}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}]})";
    if (!node_extras.empty()) {
        const std::string marker = R"({"name":"first","mesh":0})";
        const auto position = json.find(marker);
        require(position != std::string::npos, "node fixture marker found");
        json.replace(position, marker.size(),
            R"({"name":"first","mesh":0,"extras":)" + std::string(node_extras) + "}");
    }
    if (!primitive_extras.empty()) {
        const std::string marker = R"({"attributes":{"POSITION":0},"material":0})";
        const auto position = json.find(marker);
        require(position != std::string::npos, "primitive fixture marker found");
        json.replace(position, marker.size(),
            R"({"attributes":{"POSITION":0},"material":0,"extras":)" +
                std::string(primitive_extras) + "}");
    }
    if (missing_materials) {
        for (const auto* marker : {",\"material\":0", ",\"material\":1"}) {
            const auto position = json.find(marker);
            require(position != std::string::npos, "material fixture marker found");
            json.erase(position, std::string_view(marker).size());
        }
        const auto materials = json.find(",\"materials\":[");
        const auto buffers = json.find(",\"buffers\":", materials);
        require(materials != std::string::npos && buffers != std::string::npos,
                "material array fixture marker found");
        json.erase(materials, buffers - materials);
    }
    json.insert(json.size() - 1U, extra);
    while (json.size() % 4U) json.push_back(' ');
    std::vector<std::uint8_t> bin;
    for (float f : {0.F,0.F,0.F, 1.F,0.F,0.F, 0.F,1.F,0.F}) u32(bin, std::bit_cast<std::uint32_t>(f));
    std::vector<std::uint8_t> result;
    u32(result, 0x46546c67U); u32(result, 2U);
    u32(result, static_cast<std::uint32_t>(12U + 8U + json.size() + 8U + bin.size()));
    u32(result, static_cast<std::uint32_t>(json.size())); u32(result, 0x4e4f534aU);
    result.insert(result.end(), json.begin(), json.end());
    u32(result, static_cast<std::uint32_t>(bin.size())); u32(result, 0x004e4942U);
    result.insert(result.end(), bin.begin(), bin.end());
    return result;
}

void registry_compatibility() {
    assets::SourceImportRecord old;
    old.identity = "old"; old.relative_source_path = "source/old.obj";
    old.source_generation = core::Revision{1}; old.kind = assets::SourceAssetKind::mesh;
    old.source_digest = assets::sha256(fixture()); old.artifact_digest = old.source_digest;
    old.importer_identity = "carto.import.obj"; old.artifact_identity = "mesh.asset.1";
    auto decoded = assets::SourceImportRecord::deserialize(old.serialize());
    require(decoded && decoded.value().serialize() == old.serialize(), "old record round trip");
    auto scene = old; scene.identity = "scene"; scene.kind = assets::SourceAssetKind::other;
    scene.importer_identity = "carto.import.gltf-scene"; scene.artifact_identity = "gltf.scene.scene";
    scene.document_products = {{assets::SourceDocumentProductKind::mesh, 1, 9},
                               {assets::SourceDocumentProductKind::node, 1, 12},
                               {assets::SourceDocumentProductKind::material, 1, 7}};
    scene.artifact_digest = assets::source_document_product_digest(scene.source_digest, scene.document_products);
    auto current = assets::SourceImportRecord::deserialize(scene.serialize());
    require(current && current.value().document_products == scene.document_products, "v4 mapping round trip");
    scene.document_products.push_back({assets::SourceDocumentProductKind::material, 1, 13});
    require(!scene.validate(), "duplicate source product refused");
    auto malformed = current.value().serialize();
    malformed += "unbound";
    require(!assets::SourceImportRecord::deserialize(malformed), "trailing data refused");
    auto tampered = current.value();
    tampered.document_products[0].product_id++;
    require(!tampered.validate(), "mapping tamper without digest update refused");
}

void import_and_history(const std::filesystem::path& root) {
    using namespace application;
    const auto path = root / "scene.carto";
    ApplicationSession session;
    auto dispatch = [&session](const ApplicationAction& action) { return HumanApplicationAccess::dispatch(session, action); };
    require(bool(dispatch(NewProjectAction{"Import regression"})), "new project");
    require(bool(dispatch(SaveProjectAction{path})), "save project");
    require(bool(dispatch(CreateBoxAction{"existing", {1, 1, 1}})), "existing project content");
    assets::BlobStore store(root / ".carto-assets" / "source-blobs");
    auto blob = store.put(fixture(), "model/gltf-binary");
    if (!blob) std::cerr << "source blob detail: " << blob.error().message << '\n';
    require(bool(blob), "stage source blob");
    const auto before = session.snapshot();
    ImportGltfSceneAction action{before.project_generation, before.project_revision, before.source_namespace, "scene-import",
                                 core::Revision{}, blob.value().digest, true, "rights confirmed"};
    auto missing = action; missing.rights_confirmed = false;
    require(!dispatch(missing), "missing rights rejected");
    auto stale = action; stale.expected_project_generation++;
    require(!dispatch(stale), "stale generation rejected");
    auto foreign = action; foreign.expected_source_namespace = "different-project";
    require(!dispatch(foreign), "cross-project namespace rejected");
    auto bad_bytes = fixture(); bad_bytes[0] = 0U;
    auto bad_blob = store.put(bad_bytes, "model/gltf-binary");
    require(bool(bad_blob), "stage malformed fixture");
    auto bad = action; bad.source_digest = bad_blob.value().digest;
    require(!dispatch(bad), "malformed glTF rejected");
    auto skinned_blob = store.put(fixture(",\"skins\":[{}]"), "model/gltf-binary");
    require(bool(skinned_blob), "stage unsupported fixture");
    auto skinned = action; skinned.source_digest = skinned_blob.value().digest;
    require(!dispatch(skinned), "unsupported skin rejected");
    require(session.snapshot().project_revision == before.project_revision &&
            session.snapshot().undo_count == before.undo_count, "refusal preserves history");
    const auto journal_path = std::filesystem::path(path.string() + ".journal");
    const auto parked_journal = root / "parked-journal";
    std::filesystem::rename(test_native_path(journal_path), test_native_path(parked_journal));
    std::filesystem::create_directory(journal_path);
    require(!dispatch(action), "failed journal append refuses import");
    require(session.snapshot().project_revision == before.project_revision &&
            session.snapshot().undo_count == before.undo_count &&
            session.snapshot().source_assets.empty(), "failed append rolls back import and history");
    std::filesystem::remove(test_native_path(journal_path));
    std::filesystem::rename(test_native_path(parked_journal), test_native_path(journal_path));
    auto imported = dispatch(action);
    require(bool(imported), "supported glTF imported");
    const auto after = session.snapshot();
    require(after.objects.size() == before.objects.size() + 3U && after.materials.size() == 2U &&
            after.source_assets.size() == 1U && after.source_assets.front().document_products.size() == 7U,
            "scene and product mapping admitted");
    require(after.materials[0].definition.base_color_factor.x == 1.0 &&
            after.materials[0].definition.base_color_factor.y == 0.0 &&
            after.materials[1].definition.base_color_factor.y == 1.0,
            "authored material colors preserved");
    require(after.source_assets.front().source_generation == core::Revision{1}, "initial source generation");
    require(bool(dispatch(UndoAction{})), "undo import");
    const auto undone = session.snapshot();
    require(undone.objects.size() == before.objects.size() && undone.source_assets.empty() &&
            undone.source_asset_tombstone_count == 1U, "undo retains source tombstone");
    auto stale_lineage = action;
    stale_lineage.expected_project_revision = undone.project_revision;
    require(!dispatch(stale_lineage), "stale source generation refused");
    const auto source_path = store.path_for(blob.value().digest);
    const auto parked_source = root / "parked-source";
    std::filesystem::rename(test_native_path(source_path), test_native_path(parked_source));
    require(!dispatch(RedoAction{}), "redo refuses missing source blob");
    require(session.snapshot().project_revision == undone.project_revision &&
            session.snapshot().source_assets.empty() && session.snapshot().redo_count == undone.redo_count,
            "missing-source redo preserves state and history");
    std::filesystem::rename(test_native_path(parked_source), test_native_path(source_path));
    require(bool(dispatch(RedoAction{})), "redo import");
    const auto redone = session.snapshot();
    require(redone.source_assets.front().source_generation == core::Revision{2} &&
            redone.source_assets.front().document_products == after.source_assets.front().document_products,
            "redo advances generation and preserves mapping");
    require(bool(dispatch(SaveProjectAction{})), "save imported scene");
    ApplicationSession reopened;
    require(bool(HumanApplicationAccess::dispatch(reopened, OpenProjectAction{path})), "reopen project");
    require(reopened.snapshot().source_assets.front().document_products == redone.source_assets.front().document_products,
            "reopen preserves mapping");
    journal::Journal journal(journal_path);
    require(bool(journal.verify()), "journal chain verifies");
    const auto events = journal.read_all();
    require(events && !events.value().empty() &&
            events.value().back().event_type == "cartographer.application_action",
            "successful import history remains journaled");
}

std::string file_bytes(const std::filesystem::path& path) {
    std::ifstream stream(test_native_path(path), std::ios::binary);
    require(bool(stream), "test artifact is readable");
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void write_source(const std::filesystem::path& path, const std::vector<std::uint8_t>& source) {
    std::ofstream stream(test_native_path(path), std::ios::binary);
    stream.write(reinterpret_cast<const char*>(source.data()),
                 static_cast<std::streamsize>(source.size()));
    stream.close();
    require(bool(stream), "source fixture written");
}

std::vector<std::pair<std::string, std::string>> blob_inventory(
    const std::filesystem::path& root) {
    std::vector<std::pair<std::string, std::string>> result;
    const auto store = root / ".carto-assets" / "source-blobs";
    if (!std::filesystem::exists(test_native_path(store))) return result;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(store)) {
        if (!entry.is_regular_file()) continue;
        const auto bytes = file_bytes(entry.path());
        const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.data());
        result.emplace_back(entry.path().lexically_relative(store).generic_string(),
            assets::sha256(std::span<const std::uint8_t>{data, bytes.size()}).hex());
    }
    std::sort(result.begin(), result.end());
    return result;
}

void ui_import_and_retained_generation(const std::filesystem::path& root) {
    using namespace application;
    std::filesystem::create_directories(root);
    const auto project_path = root / "ui.carto";
    const auto source_path = root / "selected.glb";
    const auto source = fixture({},
        R"({"vanta_object_id":42,"vanta_visible":false,"vanta_locked":true,"visible":false})",
        R"({"vanta_material_slot":17})");
    write_source(source_path, source);
    ApplicationSession session;
    ui::UiController controller(session);
    require(bool(controller.dispatch(NewProjectAction{"UI import"})), "UI project created");
    require(bool(controller.dispatch(SaveProjectAction{project_path})), "UI project saved");
    const auto before = controller.snapshot();
    const auto saved_before = file_bytes(project_path);
    const auto blobs_before = blob_inventory(root);
    const auto unchanged = [&] {
        const auto after = controller.snapshot();
        require(after.project_revision == before.project_revision &&
                after.undo_count == before.undo_count && after.redo_count == before.redo_count &&
                after.source_assets.empty() && after.operations.size() == before.operations.size() &&
                file_bytes(project_path) == saved_before && blob_inventory(root) == blobs_before,
                "UI refusal preserves authoring, history, ledger, saved bytes and source cache");
    };
    require(!controller.import_static_gltf_scene(source_path, before.project_generation,
        before.project_revision, before.source_namespace, false, "reviewed source"),
        "rights are required before staging");
    unchanged();
    for (const auto& reason : {std::string{}, std::string{" \t "}, std::string{"reason\ninjected"}}) {
        require(!controller.import_static_gltf_scene(source_path, before.project_generation,
            before.project_revision, before.source_namespace, true, reason),
            "blank or control justification refused before staging");
        unchanged();
    }
    require(!controller.import_static_gltf_scene(source_path, before.project_generation + 1U,
        before.project_revision, before.source_namespace, true, "reviewed source"),
        "stale project generation refused before staging");
    unchanged();
    require(!controller.import_static_gltf_scene(source_path, before.project_generation,
        before.project_revision.next(), before.source_namespace, true, "reviewed source"),
        "stale project revision refused before staging");
    unchanged();
    require(!controller.import_static_gltf_scene(source_path, before.project_generation,
        before.project_revision, "foreign-project", true, "reviewed source"),
        "foreign project namespace refused before staging");
    unchanged();
    require(!controller.submit_ai_proposal(ImportGltfSceneAction{}), "raw AI import is refused");
    unchanged();
    for (const auto& rejected : {std::vector<std::uint8_t>{'b', 'a', 'd'},
                                 fixture(R"(,"skins":[{}])"), fixture(R"(,"animations":[{}])"),
                                 fixture({}, R"({"visible":true,"vanta_visible":false})"),
                                 fixture({}, R"({"vanta_locked":"true"})")}) {
        const auto rejected_path = root / "unsupported.glb";
        write_source(rejected_path, rejected);
        require(!controller.import_static_gltf_scene(rejected_path, before.project_generation,
            before.project_revision, before.source_namespace, true, "reviewed source"),
            "malformed and unsupported sources refused before staging");
        unchanged();
    }
    const auto identity = "gltf.scene." + assets::sha256(source).hex();
    const auto zero = session.source_asset_generation(identity, before.source_namespace,
        before.project_generation, before.project_revision);
    require(zero && zero.value() == core::Revision{}, "new source has no retained generation");
    const auto admitted = controller.import_static_gltf_scene(source_path, before.project_generation,
        before.project_revision, before.source_namespace, true, "Append reviewed static source");
    require(admitted && admitted.value().document_changed &&
            admitted.value().source == OperationSource::human, "UI uses the human scene action");
    require(std::any_of(admitted.value().warnings.begin(), admitted.value().warnings.end(),
            [](const auto& warning) { return warning.message.find("VANTA object IDs") != std::string::npos; }),
            "source identity remapping is reported");
    require(std::any_of(admitted.value().warnings.begin(), admitted.value().warnings.end(),
            [](const auto& warning) { return warning.message.find("VANTA material-slot IDs") != std::string::npos; }),
            "unmapped source material slots are reported");
    const auto imported = controller.snapshot();
    const auto imported_node = std::find_if(imported.objects.begin(), imported.objects.end(),
        [](const auto& view) { return view.object.name == "first"; });
    require(imported_node != imported.objects.end() && !imported_node->object.visible &&
            imported_node->object.locked, "VANTA visibility and locking preserved");
    require(imported.source_assets.size() == 1U && imported.source_assets.front().identity == identity &&
            imported.source_assets.front().source_generation == core::Revision{1U} &&
            imported.operations.size() == before.operations.size() + 1U,
            "UI import retains exact source identity and one operation ledger entry");
    assets::BlobStore store(root / ".carto-assets" / "source-blobs");
    const auto cached = store.read(assets::sha256(source));
    require(cached && cached.value() == source, "UI stages exact original bytes");
    require(bool(controller.dispatch(UndoAction{})), "UI import undo");
    const auto undone = controller.snapshot();
    const auto retained = session.source_asset_generation(identity, undone.source_namespace,
        undone.project_generation, undone.project_revision);
    require(retained && retained.value() == core::Revision{1U} && undone.source_assets.empty(),
            "read-only generation query includes the undone source tombstone");
    require(!session.source_asset_generation(identity, "foreign-project",
        undone.project_generation, undone.project_revision), "generation query is project-bound");
    require(bool(controller.import_static_gltf_scene(source_path, undone.project_generation,
        undone.project_revision, undone.source_namespace, true, "Reimport reviewed static source")),
        "UI reimport uses retained generation");
    const auto reimported = controller.snapshot();
    require(reimported.source_assets.size() == 1U &&
            reimported.source_assets.front().source_generation == core::Revision{2U} &&
            reimported.redo_count == 0U, "reimport advances lineage and replaces the redo branch");
    require(bool(controller.dispatch(SaveProjectAction{})), "save UI import");
    ApplicationSession reopened;
    require(bool(HumanApplicationAccess::dispatch(reopened, OpenProjectAction{project_path})),
            "cold reopen UI-imported project");
    const auto reopened_state = reopened.snapshot();
    const auto reopened_node = std::find_if(reopened_state.objects.begin(), reopened_state.objects.end(),
        [](const auto& view) { return view.object.name == "first"; });
    require(reopened_node != reopened_state.objects.end() && !reopened_node->object.visible &&
            reopened_node->object.locked, "VANTA node flags survive cold reopen");
    require(reopened_state.source_assets.size() == 1U &&
            reopened_state.source_assets.front().document_products ==
                reimported.source_assets.front().document_products &&
            reopened_state.source_assets.front().source_generation == core::Revision{2U},
            "UI source mapping and generation survive cold reopen");
    journal::Journal journal(std::filesystem::path(project_path.string() + ".journal"));
    require(bool(journal.verify()), "UI import history has a valid journal chain");
}

void ui_default_material_projection(const std::filesystem::path& root) {
    using namespace application;
    std::filesystem::create_directories(root);
    const auto project_path = root / "projection.carto";
    const auto source_path = root / "default.glb";
    const auto source = fixture({}, {}, {}, true);
    write_source(source_path, source);
    ApplicationSession session;
    ui::UiController controller(session);
    require(bool(controller.dispatch(NewProjectAction{"Projection"})), "projection project created");
    require(bool(controller.dispatch(SaveProjectAction{project_path})), "projection project saved");
    const auto before = controller.snapshot();
    require(!controller.import_static_gltf_scene(source_path, before.project_generation,
        before.project_revision, before.source_namespace, true, "reviewed"),
        "implicit material requires explicit projection");
    require(controller.snapshot().project_revision == before.project_revision &&
            controller.snapshot().source_assets.empty() && blob_inventory(root).empty(),
            "projection refusal leaves project and cache unchanged");
    const auto admitted = controller.import_static_gltf_scene(source_path, before.project_generation,
        before.project_revision, before.source_namespace, true, "reviewed", true);
    require(bool(admitted), "explicit default-material projection admitted");
    require(std::any_of(admitted.value().warnings.begin(), admitted.value().warnings.end(),
            [](const auto& warning) { return warning.message.find("back-face appearance") != std::string::npos; }),
            "projection loss is reported");
    require(std::any_of(admitted.value().warnings.begin(), admitted.value().warnings.end(),
            [](const auto& warning) { return warning.message.find("updated Cartographer reader") != std::string::npos; }),
            "project reader compatibility is reported");
    const auto after = controller.snapshot();
    require(after.source_assets.size() == 1U && after.source_assets.front().importer_version == 2U,
            "projection records the versioned source contract");
    require(after.materials.size() == 1U && after.materials.back().definition.metallic == 1.0 &&
            after.materials.back().definition.roughness == 1.0,
            "implicit glTF material uses its default PBR factors");
    require(std::none_of(after.source_assets.front().document_products.begin(),
                         after.source_assets.front().document_products.end(),
        [](const auto& product) {
            return product.kind == assets::SourceDocumentProductKind::material;
        }), "derived material is not presented as an authored source material");
    assets::BlobStore store(root / ".carto-assets" / "source-blobs");
    const auto retained = store.read(assets::sha256(source));
    require(retained && retained.value() == source, "projection preserves exact source bytes");
    require(bool(controller.dispatch(UndoAction{})), "projection undo");
    require(bool(controller.dispatch(RedoAction{})), "projection redo");
    const auto redone = controller.snapshot();
    require(bool(controller.dispatch(SaveProjectAction{})), "save projection");
    ApplicationSession reopened;
    require(bool(HumanApplicationAccess::dispatch(reopened, OpenProjectAction{project_path})),
            "reopen projected scene");
    const auto restored = reopened.snapshot();
    require(restored.materials.size() == 1U && restored.source_assets.size() == 1U &&
            restored.source_assets.front().importer_version == 2U &&
            restored.source_assets.front().source_digest == redone.source_assets.front().source_digest &&
            restored.source_assets.front().artifact_digest == redone.source_assets.front().artifact_digest &&
            restored.source_assets.front().domain_digests == redone.source_assets.front().domain_digests &&
            restored.source_assets.front().document_products == redone.source_assets.front().document_products,
            "projected source lineage survives undo, redo, save, and reopen");
    require(restored.materials.front().id == redone.materials.front().id &&
            restored.materials.front().definition.metallic == 1.0 &&
            restored.materials.front().definition.roughness == 1.0 &&
            restored.material_assignments.size() == redone.material_assignments.size() &&
            !restored.material_assignments.empty(), "projected material and assignments survive reopen");
    for (std::size_t i = 0; i < restored.material_assignments.size(); ++i) {
        require(restored.material_assignments[i].key == redone.material_assignments[i].key &&
                restored.material_assignments[i].material == redone.material_assignments[i].material &&
                restored.material_assignments[i].variant == redone.material_assignments[i].variant,
                "each projected material assignment survives reopen");
    }
    const auto original_document = project::ProjectDocument::load(project_path);
    require(bool(original_document), "projected document loads for migration");
    const auto package = project::ProjectPackage::migrate_flat_project(project_path, root / "projected-package");
    require(bool(package), "projected document migrates into package");
    const auto exported = package.value().export_project_document();
    require(bool(exported), "migrated projected document exports");
    const auto migrated_document = project::ProjectDocument::deserialize(exported.value());
    require(migrated_document &&
            migrated_document.value().source_asset_registry().serialize() ==
                original_document.value().source_asset_registry().serialize() &&
            migrated_document.value().material_catalog().serialize() ==
                original_document.value().material_catalog().serialize(),
            "package migration preserves lineage and material catalog bytes");
    assets::BlobStore migrated_store(package.value().root() / ".carto-assets" / "source-blobs");
    const auto migrated_source = migrated_store.read(restored.source_assets.front().source_digest);
    require(migrated_source && migrated_source.value() == source,
            "package migration preserves exact captured source bytes");
    const auto missing_root = root / "missing-source";
    require(std::filesystem::create_directory(missing_root), "missing-source fixture created");
    std::filesystem::copy_file(test_native_path(project_path), test_native_path(missing_root / "projection.carto"));
    const auto missing = project::ProjectPackage::migrate_flat_project(
        missing_root / "projection.carto", missing_root / "rejected-package");
    require(!missing && !std::filesystem::exists(test_native_path(missing_root / "rejected-package")),
            "migration refuses to publish a package without its captured source");
}

void ui_external_buffer_capture(const std::filesystem::path& root) {
    using namespace application;
    std::filesystem::create_directories(root);
    const auto project_path = root / "external.carto";
    const auto source_path = root / "scene.gltf";
    const auto buffer_path = root / "scene.bin";
    const auto glb = fixture({}, R"({"vanta_object_id":42,"vanta_visible":false,"vanta_locked":true})", {}, true);
    const auto json_size = static_cast<std::uint32_t>(glb[12]) |
        (static_cast<std::uint32_t>(glb[13]) << 8U) |
        (static_cast<std::uint32_t>(glb[14]) << 16U) |
        (static_cast<std::uint32_t>(glb[15]) << 24U);
    std::string json(glb.begin() + 20, glb.begin() + 20 + json_size);
    const std::string marker = R"({"byteLength":36})";
    const auto position = json.find(marker);
    require(position != std::string::npos, "external buffer fixture marker found");
    const auto document_with_uri = [&](std::string_view uri) {
        auto result = json;
        result.replace(position, marker.size(),
            R"({"byteLength":36,"uri":")" + std::string(uri) + R"("})");
        return std::vector<std::uint8_t>(result.begin(), result.end());
    };
    const auto document = document_with_uri("scene.bin");
    const std::vector<std::uint8_t> buffer(glb.end() - 36, glb.end());
    write_source(source_path, document_with_uri("../outside.bin"));
    write_source(buffer_path, buffer);
    ApplicationSession session;
    ui::UiController controller(session);
    require(bool(controller.dispatch(NewProjectAction{"External buffer"})), "external project created");
    require(bool(controller.dispatch(SaveProjectAction{project_path})), "external project saved");
    const auto before = controller.snapshot();
    const auto attempt = [&] {
        return controller.import_static_gltf_scene(source_path, before.project_generation,
            before.project_revision, before.source_namespace, true, "reviewed", true);
    };
    require(!attempt(), "traversal buffer URI rejected");
    write_source(source_path, document_with_uri("missing.bin"));
    require(!attempt(), "missing buffer rejected");
    write_source(source_path, document_with_uri("http:%2f%2fexample.bin"));
    require(!attempt(), "URL and encoded path syntax rejected");
    std::error_code link_error;
    std::filesystem::create_symlink(buffer_path, root / "linked.bin", link_error);
    if (!link_error) {
        write_source(source_path, document_with_uri("linked.bin"));
        require(!attempt(), "linked dependency rejected");
    } else {
        std::cout << "SKIP: dependency symlink fixture unavailable: " << link_error.message() << '\n';
    }
    write_source(source_path, document);
    auto short_buffer = buffer;
    short_buffer.pop_back();
    write_source(buffer_path, short_buffer);
    require(!attempt(), "incorrect buffer length rejected");
    require(controller.snapshot().project_revision == before.project_revision &&
            controller.snapshot().source_assets.empty() && blob_inventory(root).empty(),
            "dependency refusals preserve project and source cache");
    write_source(buffer_path, buffer);
    const auto imported = attempt();
    require(bool(imported), "captured external buffer imports");
    require(std::any_of(imported.value().warnings.begin(), imported.value().warnings.end(),
        [](const auto& warning) { return warning.message.find("captured together") != std::string::npos; }),
        "capture is reported");
    const auto after = controller.snapshot();
    require(after.source_assets.size() == 1U, "source package has one lineage record");
    assets::BlobStore store(root / ".carto-assets" / "source-blobs");
    const auto retained = store.read(after.source_assets.front().source_digest);
    require(retained && std::search(retained.value().begin(), retained.value().end(), document.begin(), document.end()) != retained.value().end() &&
            std::search(retained.value().begin(), retained.value().end(), buffer.begin(), buffer.end()) != retained.value().end(),
            "source package retains exact document and buffer bytes");
    std::filesystem::remove(test_native_path(source_path));
    std::filesystem::remove(test_native_path(buffer_path));
    require(bool(controller.dispatch(UndoAction{})) && bool(controller.dispatch(RedoAction{})),
            "undo and redo use captured source after originals disappear");
    require(bool(controller.dispatch(SaveProjectAction{})), "save captured scene");
    ApplicationSession reopened;
    require(bool(HumanApplicationAccess::dispatch(reopened, OpenProjectAction{project_path})),
            "reopen captured scene without originals");
    require(reopened.snapshot().source_assets.front().source_digest == after.source_assets.front().source_digest,
            "source package identity survives reopen");
}

// The person-facing chain: import a glTF scene, author it, save, cold reopen,
// prepare the runtime publication, and verify that the publication carries the
// authored edits and is refused for handoff once the saved source moves on.
void authoring_publication_workflow(const std::filesystem::path& root) {
    using namespace application;
    std::filesystem::create_directories(root);
    const auto project_path = root / "workflow.carto";
    const auto source_path = root / "workflow.glb";
    write_source(source_path, fixture());
    ApplicationSession session;
    ui::UiController controller(session);
    require(bool(controller.dispatch(NewProjectAction{"Workflow"})), "workflow project created");
    require(bool(controller.dispatch(SaveProjectAction{project_path})), "workflow project saved");
    const auto before = session.snapshot();
    require(bool(controller.import_static_gltf_scene(source_path, before.project_generation,
        before.project_revision, before.source_namespace, true, "Workflow source")),
        "workflow glTF imported through the human scene action");
    const auto named = [](const auto& snapshot, std::string_view name) {
        const auto found = std::find_if(snapshot.objects.begin(), snapshot.objects.end(),
            [name](const auto& view) { return view.object.name == name; });
        require(found != snapshot.objects.end(), "named imported node present");
        return *found;
    };

    // Author: move one imported node and give the other a new material.
    const auto imported = session.snapshot();
    const auto first = named(imported, "first");
    auto moved = first.object.local_transform;
    moved.translation.x += 2.0;
    require(bool(controller.dispatch(SetObjectTransformAction{first.object.id, moved,
        imported.project_revision})), "imported node moved");
    auto authored = session.snapshot();
    require(!authored.materials.empty(), "imported materials present");
    auto blue_definition = authored.materials.front().definition;
    blue_definition.base_color_factor.x = 0.0;
    blue_definition.base_color_factor.y = 0.0;
    blue_definition.base_color_factor.z = 1.0;
    require(bool(controller.dispatch(CreateMaterialAction{authored.project_revision, "blue",
        blue_definition})), "authored material created");
    authored = session.snapshot();
    const auto blue = std::find_if(authored.materials.begin(), authored.materials.end(),
        [](const auto& material) { return material.name == "blue"; });
    require(blue != authored.materials.end(), "authored material visible");
    const auto second = named(authored, "second");
    require(second.object.mesh_asset.has_value(), "second node owns a mesh asset");
    require(bool(controller.dispatch(AssignMaterialToMeshAction{authored.project_generation,
        authored.project_revision, second.object.id, blue->id, blue->revision, {}, std::nullopt})),
        "authored material assigned to imported mesh");
    require(bool(controller.dispatch(SaveProjectAction{})), "authored project saved");

    ApplicationSession reopened;
    require(bool(HumanApplicationAccess::dispatch(reopened, OpenProjectAction{project_path})),
            "authored project cold reopens");
    const auto restored = reopened.snapshot();
    require(named(restored, "first").object.local_transform.translation.x == moved.translation.x,
            "authored transform survives reopen");
    require(std::any_of(restored.material_assignments.begin(), restored.material_assignments.end(),
        [&](const auto& assignment) {
            return assignment.key.mesh_asset == *second.object.mesh_asset &&
                assignment.material == blue->id;
        }), "authored material assignment survives reopen");

    // Prepare exactly where the desktop publishes, from a cold-loaded document.
    const auto publication = carto::desktop::prepared_publication_root(project_path);
    require(publication.filename() == "workflow.carto.prepared",
            "desktop publication root sits beside the project");
    const auto missing_status = production::inspect_prepared_publication(publication,
        project::ProjectDocument::load(project_path).value());
    require(missing_status && !missing_status.value().selected.has_value(),
            "unpublished project has an empty publication status");
    require(carto::desktop::prepared_publication_status_feedback(missing_status.value(),
        publication, false).find("No prepared publication") != std::string::npos,
        "desktop explains a missing publication");
    const auto prepare = [&](const project::ProjectDocument& document,
                             std::optional<assets::Sha256Digest> expected) {
        production::PreparationScopeRequest scope;
        scope.kind = production::PreparationScopeKind::scene;
        scope.expected_source_revision = document.revision();
        const production::PreparationOperationRequest request{
            .scope = std::move(scope),
            .profile = production::portable_preparation_profile(),
            .source_root = root,
            .output_root = publication,
            .expected_selected_digest = expected,
            .stop_token = {},
        };
        auto report = production::prepare_and_publish(document, request);
        for (const auto& diagnostic : report.diagnostics) {
            std::cerr << "preparation diagnostic " << diagnostic.code << ": "
                      << diagnostic.message << '\n';
        }
        return report;
    };
    const auto saved = project::ProjectDocument::load(project_path);
    require(bool(saved), "authored project document loads");
    const auto report = prepare(saved.value(), std::nullopt);
    require(report.succeeded(), "authored imported scene prepares and publishes");
    require(carto::desktop::prepared_publication_receipt_feedback(report).find(
                "source_digest=" + report.envelope->source_digest.hex()) != std::string::npos,
            "desktop receipt carries runtime admission pins");

    const auto reloaded = project::ProjectDocument::load(project_path);
    require(bool(reloaded), "saved project reloads independently");
    const auto status = production::inspect_prepared_publication(publication, reloaded.value());
    require(status && status.value().selected.has_value() &&
            status.value().freshness == production::PreparedPublicationFreshness::current,
            "publication is current for the cold-loaded saved project");
    const auto& envelope = status.value().selected->envelope;
    const auto prepared_first = std::find_if(envelope.nodes.begin(), envelope.nodes.end(),
        [&](const auto& node) { return node.id == first.object.id.value; });
    require(prepared_first != envelope.nodes.end() &&
            prepared_first->local_transform.translation.x == moved.translation.x,
            "publication carries the authored node transform");
    require(std::any_of(envelope.material_bindings.begin(), envelope.material_bindings.end(),
        [&](const auto& binding) {
            return binding.asset == *second.object.mesh_asset && binding.material == blue->id;
        }), "publication carries the authored material binding");
    const auto pins = production::prepared_publication_admission_pins(*status.value().selected);
    require(pins == "source_namespace=" + reloaded.value().source_namespace() + "\n" +
                    "source_revision=" + std::to_string(reloaded.value().revision().value()) + "\n" +
                    "source_digest=" + envelope.source_digest.hex() + "\n" +
                    "prepared_scene_digest=" +
                        status.value().selected->prepared_scene_digest.hex() + "\n" +
                    "profile_identity=" + envelope.profile_identity + "\n" +
                    "profile_digest=" + envelope.profile_digest.hex() + "\n",
            "admission pins are complete and canonical");
    const auto current_text = carto::desktop::prepared_publication_status_feedback(
        status.value(), publication, false);
    require(current_text.find("matches the saved project") != std::string::npos &&
            current_text.find(pins) != std::string::npos,
            "desktop status reports a current publication with its pins");
    require(carto::desktop::prepared_publication_status_feedback(status.value(), publication, true)
                .find("Unsaved edits") != std::string::npos,
            "desktop status warns that unsaved edits are not published");

    // A later saved edit makes the selected publication stale for handoff.
    const auto previous_digest = status.value().selected->prepared_scene_digest;
    auto later = named(reopened.snapshot(), "first").object.local_transform;
    later.translation.y += 1.0;
    require(bool(HumanApplicationAccess::dispatch(reopened, SetObjectTransformAction{
        first.object.id, later, reopened.snapshot().project_revision})), "later edit applied");
    require(bool(HumanApplicationAccess::dispatch(reopened, SaveProjectAction{})), "later edit saved");
    const auto edited = project::ProjectDocument::load(project_path);
    require(bool(edited), "edited project reloads");
    const auto stale = production::inspect_prepared_publication(publication, edited.value());
    require(stale && stale.value().freshness ==
                production::PreparedPublicationFreshness::stale_source,
            "publication is stale after a saved edit");
    require(carto::desktop::prepared_publication_status_feedback(stale.value(), publication, false)
                .find("is stale") != std::string::npos, "desktop explains a stale publication");

    // Republishing requires the exact current selection; a wrong expectation is refused.
    require(!prepare(edited.value(), std::nullopt).succeeded(),
            "republish with a stale selection expectation is refused");
    const auto unchanged = production::read_selected_prepared_scene(publication);
    require(unchanged && unchanged.value().has_value() &&
            unchanged.value()->prepared_scene_digest == previous_digest,
            "refused republish keeps the previous selection");
    require(prepare(edited.value(), previous_digest).succeeded(), "edited project republishes");
    const auto refreshed = production::inspect_prepared_publication(publication, edited.value());
    require(refreshed && refreshed.value().freshness ==
                production::PreparedPublicationFreshness::current &&
            refreshed.value().selected->prepared_scene_digest != previous_digest,
            "republished revision is current for the edited project");

    // Another project's document never matches this publication.
    ApplicationSession other;
    require(bool(HumanApplicationAccess::dispatch(other, NewProjectAction{"Other"})) &&
            bool(HumanApplicationAccess::dispatch(other, SaveProjectAction{root / "other.carto"})),
            "other project saved");
    const auto foreign_document = project::ProjectDocument::load(root / "other.carto");
    require(bool(foreign_document), "other project loads");
    const auto foreign = production::inspect_prepared_publication(publication, foreign_document.value());
    require(foreign && foreign.value().freshness ==
                production::PreparedPublicationFreshness::foreign_source,
            "publication from another project is reported as foreign");

    // The saved, edited project still exports a standard interchange asset.
    const auto exported = io::export_gltf(edited.value(), root / "workflow-export.gltf",
        io::GltfExportOptions{project_path, {}, 0U});
    if (!exported) std::cerr << "workflow export: " << exported.error().message << '\n';
    require(exported && exported.value().meshes == 2U, "authored project exports glTF");

    // Tampered product bytes fail verification instead of reporting freshness.
    const auto& selected = *refreshed.value().selected;
    require(!selected.envelope.products.empty(), "publication declares products");
    const auto product_path = selected.revision_path / selected.envelope.products.front().relative_path;
    {
        // Publication paths can exceed MAX_PATH under a nested worktree.
        // Use the same native path adapter as production for this owned fixture.
        std::error_code path_error;
        const auto native_product_path = core::native_io_path(product_path, path_error);
        require(!path_error && std::filesystem::is_regular_file(test_native_path(native_product_path)),
            "test-owned publication product exists at its native path");
        std::fstream product(native_product_path, std::ios::binary | std::ios::in | std::ios::out);
        require(bool(product), "test-owned product opens");
        char byte = 0;
        product.read(&byte, 1);
        product.seekp(0);
        byte = static_cast<char>(byte ^ 0x5A);
        product.write(&byte, 1);
    }
    require(!production::inspect_prepared_publication(publication, edited.value()),
            "tampered publication fails verification");
}

void market_static_glb_reuse(const std::filesystem::path& root) {
    using namespace application;
    require(std::filesystem::create_directories(root / "payload"), "market reuse test directory created");
    const auto source = fixture();
    const auto source_path = root / "payload" / "asset.glb";
    {
        std::ofstream output(test_native_path(source_path), std::ios::binary);
        output.write(reinterpret_cast<const char*>(source.data()), static_cast<std::streamsize>(source.size()));
        require(bool(output), "embedded GLB fixture written");
    }
    ApplicationSession session;
    ui::UiController controller(session);
    require(bool(controller.dispatch(NewProjectAction{"Market reusable asset"})), "project created");
    require(bool(controller.dispatch(SaveProjectAction{root / "reuse.carto"})), "project saved");
    require(bool(controller.configure_market_library(root / "library")), "library configured");
    market::MarketPackageManifest draft;
    draft.package_id = "fixture.static-glb";
    draft.listing_id = "fixture-static-glb";
    draft.listing_version_id = "1.0.0";
    draft.publisher_id = "fixture-publisher";
    draft.license_id = "fixture-license";
    draft.entrypoints.push_back({"asset", "asset.glb"});
    draft.targets.push_back({"cartographer", "static-glb", "asset.glb", std::nullopt});
    const auto authored = controller.author_market_candidate(root / "payload", draft);
    require(bool(authored), "local reusable asset manifest authored");
    const auto installed = controller.install_market_directory(root / "payload", authored.value().computed_package_digest);
    require(bool(installed), "exact local package installed");
    const auto before = controller.snapshot();
    require(before.market.packages.size() == 1U, "one installed package projected");
    const auto& package = before.market.packages.front();
    const auto& target = package.targets.front();
    const auto resolved = controller.inspect_market_static_glb_target(package, target);
    require(resolved && resolved.value().artifact_digest == assets::sha256(source), "exact target resolved");
    auto wrong_digest = resolved.value().artifact_digest;
    wrong_digest.bytes[0] ^= 1U;
    require(!controller.import_static_gltf_scene(resolved.value().artifact_path,
        before.project_generation, before.project_revision, before.source_namespace, true,
        "Refuse wrong embedded digest", false, wrong_digest), "mismatched exact GLB digest refused");
    require(controller.snapshot().project_revision == before.project_revision, "digest refusal did not mutate project");
    require(!controller.import_market_static_glb(package, target, before.project_generation,
        before.project_revision, before.source_namespace, false, "No rights confirmed"), "rights refusal");
    require(controller.snapshot().project_revision == before.project_revision, "rights refusal did not mutate project");
    const auto accepted = controller.import_market_static_glb(package, target, before.project_generation,
        before.project_revision, before.source_namespace, true, "Reuse reviewed embedded GLB");
    if (!accepted) std::cerr << "market GLB import: " << accepted.error().message << '\n';
    require(bool(accepted), "market GLB accepted through existing transaction");
    const auto after = controller.snapshot();
    require(after.source_assets.size() == 1U && after.source_assets.front().source_digest == assets::sha256(source),
        "import retains exact source digest");
    require(after.operations.size() == before.operations.size() + 1U, "one existing import transaction");
    {
        std::ofstream changed(test_native_path(resolved.value().artifact_path), std::ios::binary | std::ios::app);
        changed.put('x');
    }
    require(!controller.import_market_static_glb(package, target, after.project_generation,
        after.project_revision, after.source_namespace, true, "Refuse changed bytes"), "changed package target refused");
    require(controller.snapshot().project_revision == after.project_revision, "tamper refusal preserves project");
}


void market_selected_hierarchy_export(const std::filesystem::path& root) {
    using namespace application;
    require(std::filesystem::create_directories(root / "payload"), "selected export directory");
    const auto source = fixture();
    const auto source_path = root / "original.glb";
    const auto project_path = root / "authored.carto";
    {
        std::ofstream stream(test_native_path(source_path), std::ios::binary);
        stream.write(reinterpret_cast<const char*>(source.data()), static_cast<std::streamsize>(source.size()));
        require(bool(stream), "original embedded project source");
    }
    ApplicationSession session;
    ui::UiController author(session);
    require(bool(author.dispatch(NewProjectAction{"Selected hierarchy export"})), "author project created");
    require(bool(author.dispatch(SaveProjectAction{project_path})), "author project saved");
    const auto empty = author.snapshot();
    const auto imported = author.import_static_gltf_scene(source_path, empty.project_generation,
        empty.project_revision, empty.source_namespace, true, "Own synthetic authoring fixture");
    require(bool(imported), "author hierarchy imported");
    require(bool(author.dispatch(SaveProjectAction{})), "authored hierarchy durably saved");
    const auto authored_snapshot = author.snapshot();
    const auto project_before = assets::hash_bounded_file(project_path, 64U * 1024U * 1024U);
    const auto document = project::ProjectDocument::load(project_path);
    require(project_before && document && document.value().revision() == authored_snapshot.project_revision &&
        document.value().source_namespace() == authored_snapshot.source_namespace, "saved source pin");
    const auto objects = document.value().scene().objects_sorted();
    const auto first = std::find_if(objects.begin(), objects.end(),
        [](const auto& object) { return object.name == "first"; });
    const auto second = std::find_if(objects.begin(), objects.end(),
        [](const auto& object) { return object.name == "second"; });
    require(first != objects.end() && second != objects.end() && first->mesh_asset && second->mesh_asset,
        "two independent authored sibling meshes");
    const auto scope = io::resolve_gltf_export_scope(document.value(), first->id);
    require(scope && scope.value().objects.size() == 1U && scope.value().objects.contains(first->id) &&
        !scope.value().objects.contains(second->id) && scope.value().mesh_assets.size() == 1U &&
        scope.value().mesh_assets.contains(*first->mesh_asset), "selected scope excludes sibling and unrelated meshes");
    const auto source_text = document.value().serialize();
    const auto source_digest = assets::sha256({reinterpret_cast<const std::uint8_t*>(source_text.data()), source_text.size()});
    const auto stage = root / "payload" / ".carto-market-export";
    require(std::filesystem::create_directory(stage), "isolated GLB stage created");
    const auto staged_glb = stage / "selected.glb";
    const auto target_path = root / "payload" / "selected.glb";
    io::GltfExportOptions options;
    options.project_path = project_path;
    options.subtree_root = first->id;
    const auto exported = io::export_glb(document.value(), staged_glb, options);
    if (!exported) std::cerr << "selected exporter: " << exported.error().message << '\n';
    require(exported && exported.value().source_revision == document.value().revision() &&
        exported.value().objects == 1U && exported.value().meshes == 1U &&
        exported.value().triangles == 1U, "actual selected GLB export contains exactly one authored object/triangle");
    const auto observed = assets::hash_bounded_file(staged_glb, market::MarketValidationLimits{}.max_single_file_bytes);
    require(bool(observed), "selected staged bytes observed");
    {
        std::ifstream stream(test_native_path(staged_glb), std::ios::binary);
        const std::string artifact((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        require(artifact.find("\"canonical_project_sha256\":\"" + source_digest.hex() + "\"") != std::string::npos &&
            artifact.find("\"source_subtree_root\":" + std::to_string(first->id.value)) != std::string::npos,
            "GLB extras retain exact source document digest and selected root");
    }
    std::error_code error;
    std::filesystem::create_hard_link(staged_glb, target_path, error);
    require(!error, "selected data committed without replacement");
    std::filesystem::create_hard_link(staged_glb, target_path, error);
    require(bool(error), "replacement of committed file refused");
    require(std::filesystem::remove(test_native_path(staged_glb)) && std::filesystem::remove(test_native_path(stage)), "owned empty stage cleaned");
    require(bool(author.configure_market_library(root / "library")), "existing reusable library configured");
    market::MarketPackageManifest draft;
    draft.package_id = "fixture.selected-hierarchy";
    draft.listing_id = "fixture-selected-hierarchy";
    draft.listing_version_id = "1.0.0";
    draft.publisher_id = "fixture-publisher";
    draft.license_id = "fixture-license";
    draft.source_revision = "revision:" + std::to_string(document.value().revision().value()) + ";sha256:" + source_digest.hex();
    draft.entrypoints.push_back({"asset", "selected.glb"});
    draft.targets.push_back({"cartographer", "static-glb", "selected.glb", observed.value().digest});
    auto wrong = draft;
    wrong.targets.front().digest->bytes[0] ^= 1U;
    require(!author.author_market_candidate(root / "payload", wrong) &&
        !std::filesystem::exists(test_native_path(root / "payload" / "manifest.json")), "wrong exact derived target cannot author a manifest");
    const auto manifest = author.author_market_candidate(root / "payload", draft);
    if (!manifest) std::cerr << "selected manifest: " << manifest.error().message << '\n';
    require(manifest && manifest.value().manifest.source_revision == draft.source_revision &&
        manifest.value().manifest.targets.front().digest == observed.value().digest, "exact source and target manifest pins");
    const auto installed = author.install_market_directory(root / "payload", manifest.value().computed_package_digest);
    require(bool(installed), "selected derivation installed from existing market manifest");
    const auto source_after = assets::hash_bounded_file(project_path, 64U * 1024U * 1024U);
    require(source_after && source_after.value().digest == project_before.value().digest &&
        author.snapshot().project_revision == authored_snapshot.project_revision, "author project not mutated by export or local publication");
    ApplicationSession consumer_session;
    ui::UiController consumer(consumer_session);
    require(bool(consumer.dispatch(NewProjectAction{"Selected asset consumer"})), "consumer project created");
    require(bool(consumer.dispatch(SaveProjectAction{root / "consumer.carto"})), "consumer project saved");
    require(bool(consumer.configure_market_library(root / "library")), "consumer opens same existing library");
    auto target_snapshot = consumer.snapshot();
    require(target_snapshot.market.packages.size() == 1U, "one reusable package available to consumer");
    const auto& package = target_snapshot.market.packages.front();
    const auto& target = package.targets.front();
    const auto accepted = consumer.import_market_static_glb(package, target, target_snapshot.project_generation,
        target_snapshot.project_revision, target_snapshot.source_namespace, true, "Reuse selected ordinary synthetic asset");
    if (!accepted) std::cerr << "selected reuse: " << accepted.error().message << '\n';
    require(bool(accepted), "exact selected derivation imported via existing transaction");
    const auto reused = consumer.snapshot();
    require(reused.source_assets.size() == 1U && reused.source_assets.front().source_digest == observed.value().digest &&
        reused.operations.size() == target_snapshot.operations.size() + 1U, "consumer retains exact content pin and one operation");
    require(std::any_of(reused.objects.begin(), reused.objects.end(),
        [](const auto& view) { return view.object.name == "first"; }) &&
        std::none_of(reused.objects.begin(), reused.objects.end(),
        [](const auto& view) { return view.object.name == "second"; }), "selected asset consumer excludes sibling");
}

void vanta_roundtrip(const std::filesystem::path& source, const std::filesystem::path& root) {
    using namespace application;
    require(!std::filesystem::exists(test_native_path(root)), "round-trip output directory must be new");
    require(std::filesystem::create_directories(root), "round-trip output directory created");
    const auto project_path = root / "roundtrip.carto";
    ApplicationSession session;
    ui::UiController controller(session);
    require(bool(controller.dispatch(NewProjectAction{"VANTA round trip"})), "round-trip project created");
    require(bool(controller.dispatch(SaveProjectAction{project_path})), "round-trip project saved");
    const auto before = controller.snapshot();
    const auto imported = controller.import_static_gltf_scene(source, before.project_generation,
        before.project_revision, before.source_namespace, true, "VANTA compatibility acceptance", true);
    if (!imported) std::cerr << "round-trip import: " << imported.error().message << '\n';
    require(bool(imported), "VANTA output imported");
    const auto imported_snapshot = controller.snapshot();
    require(!imported_snapshot.objects.empty() && !imported_snapshot.source_assets.empty(),
            "VANTA scene and source are present");
    require(bool(controller.dispatch(UndoAction{})) && bool(controller.dispatch(RedoAction{})),
            "round-trip scene undo and redo");
    require(bool(controller.dispatch(SaveProjectAction{})), "round-trip imported project saved");
    const auto project = project::ProjectDocument::load(project_path);
    require(bool(project), "round-trip project cold loaded");
    const auto exported = io::export_gltf(project.value(), root / "roundtrip.gltf");
    if (!exported) std::cerr << "round-trip export: " << exported.error().message << '\n';
    require(bool(exported), "Cartographer re-export succeeded");
    std::cout << "VANTA exchange: objects=" << imported_snapshot.objects.size()
              << " meshes=" << exported.value().meshes << " triangles=" << exported.value().triangles << '\n';
    for (const auto& warning : imported.value().warnings)
        std::cout << "import warning: " << warning.message << '\n';
    for (const auto& warning : exported.value().warnings)
        std::cout << "export warning: " << warning << '\n';
}
}

int main(int argc, char** argv) {
    try {
        if (argc == 3) {
            vanta_roundtrip(argv[1], argv[2]);
            return 0;
        }
        require(argc == 1, "usage: native_scene_import_tests [vanta.gltf new-output-directory]");
        registry_compatibility();
        const auto root = std::filesystem::temp_directory_path() /
            ("carto-import-sprint-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root);
        import_and_history(root);
        ui_import_and_retained_generation(root / "ui");
        ui_default_material_projection(root / "projection");
        ui_external_buffer_capture(root / "external");
        market_static_glb_reuse(root / "market-reuse");
        market_selected_hierarchy_export(root / "market-selected");
        authoring_publication_workflow(root / "workflow");
        std::error_code cleanup_error;
        const auto cleanup_root = core::native_io_path(root, cleanup_error);
        require(!cleanup_error, "test-owned cleanup path resolves");
        std::filesystem::remove_all(cleanup_root);
        std::cout << "import sprint regression source complete\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
