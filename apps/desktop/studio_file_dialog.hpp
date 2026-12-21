#pragma once

#include <cstdint>

namespace carto::studio {

// The native file dialogs the desktop shell can open. Studios name the dialog
// they need; the shell owns the platform dialog and its filters.
enum class FileDialogKind {
    project,
    agent_checkpoint,
    agent_demonstration,
    agent_demonstration_trace,
    agent_demonstration_recipe,
    engineering,
    engineering_authoring,
    engineering_step,
    engineering_bom_csv,
    engineering_requirement_csv,
    engineering_evidence,
    engineering_path_result,
    condition,
    condition_authoring,
    audio_clip,
    market_package,
    market_lockfile,
    plugin_manifest,
    plugin_request_frame,
    plugin_result_frame,
    mesh_import,
    source_relink,
    source_compare,
    gltf,
    glb,
    condition_preview_source,
    usda,
    obj,
    ply,
    stl,
    texture_source,
    bake_receipt_manifest,
    web_geometry_package,
    fur_coat_guides,
    fur_coat_skin,
    environment_image,
    material_surface_id_recipe,
    bake_output_directory,
    hdr_environment,
    rig_module,
    material_library,
};

} // namespace carto::studio
