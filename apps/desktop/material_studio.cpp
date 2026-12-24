#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define IMGUI_DEFINE_MATH_OPERATORS
#include "material_studio.hpp"
#include "studio_bounded_file.hpp"

#include <windows.h>
#include <carto/application/sculpt_export.hpp>
#include <carto/attributes/domain.hpp>
#include <carto/web_geometry/compiler.hpp>
#include <carto/web_geometry/page_interest.hpp>
#include <carto/web_geometry/package.hpp>


#include <imgui.h>
#include <imgui_internal.h>

#include "branding.hpp"
#include "bake_workflow.hpp"
#include "carto_studio_dock.hpp"
#include "interchange_export_feedback.hpp"
#include "interchange_export_options.hpp"
#include "prepared_publication_feedback.hpp"
#ifdef CARTO_HAS_SCULPT_PREVIEW_PROVIDER
#include <carto/sculpt_preview_provider_factory.hpp>
#endif
#ifdef CARTO_HAS_SURFACE_PROVIDER
#include <carto/surface_provider_factory.hpp>
#endif
#ifdef CARTO_HAS_LINKED_SCENE_PROVIDER
#include <carto/linked_scene_provider_factory.hpp>
#endif
#include "reference_image_projection.hpp"
#include "studio_browser.hpp"
#include "studio_command_palette.hpp"
#include "studio_control_timeline.hpp"
#include "studio_chrome.hpp"
#include "studio_file_picker.hpp"
#include "studio_fur_guide_chart.hpp"
#include "studio_fur_guide_stroke.hpp"
#include "studio_native_chrome.hpp"
#include "studio_scene_camera.hpp"
#include "studio_rendered_preview.hpp"
#include "studio_style.hpp"
#include "studio_draft.hpp"
#include "studio_environment_import.hpp"
#include "studio_edge_tools.hpp"
#include "studio_face_tools.hpp"
#include "studio_vertex_tools.hpp"
#include "studio_material_draft.hpp"
#include "studio_texture_binding.hpp"
#include "starter_material_library.hpp"
#include "studio_material_graph_draft.hpp"
#include "studio_sweep_source.hpp"
#include "studio_viewshed.hpp"
#include "studio_view_settings.hpp"
#include "studio_viewport_capture.hpp"
#include "studio_web_geometry_overlay.hpp"
#include "studio_plugin_geometry_preview.hpp"
#include "studio_translate_gizmo.hpp"
#include "studio_drafting_grid.hpp"
#include "studio_mesh_placement.hpp"
#include "uv_inspector.hpp"
#include "studio_file_dialog.hpp"
#include "studio_host.hpp"
#include <carto/application/viewport_appearance.hpp>
#include "native_presentation.hpp"
#include "native_upload_lifetime.hpp"

// Dear ImGui intentionally keeps the Win32 message handler declaration behind
// a disabled block in its public backend header to avoid pulling in windows.h.
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND window,
    UINT message,
    WPARAM w_param,
    LPARAM l_param);

#include <carto/application/application.hpp>
#include <carto/project/evaluation_sweep.hpp>
#include <carto/editor/selection_frame.hpp>
#include <carto/project/condition_link_guard.hpp>
#if defined(CARTO_DESKTOP_HAS_D3D12_BAKE)
#include <carto/d3d12/bake_graph.hpp>
#endif
#if defined(CARTO_DESKTOP_HAS_D3D12_SCENE)
#include <carto/d3d12/scene_renderer.hpp>
#include "studio_scene_preview_camera.hpp"
#include <carto/d3d12/temporal_sampling.hpp>
#endif
#include <carto/production/authoring_aging.hpp>
#include <carto/production/authoring_material_bake.hpp>
#include <carto/production/bake_graph.hpp>
#include <carto/production/garment_seam_selection.hpp>
#if defined(CARTO_DESKTOP_D3D12_VIEWPORT) || defined(CARTO_DESKTOP_ASYNC_READBACK) || defined(CARTO_DESKTOP_RESIDENT_WORKER)
#include <carto/d3d12/authoring_viewport.hpp>
#endif
#include <carto/assets/blob_store.hpp>
#include <carto/assets/texture_source.hpp>
#include <carto/assets/hdr_environment.hpp>
#include <carto/character/rig_module.hpp>
#include <carto/weights/paint.hpp>
#include <carto/weights/paint_record.hpp>
#include <carto/weights/pose_preview.hpp>
#include <carto/biological/proxy_mesh.hpp>
#include <carto/biological/field_visualization.hpp>
#include <carto/plugin_package/install.hpp>
#include <carto/botanical/source.hpp>
#include <carto/condition/wave_import.hpp>
#include <carto/editor/observation.hpp>
#include <carto/editor/editor_camera.hpp>
#include <carto/editor/snap_service.hpp>
#include <carto/editor/viewport_interaction.hpp>
#include <carto/io/builtin_provider.hpp>
#include <carto/io/gltf_export.hpp>
#include <carto/io/condition_preview_source.hpp>
#include <carto/io/obj.hpp>
#include <carto/io/ply.hpp>
#include <carto/io/stl.hpp>
#include <carto/production/preparation_job.hpp>
#include <carto/production/preparation_operation.hpp>
#include <carto/production/preparation_scope.hpp>
#include <carto/production/uv_relax.hpp>
#include <carto/project/project.hpp>
#include <carto/providers/registry.hpp>
#include <carto/runtime_api/client.hpp>
#include <carto/terrain/terrain_tile.hpp>
#include <carto/ui/ui.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <bit>
#include <array>
#include <charconv>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <future>
#include <iomanip>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <locale>
#include <map>
#include <numbers>
#include <memory>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

using carto::application::ApplicationSession;
using carto::application::ApplicationSnapshot;
using carto::application::SelectEdgeAction;
using carto::application::SelectFaceAction;
using carto::application::SelectObjectAction;
using carto::application::SelectVertexAction;
using carto::application::SetObjectTransformAction;
using carto::application::SetSelectionModeAction;
using carto::application::UndoAction;
using carto::application::RedoAction;
using carto::core::Vec3d;
using carto::ui::UiSnapshot;
using carto::studio::FileDialogKind;

namespace carto::studio {

namespace {

[[nodiscard]] ImVec4 color(carto::ui::UiColor value) noexcept {
    return ImVec4(value.red, value.green, value.blue, value.alpha);
}

[[nodiscard]] std::optional<carto::project::MaterialGraphValueType>
material_graph_input_type(
    const carto::project::MaterialGraphNode& node,
    std::size_t input_index) noexcept {
    using carto::project::MaterialGraphNodeKind;
    using carto::project::MaterialGraphValueType;
    switch (node.kind) {
    case MaterialGraphNodeKind::color_channel:
        if (input_index == 0U) return MaterialGraphValueType::color;
        break;
    case MaterialGraphNodeKind::texture_sample:
        if (input_index < 2U) return MaterialGraphValueType::scalar;
        break;
    case MaterialGraphNodeKind::add:
    case MaterialGraphNodeKind::multiply:
        if (input_index < 2U) return node.value_type;
        break;
    case MaterialGraphNodeKind::mix:
        if (input_index < 2U) return node.value_type;
        if (input_index == 2U) return MaterialGraphValueType::scalar;
        break;
    case MaterialGraphNodeKind::constant_scalar:
    case MaterialGraphNodeKind::constant_color:
    case MaterialGraphNodeKind::parameter_scalar:
    case MaterialGraphNodeKind::parameter_color:
    case MaterialGraphNodeKind::surface_input:
    case MaterialGraphNodeKind::unsupported:
        break;
    }
    return std::nullopt;
}

[[nodiscard]] const char* material_graph_value_type_name(
    carto::project::MaterialGraphValueType type) noexcept {
    switch (type) {
    case carto::project::MaterialGraphValueType::scalar: return "scalar";
    case carto::project::MaterialGraphValueType::color: return "color";
    case carto::project::MaterialGraphValueType::normal: return "normal";
    }
    return "unknown";
}

[[nodiscard]] carto::core::Result<void> write_fur_guide_file(
    const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    using Result = carto::core::Result<void>;
    if (_wcsicmp(path.extension().c_str(), L".cfur") != 0 || bytes.empty() ||
        bytes.size() > carto::biological::FurCoatGuideSource::kMaxBytes)
        return Result::failure({carto::core::ErrorCode::invalid_argument, "Fur guides require a .cfur file and bounded bytes"});
    static std::atomic<std::uint64_t> sequence{0U};
    auto temporary = path;
    temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(sequence.fetch_add(1U, std::memory_order_relaxed));
    const auto file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0U, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return Result::failure({carto::core::ErrorCode::io_error, "Fur guide temporary file could not be created"});
    DWORD written = 0U;
    const bool flushed = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
        static_cast<std::size_t>(written) == bytes.size() && FlushFileBuffers(file);
    const bool closed = CloseHandle(file) != FALSE;
    if (flushed && closed && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return Result::success();
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    return Result::failure({carto::core::ErrorCode::io_error, "Fur guide file could not be saved atomically"});
}

} // namespace

void MaterialStudio::clear_material_graph_cpu_preview() {
    material_graph_cpu_preview.reset();
    material_graph_cpu_preview_identity.clear();
    material_graph_cpu_preview_message.clear();
#if defined(CARTO_DESKTOP_HAS_D3D12_SCENE)
    host_.studio_clear_scene_capture();
#endif
}

void MaterialStudio::clear_material_graph_cpu_inputs() {
    material_graph_cpu_inputs = {};
    material_graph_cpu_inputs_material = 0U;
}

void MaterialStudio::refresh_material_graph_report() {
    clear_material_graph_cpu_preview();
    clear_material_graph_cpu_inputs();
    const auto report = carto::project::compile_material_graph(material_graph_draft);
    material_graph_compile_report = report
        ? std::optional<carto::project::MaterialGraphCompileReport>{report.value()}
        : std::nullopt;
    material_graph_edit_diagnostic = report ? std::string{} : report.error().message;
}

bool MaterialStudio::accept_material_graph_candidate(carto::project::MaterialGraph candidate) {
    const auto report = carto::project::compile_material_graph(candidate);
    if (!report) {
        material_graph_edit_diagnostic = report.error().message;
        return false;
    }
    clear_material_graph_cpu_preview();
    clear_material_graph_cpu_inputs();
    material_graph_draft = std::move(candidate);
    material_graph_draft_dirty = true;
    material_graph_compile_report = report.value();
    material_graph_edit_diagnostic.clear();
    return true;
}

bool MaterialStudio::draw_material_graph_texture_source_combo(
    const UiSnapshot& snapshot, std::string_view label,
    std::uint64_t& selected_asset) {
    auto current = std::lower_bound(snapshot.texture_sources.begin(),
        snapshot.texture_sources.end(), selected_asset,
        [](const auto& source, std::uint64_t identity) {
            return source.id < identity;
        });
    if (current == snapshot.texture_sources.end() ||
        current->id != selected_asset) {
        current = snapshot.texture_sources.end();
    }
    std::string preview;
    if (current != snapshot.texture_sources.end()) {
        preview = current->name + " · #" + std::to_string(current->id) + " · " +
            std::to_string(current->width) + "×" + std::to_string(current->height);
    } else if (selected_asset == 0U) {
        preview = "Select saved texture source";
    } else {
        preview = "Missing texture source · #" + std::to_string(selected_asset);
    }
    bool changed = false;
    const std::string combo_label(label);
    ImGui::PushID(combo_label.c_str());
    if (ImGui::BeginCombo(combo_label.c_str(), preview.c_str())) {
        ImGui::InputText("Filter by name or ID",
            material_graph_texture_source_filter.data(),
            material_graph_texture_source_filter.size());
        const std::string filter = material_graph_texture_source_filter.data();
        std::size_t shown = 0U;
        bool more_matches = false;
        for (const auto& source : snapshot.texture_sources) {
            const std::string source_id = std::to_string(source.id);
            if (!filter.empty() && source.name.find(filter) == std::string::npos &&
                source_id.find(filter) == std::string::npos) continue;
            if (shown == 128U) {
                more_matches = true;
                break;
            }
            const std::string source_label = source.name + " · #" + source_id +
                " · " + std::to_string(source.width) + "×" +
                std::to_string(source.height);
            ImGui::PushID(source_id.c_str());
            if (ImGui::Selectable(source_label.c_str(),
                    source.id == selected_asset)) {
                selected_asset = source.id;
                changed = true;
            }
            ImGui::PopID();
            ++shown;
        }
        if (shown == 0U) {
            ImGui::TextDisabled(snapshot.texture_sources.empty()
                ? "No saved texture sources are available."
                : "No texture sources match this filter.");
        } else if (more_matches) {
            ImGui::TextDisabled(
                "Showing 128 matches; refine the filter to see more.");
        }
        ImGui::EndCombo();
    }
    ImGui::PopID();
    return changed;
}

void MaterialStudio::draw_material_graph_topology_controls(const UiSnapshot& snapshot) {
    using carto::project::MaterialGraphNode;
    using carto::project::MaterialGraphNodeKind;
    using carto::project::MaterialGraphValueType;

    if (!ImGui::CollapsingHeader("Nodes, links & outputs")) return;
    ImGui::TextWrapped(
        "Add typed nodes, connect only matching value types, and route material outputs. "
        "Retired node identities remain reserved and can never be reused.");

    auto selected_node = std::find_if(
        material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
        [this](const auto& node) { return node.id == selected_material_graph_node; });
    if (selected_node != material_graph_draft.nodes.end()) {
        const std::uint64_t selected_node_id = selected_node->id;
        const std::size_t input_count = selected_node->inputs.size();
        ImGui::TextDisabled("Links for %s",
            (selected_node->parameter_name.empty()
                ? std::string("node #") + std::to_string(selected_node->id)
                : selected_node->parameter_name).c_str());
        for (std::size_t input_index = 0U;
             input_index < input_count; ++input_index) {
            const auto active_node = std::find_if(
                material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
                [selected_node_id](const auto& node) {
                    return node.id == selected_node_id;
                });
            if (active_node == material_graph_draft.nodes.end()) break;
            const auto expected = material_graph_input_type(*active_node, input_index);
            if (!expected.has_value()) continue;
            const std::uint64_t current_id = active_node->inputs[input_index];
            const auto current = std::find_if(
                material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
                [current_id](const auto& node) { return node.id == current_id; });
            const std::string preview = current == material_graph_draft.nodes.end()
                ? "Missing node" : "#" + std::to_string(current->id) + " · " +
                    material_graph_value_type_name(current->value_type);
            const std::string label = "Input " + std::to_string(input_index) +
                " (" + material_graph_value_type_name(*expected) + ")";
            std::optional<std::uint64_t> replacement;
            ImGui::PushID(static_cast<int>(input_index));
            if (ImGui::BeginCombo(label.c_str(), preview.c_str())) {
                for (const auto& candidate_node : material_graph_draft.nodes) {
                    if (candidate_node.id == selected_node_id ||
                        candidate_node.value_type != *expected) continue;
                    const std::string node_id = std::to_string(candidate_node.id);
                    ImGui::PushID(node_id.c_str());
                    const std::string candidate_label = "#" +
                        std::to_string(candidate_node.id) + " · " +
                        material_graph_value_type_name(candidate_node.value_type);
                    if (ImGui::Selectable(candidate_label.c_str(),
                            candidate_node.id == current_id)) {
                        replacement = candidate_node.id;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
            if (replacement.has_value()) {
                auto edited = material_graph_draft;
                const auto edited_node = std::find_if(
                    edited.nodes.begin(), edited.nodes.end(),
                    [selected_node_id](const auto& node) {
                        return node.id == selected_node_id;
                    });
                edited_node->inputs[input_index] = *replacement;
                static_cast<void>(accept_material_graph_candidate(std::move(edited)));
            }
        }
    }

    if (selected_material_graph_node != 0U) {
        const auto selected_for_retirement = std::find_if(
            material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
            [this](const auto& node) { return node.id == selected_material_graph_node; });
        if (selected_for_retirement != material_graph_draft.nodes.end()) {
            const std::uint64_t retired_id = selected_for_retirement->id;
            const bool has_consumers = std::any_of(
                material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
                [retired_id](const auto& node) {
                    return std::find(node.inputs.begin(), node.inputs.end(), retired_id) !=
                        node.inputs.end();
                });
            const auto& outputs = material_graph_draft.outputs;
            const std::array<std::uint64_t, 15U> output_ids{
                outputs.base_color, outputs.alpha, outputs.roughness,
                outputs.metallic, outputs.normal, outputs.occlusion,
                outputs.emissive, outputs.transmission, outputs.subsurface,
                outputs.sheen, outputs.anisotropy, outputs.clearcoat,
                outputs.clearcoat_roughness, outputs.opacity,
                outputs.displacement};
            const bool routed_to_output = std::any_of(
                output_ids.begin(), output_ids.end(),
                [retired_id](std::uint64_t id) { return id == retired_id; });
            const bool unsupported = selected_for_retirement->kind ==
                MaterialGraphNodeKind::unsupported;
            const bool lineage_full = material_graph_draft.retired_node_ids.size() >=
                carto::project::MaterialGraph::kMaxRetiredNodeIds;
            ImGui::BeginDisabled(has_consumers || routed_to_output || unsupported || lineage_full);
            if (ImGui::Button("Retire selected node", ImVec2(-1, 24))) {
                auto edited = material_graph_draft;
                edited.nodes.erase(std::remove_if(
                    edited.nodes.begin(), edited.nodes.end(),
                    [retired_id](const auto& node) { return node.id == retired_id; }),
                    edited.nodes.end());
                const auto insertion = std::lower_bound(
                    edited.retired_node_ids.begin(), edited.retired_node_ids.end(),
                    retired_id);
                edited.retired_node_ids.insert(insertion, retired_id);
                if (accept_material_graph_candidate(std::move(edited))) {
                    selected_material_graph_node = 0U;
                }
            }
            ImGui::EndDisabled();
            if (has_consumers || routed_to_output) {
                ImGui::TextDisabled(
                    "Disconnect dependents and material outputs before retiring this node.");
            } else if (unsupported) {
                ImGui::TextDisabled(
                    "Unsupported donor payload is retained until its format is understood.");
            } else if (lineage_full) {
                ImGui::TextDisabled("Retired-node lineage reached its safety limit.");
            }
        }
    }

    ImGui::Separator();
    ImGui::TextDisabled("Material output routing");
    struct OutputBinding {
        const char* label;
        std::uint64_t carto::project::MaterialGraphOutputs::* member;
        MaterialGraphValueType type;
        bool required;
    };
    static constexpr std::array<OutputBinding, 15U> outputs{{
        {"Base color", &carto::project::MaterialGraphOutputs::base_color,
            MaterialGraphValueType::color, true},
        {"Alpha", &carto::project::MaterialGraphOutputs::alpha,
            MaterialGraphValueType::scalar, true},
        {"Roughness", &carto::project::MaterialGraphOutputs::roughness,
            MaterialGraphValueType::scalar, true},
        {"Metallic", &carto::project::MaterialGraphOutputs::metallic,
            MaterialGraphValueType::scalar, true},
        {"Normal", &carto::project::MaterialGraphOutputs::normal,
            MaterialGraphValueType::normal, false},
        {"Occlusion", &carto::project::MaterialGraphOutputs::occlusion,
            MaterialGraphValueType::scalar, false},
        {"Emissive", &carto::project::MaterialGraphOutputs::emissive,
            MaterialGraphValueType::color, false},
        {"Transmission", &carto::project::MaterialGraphOutputs::transmission,
            MaterialGraphValueType::scalar, false},
        {"Subsurface", &carto::project::MaterialGraphOutputs::subsurface,
            MaterialGraphValueType::scalar, false},
        {"Sheen", &carto::project::MaterialGraphOutputs::sheen,
            MaterialGraphValueType::scalar, false},
        {"Anisotropy", &carto::project::MaterialGraphOutputs::anisotropy,
            MaterialGraphValueType::scalar, false},
        {"Clearcoat", &carto::project::MaterialGraphOutputs::clearcoat,
            MaterialGraphValueType::scalar, false},
        {"Clearcoat roughness", &carto::project::MaterialGraphOutputs::clearcoat_roughness,
            MaterialGraphValueType::scalar, false},
        {"Opacity", &carto::project::MaterialGraphOutputs::opacity,
            MaterialGraphValueType::scalar, false},
        {"Displacement", &carto::project::MaterialGraphOutputs::displacement,
            MaterialGraphValueType::scalar, false},
    }};
    for (const auto& output : outputs) {
        auto& output_id = material_graph_draft.outputs.*(output.member);
        const auto current = output_id == 0U
            ? material_graph_draft.nodes.end()
            : std::find_if(material_graph_draft.nodes.begin(),
                material_graph_draft.nodes.end(), [&output_id](const auto& node) {
                    return node.id == output_id;
                });
        const std::string preview = output_id == 0U
            ? "Unbound" : current == material_graph_draft.nodes.end()
                ? "Missing node" : "#" + std::to_string(current->id);
        bool output_changed = false;
        std::uint64_t replacement = output_id;
        ImGui::PushID(output.label);
        if (ImGui::BeginCombo(output.label, preview.c_str())) {
            if (!output.required && ImGui::Selectable("Unbound", output_id == 0U)) {
                replacement = 0U;
                output_changed = true;
            }
            for (const auto& candidate_node : material_graph_draft.nodes) {
                if (candidate_node.value_type != output.type) continue;
                const std::string node_id = std::to_string(candidate_node.id);
                ImGui::PushID(node_id.c_str());
                const std::string candidate_label = "#" +
                    std::to_string(candidate_node.id) + " · " +
                    material_graph_value_type_name(candidate_node.value_type);
                if (ImGui::Selectable(candidate_label.c_str(),
                        candidate_node.id == output_id)) {
                    replacement = candidate_node.id;
                    output_changed = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
        if (output_changed) {
            auto edited = material_graph_draft;
            edited.outputs.*(output.member) = replacement;
            static_cast<void>(accept_material_graph_candidate(std::move(edited)));
        }
        if (output.type == MaterialGraphValueType::normal &&
            std::none_of(material_graph_draft.nodes.begin(),
                material_graph_draft.nodes.end(), [](const auto& node) {
                    return node.value_type == MaterialGraphValueType::normal;
                })) {
            ImGui::TextDisabled("No normal-valued node type is available yet.");
        }
    }

    ImGui::Separator();
    ImGui::TextDisabled("Add a source node");
    static constexpr const char* node_kinds[]{
        "Constant scalar", "Constant color", "Scalar parameter", "Color parameter",
        "Surface input", "Add", "Multiply", "Mix", "Texture sample", "Color channel"};
    material_graph_new_node_kind = std::clamp(material_graph_new_node_kind, 0, 9);
    ImGui::Combo("Node kind", &material_graph_new_node_kind, node_kinds, 10);
    const bool operator_node = material_graph_new_node_kind >= 5 &&
        material_graph_new_node_kind <= 7;
    if (operator_node) {
        static constexpr const char* value_types[]{"Scalar", "Color"};
        material_graph_new_node_type = std::clamp(material_graph_new_node_type, 0, 1);
        ImGui::Combo("Operator type", &material_graph_new_node_type, value_types, 2);
    } else if (material_graph_new_node_kind == 2 || material_graph_new_node_kind == 3) {
        ImGui::InputText("Parameter name", material_graph_new_parameter_name.data(),
            material_graph_new_parameter_name.size());
        if (material_graph_new_node_kind == 2)
            ImGui::TextDisabled("UV scalars: uv.u, uv.v; secondary: uv1.u, uv1.v");
    } else if (material_graph_new_node_kind == 4) {
        static constexpr const char* surface_names[]{
            "Curvature", "Thickness", "Contact", "Weathering", "Edge process",
            "Surface domain", "Material stratigraphy", "Authored mask"};
        material_graph_new_surface_input = std::clamp(
            material_graph_new_surface_input, 0, 7);
        ImGui::Combo("Surface data", &material_graph_new_surface_input,
            surface_names, 8);
    } else if (material_graph_new_node_kind == 8) {
        static_cast<void>(draw_material_graph_texture_source_combo(snapshot,
            "New texture source", material_graph_new_texture_asset));
        ImGui::InputScalar("Texture UV set ID", ImGuiDataType_U64,
            &material_graph_new_texture_uv_set);
        const auto draw_scalar_source = [this](
                std::string_view label, std::uint64_t& selected_id) {
            const auto current = std::find_if(
                material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
                [&selected_id](const auto& node) {
                    return node.id == selected_id &&
                        node.value_type == MaterialGraphValueType::scalar;
                });
            std::string preview;
            if (current == material_graph_draft.nodes.end()) {
                preview = "Choose scalar source";
            } else {
                preview = "#" + std::to_string(current->id) + " · scalar";
            }
            const std::string combo_label(label);
            ImGui::PushID(combo_label.c_str());
            if (ImGui::BeginCombo(combo_label.c_str(), preview.c_str())) {
                for (const auto& candidate : material_graph_draft.nodes) {
                    if (candidate.value_type != MaterialGraphValueType::scalar) continue;
                    const std::string candidate_id = std::to_string(candidate.id);
                    const std::string candidate_label = "#" + candidate_id +
                        " · scalar";
                    ImGui::PushID(candidate_id.c_str());
                    if (ImGui::Selectable(candidate_label.c_str(),
                            candidate.id == selected_id)) {
                        selected_id = candidate.id;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        };
        draw_scalar_source("U input source", material_graph_new_texture_u_input);
        draw_scalar_source("V input source", material_graph_new_texture_v_input);
    }

    const auto count_type = [this](MaterialGraphValueType type) {
        return static_cast<std::size_t>(std::count_if(
            material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
            [type](const auto& node) { return node.value_type == type; }));
    };
    const MaterialGraphValueType operator_type = material_graph_new_node_type == 0
        ? MaterialGraphValueType::scalar : MaterialGraphValueType::color;
    const bool enough_operator_inputs = !operator_node ||
        (count_type(operator_type) >= 2U &&
         (material_graph_new_node_kind != 7 || count_type(MaterialGraphValueType::scalar) > 0U));
    const bool enough_channel_inputs = material_graph_new_node_kind != 9 ||
        count_type(MaterialGraphValueType::color) > 0U;
    const auto texture_source = std::lower_bound(snapshot.texture_sources.begin(),
        snapshot.texture_sources.end(), material_graph_new_texture_asset,
        [](const auto& source, std::uint64_t identity) {
            return source.id < identity;
        });
    const auto has_scalar_node = [this](std::uint64_t id) {
        return std::any_of(material_graph_draft.nodes.begin(),
            material_graph_draft.nodes.end(), [id](const auto& node) {
                return node.id == id &&
                    node.value_type == MaterialGraphValueType::scalar;
            });
    };
    const bool enough_texture_inputs = material_graph_new_node_kind != 8 ||
        (texture_source != snapshot.texture_sources.end() &&
         texture_source->id == material_graph_new_texture_asset &&
         material_graph_new_texture_uv_set != 0U &&
         has_scalar_node(material_graph_new_texture_u_input) &&
         has_scalar_node(material_graph_new_texture_v_input));
    std::uint64_t maximum_node_id = 0U;
    for (const auto& node : material_graph_draft.nodes) {
        maximum_node_id = std::max(maximum_node_id, node.id);
    }
    for (const auto retired_id : material_graph_draft.retired_node_ids) {
        maximum_node_id = std::max(maximum_node_id, retired_id);
    }
    const bool node_identity_available = maximum_node_id !=
        std::numeric_limits<std::uint64_t>::max();
    ImGui::BeginDisabled(material_graph_draft.nodes.size() >=
            carto::project::MaterialGraph::kMaxNodes ||
        !node_identity_available || !enough_operator_inputs ||
        !enough_texture_inputs || !enough_channel_inputs);
    if (ImGui::Button("Add node", ImVec2(-1, 25))) {
        MaterialGraphNode node;
        node.id = maximum_node_id + 1U;
        switch (material_graph_new_node_kind) {
        case 0:
            node.kind = MaterialGraphNodeKind::constant_scalar;
            node.value_type = MaterialGraphValueType::scalar;
            node.constants[0] = 0.5;
            break;
        case 1:
            node.kind = MaterialGraphNodeKind::constant_color;
            node.value_type = MaterialGraphValueType::color;
            node.constants = {0.5, 0.5, 0.5, 1.0};
            break;
        case 2:
            node.kind = MaterialGraphNodeKind::parameter_scalar;
            node.value_type = MaterialGraphValueType::scalar;
            node.parameter_name = material_graph_new_parameter_name.data();
            break;
        case 3:
            node.kind = MaterialGraphNodeKind::parameter_color;
            node.value_type = MaterialGraphValueType::color;
            node.parameter_name = material_graph_new_parameter_name.data();
            break;
        case 4:
            node.kind = MaterialGraphNodeKind::surface_input;
            node.value_type = MaterialGraphValueType::scalar;
            node.surface_input = static_cast<carto::project::MaterialSurfaceInput>(
                material_graph_new_surface_input + 1);
            break;
        case 5:
        case 6:
        case 7: {
            node.kind = material_graph_new_node_kind == 5
                ? MaterialGraphNodeKind::add
                : material_graph_new_node_kind == 6
                    ? MaterialGraphNodeKind::multiply : MaterialGraphNodeKind::mix;
            node.value_type = operator_type;
            std::vector<std::uint64_t> matching;
            std::vector<std::uint64_t> scalar_inputs;
            for (const auto& source : material_graph_draft.nodes) {
                if (source.value_type == operator_type) matching.push_back(source.id);
                if (source.value_type == MaterialGraphValueType::scalar) {
                    scalar_inputs.push_back(source.id);
                }
            }
            if (matching.size() >= 2U) {
                node.inputs = {matching[0], matching[1]};
                if (node.kind == MaterialGraphNodeKind::mix &&
                    !scalar_inputs.empty()) {
                    node.inputs.push_back(scalar_inputs.front());
                }
            }
            break;
        }
        case 8:
            node.kind = MaterialGraphNodeKind::texture_sample;
            node.value_type = MaterialGraphValueType::color;
            node.texture_asset = material_graph_new_texture_asset;
            node.uv_set = material_graph_new_texture_uv_set;
            node.inputs = {material_graph_new_texture_u_input,
                material_graph_new_texture_v_input};
            break;
        case 9:
            node.kind = MaterialGraphNodeKind::color_channel;
            node.value_type = MaterialGraphValueType::scalar;
            node.inputs = {std::find_if(material_graph_draft.nodes.begin(),
                material_graph_draft.nodes.end(), [](const auto& source) {
                    return source.value_type == MaterialGraphValueType::color;
                })->id};
            break;
        default:
            break;
        }
        auto edited = material_graph_draft;
        edited.nodes.push_back(std::move(node));
        if (accept_material_graph_candidate(std::move(edited))) {
            selected_material_graph_node = maximum_node_id + 1U;
        }
    }
    ImGui::EndDisabled();
    if (operator_node && !enough_operator_inputs) {
        ImGui::TextDisabled(
            "Add at least two matching source nodes first; Mix also needs a scalar weight.");
    }
    if (material_graph_new_node_kind == 8 && !enough_texture_inputs) {
        ImGui::TextDisabled(
            "Choose an available texture, a nonzero UV set, and explicit scalar sources for U and V.");
    }
    if (!material_graph_edit_diagnostic.empty()) {
        ImGui::TextColored(color(snapshot.colors.semantic_warning), "%s",
            material_graph_edit_diagnostic.c_str());
    }
}

bool MaterialStudio::draw_fur_guide_style(LoadedFurCoatGuides& loaded, std::size_t layer,
    carto::biological::FurUvStrand& strand, const carto::desktop::UvSetInspectionReport* chart_report) {
    if (!loaded.style_draft || loaded.style_draft->layer != layer || loaded.style_draft->guide_id != strand.id) {
        loaded.style_draft = LoadedFurCoatGuides::StrandStyleDraft{
            layer, strand.id, strand.root_width_texels, strand.tip_width_texels, strand.opacity,
            strand.root_linear_rgb, strand.tip_linear_rgb};
    }
    if (!ImGui::TreeNode("Selected guide width and color")) return false;
    auto& draft = *loaded.style_draft;
    constexpr double zero = 0.0, one = 1.0;
    constexpr double maximum = carto::biological::FurUvStrand::kMaxWidthTexels;
    ImGui::SliderScalar("Guide root width (texels)", ImGuiDataType_Double, &draft.root_width,
        &zero, &maximum, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderScalar("Guide tip width (texels)", ImGuiDataType_Double, &draft.tip_width,
        &zero, &maximum, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderScalar("Guide opacity", ImGuiDataType_Double, &draft.opacity,
        &zero, &one, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    const auto edit_color = [](const char* label, std::array<double, 3U>& channels) {
        std::array<float, 3U> rgb{};
        std::transform(channels.begin(), channels.end(), rgb.begin(),
            [](double channel) { return static_cast<float>(channel); });
        if (ImGui::ColorEdit3(label, rgb.data(), ImGuiColorEditFlags_Float))
            std::copy(rgb.begin(), rgb.end(), channels.begin());
    };
    edit_color("Guide root (linear RGB)", draft.root_color);
    edit_color("Guide tip (linear RGB)", draft.tip_color);

    const bool width_changed = draft.root_width != strand.root_width_texels || draft.tip_width != strand.tip_width_texels;
    const bool changed = width_changed || draft.opacity != strand.opacity ||
        draft.root_color != strand.root_linear_rgb || draft.tip_color != strand.tip_linear_rgb;
    const auto unit = [](double v) { return std::isfinite(v) && v >= 0.0 && v <= 1.0; };
    const bool widths_valid = draft.root_width > 0.0 && draft.root_width <= maximum &&
        draft.tip_width >= 0.0 && draft.tip_width <= draft.root_width;
    const bool valid = widths_valid && unit(draft.opacity) &&
        std::all_of(draft.root_color.begin(), draft.root_color.end(), unit) &&
        std::all_of(draft.tip_color.begin(), draft.tip_color.end(), unit);
    if (!widths_valid) ImGui::TextDisabled("Use a positive root width and a tip width no greater than the root.");
    else if (!valid) ImGui::TextDisabled("Opacity and color channels must be in the range 0–1.");
    else if (width_changed && !chart_report) ImGui::TextDisabled("Inspect the current saved UV set to change width.");

    const bool can_update = changed && valid && (!width_changed || chart_report);
    ImGui::BeginDisabled(!can_update);
    const bool accepted = ImGui::Button("Update selected guide") && can_update;
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool discard = ImGui::Button("Discard style changes");
    ImGui::TreePop();
    if (discard) {
        loaded.style_draft.reset();
        return false;
    }
    if (!accepted) return false;

    if (width_changed) {
        const auto& guides = loaded.source;
        const carto::studio::FurGuideFootprint footprint{
            {static_cast<double>(guides.width), static_cast<double>(guides.height)}, draft.root_width, draft.tip_width};
        if (!carto::studio::fur_guide_chart(*chart_report, strand.path, nullptr, footprint)) {
            host_.studio_feedback_message() = "Guide width refused. The tapered footprint must clear neighboring UV charts.";
            host_.studio_feedback_error() = true;
            return false;
        }
    }
    loaded.draft_history.record(carto::studio::FurGuideDraftHistory::capture(loaded.source, layer));
    strand.root_width_texels = draft.root_width;
    strand.tip_width_texels = draft.tip_width;
    strand.opacity = draft.opacity;
    strand.root_linear_rgb = draft.root_color;
    strand.tip_linear_rgb = draft.tip_color;
    host_.studio_feedback_message() = "Fur guide style updated. Review the coat before applying.";
    host_.studio_feedback_error() = false;
    return true;
}

void MaterialStudio::draw_fur_guide_canvas(LoadedFurCoatGuides& loaded, const UiSnapshot& snapshot) {
    using carto::biological::FurUvStrand;
    constexpr std::size_t kMaxStrandsPerLayer = 1024U;
    constexpr std::size_t kMaxOutlineEdges = 4'096U;
    auto& guides = loaded.source;
    const auto clear_review = [this] {
        reviewed_fur_coat.reset();
        fur_coat_justification.fill('\0');
    };
    const auto restore_edit = [&](const std::optional<std::size_t>& layer) {
        if (!layer) return;
        fur_draft_layer = static_cast<int>(*layer);
        loaded.draft_selected_guide[*layer] = 1;
        loaded.draft_selected_knot[*layer] = 1;
        loaded.draft_knot_move.reset();
        loaded.style_draft.reset();
        fur_draft_stroke.clear();
        clear_review();
    };
    ImGui::BeginDisabled(!loaded.draft_history.can_undo());
    if (ImGui::Button("Undo guide edit")) restore_edit(loaded.draft_history.undo(guides));
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!loaded.draft_history.can_redo());
    if (ImGui::Button("Redo guide edit")) restore_edit(loaded.draft_history.redo(guides));
    ImGui::EndDisabled();
    ImGui::Combo("Fur guide layer", &fur_draft_layer, "Underfur\0Guard hair\0");
    if (ImGui::Checkbox("Edit guides", &fur_draft_edit_knots)) {
        fur_draft_stroke.clear();
        loaded.draft_knot_move.reset();
        loaded.style_draft.reset();
    }
    if (!fur_draft_edit_knots) {
        ImGui::Checkbox("Paint fur streams", &fur_draft_stream);
        if (fur_draft_stream) {
            ImGui::SliderInt("Fibers per stroke", &fur_draft_stream_fibers,
                2, carto::studio::kMaxFurStreamFibers, "%d", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat("Stream spread (texels)", &fur_draft_stream_spread,
                1.0F, 128.0F, "%.1f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat("Fiber length (texels)", &fur_draft_stream_length,
                2.0F, 128.0F, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::SliderFloat("Root width (texels)", &fur_draft_root_width, 0.25F, 16.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Tip width fraction", &fur_draft_tip_fraction, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Strand opacity", &fur_draft_opacity, 0.05F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::ColorEdit3("Root (linear RGB)", fur_draft_root_color.data(), ImGuiColorEditFlags_Float);
        ImGui::ColorEdit3("Tip (linear RGB)", fur_draft_tip_color.data(), ImGuiColorEditFlags_Float);
    }
    const auto layer_index = fur_draft_layer == 0 ? 0U : 1U;
    auto& strands = layer_index == 0U ? guides.underfur_strands : guides.guard_strands;
    auto& stroke_sizes = guides.painted_strokes[layer_index];
    auto& last_id = loaded.draft_last_strand_id[layer_index];
    if (!strands.empty()) last_id = std::max(last_id, strands.back().id);
    FurUvStrand* edited_strand = nullptr;
    std::size_t edited_knot = 0U;
    if (fur_draft_edit_knots) {
        if (strands.empty()) {
            ImGui::TextDisabled("Paint a guide in this layer first.");
        } else {
            auto& selected_guide = loaded.draft_selected_guide[layer_index];
            auto& selected_knot = loaded.draft_selected_knot[layer_index];
            selected_guide = std::clamp(selected_guide, 1, static_cast<int>(strands.size()));
            if (ImGui::SliderInt("Guide", &selected_guide, 1, static_cast<int>(strands.size()),
                    "%d", ImGuiSliderFlags_AlwaysClamp)) selected_knot = 1;
            edited_strand = &strands[static_cast<std::size_t>(selected_guide - 1)];
            const auto knot_count = static_cast<int>(edited_strand->path.size());
            selected_knot = std::clamp(selected_knot, 1, knot_count);
            ImGui::SliderInt("Knot (root to tip)", &selected_knot, 1, knot_count,
                "%d", ImGuiSliderFlags_AlwaysClamp);
            edited_knot = static_cast<std::size_t>(selected_knot - 1);
            if (ImGui::Button("Remove selected guide from draft")) {
                const auto index = static_cast<std::size_t>(selected_guide - 1);
                auto candidate = carto::studio::FurGuideDraftHistory::capture(guides, layer_index);
                if (carto::studio::remove_fur_draft_strand(candidate.strands, candidate.stroke_sizes, index)) {
                    loaded.draft_history.record(carto::studio::FurGuideDraftHistory::capture(guides, layer_index));
                    strands.swap(candidate.strands);
                    stroke_sizes.swap(candidate.stroke_sizes);
                    edited_strand = nullptr;
                    selected_guide = std::clamp(selected_guide, 1, std::max(1, static_cast<int>(strands.size())));
                    selected_knot = 1;
                    loaded.draft_knot_move.reset();
                    clear_review();
                    host_.studio_feedback_message() = "Removed one draft fur guide. Review the coat before applying.";
                    host_.studio_feedback_error() = false;
                } else {
                    host_.studio_feedback_message() = "Guide removal refused because the draft stroke groups are inconsistent.";
                    host_.studio_feedback_error() = true;
                }
            }
        }
    } else {
        ImGui::BeginDisabled(strands.empty());
        if (ImGui::Button("Remove last stroke")) {
            const auto remove_count = stroke_sizes.empty() ? 1U : stroke_sizes.back();
            if (remove_count != 0U && remove_count <= strands.size()) {
                loaded.draft_history.record(carto::studio::FurGuideDraftHistory::capture(guides, layer_index));
                strands.resize(strands.size() - remove_count);
                if (!stroke_sizes.empty()) stroke_sizes.pop_back();
                loaded.draft_knot_move.reset();
                loaded.style_draft.reset();
                fur_draft_stroke.clear();
                clear_review();
            } else {
                host_.studio_feedback_message() = "Stroke removal refused because the draft stroke size is invalid.";
                host_.studio_feedback_error() = true;
            }
        }
        ImGui::EndDisabled();
    }
    const auto requested_fibers = static_cast<std::size_t>(fur_draft_stream ? fur_draft_stream_fibers : 1);
    const bool id_available = std::numeric_limits<std::uint64_t>::max() - last_id >= requested_fibers;
    const bool layer_has_space = strands.size() <= kMaxStrandsPerLayer - requested_fibers;

    const auto& basis = *loaded.draft_target;
    const auto current_chart = [&]() -> const carto::desktop::UvSetInspectionReport* {
        return host_.studio_uv_inspection() && snapshot.project_path && !snapshot.dirty &&
            *snapshot.project_path == host_.studio_uv_inspection()->project_path &&
            host_.studio_uv_inspection()->project_generation == basis.expected_project_generation &&
            host_.studio_uv_inspection()->project_revision == snapshot.project_revision &&
            host_.studio_uv_inspection()->object == basis.source && host_.studio_uv_inspection()->mesh_asset == basis.source_mesh &&
            host_.studio_uv_inspection()->mesh_revision == basis.mesh_revision && host_.studio_uv_inspection()->uv_set == fur_coat_uv_set
            ? &host_.studio_uv_inspection()->report : nullptr;
    };
    const auto* overlay = current_chart();
    if (!overlay) {
        ImGui::BeginDisabled(snapshot.dirty || host_.studio_uv_target_object(snapshot) != basis.source);
        if (ImGui::Button("Inspect fur UV charts")) {
            host_.studio_uv_inspection_set_id() = fur_coat_uv_set;
            host_.studio_inspect_selected_uv_set(snapshot);
            overlay = current_chart();
            if (!overlay) {
                host_.studio_feedback_message() = host_.studio_uv_inspection_message();
                host_.studio_feedback_error() = true;
            }
        }
        ImGui::EndDisabled();
    }
    if (!fur_draft_edit_knots) {
        ImGui::BeginDisabled(!overlay || fur_draft_stream);
        ImGui::Checkbox("Keep guides on one UV chart", &fur_draft_check_chart);
        ImGui::EndDisabled();
    }
    const bool check_chart = overlay && (fur_draft_check_chart || fur_draft_stream);
    const bool can_add = layer_has_space && id_available && (!fur_draft_stream || overlay);
    if (fur_draft_edit_knots) {
        ImGui::TextDisabled(overlay ? "Choose a knot, then place it on the same chart."
            : "Inspect the current saved UV set to move knots.");
    } else {
        if (fur_draft_stream && !overlay)
            ImGui::TextDisabled("Fur streams need an inspection of the current saved UV set.");
        ImGui::TextDisabled(overlay ? "Drag from root to tip within one UV chart."
            : "Inspect the saved UV set to check chart boundaries.");
    }
    if (!edited_strand) loaded.style_draft.reset();
    else if (draw_fur_guide_style(loaded, layer_index, *edited_strand, overlay)) {
        loaded.draft_knot_move.reset();
        clear_review();
    }
    if (overlay != nullptr && overlay->segments.size() > kMaxOutlineEdges)
        ImGui::TextDisabled("Showing the first %zu UV edges.", kMaxOutlineEdges);
    const auto origin = ImGui::GetCursorScreenPos();
    const float scale = std::clamp(ImGui::GetContentRegionAvail().x, 1.0F, 280.0F) /
        static_cast<float>(std::max(guides.width, guides.height));
    const ImVec2 size{std::max(1.0F, scale * static_cast<float>(guides.width)), std::max(1.0F, scale * static_cast<float>(guides.height))};
    ImGui::InvisibleButton("##fur-guide-canvas", size);
    if (ImGui::IsItemActivated()) {
        fur_draft_stroke.clear();
        loaded.draft_knot_move.reset();
        if (edited_strand && overlay)
            loaded.draft_knot_move = LoadedFurCoatGuides::KnotMove{
                layer_index, edited_strand->id, edited_knot, snapshot.project_revision};
    }
    const bool active = ImGui::IsItemActive();
    const bool released = ImGui::IsItemDeactivated() &&
        ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    auto* draw = ImGui::GetWindowDrawList();
    const auto position = [&origin, &size](carto::core::Vec2d uv) {
        return ImVec2(origin.x + size.x * static_cast<float>(uv.x), origin.y + size.y * static_cast<float>(uv.y));
    };
    const ImVec2 end{origin.x + size.x, origin.y + size.y};
    draw->PushClipRect(origin, end, true);
    draw->AddRectFilled(origin, end, IM_COL32(27, 30, 35, 255));
    if (overlay != nullptr) {
        const auto count = std::min(overlay->segments.size(), kMaxOutlineEdges);
        for (std::size_t i = 0U; i < count; ++i) {
            const auto& edge = overlay->segments[i];
            draw->AddLine(position(edge.first), position(edge.second),
                edge.seam ? IM_COL32(210, 112, 112, 165) : IM_COL32(113, 132, 151, 120));
        }
    }
    const auto draw_path = [draw, &position](std::span<const carto::core::Vec2d> path, ImU32 ink) {
        for (std::size_t i = 1U; i < path.size(); ++i)
            draw->AddLine(position(path[i - 1U]), position(path[i]), ink, 1.4F);
    };
    const auto draw_layer = [&draw_path](const auto& layer, ImU32 ink) {
        const auto first = layer.size() - std::min<std::size_t>(layer.size(), 64U);
        for (std::size_t i = first; i < layer.size(); ++i) draw_path(layer[i].path, ink);
    };
    draw_layer(guides.underfur_strands, IM_COL32(186, 137, 89, 255));
    draw_layer(guides.guard_strands, IM_COL32(244, 213, 170, 255));

    const auto mouse = ImGui::GetMousePos();
    const bool inside = mouse.x >= origin.x && mouse.x <= end.x && mouse.y >= origin.y && mouse.y <= end.y;
    const carto::core::Vec2d point{
        std::clamp(static_cast<double>(mouse.x - origin.x) / size.x, 0.0, 1.0),
        std::clamp(static_cast<double>(mouse.y - origin.y) / size.y, 0.0, 1.0)};
    if (fur_draft_edit_knots) {
        if (edited_strand) {
            constexpr ImU32 knot_ink = IM_COL32(153, 214, 255, 255);
            const auto& move = loaded.draft_knot_move;
            const bool current_move = overlay && move && move->layer == layer_index &&
                move->guide_id == edited_strand->id && move->knot == edited_knot &&
                move->project_revision == snapshot.project_revision;
            if (current_move && inside && released &&
                (point - edited_strand->path[edited_knot]).length_squared() > 0.0) {
                const auto* chart = carto::studio::fur_guide_root_chart(*overlay, edited_strand->path.front());
                auto path = edited_strand->path;
                path[edited_knot] = point;
                const bool collapsed = std::adjacent_find(path.begin(), path.end(), [](auto a, auto b) {
                    return (a - b).length_squared() <= 1.0e-18;
                }) != path.end();
                const carto::studio::FurGuideFootprint footprint{
                    {static_cast<double>(guides.width), static_cast<double>(guides.height)},
                    edited_strand->root_width_texels, edited_strand->tip_width_texels};
                if (!chart || collapsed || !carto::studio::fur_guide_chart(*overlay, path, chart, footprint)) {
                    host_.studio_feedback_message() = "Knot move refused. Keep the full guide on its root chart with clearance from other charts.";
                    host_.studio_feedback_error() = true;
                } else {
                    loaded.draft_history.record(carto::studio::FurGuideDraftHistory::capture(guides, layer_index));
                    edited_strand->path = std::move(path);
                    clear_review();
                    host_.studio_feedback_message() = "Fur guide updated. Review the coat before applying.";
                    host_.studio_feedback_error() = false;
                }
            }
            draw_path(edited_strand->path, knot_ink);
            for (std::size_t i = 0U; i < edited_strand->path.size(); ++i)
                draw->AddCircleFilled(position(edited_strand->path[i]), i == edited_knot ? 4.5F : 2.5F, knot_ink, 10);
            if (current_move && active && inside) {
                auto preview_path = edited_strand->path;
                preview_path[edited_knot] = point;
                draw_path(preview_path, IM_COL32(153, 214, 255, 125));
            }
        }
        if (!active) loaded.draft_knot_move.reset();
        draw->PopClipRect();
        return;
    }
    const carto::core::Vec2d canvas{size.x, size.y};
    if ((active || released) && can_add) {
        if (inside) {
            fur_draft_stroke.sample(point, canvas, released);
        } else {
            fur_draft_stroke.cancel();
        }
    }
    draw_path(fur_draft_stroke.samples(), IM_COL32(153, 214, 255, 255));
    draw->PopClipRect();
    if (!active) {
        if (released && fur_draft_stroke.cancelled()) {
            host_.studio_feedback_message() = "Guide canceled. Keep the stroke inside the canvas and use a shorter stroke for dense turns.";
            host_.studio_feedback_error() = true;
        }
        auto path = released ? fur_draft_stroke.guide(canvas) : std::vector<carto::core::Vec2d>{};
        if (released && path.empty() && fur_draft_stroke.samples().size() >= 2U) {
            host_.studio_feedback_message() = "Guide could not fit the bounded path. Draw a longer or less intricate stroke.";
            host_.studio_feedback_error() = true;
        }
        if (path.size() >= 2U && can_add) {
            const auto* chart = check_chart ? carto::studio::fur_guide_chart(*overlay, path) : nullptr;
            if (check_chart && !chart) {
                host_.studio_feedback_message() = "The stroke crosses a UV gap, seam or ambiguous overlap.";
                host_.studio_feedback_error() = true;
                fur_draft_stroke.clear();
                return;
            }
            constexpr std::size_t kStreamTriangleChecks = 2'000'000U;
            if (fur_draft_stream && overlay->triangles.size() >
                kStreamTriangleChecks / (requested_fibers * carto::studio::kMaxFurStreamKnots)) {
                host_.studio_feedback_message() = "Stream chart inspection exceeds the work limit. Lower the fiber count.";
                host_.studio_feedback_error() = true;
                fur_draft_stroke.clear();
                return;
            }
            FurUvStrand strand{};
            strand.id = last_id + 1U;
            strand.path = std::move(path);
            strand.root_width_texels = fur_draft_root_width;
            strand.tip_width_texels = fur_draft_root_width * fur_draft_tip_fraction;
            strand.opacity = fur_draft_opacity;
            std::copy(fur_draft_root_color.begin(), fur_draft_root_color.end(), strand.root_linear_rgb.begin());
            std::copy(fur_draft_tip_color.begin(), fur_draft_tip_color.end(), strand.tip_linear_rgb.begin());
            std::vector<FurUvStrand> accepted;
            if (fur_draft_stream) {
                const carto::core::Vec2d extent{static_cast<double>(guides.width), static_cast<double>(guides.height)};
                auto candidates = carto::studio::fur_stream_candidates(strand, extent,
                    fur_draft_stream_fibers, fur_draft_stream_spread, fur_draft_stream_length);
                std::erase_if(candidates, [&](const auto& fiber) {
                    const carto::studio::FurGuideFootprint footprint{
                        extent, fiber.root_width_texels, fiber.tip_width_texels};
                    return carto::studio::fur_guide_chart(*overlay, fiber.path, chart, footprint) == nullptr;
                });
                accepted = std::move(candidates);
            } else {
                accepted.push_back(std::move(strand));
            }
            std::size_t segment_count = 0U;
            for (const auto* layer : {&guides.underfur_strands, &guides.guard_strands, &accepted}) {
                for (const auto& fiber : *layer) segment_count += fiber.path.size() - 1U;
            }
            if (accepted.empty()) {
                host_.studio_feedback_message() = "No fibers fit. Narrow the spread or width, or draw farther from the chart edge.";
                host_.studio_feedback_error() = true;
            } else if (segment_count > carto::biological::FurCoatTexture::kMaxSegments) {
                host_.studio_feedback_message() = "The stroke would exceed the coat's guide segment limit.";
                host_.studio_feedback_error() = true;
            } else {
                strands.reserve(strands.size() + accepted.size());
                stroke_sizes.reserve(stroke_sizes.size() + 1U);
                loaded.draft_history.record(carto::studio::FurGuideDraftHistory::capture(guides, layer_index));
                stroke_sizes.push_back(accepted.size());
                for (auto& fiber : accepted) {
                    fiber.id = ++last_id;
                    strands.push_back(std::move(fiber));
                }
                clear_review();
                host_.studio_feedback_message() = fur_draft_stream
                    ? "Added " + std::to_string(accepted.size()) + " of " + std::to_string(requested_fibers) + " fibers."
                    : "Added one fur guide.";
                host_.studio_feedback_error() = false;
            }
        }
        fur_draft_stroke.clear();
    }
    if (!layer_has_space) ImGui::TextDisabled("This layer has too little guide capacity for the stroke.");
    else if (!id_available) ImGui::TextDisabled("Too few strand IDs remain for the stroke.");
}

void MaterialStudio::draw_fur_coat_material(const UiSnapshot& snapshot,
                            std::optional<carto::scene::ObjectId> selected_object) {
    using carto::biological::FurCoatGuideMode;
    if (!ImGui::CollapsingHeader("Layered fur coat")) {
        fur_draft_stroke.clear();
        if (loaded_fur_coat) loaded_fur_coat->draft_knot_move.reset();
        return;
    }

    const auto report_error = [this](const std::string& message) {
        host_.studio_feedback_message() = message;
        host_.studio_feedback_error() = true;
    };
    const auto object = std::find_if(snapshot.objects.begin(), snapshot.objects.end(),
        [selected_object](const auto& view) { return selected_object == view.object.id; });
    const bool has_mesh = object != snapshot.objects.end() && object->object.mesh_asset && object->mesh_revision;
    bool editing = loaded_fur_coat && loaded_fur_coat->draft_target.has_value();
    const bool fixed_uv_set = editing || (loaded_fur_coat && loaded_fur_coat->source.mode == FurCoatGuideMode::artistic);
    ImGui::BeginDisabled(fixed_uv_set);
    ImGui::InputScalar("Fur UV set", ImGuiDataType_U32, &fur_coat_uv_set, nullptr, nullptr, "%u");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(loaded_fur_coat.has_value());
    if (ImGui::Button("Open fur guides (.cfur)...")) {
        if (const auto path = host_.studio_choose_file(false, FileDialogKind::fur_coat_guides)) {
            auto bytes = read_plugin_capture_file(*path, carto::biological::FurCoatGuideSource::kMaxBytes);
            if (!bytes) {
                report_error(bytes.error().message);
            } else {
                auto source = carto::biological::decode_fur_coat_guides(bytes.value());
                if (!source) {
                    report_error(source.error().message);
                } else {
                    loaded_fur_coat = LoadedFurCoatGuides{
                        std::move(source).value(), carto::assets::sha256(bytes.value()), {}, std::nullopt};
                    if (loaded_fur_coat->source.mode == FurCoatGuideMode::artistic)
                        fur_coat_uv_set = loaded_fur_coat->source.artistic_uv_set;
                    reviewed_fur_coat.reset();
                    fur_coat_justification.fill('\0');
                    host_.studio_feedback_message() = "Fur guides loaded for review.";
                    host_.studio_feedback_error() = false;
                }
            }
        }
    }
    ImGui::EndDisabled();
    if (!loaded_fur_coat) {
        std::optional<carto::project::BiologicalAuthoringKey> source_key;
        ImGui::Checkbox("Use authored biological layers", &fur_draft_biological_source);
        if (fur_draft_biological_source) {
            source_key.emplace(host_.studio_biological_source_namespace().data(), host_.studio_biological_asset_id());
            ImGui::TextDisabled("Biological source: %s / %llu", source_key->first.c_str(),
                static_cast<unsigned long long>(source_key->second));
            ImGui::InputScalar("Underfur layer ID", ImGuiDataType_U64, &fur_draft_underfur);
            ImGui::InputScalar("Guard hair layer ID", ImGuiDataType_U64, &fur_draft_guard);
        }
        ImGui::InputScalar("Coat width", ImGuiDataType_U32, &fur_draft_width);
        ImGui::InputScalar("Coat height", ImGuiDataType_U32, &fur_draft_height);
        ImGui::BeginDisabled(!snapshot.project_path || !has_mesh || fur_coat_uv_set == 0U ||
            (source_key && (fur_draft_underfur == 0U || fur_draft_guard == 0U)));
        if (ImGui::Button("Start fur guide draft")) {
            const carto::application::StaticMeshCopyBasis basis{object->object.id, *object->object.mesh_asset,
                *object->mesh_revision, snapshot.project_generation, snapshot.project_revision};
            auto draft = host_.studio_session().begin_fur_coat_guides(basis, source_key, fur_coat_uv_set,
                fur_draft_width, fur_draft_height, {fur_draft_underfur}, {fur_draft_guard});
            if (!draft) {
                report_error(draft.error().message);
            } else {
                loaded_fur_coat = LoadedFurCoatGuides{std::move(draft).value(), {}, {}, basis};
                host_.studio_feedback_message() = "Fur guide draft started on the selected mesh and UV set.";
                host_.studio_feedback_error() = false;
            }
        }
        ImGui::EndDisabled();
        return;
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear fur guides")) {
        loaded_fur_coat.reset();
        reviewed_fur_coat.reset();
        fur_draft_stroke.clear();
        fur_coat_justification.fill('\0');
        return;
    }

    auto& loaded = *loaded_fur_coat;
    const auto& guides = loaded.source;
    const bool artistic = guides.mode == FurCoatGuideMode::artistic;
    if (artistic) ImGui::TextDisabled("Artist guides bound to UV set %u", guides.artistic_uv_set);
    const auto matching_source = [&guides](const auto& source) {
        return source.payload_digest == guides.authoring_digest;
    };
    const auto source = std::find_if(snapshot.biological_sources.begin(),
        snapshot.biological_sources.end(), matching_source);
    const bool source_ready = artistic ? fur_coat_uv_set == guides.artistic_uv_set
        : source != snapshot.biological_sources.end() &&
            std::none_of(std::next(source), snapshot.biological_sources.end(), matching_source);
    if (!editing) {
        ImGui::BeginDisabled(!snapshot.project_path || !has_mesh || !source_ready || fur_coat_uv_set == 0U);
        if (ImGui::Button("Edit a copy on selected mesh")) {
            const carto::application::StaticMeshCopyBasis basis{object->object.id, *object->object.mesh_asset,
                *object->mesh_revision, snapshot.project_generation, snapshot.project_revision};
            const auto candidate = host_.studio_session().begin_fur_coat_guides(basis, artistic ? std::nullopt : std::optional{source->key},
                fur_coat_uv_set, guides.width, guides.height, guides.underfur, guides.guard_hair);
            if (!candidate) {
                report_error(candidate.error().message);
            } else if (candidate.value().surface_digest != guides.surface_digest ||
                       candidate.value().authoring_digest != guides.authoring_digest) {
                report_error("The guide file differs from the selected mesh or biological source.");
            } else {
                loaded.draft_target = basis;
                editing = true;
                reviewed_fur_coat.reset();
                fur_draft_stroke.clear();
                fur_coat_justification.fill('\0');
                host_.studio_feedback_message() = "Opened an editable guide copy.";
                host_.studio_feedback_error() = false;
            }
        }
        ImGui::EndDisabled();
    }
    const bool draft_current = !loaded.draft_target || (has_mesh &&
        loaded.draft_target->expected_project_generation == snapshot.project_generation &&
        loaded.draft_target->source == object->object.id &&
        loaded.draft_target->source_mesh == *object->object.mesh_asset &&
        loaded.draft_target->mesh_revision == *object->mesh_revision);
    if (loaded.draft_target && draft_current) draw_fur_guide_canvas(loaded, snapshot);
    if (!draft_current) {
        fur_draft_stroke.clear();
        loaded.draft_knot_move.reset();
        ImGui::TextDisabled("This draft belongs to a different mesh or an earlier mesh revision.");
    }
    ImGui::Text("%u x %u  |  %zu underfur, %zu guard strands", guides.width, guides.height,
        guides.underfur_strands.size(), guides.guard_strands.size());
    if (!editing) ImGui::TextDisabled("Guides SHA-256 %.12s", loaded.file_digest.hex().c_str());
    static const auto empty_skin_digest = carto::assets::sha256(std::span<const std::uint8_t>{});
    const auto material = carto::studio::find_material_source(snapshot.materials, selected_material_id);
    const bool direct_material = std::none_of(snapshot.material_graph_bindings.begin(),
        snapshot.material_graph_bindings.end(), [this](const auto& binding) { return binding.material == selected_material_id; });
    const bool material_skin_ready = direct_material && material != snapshot.materials.end() &&
        (!material->definition.base_color || material->definition.base_color.uv_set == fur_coat_uv_set);
    if (editing && ImGui::Checkbox("Use saved material base color as skin", &loaded.use_material_skin)) {
        reviewed_fur_coat.reset();
        fur_coat_justification.fill('\0');
    }
    const bool needs_skin = guides.skin_digest != empty_skin_digest;
    if (loaded.use_material_skin) {
        if (!material_skin_ready) ImGui::TextDisabled("Skin requires a direct material and matching base-color UV set.");
    } else if (needs_skin || editing) {
        if (needs_skin) {
            ImGui::TextDisabled("Skin SHA-256 %.12s  |  %s", guides.skin_digest.hex().c_str(),
                loaded.skin.empty() ? "required" : "verified");
        } else {
            ImGui::TextDisabled("Optional skin texture. Opaque materials require full composite coverage.");
        }
        if (ImGui::Button(editing ? "Set draft skin (PNG/TGA)..." : "Open matching skin (PNG/TGA)...")) {
            if (const auto path = host_.studio_choose_file(false, FileDialogKind::fur_coat_skin)) {
                auto bytes = read_plugin_capture_file(*path, carto::application::FurGuideSkin::kMaxEncodedBytes);
                if (!bytes) {
                    report_error(bytes.error().message);
                } else {
                    auto decoded = carto::application::decode_fur_guide_skin(bytes.value(), guides.width, guides.height,
                        editing ? std::nullopt : std::optional{guides.skin_digest});
                    if (!decoded) {
                        report_error(decoded.error().message);
                    } else {
                        loaded.skin = std::move(decoded).value();
                        if (editing) loaded.source.skin_digest = loaded.skin.sample_digest;
                        reviewed_fur_coat.reset();
                        fur_coat_justification.fill('\0');
                        host_.studio_feedback_message() = "Matching skin loaded for review.";
                        host_.studio_feedback_error() = false;
                    }
                }
            }
        }
        if (editing && (needs_skin || !loaded.skin.empty()) && ImGui::Button("Remove draft skin")) {
            loaded.skin = {};
            loaded.source.skin_digest = empty_skin_digest;
            reviewed_fur_coat.reset();
            fur_coat_justification.fill('\0');
        }
    }

    const bool target_ready = snapshot.project_path && object != snapshot.objects.end() &&
        object->object.mesh_asset && object->mesh_revision && material != snapshot.materials.end() &&
        !material_draft_dirty && !material_graph_draft_dirty && material_region_id != 0U &&
        fur_coat_uv_set != 0U;
    const bool has_both_layers = !guides.underfur_strands.empty() && !guides.guard_strands.empty();
    if (editing) {
        const bool save_skin_ready = loaded.use_material_skin || !needs_skin || !loaded.skin.empty();
        ImGui::BeginDisabled(!has_both_layers || !save_skin_ready || !fur_draft_stroke.empty());
        if (ImGui::Button("Save fur guides (.cfur)...")) {
            auto guide_request = carto::biological::FurCoatTextureRequest{guides.authoring_digest, guides.surface_digest,
                guides.width, guides.height, {guides.underfur, guides.underfur_strands}, {guides.guard_hair, guides.guard_strands},
                {}, guides.mode, guides.artistic_uv_set};
            if (!loaded.use_material_skin) {
                guide_request.skin_rgba = loaded.skin.rgba;
                guide_request.skin_rgba16 = loaded.skin.rgba16;
            }
            const auto encoded = carto::biological::encode_fur_coat_guides(guide_request,
                {guides.painted_strokes[0U], guides.painted_strokes[1U]});
            if (!encoded) {
                report_error(encoded.error().message);
            } else if (const auto path = host_.studio_choose_file(true, FileDialogKind::fur_coat_guides)) {
                const auto saved = write_fur_guide_file(*path, encoded.value());
                if (!saved) {
                    report_error(saved.error().message);
                } else {
                    host_.studio_feedback_message() = "Fur guide file saved.";
                    host_.studio_feedback_error() = false;
                }
            }
        }
        ImGui::EndDisabled();
        if (loaded.use_material_skin) ImGui::TextDisabled("Select material skin again after opening the guide file.");
    }
    ImGui::Checkbox("Separate strand relief by layer", &fur_coat_use_layer_relief);
    std::optional<carto::biological::FurLayerRelief> layer_relief;
    if (fur_coat_use_layer_relief) {
        ImGui::SliderFloat("Underfur relief", &fur_coat_underfur_relief, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Guard hair relief", &fur_coat_guard_relief, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        layer_relief = carto::biological::FurLayerRelief{fur_coat_underfur_relief, fur_coat_guard_relief};
    } else {
        ImGui::SliderFloat("Strand relief strength", &fur_coat_relief_strength, 0.0F, 1.0F,
            "%.2f", ImGuiSliderFlags_AlwaysClamp);
    }
    const double shared_relief = layer_relief ? 0.0 : fur_coat_relief_strength;
    ImGui::Checkbox("Layered fur roughness", &fur_coat_use_layer_roughness);
    std::optional<carto::application::FurLayerRoughness> layer_roughness;
    if (fur_coat_use_layer_roughness) {
        ImGui::SliderFloat("Underfur roughness", &fur_coat_underfur_roughness, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Guard hair roughness", &fur_coat_guard_roughness, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        layer_roughness = carto::application::FurLayerRoughness{fur_coat_underfur_roughness, fur_coat_guard_roughness};
    }
    ImGui::Checkbox("Layered fur occlusion", &fur_coat_use_layer_occlusion);
    std::optional<carto::biological::FurLayerOcclusion> layer_occlusion;
    if (fur_coat_use_layer_occlusion) {
        ImGui::SliderFloat("Underfur occlusion", &fur_coat_underfur_occlusion, 0.0F, 1.0F, "%.2f",
            ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Guard hair occlusion", &fur_coat_guard_occlusion, 0.0F, 1.0F, "%.2f",
            ImGuiSliderFlags_AlwaysClamp);
        layer_occlusion = carto::biological::FurLayerOcclusion{fur_coat_underfur_occlusion, fur_coat_guard_occlusion};
    }
    ImGui::Checkbox("Strand-aligned highlights", &fur_coat_use_layer_anisotropy);
    std::optional<carto::biological::FurLayerAnisotropy> layer_anisotropy;
    if (fur_coat_use_layer_anisotropy) {
        ImGui::SliderFloat("Underfur highlight direction strength", &fur_coat_underfur_anisotropy, 0.0F, 1.0F, "%.2f",
            ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Guard hair highlight direction strength", &fur_coat_guard_anisotropy, 0.0F, 1.0F, "%.2f",
            ImGuiSliderFlags_AlwaysClamp);
        layer_anisotropy = carto::biological::FurLayerAnisotropy{
            fur_coat_underfur_anisotropy, fur_coat_guard_anisotropy};
    }
    ImGui::SliderInt("UV gutter (texels)", &fur_coat_gutter_texels, 0,
        static_cast<int>(carto::production::kMaxBakePaddingTexels), "%d", ImGuiSliderFlags_AlwaysClamp);
    const auto gutter_texels = static_cast<std::uint32_t>(fur_coat_gutter_texels);
    const bool review_ready = target_ready && draft_current && source_ready && has_both_layers &&
        (loaded.use_material_skin ? material_skin_ready : (!needs_skin || !loaded.skin.empty())) &&
        fur_draft_stroke.empty();
    if (!has_both_layers) ImGui::TextDisabled("Draw at least one guide in each fur layer.");
    if (!source_ready) ImGui::TextDisabled(artistic ? "The UV set must match the artist guide file."
        : "These guides must match exactly one project biological source.");
    if (!target_ready) ImGui::TextDisabled("Save the project and select a mesh, its region material and UV set.");

    if (reviewed_fur_coat) {
        const auto& request = reviewed_fur_coat->review.request();
        if (!review_ready || request.target.expected_project_generation != snapshot.project_generation ||
            request.target.expected_project_revision != snapshot.project_revision ||
            request.target.source != object->object.id || request.target.source_mesh != *object->object.mesh_asset ||
            request.target.mesh_revision != *object->mesh_revision || request.material != material->id ||
            request.material_revision != material->revision || request.region != material_region_id ||
            request.uv_set != fur_coat_uv_set || request.relief_strength != shared_relief || request.layer_relief != layer_relief ||
            request.gutter_texels != gutter_texels || request.layer_roughness != layer_roughness ||
            request.layer_occlusion != layer_occlusion || request.layer_anisotropy != layer_anisotropy) {
            reviewed_fur_coat.reset();
            fur_coat_justification.fill('\0');
        }
    }
    ImGui::BeginDisabled(!review_ready);
    if (ImGui::Button("Review fur coat", ImVec2(-1, 26))) {
        carto::application::FurCoatMaterialRequest request{
            {object->object.id, *object->object.mesh_asset, *object->mesh_revision,
                snapshot.project_generation, snapshot.project_revision},
            artistic ? std::nullopt : std::optional{source->key}, guides.authoring_digest, material_region_id, fur_coat_uv_set,
            guides.width, guides.height, material->id, material->revision, guides.underfur, guides.guard_hair,
            guides.underfur_strands, guides.guard_strands,
            loaded.use_material_skin ? std::vector<std::uint8_t>{} : loaded.skin.rgba,
            guides.surface_digest, editing ? std::nullopt : std::optional{loaded.file_digest},
            guides.mode, loaded.use_material_skin, shared_relief, gutter_texels, layer_roughness, layer_relief,
            layer_occlusion, layer_anisotropy,
            loaded.use_material_skin ? std::vector<std::uint16_t>{} : loaded.skin.rgba16, guides.painted_strokes};
        reviewed_fur_coat.reset();
        auto review = host_.studio_session().begin_fur_coat_mesh_review(std::move(request));
        if (!review) {
            report_error(review.error().message);
        } else {
            reviewed_fur_coat.emplace(ReviewedFurCoat{std::move(review).value(), std::nullopt});
            host_.studio_feedback_message() = "Fur coat baked for review.";
            host_.studio_feedback_error() = false;
        }
    }
    ImGui::EndDisabled();
    if (!reviewed_fur_coat) return;

    const auto& fur_review = reviewed_fur_coat->review.coat();
    const auto& coat = fur_review.texture;
    const auto& region_mask = fur_review.region_coverage;
    constexpr std::array preview_names{
        "Underfur", "Guard hair", "Composite", "Region coverage", "Relief normal", "Roughness", "Occlusion", "Highlight direction"};
    const auto preview_available = [&](int index) {
        if (index == 4) return !fur_review.material_normal().empty();
        if (index == 5) return !fur_review.material_metallic_roughness_rgba.empty();
        if (index == 6) return !fur_review.material_occlusion_rgba.empty();
        if (index == 7) return !fur_review.material_anisotropy().empty();
        return index >= 0 && index < 4;
    };
    if (!preview_available(fur_coat_preview_layer)) fur_coat_preview_layer = 2;
    if (ImGui::BeginCombo("Fur preview layer", preview_names[static_cast<std::size_t>(fur_coat_preview_layer)])) {
        for (int index = 0; index < static_cast<int>(preview_names.size()); ++index) {
            if (!preview_available(index)) continue;
            const bool selected = index == fur_coat_preview_layer;
            if (ImGui::Selectable(preview_names[static_cast<std::size_t>(index)], selected)) fur_coat_preview_layer = index;
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::TextDisabled("Hover for exact texels  |  review %.12s", fur_review.review_digest.hex().c_str());
    const bool show_coverage = fur_coat_preview_layer == 3;
    const bool show_roughness = fur_coat_preview_layer == 5;
    const bool show_occlusion = fur_coat_preview_layer == 6;
    const bool show_anisotropy = fur_coat_preview_layer == 7;
    const std::span<const std::uint8_t> rgba = fur_coat_preview_layer == 0 ? std::span{coat.underfur_rgba}
        : fur_coat_preview_layer == 1 ? std::span{coat.guard_hair_rgba}
        : fur_coat_preview_layer == 4 ? fur_review.material_normal()
        : show_roughness ? std::span{fur_review.material_metallic_roughness_rgba}
        : show_occlusion ? std::span{fur_review.material_occlusion_rgba}
        : show_anisotropy ? fur_review.material_anisotropy() : fur_review.material_coat();
    const auto draw_preview = [&coat, &rgba, &region_mask, show_coverage, show_roughness](unsigned left, unsigned top, unsigned width, unsigned height,
                                              unsigned columns, unsigned rows, float scale) {
        const auto origin = ImGui::GetCursorScreenPos();
        auto* draw = ImGui::GetWindowDrawList();
        const float step_x = scale * static_cast<float>(width) / static_cast<float>(columns);
        const float step_y = scale * static_cast<float>(height) / static_cast<float>(rows);
        for (unsigned y = 0U; y < rows; ++y) {
            for (unsigned x = 0U; x < columns; ++x) {
                const ImVec2 min{origin.x + step_x * static_cast<float>(x), origin.y + step_y * static_cast<float>(y)};
                const ImVec2 max{origin.x + step_x * static_cast<float>(x + 1U), origin.y + step_y * static_cast<float>(y + 1U)};
                const auto u = left + (2U * x + 1U) * width / (2U * columns);
                const auto v = top + (2U * y + 1U) * height / (2U * rows);
                const auto texel = static_cast<std::size_t>(v) * coat.width + u;
                if (show_coverage) {
                    draw->AddRectFilled(min, max, region_mask[texel] != 0U
                        ? IM_COL32(184, 221, 124, 255) : IM_COL32(28, 32, 36, 255));
                    continue;
                }
                const auto i = 4U * texel;
                if (show_roughness) {
                    const auto roughness = rgba[i + 1U];
                    draw->AddRectFilled(min, max, IM_COL32(roughness, roughness, roughness, 255));
                    continue;
                }
                if (rgba[i + 3U] < 255U) {
                    const int gray = ((x / 4U + y / 4U) % 2U) == 0U ? 64 : 96;
                    draw->AddRectFilled(min, max, IM_COL32(gray, gray, gray, 255));
                }
                draw->AddRectFilled(min, max, IM_COL32(rgba[i], rgba[i + 1U], rgba[i + 2U], rgba[i + 3U]));
            }
        }
        ImGui::Dummy(ImVec2(scale * static_cast<float>(width), scale * static_cast<float>(height)));
    };
    const auto origin = ImGui::GetCursorScreenPos();
    const unsigned columns = std::min(48U, coat.width), rows = std::min(48U, coat.height);
    const float scale = std::clamp(ImGui::GetContentRegionAvail().x, 1.0F, 220.0F) /
        static_cast<float>(std::max(coat.width, coat.height));
    draw_preview(0U, 0U, coat.width, coat.height, columns, rows, scale);
    if (ImGui::IsItemHovered()) {
        const auto mouse = ImGui::GetMousePos();
        const auto texel_at = [scale](float offset, unsigned extent) {
            return static_cast<unsigned>(std::clamp(offset / scale, 0.0F, static_cast<float>(extent - 1U)));
        };
        const auto u = texel_at(mouse.x - origin.x, coat.width);
        const auto v = texel_at(mouse.y - origin.y, coat.height);
        const unsigned width = std::min(25U, coat.width), height = std::min(25U, coat.height);
        const auto left = std::clamp(u, width / 2U, coat.width - width + width / 2U) - width / 2U;
        const auto top = std::clamp(v, height / 2U, coat.height - height + height / 2U) - height / 2U;
        const auto i = 4U * (static_cast<std::size_t>(v) * coat.width + u);
        ImGui::BeginTooltip();
        if (show_coverage) {
            ImGui::Text("Texel (%u, %u)  %s", u, v,
                region_mask[i / 4U] != 0U ? "Covered" : "Outside region");
        } else if (show_roughness) {
            ImGui::Text("Texel (%u, %u)  Roughness %u  Metallic %u", u, v,
                static_cast<unsigned>(rgba[i + 1U]), static_cast<unsigned>(rgba[i + 2U]));
        } else if (show_occlusion) {
            ImGui::Text("Texel (%u, %u)  Ambient visibility %u / 255", u, v, static_cast<unsigned>(rgba[i]));
        } else if (show_anisotropy) {
            ImGui::Text("Texel (%u, %u)  Tangent %u  Bitangent %u  Strength %u", u, v,
                static_cast<unsigned>(rgba[i]), static_cast<unsigned>(rgba[i + 1U]),
                static_cast<unsigned>(rgba[i + 2U]));
        } else {
            ImGui::Text("Texel (%u, %u)  RGBA %u %u %u %u", u, v,
                static_cast<unsigned>(rgba[i]), static_cast<unsigned>(rgba[i + 1U]),
                static_cast<unsigned>(rgba[i + 2U]), static_cast<unsigned>(rgba[i + 3U]));
        }
        draw_preview(left, top, width, height, width, height, 6.0F);
        const auto min = ImGui::GetItemRectMin();
        const ImVec2 p{min.x + 6.0F * static_cast<float>(u - left), min.y + 6.0F * static_cast<float>(v - top)};
        ImGui::GetWindowDrawList()->AddRect(p, {p.x + 6.0F, p.y + 6.0F}, IM_COL32_WHITE);
        ImGui::EndTooltip();
    }
    const bool angle_changed = ImGui::SliderFloat("Mesh azimuth", &fur_coat_preview_angle,
        -180.0F, 180.0F, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
    const bool elevation_changed = ImGui::SliderFloat("Mesh elevation", &fur_coat_preview_elevation,
        -75.0F, 75.0F, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
    const bool frame_changed = ImGui::Checkbox("Frame fur region", &fur_coat_preview_region);
    if (angle_changed || elevation_changed || frame_changed) reviewed_fur_coat->mesh_preview.reset();
    if (ImGui::Button("Compare coat on mesh", ImVec2(-1, 26))) {
        auto& review = *reviewed_fur_coat;
        review.mesh_preview.reset();
        auto rendered = host_.studio_session().render_fur_coat_comparison(review.review,
            {fur_coat_preview_angle * (std::numbers::pi / 180.0),
             fur_coat_preview_elevation * (std::numbers::pi / 180.0), fur_coat_preview_region});
        if (!rendered) report_error(rendered.error().message);
        else {
            review.mesh_preview = std::move(rendered).value();
            host_.studio_feedback_message() = "Rendered both coat views at the same angle.";
            host_.studio_feedback_error() = false;
        }
    }
    if (reviewed_fur_coat->mesh_preview) {
        const auto& comparison = *reviewed_fur_coat->mesh_preview;
        const float width = ImGui::GetContentRegionAvail().x;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const bool side_by_side = width >= 440.0F + spacing;
        const float side = std::clamp(side_by_side ? (width - spacing) * 0.5F : width, 1.0F, 320.0F);
        using PreviewPixel = std::array<std::uint32_t, 2U>;
        const auto draw_view = [side](const carto::application::FurCoatPreviewView& view, const char* title)
            -> std::optional<PreviewPixel> {
            ImGui::BeginGroup();
            ImGui::TextUnformatted(title);
            if (view.visible_region_pixels == 0U) ImGui::TextDisabled("Region hidden");
            else ImGui::TextDisabled("Region coverage %zu px", view.visible_region_pixels);
            const auto& image = view.image;
            const auto origin = ImGui::GetCursorScreenPos();
            constexpr unsigned samples = 96U;
            const float step = side / samples;
            auto* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(origin, {origin.x + side, origin.y + side}, IM_COL32(29, 31, 35, 255));
            for (unsigned y = 0U; y < samples; ++y) {
                for (unsigned x = 0U; x < samples; ++x) {
                    const auto u = (2U * x + 1U) * image.width / (2U * samples);
                    const auto v = (2U * y + 1U) * image.height / (2U * samples);
                    const auto i = 4U * (static_cast<std::size_t>(v) * image.width + u);
                    const auto& rgba = image.display_rgba8;
                    const ImVec2 min{origin.x + static_cast<float>(x) * step, origin.y + static_cast<float>(y) * step};
                    const ImVec2 max{origin.x + static_cast<float>(x + 1U) * step, origin.y + static_cast<float>(y + 1U) * step};
                    draw->AddRectFilled(min, max, IM_COL32(rgba[i], rgba[i + 1U], rgba[i + 2U], rgba[i + 3U]));
                }
            }
            ImGui::Dummy({side, side});
            std::optional<PreviewPixel> hovered;
            if (ImGui::IsItemHovered()) {
                const auto mouse = ImGui::GetMousePos();
                const auto pixel = [side](float offset, std::uint32_t extent) {
                    const auto coordinate = std::clamp(offset / side, 0.0F, 1.0F);
                    return std::min(extent - 1U, static_cast<std::uint32_t>(coordinate * static_cast<float>(extent)));
                };
                hovered = PreviewPixel{pixel(mouse.x - origin.x, image.width),
                    pixel(mouse.y - origin.y, image.height)};
            }
            ImGui::EndGroup();
            return hovered;
        };
        const auto original_pixel = draw_view(comparison.original, "Original material");
        if (side_by_side) ImGui::SameLine();
        const auto coat_pixel = draw_view(comparison.coat, "Reviewed coat");
        const auto hovered = original_pixel ? original_pixel : coat_pixel;
        if (hovered) {
            const auto [u, v] = *hovered;
            ImGui::BeginTooltip();
            ImGui::Text("Render pixel (%u, %u)", u, v);
            const auto draw_detail = [u, v](const carto::application::FurCoatPreviewView& view, const char* title) {
                const auto& image = view.image;
                if (u >= image.width || v >= image.height) return;
                constexpr float scale = 5.0F;
                const auto width = std::min(21U, image.width);
                const auto height = std::min(21U, image.height);
                const auto left = std::min(u - std::min(u, width / 2U), image.width - width);
                const auto top = std::min(v - std::min(v, height / 2U), image.height - height);
                ImGui::BeginGroup();
                ImGui::TextUnformatted(title);
                const auto origin = ImGui::GetCursorScreenPos();
                auto* draw = ImGui::GetWindowDrawList();
                const auto& rgba = image.display_rgba8;
                for (std::uint32_t y = 0U; y < height; ++y) {
                    for (std::uint32_t x = 0U; x < width; ++x) {
                        const auto offset = 4U * (static_cast<std::size_t>(y + top) * image.width + x + left);
                        const ImVec2 min{origin.x + static_cast<float>(x) * scale, origin.y + static_cast<float>(y) * scale};
                        draw->AddRectFilled(min, {min.x + scale, min.y + scale},
                            IM_COL32(rgba[offset], rgba[offset + 1U], rgba[offset + 2U], rgba[offset + 3U]));
                    }
                }
                const ImVec2 sample{origin.x + static_cast<float>(u - left) * scale, origin.y + static_cast<float>(v - top) * scale};
                draw->AddRect(sample, {sample.x + scale, sample.y + scale}, IM_COL32_WHITE);
                ImGui::Dummy({static_cast<float>(width) * scale, static_cast<float>(height) * scale});
                ImGui::EndGroup();
            };
            draw_detail(comparison.original, "Original");
            ImGui::SameLine();
            draw_detail(comparison.coat, "Coat");
            ImGui::EndTooltip();
        }
    }
    ImGui::InputText("Fur coat justification", fur_coat_justification.data(), fur_coat_justification.size());
    const std::string_view reason(fur_coat_justification.data());
    ImGui::BeginDisabled(reason.find_first_not_of(" \t\r\n\v\f") == std::string_view::npos);
    if (ImGui::Button("Apply reviewed fur coat", ImVec2(-1, 26))) {
        auto action = std::move(reviewed_fur_coat->review).take_apply_action(std::string(reason));
        reviewed_fur_coat.reset();
        static_cast<void>(host_.studio_dispatch(std::move(action)));
        fur_coat_justification.fill('\0');
    }
    ImGui::EndDisabled();
}

void MaterialStudio::draw_generated_surfaces(const UiSnapshot& snapshot) {
    ImGui::SeparatorText("Generated surfaces");
#ifndef CARTO_HAS_SURFACE_PROVIDER
    (void)snapshot;
    ImGui::TextDisabled("This build has no surface generators. Import a material library instead.");
#else
    using namespace std::chrono_literals;
    namespace cp = carto::procedural;
    if (surface_generators.empty()) surface_generators = carto::surface_provider::make_provider()->descriptors();
    if (surface_generators.empty()) return;
    const auto title = [](std::string text) { // "looks.stone" reads as "Stone"
        if (const auto dot = text.rfind('.'); dot != std::string::npos) text.erase(0U, dot + 1U);
        std::ranges::replace(text, '_', ' ');
        if (!text.empty() && text.front() >= 'a' && text.front() <= 'z') text.front() = static_cast<char>(text.front() - 'a' + 'A');
        return text;
    };
    const auto select = [&](const cp::GeneratorDescriptor& generator) {
        surface_recipe.generator = generator.id;
        surface_recipe.version = generator.version;
        surface_recipe.numbers.clear();
        surface_recipe.choices.clear();
        for (const auto& parameter : generator.parameters) {
            if (parameter.kind == cp::ParameterKind::choice) surface_recipe.choices[parameter.name] = parameter.default_choice;
            else surface_recipe.numbers[parameter.name] = parameter.default_number;
        }
    };
    const cp::GeneratorDescriptor* active = nullptr;
    for (const auto& generator : surface_generators) if (generator.id == surface_recipe.generator) active = &generator;
    if (!active) { active = &surface_generators.front(); select(*active); }
    if (ImGui::BeginCombo("Kind", title(active->id).c_str())) {
        for (const auto& generator : surface_generators) {
            ImGui::PushID(generator.id.c_str());
            if (ImGui::Selectable(title(generator.id).c_str(), &generator == active)) { active = &generator; select(generator); }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    // The swatch is a lit patch of the real maps, generated off the UI thread.
    constexpr std::uint32_t side = 64U;
    auto preview = surface_recipe;
    if (const auto* size = active->find("size"); size && std::ranges::count(size->choices, std::string("512"))) preview.choices["size"] = "512";
    const auto serialized = preview.serialize();
    const std::string key = serialized ? serialized.value() : std::string{};
    if (surface_swatch_task.valid() && surface_swatch_task.wait_for(0ms) == std::future_status::ready) surface_swatch = surface_swatch_task.get();
    if (surface_swatch.key != key && !surface_swatch_task.valid()) {
        surface_swatch_task = std::async(std::launch::async, [key, preview] {
            SurfaceSwatch out{key, {}, {}};
            const auto made = cp::generate_surface(*carto::surface_provider::make_provider(), preview);
            if (!made) { out.error = made.error().message; return out; }
            const auto& m = made.value().maps;
            const auto linear = [](int v) { const double c = v / 255.0; return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
            const double up = m.normal_convention == cp::NormalConvention::opengl ? 1.0 : -1.0;
            const std::uint32_t width = m.base_color.width, height = m.base_color.height;
            // Cards show whole; tiles show a quarter at a readable scale.
            const std::uint32_t crop = m.wraps_u && m.wraps_v ? 2U : 1U;
            const std::uint32_t step = std::max(1U, std::min(width, height) / (side * crop));
            for (std::uint32_t y = 0U; y < side; ++y) for (std::uint32_t x = 0U; x < side; ++x) {
                std::array<double, 3U> sum{};
                for (std::uint32_t j = 0U; j < step; ++j) for (std::uint32_t i = 0U; i < step; ++i) {
                    const std::size_t at = (std::size_t{(y * step + j) % height} * width + (x * step + i) % width) * 4U;
                    const auto& n = m.normal.rgba;
                    const double nx = n[at] / 127.5 - 1.0, ny = up * (n[at + 1U] / 127.5 - 1.0), nz = n[at + 2U] / 127.5 - 1.0;
                    const double light = (0.30 + 0.95 * std::max(0.0, -0.50 * nx + 0.55 * ny + 0.67 * nz)) *
                        (0.4 + 0.6 * m.occlusion_roughness_metallic.rgba[at] / 255.0);
                    const double alpha = m.base_color.rgba[at + 3U] / 255.0;
                    for (std::size_t c = 0U; c < 3U; ++c)
                        sum[c] += alpha * light * linear(m.base_color.rgba[at + c]) + (1.0 - alpha) * 0.03;
                }
                const auto channel = [&](std::size_t c) {
                    const double v = std::clamp(sum[c] / (step * step), 0.0, 1.0);
                    return static_cast<int>(255.0 * (v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055) + 0.5);
                };
                out.pixels.push_back(IM_COL32(channel(0U), channel(1U), channel(2U), 255));
            }
            return out;
        });
    }
    const float extent = std::min(ImGui::GetContentRegionAvail().x, 12.0F * ImGui::GetFontSize());
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy({extent, extent});
    auto* draw = ImGui::GetWindowDrawList();
    if (surface_swatch.pixels.size() == side * side) {
        const float cell = extent / side;
        for (std::uint32_t y = 0U; y < side; ++y) for (std::uint32_t x = 0U; x < side; ++x) {
            const ImVec2 corner{origin.x + static_cast<float>(x) * cell, origin.y + static_cast<float>(y) * cell};
            draw->AddRectFilled(corner, {corner.x + cell, corner.y + cell}, surface_swatch.pixels[y * side + x]);
        }
    }
    draw->AddRect(origin, {origin.x + extent, origin.y + extent}, ImGui::GetColorU32(ImGuiCol_Border));
    if (surface_swatch.key != key)
        draw->AddText({origin.x + 8.0F, origin.y + 8.0F}, ImGui::GetColorU32(ImGuiCol_Text), "Updating...");
    else if (!surface_swatch.error.empty()) ImGui::TextWrapped("%s", surface_swatch.error.c_str());

    for (const auto& parameter : active->parameters) {
        ImGui::PushID(parameter.name.c_str());
        const std::string label = title(parameter.name);
        if (parameter.kind == cp::ParameterKind::choice) {
            auto& value = surface_recipe.choices[parameter.name];
            if (ImGui::BeginCombo(label.c_str(), title(value).c_str())) {
                for (const auto& option : parameter.choices)
                    if (ImGui::Selectable(title(option).c_str(), option == value)) value = option;
                ImGui::EndCombo();
            }
        } else {
            auto& value = surface_recipe.numbers[parameter.name];
            ImGui::SliderScalar(label.c_str(), ImGuiDataType_Double, &value, &parameter.minimum, &parameter.maximum,
                                parameter.kind == cp::ParameterKind::integer ? "%.0f" : "%.3f", ImGuiSliderFlags_AlwaysClamp);
            if (parameter.kind == cp::ParameterKind::integer) value = std::round(value);
        }
        ImGui::PopID();
    }
    const std::uint64_t one = 1U;
    ImGui::InputScalar("Pattern seed", ImGuiDataType_U64, &surface_recipe.seed, &one);
    if (ImGui::InputDouble("Repeats across UV", &surface_repeats, 1.0, 4.0, "%.2f"))
        surface_repeats = std::isfinite(surface_repeats) ? std::clamp(surface_repeats, 0.01, 1000.0) : 1.0;

    if (surface_task.valid() && surface_task.wait_for(0ms) == std::future_status::ready) {
        auto job = surface_task.get();
        if (!job.library) {
            host_.studio_feedback_message() = job.library.error().message;
            host_.studio_feedback_error() = true;
        } else if (job.project_generation == snapshot.project_generation) { // never add to a project opened since
            host_.studio_dispatch(carto::application::ImportGltfMaterialLibraryAction{
                snapshot.project_generation, snapshot.project_revision, std::move(job.library.value()), true,
                std::move(job.recipe)});
        }
    }
    const bool busy = surface_task.valid();
    ImGui::BeginDisabled(!snapshot.project_path || busy);
    if (ImGui::Button(busy ? "Generating..." : "Add surface to project", ImVec2(-1, 28))) {
        // An invalid recipe gives no text here and its error from the job.
        const auto text = cp::canonical_recipe_text(*active, surface_recipe);
        surface_task = std::async(std::launch::async,
            [generation = snapshot.project_generation, recipe = surface_recipe, repeats = surface_repeats,
             name = cp::recipe_display_name(*active, surface_recipe),
             recipe_text = text ? text.value() : std::string{}] {
                const auto made = cp::generate_surface(*carto::surface_provider::make_provider(), recipe);
                if (!made) return SurfaceJob{generation, {}, carto::core::Result<std::vector<std::uint8_t>>::failure(made.error())};
                return SurfaceJob{generation, recipe_text, carto::io::encode_surface_glb(made.value().maps, name, repeats)};
            });
    }
    ImGui::EndDisabled();
    if (!snapshot.project_path) ImGui::TextDisabled("Save the project to add surfaces.");
#endif
}

void MaterialStudio::draw_instrument(const UiSnapshot& snapshot, bool& open) {
    if (!host_.studio_begin_instrument(snapshot, carto::ui::WorkbenchInstrument::material,
                          "Material", open, ImVec2(-8, 390),
                          ImVec2(340, 520), snapshot.colors.accent_secondary)) return;

    std::optional<carto::application::PendingMeshReimportBlobReview>
        pending_mesh_reimport;
    if (host_.studio_source_mesh_reimport_review().has_value() &&
        host_.studio_source_mesh_reimport_review()->project_generation == snapshot.project_generation &&
        host_.studio_source_mesh_reimport_review()->project_revision == snapshot.project_revision &&
        snapshot.project_path.has_value() && *snapshot.project_path == host_.studio_source_mesh_reimport_review()->project_path &&
        !host_.studio_source_mesh_reimport_review()->candidate_source_digest.is_zero()) {
        pending_mesh_reimport = carto::application::PendingMeshReimportBlobReview{
            host_.studio_source_mesh_reimport_review()->project_generation,
            host_.studio_source_mesh_reimport_review()->project_revision,
            host_.studio_source_mesh_reimport_review()->source_identity,
            host_.studio_source_mesh_reimport_review()->source_generation,
            host_.studio_source_mesh_reimport_review()->source_digest,
            host_.studio_source_mesh_reimport_review()->candidate_source_digest};
    }
    const bool source_blob_inventory_current = host_.studio_source_blob_inventory().has_value() &&
        host_.studio_source_blob_inventory_project_generation() == snapshot.project_generation &&
        host_.studio_source_blob_inventory_project_revision() == snapshot.project_revision &&
        host_.studio_source_blob_inventory_project_path() == snapshot.project_path &&
        host_.studio_source_blob_inventory_pending_mesh_review() == pending_mesh_reimport;

    ImGui::TextDisabled("Project-owned PBR source · .carto persisted");
    ImGui::Checkbox("Live apply when an edit finishes", &material_live_apply);
    if (material_source_review) {
        ImGui::TextWrapped("Pending material proposal: compare the saved and proposed values below. Acceptance revalidates this session, project and revisions.");
        const auto show_material = [](const carto::render::StandardMaterial& value) {
            ImGui::Text("Base RGBA: %.3f %.3f %.3f %.3f", value.base_color_factor.x, value.base_color_factor.y, value.base_color_factor.z, value.base_color_factor.w);
            ImGui::Text("Metallic %.3f / Roughness %.3f", value.metallic, value.roughness);
            ImGui::Text("Normal strength %.3f / AO %.3f", value.normal_scale, value.occlusion_strength);
            ImGui::Text("Emission %.3f %.3f %.3f x %.3f", value.emissive_factor.x, value.emissive_factor.y, value.emissive_factor.z, value.emissive_strength);
            ImGui::Text("F0 %.3f / Coat %.3f / Coat roughness %.3f", value.dielectric_f0, value.clearcoat, value.clearcoat_roughness);
            ImGui::Text("Coat normal scale %.3f", value.clearcoat_normal_scale);
            ImGui::Text("IOR %.3f / Transmission %.3f / Thickness %.3f m", value.ior, value.transmission, value.thickness);
            ImGui::Text("Absorption %.3f %.3f %.3f at %.3f m", value.attenuation_color.x, value.attenuation_color.y, value.attenuation_color.z, value.attenuation_distance);
            ImGui::Text("Anisotropy %.3f / Rotation %.3f rad", value.anisotropy, value.anisotropy_rotation);
            ImGui::Text("Alpha mode %d / Cutoff %.3f", static_cast<int>(value.alpha_mode), value.alpha_cutoff);
            const auto show_map = [](const char* label, const carto::render::TextureRef& ref) {
                ImGui::Text("%s: source %llu / UV %llu / sampler %llu", label,
                    static_cast<unsigned long long>(ref.asset), static_cast<unsigned long long>(ref.uv_set), static_cast<unsigned long long>(ref.sampler));
                if (!ref) return;
                ImGui::Text("Offset %.3f %.3f / Scale %.3f %.3f", ref.transform.offset.x, ref.transform.offset.y, ref.transform.scale.x, ref.transform.scale.y);
                ImGui::Text("Pivot %.3f %.3f / Rotation %.3f rad", ref.transform.pivot.x, ref.transform.pivot.y, ref.transform.rotation);
                ImGui::Text("Space: %s / Normal: %s", ref.interpretation == carto::render::TextureInterpretation::linear ? "linear" : ref.interpretation == carto::render::TextureInterpretation::srgb ? "sRGB" : "slot default",
                    ref.normal_convention == carto::render::NormalConvention::opengl_y_plus ? "Y+" : "Y-");
                constexpr const char* channels[]{"R","G","B","A","1-R","1-G","1-B","1-A","0","1"};
                ImGui::Text("RGBA channels: %s %s %s %s", channels[static_cast<unsigned>(ref.channels.rgba[0])], channels[static_cast<unsigned>(ref.channels.rgba[1])], channels[static_cast<unsigned>(ref.channels.rgba[2])], channels[static_cast<unsigned>(ref.channels.rgba[3])]);
            };
            show_map("Base color", value.base_color); show_map("Metal/rough", value.metallic_roughness);
            show_map("Normal", value.normal); show_map("AO", value.occlusion); show_map("Emission", value.emissive);
            show_map("Transmission", value.transmission_map); show_map("Thickness", value.thickness_map);
            show_map("Anisotropy", value.anisotropy_map); show_map("Clearcoat", value.clearcoat_map);
            show_map("Clearcoat roughness", value.clearcoat_roughness_map); show_map("Clearcoat normal", value.clearcoat_normal_map);
        };
        if (ImGui::TreeNode("Before proposal")) {
            ImGui::BeginChild("before source", ImVec2(0, 120), true);
            show_material(material_review_before);
            ImGui::EndChild(); ImGui::TreePop();
        }
        if (ImGui::TreeNode("After proposal")) {
            ImGui::BeginChild("after source", ImVec2(0, 120), true);
            show_material(material_review_after);
            ImGui::EndChild(); ImGui::TreePop();
        }
        ImGui::InputText("Acceptance reason", material_review_reason.data(), material_review_reason.size());
        if (ImGui::Button("Accept reviewed texturing change", ImVec2(-1, 26))) {
            const auto accepted = host_.studio_ui().commit_texturing_review(*material_source_review, material_review_reason.data());
            host_.studio_feedback_error() = !accepted;
            host_.studio_feedback_message() = accepted ? "Reviewed texturing command committed through project history." : accepted.error().message;
            if (accepted) { material_source_review.reset(); material_draft_dirty = false; material_draft_loaded = false; }
        }
        if (ImGui::Button("Cancel texturing proposal", ImVec2(-1, 24))) material_source_review.reset();
    }
    ImGui::TextWrapped("Edits use reversible project commands. Enable Rendered viewport in the work-surface toolbar to inspect shading; viewport mesh gestures then require a restart. Material and UV panel commands remain available.");
    ImGui::TextWrapped("Height maps can be baked and retained, but this renderer has no height/displacement material slot. UDIM baking does not imply UDIM material sampling. Optical V5 texture maps are unsupported; scalar optical controls are available.");
    ImGui::TextWrapped(
        "Edit PBR factors and bounded UV/texture graphs. "
        "Surface-input nodes and unsupported outputs fail visibly.");
    ImGui::Separator();

    draw_generated_surfaces(snapshot);
    ImGui::Separator();
    ImGui::TextDisabled("Texture source records");
    ImGui::BeginDisabled(!snapshot.project_path);
    if (ImGui::Button("Add 24 plain color presets", ImVec2(-1, 28))) {
        const auto library = ::studio::kStarterMaterialLibrary;
        std::vector<std::uint8_t> bytes(library.begin(), library.end());
        host_.studio_dispatch(carto::application::ImportGltfMaterialLibraryAction{
            snapshot.project_generation, snapshot.project_revision, std::move(bytes), true});
    }
    ImGui::EndDisabled();
    ImGui::TextWrapped("Plain presets are uniform colors without texture. Generated surfaces above carry textures.");
    ImGui::Checkbox("I own or may reuse the imported material library",&material_library_rights_confirmed);
    ImGui::BeginDisabled(!snapshot.project_path||!material_library_rights_confirmed);
    if(ImGui::Button("Import GLTF/GLB material library...",ImVec2(-1,28))) {
        if(auto path=host_.studio_choose_file(false,FileDialogKind::material_library)) {
            std::ifstream input(*path,std::ios::binary|std::ios::ate);const auto size=input?input.tellg():std::streampos(-1);
            if(size<=0||size>std::streamoff(128U*1024U*1024U)){host_.studio_feedback_message()="Material library must be readable and within 128 MiB.";host_.studio_feedback_error()=true;}
            else {
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));input.seekg(0);input.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
                if(input)host_.studio_dispatch(carto::application::ImportGltfMaterialLibraryAction{snapshot.project_generation,snapshot.project_revision,std::move(bytes),true});
                else {host_.studio_feedback_message()="Material library read failed; prior materials retained.";host_.studio_feedback_error()=true;}
            }
        }
    }
    ImGui::EndDisabled();
    ImGui::TextWrapped("Material library: embedded PNG/JPEG sources only. Assign an imported material below. To include geometry and hierarchy, use File > Import Mesh with GLTF/GLB.");
    ImGui::BeginDisabled(!snapshot.project_path.has_value());
    if (ImGui::Button("Import Texture Source…", ImVec2(-1, 28))) {
        const auto path = host_.studio_choose_file(false, FileDialogKind::texture_source);
        if (path.has_value()) {
            const auto imported = host_.studio_ui().import_material_texture(*path);
            host_.studio_feedback_error() = !imported;
            host_.studio_feedback_message() = imported
                ? "Texture source imported; bind it to a supported material slot."
                : imported.error().message;
        }
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled("PFM: scene-linear Rec.709 RGB float, base-color or emissive slot.");
    if (!snapshot.project_path.has_value()) {
        ImGui::TextDisabled("Save this project before importing texture sources.");
    }
    if (snapshot.texture_sources.empty()) {
        ImGui::TextDisabled("No texture sources in this project.");
    } else {
        for (const auto& texture : snapshot.texture_sources) {
            const std::string texture_label = texture.name + " · " +
                carto::assets::texture_source_format_name(texture.format) + " · " +
                std::to_string(texture.width) + "×" + std::to_string(texture.height);
            ImGui::TextWrapped("%s", texture_label.c_str());
            ImGui::TextDisabled("ID %llu · rev %llu · SHA-256 %.12s",
                static_cast<unsigned long long>(texture.id),
                static_cast<unsigned long long>(texture.revision.value()),
                texture.content_digest.hex().c_str());
            const auto texture_blob_status = carto::studio::source_blob_integrity_status(
                host_.studio_source_blob_inventory().has_value() ? &*host_.studio_source_blob_inventory() : nullptr,
                source_blob_inventory_current, texture.content_digest);
            ImGui::TextDisabled(
                "Stored texture bytes: %s · original source currentness unknown",
                carto::studio::source_blob_integrity_label(texture_blob_status).data());
            std::string texture_action_id = std::to_string(texture.id);
            ImGui::PushID(texture_action_id.c_str());
            ImGui::BeginDisabled(!snapshot.project_path.has_value());
            if (ImGui::Button("Reimport Source…", ImVec2(-1, 24))) {
                const auto path = host_.studio_choose_file(false, FileDialogKind::texture_source);
                if (path.has_value()) {
                    const auto reimported = host_.studio_ui().reimport_material_texture(texture.id, *path);
                    host_.studio_feedback_error() = !reimported;
                    host_.studio_feedback_message() = reimported
                        ? "Texture source updated · stable material bindings retained."
                        : reimported.error().message;
                }
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }
    ImGui::Separator();

    const auto bake_target = host_.studio_uv_target_object(snapshot);
    ImGui::BeginDisabled(!snapshot.project_path || !bake_target || !selected_material_id || material_draft_dirty);
    if (ImGui::Button("Adopt published AO / tangent normal...", ImVec2(-1, 26))) {
        if (const auto path = host_.studio_choose_file(false, FileDialogKind::bake_receipt_manifest)) {
            const auto adopted = host_.studio_ui().adopt_baked_material_map(*path, *bake_target, selected_material_id,
                "Human selected this published bake for the current material");
            host_.studio_feedback_error() = !adopted;
            host_.studio_feedback_message() = adopted ? "Bake retained with its receipt and assigned to the material. Undo restores the previous map." : adopted.error().message;
        }
    }
    if (host_.studio_completed_bake_manifest() && ImGui::Button("Adopt last completed bake", ImVec2(-1, 26))) {
        const auto adopted = host_.studio_ui().adopt_baked_material_map(*host_.studio_completed_bake_manifest(), *bake_target, selected_material_id,
            "Human adopted the last completed bake into the current material");
        host_.studio_feedback_error() = !adopted;
        host_.studio_feedback_message() = adopted ? "Completed bake assigned through project history." : adopted.error().message;
    }
    if (host_.studio_completed_bake_manifest() && host_.studio_completed_bake_has_padding() &&
        ImGui::Button("Adopt last padded bake", ImVec2(-1, 26))) {
        const auto manifest = host_.studio_completed_bake_manifest()->parent_path() /
            carto::desktop::bake_workflow_detail::kBakePaddingReceipts;
        const auto adopted = host_.studio_ui().adopt_baked_material_map(manifest, *bake_target, selected_material_id,
            "Human selected the padded bake for the current material");
        host_.studio_feedback_error() = !adopted;
        host_.studio_feedback_message() = adopted ? "Padded bake assigned through project history." : adopted.error().message;
    }
    ImGui::EndDisabled();
    ImGui::TextWrapped("Adoption requires current source and target meshes from this project, one tile at (0,0), and AO or a complete tangent-normal output. Padded maps also require the original bake receipt.");

    if (snapshot.materials.empty()) {
        ImGui::TextDisabled("No material sources in this project.");
        if (material_draft_dirty && ImGui::Button("Discard unavailable material draft", ImVec2(-1, 24))) {
            material_draft_dirty = false;
            material_draft_loaded = false;
        }
    } else {
        if (std::none_of(snapshot.materials.begin(), snapshot.materials.end(),
                [this](const auto& value) { return value.id == selected_material_id; })) {
            selected_material_id = snapshot.materials.front().id;
            if (!material_draft_dirty) material_draft_loaded = false;
        }
        auto selected = carto::studio::find_material_source(snapshot.materials, selected_material_id);
        const std::string preview = selected == snapshot.materials.end()
            ? "Select material" : selected->name;
        ImGui::BeginDisabled(material_draft_dirty);
        if (ImGui::BeginCombo("Material source", preview.c_str())) {
            for (const auto& material : snapshot.materials) {
                const auto widget_id = carto::studio::material_source_widget_id(
                    snapshot.project_generation, material.id);
                ImGui::PushID(widget_id.c_str());
                const std::string label = material.name + "  ·  rev " +
                    std::to_string(material.revision.value());
                if (ImGui::Selectable(label.c_str(), material.id == selected_material_id)) {
                    selected_material_id = material.id;
                    material_draft_loaded = false;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();

        // The combo can change the selected ID this frame. Never load or
        // apply a draft through the iterator for the previous selection.
        selected = carto::studio::find_material_source(snapshot.materials, selected_material_id);
        if (selected != snapshot.materials.end()) {
            const carto::studio::MaterialDraftIdentity source_identity{
                snapshot.project_generation, selected->id, selected->revision};
            const auto draft_state = carto::studio::material_draft_state(
                material_draft_loaded, material_draft_dirty,
                material_draft_identity, source_identity);
            if (draft_state == carto::studio::MaterialDraftState::reload) {
                material_draft = selected->definition;
                material_draft_identity = source_identity;
                material_draft_loaded = true;
                material_draft_dirty = false;
            }
            bool material_draft_stale = draft_state == carto::studio::MaterialDraftState::stale;
            const auto material_widget_id = carto::studio::material_source_widget_id(
                snapshot.project_generation, selected->id);
            ImGui::PushID(material_widget_id.c_str());
            ImGui::Text("%s", selected->name.c_str());
            ImGui::TextDisabled("Material %llu · source revision %llu",
                static_cast<unsigned long long>(selected->id),
                static_cast<unsigned long long>(selected->revision.value()));
            const auto graph_binding = std::find_if(
                snapshot.material_graph_bindings.begin(),
                snapshot.material_graph_bindings.end(),
                [selected](const auto& value) { return value.material == selected->id; });
            std::string binding_preview =
                graph_binding == snapshot.material_graph_bindings.end()
                ? "Unbound" : graph_binding->graph_identity;
            if (graph_binding != snapshot.material_graph_bindings.end() &&
                !graph_binding->source_current) {
                binding_preview += " · stale source r" +
                    std::to_string(graph_binding->source_revision.value());
            }
            std::optional<std::optional<std::string>> requested_graph_binding;
            ImGui::BeginDisabled(material_draft_dirty);
            if (ImGui::BeginCombo("Source graph binding", binding_preview.c_str())) {
                if (ImGui::Selectable("Unbound",
                        graph_binding == snapshot.material_graph_bindings.end()) &&
                    graph_binding != snapshot.material_graph_bindings.end()) {
                    requested_graph_binding = std::optional<std::string>{};
                }
                for (const auto& graph_view : snapshot.material_graphs) {
                    const bool is_bound = graph_binding !=
                            snapshot.material_graph_bindings.end() &&
                        graph_binding->source_current &&
                        graph_binding->graph_identity == graph_view.identity;
                    if (ImGui::Selectable(graph_view.identity.c_str(), is_bound) &&
                        !is_bound) {
                        requested_graph_binding = graph_view.identity;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            if (requested_graph_binding.has_value()) {
                std::optional<carto::core::Revision> expected_revision;
                std::optional<carto::assets::Sha256Digest> expected_digest;
                if (requested_graph_binding->has_value()) {
                    const auto graph_source = host_.studio_ui().material_graph_source(
                        requested_graph_binding->value());
                    if (graph_source) {
                        expected_revision = graph_source.value().revision;
                        const auto digest = graph_source.value().canonical_digest();
                        if (digest) expected_digest = digest.value();
                    }
                }
                static_cast<void>(host_.studio_dispatch(
                    carto::application::SetMaterialGraphBindingAction{
                        snapshot.project_revision, selected->id, selected->revision,
                        requested_graph_binding->value(), expected_revision,
                        expected_digest}));
            }
            ImGui::TextWrapped(
                "Saved-scene D3D12 captures can evaluate supported bound graphs with saved "
                "or capture inputs. Unsupported inputs, texture operations, variants, and "
                "outputs fail closed.");
#ifdef CARTO_DESKTOP_ASYNC_READBACK
            ImGui::TextWrapped(
                "Rendered viewport uses a separate bounded graph and texture path; "
                "unsupported content reports an error. The ordinary workspace is not graph-shaded.");
#else
            ImGui::TextWrapped(
                "The ordinary workspace is not graph-shaded. Rendered viewport is unavailable in this build.");
#endif
            if (material_draft_stale) {
                ImGui::TextColored(color(snapshot.colors.semantic_warning),
                    "Material or project changed. Your local draft is retained; reload before applying.");
                if (ImGui::Button("Discard stale draft and reload", ImVec2(-1, 24))) {
                    material_draft = selected->definition;
                    material_draft_identity = source_identity;
                    material_draft_loaded = true;
                    material_draft_dirty = false;
                    material_draft_stale = false;
                }
            }
            const auto& color_factor = material_draft.base_color_factor;
            const float swatch[4]{
                static_cast<float>(color_factor.x), static_cast<float>(color_factor.y),
                static_cast<float>(color_factor.z), static_cast<float>(color_factor.w)};
            std::string base_texture_preview = "None";
            if (material_draft.base_color.asset != 0U) {
                const auto texture = std::find_if(
                    snapshot.texture_sources.begin(), snapshot.texture_sources.end(),
                    [this](const auto& candidate) {
                        return candidate.id == material_draft.base_color.asset;
                    });
                base_texture_preview = texture == snapshot.texture_sources.end()
                    ? "Missing texture source"
                    : texture->name + " · " + texture->content_digest.hex().substr(0U, 12U);
            }
            std::optional<carto::assets::TextureAssetId> requested_base_texture;
            ImGui::BeginDisabled(material_draft_stale);
            if (ImGui::BeginCombo("Base color texture", base_texture_preview.c_str())) {
                const bool none_selected = material_draft.base_color.asset == 0U;
                if (ImGui::Selectable("None", none_selected) && !none_selected) {
                    requested_base_texture = 0U;
                }
                for (const auto& texture : snapshot.texture_sources) {
                    const auto widget_id = carto::studio::material_source_widget_id(
                        snapshot.project_generation, texture.id);
                    ImGui::PushID(widget_id.c_str());
                    const std::string label = texture.name + " · " +
                        texture.content_digest.hex().substr(0U, 12U);
                    const bool selected_texture =
                        material_draft.base_color.asset == texture.id;
                    if (ImGui::Selectable(label.c_str(), selected_texture) &&
                        !selected_texture) {
                        requested_base_texture = texture.id;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            if (requested_base_texture.has_value()) {
                carto::studio::set_base_color_texture_source(
                    material_draft.base_color, requested_base_texture.value());
                material_draft_dirty = true;
            }
            if (material_draft.base_color.asset != 0U) {
                const char* interpretation_label =
                    material_draft.base_color.interpretation ==
                        carto::render::TextureInterpretation::linear
                    ? "Linear"
                    : material_draft.base_color.interpretation ==
                        carto::render::TextureInterpretation::srgb
                    ? "sRGB" : "Source default";
                int interpretation =
                    material_draft.base_color.interpretation ==
                        carto::render::TextureInterpretation::linear
                    ? 1
                    : material_draft.base_color.interpretation ==
                        carto::render::TextureInterpretation::srgb
                    ? 2 : 0;
                if (ImGui::BeginCombo("Base color interpretation", interpretation_label)) {
                    constexpr std::array<const char*, 3> labels{
                        "Source default", "Linear", "sRGB"};
                    for (int option = 0; option < static_cast<int>(labels.size()); ++option) {
                        if (ImGui::Selectable(labels[static_cast<std::size_t>(option)],
                                interpretation == option)) {
                            interpretation = option;
                        }
                    }
                    ImGui::EndCombo();
                }
                const auto next_interpretation = interpretation == 1
                    ? carto::render::TextureInterpretation::linear
                    : interpretation == 2
                    ? carto::render::TextureInterpretation::srgb
                    : carto::render::TextureInterpretation::asset;
                if (material_draft.base_color.interpretation != next_interpretation) {
                    material_draft.base_color.interpretation = next_interpretation;
                    material_draft_dirty = true;
                }
            }
            ImGui::PushID("Base mapping");
            ImGui::BeginDisabled(material_draft_stale);
            material_draft_dirty |= carto::studio::draw_texture_mapping(material_draft.base_color, true);
            ImGui::EndDisabled();
            ImGui::PopID();
            // Standard PBR slots share source selection while preserving mapping.
            const auto draw_texture_slot = [&](const char* label, carto::render::TextureRef& binding) {
                std::string preview = "None";
                if (binding.asset != 0U) {
                    const auto found = std::find_if(snapshot.texture_sources.begin(), snapshot.texture_sources.end(),
                        [&](const auto& source) { return source.id == binding.asset; });
                    preview = found == snapshot.texture_sources.end() ? "Missing texture source"
                        : found->name + " - " + found->content_digest.hex().substr(0U, 12U);
                }
                ImGui::PushID(label);
                ImGui::BeginDisabled(material_draft_stale);
                if (ImGui::BeginCombo("Texture", preview.c_str())) {
                    if (ImGui::Selectable("None", binding.asset == 0U) && binding.asset != 0U) {
                        carto::studio::set_material_texture_source(binding, 0U);
                        material_draft_dirty = true;
                    }
                    for (const auto& texture : snapshot.texture_sources) {
                        const auto id = carto::studio::material_source_widget_id(snapshot.project_generation, texture.id);
                        ImGui::PushID(id.c_str());
                        const std::string item = texture.name + " - " + texture.content_digest.hex().substr(0U, 12U);
                        if (ImGui::Selectable(item.c_str(), binding.asset == texture.id) && binding.asset != texture.id) {
                            carto::studio::set_material_texture_source(binding, texture.id);
                            material_draft_dirty = true;
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                material_draft_dirty |= carto::studio::draw_texture_mapping(
                    binding, &binding == &material_draft.emissive);
                ImGui::EndDisabled();
                ImGui::PopID();
            };
            ImGui::TextDisabled("Metallic-roughness (default: G roughness, B metallic)");
            draw_texture_slot("Metallic-roughness", material_draft.metallic_roughness);
            if (ImGui::TreeNode("Pack separate roughness and metallic maps")) {
                const auto source_combo = [&](const char* label, carto::assets::TextureAssetId& id) {
                    const auto source = std::find_if(snapshot.texture_sources.begin(), snapshot.texture_sources.end(),
                        [id](const auto& texture) { return texture.id == id; });
                    if (ImGui::BeginCombo(label, source == snapshot.texture_sources.end() ? "Choose source" : source->name.c_str())) {
                        for (const auto& texture : snapshot.texture_sources) {
                            const auto widget_id = carto::studio::material_source_widget_id(snapshot.project_generation, texture.id);
                            ImGui::PushID(widget_id.c_str());
                            if (ImGui::Selectable(texture.name.c_str(), id == texture.id)) id = texture.id;
                            ImGui::PopID();
                        }
                        ImGui::EndCombo();
                    }
                };
                source_combo("Roughness source (R)", material_roughness_source);
                source_combo("Metallic source (R)", material_metallic_source);
                ImGui::TextWrapped("Reads both red channels as linear data; dimensions must match. Preserves sources and mapping; outputs G roughness / B metallic. Material factors still multiply these maps.");
                ImGui::BeginDisabled(material_draft_dirty || material_draft_stale || !material_roughness_source || !material_metallic_source);
                if (ImGui::Button("Pack and bind maps", ImVec2(-1, 24))) {
                    host_.studio_dispatch(carto::application::PackMaterialMapsAction{snapshot.project_generation,
                        snapshot.project_revision, selected->id, selected->revision,
                        material_roughness_source, material_metallic_source});
                }
                ImGui::EndDisabled();
                ImGui::TreePop();
            }
            ImGui::TextDisabled("Normal map");
            draw_texture_slot("Normal", material_draft.normal);
            if (material_draft.normal.asset != 0U) {
                ImGui::BeginDisabled(material_draft_stale);
                int convention = material_draft.normal.normal_convention == carto::render::NormalConvention::opengl_y_plus ? 1 : 0;
                if (ImGui::Combo("Normal map convention", &convention, "DirectX (Y-)\0OpenGL (Y+)\0")) {
                    material_draft.normal.normal_convention = convention == 1 ? carto::render::NormalConvention::opengl_y_plus : carto::render::NormalConvention::directx_y_minus;
                    material_draft_dirty = true;
                }
                float scale = static_cast<float>(material_draft.normal_scale);
                if (ImGui::SliderFloat("Normal strength", &scale, 0.0F, 2.0F, "%.3f")) {
                    material_draft.normal_scale = scale; material_draft_dirty = true;
                }
                ImGui::EndDisabled();
            }
            ImGui::TextDisabled("Occlusion (default: red channel)");
            draw_texture_slot("Occlusion", material_draft.occlusion);
            if (material_draft.occlusion.asset != 0U) {
                ImGui::BeginDisabled(material_draft_stale);
                float strength = static_cast<float>(material_draft.occlusion_strength);
                if (ImGui::SliderFloat("Occlusion strength", &strength, 0.0F, 1.0F, "%.3f")) {
                    material_draft.occlusion_strength = strength; material_draft_dirty = true;
                }
                ImGui::EndDisabled();
            }
            ImGui::TextDisabled("Emissive texture (default: sRGB)");
            draw_texture_slot("Emissive", material_draft.emissive);
            ImGui::TextDisabled("Clearcoat texture (red channel)");
            draw_texture_slot("Clearcoat", material_draft.clearcoat_map);
            ImGui::TextDisabled("Clearcoat roughness texture (green channel)");
            draw_texture_slot("Clearcoat roughness", material_draft.clearcoat_roughness_map);
            ImGui::TextWrapped("New slots use default UV0 and sampling. Replacing a source retains its mapping. Maps multiply material factors; metallic and emissive factors must be above zero to see those maps. The ordinary workspace does not preview texture shading.");
            ImGui::ColorButton("Current source color", ImVec4(
                swatch[0], swatch[1], swatch[2], swatch[3]),
                ImGuiColorEditFlags_NoTooltip, ImVec2(-1, 28));
            float editable_color[4]{swatch[0], swatch[1], swatch[2], swatch[3]};
            if (ImGui::ColorEdit4("Base color", editable_color,
                    ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar)) {
                material_draft.base_color_factor = {
                    editable_color[0], editable_color[1],
                    editable_color[2], editable_color[3]};
                material_draft_dirty = true;
            }
            float metallic = static_cast<float>(material_draft.metallic);
            if (ImGui::SliderFloat("Metallic", &metallic, 0.0F, 1.0F, "%.3f")) {
                material_draft.metallic = metallic;
                material_draft_dirty = true;
            }
            float roughness = static_cast<float>(material_draft.roughness);
            if (ImGui::SliderFloat("Roughness", &roughness, 0.045F, 1.0F, "%.3f")) {
                material_draft.roughness = roughness;
                material_draft_dirty = true;
            }
            float clearcoat = static_cast<float>(material_draft.clearcoat);
            if (ImGui::SliderFloat("Clearcoat", &clearcoat, 0.0F, 1.0F, "%.3f")) {
                material_draft.clearcoat = clearcoat;
                material_draft_dirty = true;
            }
            float clearcoat_roughness = static_cast<float>(material_draft.clearcoat_roughness);
            if (ImGui::SliderFloat("Clearcoat roughness", &clearcoat_roughness, 0.0F, 1.0F, "%.3f")) {
                material_draft.clearcoat_roughness = clearcoat_roughness;
                material_draft_dirty = true;
            }
            if (ImGui::TreeNode("Clearcoat textures")) {
                ImGui::TextDisabled("Strength uses R; roughness uses G; the normal is tangent-space.");
                draw_texture_slot("Clearcoat strength map", material_draft.clearcoat_map);
                draw_texture_slot("Clearcoat roughness map", material_draft.clearcoat_roughness_map);
                draw_texture_slot("Clearcoat normal map", material_draft.clearcoat_normal_map);
                float scale = static_cast<float>(material_draft.clearcoat_normal_scale);
                if (ImGui::DragFloat("Clearcoat normal scale", &scale, 0.01F, 0.0F, 0.0F, "%.3f")) {
                    material_draft.clearcoat_normal_scale = scale;
                    material_draft_dirty = true;
                }
                ImGui::TextWrapped("These bindings use the material viewport and explicit graph-bake paths.");
                ImGui::TreePop();
            }
            if (ImGui::CollapsingHeader("Transmission and volume", ImGuiTreeNodeFlags_DefaultOpen)) {
                float ior = static_cast<float>(material_draft.ior);
                if (ImGui::SliderFloat("IOR", &ior, 1.0F, 2.5F, "%.3f")) {
                    material_draft.ior = ior;
                    material_draft_dirty = true;
                }
                float transmission = static_cast<float>(material_draft.transmission);
                if (ImGui::SliderFloat("Transmission", &transmission, 0.0F, 1.0F, "%.3f")) {
                    material_draft.transmission = transmission;
                    material_draft_dirty = true;
                }
                float thickness_mm = static_cast<float>(material_draft.thickness * 1000.0);
                if (ImGui::DragFloat("Thickness · mm", &thickness_mm, 0.05F, 0.0F, 200.0F, "%.2f")) {
                    material_draft.thickness = std::max(0.0F, thickness_mm) / 1000.0;
                    material_draft_dirty = true;
                }
                float attenuation[3]{static_cast<float>(material_draft.attenuation_color.x),
                    static_cast<float>(material_draft.attenuation_color.y),
                    static_cast<float>(material_draft.attenuation_color.z)};
                if (ImGui::ColorEdit3("Absorption colour · linear", attenuation, ImGuiColorEditFlags_Float)) {
                    material_draft.attenuation_color = {attenuation[0], attenuation[1], attenuation[2]};
                    material_draft_dirty = true;
                }
                float attenuation_mm = static_cast<float>(material_draft.attenuation_distance * 1000.0);
                if (ImGui::DragFloat("Absorption distance · mm", &attenuation_mm, 0.1F, 0.0F, 1000.0F, "%.1f")) {
                    material_draft.attenuation_distance = std::max(0.0F, attenuation_mm) / 1000.0;
                    material_draft_dirty = true;
                }
                ImGui::TextDisabled("Absorption: the colour light reaches after that distance inside the material; 0 = clear.");
                ImGui::TextDisabled("Transmission texture (red channel)");
                draw_texture_slot("Transmission map", material_draft.transmission_map);
                ImGui::TextDisabled("Thickness texture (green channel)");
                draw_texture_slot("Thickness map", material_draft.thickness_map);
                ImGui::TextWrapped("Optical texture maps use the native authoring surface path. Explicit RGBA16 graph baking retains them; legacy RGBA8 baking reports an error.");
            }
            if (ImGui::CollapsingHeader("Anisotropy", ImGuiTreeNodeFlags_DefaultOpen)) {
                float anisotropy = static_cast<float>(material_draft.anisotropy);
                if (ImGui::SliderFloat("Anisotropy", &anisotropy, 0.0F, 1.0F, "%.3f")) {
                    material_draft.anisotropy = anisotropy;
                    material_draft_dirty = true;
                }
                float rotation_degrees = static_cast<float>(material_draft.anisotropy_rotation * 57.29577951308232);
                if (ImGui::SliderFloat("Anisotropy rotation · °", &rotation_degrees, -180.0F, 180.0F, "%.1f")) {
                    material_draft.anisotropy_rotation = rotation_degrees / 57.29577951308232;
                    material_draft_dirty = true;
                }
                ImGui::TextDisabled("Anisotropy texture (RG direction, B strength)");
                draw_texture_slot("Anisotropy map", material_draft.anisotropy_map);
                ImGui::TextWrapped("This map uses the native authoring surface path. Explicit RGBA16 graph baking retains it; legacy RGBA8 baking reports an error.");
            }
            float emissive_factor[3]{
                static_cast<float>(material_draft.emissive_factor.x),
                static_cast<float>(material_draft.emissive_factor.y),
                static_cast<float>(material_draft.emissive_factor.z)};
            if (ImGui::DragFloat3("Emissive factor · linear", emissive_factor,
                    0.02F, 0.0F, 64.0F, "%.3f")) {
                material_draft.emissive_factor = {
                    emissive_factor[0], emissive_factor[1], emissive_factor[2]};
                material_draft_dirty = true;
            }
            float emissive_strength =
                static_cast<float>(material_draft.emissive_strength);
            if (ImGui::DragFloat("Emissive strength", &emissive_strength,
                    0.05F, 0.0F, 64.0F, "%.3f")) {
                material_draft.emissive_strength = emissive_strength;
                material_draft_dirty = true;
            }
            ImGui::TextDisabled(
                "Emission contributes linear HDR radiance; camera exposure controls its displayed brightness.");
            const auto draft_valid = material_draft.validate();
            if (!draft_valid) ImGui::TextWrapped("Invalid material: %s", draft_valid.error().message.c_str());
            ImGui::BeginDisabled(!material_draft_dirty || material_draft_stale || !draft_valid || material_source_review.has_value());
            if (ImGui::Button("Review source changes before applying", ImVec2(-1, 26))) {
                auto proposed = host_.studio_ui().begin_texturing_review(carto::application::UpdateMaterialAction{
                    snapshot.project_revision, selected->id, selected->revision, material_draft});
                if (proposed) {
                    material_review_before = selected->definition; material_review_after = material_draft;
                    material_source_review.emplace(std::move(proposed.value())); material_review_reason.fill('\0');
                }
                else { host_.studio_feedback_error() = true; host_.studio_feedback_message() = proposed.error().message; }
            }
            ImGui::EndDisabled();
            if (material_live_apply && !material_source_review && material_draft_dirty && !material_draft_stale && draft_valid && !ImGui::IsAnyItemActive()) {
                if (host_.studio_dispatch(carto::application::UpdateMaterialAction{snapshot.project_revision,
                        selected->id, selected->revision, material_draft})) {
                    material_draft_dirty = false;
                    material_draft_loaded = false;
                } else material_live_apply = false;
            }
            ImGui::BeginDisabled(!material_draft_dirty || material_draft_stale || !draft_valid);
            if (ImGui::Button("Apply source changes", ImVec2(-1, 28))) {
                if (host_.studio_dispatch(carto::application::UpdateMaterialAction{
                        snapshot.project_revision, selected->id,
                        selected->revision, material_draft})) {
                    material_draft_dirty = false;
                }
            }
            ImGui::EndDisabled();
            if (!material_draft_stale && material_draft_dirty &&
                ImGui::Button("Discard draft", ImVec2(-1, 24))) {
                material_draft = selected->definition;
                material_draft_identity = source_identity;
                material_draft_loaded = true;
                material_draft_dirty = false;
            }
            ImGui::PopID();
        }
    }

    ImGui::Separator();
    ImGui::TextDisabled("Material graph source");
    ImGui::TextWrapped(
        "Create a starter graph from the selected PBR factors, then edit constant nodes. "
        "Topology and links are preserved; unsupported nodes remain explicit.");
    ImGui::InputText("New graph identity", material_graph_identity_buffer.data(),
                     material_graph_identity_buffer.size());
    const auto graph_material = std::find_if(
        snapshot.materials.begin(), snapshot.materials.end(),
        [this](const auto& value) { return value.id == selected_material_id; });
    ImGui::BeginDisabled(graph_material == snapshot.materials.end() ||
                         material_graph_identity_buffer.front() == '\0' ||
                         material_graph_draft_dirty || pending_material_graph_selection.has_value());
    if (ImGui::Button("Create factor graph", ImVec2(-1, 26))) {
        carto::project::MaterialGraph graph;
        graph.identity = material_graph_identity_buffer.data();
        graph.revision = carto::core::Revision{1U};
        const auto& definition = graph_material->definition;
        carto::project::MaterialGraphNode base_color;
        base_color.id = 1U;
        base_color.kind = carto::project::MaterialGraphNodeKind::constant_color;
        base_color.value_type = carto::project::MaterialGraphValueType::color;
        base_color.constants = {definition.base_color_factor.x,
            definition.base_color_factor.y, definition.base_color_factor.z,
            definition.base_color_factor.w};
        carto::project::MaterialGraphNode alpha;
        alpha.id = 2U;
        alpha.kind = carto::project::MaterialGraphNodeKind::constant_scalar;
        alpha.value_type = carto::project::MaterialGraphValueType::scalar;
        alpha.constants[0] = definition.base_color_factor.w;
        carto::project::MaterialGraphNode roughness;
        roughness.id = 3U;
        roughness.kind = carto::project::MaterialGraphNodeKind::constant_scalar;
        roughness.value_type = carto::project::MaterialGraphValueType::scalar;
        roughness.constants[0] = definition.roughness;
        carto::project::MaterialGraphNode metallic;
        metallic.id = 4U;
        metallic.kind = carto::project::MaterialGraphNodeKind::constant_scalar;
        metallic.value_type = carto::project::MaterialGraphValueType::scalar;
        metallic.constants[0] = definition.metallic;
        graph.nodes = {base_color, alpha, roughness, metallic};
        graph.outputs.base_color = base_color.id;
        graph.outputs.alpha = alpha.id;
        graph.outputs.roughness = roughness.id;
        graph.outputs.metallic = metallic.id;
        const std::string identity = graph.identity;
        if (host_.studio_dispatch(carto::application::SetMaterialGraphAction{
                snapshot.project_revision, std::nullopt, std::nullopt,
                std::move(graph)})) {
            selected_material_graph_identity = identity;
            pending_material_graph_selection = carto::studio::PendingMaterialGraphSelection{
                snapshot.project_generation, snapshot.project_revision, identity,
                carto::core::Revision{1U}};
            material_graph_selection_needs_choice = false;
            material_graph_draft_loaded = false;
            material_graph_draft_dirty = false;
            material_graph_identity_buffer.fill('\0');
            clear_material_graph_cpu_preview();
            clear_material_graph_cpu_inputs();
        }
    }
    ImGui::EndDisabled();

    bool graph_selection_waiting = false;
    if (pending_material_graph_selection) {
        const auto pending_view = std::find_if(snapshot.material_graphs.begin(),
            snapshot.material_graphs.end(), [this](const auto& graph) {
                return graph.identity == pending_material_graph_selection->graph;
            });
        const auto observed_revision = pending_view == snapshot.material_graphs.end()
            ? std::optional<carto::core::Revision>{}
            : std::optional<carto::core::Revision>{pending_view->source_revision};
        const auto state = carto::studio::pending_material_graph_state(
            *pending_material_graph_selection, snapshot.project_generation,
            snapshot.project_revision, observed_revision);
        graph_selection_waiting = state == carto::studio::PendingMaterialGraphState::waiting;
        if (!graph_selection_waiting) {
            if (state == carto::studio::PendingMaterialGraphState::unavailable) {
                selected_material_graph_identity.clear();
                material_graph_selection_needs_choice = true;
            }
            pending_material_graph_selection.reset();
        }
    }
    if (!graph_selection_waiting && !material_graph_selection_needs_choice &&
        !snapshot.material_graphs.empty() &&
        std::none_of(snapshot.material_graphs.begin(), snapshot.material_graphs.end(),
            [this](const auto& graph) {
                return graph.identity == selected_material_graph_identity;
            })) {
        selected_material_graph_identity = snapshot.material_graphs.front().identity;
        if (!material_graph_draft_dirty) material_graph_draft_loaded = false;
        clear_material_graph_cpu_preview();
        clear_material_graph_cpu_inputs();
    }
    if (snapshot.material_graphs.empty()) {
        clear_material_graph_cpu_preview();
        clear_material_graph_cpu_inputs();
        ImGui::TextDisabled(graph_selection_waiting
            ? "Refreshing the graph list for the new source."
            : "No material graph sources in this project.");
        if (material_graph_draft_dirty && ImGui::Button(
                "Discard unavailable graph draft", ImVec2(-1, 24))) {
            material_graph_draft_loaded = false;
            material_graph_draft_dirty = false;
        }
    } else {
        auto selected_graph_view = std::find_if(
            snapshot.material_graphs.begin(), snapshot.material_graphs.end(),
            [this](const auto& graph) {
                return graph.identity == selected_material_graph_identity;
            });
        const std::string graph_preview = selected_graph_view == snapshot.material_graphs.end()
            ? "Select graph" : selected_graph_view->identity;
        ImGui::BeginDisabled(material_graph_draft_dirty || graph_selection_waiting);
        if (ImGui::BeginCombo("Graph source", graph_preview.c_str())) {
            for (const auto& graph : snapshot.material_graphs) {
                ImGui::PushID(graph.identity.c_str());
                const std::string label = graph.identity + " · rev " +
                    std::to_string(graph.source_revision.value()) + " · " +
                    std::to_string(graph.node_count) + " nodes";
                if (ImGui::Selectable(label.c_str(),
                        graph.identity == selected_material_graph_identity)) {
                    selected_material_graph_identity = graph.identity;
                    material_graph_selection_needs_choice = false;
                    material_graph_draft_loaded = false;
                    material_graph_draft_dirty = false;
                    clear_material_graph_cpu_preview();
                    clear_material_graph_cpu_inputs();
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        selected_graph_view = std::find_if(
            snapshot.material_graphs.begin(), snapshot.material_graphs.end(),
            [this](const auto& graph) {
                return graph.identity == selected_material_graph_identity;
            });

        const bool graph_removed = selected_graph_view == snapshot.material_graphs.end();
        if (graph_removed) {
            clear_material_graph_cpu_preview();
            clear_material_graph_cpu_inputs();
            if (!material_graph_draft_dirty) material_graph_draft_loaded = false;
            if (graph_selection_waiting) {
                ImGui::TextDisabled("Refreshing the graph list for the new source.");
            } else {
                ImGui::TextColored(color(snapshot.colors.semantic_warning),
                    "Selected graph source is unavailable or changed. Choose a graph source.");
            }
            if (material_graph_draft_dirty && ImGui::Button(
                    "Discard unavailable graph draft", ImVec2(-1, 24))) {
                material_graph_draft_loaded = false;
                material_graph_draft_dirty = false;
            }
        } else {
            const carto::studio::MaterialGraphDraftIdentity source_identity{
                snapshot.project_generation, snapshot.project_revision,
                selected_graph_view->identity, selected_graph_view->source_revision};
            const auto graph_draft_state = carto::studio::material_graph_draft_state(
                material_graph_draft_loaded, material_graph_draft_dirty,
                material_graph_draft_identity, source_identity);
            if (graph_draft_state == carto::studio::MaterialGraphDraftState::reload) {
                clear_material_graph_cpu_preview();
                clear_material_graph_cpu_inputs();
                const auto loaded = host_.studio_ui().material_graph_source(
                    selected_material_graph_identity);
                if (loaded) {
                    material_graph_draft = loaded.value();
                    material_graph_draft_identity = source_identity;
                    const auto digest = material_graph_draft.canonical_digest();
                    material_graph_draft_digest = digest
                        ? std::optional<carto::assets::Sha256Digest>{digest.value()}
                        : std::nullopt;
                    const auto report = carto::project::compile_material_graph(
                        material_graph_draft);
                    material_graph_compile_report = report
                        ? std::optional<carto::project::MaterialGraphCompileReport>{report.value()}
                        : std::nullopt;
                    selected_material_graph_node = material_graph_draft.nodes.empty()
                        ? 0U : material_graph_draft.nodes.front().id;
                    material_graph_parameter_draft_loaded = false;
                    material_graph_draft_loaded = static_cast<bool>(digest);
                    material_graph_draft_dirty = false;
                } else {
                    material_graph_draft_loaded = false;
                    clear_material_graph_cpu_preview();
                    ImGui::TextColored(color(snapshot.colors.semantic_warning),
                        "Graph could not be loaded from the current project source.");
                }
            }

            const bool graph_stale =
                graph_draft_state == carto::studio::MaterialGraphDraftState::stale;
            bool saved_binding_inputs_compatible = true;
            if (material_graph_cpu_inputs_material != selected_material_id) {
                clear_material_graph_cpu_preview();
                clear_material_graph_cpu_inputs();
                material_graph_cpu_inputs_material = selected_material_id;
                const auto saved_binding = std::find_if(
                    snapshot.material_graph_bindings.begin(),
                    snapshot.material_graph_bindings.end(),
                    [this](const auto& value) {
                        return value.material == selected_material_id &&
                            value.graph_identity == selected_material_graph_identity;
                    });
                if (material_graph_draft_loaded && !material_graph_draft_dirty &&
                    saved_binding != snapshot.material_graph_bindings.end() &&
                    saved_binding->source_current) {
                    const auto compatible =
                        carto::project::validate_material_graph_input_subset(
                            material_graph_draft, saved_binding->inputs);
                    saved_binding_inputs_compatible = static_cast<bool>(compatible);
                    if (compatible) {
                        material_graph_cpu_inputs = saved_binding->inputs;
                    }
                }
            }
            ImGui::Text("Source rev %llu · %zu nodes",
                static_cast<unsigned long long>(selected_graph_view->source_revision.value()),
                selected_graph_view->node_count);
            if (!graph_stale && material_graph_draft_dirty && ImGui::Button(
                    "Discard graph draft", ImVec2(-1, 24))) {
                material_graph_draft_loaded = false;
                material_graph_draft_dirty = false;
                clear_material_graph_cpu_preview();
                clear_material_graph_cpu_inputs();
            }
            if (graph_stale) {
                ImGui::TextColored(color(snapshot.colors.semantic_warning),
                    "Project/source changed. Your graph draft is retained; reload before applying.");
                if (ImGui::Button("Discard stale graph draft and reload", ImVec2(-1, 24))) {
                    material_graph_draft_loaded = false;
                    material_graph_draft_dirty = false;
                }
            } else if (material_graph_draft_loaded && !material_graph_draft.nodes.empty()) {
                if (selected_material_graph_node == 0U ||
                    std::none_of(material_graph_draft.nodes.begin(),
                        material_graph_draft.nodes.end(), [this](const auto& node) {
                            return node.id == selected_material_graph_node;
                        })) {
                    selected_material_graph_node = material_graph_draft.nodes.front().id;
                }
                const auto node_label = [](const carto::project::MaterialGraphNode& node) {
                    const char* kind = "Node";
                    switch (node.kind) {
                    case carto::project::MaterialGraphNodeKind::constant_scalar: kind = "Constant scalar"; break;
                    case carto::project::MaterialGraphNodeKind::constant_color: kind = "Constant color"; break;
                    case carto::project::MaterialGraphNodeKind::parameter_scalar: kind = "Scalar parameter"; break;
                    case carto::project::MaterialGraphNodeKind::parameter_color: kind = "Color parameter"; break;
                    case carto::project::MaterialGraphNodeKind::texture_sample: kind = "Texture sample"; break;
                    case carto::project::MaterialGraphNodeKind::surface_input: kind = "Surface input"; break;
                    case carto::project::MaterialGraphNodeKind::add: kind = "Add"; break;
                    case carto::project::MaterialGraphNodeKind::multiply: kind = "Multiply"; break;
                    case carto::project::MaterialGraphNodeKind::mix: kind = "Mix"; break;
                    case carto::project::MaterialGraphNodeKind::color_channel: kind = "Color channel"; break;
                    case carto::project::MaterialGraphNodeKind::unsupported: kind = "Unsupported"; break;
                    }
                    return std::string(kind) + " · #" + std::to_string(node.id);
                };
                auto selected_node = std::find_if(
                    material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
                    [this](const auto& node) { return node.id == selected_material_graph_node; });
                const std::string node_preview = selected_node == material_graph_draft.nodes.end()
                    ? "Select node" : node_label(*selected_node);
                if (ImGui::BeginCombo("Graph node", node_preview.c_str())) {
                    for (const auto& node : material_graph_draft.nodes) {
                        const std::string node_id = std::to_string(node.id);
                        ImGui::PushID(node_id.c_str());
                        const std::string label = node_label(node);
                        if (ImGui::Selectable(label.c_str(), node.id == selected_material_graph_node)) {
                            selected_material_graph_node = node.id;
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                selected_node = std::find_if(
                    material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
                    [this](const auto& node) {
                        return node.id == selected_material_graph_node;
                    });
                if (selected_node != material_graph_draft.nodes.end()) {
                    bool node_changed = false;
                    ImGui::TextDisabled("Node identity %llu · %s",
                        static_cast<unsigned long long>(selected_node->id),
                        selected_node->parameter_name.empty()
                            ? "typed source" : selected_node->parameter_name.c_str());
                    if (selected_node->kind == carto::project::MaterialGraphNodeKind::color_channel) {
                        static constexpr const char* channels[]{"Red", "Green", "Blue", "Alpha"};
                        int channel = static_cast<int>(selected_node->constants[0]);
                        if (ImGui::Combo("Channel", &channel, channels, 4)) {
                            auto edited = material_graph_draft;
                            const auto mutable_node = std::find_if(edited.nodes.begin(), edited.nodes.end(),
                                [this](const auto& node) { return node.id == selected_material_graph_node; });
                            mutable_node->constants[0] = channel;
                            static_cast<void>(accept_material_graph_candidate(std::move(edited)));
                        }
                    } else if (selected_node->kind ==
                        carto::project::MaterialGraphNodeKind::constant_scalar) {
                        double value = selected_node->constants[0];
                        if (ImGui::InputDouble("Scalar value", &value, 0.01, 0.1, "%.5f")) {
                            auto mutable_node = std::find_if(
                                material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
                                [this](const auto& node) { return node.id == selected_material_graph_node; });
                            mutable_node->constants[0] = value;
                            node_changed = true;
                        }
                    } else if (selected_node->kind ==
                        carto::project::MaterialGraphNodeKind::constant_color) {
                        float values[4]{static_cast<float>(selected_node->constants[0]),
                            static_cast<float>(selected_node->constants[1]),
                            static_cast<float>(selected_node->constants[2]),
                            static_cast<float>(selected_node->constants[3])};
                        if (ImGui::ColorEdit4("Color value", values,
                                ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar)) {
                            auto mutable_node = std::find_if(
                                material_graph_draft.nodes.begin(), material_graph_draft.nodes.end(),
                                [this](const auto& node) { return node.id == selected_material_graph_node; });
                            mutable_node->constants = {values[0], values[1], values[2], values[3]};
                            node_changed = true;
                        }
                    } else if (selected_node->kind ==
                            carto::project::MaterialGraphNodeKind::parameter_scalar ||
                        selected_node->kind ==
                            carto::project::MaterialGraphNodeKind::parameter_color) {
                        if (selected_node->kind == carto::project::MaterialGraphNodeKind::parameter_scalar)
                            ImGui::TextDisabled("UV scalars: uv.u, uv.v; secondary: uv1.u, uv1.v");
                        if (!material_graph_parameter_draft_loaded ||
                            material_graph_parameter_node != selected_node->id ||
                            material_graph_parameter_identity !=
                                selected_material_graph_identity) {
                            material_graph_parameter_draft.fill('\0');
                            const auto count = std::min(
                                selected_node->parameter_name.size(),
                                material_graph_parameter_draft.size() - 1U);
                            std::copy_n(selected_node->parameter_name.data(), count,
                                material_graph_parameter_draft.data());
                            material_graph_parameter_node = selected_node->id;
                            material_graph_parameter_identity =
                                selected_material_graph_identity;
                            material_graph_parameter_draft_loaded = true;
                        }
                        if (ImGui::InputText("Parameter",
                                material_graph_parameter_draft.data(),
                                material_graph_parameter_draft.size())) {
                            auto edited = material_graph_draft;
                            const auto mutable_node = std::find_if(
                                edited.nodes.begin(), edited.nodes.end(),
                                [this](const auto& node) {
                                    return node.id == selected_material_graph_node;
                                });
                            mutable_node->parameter_name =
                                material_graph_parameter_draft.data();
                            static_cast<void>(accept_material_graph_candidate(
                                std::move(edited)));
                        }
                    } else if (selected_node->kind ==
                        carto::project::MaterialGraphNodeKind::texture_sample) {
                        auto texture_asset = selected_node->texture_asset;
                        const bool texture_source_changed =
                            draw_material_graph_texture_source_combo(snapshot,
                                "Edit texture source", texture_asset);
                        std::uint64_t uv_set = selected_node->uv_set;
                        const bool uv_set_changed = ImGui::InputScalar(
                            "UV set ID", ImGuiDataType_U64, &uv_set);
                        if (texture_source_changed || uv_set_changed) {
                            auto edited = material_graph_draft;
                            const auto mutable_node = std::find_if(
                                edited.nodes.begin(), edited.nodes.end(),
                                [this](const auto& node) {
                                    return node.id == selected_material_graph_node;
                                });
                            mutable_node->texture_asset = texture_asset;
                            mutable_node->uv_set = uv_set;
                            static_cast<void>(accept_material_graph_candidate(
                                std::move(edited)));
                        }
                        ImGui::TextDisabled(
                            "The authoring viewport samples textures bound to material slots; scene export requires explicit graph baking.");
                    } else if (selected_node->kind ==
                        carto::project::MaterialGraphNodeKind::surface_input) {
                        static constexpr const char* surface_names[]{
                            "Curvature", "Thickness", "Contact", "Weathering",
                            "Edge process", "Surface domain",
                            "Material stratigraphy", "Authored mask"};
                        int surface_index = static_cast<int>(
                            selected_node->surface_input) - 1;
                        surface_index = std::clamp(surface_index, 0, 7);
                        if (ImGui::Combo("Surface data", &surface_index,
                                surface_names, 8)) {
                            auto edited = material_graph_draft;
                            const auto mutable_node = std::find_if(
                                edited.nodes.begin(), edited.nodes.end(),
                                [this](const auto& node) {
                                    return node.id == selected_material_graph_node;
                                });
                            mutable_node->surface_input =
                                static_cast<carto::project::MaterialSurfaceInput>(
                                    surface_index + 1);
                            static_cast<void>(accept_material_graph_candidate(
                                std::move(edited)));
                        }
                    } else {
                        ImGui::TextDisabled(
                            "This node's authored parameters are preserved read-only here; "
                            "typed input links can be changed below.");
                    }
                    if (node_changed) {
                        material_graph_draft_dirty = true;
                        refresh_material_graph_report();
                    }
                }
                draw_material_graph_topology_controls(snapshot);
                if (material_graph_compile_report.has_value()) {
                    if (material_graph_compile_report->supported) {
                        ImGui::TextColored(color(snapshot.colors.semantic_success),
                            "Structural graph checks passed · %zu nodes",
                            material_graph_compile_report->topological_order.size());
                    } else {
                        ImGui::TextColored(color(snapshot.colors.semantic_warning),
                            "%zu unsupported node(s) retained; shader lowering is unavailable",
                            material_graph_compile_report->diagnostics.size());
                    }
                } else {
                    ImGui::TextColored(color(snapshot.colors.semantic_warning),
                        "Graph structure is invalid; apply is disabled.");
                }
                std::set<std::uint64_t> output_closure;
                std::vector<std::uint64_t> pending_inputs;
                const auto& outputs = material_graph_draft.outputs;
                const std::array<std::uint64_t, 15U> output_ids{
                    outputs.base_color, outputs.alpha, outputs.roughness,
                    outputs.metallic, outputs.normal, outputs.occlusion,
                    outputs.emissive, outputs.transmission, outputs.subsurface,
                    outputs.sheen, outputs.anisotropy, outputs.clearcoat,
                    outputs.clearcoat_roughness, outputs.opacity,
                    outputs.displacement};
                for (const std::uint64_t output_id : output_ids) {
                    if (output_id != 0U) pending_inputs.push_back(output_id);
                }
                bool cpu_input_schema_valid = true;
                while (!pending_inputs.empty()) {
                    const std::uint64_t node_id = pending_inputs.back();
                    pending_inputs.pop_back();
                    if (!output_closure.insert(node_id).second) continue;
                    const auto* node = material_graph_draft.find(node_id);
                    if (node == nullptr || output_closure.size() >
                            carto::project::MaterialGraph::kMaxNodes) {
                        cpu_input_schema_valid = false;
                        break;
                    }
                    pending_inputs.insert(pending_inputs.end(),
                        node->inputs.begin(), node->inputs.end());
                }
                std::map<std::string, carto::project::MaterialGraphValueType>
                    required_parameter_inputs;
                std::map<carto::project::MaterialSurfaceInput,
                    carto::project::MaterialGraphValueType> required_surface_inputs;
                for (const std::uint64_t node_id : output_closure) {
                    const auto* node = material_graph_draft.find(node_id);
                    if (node == nullptr) {
                        cpu_input_schema_valid = false;
                        break;
                    }
                    if (node->kind == carto::project::MaterialGraphNodeKind::parameter_scalar ||
                        node->kind == carto::project::MaterialGraphNodeKind::parameter_color) {
                        const auto [found, inserted] = required_parameter_inputs.emplace(
                            node->parameter_name, node->value_type);
                        if (!inserted && found->second != node->value_type) {
                            cpu_input_schema_valid = false;
                        }
                    } else if (node->kind ==
                            carto::project::MaterialGraphNodeKind::surface_input) {
                        const auto [found, inserted] = required_surface_inputs.emplace(
                            node->surface_input, node->value_type);
                        if (!inserted && found->second != node->value_type) {
                            cpu_input_schema_valid = false;
                        }
                    }
                }
                bool cpu_inputs_changed = false;
                if (!required_parameter_inputs.empty() ||
                    !required_surface_inputs.empty()) {
                    ImGui::TextDisabled(
                        "Supply exact values here, or save them to the selected bound material.");
                } else {
                    ImGui::TextDisabled("No parameter or surface inputs are required.");
                }
                const auto component_count = [](
                    carto::project::MaterialGraphValueType type) {
                    if (type == carto::project::MaterialGraphValueType::color) return 4;
                    if (type == carto::project::MaterialGraphValueType::normal) return 3;
                    return 1;
                };
                const auto value_type_name = [](
                    carto::project::MaterialGraphValueType type) {
                    if (type == carto::project::MaterialGraphValueType::color) return "color";
                    if (type == carto::project::MaterialGraphValueType::normal) return "normal";
                    return "scalar";
                };
                for (const auto& [name, type] : required_parameter_inputs) {
                    ImGui::PushID(name.c_str());
                    ImGui::Text("%s (%s)", name.c_str(), value_type_name(type));
                    auto found = material_graph_cpu_inputs.parameters.find(name);
                    bool provided = found != material_graph_cpu_inputs.parameters.end();
                    if (ImGui::Checkbox("Supply explicitly", &provided)) {
                        cpu_inputs_changed = true;
                        if (!provided) {
                            material_graph_cpu_inputs.parameters.erase(name);
                        } else if (found == material_graph_cpu_inputs.parameters.end()) {
                            carto::project::MaterialGraphValue value;
                            value.type = type;
                            material_graph_cpu_inputs.parameters.emplace(name, value);
                        }
                    }
                    found = material_graph_cpu_inputs.parameters.find(name);
                    if (provided && found != material_graph_cpu_inputs.parameters.end()) {
                        if (found->second.type != type) {
                            found->second = {};
                            found->second.type = type;
                            cpu_inputs_changed = true;
                        }
                        cpu_inputs_changed |= ImGui::InputScalarN(
                            "Value", ImGuiDataType_Double,
                            found->second.components.data(), component_count(type),
                            nullptr, nullptr, "%.4f");
                    }
                    ImGui::PopID();
                }
                static constexpr std::array<const char*, 9U> surface_names{
                    "Unknown", "Curvature", "Thickness", "Contact", "Weathering",
                    "Edge process", "Surface domain", "Material stratigraphy",
                    "Authored mask"};
                for (const auto& [surface_input, type] : required_surface_inputs) {
                    const auto surface_index = static_cast<std::size_t>(surface_input);
                    const char* surface_name = surface_index < surface_names.size()
                        ? surface_names[surface_index] : "Unknown";
                    ImGui::PushID(static_cast<int>(surface_input));
                    ImGui::Text("%s (%s)", surface_name, value_type_name(type));
                    auto found = material_graph_cpu_inputs.surface_inputs.find(surface_input);
                    bool provided = found != material_graph_cpu_inputs.surface_inputs.end();
                    if (ImGui::Checkbox("Supply explicitly", &provided)) {
                        cpu_inputs_changed = true;
                        if (!provided) {
                            material_graph_cpu_inputs.surface_inputs.erase(surface_input);
                        } else if (found == material_graph_cpu_inputs.surface_inputs.end()) {
                            carto::project::MaterialGraphValue value;
                            value.type = type;
                            material_graph_cpu_inputs.surface_inputs.emplace(surface_input, value);
                        }
                    }
                    found = material_graph_cpu_inputs.surface_inputs.find(surface_input);
                    if (provided && found != material_graph_cpu_inputs.surface_inputs.end()) {
                        if (found->second.type != type) {
                            found->second = {};
                            found->second.type = type;
                            cpu_inputs_changed = true;
                        }
                        cpu_inputs_changed |= ImGui::InputScalarN(
                            "Value", ImGuiDataType_Double,
                            found->second.components.data(), component_count(type),
                            nullptr, nullptr, "%.4f");
                    }
                    ImGui::PopID();
                }
                if (!cpu_input_schema_valid) {
                    ImGui::TextColored(color(snapshot.colors.semantic_warning),
                        "Conflicting or invalid reachable input keys prevent CPU evaluation.");
                }
                if (!saved_binding_inputs_compatible) {
                    ImGui::TextColored(color(snapshot.colors.semantic_warning),
                        "Saved inputs do not match this graph. Supply compatible values and save the binding again.");
                }
                if (cpu_inputs_changed) clear_material_graph_cpu_preview();
                ImGui::BeginDisabled(graph_stale ||
                    !material_graph_draft_loaded ||
                    !material_graph_compile_report.has_value() ||
                    !cpu_input_schema_valid);
                if (ImGui::Button("Evaluate CPU values", ImVec2(-1, 24))) {
                    clear_material_graph_cpu_preview();
                    material_graph_cpu_preview_identity = selected_material_graph_identity;
                    const auto evaluated = carto::project::evaluate_material_graph(
                        material_graph_draft, material_graph_cpu_inputs);
                    if (evaluated) {
                        material_graph_cpu_preview = evaluated.value();
                    } else {
                        material_graph_cpu_preview_message = evaluated.error().message;
                    }
                }
                ImGui::EndDisabled();
                const auto selected_graph_binding = std::find_if(
                    snapshot.material_graph_bindings.begin(),
                    snapshot.material_graph_bindings.end(),
                    [this, &snapshot, &graph_material](const auto& value) {
                        return graph_material != snapshot.materials.end() &&
                            value.material == graph_material->id &&
                            value.graph_identity == selected_material_graph_identity;
                    });
                const bool selected_graph_is_bound =
                    graph_material != snapshot.materials.end() &&
                    selected_graph_binding != snapshot.material_graph_bindings.end() &&
                    selected_graph_binding->source_current;
                const bool inputs_changed_from_saved = selected_graph_is_bound &&
                    selected_graph_binding->inputs != material_graph_cpu_inputs;
                ImGui::TextWrapped(
                    "Saved inputs are project source. D3D12 scene captures use these values "
                    "unless that request supplies an explicit transient override.");
                ImGui::BeginDisabled(graph_stale || material_graph_draft_dirty ||
                    !material_graph_draft_loaded || !material_graph_draft_digest.has_value() ||
                    !cpu_input_schema_valid || !selected_graph_is_bound ||
                    !inputs_changed_from_saved ||
                    graph_material->revision.exhausted());
                if (ImGui::Button("Save inputs to bound material", ImVec2(-1, 24))) {
                    static_cast<void>(host_.studio_dispatch(
                        carto::application::SetMaterialGraphInputsAction{
                            snapshot.project_revision, graph_material->id,
                            graph_material->revision, selected_material_graph_identity,
                            material_graph_draft.revision,
                            material_graph_draft_digest.value(),
                            material_graph_cpu_inputs}));
                }
                ImGui::EndDisabled();
                if (material_graph_cpu_preview_identity == selected_material_graph_identity) {
                    if (material_graph_cpu_preview.has_value()) {
                        const auto& preview = *material_graph_cpu_preview;
                        ImGui::TextDisabled("CPU value preview · not rendered · %zu node values",
                            preview.node_values.size());
                        ImGui::TextDisabled(
                            "The receipt binds these exact values. Save them to the selected bound material for reuse in later captures.");
                        const auto draw_cpu_output = [&preview](
                            const char* label, std::uint64_t node_id) {
                            if (node_id == 0U) return;
                            const auto value = preview.node_values.find(node_id);
                            if (value == preview.node_values.end()) {
                                ImGui::TextDisabled("%s: unavailable", label);
                            } else if (value->second.type ==
                                    carto::project::MaterialGraphValueType::scalar) {
                                ImGui::Text("%s: %.4f", label,
                                    value->second.components[0U]);
                            } else if (value->second.type ==
                                    carto::project::MaterialGraphValueType::color) {
                                ImGui::Text("%s: rgba(%.4f, %.4f, %.4f, %.4f)", label,
                                    value->second.components[0U],
                                    value->second.components[1U],
                                    value->second.components[2U],
                                    value->second.components[3U]);
                            } else {
                                ImGui::Text("%s: vector(%.4f, %.4f, %.4f)", label,
                                    value->second.components[0U],
                                    value->second.components[1U],
                                    value->second.components[2U]);
                            }
                        };
                        draw_cpu_output("Base color", material_graph_draft.outputs.base_color);
                        draw_cpu_output("Alpha", material_graph_draft.outputs.alpha);
                        draw_cpu_output("Roughness", material_graph_draft.outputs.roughness);
                        draw_cpu_output("Metallic", material_graph_draft.outputs.metallic);
                        draw_cpu_output("Emissive", material_graph_draft.outputs.emissive);
                    } else if (!material_graph_cpu_preview_message.empty()) {
                        ImGui::TextColored(color(snapshot.colors.semantic_warning),
                            "CPU evaluation unavailable: %s",
                            material_graph_cpu_preview_message.c_str());
                        ImGui::TextWrapped(
                            "No default parameter or surface values are fabricated.");
                    }
                }
                ImGui::BeginDisabled(!material_graph_draft_dirty || graph_stale ||
                    !material_graph_draft_digest.has_value() ||
                    material_graph_draft.revision.exhausted() ||
                    !material_graph_compile_report.has_value());
                if (ImGui::Button("Apply graph source", ImVec2(-1, 26))) {
                    auto updated = material_graph_draft;
                    updated.revision = material_graph_draft.revision.next();
                    if (host_.studio_dispatch(carto::application::SetMaterialGraphAction{
                            snapshot.project_revision, material_graph_draft.revision,
                            material_graph_draft_digest, std::move(updated)})) {
                        material_graph_draft_loaded = false;
                        material_graph_draft_dirty = false;
                        clear_material_graph_cpu_preview();
                        clear_material_graph_cpu_inputs();
                    }
                }
                ImGui::EndDisabled();
            } else {
                ImGui::TextDisabled("Select a valid graph source to inspect its nodes.");
            }
        }
    }

    ImGui::Separator();
    ImGui::TextDisabled("Mesh-region assignment");
    std::optional<std::uint64_t> selected_mesh_asset;
    std::optional<carto::scene::ObjectId> material_target_object;
    if(snapshot.selection.mode==carto::editor::SelectionMode::face && snapshot.selection.component_object)
        material_target_object=snapshot.selection.component_object;
    else if(snapshot.selection.objects.size()==1U)material_target_object=snapshot.selection.objects.front();
    if (material_target_object) {
        const auto object = std::find_if(
            snapshot.objects.begin(), snapshot.objects.end(),
            [&material_target_object](const auto& value) {
                return value.object.id == *material_target_object;
            });
        if (object != snapshot.objects.end()) selected_mesh_asset = object->object.mesh_asset;
    }
    if (!selected_mesh_asset.has_value()) {
        if (snapshot.selection.mode == carto::editor::SelectionMode::object &&
            !snapshot.selection.objects.empty()) {
            ImGui::TextWrapped(
                "Direct assignment requires one object. Agent can draft across the "
                "selected roots when the full shared-mesh scope is selected.");
            ImGui::InputScalar("Agent Region ID", ImGuiDataType_U32,
                               &material_region_id, nullptr, nullptr, "%u");
        } else {
            ImGui::TextWrapped("Select one mesh object to author a region binding.");
        }
    } else {
        ImGui::Text("Mesh asset %llu · affects every instance",
            static_cast<unsigned long long>(*selected_mesh_asset));
        const auto direct_material=std::find_if(snapshot.materials.begin(),snapshot.materials.end(),
            [this](const auto& value){return value.id==selected_material_id;});
        ImGui::BeginDisabled(direct_material==snapshot.materials.end());
        if(ImGui::Button("Assign material to mesh",ImVec2(-1,26))) {
            host_.studio_dispatch(carto::application::AssignMaterialToMeshAction{snapshot.project_generation,
                snapshot.project_revision,*material_target_object,direct_material->id,direct_material->revision,{},{}});
        }
        if(snapshot.selection.mode==carto::editor::SelectionMode::face&&!snapshot.selection.faces.empty()&&
            ImGui::Button("Assign material to selected faces",ImVec2(-1,26))) {
            host_.studio_dispatch(carto::application::AssignMaterialToMeshAction{snapshot.project_generation,
                snapshot.project_revision,*material_target_object,direct_material->id,direct_material->revision,snapshot.selection.faces,{}});
        }
        ImGui::EndDisabled();
        ImGui::InputScalar("Region ID", ImGuiDataType_U32, &material_region_id,
                           nullptr, nullptr, "%u");
        ImGui::TextDisabled(
            "Uses authored condition.material_region or cartographer.material_slot IDs.");
        const carto::project::MaterialRegionKey key{
            *selected_mesh_asset, material_region_id};
        const auto assignment = std::find_if(
            snapshot.material_assignments.begin(), snapshot.material_assignments.end(),
            [&key](const auto& value) { return value.key == key; });
        if (assignment == snapshot.material_assignments.end()) {
            ImGui::TextDisabled("No material is assigned to this region.");
        } else {
            const auto assigned_material = std::find_if(
                snapshot.materials.begin(), snapshot.materials.end(),
                [assignment](const auto& value) {
                    return value.id == assignment->material;
                });
            const char* assigned_name = assigned_material == snapshot.materials.end()
                ? "unresolved material" : assigned_material->name.c_str();
            if (assignment->variant.has_value()) {
                ImGui::TextWrapped("Current: %s · variant %llu",
                    assigned_name,
                    static_cast<unsigned long long>(*assignment->variant));
            } else {
                ImGui::TextWrapped("Current: %s", assigned_name);
            }
        }
        const bool material_selected = std::any_of(
            snapshot.materials.begin(), snapshot.materials.end(),
            [this](const auto& value) { return value.id == selected_material_id; });
        const bool same_assignment = assignment != snapshot.material_assignments.end() &&
            assignment->material == selected_material_id &&
            !assignment->variant.has_value();
        ImGui::BeginDisabled(!material_selected || material_region_id == 0U ||
                             same_assignment);
        const char* assignment_label =
            assignment != snapshot.material_assignments.end() &&
                assignment->variant.has_value()
            ? "Replace variant with base material" : "Assign selected material";
        if (ImGui::Button(assignment_label, ImVec2(-1, 26))) {
            static_cast<void>(host_.studio_dispatch(
                carto::application::SetMaterialRegionAssignmentAction{
                    snapshot.project_revision, key, selected_material_id, std::nullopt}));
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(assignment == snapshot.material_assignments.end());
        if (ImGui::Button("Clear region assignment", ImVec2(-1, 24))) {
            static_cast<void>(host_.studio_dispatch(
                carto::application::SetMaterialRegionAssignmentAction{
                    snapshot.project_revision, key, std::nullopt, std::nullopt}));
        }
        ImGui::EndDisabled();
        ImGui::Separator();
        ImGui::TextUnformatted("Unique lightmap UVs");
        ImGui::InputScalar("New UV set", ImGuiDataType_U32, &lightmap_uv_output);
        ImGui::InputScalar("Packing resolution", ImGuiDataType_U32, &lightmap_uv_resolution);
        ImGui::TextDisabled("New set only; 4 texel padding, one UDIM tile. Source UVs remain intact.");
        ImGui::PushID("MaterialQuickLightmap");
        host_.studio_draw_material_lightmap_review(snapshot, {
            snapshot.project_revision, *material_target_object, lightmap_uv_output,
            lightmap_uv_resolution, 4U, 1U});
        ImGui::PopID();
        host_.studio_draw_object_aging(snapshot,*material_target_object);
    }
    draw_fur_coat_material(snapshot, material_target_object);

    const bool agent_material_selected = std::any_of(
        snapshot.materials.begin(), snapshot.materials.end(),
        [this](const auto& value) { return value.id == selected_material_id; });
    const bool agent_task_active = snapshot.agent_task.has_value() &&
        snapshot.agent_task->status != carto::agent::TaskStatus::accepted &&
        snapshot.agent_task->status != carto::agent::TaskStatus::rejected;
    const bool agent_material_scope_complete =
        host_.studio_agent_material_scope_is_complete(snapshot);
    const bool agent_draft_available = agent_material_selected &&
        material_region_id != 0U && agent_material_scope_complete &&
        !agent_task_active && !snapshot.agent_checkpoint_loaded &&
        snapshot.agent_plan_draft.empty() && host_.studio_agent_goal().empty() &&
        !material_draft_dirty && !material_graph_draft_dirty;
    ImGui::Separator();
    ImGui::TextDisabled("Speculative assignment with Cartographer");
    ImGui::TextWrapped(
        "Draft the selected material and region as a native Agent step. Shared mesh "
        "instances must all be selected; no source change occurs here.");
    ImGui::BeginDisabled(!agent_draft_available);
    if (ImGui::Button("Draft assignment in Cartographer", ImVec2(-1, 28))) {
        static_cast<void>(host_.studio_draft_material_assignment_in_agent(
            snapshot, selected_material_id, material_region_id));
    }
    ImGui::EndDisabled();
    if (!agent_material_scope_complete) {
        ImGui::TextDisabled(
            "Select 1–16 unlocked root mesh objects, including every instance of each shared mesh.");
    } else if (!agent_material_selected || material_region_id == 0U) {
        ImGui::TextDisabled("Choose an existing material and a non-zero region ID.");
    } else if (agent_task_active || snapshot.agent_checkpoint_loaded ||
               !snapshot.agent_plan_draft.empty() || !host_.studio_agent_goal().empty()) {
        ImGui::TextDisabled(
            "Finish or clear the current Agent goal, plan, task, or checkpoint first.");
    } else if (material_draft_dirty || material_graph_draft_dirty) {
        ImGui::TextDisabled(
            "Save or discard pending Material edits before drafting an assignment.");
    }

    host_.studio_draw_lightmap_uv_entry(snapshot, "the Material instrument");

    ImGui::Separator();
    ImGui::InputText("New material", material_name_buffer.data(),
                     material_name_buffer.size());
    ImGui::BeginDisabled(material_name_buffer.front() == '\0' || material_draft_dirty);
    if (ImGui::Button("Create PBR source", ImVec2(-1, 28))) {
        carto::render::StandardMaterial definition;
        definition.base_color_factor = {0.62, 0.66, 0.70, 1.0};
        if (host_.studio_dispatch(carto::application::CreateMaterialAction{
                snapshot.project_revision, material_name_buffer.data(), definition})) {
            selected_material_id = 0U;
            material_draft_loaded = false;
            material_draft_dirty = false;
            material_name_buffer.fill('\0');
        }
    }
    ImGui::EndDisabled();
    if (!host_.studio_feedback_message().empty()) host_.studio_draw_action_feedback(snapshot, true);
    host_.studio_end_instrument(carto::ui::WorkbenchInstrument::material, open);
}

} // namespace carto::studio
