#include <carto/ui/ui.hpp>

#include <carto/assets/blob_store.hpp>
#include <carto/assets/texture_source.hpp>
#include <carto/core/filesystem.hpp>
#include <carto/io/builtin_provider.hpp>
#include <carto/io/gltf_scene_import.hpp>
#include <carto/io/obj.hpp>
#include <carto/io/ply.hpp>
#include <carto/io/stl.hpp>
#include <carto/plugin_package/manifest.hpp>
#include <carto/plugin_protocol/result_transport.hpp>
#include <carto/production/bake_graph.hpp>
#include <carto/providers/registry.hpp>
#include <carto/condition/wave_import.hpp>
#include <carto/engineering/cad_provider.hpp>
#include <carto/condition/state_branch.hpp>
#include <carto/kinematic/graph.hpp>
#include <carto/kinematic/limits.hpp>
#include <carto/kinematic/pose_preview.hpp>

#include <algorithm>
#include <atomic>
#include <array>
#include <charconv>
#include <cctype>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <initializer_list>
#include <limits>
#include <locale>
#include <map>
#include <mutex>
#include <numbers>
#include <set>
#include <span>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <tuple>
#include <utility>

#ifdef _WIN32
#    define NOMINMAX
#    include <windows.h>
#endif

namespace carto::ui {

namespace {

constexpr std::size_t kMaxOperations = 256U;
constexpr std::size_t kMaxUiProblems = 64U;
constexpr std::size_t kMaxPreferenceBytes = 16U * 1024U;
constexpr std::size_t kMaxPreferenceLineBytes = 1024U;
constexpr std::size_t kWorkbenchPreferenceV1FieldCount = 2U + kWorkbenchInstrumentCount;
constexpr std::size_t kWorkbenchPreferenceV2FieldCount =
    kWorkbenchPreferenceV1FieldCount + 2U;
constexpr std::size_t kWorkbenchPreferenceV3FieldCount =
    kWorkbenchPreferenceV2FieldCount + kWorkbenchPaneCount;
std::mutex g_preferences_mutex;
std::atomic<std::uint64_t> g_preference_temp_counter{0U};

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic invalid_state(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_state, std::move(message));
}

core::Diagnostic stale(std::string message) {
    return core::Diagnostic(core::ErrorCode::stale_data, std::move(message));
}

core::Diagnostic io_error(std::string message) {
    return core::Diagnostic(core::ErrorCode::io_error, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

core::Diagnostic unsupported(std::string message) {
    return core::Diagnostic(core::ErrorCode::unsupported, std::move(message));
}

core::Result<std::vector<agent::HardConstraint>> compile_objective_constraints(
    std::string_view goal,
    const std::vector<agent::HardConstraint>& authored_constraints) {
    auto compiled = agent::compile_explicit_hard_constraints(goal);
    if (!compiled) {
        return core::Result<std::vector<agent::HardConstraint>>::failure(compiled.error());
    }

    auto constraints = authored_constraints;
    for (const auto& generated : compiled.value()) {
        const auto equivalent = std::find_if(
            constraints.begin(), constraints.end(), [&generated](const auto& existing) {
                return existing.kind == generated.kind &&
                    existing.object == generated.object &&
                    existing.maximum_displacement == generated.maximum_displacement;
            });
        if (equivalent != constraints.end()) continue;

        const bool id_collision = std::any_of(
            constraints.begin(), constraints.end(), [&generated](const auto& existing) {
                return existing.id == generated.id;
            });
        if (id_collision) {
            return core::Result<std::vector<agent::HardConstraint>>::failure(invalid(
                "compiled objective constraint identity collides with an authored constraint"));
        }
        constraints.push_back(generated);
    }
    return core::Result<std::vector<agent::HardConstraint>>::success(std::move(constraints));
}

core::Result<std::vector<std::string>> split_agent_goal_sequence(
    std::string_view goal) {
    constexpr std::size_t kMaxGoalBytes = 4096U;
    constexpr std::size_t kMaxSteps = 16U;
    if (goal.empty() || goal.size() > kMaxGoalBytes) {
        return core::Result<std::vector<std::string>>::failure(invalid(
            "agent goal must be non-empty and within the 4096-byte limit"));
    }
    const auto trim_command = [](std::string_view command) {
        std::size_t begin = 0U;
        while (begin < command.size() &&
            std::isspace(static_cast<unsigned char>(command[begin])) != 0) {
            ++begin;
        }
        std::size_t end = command.size();
        while (end > begin &&
            std::isspace(static_cast<unsigned char>(command[end - 1U])) != 0) {
            --end;
        }
        while (end > begin &&
            (command[end - 1U] == '.' || command[end - 1U] == '!' ||
             command[end - 1U] == '?')) {
            --end;
        }
        while (end > begin &&
            std::isspace(static_cast<unsigned char>(command[end - 1U])) != 0) {
            --end;
        }
        return std::string(command.substr(begin, end - begin));
    };
    const auto is_then_separator = [goal](std::size_t index) {
        if (index + 4U > goal.size() ||
            (index > 0U && std::isspace(static_cast<unsigned char>(goal[index - 1U])) == 0) ||
            (index + 4U < goal.size() &&
                std::isspace(static_cast<unsigned char>(goal[index + 4U])) == 0)) {
            return false;
        }
        constexpr std::string_view kThen = "then";
        for (std::size_t offset = 0U; offset < kThen.size(); ++offset) {
            const auto value = static_cast<unsigned char>(goal[index + offset]);
            if (static_cast<char>(std::tolower(value)) != kThen[offset]) return false;
        }
        return true;
    };

    std::vector<std::string> commands;
    std::size_t command_begin = 0U;
    const auto append_command = [&commands, &trim_command](std::string_view command)
        -> core::Result<void> {
        auto normalized = trim_command(command);
        if (normalized.empty()) {
            return core::Result<void>::failure(invalid(
                "agent goal sequence contains an empty command"));
        }
        if (commands.size() >= kMaxSteps) {
            return core::Result<void>::failure(invalid(
                "agent goal sequence exceeds the 16-command limit"));
        }
        commands.push_back(std::move(normalized));
        return core::Result<void>::success();
    };
    for (std::size_t index = 0U; index < goal.size();) {
        const std::size_t separator_size = goal[index] == ';' ? 1U :
            (is_then_separator(index) ? 4U : 0U);
        if (separator_size == 0U) {
            ++index;
            continue;
        }
        if (auto appended = append_command(goal.substr(command_begin, index - command_begin));
            !appended) {
            return core::Result<std::vector<std::string>>::failure(appended.error());
        }
        index += separator_size;
        command_begin = index;
    }
    if (auto appended = append_command(goal.substr(command_begin)); !appended) {
        return core::Result<std::vector<std::string>>::failure(appended.error());
    }
    return core::Result<std::vector<std::string>>::success(std::move(commands));
}

bool starts_with_agent_command_words(
    std::string_view command,
    std::string_view first,
    std::string_view second,
    std::string_view third) {
    std::size_t cursor = 0U;
    const auto matches = [&command, &cursor](std::string_view expected) {
        while (cursor < command.size() &&
            std::isspace(static_cast<unsigned char>(command[cursor])) != 0) {
            ++cursor;
        }
        const std::size_t begin = cursor;
        while (cursor < command.size() &&
            std::isspace(static_cast<unsigned char>(command[cursor])) == 0) {
            ++cursor;
        }
        if (cursor - begin != expected.size()) return false;
        for (std::size_t index = 0U; index < expected.size(); ++index) {
            const auto value = static_cast<unsigned char>(command[begin + index]);
            if (static_cast<char>(std::tolower(value)) != expected[index]) return false;
        }
        return true;
    };
    return matches(first) && matches(second) && matches(third);
}

template <typename Record>
core::Result<void> append_condition_record(
    std::vector<Record>& records, Record record, std::string_view label) {
    if (record.id == 0U) {
        const auto maximum = std::max_element(records.begin(), records.end(),
            [](const Record& left, const Record& right) { return left.id < right.id; });
        if (maximum != records.end() && maximum->id == std::numeric_limits<condition::Id>::max()) {
            return core::Result<void>::failure(invalid_state(
                std::string(label) + " identity space is exhausted"));
        }
        record.id = maximum == records.end() ? 1U : maximum->id + 1U;
    }
    const auto insertion = std::lower_bound(records.begin(), records.end(), record.id,
        [](const Record& existing, condition::Id id) { return existing.id < id; });
    if (insertion != records.end() && insertion->id == record.id) {
        return core::Result<void>::failure(invalid(
            std::string(label) + " identity already exists"));
    }
    if (auto valid_record = record.validate(); !valid_record) return valid_record;
    records.insert(insertion, std::move(record));
    return core::Result<void>::success();
}

std::optional<scene::ObjectId> selected_surface_object(
    const application::ApplicationSnapshot& snapshot) {
    if (snapshot.selection.component_object.has_value()) {
        return snapshot.selection.component_object;
    }
    if (!snapshot.selection.objects.empty()) return snapshot.selection.objects.front();
    return std::nullopt;
}

constexpr std::size_t kMaxAgentDemonstrationTargetSets = 16U;
constexpr std::size_t kMaxExpandedDemonstrationPlanSteps = 256U;

bool is_demonstration_face_topology_chain(const agent::AgentDemonstrationTrace& trace);

std::vector<AgentDemonstrationTargetBindingView> demonstration_binding_requirements(
    const agent::AgentDemonstrationTrace& trace,
    std::size_t target_set_count) {
    std::vector<AgentDemonstrationTargetBindingView> requirements;
    // A face-topology chain binds only its first face; later faces are
    // resolved by replaying the chain on the bound candidate.
    const bool face_chain = is_demonstration_face_topology_chain(trace);
    for (std::size_t target_set_index = 0U;
         target_set_index < target_set_count; ++target_set_index) {
        for (const auto& step : trace.steps) {
            if (face_chain && &step != &trace.steps.front()) break;
            const auto existing = std::find_if(requirements.begin(), requirements.end(),
                [target_set_index, &step](const auto& requirement) {
                    return requirement.target_set_index == target_set_index &&
                        requirement.target_alias == step.target_alias &&
                        requirement.component_alias == step.component_alias;
                });
            if (existing == requirements.end()) {
                requirements.push_back(AgentDemonstrationTargetBindingView{
                    target_set_index, step.target_alias, step.component_alias,
                    step.target_kind, false, {}});
            }
            if (step.edge_reference_alias != 0U) {
                const auto reference_kind = step.target_kind == agent::AgentDemonstrationTargetKind::edge
                    ? agent::AgentDemonstrationTargetKind::vertex : agent::AgentDemonstrationTargetKind::edge;
                requirements.push_back(AgentDemonstrationTargetBindingView{
                    target_set_index, step.target_alias, step.edge_reference_alias,
                    reference_kind, false, {}});
            }
        }
    }
    return requirements;
}

// A multi-command chain of native face-topology edits on one object alias.
// After the first step, each step targets either the same face as the
// previous step or a face the previous step created (a new component alias);
// every step carries both structural signatures so the chain can be replayed
// and verified per step on a candidate.
bool is_demonstration_face_topology_chain(const agent::AgentDemonstrationTrace& trace) {
    if (trace.steps.size() < 2U ||
        trace.steps.size() > application::kMaxNativeFaceChainSteps) {
        return false;
    }
    const auto& first = trace.steps.front();
    std::set<std::uint32_t> seen_components;
    for (std::size_t index = 0U; index < trace.steps.size(); ++index) {
        const auto& step = trace.steps[index];
        const bool supported_tool = step.tool_id == "mesh.inset-face" ||
            step.tool_id == "mesh.extrude-face" || step.tool_id == "mesh.poke-face";
        if (step.target_kind != agent::AgentDemonstrationTargetKind::face || !supported_tool ||
            step.target_alias == 0U || step.target_alias != first.target_alias ||
            step.component_alias == 0U || !step.structure_signature.has_value() ||
            !step.result_object_structure_signature.has_value()) {
            return false;
        }
        const bool same_as_previous = index > 0U &&
            step.component_alias == trace.steps[index - 1U].component_alias;
        if (!same_as_previous && !seen_components.insert(step.component_alias).second) {
            return false;
        }
    }
    return true;
}

bool supports_demonstration_structural_matching(
    const agent::AgentDemonstrationTrace& trace) {
    if (trace.steps.empty()) return false;
    const auto& first = trace.steps.front();
    if (!first.structure_signature.has_value() ||
        !first.result_object_structure_signature.has_value()) {
        return false;
    }
    if (trace.steps.size() == 1U) return true;
    if (is_demonstration_face_topology_chain(trace)) return true;
    if (first.target_kind == agent::AgentDemonstrationTargetKind::vertex &&
        first.tool_id == "mesh.set-vertex-position" && first.target_alias != 0U &&
        first.component_alias != 0U) {
        return std::all_of(trace.steps.begin(), trace.steps.end(), [&first](const auto& step) {
            return step.target_kind == agent::AgentDemonstrationTargetKind::vertex &&
                step.tool_id == "mesh.set-vertex-position" &&
                step.target_alias == first.target_alias &&
                step.component_alias == first.component_alias &&
                step.structure_signature == first.structure_signature &&
                step.result_object_structure_signature == first.result_object_structure_signature;
        });
    }
    if (first.target_kind != agent::AgentDemonstrationTargetKind::object ||
        first.tool_id != "object.translate" || first.target_alias == 0U ||
        first.component_alias != 0U ||
        first.structure_signature != first.result_object_structure_signature) {
        return false;
    }
    return std::all_of(trace.steps.begin(), trace.steps.end(), [&first](const auto& step) {
        return step.target_kind == agent::AgentDemonstrationTargetKind::object &&
            step.tool_id == "object.translate" &&
            step.target_alias == first.target_alias &&
            step.component_alias == first.component_alias &&
            step.structure_signature == first.structure_signature &&
            step.result_object_structure_signature == first.result_object_structure_signature;
    });
}

core::Result<std::string> demonstration_number_text(double value) {
    if (!std::isfinite(value)) {
        return core::Result<std::string>::failure(invalid(
            "demonstration parameter is not finite"));
    }
    std::array<char, 64U> buffer{};
    const auto converted = std::to_chars(
        buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::general);
    if (converted.ec != std::errc{}) {
        return core::Result<std::string>::failure(invalid(
            "demonstration parameter could not be formatted"));
    }
    return core::Result<std::string>::success(
        std::string(buffer.data(), converted.ptr));
}

core::Result<std::string> demonstration_step_intent(
    const agent::AgentDemonstrationTraceStep& step,
    const agent::TargetRef& target,
    const application::ApplicationSnapshot& snapshot,
    std::optional<core::Vec3d> vertex_base_position,
    std::optional<geometry::EdgeId> slide_support,
    std::optional<double> edge_edit_size) {
    if (auto result = step.parameters.validate(step.tool_id); !result) {
        return core::Result<std::string>::failure(result.error());
    }
    if (step.target_kind == agent::AgentDemonstrationTargetKind::object) {
        if (!std::holds_alternative<std::monostate>(target.component) ||
            step.tool_id != "object.translate") {
            return core::Result<std::string>::failure(invalid(
                "object demonstration binding does not match its native operation"));
        }
        const auto x = demonstration_number_text(step.parameters.relative_displacement.x);
        const auto y = demonstration_number_text(step.parameters.relative_displacement.y);
        const auto z = demonstration_number_text(step.parameters.relative_displacement.z);
        if (!x) return core::Result<std::string>::failure(x.error());
        if (!y) return core::Result<std::string>::failure(y.error());
        if (!z) return core::Result<std::string>::failure(z.error());
        return core::Result<std::string>::success(
            "translate object by " + x.value() + " " + y.value() + " " + z.value());
    }

    const auto* instance = snapshot.viewport.scene.find(target.object);
    if (instance == nullptr || instance->mesh == nullptr) {
        return core::Result<std::string>::failure(stale(
            "demonstration target has no current mesh in the viewport snapshot"));
    }
    if (step.target_kind == agent::AgentDemonstrationTargetKind::edge) {
        if (!std::holds_alternative<geometry::EdgeId>(target.component)) {
            return core::Result<std::string>::failure(invalid("demonstration requires a bound edge"));
        }
        if (step.tool_id == "mesh.loop-cut") {
            return core::Result<std::string>::success("loop cut");
        }
        if (step.tool_id == "mesh.set-edge-sharp") {
            return core::Result<std::string>::success(
                step.parameters.parameterization == agent::AgentDemonstrationParameterization::mark_edge_sharp
                    ? "set-edge-sharp" : "clear-edge-sharp");
        }
        if (step.tool_id == "mesh.bevel-edge" && edge_edit_size.has_value()) {
            const auto width = demonstration_number_text(*edge_edit_size);
            if (!width) return core::Result<std::string>::failure(width.error());
            return core::Result<std::string>::success("bevel edge " + width.value() + " segments 1");
        }
        if (step.tool_id != "mesh.split-edge" ||
            (step.edge_reference_alias != 0U && !edge_edit_size.has_value())) {
            return core::Result<std::string>::failure(invalid(
                "edge demonstration requires its split edge and, for an off-center split, a starting vertex"));
        }
        const auto factor = demonstration_number_text(edge_edit_size.value_or(0.5));
        if (!factor) return core::Result<std::string>::failure(factor.error());
        return core::Result<std::string>::success("split edge " + factor.value());
    }
    if (step.target_kind == agent::AgentDemonstrationTargetKind::face) {
        const auto* face_id = std::get_if<geometry::FaceId>(&target.component);
        if (face_id == nullptr) {
            return core::Result<std::string>::failure(invalid(
                "face demonstration binding does not match its native operation"));
        }
        if (step.tool_id == "mesh.poke-face" &&
            step.parameters.parameterization ==
                agent::AgentDemonstrationParameterization::parameterless) {
            return core::Result<std::string>::success("poke face");
        }
        if (step.tool_id == "mesh.set-face-normal" && step.parameters.normal_direction.has_value()) {
            const auto& direction = *step.parameters.normal_direction;
            const auto x = demonstration_number_text(direction.x);
            const auto y = demonstration_number_text(direction.y);
            const auto z = demonstration_number_text(direction.z);
            if (!x) return core::Result<std::string>::failure(x.error());
            if (!y) return core::Result<std::string>::failure(y.error());
            if (!z) return core::Result<std::string>::failure(z.error());
            return core::Result<std::string>::success(
                "set-face-normal " + x.value() + " " + y.value() + " " + z.value());
        }
        if ((step.tool_id != "mesh.inset-face" && step.tool_id != "mesh.extrude-face") ||
            step.parameters.parameterization !=
                agent::AgentDemonstrationParameterization::normalized_face_distance) {
            return core::Result<std::string>::failure(invalid(
                "face demonstration binding does not match its native operation"));
        }
        double longest_edge = 0.0;
        std::size_t boundary_edge_count = 0U;
        for (std::size_t triangle = 0U;
             triangle < instance->mesh->triangle_faces.size(); ++triangle) {
            if (instance->mesh->triangle_faces[triangle] != *face_id) continue;
            for (std::size_t edge = 0U; edge < 3U; ++edge) {
                if (!instance->mesh->triangle_edges[triangle][edge].has_value()) continue;
                const std::size_t first_index = static_cast<std::size_t>(
                    instance->mesh->indices[triangle * 3U + edge]);
                const std::size_t second_index = static_cast<std::size_t>(
                    instance->mesh->indices[triangle * 3U + (edge + 1U) % 3U]);
                if (first_index >= instance->mesh->positions.size() ||
                    second_index >= instance->mesh->positions.size()) {
                    return core::Result<std::string>::failure(stale(
                        "bound demonstration face has invalid compiled vertex data"));
                }
                ++boundary_edge_count;
                longest_edge = std::max(longest_edge,
                    (instance->mesh->positions[second_index] -
                        instance->mesh->positions[first_index]).length());
            }
        }
        if (boundary_edge_count < 3U) {
            return core::Result<std::string>::failure(stale(
                "bound demonstration face is missing or degenerate"));
        }
        const double distance = step.parameters.normalized_distance * longest_edge;
        if (!std::isfinite(distance) || distance <= 0.0) {
            return core::Result<std::string>::failure(invalid(
                "normalized demonstration face distance is invalid for the selected target"));
        }
        const auto formatted = demonstration_number_text(distance);
        if (!formatted) return core::Result<std::string>::failure(formatted.error());
        const std::string operation = step.tool_id == "mesh.inset-face"
            ? "inset face " : "extrude face ";
        return core::Result<std::string>::success(operation + formatted.value());
    }
    if (step.target_kind == agent::AgentDemonstrationTargetKind::vertex) {
        const auto* vertex_id = std::get_if<geometry::VertexId>(&target.component);
        if (vertex_id == nullptr) {
            return core::Result<std::string>::failure(invalid(
                "vertex demonstration binding does not match its native operation"));
        }
        const auto vertex = std::find(
            instance->mesh->vertex_ids.begin(), instance->mesh->vertex_ids.end(), *vertex_id);
        if (vertex == instance->mesh->vertex_ids.end()) {
            return core::Result<std::string>::failure(stale(
                "bound demonstration vertex is missing"));
        }
        if (step.tool_id == "mesh.slide-vertex" && slide_support.has_value()) {
            const auto factor = demonstration_number_text(step.parameters.edge_fraction);
            if (!factor) return core::Result<std::string>::failure(factor.error());
            return core::Result<std::string>::success(
                "slide vertex " + factor.value() + " along edge " + std::to_string(slide_support->value));
        }
        if (step.tool_id != "mesh.set-vertex-position") {
            return core::Result<std::string>::failure(invalid(
                "vertex demonstration requires a bound support edge for sliding"));
        }
        const auto vertex_index = static_cast<std::size_t>(std::distance(
            instance->mesh->vertex_ids.begin(), vertex));
        const auto position = vertex_base_position.value_or(
            instance->mesh->positions[vertex_index]) +
            step.parameters.relative_displacement;
        const auto x = demonstration_number_text(position.x);
        const auto y = demonstration_number_text(position.y);
        const auto z = demonstration_number_text(position.z);
        if (!x) return core::Result<std::string>::failure(x.error());
        if (!y) return core::Result<std::string>::failure(y.error());
        if (!z) return core::Result<std::string>::failure(z.error());
        return core::Result<std::string>::success(
            "move vertex to " + x.value() + " " + y.value() + " " + z.value());
    }
    return core::Result<std::string>::failure(invalid(
        "demonstration trace target kind is unsupported"));
}

bool valid(Theme value) noexcept {
    return value == Theme::dark || value == Theme::light || value == Theme::high_contrast;
}

bool valid(Density value) noexcept {
    return value == Density::compact || value == Density::standard || value == Density::touch;
}

bool valid(OperatorMode value) noexcept {
    return value == OperatorMode::person_first || value == OperatorMode::ai_first;
}

bool valid(Workspace value) noexcept {
    return value == Workspace::model || value == Workspace::sculpt ||
        value == Workspace::uv ||
        value == Workspace::engineering ||
        value == Workspace::condition ||
        value == Workspace::cad || value == Workspace::build ||
        value == Workspace::material || value == Workspace::animate ||
        value == Workspace::review || value == Workspace::ai ||
        value == Workspace::production;
}

bool valid(Panel value) noexcept {
    return value == Panel::scene || value == Panel::viewport || value == Panel::inspector ||
        value == Panel::operations || value == Panel::graph || value == Panel::assets ||
        value == Panel::timeline || value == Panel::problems || value == Panel::console;
}

bool valid(BottomPanel value) noexcept {
    return value == BottomPanel::operations || value == BottomPanel::graph ||
        value == BottomPanel::assets || value == BottomPanel::timeline ||
        value == BottomPanel::problems || value == BottomPanel::console;
}

bool valid(ProjectRecordKind value) noexcept {
    return static_cast<int>(value) >= static_cast<int>(ProjectRecordKind::scene_hierarchy) &&
        static_cast<int>(value) <= static_cast<int>(ProjectRecordKind::character_review_gates);
}

std::vector<WorkspaceDefinition> make_workspace_registry() {
    const std::vector<Panel> model_panels{
        Panel::scene, Panel::viewport, Panel::inspector, Panel::operations, Panel::problems};
    const std::vector<Panel> graph_panels{
        Panel::scene, Panel::viewport, Panel::inspector, Panel::graph, Panel::problems};
    const std::vector<Panel> asset_panels{
        Panel::scene, Panel::viewport, Panel::assets, Panel::inspector, Panel::problems};
    const std::vector<Panel> engineering_panels{
        Panel::scene, Panel::viewport, Panel::assets, Panel::inspector,
        Panel::operations, Panel::problems};
    const std::vector<Panel> timeline_panels{
        Panel::scene, Panel::viewport, Panel::inspector, Panel::timeline, Panel::problems};
    using R = ProjectRecordKind;
    const auto future = [](Workspace workspace,
                           std::string id,
                           std::string label,
                           std::vector<Panel> panels,
                           BottomPanel bottom,
                           std::string reason,
                           std::vector<ProjectRecordKind> reads,
                           std::vector<ProjectRecordKind> writes) {
        return WorkspaceDefinition{
            workspace, std::move(id), std::move(label), std::move(panels), bottom, false,
            std::move(reason), std::move(reads), std::move(writes)};
    };
    // Every record family has one writing workspace. Imports of source assets
    // are owned by Model; scientific_model has no writer in this build.
    return {
        {Workspace::model, "model", "Model", model_panels, BottomPanel::operations, true, {},
         {R::surface_attributes, R::sculpt_layers, R::materials},
         {R::scene_hierarchy, R::mesh_topology, R::presentation, R::curves_and_sweeps,
          R::source_assets}},
        {Workspace::sculpt, "sculpt", "Sculpt", model_panels, BottomPanel::operations,
         true, {}, {R::scene_hierarchy, R::mesh_topology, R::materials}, {R::sculpt_layers}},
        {Workspace::uv, "uv", "UV", asset_panels, BottomPanel::assets, true, {},
         {R::scene_hierarchy, R::mesh_topology, R::materials, R::source_assets},
         {R::surface_attributes}},
        {Workspace::engineering, "engineering", "Engineering", engineering_panels,
         BottomPanel::problems, true, {}, {R::scene_hierarchy, R::mesh_topology},
         {R::connection_graph}},
        {Workspace::condition, "condition", "CONDITION", engineering_panels,
         BottomPanel::problems, true, {}, {R::scene_hierarchy, R::mesh_topology, R::materials},
         {R::world_model, R::roads, R::aging_layers}},
        future(Workspace::cad, "cad", "CAD", graph_panels, BottomPanel::graph,
               "CAD sketch and constraint tools are not available in this build",
               {R::scene_hierarchy, R::mesh_topology}, {}),
        future(Workspace::build, "build", "Build", asset_panels, BottomPanel::assets,
               "build and assembly tools are not available in this build",
               {R::scene_hierarchy, R::source_assets}, {}),
        {Workspace::material, "material", "Material", asset_panels,
         BottomPanel::assets, true, {},
         {R::scene_hierarchy, R::mesh_topology, R::surface_attributes, R::source_assets},
         {R::materials}},
        // Character keeps the persisted id "animate". Rig, skin, animate,
        // face and sim are its tool modes (workspace::CharacterMode).
        {Workspace::animate, "animate", "Character", timeline_panels, BottomPanel::timeline,
         true, {}, {R::scene_hierarchy, R::mesh_topology}, {R::rigs_and_motion, R::garments}},
        {Workspace::review, "review", "Review", model_panels, BottomPanel::problems,
         true, {}, {R::scene_hierarchy, R::mesh_topology, R::surface_attributes, R::materials,
         R::presentation, R::rigs_and_motion}, {R::character_review_gates}},
        {Workspace::ai, "ai", "AI", graph_panels, BottomPanel::graph, true, {},
         {R::scene_hierarchy, R::mesh_topology, R::materials}, {}},
        // Production prepares, bakes and publishes derived artifacts from
        // the project. It changes no project record family.
        {Workspace::production, "production", "Production", asset_panels, BottomPanel::assets,
         true, {}, {R::scene_hierarchy, R::mesh_topology, R::surface_attributes, R::materials,
         R::source_assets}, {}},
    };
}

std::vector<application::Pane> application_panes(const std::vector<Panel>& panels) {
    std::vector<application::Pane> result;
    const auto add = [&result](application::Pane pane) {
        if (std::find(result.begin(), result.end(), pane) == result.end()) result.push_back(pane);
    };
    for (const Panel panel : panels) {
        switch (panel) {
        case Panel::scene: add(application::Pane::outliner); break;
        case Panel::viewport: add(application::Pane::viewport); break;
        case Panel::inspector: add(application::Pane::inspector); break;
        case Panel::problems: add(application::Pane::problems); break;
        case Panel::operations: add(application::Pane::history); break;
        case Panel::graph:
        case Panel::assets:
        case Panel::timeline:
        case Panel::console:
            break;
        }
    }
    return result;
}

bool is_operation_action(const application::ApplicationAction& action) {
    return std::visit([](const auto& value) {
        using Action = std::decay_t<decltype(value)>;
        return std::is_same_v<Action, application::NewProjectAction> ||
            std::is_same_v<Action, application::OpenProjectAction> ||
            std::is_same_v<Action, application::SaveProjectAction> ||
            std::is_same_v<Action, application::UndoAction> ||
            std::is_same_v<Action, application::RedoAction> ||
            std::is_same_v<Action, application::InvokeToolAction> ||
            std::is_same_v<Action, application::RepeatLastToolAction> ||
            std::is_same_v<Action, application::AdjustLastToolAction> ||
            std::is_same_v<Action, application::CreateBoxAction> ||
            std::is_same_v<Action, application::SnapModuleAnchorsAction> ||
            std::is_same_v<Action, application::DetachModuleAction> ||
            std::is_same_v<Action, application::RefreshChildModuleMatesAction> ||
            std::is_same_v<Action, application::CreatePlaneAction> ||
            std::is_same_v<Action, application::CreatePanelWithOpeningAction> ||
            std::is_same_v<Action, application::CreateSolidStairAction> ||
            std::is_same_v<Action, application::CreateSketchPadAction> ||
            std::is_same_v<Action, application::RegenerateSketchPadAction> ||
            std::is_same_v<Action, application::MirrorMeshCopyAction> ||
            std::is_same_v<Action, application::SubdivideMeshCopyAction> ||
            std::is_same_v<Action, application::UvIslandCopyAction> ||
            std::is_same_v<Action, application::BridgeBoundaryCopyAction> ||
            std::is_same_v<Action, application::BooleanMeshCopyAction> ||
            std::is_same_v<Action, application::KnifeFaceStripAction> ||
            std::is_same_v<Action, application::CreateMaterialAction> ||
            std::is_same_v<Action, application::UpdateMaterialAction> ||
            std::is_same_v<Action, application::SetMaterialRegionAssignmentAction> ||
            std::is_same_v<Action, application::SetMaterialGraphAction> ||
            std::is_same_v<Action, application::SetMaterialGraphBindingAction> ||
            std::is_same_v<Action, application::SetMaterialGraphInputsAction> ||
            std::is_same_v<Action, application::ImportMaterialTextureSourceAction> ||
            std::is_same_v<Action, application::ApplyFurCoatMaterialAction> ||
            std::is_same_v<Action, application::ReimportMaterialTextureSourceAction> ||
            std::is_same_v<Action, application::SetPresentationCatalogAction> ||
            std::is_same_v<Action, application::CreateMeshObjectAction> ||
            std::is_same_v<Action, application::ImportGltfSceneAction> ||
            std::is_same_v<Action, application::DuplicateMeshInstanceAction> ||
            std::is_same_v<Action, application::DuplicateMeshInstanceBatchAction> ||
            std::is_same_v<Action, application::ApplySourceReimportPlanAction> ||
            std::is_same_v<Action, application::RelinkMovedSourceAction> ||
            std::is_same_v<Action, application::GenerateUniqueLightmapUvAction> ||
            std::is_same_v<Action, application::PackUvIslandsAction> ||
            std::is_same_v<Action, application::ProjectUvPlanarAction> ||
            std::is_same_v<Action, application::RelaxUvTrianglesAction> ||
            std::is_same_v<Action, application::RepairDegenerateUvAction> ||
            std::is_same_v<Action, application::SetUvCoordinateAction> ||
            std::is_same_v<Action, application::SetUvSeamMarkAction> ||
            std::is_same_v<Action, application::AlignUvSeamAction> ||
            std::is_same_v<Action, application::SetDecalPlacementAction> ||
            std::is_same_v<Action, application::AppendSculptStrokeAction> ||
            std::is_same_v<Action, application::AppendSculptSurfaceStrokeAction> ||
            std::is_same_v<Action, application::SetSculptLayerVisibilityAction> ||
            std::is_same_v<Action, application::SetSculptLayerWeightAction> ||
            std::is_same_v<Action, application::MoveSculptLayerAction> ||
            std::is_same_v<Action, application::CreateGarmentSourceAction> ||
            std::is_same_v<Action, application::SetGarmentFabricAction> ||
            std::is_same_v<Action, application::DetachGarmentClothReceiptAction> ||
            std::is_same_v<Action, application::SetGarmentCollisionCapsuleAction> ||
            std::is_same_v<Action, application::SetGarmentPinAction> ||
            std::is_same_v<Action, application::SetGarmentAttachmentAction> ||
            std::is_same_v<Action, application::ConvertGarmentAnchorAction> ||
            std::is_same_v<Action, application::UpgradeGarmentSourceAction> ||
            std::is_same_v<Action, application::ApplySkinWeightPaintAction> ||
            std::is_same_v<Action, application::ApplySkinWeightStrokeAction> ||
            std::is_same_v<Action, application::SplitGarmentPanelAction> ||
            std::is_same_v<Action, application::AddGarmentSeamAction> ||
            std::is_same_v<Action, application::AddGarmentSeamChainsAction> ||
            std::is_same_v<Action, application::EditGarmentSeamAction> ||
            std::is_same_v<Action, application::CreatePlantScatterBatchAction> ||
            std::is_same_v<Action, application::SetObjectTransformAction> ||
            std::is_same_v<Action, application::ImportEngineeringFixtureAction> ||
            std::is_same_v<Action, application::ImportEngineeringAuthoringAction> ||
            std::is_same_v<Action, application::ImportEngineeringBomCsvAction> ||
            std::is_same_v<Action, application::ImportEngineeringRequirementCsvAction> ||
            std::is_same_v<Action, application::ImportEngineeringPathResultAction> ||
            std::is_same_v<Action, application::AttachEngineeringEvidenceAction> ||
            std::is_same_v<Action, application::CreateEngineeringRequirementAction> ||
            std::is_same_v<Action, application::ReviewEngineeringRequirementAction> ||
            std::is_same_v<Action, application::CreateEngineeringCharacteristicAction> ||
            std::is_same_v<Action, application::CreateEngineeringTargetAction> ||
            std::is_same_v<Action, application::UpdateEngineeringWorkcellAction> ||
            std::is_same_v<Action, application::CreateEngineeringKeepOutAction> ||
            std::is_same_v<Action, application::CreateEngineeringWorkcellFrameAction> ||
            std::is_same_v<Action, application::ReviewEngineeringTargetAction> ||
            std::is_same_v<Action, application::InvalidateEngineeringSourceAction> ||
            std::is_same_v<Action, application::ImportConditionFixtureAction> ||
            std::is_same_v<Action, application::ImportConditionAuthoringAction> ||
            std::is_same_v<Action, application::BindConditionAssetObjectAction> ||
            std::is_same_v<Action, application::AddConditionInteractionAnchorAction> ||
            std::is_same_v<Action, application::AddConditionPrefabAction> ||
            std::is_same_v<Action, application::InstantiateConditionPrefabAction> ||
            std::is_same_v<Action, application::RebaseConditionPrefabAction> ||
            std::is_same_v<Action, application::ReplaceConnectionPortGraphAction> ||
            std::is_same_v<Action, application::AddConnectionPortAction> ||
            std::is_same_v<Action, application::RemoveConnectionPortAction> ||
            std::is_same_v<Action, application::RemoveConnectionEdgeAction> ||
            std::is_same_v<Action, application::ConnectConditionPrefabSocketsAction> ||
            std::is_same_v<Action, application::AddConditionCollectionAction> ||
            std::is_same_v<Action, application::AddConditionRegionKitAction> ||
            std::is_same_v<Action, application::AddConditionKinematicAssemblyAction> ||
            std::is_same_v<Action, application::ReplaceConditionAuthoredRecordAction> ||
            std::is_same_v<Action, application::DeleteConditionAuthoredRecordAction> ||
            std::is_same_v<Action, application::InvalidateConditionSourceAction> ||
            std::is_same_v<Action, application::CreateSpatialFieldAction> ||
            std::is_same_v<Action, application::PaintSpatialFieldAction>;
    }, action);
}

ai::Context make_ai_context(
    const application::ApplicationSnapshot& snapshot,
    const editor::AuthoringContext& authoring,
    std::uint32_t permitted_effects =
        ai::effect_mask(ai::CapabilityEffect::geometry) |
        ai::effect_mask(ai::CapabilityEffect::topology)) {
    auto ontology = ai::build_operation_ontology(snapshot.tools);
    // These mesh edits require workbench review, scope and effect budgets,
    // and project-generation fencing.
    std::erase_if(ontology, [](const auto& operation) {
        return operation.id == "mesh.slide-vertex" || operation.id == "mesh.split-edge" ||
            operation.id == "mesh.bevel-edge" || operation.id == "mesh.loop-cut" ||
            operation.id == "mesh.knife-cut" || operation.id == "mesh.bevel-vertex" ||
            operation.id == "mesh.dissolve-edge" || operation.id == "mesh.tri-to-quad" ||
            operation.id == "mesh.remove-face" || operation.id == "mesh.set-edge-sharp" ||
            operation.id == "mesh.set-face-normal" ||
            operation.id == "mesh.merge-vertices" || operation.id == "mesh.merge-by-distance";
    });
    return ai::Context{
        snapshot.project_revision,
        authoring,
        ai::project_capabilities(ontology, permitted_effects)};
}

bool same_ai_preview(
    const ai::Proposal& proposal,
    const editor::AuthoringPreview& preview) {
    if (proposal.base_revision != preview.base_revision() ||
        proposal.context != preview.context() ||
        proposal.preview_kind != preview.kind()) {
        return false;
    }
    const auto& expected = proposal.parameters;
    const auto& actual = preview.parameters();
    if (expected.segments != actual.segments ||
        expected.distance != actual.distance || expected.factor != actual.factor ||
        expected.support_edge != actual.support_edge) return false;
    if (expected.position.has_value() != actual.position.has_value()) return false;
    if (expected.position.has_value()) {
        const auto& left = *expected.position;
        const auto& right = *actual.position;
        if (left.x != right.x || left.y != right.y || left.z != right.z) return false;
    }
    if (expected.transform.has_value() != actual.transform.has_value()) return false;
    return !expected.transform.has_value();
}

std::string serialize_panels(const std::vector<Panel>& panels) {
    std::string result;
    for (std::size_t index = 0U; index < panels.size(); ++index) {
        if (index != 0U) result.push_back(',');
        result += panel_name(panels[index]);
    }
    return result;
}

core::Result<Panel> parse_panel(std::string_view value) {
    for (const Panel panel : {
             Panel::scene, Panel::viewport, Panel::inspector, Panel::operations,
             Panel::graph, Panel::assets, Panel::timeline, Panel::problems, Panel::console}) {
        if (value == panel_name(panel)) return core::Result<Panel>::success(panel);
    }
    return core::Result<Panel>::failure(validation("workspace preference panel is invalid"));
}

template <typename Enum>
core::Result<Enum> parse_enum(std::string_view value, const std::vector<std::pair<std::string_view, Enum>>& names) {
    for (const auto& [name, parsed] : names) {
        if (value == name) return core::Result<Enum>::success(parsed);
    }
    return core::Result<Enum>::failure(validation("workspace preference enum is invalid"));
}

core::Result<UiPreferences> parse_preferences(std::string_view text) {
    if (text.size() > kMaxPreferenceBytes) {
        return core::Result<UiPreferences>::failure(validation("workspace preferences are too large"));
    }
    std::map<std::string, std::string> fields;
    std::size_t cursor = 0U;
    while (cursor < text.size()) {
        const std::size_t end = text.find('\n', cursor);
        const std::size_t line_end = end == std::string_view::npos ? text.size() : end;
        std::string_view line = text.substr(cursor, line_end - cursor);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1U);
        if (line.size() > kMaxPreferenceLineBytes) {
            return core::Result<UiPreferences>::failure(validation("workspace preference line is too long"));
        }
        if (!line.empty()) {
            const std::size_t separator = line.find('=');
            if (separator == std::string_view::npos || separator == 0U ||
                !fields.emplace(std::string(line.substr(0U, separator)),
                                std::string(line.substr(separator + 1U))).second) {
                return core::Result<UiPreferences>::failure(validation("workspace preference field is malformed"));
            }
        }
        if (end == std::string_view::npos) break;
        cursor = end + 1U;
    }
    const auto header = fields.find("header");
    const bool legacy_format = header != fields.end() &&
        header->second == "CARTOGRAPHER_UI_PREFS_V1";
    const bool current_format = header != fields.end() &&
        header->second == "CARTOGRAPHER_UI_PREFS_V2";
    if (!legacy_format && !current_format) {
        return core::Result<UiPreferences>::failure(validation("workspace preference header is invalid"));
    }
    if (fields.size() != (current_format ? 8U : 7U)) {
        return core::Result<UiPreferences>::failure(validation("workspace preference field set is invalid"));
    }
    const auto get = [&fields](std::string_view key) -> core::Result<std::string> {
        const auto found = fields.find(std::string(key));
        if (found == fields.end()) {
            return core::Result<std::string>::failure(
                validation("workspace preference field is missing: " + std::string(key)));
        }
        return core::Result<std::string>::success(found->second);
    };
    const auto mode = get("operator_mode");
    const auto workspace = get("workspace");
    const auto density = get("density");
    const auto theme = get("theme");
    const auto bottom = get("bottom_panel");
    const auto panels = get("panels");
    const auto auto_approve = [&]() -> core::Result<bool> {
        if (!current_format) return core::Result<bool>::success(true);
        const auto value = get("ai_auto_approve");
        if (!value) return core::Result<bool>::failure(value.error());
        if (value.value() == "1") return core::Result<bool>::success(true);
        if (value.value() == "0") return core::Result<bool>::success(false);
        return core::Result<bool>::failure(
            validation("workspace preference AI auto-approve flag is invalid"));
    }();
    if (!mode || !workspace || !density || !theme || !bottom || !panels || !auto_approve) {
        const auto& diagnostic = !mode ? mode.error() : !workspace ? workspace.error() :
            !density ? density.error() : !theme ? theme.error() :
            !bottom ? bottom.error() : !panels ? panels.error() : auto_approve.error();
        return core::Result<UiPreferences>::failure(diagnostic);
    }
    const auto parsed_mode = parse_enum<OperatorMode>(mode.value(), {
        {"person-first", OperatorMode::person_first}, {"ai-first", OperatorMode::ai_first}});
    const auto parsed_workspace = parse_enum<Workspace>(workspace.value(), {
        {"model", Workspace::model}, {"sculpt", Workspace::sculpt},
        {"uv", Workspace::uv},
        {"engineering", Workspace::engineering}, {"condition", Workspace::condition},
        {"cad", Workspace::cad},
        {"build", Workspace::build}, {"material", Workspace::material},
        {"animate", Workspace::animate}, {"review", Workspace::review}, {"ai", Workspace::ai},
        {"production", Workspace::production}});
    const auto parsed_density = parse_enum<Density>(density.value(), {
        {"compact", Density::compact}, {"standard", Density::standard}, {"touch", Density::touch}});
    const auto parsed_theme = parse_enum<Theme>(theme.value(), {
        {"dark", Theme::dark}, {"light", Theme::light}, {"high-contrast", Theme::high_contrast}});
    const auto parsed_bottom = parse_enum<BottomPanel>(bottom.value(), {
        {"operations", BottomPanel::operations}, {"graph", BottomPanel::graph},
        {"assets", BottomPanel::assets}, {"timeline", BottomPanel::timeline},
        {"problems", BottomPanel::problems}, {"console", BottomPanel::console}});
    if (!parsed_mode || !parsed_workspace || !parsed_density || !parsed_theme || !parsed_bottom) {
        const auto& diagnostic = !parsed_mode ? parsed_mode.error() :
            !parsed_workspace ? parsed_workspace.error() : !parsed_density ? parsed_density.error() :
            !parsed_theme ? parsed_theme.error() : parsed_bottom.error();
        return core::Result<UiPreferences>::failure(diagnostic);
    }

    UiPreferences result;
    result.operator_mode = parsed_mode.value();
    result.workspace = parsed_workspace.value();
    result.density = parsed_density.value();
    result.theme = parsed_theme.value();
    result.bottom_panel = parsed_bottom.value();
    result.ai_auto_approve = auto_approve.value();
    result.visible_panels.clear();
    std::size_t panel_cursor = 0U;
    while (panel_cursor <= panels.value().size()) {
        const std::size_t separator = panels.value().find(',', panel_cursor);
        const std::string_view name = std::string_view(panels.value()).substr(
            panel_cursor, separator == std::string::npos ? std::string::npos : separator - panel_cursor);
        if (name.empty()) {
            return core::Result<UiPreferences>::failure(validation("workspace preference panel list is invalid"));
        }
        const auto parsed_panel = parse_panel(name);
        if (!parsed_panel) return core::Result<UiPreferences>::failure(parsed_panel.error());
        result.visible_panels.push_back(parsed_panel.value());
        if (separator == std::string::npos) break;
        panel_cursor = separator + 1U;
    }
    if (auto valid_result = result.validate(); !valid_result) {
        return core::Result<UiPreferences>::failure(valid_result.error());
    }
    return core::Result<UiPreferences>::success(std::move(result));
}

std::string serialize_preferences(const UiPreferences& preferences) {
    return std::string("header=CARTOGRAPHER_UI_PREFS_V2\n") +
        "operator_mode=" + operator_mode_name(preferences.operator_mode) + "\n" +
        "workspace=" + workspace_name(preferences.workspace) + "\n" +
        "density=" + density_name(preferences.density) + "\n" +
        "theme=" + theme_name(preferences.theme) + "\n" +
        "bottom_panel=" + bottom_panel_name(preferences.bottom_panel) + "\n" +
        "ai_auto_approve=" + std::string(preferences.ai_auto_approve ? "1\n" : "0\n") +
        "panels=" + serialize_panels(preferences.visible_panels) + "\n";
}

core::Result<void> atomic_replace(
    const std::filesystem::path& temporary,
    const std::filesystem::path& destination) {
#ifdef _WIN32
    if (!MoveFileExW(temporary.wstring().c_str(), destination.wstring().c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return core::Result<void>::failure(io_error("unable to publish file atomically"));
    }
    return core::Result<void>::success();
#else
    std::error_code error;
    std::filesystem::rename(temporary, destination, error);
    if (error) {
        return core::Result<void>::failure(io_error(
            "unable to publish file atomically: " + error.message()));
    }
    return core::Result<void>::success();
#endif
}

std::filesystem::path preference_temporary_path(const std::filesystem::path& path) {
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto counter = g_preference_temp_counter.fetch_add(1U, std::memory_order_relaxed);
    return std::filesystem::path(
        path.string() + ".tmp-" + std::to_string(static_cast<unsigned long long>(ticks)) +
        "-" + std::to_string(static_cast<unsigned long long>(counter)));
}

core::Result<std::string> read_bounded_file(
    const std::filesystem::path& path,
    std::size_t maximum_bytes,
    std::string_view description,
    std::stop_token stop = {}) {
    if (stop.stop_requested()) return core::Result<std::string>::failure(
        invalid_state(std::string(description) + " read cancelled"));
    if (path.empty() || path.filename().empty()) {
        return core::Result<std::string>::failure(invalid(
            std::string(description) + " path must name a file"));
    }
    std::error_code error;
    const auto native_path = core::native_io_path(path, error);
    if (error) return core::Result<std::string>::failure(io_error(
        "unable to resolve " + std::string(description) + " path"));
    if (!std::filesystem::is_regular_file(native_path, error)) {
        return core::Result<std::string>::failure(error
            ? io_error(std::string(description) + " file is unavailable")
            : core::Diagnostic(core::ErrorCode::not_found,
                std::string(description) + " file does not exist"));
    }
    const auto size = std::filesystem::file_size(native_path, error);
    if (error) return core::Result<std::string>::failure(io_error(
        "unable to inspect " + std::string(description) + " size"));
    if (size > maximum_bytes || size > std::numeric_limits<std::size_t>::max() ||
        size > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max())) {
        return core::Result<std::string>::failure(validation(
            std::string(description) + " file exceeds the supported size"));
    }
    std::ifstream stream(native_path, std::ios::binary);
    if (!stream) return core::Result<std::string>::failure(io_error(
        "unable to open " + std::string(description) + " file"));
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!stop.stop_possible()) {
        if (!bytes.empty()) stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (stream.gcount() != static_cast<std::streamsize>(bytes.size()) || stream.bad()) {
            return core::Result<std::string>::failure(io_error(
                "unable to read complete " + std::string(description) + " file"));
        }
    } else {
        constexpr std::size_t chunk_bytes = 64U * 1024U;
        for (std::size_t offset = 0U; offset < bytes.size();) {
            if (stop.stop_requested()) return core::Result<std::string>::failure(
                invalid_state(std::string(description) + " read cancelled"));
            const auto count = std::min(chunk_bytes, bytes.size() - offset);
            stream.read(bytes.data() + offset, static_cast<std::streamsize>(count));
            if (stream.gcount() != static_cast<std::streamsize>(count) || stream.bad()) {
                return core::Result<std::string>::failure(io_error(
                    "unable to read complete " + std::string(description) + " file"));
            }
            offset += count;
        }
    }
    if (stop.stop_requested()) return core::Result<std::string>::failure(
        invalid_state(std::string(description) + " read cancelled"));
    if (stream.peek() != std::char_traits<char>::eof()) {
        return core::Result<std::string>::failure(stale(
            std::string(description) + " file changed while it was being read"));
    }
    return core::Result<std::string>::success(std::move(bytes));
}

core::Result<std::string> read_file_prefix(
    const std::filesystem::path& path,
    std::size_t maximum_bytes,
    std::string_view description) {
    if (path.empty() || path.filename().empty()) {
        return core::Result<std::string>::failure(invalid(
            std::string(description) + " path must name a file"));
    }
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return core::Result<std::string>::failure(error
            ? io_error(std::string(description) + " file is unavailable")
            : core::Diagnostic(core::ErrorCode::not_found,
                std::string(description) + " file does not exist"));
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return core::Result<std::string>::failure(io_error(
            "unable to open " + std::string(description) + " file"));
    }
    std::string prefix(maximum_bytes, '\0');
    stream.read(prefix.data(), static_cast<std::streamsize>(prefix.size()));
    const auto read = stream.gcount();
    if (stream.bad() || (stream.fail() && !stream.eof())) {
        return core::Result<std::string>::failure(io_error(
            "unable to read " + std::string(description) + " header"));
    }
    prefix.resize(static_cast<std::size_t>(read));
    return core::Result<std::string>::success(std::move(prefix));
}

struct PendingMeshSource {
    std::filesystem::path project_root;
    std::filesystem::path staged_path;
    std::string identity;
    std::string bytes;
    assets::Sha256Digest digest;
};

struct StagedMeshSource {
    std::string relative_path;
    assets::Sha256Digest digest;
};

bool is_within_directory(
    const std::filesystem::path& directory,
    const std::filesystem::path& candidate) {
    const auto relative = candidate.lexically_relative(directory);
    if (relative.empty() || relative.is_absolute()) return false;
    for (const auto& component : relative) {
        if (component == "..") return false;
    }
    return true;
}

core::Result<void> validate_managed_directory_chain(
    const std::filesystem::path& project_root,
    const std::filesystem::path& directory) {
    if (!is_within_directory(project_root, directory)) {
        return core::Result<void>::failure(validation(
            "managed mesh directory escaped the saved project directory"));
    }
    const auto relative = directory.lexically_relative(project_root);
    auto cursor = project_root;
    std::error_code error;
    for (const auto& component : relative) {
        cursor /= component;
        const auto native_cursor = core::native_io_path(cursor, error);
        if (error) return core::Result<void>::failure(io_error(
            "unable to resolve managed mesh directory"));
        const auto status = std::filesystem::symlink_status(native_cursor, error);
        if (error && error != std::errc::no_such_file_or_directory) {
            return core::Result<void>::failure(io_error(
                "unable to inspect managed mesh directory"));
        }
        error.clear();
        if (std::filesystem::is_symlink(status) ||
            (std::filesystem::exists(status) && !std::filesystem::is_directory(status))) {
            return core::Result<void>::failure(validation(
                "managed mesh directory contains a link or non-directory component"));
        }
    }
    return core::Result<void>::success();
}

core::Result<PendingMeshSource> stage_mesh_source(
    const std::filesystem::path& source_path,
    const std::filesystem::path& project_path) {
    constexpr std::size_t kMaxMeshSourceBytes = 128U * 1024U * 1024U;
    std::error_code error;
    const auto native_source = core::native_io_path(source_path, error);
    if (error) return core::Result<PendingMeshSource>::failure(io_error(
        "mesh source is not a readable regular file"));
    const auto canonical_source = std::filesystem::canonical(native_source, error);
    if (error || !std::filesystem::is_regular_file(native_source, error) || error) {
        return core::Result<PendingMeshSource>::failure(io_error(
            "mesh source is not a readable regular file"));
    }
    auto bytes = read_bounded_file(
        canonical_source, kMaxMeshSourceBytes, "mesh source");
    if (!bytes) return core::Result<PendingMeshSource>::failure(bytes.error());

    const std::filesystem::path requested_root = project_path.parent_path().empty()
        ? std::filesystem::current_path(error)
        : project_path.parent_path();
    if (error) return core::Result<PendingMeshSource>::failure(io_error(
        "unable to resolve the saved project directory"));
    const auto native_root = core::native_io_path(requested_root, error);
    if (error) return core::Result<PendingMeshSource>::failure(io_error(
        "unable to resolve the saved project directory"));
    const auto project_root = std::filesystem::weakly_canonical(native_root, error);
    if (error || project_root.empty()) return core::Result<PendingMeshSource>::failure(io_error(
        "unable to resolve the saved project directory"));

    const auto* source_data = reinterpret_cast<const std::uint8_t*>(bytes.value().data());
    const std::span<const std::uint8_t> source_span(source_data, bytes.value().size());
    const auto digest = assets::sha256(source_span);
    const std::string canonical_locator = canonical_source.generic_string();
    const auto* locator_data = reinterpret_cast<const std::uint8_t*>(canonical_locator.data());
    const auto identity_digest = assets::sha256(std::span<const std::uint8_t>(
        locator_data, canonical_locator.size()));
    const std::string identity = "mesh.source." + identity_digest.hex().substr(0U, 32U);

    const auto staging_root = project_root / ".carto-assets" / "import-staging";
    if (auto checked = validate_managed_directory_chain(project_root, staging_root); !checked) {
        return core::Result<PendingMeshSource>::failure(checked.error());
    }
    const auto native_staging_root = core::native_io_path(staging_root, error);
    if (error) return core::Result<PendingMeshSource>::failure(io_error(
        "unable to resolve the private mesh import staging directory"));
    core::create_directories(native_staging_root, error);
    if (error) return core::Result<PendingMeshSource>::failure(io_error(
        "unable to create the private mesh import staging directory"));
    const auto staged_path = core::native_io_path(
        preference_temporary_path(staging_root / (digest.hex() + ".snapshot")), error);
    if (error) return core::Result<PendingMeshSource>::failure(io_error(
        "unable to resolve a private mesh import snapshot"));
    std::ofstream staged_file(staged_path, std::ios::binary | std::ios::trunc);
    if (!staged_file) return core::Result<PendingMeshSource>::failure(io_error(
        "unable to create a private mesh import snapshot"));
    staged_file.write(bytes.value().data(), static_cast<std::streamsize>(bytes.value().size()));
    staged_file.flush();
    staged_file.close();
    if (!staged_file) {
        std::filesystem::remove(staged_path, error);
        return core::Result<PendingMeshSource>::failure(io_error(
            "unable to write the private mesh import snapshot"));
    }
    return core::Result<PendingMeshSource>::success(PendingMeshSource{
        project_root, staged_path, identity, std::move(bytes.value()), digest});
}

void remove_pending_mesh_source(const PendingMeshSource& pending) {
    std::error_code error;
    const auto parent = std::filesystem::weakly_canonical(
        pending.staged_path.parent_path(), error);
    if (error || !is_within_directory(pending.project_root, parent)) return;
    std::filesystem::remove(pending.staged_path, error);
}

core::Result<StagedMeshSource> persist_mesh_source(
    const PendingMeshSource& pending,
    MeshImportFormat format) {
    constexpr std::size_t kMaxMeshSourceBytes = 128U * 1024U * 1024U;
    const auto staged_bytes = read_bounded_file(
        pending.staged_path, kMaxMeshSourceBytes, "staged mesh source");
    if (!staged_bytes) return core::Result<StagedMeshSource>::failure(staged_bytes.error());
    const auto* staged_data = reinterpret_cast<const std::uint8_t*>(staged_bytes.value().data());
    if (assets::sha256(std::span<const std::uint8_t>(
            staged_data, staged_bytes.value().size())) != pending.digest) {
        return core::Result<StagedMeshSource>::failure(stale(
            "staged mesh source changed while the importer was reading it"));
    }
    const auto* source_data = reinterpret_cast<const std::uint8_t*>(pending.bytes.data());
    const std::span<const std::uint8_t> source_span(source_data, pending.bytes.size());
    const auto store_root = pending.project_root / ".carto-assets" / "source-blobs";
    assets::BlobStore store(store_root);
    const auto destination = store.path_for(pending.digest);
    if (auto checked = validate_managed_directory_chain(
            pending.project_root, destination.parent_path()); !checked) {
        return core::Result<StagedMeshSource>::failure(checked.error());
    }
    std::error_code error;
    const auto native_destination = core::native_io_path(destination, error);
    if (error) return core::Result<StagedMeshSource>::failure(io_error(
        "unable to resolve managed mesh source file"));
    const auto destination_status = std::filesystem::symlink_status(native_destination, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        return core::Result<StagedMeshSource>::failure(io_error(
            "unable to inspect managed mesh source file"));
    }
    error.clear();
    if (std::filesystem::is_symlink(destination_status)) {
        return core::Result<StagedMeshSource>::failure(validation(
            "managed mesh source destination cannot be a symbolic link"));
    }
    std::string media_type;
    switch (format) {
    case MeshImportFormat::obj: media_type = "model/obj"; break;
    case MeshImportFormat::ply: media_type = "model/ply"; break;
    case MeshImportFormat::stl: media_type = "model/stl"; break;
    }
    const auto stored = store.put(source_span, std::move(media_type));
    if (!stored) return core::Result<StagedMeshSource>::failure(stored.error());
    if (stored.value().digest != pending.digest) {
        return core::Result<StagedMeshSource>::failure(validation(
            "managed mesh source digest changed during persistence"));
    }
    const auto canonical_destination = std::filesystem::canonical(native_destination, error);
    if (error || !is_within_directory(pending.project_root, canonical_destination)) {
        return core::Result<StagedMeshSource>::failure(validation(
            "managed mesh source resolved outside the saved project directory"));
    }
    const auto relative =
        canonical_destination.lexically_relative(pending.project_root).generic_string();
    if (relative.empty() || relative.starts_with("../")) {
        return core::Result<StagedMeshSource>::failure(validation(
            "managed mesh source has no safe project-relative path"));
    }
    return core::Result<StagedMeshSource>::success(StagedMeshSource{
        relative, pending.digest});
}

core::Result<StagedMeshSource> persist_managed_source_blob(
    const std::filesystem::path& project_path,
    std::span<const std::uint8_t> bytes,
    std::string media_type,
    std::size_t maximum_bytes,
    std::string_view source_description) {
    if (bytes.empty() || bytes.size() > maximum_bytes ||
        project_path.empty() || project_path.filename().empty()) {
        return core::Result<StagedMeshSource>::failure(validation(
            std::string(source_description) + " or saved project path is invalid"));
    }
    std::error_code error;
    const auto requested_root = project_path.parent_path().empty()
        ? std::filesystem::current_path(error) : project_path.parent_path();
    if (error) return core::Result<StagedMeshSource>::failure(io_error(
        "unable to resolve the saved project directory"));
    const auto native_root = core::native_io_path(requested_root, error);
    if (error) return core::Result<StagedMeshSource>::failure(io_error(
        "unable to resolve the saved project directory"));
    const auto project_root = std::filesystem::weakly_canonical(native_root, error);
    if (error || project_root.empty()) {
        return core::Result<StagedMeshSource>::failure(io_error(
            "unable to resolve the saved project directory"));
    }

    const auto digest = assets::sha256(bytes);
    const auto store_root = project_root / ".carto-assets" / "source-blobs";
    assets::BlobStore store(store_root, assets::BlobStoreLimits{
        static_cast<std::uint64_t>(maximum_bytes), 256U, 1U});
    const auto destination = store.path_for(digest);
    if (auto checked = validate_managed_directory_chain(
            project_root, destination.parent_path()); !checked) {
        return core::Result<StagedMeshSource>::failure(checked.error());
    }
    const auto native_destination = core::native_io_path(destination, error);
    if (error) return core::Result<StagedMeshSource>::failure(io_error(
        "unable to resolve managed " + std::string(source_description) + " destination"));
    const auto destination_status = std::filesystem::symlink_status(native_destination, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        return core::Result<StagedMeshSource>::failure(io_error(
            "unable to inspect managed " + std::string(source_description) + " destination"));
    }
    error.clear();
    if (std::filesystem::is_symlink(destination_status)) {
        return core::Result<StagedMeshSource>::failure(validation(
            "managed " + std::string(source_description) + " destination cannot be a symbolic link"));
    }
    const auto stored = store.put(bytes, std::move(media_type));
    if (!stored || stored.value().digest != digest) {
        return core::Result<StagedMeshSource>::failure(stored
            ? validation(std::string(source_description) + " digest changed during persistence")
            : stored.error());
    }
    const auto canonical_destination = std::filesystem::canonical(native_destination, error);
    if (error || !is_within_directory(project_root, canonical_destination)) {
        return core::Result<StagedMeshSource>::failure(validation(
            std::string(source_description) + " resolved outside the saved project directory"));
    }
    const auto relative =
        canonical_destination.lexically_relative(project_root).generic_string();
    if (relative.empty() || relative.starts_with("../")) {
        return core::Result<StagedMeshSource>::failure(validation(
            std::string(source_description) + " has no safe project-relative path"));
    }
    return core::Result<StagedMeshSource>::success(StagedMeshSource{relative, digest});
}

core::Result<StagedMeshSource> persist_generated_botanical_source_blob(
    const std::filesystem::path& project_path,
    std::span<const std::uint8_t> bytes) {
    return persist_managed_source_blob(project_path, bytes, "model/gltf+json",
        40U * 1024U * 1024U, "generated botanical artifact");
}

core::Result<std::string> persist_texture_source_blob(
    const std::filesystem::path& project_path,
    std::string_view bytes,
    const assets::TextureSourceAdmission& admission,
    const assets::TextureSourceLimits& limits) {
    if (auto checked = limits.validate(); !checked) {
        return core::Result<std::string>::failure(checked.error());
    }
    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.data());
    const std::span<const std::uint8_t> source(data, bytes.size());
    if (bytes.size() > limits.max_source_bytes ||
        assets::sha256(source) != admission.source.digest) {
        return core::Result<std::string>::failure(stale(
            "material texture bytes changed after source inspection"));
    }
    std::error_code error;
    const auto requested_root = project_path.parent_path().empty()
        ? std::filesystem::current_path(error)
        : project_path.parent_path();
    if (error) return core::Result<std::string>::failure(io_error(
        "unable to resolve the saved project directory"));
    const auto native_root = core::native_io_path(requested_root, error);
    if (error) return core::Result<std::string>::failure(io_error(
        "unable to resolve the saved project directory"));
    const auto project_root = std::filesystem::weakly_canonical(native_root, error);
    if (error || project_root.empty()) return core::Result<std::string>::failure(io_error(
        "unable to resolve the saved project directory"));

    const auto store_root = project_root / ".carto-assets" / "source-blobs";
    assets::BlobStore store(store_root,
        assets::BlobStoreLimits{limits.max_source_bytes, 256U});
    const auto destination = store.path_for(admission.source.digest);
    if (auto checked = validate_managed_directory_chain(
            project_root, destination.parent_path()); !checked) {
        return core::Result<std::string>::failure(checked.error());
    }
    const auto native_destination = core::native_io_path(destination, error);
    if (error) return core::Result<std::string>::failure(io_error(
        "unable to resolve managed material texture source"));
    const auto destination_status = std::filesystem::symlink_status(native_destination, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        return core::Result<std::string>::failure(io_error(
            "unable to inspect managed material texture source"));
    }
    error.clear();
    if (std::filesystem::is_symlink(destination_status)) {
        return core::Result<std::string>::failure(validation(
            "managed material texture destination cannot be a symbolic link"));
    }
    const auto stored = store.put(source, admission.source.media_type);
    if (!stored) return core::Result<std::string>::failure(stored.error());
    if (stored.value().digest != admission.source.digest) {
        return core::Result<std::string>::failure(validation(
            "managed material texture digest changed during persistence"));
    }
    const auto canonical_destination = std::filesystem::canonical(native_destination, error);
    if (error || canonical_destination.lexically_normal() != destination.lexically_normal() ||
        !is_within_directory(project_root, canonical_destination)) {
        return core::Result<std::string>::failure(validation(
            "managed material texture resolved outside its project-local content path"));
    }
    const auto relative =
        canonical_destination.lexically_relative(project_root).generic_string();
    if (relative.empty() || relative.starts_with("../")) {
        return core::Result<std::string>::failure(validation(
            "managed material texture has no safe project-relative locator"));
    }
    return core::Result<std::string>::success(relative);
}

core::Result<void> write_atomic_file(
    const std::filesystem::path& path,
    std::string_view bytes,
    std::string_view description) {
    if (path.empty() || path.filename().empty()) {
        return core::Result<void>::failure(invalid(
            std::string(description) + " path must name a file"));
    }
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code error;
        if (!std::filesystem::is_directory(parent, error) || error) {
            return core::Result<void>::failure(io_error(
                std::string(description) + " parent directory is unavailable"));
        }
    }
    const auto temporary = preference_temporary_path(path);
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream) return core::Result<void>::failure(io_error(
        "unable to create " + std::string(description) + " file"));
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.flush();
    stream.close();
    if (!stream) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return core::Result<void>::failure(io_error(
            "unable to write " + std::string(description) + " file"));
    }
    const auto replaced = atomic_replace(temporary, path);
    if (!replaced) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    }
    return replaced;
}

constexpr std::array<WorkbenchInstrument, kWorkbenchInstrumentCount>
    all_workbench_instruments() noexcept {
    return {
        WorkbenchInstrument::scene,
        WorkbenchInstrument::assets,
        WorkbenchInstrument::layers,
        WorkbenchInstrument::tools,
        WorkbenchInstrument::references,
        WorkbenchInstrument::draft,
        WorkbenchInstrument::inspector,
        WorkbenchInstrument::material,
        WorkbenchInstrument::constraint,
        WorkbenchInstrument::modify,
        WorkbenchInstrument::measure,
        WorkbenchInstrument::transform,
        WorkbenchInstrument::extrude,
    };
}

bool parse_integer(std::string_view text, std::int32_t& value) noexcept {
    if (text.empty()) return false;
    std::int64_t parsed = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        parsed < std::numeric_limits<std::int32_t>::min() ||
        parsed > std::numeric_limits<std::int32_t>::max()) {
        return false;
    }
    value = static_cast<std::int32_t>(parsed);
    return true;
}

bool parse_flow_count(std::string_view text, std::uint32_t& value) noexcept {
    if (text.empty()) return false;
    std::uint32_t parsed = 0U;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        parsed > kMaxWorkbenchFlowUses) {
        return false;
    }
    value = parsed;
    return true;
}

bool parse_flow_counts(
    std::string_view text,
    std::array<std::uint32_t, kWorkbenchFlowMemoryCount>& values) noexcept {
    std::size_t cursor = 0U;
    for (std::size_t index = 0U; index < values.size(); ++index) {
        const std::size_t separator = text.find(',', cursor);
        const std::size_t end = separator == std::string_view::npos ? text.size() : separator;
        if (!parse_flow_count(text.substr(cursor, end - cursor), values[index])) return false;
        if (separator == std::string_view::npos) {
            return index + 1U == values.size();
        }
        cursor = separator + 1U;
    }
    return false;
}

bool parse_flag(std::string_view text, bool& value) noexcept {
    if (text == "0") {
        value = false;
        return true;
    }
    if (text == "1") {
        value = true;
        return true;
    }
    return false;
}

core::Result<WorkbenchInstrumentLayout> parse_workbench_layout(std::string_view text) {
    std::array<std::string_view, 6U> fields{};
    std::size_t field_index = 0U;
    std::size_t cursor = 0U;
    while (field_index < fields.size()) {
        const std::size_t separator = text.find(',', cursor);
        const std::size_t end = separator == std::string_view::npos ? text.size() : separator;
        fields[field_index] = text.substr(cursor, end - cursor);
        if (fields[field_index].empty()) {
            return core::Result<WorkbenchInstrumentLayout>::failure(
                validation("workbench instrument layout contains an empty field"));
        }
        ++field_index;
        if (separator == std::string_view::npos) break;
        cursor = separator + 1U;
    }
    if (field_index != fields.size() || text.find(',', cursor) != std::string_view::npos) {
        return core::Result<WorkbenchInstrumentLayout>::failure(
            validation("workbench instrument layout must contain six fields"));
    }

    WorkbenchInstrumentLayout result;
    if (!parse_flag(fields[0], result.visible) || !parse_flag(fields[1], result.positioned) ||
        !parse_integer(fields[2], result.x) || !parse_integer(fields[3], result.y) ||
        !parse_integer(fields[4], result.width) || !parse_integer(fields[5], result.height)) {
        return core::Result<WorkbenchInstrumentLayout>::failure(
            validation("workbench instrument layout contains an invalid value"));
    }
    return core::Result<WorkbenchInstrumentLayout>::success(result);
}

core::Result<WorkbenchPreferences> parse_workbench_preferences(std::string_view text) {
    if (text.size() > kMaxPreferenceBytes) {
        return core::Result<WorkbenchPreferences>::failure(
            validation("workbench preferences are too large"));
    }
    std::map<std::string, std::string> fields;
    std::size_t cursor = 0U;
    while (cursor < text.size()) {
        const std::size_t end = text.find('\n', cursor);
        const std::size_t line_end = end == std::string_view::npos ? text.size() : end;
        std::string_view line = text.substr(cursor, line_end - cursor);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1U);
        if (line.size() > kMaxPreferenceLineBytes) {
            return core::Result<WorkbenchPreferences>::failure(
                validation("workbench preference line is too long"));
        }
        if (!line.empty()) {
            const std::size_t separator = line.find('=');
            if (separator == std::string_view::npos || separator == 0U ||
                !fields.emplace(std::string(line.substr(0U, separator)),
                                std::string(line.substr(separator + 1U))).second) {
                return core::Result<WorkbenchPreferences>::failure(
                    validation("workbench preference field is malformed"));
            }
        }
        if (end == std::string_view::npos) break;
        cursor = end + 1U;
    }

    const auto header = fields.find("header");
    const bool legacy_format = header != fields.end() &&
        header->second == "CARTOGRAPHER_WORKBENCH_PREFS_V1";
    const bool v2_format = header != fields.end() &&
        header->second == "CARTOGRAPHER_WORKBENCH_PREFS_V2";
    const bool current_format = header != fields.end() &&
        header->second == "CARTOGRAPHER_WORKBENCH_PREFS_V3";
    if (!legacy_format && !v2_format && !current_format) {
        return core::Result<WorkbenchPreferences>::failure(
            validation("workbench preference header is invalid"));
    }
    const std::size_t expected_field_count = current_format
        ? kWorkbenchPreferenceV3FieldCount
        : v2_format ? kWorkbenchPreferenceV2FieldCount
                    : kWorkbenchPreferenceV1FieldCount;
    if (fields.size() != expected_field_count) {
        return core::Result<WorkbenchPreferences>::failure(
            validation("workbench preference field set is invalid"));
    }

    const auto ledger = fields.find("ledger_collapsed");
    if (ledger == fields.end()) {
        return core::Result<WorkbenchPreferences>::failure(
            validation("workbench preference field is missing: ledger_collapsed"));
    }
    WorkbenchPreferences result;
    if (!parse_flag(ledger->second, result.ledger_collapsed)) {
        return core::Result<WorkbenchPreferences>::failure(
            validation("workbench preference ledger flag is invalid"));
    }
    if (v2_format || current_format) {
        const auto last_flow = fields.find("workflow_last_flow");
        const auto flow_counts = fields.find("workflow_flow_counts");
        if (last_flow == fields.end() || flow_counts == fields.end() ||
            !parse_integer(last_flow->second, result.last_flow_index) ||
            !parse_flow_counts(flow_counts->second, result.flow_use_counts)) {
            return core::Result<WorkbenchPreferences>::failure(
                validation("workbench workflow memory is invalid"));
        }
    }
    for (std::size_t index = 0U; index < kWorkbenchInstrumentCount; ++index) {
        const auto instrument = all_workbench_instruments()[index];
        const auto field = fields.find(workbench_instrument_name(instrument));
        if (field == fields.end()) {
            return core::Result<WorkbenchPreferences>::failure(validation(
                "workbench preference field is missing: " +
                std::string(workbench_instrument_name(instrument))));
        }
        const auto parsed = parse_workbench_layout(field->second);
        if (!parsed) return core::Result<WorkbenchPreferences>::failure(parsed.error());
        result.instruments[index] = parsed.value();
    }
    if (current_format) {
        for (std::size_t index = 0U; index < kWorkbenchPaneCount; ++index) {
            const auto pane = static_cast<WorkbenchPane>(index);
            const auto field = fields.find(workbench_pane_name(pane));
            if (field == fields.end()) {
                return core::Result<WorkbenchPreferences>::failure(validation(
                    "workbench preference field is missing: " +
                    std::string(workbench_pane_name(pane))));
            }
            const auto parsed = parse_workbench_layout(field->second);
            if (!parsed) return core::Result<WorkbenchPreferences>::failure(parsed.error());
            result.panes[index] = WorkbenchPaneLayout{
                parsed.value().visible, parsed.value().positioned,
                parsed.value().x, parsed.value().y,
                parsed.value().width, parsed.value().height};
        }
    }
    if (auto valid_result = result.validate(); !valid_result) {
        return core::Result<WorkbenchPreferences>::failure(valid_result.error());
    }
    return core::Result<WorkbenchPreferences>::success(std::move(result));
}

std::string serialize_workbench_preferences(const WorkbenchPreferences& preferences) {
    std::string result = "header=CARTOGRAPHER_WORKBENCH_PREFS_V3\n";
    result += std::string("ledger_collapsed=") + (preferences.ledger_collapsed ? "1\n" : "0\n");
    result += "workflow_last_flow=" + std::to_string(preferences.last_flow_index) + "\n";
    result += "workflow_flow_counts=";
    for (std::size_t index = 0U; index < preferences.flow_use_counts.size(); ++index) {
        if (index != 0U) result.push_back(',');
        result += std::to_string(preferences.flow_use_counts[index]);
    }
    result.push_back('\n');
    for (std::size_t index = 0U; index < kWorkbenchInstrumentCount; ++index) {
        const auto& layout = preferences.instruments[index];
        result += workbench_instrument_name(all_workbench_instruments()[index]);
        result += "=";
        result += layout.visible ? "1," : "0,";
        result += layout.positioned ? "1," : "0,";
        result += std::to_string(layout.x) + "," + std::to_string(layout.y) + "," +
            std::to_string(layout.width) + "," + std::to_string(layout.height) + "\n";
    }
    for (std::size_t index = 0U; index < kWorkbenchPaneCount; ++index) {
        const auto& layout = preferences.panes[index];
        result += workbench_pane_name(static_cast<WorkbenchPane>(index));
        result += "=";
        result += layout.visible ? "1," : "0,";
        result += layout.positioned ? "1," : "0,";
        result += std::to_string(layout.x) + "," + std::to_string(layout.y) + "," +
            std::to_string(layout.width) + "," + std::to_string(layout.height) + "\n";
    }
    return result;
}

} // namespace

core::Result<void> WorkspaceDefinition::validate() const {
    if (!valid(workspace) || id.empty() || id.size() > 32U || label.empty() ||
        label.size() > 64U || !valid(default_bottom_panel) || default_panels.empty()) {
        return core::Result<void>::failure(invalid("workspace definition identity or defaults are invalid"));
    }
    std::set<Panel> panels;
    for (const Panel panel : default_panels) {
        if (!valid(panel) || !panels.insert(panel).second) {
            return core::Result<void>::failure(invalid(
                "workspace definition contains an invalid or duplicate default panel"));
        }
    }
    if (!panels.contains(Panel::viewport)) {
        return core::Result<void>::failure(invalid_state(
            "workspace definition must keep the viewport visible"));
    }
    if (available && !unavailable_reason.empty()) {
        return core::Result<void>::failure(invalid(
            "available workspace definition cannot have an unavailable reason"));
    }
    if (!available && unavailable_reason.empty()) {
        return core::Result<void>::failure(invalid(
            "unavailable workspace definition requires a reason"));
    }
    std::set<ProjectRecordKind> read_set;
    for (const auto kind : reads) {
        if (!valid(kind) || !read_set.insert(kind).second) {
            return core::Result<void>::failure(invalid(
                "workspace definition reads an invalid or duplicate record family"));
        }
    }
    std::set<ProjectRecordKind> write_set;
    for (const auto kind : writes) {
        if (!valid(kind) || !write_set.insert(kind).second) {
            return core::Result<void>::failure(invalid(
                "workspace definition writes an invalid or duplicate record family"));
        }
        if (read_set.contains(kind)) {
            return core::Result<void>::failure(invalid(
                "workspace definition lists a record family as both read and written"));
        }
    }
    return core::Result<void>::success();
}

bool WorkspaceDefinition::may_write(ProjectRecordKind kind) const noexcept {
    return std::find(writes.begin(), writes.end(), kind) != writes.end();
}

std::string WorkspaceDefinition::availability_summary() const {
    return available ? "Available" : "Unavailable: " + unavailable_reason;
}

core::Result<void> UiPreferences::validate() const {
    if (!valid(operator_mode) || !valid(workspace) || !valid(density) ||
        !valid(theme) || !valid(bottom_panel) || visible_panels.empty()) {
        return core::Result<void>::failure(invalid("workspace preferences contain an invalid enum or empty panel set"));
    }
    std::set<Panel> unique;
    for (const Panel panel : visible_panels) {
        if (!valid(panel) || !unique.insert(panel).second) {
            return core::Result<void>::failure(invalid("workspace preferences contain an invalid or duplicate panel"));
        }
    }
    if (!unique.contains(Panel::viewport)) {
        return core::Result<void>::failure(invalid_state("workspace preferences must keep the viewport visible"));
    }
    return core::Result<void>::success();
}

bool record_workbench_instrument_geometry(
    WorkbenchInstrumentLayout& layout,
    double x, double y, double width, double height) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) ||
        !std::isfinite(height)) {
        return false;
    }
    const auto rounded_clamped = [](double value, std::int32_t minimum,
                                    std::int32_t maximum) noexcept {
        return static_cast<std::int32_t>(std::lround(std::clamp(
            value, static_cast<double>(minimum), static_cast<double>(maximum))));
    };
    layout.x = rounded_clamped(x, -65536, 65536);
    layout.y = rounded_clamped(y, -65536, 65536);
    layout.width = rounded_clamped(width, 120, 4096);
    layout.height = rounded_clamped(
        height, static_cast<std::int32_t>(kWorkbenchInstrumentMinimumHeight), 4096);
    layout.positioned = true;
    return true;
}

core::Result<void> WorkbenchPreferences::validate() const {
    if (last_flow_index < -1 ||
        last_flow_index >= static_cast<std::int32_t>(kWorkbenchFlowMemoryCount)) {
        return core::Result<void>::failure(
            invalid("workbench workflow memory contains an invalid last flow"));
    }
    for (const std::uint32_t uses : flow_use_counts) {
        if (uses > kMaxWorkbenchFlowUses) {
            return core::Result<void>::failure(
                invalid("workbench workflow memory exceeds its safe bound"));
        }
    }
    const auto validate_layout = [](const auto& layout, const char* name) {
        if (!layout.positioned) {
            if (layout.x != 0 || layout.y != 0 || layout.width != 0 || layout.height != 0) {
                return core::Result<void>::failure(invalid(
                    std::string("unpositioned workbench ") + name +
                    " cannot have geometry"));
            }
            return core::Result<void>::success();
        }
        if (layout.width < 120 || layout.width > 4096 || layout.height < 80 ||
            layout.height > 4096 || layout.x < -65536 || layout.x > 65536 ||
            layout.y < -65536 || layout.y > 65536) {
            return core::Result<void>::failure(invalid(
                std::string("workbench ") + name + " layout is outside safe bounds"));
        }
        return core::Result<void>::success();
    };
    for (const auto& layout : instruments) {
        if (auto result = validate_layout(layout, "instrument"); !result) return result;
    }
    for (const auto& layout : panes) {
        if (auto result = validate_layout(layout, "pane"); !result) return result;
    }
    return core::Result<void>::success();
}

std::optional<core::Vec2d> nearest_workbench_snap_target(
    core::Vec2d position,
    std::span<const core::Vec2d> candidates,
    double snap_distance) noexcept {
    if (!position.finite() || !std::isfinite(snap_distance) ||
        snap_distance < 0.0 || snap_distance > 1.0e6) {
        return std::nullopt;
    }

    double best_distance_squared = std::numeric_limits<double>::infinity();
    std::optional<core::Vec2d> best_candidate;
    for (const core::Vec2d candidate : candidates) {
        if (!candidate.finite()) continue;
        const double dx = candidate.x - position.x;
        const double dy = candidate.y - position.y;
        // Docking is axis-aligned: a corner remains reachable when both axes
        // are within the magnet radius, even if diagonal distance is larger.
        if (std::abs(dx) > snap_distance || std::abs(dy) > snap_distance) continue;
        const double distance_squared = dx * dx + dy * dy;
        if (!std::isfinite(distance_squared)) {
            continue;
        }
        if (best_candidate.has_value()) {
            const bool closer = distance_squared < best_distance_squared;
            const bool tied = distance_squared == best_distance_squared;
            const bool stable_tie_break = tied &&
                (candidate.x < best_candidate->x ||
                 (candidate.x == best_candidate->x &&
                  candidate.y < best_candidate->y));
            if (!closer && !stable_tie_break) continue;
        }
        best_distance_squared = distance_squared;
        best_candidate = candidate;
    }
    return best_candidate;
}

std::optional<core::Vec2d> nearest_workbench_snap_target(
    core::Vec2d position,
    std::span<const core::Vec2d> candidates,
    double snap_distance,
    core::Vec2d minimum,
    core::Vec2d maximum) noexcept {
    if (!minimum.finite() || !maximum.finite() ||
        maximum.x < minimum.x || maximum.y < minimum.y) {
        return std::nullopt;
    }
    std::optional<core::Vec2d> best_candidate;
    double best_distance_squared = std::numeric_limits<double>::infinity();
    if (!position.finite() || !std::isfinite(snap_distance) ||
        snap_distance < 0.0 || snap_distance > 1.0e6) {
        return std::nullopt;
    }
    for (const core::Vec2d candidate : candidates) {
        if (!candidate.finite() || candidate.x < minimum.x || candidate.x > maximum.x ||
            candidate.y < minimum.y || candidate.y > maximum.y) {
            continue;
        }
        const double dx = candidate.x - position.x;
        const double dy = candidate.y - position.y;
        if (std::abs(dx) > snap_distance || std::abs(dy) > snap_distance) continue;
        const double distance_squared = dx * dx + dy * dy;
        if (!std::isfinite(distance_squared)) {
            continue;
        }
        if (best_candidate.has_value()) {
            const bool closer = distance_squared < best_distance_squared;
            const bool tied = distance_squared == best_distance_squared;
            const bool stable_tie_break = tied &&
                (candidate.x < best_candidate->x ||
                 (candidate.x == best_candidate->x &&
                  candidate.y < best_candidate->y));
            if (!closer && !stable_tie_break) continue;
        }
        best_distance_squared = distance_squared;
        best_candidate = candidate;
    }
    return best_candidate;
}

std::optional<core::Vec2d> workbench_instrument_snap_position(
    core::Vec2d position,
    core::Vec2d instrument_size,
    core::Vec2d work_surface_origin,
    core::Vec2d work_surface_extent,
    std::span<const WorkbenchSnapWindow> other_windows,
    double gap,
    double snap_distance,
    double margin) {
    if (!position.finite() || !instrument_size.finite() ||
        !work_surface_origin.finite() || !work_surface_extent.finite() ||
        instrument_size.x <= 0.0 || instrument_size.y <= 0.0 ||
        work_surface_extent.x < 0.0 || work_surface_extent.y < 0.0 ||
        !std::isfinite(gap) || gap < 0.0 || gap > 1.0e6 ||
        !std::isfinite(snap_distance) || snap_distance < 0.0 ||
        snap_distance > 1.0e6 || !std::isfinite(margin) ||
        margin < 0.0 || margin > 1.0e6 ||
        other_windows.size() > kWorkbenchInstrumentCount) {
        return std::nullopt;
    }

    const core::Vec2d minimum{
        work_surface_origin.x + margin,
        work_surface_origin.y + margin};
    const core::Vec2d maximum{
        std::max(minimum.x, work_surface_origin.x + work_surface_extent.x -
            instrument_size.x - margin),
        std::max(minimum.y, work_surface_origin.y + work_surface_extent.y -
            instrument_size.y - margin)};
    if (!minimum.finite() || !maximum.finite()) return std::nullopt;

    const core::Vec2d clamped = clamp_workbench_instrument_position(
        position, instrument_size, work_surface_origin, work_surface_extent, margin);
    std::vector<core::Vec2d> candidates;
    candidates.reserve(4U + other_windows.size() * 8U);
    candidates.push_back({minimum.x, clamped.y});
    candidates.push_back({maximum.x, clamped.y});
    candidates.push_back({clamped.x, minimum.y});
    candidates.push_back({clamped.x, maximum.y});

    for (const auto& other : other_windows) {
        if (!other.position.finite() || !other.size.finite() ||
            other.size.x <= 0.0 || other.size.y <= 0.0) {
            continue;
        }
        // Dock beside another instrument without forcing it to share the
        // other instrument's top edge. The free axis remains under the user's
        // pointer, which makes side docking reachable from any vertical offset.
        candidates.push_back({other.position.x + other.size.x + gap, clamped.y});
        candidates.push_back({other.position.x - instrument_size.x - gap, clamped.y});
        candidates.push_back({clamped.x, other.position.y + other.size.y + gap});
        candidates.push_back({clamped.x, other.position.y - instrument_size.y - gap});
        candidates.push_back({other.position.x, clamped.y});
        candidates.push_back({other.position.x + other.size.x - instrument_size.x, clamped.y});
        candidates.push_back({clamped.x, other.position.y});
        candidates.push_back({clamped.x, other.position.y + other.size.y - instrument_size.y});
    }

    return nearest_workbench_snap_target(
        clamped, candidates, snap_distance, minimum, maximum);
}

core::Vec2d fit_workbench_instrument_size(
    core::Vec2d requested_size,
    core::Vec2d work_surface_extent,
    double maximum_surface_fraction) noexcept {
    constexpr double minimum_width = 120.0;
    constexpr double minimum_height = kWorkbenchInstrumentMinimumHeight;
    if (!requested_size.finite() || !work_surface_extent.finite() ||
        !std::isfinite(maximum_surface_fraction) ||
        maximum_surface_fraction <= 0.0 || maximum_surface_fraction > 1.0) {
        return {minimum_width, minimum_height};
    }
    const double maximum_width = std::max(
        minimum_width, work_surface_extent.x * maximum_surface_fraction);
    const double maximum_height = std::max(
        minimum_height, work_surface_extent.y * maximum_surface_fraction);
    return {
        std::clamp(requested_size.x, minimum_width, maximum_width),
        std::clamp(requested_size.y, minimum_height, maximum_height)};
}

core::Vec2d clamp_workbench_instrument_position(
    core::Vec2d position,
    core::Vec2d instrument_size,
    core::Vec2d work_surface_origin,
    core::Vec2d work_surface_extent,
    double margin) noexcept {
    if (!position.finite() || !instrument_size.finite() ||
        !work_surface_origin.finite() || !work_surface_extent.finite() ||
        instrument_size.x < 0.0 || instrument_size.y < 0.0 ||
        work_surface_extent.x < 0.0 || work_surface_extent.y < 0.0 ||
        !std::isfinite(margin) || margin < 0.0 || margin > 1.0e6) {
        return work_surface_origin.finite() ? work_surface_origin : core::Vec2d{};
    }
    const core::Vec2d minimum{
        work_surface_origin.x + margin,
        work_surface_origin.y + margin};
    const core::Vec2d maximum{
        std::max(minimum.x, work_surface_origin.x + work_surface_extent.x -
            instrument_size.x - margin),
        std::max(minimum.y, work_surface_origin.y + work_surface_extent.y -
            instrument_size.y - margin)};
    if (!minimum.finite() || !maximum.finite()) return work_surface_origin;
    return {
        std::clamp(position.x, minimum.x, maximum.x),
        std::clamp(position.y, minimum.y, maximum.y)};
}

core::Vec2d workbench_placement_window_position(
    core::Vec2d pointer,
    core::Vec2d instrument_size,
    core::Vec2d pointer_grab_offset,
    core::Vec2d work_surface_origin,
    core::Vec2d work_surface_extent,
    double margin) noexcept {
    if (!pointer.finite() || !pointer_grab_offset.finite()) {
        return clamp_workbench_instrument_position(
            work_surface_origin, instrument_size, work_surface_origin,
            work_surface_extent, margin);
    }
    return clamp_workbench_instrument_position(
        {pointer.x - pointer_grab_offset.x,
         pointer.y - pointer_grab_offset.y},
        instrument_size, work_surface_origin, work_surface_extent, margin);
}

double workbench_instrument_drag_grip_width(double available_content_width) noexcept {
    constexpr double minimum_width = 1.0;
    return std::isfinite(available_content_width)
        ? std::max(minimum_width, available_content_width)
        : minimum_width;
}

bool workbench_instrument_drag_controls_stacked(
    double available_content_width) noexcept {
    return !std::isfinite(available_content_width) ||
        available_content_width < kWorkbenchInstrumentDragControlsStackBreakpoint;
}

const char* workbench_instrument_drag_grip_label(double grip_width) noexcept {
    return std::isfinite(grip_width) && grip_width >= 156.0
        ? "DRAG TO MOVE · SNAP"
        : "DRAG";
}

bool workbench_drag_grip_contains(
    core::Vec2d pointer,
    core::Vec2d minimum,
    core::Vec2d maximum) noexcept {
    return pointer.finite() && minimum.finite() && maximum.finite() &&
        maximum.x >= minimum.x && maximum.y >= minimum.y &&
        pointer.x >= minimum.x && pointer.x <= maximum.x &&
        pointer.y >= minimum.y && pointer.y <= maximum.y;
}

bool workbench_instrument_drag_region_contains(
    core::Vec2d pointer,
    core::Vec2d grip_minimum,
    core::Vec2d grip_maximum,
    core::Vec2d titlebar_minimum,
    core::Vec2d titlebar_maximum,
    bool titlebar_valid) noexcept {
    return workbench_drag_grip_contains(pointer, grip_minimum, grip_maximum) ||
        (titlebar_valid && workbench_drag_grip_contains(
            pointer, titlebar_minimum, titlebar_maximum));
}

std::optional<WorkbenchInstrument> topmost_workbench_drag_target(
    core::Vec2d pointer,
    std::span<const WorkbenchInstrumentDragTarget> targets) noexcept {
    if (!pointer.finite()) return std::nullopt;
    const WorkbenchInstrumentDragTarget* topmost_window = nullptr;
    for (const auto& target : targets) {
        if (!target.visible || !target.window_valid ||
            !workbench_drag_grip_contains(
                pointer, target.window_minimum, target.window_maximum)) {
            continue;
        }
        if (topmost_window == nullptr ||
            target.display_order > topmost_window->display_order) {
            topmost_window = &target;
        }
    }
    if (topmost_window != nullptr) {
        return workbench_instrument_drag_region_contains(
                pointer, topmost_window->grip_minimum,
                topmost_window->grip_maximum,
                topmost_window->titlebar_minimum,
                topmost_window->titlebar_maximum,
                topmost_window->titlebar_valid)
            ? std::optional<WorkbenchInstrument>{topmost_window->instrument}
            : std::nullopt;
    }
    const WorkbenchInstrumentDragTarget* topmost = nullptr;
    for (const auto& target : targets) {
        if (!target.visible ||
            !workbench_instrument_drag_region_contains(
                pointer, target.grip_minimum, target.grip_maximum,
                target.titlebar_minimum, target.titlebar_maximum,
                target.titlebar_valid)) {
            continue;
        }
        if (topmost == nullptr || target.display_order > topmost->display_order) {
            topmost = &target;
        }
    }
    return topmost == nullptr
        ? std::nullopt
        : std::optional<WorkbenchInstrument>{topmost->instrument};
}

std::optional<WorkbenchInstrument> topmost_workbench_drag_grip_target(
    core::Vec2d pointer,
    std::span<const WorkbenchInstrumentDragTarget> targets) noexcept {
    if (!pointer.finite()) return std::nullopt;
    const WorkbenchInstrumentDragTarget* topmost_window = nullptr;
    for (const auto& target : targets) {
        if (!target.visible || !target.window_valid ||
            !workbench_drag_grip_contains(
                pointer, target.window_minimum, target.window_maximum)) {
            continue;
        }
        if (topmost_window == nullptr ||
            target.display_order > topmost_window->display_order) {
            topmost_window = &target;
        }
    }
    if (topmost_window != nullptr) {
        return workbench_drag_grip_contains(
                pointer, topmost_window->grip_minimum,
                topmost_window->grip_maximum)
            ? std::optional<WorkbenchInstrument>{topmost_window->instrument}
            : std::nullopt;
    }
    const WorkbenchInstrumentDragTarget* topmost = nullptr;
    for (const auto& target : targets) {
        if (!target.visible ||
            !workbench_drag_grip_contains(
                pointer, target.grip_minimum, target.grip_maximum)) {
            continue;
        }
        if (topmost == nullptr || target.display_order > topmost->display_order) {
            topmost = &target;
        }
    }
    return topmost == nullptr
        ? std::nullopt
        : std::optional<WorkbenchInstrument>{topmost->instrument};
}

bool workbench_instrument_window_contains(
    core::Vec2d pointer,
    core::Vec2d window_minimum,
    core::Vec2d window_maximum,
    bool visible) noexcept {
    return visible && workbench_drag_grip_contains(
        pointer, window_minimum, window_maximum);
}

bool workbench_instrument_should_settle(
    bool pending_snap,
    bool titlebar_drag_moved,
    bool explicit_grip_drag_moved,
    bool mouse_released) noexcept {
    if (!pending_snap && !mouse_released) return false;
    return pending_snap || (mouse_released &&
        (titlebar_drag_moved || explicit_grip_drag_moved));
}

NativePointerEvent native_pointer_event_to_screen_space(
    NativePointerEvent client_event,
    std::int32_t screen_offset_x,
    std::int32_t screen_offset_y) noexcept {
    const auto translate = [](std::int32_t value, std::int32_t offset) {
        const std::int64_t translated = static_cast<std::int64_t>(value) + offset;
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            translated,
            std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    client_event.x = translate(client_event.x, screen_offset_x);
    client_event.y = translate(client_event.y, screen_offset_y);
    return client_event;
}

bool native_pointer_requests_pan(
    NativePointerButton button,
    bool pan_tool_active,
    bool space_down,
    bool alt_down) noexcept {
    if (button == NativePointerButton::middle ||
        button == NativePointerButton::secondary) {
        return true;
    }
    return button == NativePointerButton::primary &&
        (pan_tool_active || space_down || alt_down);
}

bool work_surface_pointer_requests_pan(
    NativePointerButton button,
    bool pan_tool_active,
    bool space_down,
    bool alt_down,
    bool empty_surface) noexcept {
    return native_pointer_requests_pan(button, pan_tool_active, space_down, alt_down) ||
        (button == NativePointerButton::primary && empty_surface);
}

bool work_surface_camera_pan_allowed(
    bool viewport_valid,
    bool camera_input_allowed,
    bool pointer_inside_viewport) noexcept {
    return viewport_valid && camera_input_allowed && pointer_inside_viewport;
}

bool work_surface_camera_hotkey_allowed(
    bool viewport_focused,
    bool camera_input_allowed,
    bool text_input_active,
    bool keyboard_captured,
    bool key_pressed) noexcept {
    return viewport_focused && camera_input_allowed && !text_input_active &&
        !keyboard_captured && key_pressed;
}

core::Vec2d work_surface_camera_keyboard_pan_delta(
    bool left_pressed,
    bool right_pressed,
    bool up_pressed,
    bool down_pressed,
    core::Vec2d viewport_extent) noexcept {
    if (!viewport_extent.finite() || viewport_extent.x <= 0.0 ||
        viewport_extent.y <= 0.0 || viewport_extent.x > 1.0e7 ||
        viewport_extent.y > 1.0e7) {
        return {};
    }
    const double horizontal = static_cast<double>(right_pressed) -
        static_cast<double>(left_pressed);
    const double vertical = static_cast<double>(down_pressed) -
        static_cast<double>(up_pressed);
    if (horizontal == 0.0 && vertical == 0.0) return {};
    constexpr double kPageFraction = 0.16;
    const double diagonal_scale = horizontal != 0.0 && vertical != 0.0
        ? 1.0 / std::sqrt(2.0) : 1.0;
    return {horizontal * viewport_extent.x * kPageFraction * diagonal_scale,
            vertical * viewport_extent.y * kPageFraction * diagonal_scale};
}

bool work_surface_pointer_is_unclaimed(
    bool hit_cache_matches_revision,
    bool pointer_hits_scene) noexcept {
    // A stale hit cache cannot safely claim the pointer for scene selection.
    // Keep background navigation available until current-frame hit evidence exists.
    return !hit_cache_matches_revision || !pointer_hits_scene;
}

core::Vec2d workbench_release_position(
    bool has_native_release,
    core::Vec2d native_release_position,
    core::Vec2d fallback_position) noexcept {
    if (has_native_release && native_release_position.finite()) {
        return native_release_position;
    }
    return fallback_position.finite() ? fallback_position : core::Vec2d{};
}

bool workbench_drag_threshold_crossed(
    core::Vec2d press_position,
    core::Vec2d current_position,
    double threshold) noexcept {
    if (!press_position.finite() || !current_position.finite() ||
        !std::isfinite(threshold) || threshold < 0.0 || threshold > 1.0e6) {
        return false;
    }
    return std::hypot(current_position.x - press_position.x,
                      current_position.y - press_position.y) >= threshold;
}

core::Vec2d workbench_dragged_position(
    core::Vec2d initial_window_position,
    core::Vec2d initial_pointer_position,
    core::Vec2d current_pointer_position) noexcept {
    if (!initial_window_position.finite() || !initial_pointer_position.finite() ||
        !current_pointer_position.finite()) {
        return initial_window_position;
    }
    const core::Vec2d result{
        initial_window_position.x + current_pointer_position.x - initial_pointer_position.x,
        initial_window_position.y + current_pointer_position.y - initial_pointer_position.y};
    return result.finite() ? result : initial_window_position;
}

core::Result<void> SurfaceFidelityView::validate() const {
    if (status_text.size() > 4096U ||
        (object.has_value() && !*object) ||
        ((status == SurfaceFidelityStatus::ready ||
          status == SurfaceFidelityStatus::rejected) &&
            (!object.has_value() || source_triangles == 0U || target_triangles == 0U ||
             source_triangles > kMaxSurfacePreviewTriangles ||
             target_triangles > kMaxSurfacePreviewTriangles ||
             target_triangles > source_triangles || compiled == nullptr))) {
        return core::Result<void>::failure(invalid("surface fidelity view is invalid"));
    }
    if (status == SurfaceFidelityStatus::ready ||
        status == SurfaceFidelityStatus::rejected) {
        if (auto result = error.validate(); !result) return result;
    }
    if (admitted && status != SurfaceFidelityStatus::ready) {
        return core::Result<void>::failure(
            invalid("admitted surface fidelity view is not ready"));
    }
    return core::Result<void>::success();
}

UiColorTokens color_tokens(Theme theme) noexcept {
    if (theme == Theme::light) {
        return {
            // Cartographer light: ice canvas, white instruments, slate
            // structure, and the registered blue/bronze identity accents.
            {0.941F, 0.953F, 0.965F, 1.0F}, {0.965F, 0.973F, 0.980F, 1.0F},
            {0.980F, 0.984F, 0.988F, 1.0F}, {1.0F, 1.0F, 1.0F, 1.0F},
            {0.890F, 0.914F, 0.941F, 1.0F}, {0.184F, 0.510F, 0.965F, 0.16F},
            {0.031F, 0.059F, 0.078F, 1.0F}, {0.322F, 0.376F, 0.435F, 1.0F},
            {0.486F, 0.537F, 0.600F, 1.0F}, {0.796F, 0.831F, 0.867F, 1.0F},
            {0.184F, 0.510F, 0.965F, 1.0F}, {0.184F, 0.510F, 0.965F, 1.0F},
            {0.831F, 0.651F, 0.471F, 1.0F}, {0.133F, 0.773F, 0.369F, 1.0F},
            {0.961F, 0.620F, 0.043F, 1.0F}, {0.937F, 0.267F, 0.267F, 1.0F},
            {0.008F, 0.518F, 0.780F, 1.0F}, {0.486F, 0.227F, 0.929F, 0.20F},
            {0.831F, 0.651F, 0.471F, 0.75F}, {0.831F, 0.651F, 0.471F, 1.0F},
        };
    }
    if (theme == Theme::high_contrast) {
        return {
            {0.0F, 0.0F, 0.0F, 1.0F}, {0.04F, 0.04F, 0.04F, 1.0F},
            {0.06F, 0.06F, 0.06F, 1.0F}, {0.10F, 0.10F, 0.10F, 1.0F},
            {0.16F, 0.16F, 0.16F, 1.0F}, {0.28F, 0.28F, 0.28F, 1.0F},
            {1.0F, 1.0F, 1.0F, 1.0F}, {0.88F, 0.88F, 0.88F, 1.0F},
            {0.68F, 0.68F, 0.68F, 1.0F}, {0.60F, 0.60F, 0.60F, 1.0F},
            {0.95F, 0.95F, 0.20F, 1.0F}, {0.15F, 0.85F, 1.0F, 1.0F},
            {0.50F, 1.0F, 1.0F, 1.0F}, {0.20F, 1.0F, 0.30F, 1.0F},
            {1.0F, 0.80F, 0.10F, 1.0F}, {1.0F, 0.20F, 0.20F, 1.0F},
            {0.30F, 0.80F, 1.0F, 1.0F}, {0.80F, 0.30F, 1.0F, 0.65F},
            {1.0F, 0.70F, 0.10F, 0.90F}, {1.0F, 0.90F, 0.10F, 1.0F},
        };
    }
    return {
        // Approved viewport-first studio reference: near-black blue surfaces,
        // ice text, cyan interaction, and the retained bronze brand detail.
        {0.031F, 0.059F, 0.078F, 1.0F}, {0.043F, 0.070F, 0.094F, 1.0F},
        {0.047F, 0.078F, 0.102F, 1.0F}, {0.067F, 0.106F, 0.137F, 1.0F},
        {0.086F, 0.145F, 0.184F, 1.0F}, {0.145F, 0.741F, 0.914F, 0.18F},
        {0.898F, 0.929F, 0.949F, 1.0F}, {0.659F, 0.722F, 0.773F, 1.0F},
        {0.459F, 0.529F, 0.588F, 1.0F}, {0.141F, 0.220F, 0.271F, 1.0F},
        {0.145F, 0.741F, 0.914F, 1.0F}, {0.145F, 0.741F, 0.914F, 1.0F},
        {0.831F, 0.651F, 0.471F, 1.0F}, {0.133F, 0.773F, 0.369F, 1.0F},
        {0.961F, 0.620F, 0.043F, 1.0F}, {0.937F, 0.267F, 0.267F, 1.0F},
        {0.008F, 0.518F, 0.780F, 1.0F}, {0.545F, 0.361F, 0.965F, 0.20F},
        {0.831F, 0.651F, 0.471F, 0.75F}, {0.831F, 0.651F, 0.471F, 1.0F},
    };
}

const char* theme_name(Theme theme) noexcept {
    switch (theme) {
    case Theme::dark: return "dark";
    case Theme::light: return "light";
    case Theme::high_contrast: return "high-contrast";
    }
    return "unknown";
}

const char* density_name(Density density) noexcept {
    switch (density) {
    case Density::compact: return "compact";
    case Density::standard: return "standard";
    case Density::touch: return "touch";
    }
    return "unknown";
}

const char* operator_mode_name(OperatorMode mode) noexcept {
    switch (mode) {
    case OperatorMode::person_first: return "person-first";
    case OperatorMode::ai_first: return "ai-first";
    }
    return "unknown";
}

const char* workspace_name(Workspace workspace) noexcept {
    switch (workspace) {
    case Workspace::model: return "model";
    case Workspace::sculpt: return "sculpt";
    case Workspace::uv: return "uv";
    case Workspace::engineering: return "engineering";
    case Workspace::condition: return "condition";
    case Workspace::cad: return "cad";
    case Workspace::build: return "build";
    case Workspace::material: return "material";
    case Workspace::animate: return "animate";
    case Workspace::review: return "review";
    case Workspace::ai: return "ai";
    case Workspace::production: return "production";
    }
    return "unknown";
}

bool workspace_supports_scene_object_translation(Workspace workspace) noexcept {
    return workspace == Workspace::model || workspace == Workspace::condition;
}

const std::vector<WorkspaceDefinition>& workspace_registry() noexcept {
    static const std::vector<WorkspaceDefinition> definitions = make_workspace_registry();
    return definitions;
}

core::Result<WorkspaceDefinition> workspace_definition(Workspace workspace) {
    // A registry that declares two writers for one record family serves no
    // workspace at all.
    static const auto registry_valid = validate_workspace_registry(workspace_registry());
    if (!registry_valid) return core::Result<WorkspaceDefinition>::failure(registry_valid.error());
    const auto found = std::find_if(
        workspace_registry().begin(), workspace_registry().end(),
        [workspace](const WorkspaceDefinition& definition) {
            return definition.workspace == workspace;
        });
    if (found == workspace_registry().end()) {
        return core::Result<WorkspaceDefinition>::failure(invalid("workspace is invalid"));
    }
    if (auto result = found->validate(); !result) {
        return core::Result<WorkspaceDefinition>::failure(result.error());
    }
    return core::Result<WorkspaceDefinition>::success(*found);
}

core::Result<void> validate_workspace_registry(const std::vector<WorkspaceDefinition>& registry) {
    std::set<Workspace> workspaces;
    std::set<std::string> ids;
    std::map<ProjectRecordKind, Workspace> writers;
    for (const auto& definition : registry) {
        if (auto result = definition.validate(); !result) {
            return core::Result<void>::failure(result.error().with_context(definition.id));
        }
        if (!workspaces.insert(definition.workspace).second || !ids.insert(definition.id).second) {
            return core::Result<void>::failure(invalid(
                "workspace registry contains a duplicate workspace or id: " + definition.id));
        }
        for (const auto kind : definition.writes) {
            const auto [existing, inserted] = writers.emplace(kind, definition.workspace);
            if (!inserted) {
                return core::Result<void>::failure(invalid_state(
                    std::string("record family ") + project_record_kind_name(kind) +
                    " has two writing workspaces: " + workspace_name(existing->second) +
                    " and " + workspace_name(definition.workspace)));
            }
        }
    }
    return core::Result<void>::success();
}

std::optional<Workspace> workspace_record_writer(ProjectRecordKind kind) {
    for (const auto& definition : workspace_registry()) {
        if (definition.may_write(kind)) return definition.workspace;
    }
    return std::nullopt;
}

Workspace workspace_for_character_mode(workspace::CharacterMode mode) noexcept {
    switch (mode) {
    case workspace::CharacterMode::rig:
    case workspace::CharacterMode::skin:
    case workspace::CharacterMode::animate:
    case workspace::CharacterMode::face:
    case workspace::CharacterMode::sim:
        return Workspace::animate;
    case workspace::CharacterMode::review:
        return Workspace::review;
    }
    return Workspace::animate;
}

const char* project_record_kind_name(ProjectRecordKind kind) noexcept {
    switch (kind) {
    case ProjectRecordKind::scene_hierarchy: return "scene_hierarchy";
    case ProjectRecordKind::mesh_topology: return "mesh_topology";
    case ProjectRecordKind::surface_attributes: return "surface_attributes";
    case ProjectRecordKind::sculpt_layers: return "sculpt_layers";
    case ProjectRecordKind::materials: return "materials";
    case ProjectRecordKind::presentation: return "presentation";
    case ProjectRecordKind::curves_and_sweeps: return "curves_and_sweeps";
    case ProjectRecordKind::roads: return "roads";
    case ProjectRecordKind::connection_graph: return "connection_graph";
    case ProjectRecordKind::world_model: return "world_model";
    case ProjectRecordKind::scientific_model: return "scientific_model";
    case ProjectRecordKind::garments: return "garments";
    case ProjectRecordKind::rigs_and_motion: return "rigs_and_motion";
    case ProjectRecordKind::aging_layers: return "aging_layers";
    case ProjectRecordKind::source_assets: return "source_assets";
    case ProjectRecordKind::character_review_gates: return "character_review_gates";
    }
    return "unknown";
}

const char* panel_name(Panel panel) noexcept {
    switch (panel) {
    case Panel::scene: return "scene";
    case Panel::viewport: return "viewport";
    case Panel::inspector: return "inspector";
    case Panel::operations: return "operations";
    case Panel::graph: return "graph";
    case Panel::assets: return "assets";
    case Panel::timeline: return "timeline";
    case Panel::problems: return "problems";
    case Panel::console: return "console";
    }
    return "unknown";
}

const char* bottom_panel_name(BottomPanel panel) noexcept {
    switch (panel) {
    case BottomPanel::operations: return "operations";
    case BottomPanel::graph: return "graph";
    case BottomPanel::assets: return "assets";
    case BottomPanel::timeline: return "timeline";
    case BottomPanel::problems: return "problems";
    case BottomPanel::console: return "console";
    }
    return "unknown";
}

const char* mesh_import_format_name(MeshImportFormat format) noexcept {
    switch (format) {
    case MeshImportFormat::obj: return "OBJ";
    case MeshImportFormat::ply: return "PLY";
    case MeshImportFormat::stl: return "STL";
    }
    return "unknown";
}

const char* market_status_name(MarketStatus status) noexcept {
    switch (status) {
    case MarketStatus::unconfigured: return "unconfigured";
    case MarketStatus::empty: return "empty";
    case MarketStatus::ready: return "ready";
    case MarketStatus::error: return "error";
    }
    return "unknown";
}

const char* workbench_instrument_name(WorkbenchInstrument instrument) noexcept {
    switch (instrument) {
    case WorkbenchInstrument::scene: return "scene";
    case WorkbenchInstrument::assets: return "assets";
    case WorkbenchInstrument::layers: return "layers";
    case WorkbenchInstrument::tools: return "tools";
    case WorkbenchInstrument::references: return "references";
    case WorkbenchInstrument::draft: return "draft";
    case WorkbenchInstrument::inspector: return "inspector";
    case WorkbenchInstrument::material: return "material";
    case WorkbenchInstrument::constraint: return "constraint";
    case WorkbenchInstrument::modify: return "modify";
    case WorkbenchInstrument::measure: return "measure";
    case WorkbenchInstrument::transform: return "transform";
    case WorkbenchInstrument::extrude: return "extrude";
    }
    return "unknown";
}

const char* workbench_pane_name(WorkbenchPane pane) noexcept {
    switch (pane) {
    case WorkbenchPane::navigation: return "pane_navigation";
    case WorkbenchPane::workspace_selector: return "pane_workspace_selector";
    case WorkbenchPane::agent_task_strip: return "pane_agent_task_strip";
    case WorkbenchPane::toolbar: return "pane_toolbar";
    case WorkbenchPane::tool_rack: return "pane_tool_rack";
    case WorkbenchPane::work_surface: return "pane_work_surface";
    case WorkbenchPane::operation_ledger: return "pane_operation_ledger";
    case WorkbenchPane::instrument_bay: return "pane_instrument_bay";
    case WorkbenchPane::ai_context: return "pane_ai_context";
    }
    return "pane_unknown";
}

const char* surface_fidelity_status_name(SurfaceFidelityStatus status) noexcept {
    switch (status) {
    case SurfaceFidelityStatus::idle: return "idle";
    case SurfaceFidelityStatus::ready: return "ready";
    case SurfaceFidelityStatus::stale: return "stale";
    case SurfaceFidelityStatus::unavailable: return "unavailable";
    case SurfaceFidelityStatus::rejected: return "rejected";
    }
    return "unknown";
}

const char* surface_fidelity_mode_name(surface::RepresentationMode mode) noexcept {
    switch (mode) {
    case surface::RepresentationMode::geometry_only: return "geometry-only";
    case surface::RepresentationMode::fidelity_closure: return "fidelity closure";
    }
    return "unknown";
}

core::Result<EngineeringPathProjection> project_engineering_path_xz(
    const application::EngineeringAuthoringView::Path& path,
    const application::EngineeringAuthoringView::Workcell* workcell) {
    EngineeringPathProjection projection;
    projection.source_sample_count = path.samples.size();
    if (path.samples.empty()) {
        return core::Result<EngineeringPathProjection>::success(std::move(projection));
    }

    projection.minimum_x = std::numeric_limits<double>::infinity();
    projection.maximum_x = -std::numeric_limits<double>::infinity();
    projection.minimum_z = std::numeric_limits<double>::infinity();
    projection.maximum_z = -std::numeric_limits<double>::infinity();
    const auto include_position = [&projection](core::Vec3d position) {
        if (!position.finite()) return false;
        projection.minimum_x = std::min(projection.minimum_x, position.x);
        projection.maximum_x = std::max(projection.maximum_x, position.x);
        projection.minimum_z = std::min(projection.minimum_z, position.z);
        projection.maximum_z = std::max(projection.maximum_z, position.z);
        return true;
    };
    for (const auto& sample : path.samples) {
        const auto& position = sample.tool_pose.translation;
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z) || sample.status.empty()) {
            return core::Result<EngineeringPathProjection>::failure(validation(
                "engineering path projection contains an invalid sample"));
        }
        static_cast<void>(include_position(position));
    }
    if (workcell != nullptr) {
        for (const auto& entity : workcell->entities) {
            if (!entity.enabled) continue;
            if (entity.id == 0U || !entity.transform.finite() ||
                !include_position(entity.transform.translation)) {
                return core::Result<EngineeringPathProjection>::failure(validation(
                    "engineering workcell marker is invalid"));
            }
            projection.workcell_markers.push_back(EngineeringPathProjectionMarker{
                entity.id, entity.kind, entity.name, entity.transform.translation,
                entity.reference_frame});
        }
        for (const auto& region : workcell->keep_outs) {
            if (!region.enabled) continue;
            if (region.id == 0U || !region.transform.finite() ||
                !region.dimensions.finite() || region.dimensions.x <= 0.0 ||
                region.dimensions.y <= 0.0 || region.dimensions.z <= 0.0) {
                return core::Result<EngineeringPathProjection>::failure(validation(
                    "engineering workcell keep-out projection is invalid"));
            }
            EngineeringPathProjectionKeepOut projected_region;
            projected_region.id = region.id;
            projected_region.kind = region.kind;
            projected_region.purpose = region.purpose;
            projected_region.minimum_x = std::numeric_limits<double>::infinity();
            projected_region.maximum_x = -std::numeric_limits<double>::infinity();
            projected_region.minimum_z = std::numeric_limits<double>::infinity();
            projected_region.maximum_z = -std::numeric_limits<double>::infinity();
            for (std::uint32_t corner = 0U; corner < 8U; ++corner) {
                const core::Vec3d local{
                    (corner & 1U) == 0U ? -region.dimensions.x * 0.5
                                        : region.dimensions.x * 0.5,
                    (corner & 2U) == 0U ? -region.dimensions.y * 0.5
                                        : region.dimensions.y * 0.5,
                    (corner & 4U) == 0U ? -region.dimensions.z * 0.5
                                        : region.dimensions.z * 0.5};
                const auto world = region.transform.translation +
                    region.transform.rotation.rotate(
                        core::componentwise_multiply(region.transform.scale, local));
                if (!world.finite()) {
                    return core::Result<EngineeringPathProjection>::failure(validation(
                        "engineering workcell keep-out exceeds the projection range"));
                }
                projected_region.minimum_x = std::min(projected_region.minimum_x, world.x);
                projected_region.maximum_x = std::max(projected_region.maximum_x, world.x);
                projected_region.minimum_z = std::min(projected_region.minimum_z, world.z);
                projected_region.maximum_z = std::max(projected_region.maximum_z, world.z);
            }
            if (!include_position({projected_region.minimum_x, 0.0,
                    projected_region.minimum_z}) ||
                !include_position({projected_region.maximum_x, 0.0,
                    projected_region.maximum_z})) {
                return core::Result<EngineeringPathProjection>::failure(validation(
                    "engineering workcell keep-out exceeds the projection range"));
            }
            projection.keep_outs.push_back(std::move(projected_region));
        }
    }
    if (!std::isfinite(projection.maximum_x - projection.minimum_x) ||
        !std::isfinite(projection.maximum_z - projection.minimum_z)) {
        return core::Result<EngineeringPathProjection>::failure(validation(
            "engineering path coordinates exceed the projection range"));
    }

    const auto projected_count = std::min(
        path.samples.size(), kMaxEngineeringPathProjectionPoints);
    projection.points.reserve(projected_count);
    for (std::size_t index = 0U; index < projected_count; ++index) {
        const auto source_index = projected_count == path.samples.size()
            ? index
            : (index * (path.samples.size() - 1U)) / (projected_count - 1U);
        const auto& sample = path.samples[source_index];
        projection.points.push_back(EngineeringPathProjectionPoint{
            sample.sequence,
            sample.tool_pose.translation,
            sample.target_id,
            sample.status});
    }
    projection.omitted_sample_count = path.samples.size() - projected_count;
    return core::Result<EngineeringPathProjection>::success(std::move(projection));
}

std::optional<Shortcut> shortcut_for_native_key(const NativeKeyEvent& event) noexcept {
    if (!event.pressed) return std::nullopt;

    const bool control = (event.modifiers & kNativeModifierControl) != 0U;
    const bool shift = (event.modifiers & kNativeModifierShift) != 0U;
    const bool alt = (event.modifiers & kNativeModifierAlt) != 0U;
    const std::uint8_t known_modifiers =
        kNativeModifierControl | kNativeModifierShift | kNativeModifierAlt;
    if ((event.modifiers & static_cast<std::uint8_t>(~known_modifiers)) != 0U) {
        return std::nullopt;
    }

    if (control && !shift && !alt) {
        switch (event.key) {
        case NativeKey::s: return Shortcut::save;
        case NativeKey::z: return Shortcut::undo;
        case NativeKey::y: return Shortcut::redo;
        case NativeKey::r: return Shortcut::repeat_last_tool;
        case NativeKey::k: return Shortcut::toggle_command_palette;
        default: break;
        }
    }

    if (!control && !shift && !alt) {
        switch (event.key) {
        case NativeKey::digit_1: return Shortcut::object_mode;
        case NativeKey::digit_2: return Shortcut::vertex_mode;
        case NativeKey::digit_3: return Shortcut::edge_mode;
        case NativeKey::digit_4: return Shortcut::face_mode;
        case NativeKey::escape: return Shortcut::close_overlay;
        default: break;
        }
    }
    return std::nullopt;
}

ProjectedEdgePickResult resolve_projected_edge_pick(
    std::span<const ProjectedEdgePickCandidate> candidates,
    core::Vec2d screen_position,
    double hit_radius_pixels,
    double ambiguity_margin_pixels) {
    const auto finite_point = [](core::Vec2d point) {
        return std::isfinite(point.x) && std::isfinite(point.y);
    };
    const double radius_squared = hit_radius_pixels * hit_radius_pixels;
    if (!finite_point(screen_position) || !std::isfinite(hit_radius_pixels) ||
        hit_radius_pixels <= 0.0 || !std::isfinite(radius_squared) ||
        !std::isfinite(ambiguity_margin_pixels) || ambiguity_margin_pixels < 0.0) {
        return {ProjectedEdgePickStatus::invalid_input, {}, {}, 0.0};
    }

    using EdgeKey = std::pair<std::uint64_t, std::uint64_t>;
    std::map<EdgeKey, std::pair<const ProjectedEdgePickCandidate*, double>> unique_edges;
    for (const auto& candidate : candidates) {
        if (candidate.object.value == 0U || candidate.edge.value == 0U ||
            !finite_point(candidate.first) || !finite_point(candidate.second)) {
            return {ProjectedEdgePickStatus::invalid_input, {}, {}, 0.0};
        }
        const double dx = candidate.second.x - candidate.first.x;
        const double dy = candidate.second.y - candidate.first.y;
        const double length_squared = dx * dx + dy * dy;
        if (!std::isfinite(length_squared)) {
            return {ProjectedEdgePickStatus::invalid_input, {}, {}, 0.0};
        }
        double projection = 0.0;
        if (length_squared > 1e-12) {
            projection = std::clamp(
                ((screen_position.x - candidate.first.x) * dx +
                 (screen_position.y - candidate.first.y) * dy) / length_squared,
                0.0, 1.0);
        }
        const double closest_x = candidate.first.x + dx * projection;
        const double closest_y = candidate.first.y + dy * projection;
        const double distance_x = screen_position.x - closest_x;
        const double distance_y = screen_position.y - closest_y;
        const double distance_squared = distance_x * distance_x + distance_y * distance_y;
        if (!std::isfinite(distance_squared)) {
            return {ProjectedEdgePickStatus::invalid_input, {}, {}, 0.0};
        }
        if (distance_squared >= radius_squared) continue;

        const EdgeKey key{candidate.object.value, candidate.edge.value};
        const auto [entry, inserted] = unique_edges.emplace(
            key, std::pair{&candidate, distance_squared});
        if (!inserted && distance_squared < entry->second.second) {
            entry->second = {&candidate, distance_squared};
        }
    }

    const ProjectedEdgePickCandidate* closest = nullptr;
    double best_distance_squared = radius_squared;
    double second_distance_squared = radius_squared;
    for (const auto& [key, candidate] : unique_edges) {
        static_cast<void>(key);
        if (candidate.second < best_distance_squared) {
            second_distance_squared = best_distance_squared;
            best_distance_squared = candidate.second;
            closest = candidate.first;
        } else if (candidate.second < second_distance_squared) {
            second_distance_squared = candidate.second;
        }
    }
    if (closest == nullptr) {
        return {ProjectedEdgePickStatus::miss, {}, {}, 0.0};
    }
    if (second_distance_squared < radius_squared &&
        std::sqrt(second_distance_squared) - std::sqrt(best_distance_squared) <=
            ambiguity_margin_pixels) {
        return {ProjectedEdgePickStatus::ambiguous, {}, {},
                std::sqrt(best_distance_squared)};
    }
    return {ProjectedEdgePickStatus::hit, closest->object, closest->edge,
            std::sqrt(best_distance_squared)};
}

std::optional<editor::SelectionOperation> selection_operation_for_native_pointer(
    const NativePointerEvent& event) noexcept {
    if (!event.pressed || event.button != NativePointerButton::primary) {
        return std::nullopt;
    }

    const std::uint8_t known_modifiers =
        kNativeModifierControl | kNativeModifierShift | kNativeModifierAlt;
    if ((event.modifiers & static_cast<std::uint8_t>(~known_modifiers)) != 0U) {
        return std::nullopt;
    }
    const bool control = (event.modifiers & kNativeModifierControl) != 0U;
    const bool shift = (event.modifiers & kNativeModifierShift) != 0U;
    const bool alt = (event.modifiers & kNativeModifierAlt) != 0U;
    if (alt || (control && shift)) return std::nullopt;
    if (control) return editor::SelectionOperation::toggle;
    if (shift) return editor::SelectionOperation::add;
    return editor::SelectionOperation::replace;
}

namespace {

struct ProjectedTriangleSample final {
    std::array<double, 3U> source_weights{};
    double camera_depth = 0.0;
};

core::Result<std::optional<ProjectedTriangleSample>> sample_projected_triangle(
    const SculptViewportTriangle& triangle,
    core::Vec2d screen_position) {
    const core::Vec2d& a = triangle.screen_positions[0U];
    const core::Vec2d& b = triangle.screen_positions[1U];
    const core::Vec2d& c = triangle.screen_positions[2U];
    const double denominator = (b.y - c.y) * (a.x - c.x) +
        (c.x - b.x) * (a.y - c.y);
    if (!std::isfinite(denominator)) {
        return core::Result<std::optional<ProjectedTriangleSample>>::failure(validation(
            "viewport surface projection produced a non-finite triangle"));
    }
    if (std::abs(denominator) <= 1.0e-12) {
        return core::Result<std::optional<ProjectedTriangleSample>>::success(std::nullopt);
    }
    const double first = ((b.y - c.y) * (screen_position.x - c.x) +
        (c.x - b.x) * (screen_position.y - c.y)) / denominator;
    const double second = ((c.y - a.y) * (screen_position.x - c.x) +
        (a.x - c.x) * (screen_position.y - c.y)) / denominator;
    const double third = 1.0 - first - second;
    constexpr double barycentric_tolerance = 1.0e-10;
    if (!std::isfinite(first) || !std::isfinite(second) || !std::isfinite(third)) {
        return core::Result<std::optional<ProjectedTriangleSample>>::failure(validation(
            "viewport surface projection produced non-finite barycentric coordinates"));
    }
    if (first < -barycentric_tolerance || second < -barycentric_tolerance ||
        third < -barycentric_tolerance) {
        return core::Result<std::optional<ProjectedTriangleSample>>::success(std::nullopt);
    }

    std::array<double, 3U> screen_weights{
        std::clamp(first, 0.0, 1.0),
        std::clamp(second, 0.0, 1.0),
        std::clamp(third, 0.0, 1.0)};
    const double screen_total = screen_weights[0U] + screen_weights[1U] +
        screen_weights[2U];
    if (!std::isfinite(screen_total) || screen_total <= 0.0) {
        return core::Result<std::optional<ProjectedTriangleSample>>::failure(validation(
            "viewport surface hit produced invalid barycentric coordinates"));
    }
    for (double& weight : screen_weights) weight /= screen_total;

    double depth = 0.0;
    if (triangle.perspective_correct) {
        double reciprocal_depth_sum = 0.0;
        for (std::size_t index = 0U; index < screen_weights.size(); ++index) {
            const double view_depth = -triangle.camera_depth[index];
            if (!std::isfinite(view_depth) || view_depth <= 0.0) {
                return core::Result<std::optional<ProjectedTriangleSample>>::failure(validation(
                    "perspective viewport triangle has a non-positive view depth"));
            }
            screen_weights[index] /= view_depth;
            reciprocal_depth_sum += screen_weights[index];
        }
        if (!std::isfinite(reciprocal_depth_sum) || reciprocal_depth_sum <= 0.0) {
            return core::Result<std::optional<ProjectedTriangleSample>>::failure(validation(
                "perspective viewport hit produced invalid reciprocal depth"));
        }
        for (double& weight : screen_weights) weight /= reciprocal_depth_sum;
        depth = -1.0 / reciprocal_depth_sum;
    } else {
        depth = triangle.camera_depth[0U] * screen_weights[0U] +
            triangle.camera_depth[1U] * screen_weights[1U] +
            triangle.camera_depth[2U] * screen_weights[2U];
    }
    if (!std::isfinite(depth)) {
        return core::Result<std::optional<ProjectedTriangleSample>>::failure(validation(
            "viewport surface hit produced a non-finite camera depth"));
    }
    std::array<double, 3U> source_weights{};
    for (std::size_t projected_corner = 0U;
         projected_corner < screen_weights.size(); ++projected_corner) {
        double mapping_total = 0.0;
        for (std::size_t source_corner = 0U;
             source_corner < source_weights.size(); ++source_corner) {
            const double mapping =
                triangle.screen_source_weights[projected_corner][source_corner];
            if (!std::isfinite(mapping) || mapping < -barycentric_tolerance ||
                mapping > 1.0 + barycentric_tolerance) {
                return core::Result<std::optional<ProjectedTriangleSample>>::failure(validation(
                    "viewport surface triangle has invalid clipped-source weights"));
            }
            mapping_total += mapping;
            source_weights[source_corner] +=
                screen_weights[projected_corner] * mapping;
        }
        if (!std::isfinite(mapping_total) ||
            std::abs(mapping_total - 1.0) > 1.0e-8) {
            return core::Result<std::optional<ProjectedTriangleSample>>::failure(validation(
                "viewport surface triangle has a non-normalized clipped-source mapping"));
        }
    }
    double source_total = 0.0;
    for (double& weight : source_weights) {
        if (!std::isfinite(weight) || weight < -barycentric_tolerance ||
            weight > 1.0 + barycentric_tolerance) {
            return core::Result<std::optional<ProjectedTriangleSample>>::failure(validation(
                "viewport surface hit produced invalid source weights"));
        }
        weight = std::clamp(weight, 0.0, 1.0);
        source_total += weight;
    }
    if (!std::isfinite(source_total) || source_total <= 0.0) {
        return core::Result<std::optional<ProjectedTriangleSample>>::failure(validation(
            "viewport surface hit produced an empty source mapping"));
    }
    for (double& weight : source_weights) weight /= source_total;
    return core::Result<std::optional<ProjectedTriangleSample>>::success(
        ProjectedTriangleSample{source_weights, depth});
}

} // namespace

core::Result<production::SculptStrokeSample> sample_sculpt_viewport_surface(
    std::span<const SculptViewportTriangle> triangles,
    scene::ObjectId object,
    core::Vec2d screen_position) {
    if (object.value == 0U || !screen_position.finite()) {
        return core::Result<production::SculptStrokeSample>::failure(invalid(
            "Sculpt viewport sample requires a mesh identity and finite screen point"));
    }

    std::optional<production::SculptStrokeSample> best_sample;
    double best_depth = -std::numeric_limits<double>::infinity();
    std::array<std::uint64_t, 4> best_identity{};
    for (const SculptViewportTriangle& triangle : triangles) {
        if (triangle.object != object) continue;
        if (triangle.face.value == 0U || triangle.vertices[0].value == 0U ||
            triangle.vertices[1].value == 0U || triangle.vertices[2].value == 0U ||
            triangle.vertices[0] == triangle.vertices[1] ||
            triangle.vertices[0] == triangle.vertices[2] ||
            triangle.vertices[1] == triangle.vertices[2]) {
            return core::Result<production::SculptStrokeSample>::failure(validation(
                "Sculpt viewport triangle has invalid stable source identity"));
        }
        for (std::size_t index = 0U; index < triangle.screen_positions.size(); ++index) {
            if (!triangle.screen_positions[index].finite() ||
                !triangle.local_positions[index].finite() ||
                !std::isfinite(triangle.camera_depth[index])) {
                return core::Result<production::SculptStrokeSample>::failure(validation(
                    "Sculpt viewport triangle contains non-finite projected source data"));
            }
        }

        const auto projected_sample = sample_projected_triangle(triangle, screen_position);
        if (!projected_sample) {
            return core::Result<production::SculptStrokeSample>::failure(
                projected_sample.error());
        }
        if (!projected_sample.value().has_value()) continue;
        const auto& weights = projected_sample.value()->source_weights;
        const double depth = projected_sample.value()->camera_depth;
        const std::array<std::uint64_t, 4> identity{
            triangle.face.value,
            triangle.vertices[0].value,
            triangle.vertices[1].value,
            triangle.vertices[2].value};
        const double depth_tolerance = 1.0e-12 * std::max({
            1.0, std::abs(depth), best_sample.has_value() ? std::abs(best_depth) : 0.0});
        const bool nearer = !best_sample.has_value() || depth > best_depth + depth_tolerance;
        const bool stable_tie = best_sample.has_value() &&
            std::abs(depth - best_depth) <= depth_tolerance && identity < best_identity;
        if (!nearer && !stable_tie) continue;

        core::Vec3d position{};
        for (std::size_t index = 0U; index < weights.size(); ++index) {
            position = position + triangle.local_positions[index] * weights[index];
        }
        if (!position.finite() || !std::isfinite(depth)) {
            return core::Result<production::SculptStrokeSample>::failure(validation(
                "Sculpt viewport hit produced a non-finite source sample"));
        }
        production::SculptSurfaceAnchor anchor{
            triangle.face, triangle.vertices, weights};
        if (auto result = anchor.validate(); !result) {
            return core::Result<production::SculptStrokeSample>::failure(result.error());
        }
        best_sample = production::SculptStrokeSample{
            position, 1.0, std::move(anchor), std::nullopt};
        best_depth = depth;
        best_identity = identity;
    }
    if (!best_sample.has_value()) {
        return core::Result<production::SculptStrokeSample>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "Sculpt viewport cursor does not project onto the selected mesh surface"));
    }
    return core::Result<production::SculptStrokeSample>::success(std::move(*best_sample));
}

core::Result<std::vector<std::vector<core::Vec3d>>> resolve_decal_projection_outline(
    const production::DecalPlacement& placement,
    const production::DecalProjection& projection,
    std::uint64_t current_mesh_asset,
    core::Revision current_mesh_revision,
    const geometry::CompiledMesh& source_mesh,
    const geometry::CompiledMesh& visible_mesh) {
    if (auto result = placement.validate(); !result) {
        return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(
            result.error().with_context("decal outline placement"));
    }
    if (placement.id != projection.placement_id ||
        placement.revision != projection.placement_revision ||
        placement.target_mesh_asset != current_mesh_asset ||
        placement.target_mesh_asset != projection.target_mesh_asset ||
        placement.target_mesh_revision != current_mesh_revision ||
        placement.target_mesh_revision != projection.target_mesh_revision ||
        placement.target_mesh_digest != projection.target_mesh_digest ||
        placement.material_id != projection.material_id ||
        source_mesh.source_revision != current_mesh_revision ||
        visible_mesh.source_revision != current_mesh_revision) {
        return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(stale(
            "decal outline source, placement, or projection identity changed"));
    }
    if (!source_mesh.valid() || !visible_mesh.valid()) {
        return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(validation(
            "decal outline source mesh is invalid"));
    }
    bool same_positions = source_mesh.positions.size() == visible_mesh.positions.size();
    for (std::size_t index = 0U; same_positions && index < source_mesh.positions.size(); ++index) {
        const core::Vec3d& source = source_mesh.positions[index];
        const core::Vec3d& visible = visible_mesh.positions[index];
        same_positions = source.x == visible.x && source.y == visible.y && source.z == visible.z;
    }
    if (!same_positions || source_mesh.indices != visible_mesh.indices ||
        source_mesh.vertex_ids != visible_mesh.vertex_ids ||
        source_mesh.triangle_faces != visible_mesh.triangle_faces) {
        return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(stale(
            "visible viewport geometry differs from the exact decal source mesh"));
    }
    const std::size_t triangle_count = source_mesh.indices.size() / 3U;
    if (triangle_count > kMaxDecalOutlineSourceTriangles ||
        projection.polygons.size() > kMaxDecalOutlinePolygons) {
        return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(unsupported(
            "decal outline exceeds the native presentation bound"));
    }

    std::map<geometry::FaceId, std::vector<std::size_t>> face_triangles;
    for (std::size_t triangle = 0U; triangle < triangle_count; ++triangle) {
        face_triangles[source_mesh.triangle_faces[triangle]].push_back(triangle);
    }

    std::vector<std::vector<core::Vec3d>> outlines;
    outlines.reserve(projection.polygons.size());
    std::set<std::pair<geometry::FaceId, std::uint32_t>> seen_source_triangles;
    constexpr double barycentric_tolerance = 1.0e-9;
    for (const production::DecalProjectedPolygon& polygon : projection.polygons) {
        if (!polygon.source_face || polygon.vertices.size() < 3U ||
            polygon.vertices.size() > kMaxDecalOutlineVerticesPerPolygon ||
            !seen_source_triangles.emplace(polygon.source_face, polygon.source_triangle).second) {
            return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(validation(
                "decal projection contains a malformed or duplicate source polygon"));
        }
        const auto face = face_triangles.find(polygon.source_face);
        if (face == face_triangles.end() || polygon.source_triangle >= face->second.size()) {
            return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(stale(
                "decal projection source face or triangle ordinal is absent"));
        }
        const std::size_t triangle = face->second[polygon.source_triangle];
        std::array<core::Vec3d, 3U> source_positions{};
        for (std::size_t corner = 0U; corner < source_positions.size(); ++corner) {
            const std::uint32_t index = source_mesh.indices[triangle * 3U + corner];
            source_positions[corner] = source_mesh.positions[index];
        }

        std::vector<core::Vec3d> outline;
        outline.reserve(polygon.vertices.size());
        for (const production::DecalProjectedVertex& vertex : polygon.vertices) {
            if (!vertex.uv.finite() || vertex.uv.x < 0.0 || vertex.uv.x > 1.0 ||
                vertex.uv.y < 0.0 || vertex.uv.y > 1.0) {
                return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(validation(
                    "decal projection contains an invalid UV coordinate"));
            }
            double total = 0.0;
            std::array<double, 3U> weights = vertex.source_barycentric;
            for (const double weight : weights) {
                if (!std::isfinite(weight) || weight < -barycentric_tolerance ||
                    weight > 1.0 + barycentric_tolerance) {
                    return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(validation(
                        "decal projection contains an invalid source barycentric coordinate"));
                }
                total += weight;
            }
            if (!std::isfinite(total) || std::abs(total - 1.0) > 1.0e-8) {
                return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(validation(
                    "decal projection barycentric coordinates do not sum to one"));
            }
            for (double& weight : weights) weight = std::clamp(weight, 0.0, 1.0) / total;
            const core::Vec3d point = source_positions[0U] * weights[0U] +
                source_positions[1U] * weights[1U] + source_positions[2U] * weights[2U];
            if (!point.finite()) {
                return core::Result<std::vector<std::vector<core::Vec3d>>>::failure(validation(
                    "decal projection resolved to a non-finite source position"));
            }
            outline.push_back(point);
        }
        outlines.push_back(std::move(outline));
    }
    return core::Result<std::vector<std::vector<core::Vec3d>>>::success(std::move(outlines));
}

core::Result<ProjectedSurfaceHitResolution> resolve_frontmost_viewport_surface(
    std::span<const SculptViewportTriangle> triangles,
    core::Vec2d screen_position,
    bool allow_same_object_face_ties) {
    if (!screen_position.finite()) {
        return core::Result<ProjectedSurfaceHitResolution>::failure(invalid(
            "viewport surface pick requires a finite screen point"));
    }

    std::optional<ProjectedSurfaceHitResolution> best;
    std::array<std::uint64_t, 5U> best_identity{};
    bool ambiguous_source_tie = false;
    for (const SculptViewportTriangle& triangle : triangles) {
        if (triangle.object.value == 0U || triangle.face.value == 0U ||
            triangle.vertices[0].value == 0U || triangle.vertices[1].value == 0U ||
            triangle.vertices[2].value == 0U ||
            triangle.vertices[0] == triangle.vertices[1] ||
            triangle.vertices[0] == triangle.vertices[2] ||
            triangle.vertices[1] == triangle.vertices[2]) {
            return core::Result<ProjectedSurfaceHitResolution>::failure(validation(
                "viewport surface triangle has invalid stable source identity"));
        }
        for (std::size_t index = 0U; index < triangle.screen_positions.size(); ++index) {
            if (!triangle.screen_positions[index].finite() ||
                !triangle.local_positions[index].finite() ||
                !std::isfinite(triangle.camera_depth[index])) {
                return core::Result<ProjectedSurfaceHitResolution>::failure(validation(
                    "viewport surface triangle contains non-finite projected source data"));
            }
        }

        const auto projected_sample = sample_projected_triangle(triangle, screen_position);
        if (!projected_sample) {
            return core::Result<ProjectedSurfaceHitResolution>::failure(
                projected_sample.error());
        }
        if (!projected_sample.value().has_value()) continue;
        const auto& weights = projected_sample.value()->source_weights;
        const double depth = projected_sample.value()->camera_depth;
        const double depth_tolerance = 1.0e-12 * std::max({
            1.0, std::abs(depth), best.has_value() ? std::abs(best->camera_depth) : 0.0});
        const bool nearer = !best.has_value() ||
            depth > best->camera_depth + depth_tolerance;
        if (nearer) {
            core::Vec3d position{};
            for (std::size_t index = 0U; index < weights.size(); ++index) {
                position = position + triangle.local_positions[index] * weights[index];
            }
            if (!position.finite()) {
                return core::Result<ProjectedSurfaceHitResolution>::failure(validation(
                    "viewport surface hit produced a non-finite source position"));
            }
            production::SculptSurfaceAnchor anchor{
                triangle.face, triangle.vertices, weights};
            if (auto result = anchor.validate(); !result) {
                return core::Result<ProjectedSurfaceHitResolution>::failure(result.error());
            }
            best = ProjectedSurfaceHitResolution{
                ProjectedSurfaceHitStatus::hit,
                triangle.object,
                production::SculptStrokeSample{
                    position, 1.0, std::move(anchor), std::nullopt},
                depth};
            best_identity = {
                triangle.object.value,
                triangle.face.value,
                triangle.vertices[0U].value,
                triangle.vertices[1U].value,
                triangle.vertices[2U].value};
            ambiguous_source_tie = false;
            continue;
        }

        if (std::abs(depth - best->camera_depth) > depth_tolerance) continue;
        if (triangle.object != best->object) {
            ambiguous_source_tie = true;
            continue;
        }
        if (triangle.face.value != best_identity[1U]) {
            if (!allow_same_object_face_ties) {
                ambiguous_source_tie = true;
                continue;
            }
        }
        const std::array<std::uint64_t, 5U> identity{
            triangle.object.value,
            triangle.face.value,
            triangle.vertices[0U].value,
            triangle.vertices[1U].value,
            triangle.vertices[2U].value};
        if (identity < best_identity) {
            core::Vec3d position{};
            for (std::size_t index = 0U; index < weights.size(); ++index) {
                position = position + triangle.local_positions[index] * weights[index];
            }
            if (!position.finite()) {
                return core::Result<ProjectedSurfaceHitResolution>::failure(validation(
                    "viewport surface hit produced a non-finite source position"));
            }
            production::SculptSurfaceAnchor anchor{
                triangle.face, triangle.vertices, weights};
            if (auto result = anchor.validate(); !result) {
                return core::Result<ProjectedSurfaceHitResolution>::failure(result.error());
            }
            best->sample = production::SculptStrokeSample{
                position, 1.0, std::move(anchor), std::nullopt};
            best_identity = identity;
        }
    }

    if (!best.has_value()) {
        return core::Result<ProjectedSurfaceHitResolution>::success(
            ProjectedSurfaceHitResolution{});
    }
    if (ambiguous_source_tie) {
        best->status = ProjectedSurfaceHitStatus::ambiguous;
        best->object = {};
        best->sample = {};
        return core::Result<ProjectedSurfaceHitResolution>::success(std::move(*best));
    }
    return core::Result<ProjectedSurfaceHitResolution>::success(std::move(*best));
}

core::Result<ProjectedSurfaceDepthIndex> build_projected_surface_depth_index(
    std::span<const SculptViewportTriangle> triangles,
    core::Vec2d screen_origin,
    core::Vec2d viewport_extent,
    std::size_t max_references) {
    using Output = core::Result<ProjectedSurfaceDepthIndex>;
    if (!screen_origin.finite() || std::abs(screen_origin.x) > 1.0e9 ||
        std::abs(screen_origin.y) > 1.0e9 || !viewport_extent.finite() ||
        viewport_extent.x <= 0.0 || viewport_extent.y <= 0.0 ||
        viewport_extent.x > 1.0e9 || viewport_extent.y > 1.0e9 ||
        triangles.size() > std::numeric_limits<std::uint32_t>::max() ||
        max_references > kMaxProjectedSurfaceDepthReferences) {
        return Output::failure(validation(
            "projected surface depth index requires bounded viewport and triangle inputs"));
    }
    const double right = screen_origin.x + viewport_extent.x;
    const double bottom = screen_origin.y + viewport_extent.y;
    const double columns_value = std::ceil(
        viewport_extent.x / kProjectedSurfaceDepthTilePixels);
    const double rows_value = std::ceil(
        viewport_extent.y / kProjectedSurfaceDepthTilePixels);
    if (!std::isfinite(right) || !std::isfinite(bottom) ||
        !std::isfinite(columns_value) || !std::isfinite(rows_value) ||
        columns_value < 1.0 || rows_value < 1.0 ||
        columns_value > static_cast<double>(kMaxProjectedSurfaceDepthBuckets) ||
        rows_value > static_cast<double>(kMaxProjectedSurfaceDepthBuckets) ||
        columns_value * rows_value >
            static_cast<double>(kMaxProjectedSurfaceDepthBuckets)) {
        return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
            "projected surface depth index exceeds its viewport bucket bound"));
    }

    ProjectedSurfaceDepthIndex index;
    index.screen_origin = screen_origin;
    index.viewport_extent = viewport_extent;
    index.columns = static_cast<std::uint32_t>(columns_value);
    index.rows = static_cast<std::uint32_t>(rows_value);
    index.source_triangle_count = triangles.size();
    index.buckets.resize(static_cast<std::size_t>(index.columns) * index.rows);

    const auto tile_coordinate = [](double coordinate, double origin,
            std::uint32_t count) {
        const double bounded = std::max(0.0, coordinate - origin);
        const double tile = std::floor(bounded / kProjectedSurfaceDepthTilePixels);
        return static_cast<std::uint32_t>(std::clamp(
            tile, 0.0, static_cast<double>(count - 1U)));
    };
    for (std::size_t triangle_index = 0U;
         triangle_index < triangles.size(); ++triangle_index) {
        const SculptViewportTriangle& triangle = triangles[triangle_index];
        if (triangle.object.value == 0U || triangle.face.value == 0U ||
            triangle.vertices[0U].value == 0U || triangle.vertices[1U].value == 0U ||
            triangle.vertices[2U].value == 0U ||
            triangle.vertices[0U] == triangle.vertices[1U] ||
            triangle.vertices[0U] == triangle.vertices[2U] ||
            triangle.vertices[1U] == triangle.vertices[2U]) {
            return Output::failure(validation(
                "projected surface depth index found invalid source identity"));
        }
        double minimum_x = std::numeric_limits<double>::infinity();
        double minimum_y = std::numeric_limits<double>::infinity();
        double maximum_x = -std::numeric_limits<double>::infinity();
        double maximum_y = -std::numeric_limits<double>::infinity();
        for (std::size_t corner = 0U; corner < triangle.screen_positions.size(); ++corner) {
            const auto screen = triangle.screen_positions[corner];
            if (!screen.finite() || std::abs(screen.x) > 1.0e9 ||
                std::abs(screen.y) > 1.0e9 ||
                !triangle.local_positions[corner].finite() ||
                !std::isfinite(triangle.camera_depth[corner])) {
                return Output::failure(validation(
                    "projected surface depth index found non-finite triangle data"));
            }
            if (triangle.perspective_correct && triangle.camera_depth[corner] >= 0.0) {
                return Output::failure(validation(
                    "perspective depth index found a triangle outside the camera"));
            }
            double mapping_total = 0.0;
            for (const double mapping : triangle.screen_source_weights[corner]) {
                if (!std::isfinite(mapping) || mapping < -1.0e-10 ||
                    mapping > 1.0 + 1.0e-10) {
                    return Output::failure(validation(
                        "projected surface depth index found invalid clipped-source weights"));
                }
                mapping_total += mapping;
            }
            if (!std::isfinite(mapping_total) ||
                std::abs(mapping_total - 1.0) > 1.0e-8) {
                return Output::failure(validation(
                    "projected surface depth index found non-normalized source weights"));
            }
            minimum_x = std::min(minimum_x, screen.x);
            minimum_y = std::min(minimum_y, screen.y);
            maximum_x = std::max(maximum_x, screen.x);
            maximum_y = std::max(maximum_y, screen.y);
        }
        if (maximum_x < screen_origin.x || minimum_x > right ||
            maximum_y < screen_origin.y || minimum_y > bottom) {
            continue;
        }
        const std::uint32_t first_column = tile_coordinate(
            std::max(minimum_x, screen_origin.x), screen_origin.x, index.columns);
        const std::uint32_t last_column = tile_coordinate(
            std::min(maximum_x, right), screen_origin.x, index.columns);
        const std::uint32_t first_row = tile_coordinate(
            std::max(minimum_y, screen_origin.y), screen_origin.y, index.rows);
        const std::uint32_t last_row = tile_coordinate(
            std::min(maximum_y, bottom), screen_origin.y, index.rows);
        for (std::uint32_t row = first_row; row <= last_row; ++row) {
            for (std::uint32_t column = first_column;
                 column <= last_column; ++column) {
                if (index.reference_count >= max_references) {
                    return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
                        "projected surface depth index exceeds its triangle-reference budget"));
                }
                const std::size_t bucket = static_cast<std::size_t>(row) *
                    index.columns + column;
                index.buckets[bucket].push_back(
                    static_cast<std::uint32_t>(triangle_index));
                ++index.reference_count;
            }
        }
    }
    return Output::success(std::move(index));
}

core::Result<ProjectedSurfaceDepthQuery> resolve_frontmost_viewport_depth(
    std::span<const SculptViewportTriangle> triangles,
    const ProjectedSurfaceDepthIndex& index,
    core::Vec2d screen_position,
    std::size_t max_candidate_checks,
    std::span<const scene::ObjectId> excluded_owners) {
    using Output = core::Result<ProjectedSurfaceDepthQuery>;
    if (!screen_position.finite() || !index.screen_origin.finite() ||
        !index.viewport_extent.finite() || index.viewport_extent.x <= 0.0 ||
        index.viewport_extent.y <= 0.0 || index.viewport_extent.x > 1.0e9 ||
        index.viewport_extent.y > 1.0e9 || std::abs(index.screen_origin.x) > 1.0e9 ||
        std::abs(index.screen_origin.y) > 1.0e9 || index.columns == 0U || index.rows == 0U ||
        index.columns > kMaxProjectedSurfaceDepthBuckets ||
        index.rows > kMaxProjectedSurfaceDepthBuckets ||
        static_cast<std::size_t>(index.columns) >
            kMaxProjectedSurfaceDepthBuckets / index.rows ||
        index.source_triangle_count != triangles.size() ||
        static_cast<std::size_t>(index.columns) * index.rows != index.buckets.size() ||
        index.buckets.size() > kMaxProjectedSurfaceDepthBuckets ||
        index.reference_count > kMaxProjectedSurfaceDepthReferences) {
        return Output::failure(validation(
            "projected surface depth query does not match its captured index"));
    }
    const double right = index.screen_origin.x + index.viewport_extent.x;
    const double bottom = index.screen_origin.y + index.viewport_extent.y;
    if (!std::isfinite(right) || !std::isfinite(bottom)) {
        return Output::failure(validation(
            "projected surface depth index has invalid viewport bounds"));
    }
    if (screen_position.x < index.screen_origin.x || screen_position.x > right ||
        screen_position.y < index.screen_origin.y || screen_position.y > bottom) {
        return Output::success(ProjectedSurfaceDepthQuery{});
    }
    const auto tile_coordinate = [](double coordinate, double origin,
            std::uint32_t count) {
        const double bounded = std::max(0.0, coordinate - origin);
        const double tile = std::floor(bounded / kProjectedSurfaceDepthTilePixels);
        return static_cast<std::uint32_t>(std::clamp(
            tile, 0.0, static_cast<double>(count - 1U)));
    };
    const std::uint32_t column = tile_coordinate(
        screen_position.x, index.screen_origin.x, index.columns);
    const std::uint32_t row = tile_coordinate(
        screen_position.y, index.screen_origin.y, index.rows);
    const auto& candidates = index.buckets[
        static_cast<std::size_t>(row) * index.columns + column];
    if (candidates.size() > index.reference_count ||
        candidates.size() > max_candidate_checks) {
        return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
            "projected surface depth query exceeds its candidate-check budget"));
    }
    ProjectedSurfaceDepthQuery resolution;
    resolution.candidates_checked = candidates.size();
    std::optional<double> other_object_depth;
    for (const std::uint32_t candidate : candidates) {
        if (candidate >= triangles.size()) {
            return Output::failure(validation(
                "projected surface depth index contains an invalid triangle reference"));
        }
        const auto& triangle = triangles[candidate];
        if (!excluded_owners.empty() &&
            std::binary_search(excluded_owners.begin(), excluded_owners.end(), triangle.object)) continue;
        const auto sample = sample_projected_triangle(triangle, screen_position);
        if (!sample) return Output::failure(sample.error());
        if (!sample.value().has_value()) continue;
        const double depth = sample.value()->camera_depth;
        const auto object = triangle.object;
        if (!resolution.camera_depth.has_value() || depth > *resolution.camera_depth) {
            if (object != resolution.object) {
                other_object_depth = resolution.camera_depth;
                resolution.object = object;
            }
            resolution.camera_depth = depth;
        } else if (object != resolution.object &&
                   (!other_object_depth || depth > *other_object_depth)) {
            other_object_depth = depth;
        }
    }
    if (other_object_depth) {
        const double front = *resolution.camera_depth;
        const double tolerance = 1.0e-12 * std::max({1.0, std::abs(front), std::abs(*other_object_depth)});
        resolution.ambiguous_objects = front - *other_object_depth <= tolerance;
    }
    return Output::success(std::move(resolution));
}

core::Result<std::vector<production::SculptStrokeSample>> sample_sculpt_viewport_stroke(
    std::span<const SculptViewportTriangle> triangles,
    scene::ObjectId object,
    std::span<const core::Vec2d> screen_path,
    double maximum_spacing_pixels) {
    constexpr std::size_t maximum_raw_points = 8192U;
    if (screen_path.empty() || screen_path.size() > maximum_raw_points ||
        !std::isfinite(maximum_spacing_pixels) || maximum_spacing_pixels <= 0.0 ||
        maximum_spacing_pixels > 512.0) {
        return core::Result<std::vector<production::SculptStrokeSample>>::failure(invalid(
            "Sculpt viewport path or resampling spacing is outside its bound"));
    }
    double total_path_length = 0.0;
    for (std::size_t index = 0U; index < screen_path.size(); ++index) {
        if (!screen_path[index].finite()) {
            return core::Result<std::vector<production::SculptStrokeSample>>::failure(invalid(
                "Sculpt viewport path contains a non-finite cursor point"));
        }
        if (index == 0U) continue;
        const double segment_length = std::hypot(
            screen_path[index].x - screen_path[index - 1U].x,
            screen_path[index].y - screen_path[index - 1U].y);
        if (!std::isfinite(segment_length) ||
            segment_length > std::numeric_limits<double>::max() - total_path_length) {
            return core::Result<std::vector<production::SculptStrokeSample>>::failure(validation(
                "Sculpt viewport path length exceeds its numeric bound"));
        }
        total_path_length += segment_length;
    }
    const double spacing_intervals = std::ceil(total_path_length / maximum_spacing_pixels);
    if (!std::isfinite(spacing_intervals) ||
        spacing_intervals + 1.0 >
            static_cast<double>(production::kMaxSculptSamplesPerStroke)) {
        return core::Result<std::vector<production::SculptStrokeSample>>::failure(invalid(
            "Sculpt viewport stroke exceeds its deterministic sample bound"));
    }

    std::vector<production::SculptStrokeSample> samples;
    samples.reserve(std::min(
        production::kMaxSculptSamplesPerStroke, screen_path.size() + 16U));
    const auto append_sample = [&triangles, object, &samples](core::Vec2d point)
        -> core::Result<void> {
        auto sample = sample_sculpt_viewport_surface(triangles, object, point);
        if (!sample) return core::Result<void>::failure(sample.error());
        if (samples.size() >= production::kMaxSculptSamplesPerStroke) {
            return core::Result<void>::failure(invalid(
                "Sculpt viewport stroke exceeds its deterministic sample bound"));
        }
        samples.push_back(std::move(sample.value()));
        return core::Result<void>::success();
    };

    if (auto result = append_sample(screen_path.front()); !result) {
        return core::Result<std::vector<production::SculptStrokeSample>>::failure(result.error());
    }
    core::Vec2d last_emitted = screen_path.front();
    double distance_until_sample = maximum_spacing_pixels;
    for (std::size_t segment = 1U; segment < screen_path.size(); ++segment) {
        const core::Vec2d start = screen_path[segment - 1U];
        const core::Vec2d end = screen_path[segment];
        if (!start.finite() || !end.finite()) {
            return core::Result<std::vector<production::SculptStrokeSample>>::failure(invalid(
                "Sculpt viewport path contains a non-finite cursor point"));
        }
        const core::Vec2d delta{end.x - start.x, end.y - start.y};
        const double length = std::hypot(delta.x, delta.y);
        if (!std::isfinite(length)) {
            return core::Result<std::vector<production::SculptStrokeSample>>::failure(validation(
                "Sculpt viewport path segment length is non-finite"));
        }
        if (length <= 1.0e-12) continue;

        double travelled = 0.0;
        while (length - travelled + 1.0e-12 >= distance_until_sample) {
            travelled += distance_until_sample;
            const double fraction = std::min(1.0, travelled / length);
            const core::Vec2d point{
                start.x + delta.x * fraction,
                start.y + delta.y * fraction};
            if (auto result = append_sample(point); !result) {
                return core::Result<std::vector<production::SculptStrokeSample>>::failure(
                    result.error());
            }
            last_emitted = point;
            distance_until_sample = maximum_spacing_pixels;
        }
        distance_until_sample -= length - travelled;
        distance_until_sample = std::clamp(
            distance_until_sample, 1.0e-12, maximum_spacing_pixels);
    }

    const core::Vec2d endpoint = screen_path.back();
    if (!endpoint.finite()) {
        return core::Result<std::vector<production::SculptStrokeSample>>::failure(invalid(
            "Sculpt viewport path contains a non-finite cursor point"));
    }
    if (std::hypot(endpoint.x - last_emitted.x, endpoint.y - last_emitted.y) > 1.0e-9) {
        if (auto result = append_sample(endpoint); !result) {
            return core::Result<std::vector<production::SculptStrokeSample>>::failure(
                result.error());
        }
    }
    return core::Result<std::vector<production::SculptStrokeSample>>::success(std::move(samples));
}

core::Result<std::vector<core::Vec3d>> sample_knife_viewport_stroke(
    std::span<const SculptViewportTriangle> triangles,
    scene::ObjectId object,
    geometry::FaceId face,
    std::span<const core::Vec2d> screen_path,
    double endpoint_snap_radius_pixels) {
    if (!object || !face || screen_path.size() < 2U ||
        screen_path.size() > kMaxKnifeViewportPathPoints ||
        !std::isfinite(endpoint_snap_radius_pixels) ||
        endpoint_snap_radius_pixels <= 0.0 || endpoint_snap_radius_pixels > 64.0) {
        return core::Result<std::vector<core::Vec3d>>::failure(invalid(
            "knife viewport stroke identity, path, or endpoint radius is outside its bounds"));
    }
    for (const core::Vec2d point : screen_path) {
        if (!point.finite()) {
            return core::Result<std::vector<core::Vec3d>>::failure(invalid(
                "knife viewport stroke contains a non-finite screen point"));
        }
    }

    struct FaceVertexPoint {
        core::Vec2d screen;
        core::Vec3d local;
        double camera_depth;
    };
    std::map<geometry::VertexId, FaceVertexPoint> face_vertices;
    std::vector<SculptViewportTriangle> face_triangles;
    std::optional<bool> perspective_correct;
    std::map<std::pair<geometry::VertexId, geometry::VertexId>, std::size_t>
        triangle_edge_uses;
    for (const SculptViewportTriangle& triangle : triangles) {
        if (triangle.object != object || triangle.face != face) continue;
        if (triangle.face.value == 0U) {
            return core::Result<std::vector<core::Vec3d>>::failure(validation(
                "knife viewport triangle has an invalid source face identity"));
        }
        if (perspective_correct.has_value() && *perspective_correct != triangle.perspective_correct) {
            return core::Result<std::vector<core::Vec3d>>::failure(validation(
                "knife viewport triangles disagree about projection mode"));
        }
        perspective_correct = triangle.perspective_correct;
        face_triangles.push_back(triangle);
        for (std::size_t corner = 0U; corner < triangle.vertices.size(); ++corner) {
            const geometry::VertexId vertex = triangle.vertices[corner];
            const FaceVertexPoint point{triangle.screen_positions[corner],
                triangle.local_positions[corner], triangle.camera_depth[corner]};
            if (!vertex || !point.screen.finite() || !point.local.finite() ||
                !std::isfinite(point.camera_depth) || (*perspective_correct && point.camera_depth >= 0.0)) {
                return core::Result<std::vector<core::Vec3d>>::failure(validation(
                    "knife viewport triangle contains invalid source vertex data"));
            }
            std::array<double, 3U> uncut_corner{};
            uncut_corner[corner] = 1.0;
            if (triangle.screen_source_weights[corner] != uncut_corner) {
                return core::Result<std::vector<core::Vec3d>>::failure(core::Diagnostic(
                    core::ErrorCode::unsupported,
                    "knife requires the whole source face inside the camera near plane"));
            }
            const auto [existing, inserted] = face_vertices.emplace(vertex, point);
            if (!inserted &&
                (existing->second.screen.x != point.screen.x ||
                 existing->second.screen.y != point.screen.y ||
                 existing->second.local.x != point.local.x ||
                 existing->second.local.y != point.local.y ||
                 existing->second.local.z != point.local.z ||
                 existing->second.camera_depth != point.camera_depth)) {
                return core::Result<std::vector<core::Vec3d>>::failure(validation(
                    "knife viewport triangles disagree about a shared source vertex"));
            }
        }
        const std::array<std::pair<std::size_t, std::size_t>, 3U> triangle_edges{{
            {0U, 1U}, {1U, 2U}, {2U, 0U}}};
        for (const auto [first_index, second_index] : triangle_edges) {
            const geometry::VertexId first = triangle.vertices[first_index];
            const geometry::VertexId second = triangle.vertices[second_index];
            const auto edge = first < second
                ? std::pair{first, second} : std::pair{second, first};
            ++triangle_edge_uses[edge];
        }
    }
    if (face_triangles.empty() || face_vertices.size() < 3U) {
        return core::Result<std::vector<core::Vec3d>>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "knife viewport stroke does not name a visible source face"));
    }
    if (std::any_of(triangle_edge_uses.begin(), triangle_edge_uses.end(),
            [](const auto& item) { return item.second > 2U; })) {
        return core::Result<std::vector<core::Vec3d>>::failure(validation(
            "knife viewport triangulation has a non-manifold edge incidence"));
    }

    const double edge_snap_radius = std::min(endpoint_snap_radius_pixels, 4.0);
    const double snap_radius_squared = edge_snap_radius * edge_snap_radius;
    const double vertex_snap_radius = std::min(endpoint_snap_radius_pixels, 3.0);
    const double vertex_snap_radius_squared = vertex_snap_radius * vertex_snap_radius;
    struct SnappedEndpoint {
        core::Vec3d local;
    };
    const auto snap_endpoint = [&](core::Vec2d screen)
        -> std::optional<SnappedEndpoint> {
        std::optional<geometry::VertexId> best_vertex;
        double best_distance = vertex_snap_radius_squared;
        for (const auto& [vertex, point] : face_vertices) {
            const double dx = point.screen.x - screen.x;
            const double dy = point.screen.y - screen.y;
            const double distance = dx * dx + dy * dy;
            if (!std::isfinite(distance) || distance > vertex_snap_radius_squared) continue;
            if (!best_vertex.has_value() || distance < best_distance ||
                (distance == best_distance && vertex < *best_vertex)) {
                best_vertex = vertex;
                best_distance = distance;
            }
        }
        if (best_vertex.has_value()) {
            return SnappedEndpoint{face_vertices.at(*best_vertex).local};
        }

        std::optional<SnappedEndpoint> best_edge_point;
        std::optional<std::pair<geometry::VertexId, geometry::VertexId>> best_edge;
        double best_edge_distance = snap_radius_squared;
        for (const auto& [edge, use_count] : triangle_edge_uses) {
            if (use_count != 1U) continue;
            const FaceVertexPoint& first = face_vertices.at(edge.first);
            const FaceVertexPoint& second = face_vertices.at(edge.second);
            const double dx = second.screen.x - first.screen.x;
            const double dy = second.screen.y - first.screen.y;
            const double length_squared = dx * dx + dy * dy;
            if (!std::isfinite(length_squared) || length_squared <= 1e-24) continue;
            const double factor = std::clamp(
                ((screen.x - first.screen.x) * dx +
                 (screen.y - first.screen.y) * dy) / length_squared,
                0.0, 1.0);
            if (!std::isfinite(factor) || factor <= 1e-9 || factor >= 1.0 - 1e-9) continue;
            const double projected_x = first.screen.x + dx * factor;
            const double projected_y = first.screen.y + dy * factor;
            const double error_x = projected_x - screen.x;
            const double error_y = projected_y - screen.y;
            const double distance = error_x * error_x + error_y * error_y;
            if (!std::isfinite(distance) || distance > snap_radius_squared) continue;
            if (!best_edge_point.has_value() || distance < best_edge_distance ||
                (distance == best_edge_distance && edge < *best_edge)) {
                double local_factor = factor;
                if (*perspective_correct) {
                    // Screen fractions are weighted by reciprocal view depth.
                    const double depth_scale = std::max(-first.camera_depth, -second.camera_depth);
                    const double first_term = (1.0 - factor) * (-second.camera_depth / depth_scale);
                    const double second_term = factor * (-first.camera_depth / depth_scale);
                    local_factor = second_term / (first_term + second_term);
                    if (!std::isfinite(local_factor) || local_factor <= 0.0 || local_factor >= 1.0) continue;
                }
                best_edge = edge;
                best_edge_distance = distance;
                best_edge_point = SnappedEndpoint{
                    first.local + (second.local - first.local) * local_factor};
            }
        }
        return best_edge_point;
    };

    const auto first_endpoint = snap_endpoint(screen_path.front());
    const auto last_endpoint = snap_endpoint(screen_path.back());
    if (!first_endpoint.has_value() || !last_endpoint.has_value()) {
        return core::Result<std::vector<core::Vec3d>>::failure(core::Diagnostic(
            core::ErrorCode::unsupported,
            "knife stroke endpoints must be close to source-face vertices or boundary edges"));
    }
    if ((first_endpoint->local - last_endpoint->local).length_squared() <= 1e-24) {
        return core::Result<std::vector<core::Vec3d>>::failure(invalid(
            "knife stroke endpoints must snap to distinct source-face boundary positions"));
    }

    std::vector<core::Vec3d> result;
    result.reserve(screen_path.size());
    result.push_back(first_endpoint->local);
    for (std::size_t index = 1U; index + 1U < screen_path.size(); ++index) {
        const auto sample = sample_sculpt_viewport_surface(
            face_triangles, object, screen_path[index]);
        if (!sample) {
            return core::Result<std::vector<core::Vec3d>>::failure(sample.error().with_context(
                "knife viewport stroke must remain on its selected source face"));
        }
        if ((sample.value().position - result.back()).length_squared() <= 1.0e-24) {
            continue;
        }
        result.push_back(sample.value().position);
    }
    const core::Vec3d last_position = last_endpoint->local;
    if ((last_position - result.back()).length_squared() <= 1.0e-24) {
        return core::Result<std::vector<core::Vec3d>>::failure(invalid(
            "knife stroke contains a zero-length final segment"));
    }
    result.push_back(last_position);
    if (result.size() > kMaxKnifeViewportPathPoints) {
        return core::Result<std::vector<core::Vec3d>>::failure(invalid(
            "knife viewport stroke exceeds its path-point limit"));
    }
    return core::Result<std::vector<core::Vec3d>>::success(std::move(result));
}

core::Result<application::KnifeFaceStripAction> sample_knife_face_strip_stroke(
    std::span<const SculptViewportTriangle> triangles,
    application::KnifeFaceStripAction action,
    const application::KnifeFaceStripReview& strip,
    std::span<const core::Vec2d> screen_path) {
    using Result = core::Result<application::KnifeFaceStripAction>;
    const auto refuse = [](std::string message) {
        return Result::failure(core::Diagnostic(core::ErrorCode::unsupported, std::move(message)));
    };
    if (strip.route.size() < 2U || strip.route.size() > application::KnifeFaceStripAction::max_faces ||
        strip.shared_edges.size() + 1U != strip.route.size() || strip.crossing_vertices.empty() ||
        screen_path.size() < 2U || screen_path.size() > kMaxKnifeViewportPathPoints ||
        triangles.size() > 8'192U ||
        !std::all_of(screen_path.begin(), screen_path.end(), [](const auto& point) { return point.finite(); })) {
        return refuse("knife strip stroke exceeds its gesture or projection bounds");
    }

    struct ViewVertex {
        core::Vec2d screen;
        double depth;
        bool perspective;
    };
    std::map<geometry::VertexId, ViewVertex> vertices;
    for (const auto& triangle : triangles) {
        if (triangle.object != action.basis.source ||
            std::find(strip.route.begin(), strip.route.end(), triangle.face) == strip.route.end()) continue;
        for (std::size_t i = 0U; i < triangle.vertices.size(); ++i) {
            std::array<double, 3U> uncut{};
            uncut[i] = 1.0;
            const ViewVertex value{triangle.screen_positions[i], triangle.camera_depth[i], triangle.perspective_correct};
            if (!triangle.vertices[i] || !value.screen.finite() || !std::isfinite(value.depth) ||
                (value.perspective && value.depth >= 0.0) || triangle.screen_source_weights[i] != uncut) {
                return refuse("knife strip stroke requires unclipped source faces");
            }
            const auto [entry, inserted] = vertices.emplace(triangle.vertices[i], value);
            if (!inserted && (entry->second.screen.x != value.screen.x ||
                entry->second.screen.y != value.screen.y || entry->second.depth != value.depth ||
                entry->second.perspective != value.perspective)) {
                return refuse("knife strip viewport disagrees about a shared source vertex");
            }
        }
    }
    struct ProjectedCrossingEdge { ViewVertex first, second; };
    const auto project = [&](geometry::EdgeId edge) -> std::optional<ProjectedCrossingEdge> {
        const auto binding = strip.crossing_vertices.find(edge);
        if (binding == strip.crossing_vertices.end()) return std::nullopt;
        const auto first = vertices.find(binding->second.first);
        const auto second = vertices.find(binding->second.second);
        if (first == vertices.end() || second == vertices.end() ||
            first->second.perspective != second->second.perspective) return std::nullopt;
        return ProjectedCrossingEdge{first->second, second->second};
    };
    const auto source_fraction = [](const ProjectedCrossingEdge& edge, double screen_fraction) {
        if (!edge.first.perspective) return screen_fraction;
        const double scale = std::max(-edge.first.depth, -edge.second.depth);
        const double a = (1.0 - screen_fraction) * (-edge.second.depth / scale);
        const double b = screen_fraction * (-edge.first.depth / scale);
        return b / (a + b);
    };
    constexpr double epsilon = 1e-8;
    struct Crossing {
        geometry::EdgeId edge;
        double fraction;
        core::Vec2d screen;
        double cursor;
    };
    const auto snap = [&](std::span<const geometry::EdgeId> edges, core::Vec2d point) -> std::optional<Crossing> {
        std::optional<Crossing> nearest;
        double best = 16.0;
        double runner_up = std::numeric_limits<double>::infinity();
        for (const auto id : edges) {
            const auto edge = project(id);
            if (!edge) continue;
            const auto start = edge->first.screen;
            const auto delta = edge->second.screen - start;
            const auto length2 = delta.length_squared();
            if (length2 <= epsilon * epsilon) continue;
            const double screen_fraction = core::dot(point - start, delta) / length2;
            if (!(screen_fraction > epsilon && screen_fraction < 1.0 - epsilon)) continue;
            const auto closest = start + delta * screen_fraction;
            const double error = (closest - point).length_squared();
            const double fraction = source_fraction(*edge, screen_fraction);
            if (!std::isfinite(fraction) || fraction <= epsilon || fraction >= 1.0 - epsilon) continue;
            if (error < best) {
                if (nearest) runner_up = best;
                best = error;
                nearest = Crossing{id, fraction, closest, 0.0};
            } else {
                runner_up = std::min(runner_up, error);
            }
        }
        return runner_up - best > 0.25 ? nearest : std::nullopt;
    };

    auto start = snap(strip.entry_edges, screen_path.front());
    auto end = snap(strip.exit_edges, screen_path.back());
    const auto reverse_start = snap(strip.entry_edges, screen_path.back());
    const auto reverse_end = snap(strip.exit_edges, screen_path.front());
    const bool forward = start && end;
    const bool reverse = reverse_start && reverse_end;
    if (forward == reverse) return refuse("draw between distinct end-face boundary edges within four pixels");
    std::vector<core::Vec2d> cursor(screen_path.begin(), screen_path.end());
    if (reverse) {
        std::reverse(cursor.begin(), cursor.end());
        start = reverse_start;
        end = reverse_end;
    }
    cursor.front() = start->screen;
    cursor.back() = end->screen;
    end->cursor = static_cast<double>(cursor.size() - 1U);
    const auto cross2 = [](core::Vec2d a, core::Vec2d b) { return a.x * b.y - a.y * b.x; };
    std::vector<Crossing> crossings{*start};
    for (const auto id : strip.shared_edges) {
        const auto edge = project(id);
        if (!edge) return refuse("a shared knife edge is unavailable in the viewport");
        const auto edge_delta = edge->second.screen - edge->first.screen;
        const double edge_length2 = edge_delta.length_squared();
        if (edge_length2 <= epsilon * epsilon) return refuse("a shared knife edge is edge-on in the viewport");
        std::optional<Crossing> crossing;
        for (std::size_t i = 1U; i < cursor.size(); ++i) {
            const auto leg = cursor[i] - cursor[i - 1U];
            const auto from = edge->first.screen - cursor[i - 1U];
            const double determinant = cross2(leg, edge_delta);
            if (std::abs(determinant) <= epsilon * std::sqrt(leg.length_squared() * edge_length2)) continue;
            const double t = cross2(from, edge_delta) / determinant;
            const double u = cross2(from, leg) / determinant;
            if (t < -epsilon || t > 1.0 + epsilon || u < -epsilon || u > 1.0 + epsilon) continue;
            const double fraction = source_fraction(*edge, u);
            if (u <= epsilon || u >= 1.0 - epsilon ||
                !std::isfinite(fraction) || fraction <= epsilon || fraction >= 1.0 - epsilon) {
                return refuse("a shared knife edge crossing lands on a vertex");
            }
            const double position = static_cast<double>(i - 1U) + std::clamp(t, 0.0, 1.0);
            if (crossing) {
                if (std::abs(crossing->cursor - position) <= epsilon) continue;
                return refuse("the knife gesture crosses a shared edge more than once");
            }
            crossing = Crossing{id, fraction, edge->first.screen + edge_delta * u, position};
        }
        if (!crossing || crossing->cursor <= crossings.back().cursor + epsilon ||
            crossing->cursor >= end->cursor - epsilon) {
            return refuse("the knife gesture does not follow the selected strip in order");
        }
        crossings.push_back(*crossing);
    }
    crossings.push_back(*end);

    action.entry = start->edge;
    action.exit = end->edge;
    action.crossing_fractions.clear();
    action.face_waypoints.clear();
    for (const auto& crossing : crossings) {
        action.crossing_fractions.emplace(crossing.edge, crossing.fraction);
    }
    for (std::size_t i = 0U; i < strip.route.size(); ++i) {
        const auto& a = crossings[i];
        const auto& b = crossings[i + 1U];
        std::vector<core::Vec2d> leg{a.screen};
        for (std::size_t j = static_cast<std::size_t>(a.cursor) + 1U;
            static_cast<double>(j) < b.cursor - epsilon; ++j) {
            if (static_cast<double>(j) > a.cursor + epsilon) leg.push_back(cursor[j]);
        }
        const bool straight = leg.size() == 1U;
        if (straight) leg.push_back((a.screen + b.screen) * 0.5);
        leg.push_back(b.screen);
        const auto points = sample_knife_viewport_stroke(triangles, action.basis.source, strip.route[i], leg, 1e-5);
        if (!points) return Result::failure(points.error().with_context("knife face strip gesture"));
        if (!straight && points.value().size() > 2U) {
            action.face_waypoints.emplace(strip.route[i],
                std::vector<core::Vec3d>(points.value().begin() + 1, points.value().end() - 1));
        }
    }
    return Result::success(std::move(action));
}

core::Result<void> save_workbench_preferences(
    const std::filesystem::path& path,
    const WorkbenchPreferences& preferences) {
    std::lock_guard lock(g_preferences_mutex);
    if (path.empty() || path.filename().empty()) {
        return core::Result<void>::failure(invalid("workbench preference path must name a file"));
    }
    if (auto result = preferences.validate(); !result) return result;
    std::error_code error;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), error);
        if (error) return core::Result<void>::failure(io_error(
            "workbench preference parent is unavailable: " + error.message()));
    }
    const auto temporary = preference_temporary_path(path);
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) return core::Result<void>::failure(
            io_error("unable to create workbench preferences"));
        stream << serialize_workbench_preferences(preferences);
        stream.flush();
        if (!stream) {
            std::error_code cleanup_error;
            std::filesystem::remove(temporary, cleanup_error);
            return core::Result<void>::failure(
                io_error("unable to write workbench preferences"));
        }
    }
    const auto replaced = atomic_replace(temporary, path);
    if (!replaced) {
        std::error_code cleanup_error;
        std::filesystem::remove(temporary, cleanup_error);
    }
    return replaced;
}

core::Result<WorkbenchPreferences> load_workbench_preferences(
    const std::filesystem::path& path) {
    std::lock_guard lock(g_preferences_mutex);
    if (path.empty() || path.filename().empty()) {
        return core::Result<WorkbenchPreferences>::failure(
            invalid("workbench preference path must name a file"));
    }
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        if (error) return core::Result<WorkbenchPreferences>::failure(
            io_error("unable to inspect workbench preferences: " + error.message()));
        return core::Result<WorkbenchPreferences>::failure(
            core::Diagnostic(core::ErrorCode::not_found, "workbench preferences do not exist"));
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error) return core::Result<WorkbenchPreferences>::failure(
        io_error("unable to inspect workbench preference size: " + error.message()));
    if (size > kMaxPreferenceBytes) return core::Result<WorkbenchPreferences>::failure(
        validation("workbench preferences are too large"));
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return core::Result<WorkbenchPreferences>::failure(
        io_error("unable to open workbench preferences"));
    std::string text(static_cast<std::size_t>(size), '\0');
    stream.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (!stream && !stream.eof()) return core::Result<WorkbenchPreferences>::failure(
        io_error("unable to read workbench preferences"));
    return parse_workbench_preferences(text);
}

UiController::UiController(application::ApplicationSession& session)
    : session_(session) {}

core::Result<project::MaterialGraph> UiController::material_graph_source(
    std::string_view identity) const {
    return session_.material_graph_source(identity);
}

core::Result<editor::MaterialGraphAuthoringReview>
UiController::begin_material_graph_review(std::string identity) const {
    const auto snapshot = session_.snapshot();
    auto current = session_.material_graph_source(identity);
    std::optional<project::MaterialGraph> current_graph;
    if (current) {
        current_graph = std::move(current.value());
    } else if (current.error().code != core::ErrorCode::not_found) {
        return core::Result<editor::MaterialGraphAuthoringReview>::failure(current.error());
    }
    return editor::MaterialGraphAuthoringReview::begin(
        snapshot.project_revision, std::move(identity), std::move(current_graph));
}

core::Result<application::DispatchReceipt> UiController::commit_material_graph_review(
    editor::MaterialGraphAuthoringReview& review) {
    if (!review.candidate().has_value()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "material graph review has no proposal to commit"));
    }
    const auto snapshot = session_.snapshot();
    auto current = session_.material_graph_source(review.identity());
    std::optional<project::MaterialGraph> current_graph;
    if (current) {
        current_graph = std::move(current.value());
    } else if (current.error().code != core::ErrorCode::not_found) {
        return core::Result<application::DispatchReceipt>::failure(current.error());
    }
    if (auto result = review.validate_commit(snapshot.project_revision, current_graph); !result) {
        record_ui_problem(result.error().with_context("material graph review commit"));
        return core::Result<application::DispatchReceipt>::failure(result.error());
    }
    application::SetMaterialGraphAction action;
    action.expected_project_revision = review.base_project_revision();
    action.expected_graph_revision = review.expected_graph_revision();
    action.expected_graph_digest = review.expected_graph_digest();
    action.graph = *review.candidate();
    auto result = dispatch(application::ApplicationAction{std::move(action)});
    if (result) review.cancel();
    return result;
}

core::Result<production::DecalProjection> UiController::preview_decal_placement(
    const production::DecalPlacement& placement,
    core::Revision expected_project_revision) const {
    return session_.decal_placement_preview(placement, expected_project_revision);
}

core::Result<geometry::CompiledMesh> UiController::decal_placement_source_mesh(
    const production::DecalPlacement& placement,
    core::Revision expected_project_revision) const {
    return session_.decal_placement_source_mesh(placement, expected_project_revision);
}

core::Result<production::DecalPlacement> UiController::make_decal_placement(
    scene::ObjectId target_object,
    std::uint64_t material_id,
    core::Vec3d center,
    core::Vec3d normal,
    core::Vec3d tangent,
    double width,
    double height,
    double depth,
    double minimum_normal_dot,
    core::Revision expected_project_revision) const {
    return session_.make_decal_placement(
        target_object, material_id, center, normal, tangent, width, height, depth,
        minimum_normal_dot, expected_project_revision);
}

core::Result<application::SetDecalPlacementAction>
UiController::prepare_viewport_decal_placement(
    const production::DecalPlacement& placement,
    const ViewportDecalObservation& observation,
    ViewportSceneSource current_source) const {
    using ActionResult = core::Result<application::SetDecalPlacementAction>;
    if (observation.source != ViewportSceneSource::live_project ||
        current_source != ViewportSceneSource::live_project) {
        return ActionResult::failure(unsupported(
            "viewport decal placement requires the live project source"));
    }
    const auto current = snapshot();
    if (observation.project_generation != current.project_generation ||
        observation.project_revision != current.project_revision) {
        return ActionResult::failure(stale(
            "viewport decal placement source belongs to a stale project snapshot"));
    }
    const auto& target = observation.target;
    if (current.workspace_kind != Workspace::model ||
        current.selection.mode != editor::SelectionMode::object ||
        current.selection.objects.size() != 1U ||
        current.selection.objects.front() != target.object) {
        return ActionResult::failure(stale(
            "viewport decal placement selection or workspace changed"));
    }
    const auto object = std::find_if(current.objects.begin(), current.objects.end(),
        [&target](const auto& candidate) {
            return candidate.object.id == target.object;
        });
    if (object == current.objects.end() || !object->object.visible ||
        object->object.locked || !target.mesh || !target.mesh_asset.has_value() ||
        object->object.mesh_asset != target.mesh_asset ||
        *target.mesh_asset != placement.target_mesh_asset) {
        return ActionResult::failure(stale(
            "viewport decal placement no longer has an eligible displayed target"));
    }
    const auto projection = preview_decal_placement(placement, observation.project_revision);
    if (!projection) return ActionResult::failure(projection.error());
    const auto exact_source = decal_placement_source_mesh(
        placement, observation.project_revision);
    if (!exact_source) return ActionResult::failure(exact_source.error());
    const auto outline = resolve_decal_projection_outline(
        placement, projection.value(), *target.mesh_asset, target.source_revision,
        exact_source.value(), *target.mesh);
    if (!outline) return ActionResult::failure(outline.error());

    application::SetDecalPlacementAction action;
    action.expected_project_generation = observation.project_generation;
    action.expected_project_revision = observation.project_revision;
    action.expected_placement_revision = core::Revision{};
    action.placement = placement;
    return ActionResult::success(std::move(action));
}

core::Result<application::DispatchReceipt> UiController::dispatch(
    const application::ApplicationAction& action) {
    return dispatch_with_category(action, OperationCategory::committed_command);
}

core::Result<editor::AuthoringPreview> UiController::begin_preview(
    editor::PreviewKind kind) const {
    return session_.begin_preview(kind);
}

core::Result<application::DispatchReceipt> UiController::commit_preview(
    editor::AuthoringPreview& preview) {
    const auto result = application::HumanApplicationAccess::commit_preview(session_, preview);
    if (result) record_operation(result.value(), OperationCategory::committed_command);
    return result;
}

core::Result<application::MeshCleanupReview> UiController::review_mesh_cleanup(
    scene::ObjectId object,
    std::vector<geometry::VertexId> candidates,
    application::MeshCleanupOptions options) const {
    return session_.review_mesh_cleanup(object, std::move(candidates), options);
}

core::Result<application::MeshCleanupReview> UiController::review_mesh_cleanup_issues(
    scene::ObjectId object,
    application::MeshCleanupOptions options) const {
    return session_.review_mesh_cleanup_issues(object, options);
}

core::Result<application::MeshCleanupIssueReport> UiController::inspect_mesh_cleanup_issues(
    scene::ObjectId object) const {
    return session_.inspect_mesh_cleanup_issues(object);
}

core::Result<application::AttachedEvaluationGraph> UiController::inspect_attached_evaluation_graph() const {
    return session_.inspect_attached_evaluation_graph();
}

core::Result<application::EvaluationGraphParameterReview> UiController::review_evaluation_graph_parameters(
    const application::AttachedEvaluationGraph& graph, std::vector<eval::GraphParameterEdit> edits) const {
    return session_.review_evaluation_graph_parameters(graph, std::move(edits));
}

core::Result<application::DispatchReceipt> UiController::commit_evaluation_graph_parameters(
    application::EvaluationGraphParameterReview& review, std::string justification) {
    return application::HumanApplicationAccess::commit_evaluation_graph_parameters(
        session_, review, std::move(justification));
}

core::Result<application::DispatchReceipt> UiController::attach_sweep_evaluation_graph(
    application::SweepEvaluationGraphReview& review, std::string justification) {
    return application::HumanApplicationAccess::attach_sweep_evaluation_graph(
        session_, review, std::move(justification));
}

core::Result<application::DispatchReceipt> UiController::bake_sweep_output(
    application::SweepOutputBakeReview& review, std::string name, std::string justification) {
    return application::HumanApplicationAccess::bake_sweep_output(
        session_, review, std::move(name), std::move(justification));
}

core::Result<application::DispatchReceipt> UiController::create_railing_sources(
    application::RailingSourceReview& review, std::string justification) {
    return application::HumanApplicationAccess::create_railing_sources(session_, review, std::move(justification));
}

core::Result<application::DispatchReceipt> UiController::bake_sweep_group(
    application::SweepGroupBakeReview& review, std::string name, std::string justification) {
    return application::HumanApplicationAccess::bake_sweep_group(
        session_, review, std::move(name), std::move(justification));
}

core::Result<application::DispatchReceipt> UiController::commit_mesh_cleanup(
    application::MeshCleanupReview& review,
    std::string justification) {
    const auto result = application::HumanApplicationAccess::commit_mesh_cleanup(
        session_, review, std::move(justification));
    if (result) {
        record_operation(result.value(), OperationCategory::committed_command);
    } else {
        record_ui_problem(result.error().with_context("mesh cleanup review commit"));
    }
    return result;
}

core::Result<application::UnreferencedVertexRemovalReview> UiController::review_unreferenced_vertex_removal(
    scene::ObjectId object, std::vector<geometry::VertexId> vertices) const {
    return session_.review_unreferenced_vertex_removal(object, std::move(vertices));
}

core::Result<application::DispatchReceipt> UiController::commit_unreferenced_vertex_removal(
    application::UnreferencedVertexRemovalReview& review, std::string justification) {
    const auto result = application::HumanApplicationAccess::commit_unreferenced_vertex_removal(
        session_, review, std::move(justification));
    if (result) record_operation(result.value(), OperationCategory::committed_command);
    else record_ui_problem(result.error().with_context("unreferenced vertex review commit"));
    return result;
}

core::Result<application::PluginGeometryReview> UiController::review_unverified_plugin_capture(
    std::string_view manifest_json, std::span<const std::uint8_t> request_frame,
    std::span<const std::uint8_t> result_frame, std::string object_name) const {
    using Result = core::Result<application::PluginGeometryReview>;
    if (manifest_json.empty() || manifest_json.size() > 65536U)
        return Result::failure({core::ErrorCode::validation_failed, "plugin manifest must be 1..65536 bytes"});
    const auto snapshot = session_.snapshot();
    if (!snapshot.project_path || snapshot.project_generation == 0U)
        return Result::failure({core::ErrorCode::invalid_state, "save the project before reviewing plugin geometry"});
    const auto manifest = plugin_package::parse_manifest(manifest_json);
    if (!manifest) return Result::failure(manifest.error());
    const auto protocol_manifest = plugin_package::to_plugin_manifest(manifest.value());
    if (!protocol_manifest) return Result::failure(protocol_manifest.error());
    const auto request = plugin_protocol::Protocol::decode(request_frame);
    if (!request) return Result::failure(request.error());
    const auto canonical = plugin_protocol::prepare_triangle_mesh_request(protocol_manifest.value(), request.value(),
        snapshot.project_generation, snapshot.project_revision.value());
    if (!canonical) return Result::failure(canonical.error());
    if (canonical.value().size() != request_frame.size() ||
        !std::equal(canonical.value().begin(), canonical.value().end(), request_frame.begin()))
        return Result::failure({core::ErrorCode::validation_failed,
            "plugin request frame is not the exact canonical request"});
    const auto result = plugin_protocol::decode_process_result(protocol_manifest.value(), request.value(),
        result_frame, snapshot.project_revision.value());
    if (!result) return Result::failure(result.error());
    const auto candidate = plugin_protocol::admit_triangle_mesh_candidate(protocol_manifest.value(), request.value(),
        result.value(), snapshot.project_generation, snapshot.project_revision.value());
    if (!candidate) return Result::failure(candidate.error());
    return session_.review_plugin_geometry(candidate.value(), request.value(), std::move(object_name));
}

core::Result<application::DispatchReceipt> UiController::commit_plugin_geometry(
    application::PluginGeometryReview& review, std::string justification) {
    const auto result = application::HumanApplicationAccess::commit_plugin_geometry(
        session_, review, std::move(justification));
    if (result) record_operation(result.value(), OperationCategory::committed_command);
    else record_ui_problem(result.error().with_context("plugin geometry review commit"));
    return result;
}

core::Result<application::DispatchReceipt> UiController::adopt_control_workspace(
    const application::AdoptControlWorkspaceRequest& request) {
    auto result = application::HumanApplicationAccess::adopt_control_workspace(session_, request);
    if (result) record_operation(result.value(), OperationCategory::committed_command);
    else record_ui_problem(result.error().with_context("control workspace adoption"));
    return result;
}

core::Result<application::AcceptedAutorigView> UiController::accepted_autorig(
    std::string_view identity, std::uint64_t generation, core::Revision revision) const {
    return session_.accepted_autorig(identity, generation, revision);
}

core::Result<application::ControlWorkspaceView> UiController::control_workspace_source(
    std::uint64_t generation, core::Revision revision) const {
    return session_.control_workspace_source(generation, revision);
}

core::Result<application::ControlWorkspacePoseView> UiController::evaluate_control_workspace_pose(
    std::string_view rig, character::CharacterId character, character::RationalTime tick,
    std::uint64_t generation, core::Revision revision, bool include_skin, character::ControlId chain_mode) const {
    return session_.evaluate_control_workspace_pose(rig, character, tick, generation, revision, include_skin, chain_mode);
}

core::Result<application::IkFkKeyReview> UiController::review_ik_fk_key(
    std::string_view rig, character::CharacterId character, character::RationalTime tick,
    std::uint64_t generation, core::Revision revision, character::ControlId chain_mode) const {
    return session_.review_ik_fk_key(rig, character, tick, generation, revision, chain_mode);
}

core::Result<application::IkFkKeyReview> UiController::review_ik_fk_key_edit(
    std::string_view rig, character::CharacterId character, character::RationalTime source_tick,
    std::optional<character::RationalTime> destination_tick, std::uint64_t generation, core::Revision revision,
    character::ControlId chain_mode) const {
    return session_.review_ik_fk_key_edit(rig, character, source_tick, destination_tick, generation, revision, chain_mode);
}

core::Result<application::IkFkKeyReview> UiController::review_ik_target_key(
    std::string_view rig, character::CharacterId character, character::RationalTime tick,
    std::optional<application::IkTargetKeyValues> controls, std::uint64_t generation,
    core::Revision revision, character::ControlId chain_mode) const {
    return session_.review_ik_target_key(rig, character, tick, controls, generation, revision, chain_mode);
}

core::Result<application::DispatchReceipt> UiController::accept_ik_fk_key(
    application::IkFkKeyReview& review, std::string justification) {
    auto result = application::HumanApplicationAccess::accept_ik_fk_key(session_, review, std::move(justification));
    if (result) record_operation(result.value(), OperationCategory::committed_command);
    else record_ui_problem(result.error().with_context("IK/FK key review commit"));
    return result;
}

core::Result<ai::Proposal> UiController::propose_ai(std::string_view intent) {
    const auto authoring = session_.authoring_context();
    if (!authoring) {
        record_ui_problem(authoring.error().with_context("native AI context"));
        return core::Result<ai::Proposal>::failure(authoring.error());
    }
    const auto context = make_ai_context(session_.snapshot(), authoring.value());
    if (auto result = context.validate(); !result) {
        record_ui_problem(result.error().with_context("native AI context"));
        return core::Result<ai::Proposal>::failure(result.error());
    }
    auto proposal = native_planner_.propose(intent, context);
    if (!proposal) record_ui_problem(proposal.error().with_context("native AI proposal"));
    return proposal;
}

core::Result<editor::AuthoringPreview> UiController::begin_ai_preview(
    const ai::Proposal& proposal) const {
    const auto authoring = session_.authoring_context();
    if (!authoring) return core::Result<editor::AuthoringPreview>::failure(authoring.error());
    const auto context = make_ai_context(session_.snapshot(), authoring.value());
    if (auto result = proposal.validate(context); !result) {
        return core::Result<editor::AuthoringPreview>::failure(result.error());
    }
    auto preview = session_.begin_preview(proposal.preview_kind);
    if (!preview) return preview;
    auto updated = preview.value().update(proposal.parameters);
    if (!updated) {
        return core::Result<editor::AuthoringPreview>::failure(updated.error());
    }
    return preview;
}

core::Result<application::DispatchReceipt> UiController::apply_ai_intent(
    std::string_view intent) {
    const auto proposal = propose_ai(intent);
    if (!proposal) {
        return core::Result<application::DispatchReceipt>::failure(proposal.error());
    }
    if (!preferences_.ai_auto_approve) {
        const auto diagnostic = invalid_state(
            "native AI auto-approval is disabled; review the preview before committing");
        record_ui_problem(diagnostic);
        return core::Result<application::DispatchReceipt>::failure(diagnostic);
    }
    const auto authoring = session_.authoring_context();
    if (!authoring) {
        record_ui_problem(authoring.error().with_context("native AI auto-approval context"));
        return core::Result<application::DispatchReceipt>::failure(authoring.error());
    }
    const auto context = make_ai_context(session_.snapshot(), authoring.value());
    if (auto result = proposal.value().validate_auto_approval(context); !result) {
        record_ui_problem(result.error().with_context("native AI auto-approval"));
        return core::Result<application::DispatchReceipt>::failure(result.error());
    }
    auto preview = begin_ai_preview(proposal.value());
    if (!preview) {
        record_ui_problem(preview.error().with_context("native AI auto-approval preview"));
        return core::Result<application::DispatchReceipt>::failure(preview.error());
    }
    return commit_ai_preview(preview.value(), proposal.value());
}

core::Result<application::DispatchReceipt> UiController::commit_ai_preview(
    editor::AuthoringPreview& preview,
    const ai::Proposal& proposal) {
    const auto authoring = session_.authoring_context();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(authoring.error());
    const auto context = make_ai_context(session_.snapshot(), authoring.value());
    if (auto result = proposal.validate(context); !result) {
        record_ui_problem(result.error().with_context("native AI commit"));
        return core::Result<application::DispatchReceipt>::failure(result.error());
    }
    if (!same_ai_preview(proposal, preview)) {
        const auto diagnostic = stale("native AI preview no longer matches its proposal");
        record_ui_problem(diagnostic);
        return core::Result<application::DispatchReceipt>::failure(diagnostic);
    }
    const auto result = application::HumanApplicationAccess::commit_preview(
        session_, preview, application::OperationSource::ai_proposal, proposal.request_id);
    if (result) record_operation(result.value(), OperationCategory::provider);
    return result;
}

core::Result<application::DispatchReceipt> UiController::submit_ai_proposal(
    const application::ApplicationAction& action) {
    static_cast<void>(action);
    const auto diagnostic = invalid_state(
        "raw AI application actions are rejected; submit a typed proposal and preview it first");
    record_ui_problem(diagnostic);
    return core::Result<application::DispatchReceipt>::failure(diagnostic);
}

core::Result<void> UiController::queue_agent_step(
    std::string intent,
    std::vector<std::string> dependencies) {
    if (agent_named_target_clarification_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "resolve or clear the exact-name target clarification before editing the plan"));
    }
    if (agent_checkpoint_pending_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "a loaded checkpoint plan cannot be edited; resume or clear it first"));
    }
    if (agent_task_.has_value()) {
        const auto status = agent_task_->snapshot().status;
        if (status != agent::TaskStatus::accepted && status != agent::TaskStatus::rejected) {
            return core::Result<void>::failure(invalid_state(
                "accept or reject the current speculative task before editing its plan"));
        }
        agent_task_.reset();
        agent_condition_inventory_.reset();
        agent_plan_draft_.clear();
        agent_hard_constraints_draft_.clear();
        agent_clarifications_draft_.clear();
        agent_plan_base_revision_.reset();
        agent_goal_.clear();
        agent_plan_id_.clear();
        agent_objective_id_.clear();
        agent_repair_mode_ = false;
    }
    if (std::any_of(agent_clarifications_draft_.begin(), agent_clarifications_draft_.end(),
            [](const auto& question) { return question.human_receipt.has_value(); })) {
        return core::Result<void>::failure(invalid_state(
            "clear the objective and re-capture clarification after changing its targets"));
    }
    if (agent_plan_draft_.size() >= 16U) {
        return core::Result<void>::failure(invalid_state(
            "agent plan reached the local 16-command work budget"));
    }
    for (const auto& dependency : dependencies) {
        if (std::none_of(agent_plan_draft_.begin(), agent_plan_draft_.end(),
                [&dependency](const agent::AgentPlanStep& candidate) {
                    return candidate.id == dependency;
                })) {
            return core::Result<void>::failure(invalid_state(
                "plan step dependency must name an already captured step"));
        }
    }
    const auto snapshot = session_.snapshot();
    if (agent_plan_base_revision_.has_value() &&
        *agent_plan_base_revision_ != snapshot.project_revision) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "project changed after the first agent plan target was captured"));
    }
    const auto authoring = session_.authoring_context();
    if (!authoring) return core::Result<void>::failure(authoring.error());

    agent::TargetRef target;
    if (authoring.value().selection_mode == editor::SelectionMode::object &&
        authoring.value().objects.size() == 1U) {
        target.object = authoring.value().objects.front();
        target.component = std::monostate{};
    } else if (authoring.value().selection_mode == editor::SelectionMode::face &&
        authoring.value().component_object.has_value() &&
        authoring.value().faces.size() == 1U) {
        target.object = *authoring.value().component_object;
        target.component = authoring.value().faces.front();
    } else if (authoring.value().selection_mode == editor::SelectionMode::vertex &&
        authoring.value().component_object.has_value() &&
        authoring.value().vertices.size() == 1U) {
        target.object = *authoring.value().component_object;
        target.component = authoring.value().vertices.front();
    } else if (authoring.value().selection_mode == editor::SelectionMode::edge &&
        authoring.value().component_object.has_value() &&
        authoring.value().edges.size() == 1U) {
        target.object = *authoring.value().component_object;
        target.component = authoring.value().edges.front();
    } else {
        return core::Result<void>::failure(invalid_state(
            "capture one selected object, face, vertex, or edge for each agent plan step"));
    }

    agent::AgentPlanStep step{
        "step-" + std::to_string(agent_plan_draft_.size() + 1U),
        std::move(target),
        std::move(intent),
        std::move(dependencies)};
    if (auto result = step.validate(); !result) {
        return core::Result<void>::failure(result.error());
    }
    if (!agent_plan_base_revision_.has_value()) {
        agent_plan_base_revision_ = snapshot.project_revision;
    }
    agent_plan_draft_.push_back(std::move(step));
    return core::Result<void>::success();
}

core::Result<void> UiController::compile_agent_goal_sequence(std::string goal) {
    auto named_target_resolution = std::exchange(
        agent_named_target_resolution_, std::nullopt);
    if (agent_named_target_clarification_.has_value() &&
        !named_target_resolution.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "resolve or clear the pending exact-name target clarification first"));
    }
    if (named_target_resolution.has_value() &&
        named_target_resolution->pending.goal != goal) {
        return core::Result<void>::failure(stale(
            "the goal changed while an exact-name target choice was pending"));
    }
    if (agent_checkpoint_pending_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "a loaded checkpoint plan cannot be replaced; resume or clear it first"));
    }
    if (agent_task_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "clear the current AgentTask before compiling a new objective"));
    }
    if (!agent_plan_draft_.empty()) {
        return core::Result<void>::failure(invalid_state(
            "clear the captured plan before compiling a goal sequence"));
    }
    if (std::any_of(agent_clarifications_draft_.begin(),
            agent_clarifications_draft_.end(), [](const auto& question) {
                return question.human_receipt.has_value();
            })) {
        return core::Result<void>::failure(invalid_state(
            "clear answered clarifications before compiling a different objective"));
    }

    const auto parsed_goal = agent::parse_agent_goal(goal);
    if (!parsed_goal) return core::Result<void>::failure(parsed_goal.error());

    const auto source_snapshot = session_.snapshot();
    if (named_target_resolution.has_value() &&
        (source_snapshot.project_generation !=
                named_target_resolution->pending.source_generation ||
            source_snapshot.project_revision !=
                named_target_resolution->pending.source_revision)) {
        return core::Result<void>::failure(stale(
            "the source project changed while an exact-name target choice was pending"));
    }
    if (agent_plan_base_revision_.has_value() &&
        *agent_plan_base_revision_ != source_snapshot.project_revision) {
        return core::Result<void>::failure(stale(
            "project changed after the current objective draft was captured"));
    }
    const auto authoring = session_.authoring_context();
    if (!authoring) return core::Result<void>::failure(authoring.error());
    if (authoring.value().project_revision != source_snapshot.project_revision) {
        return core::Result<void>::failure(stale(
            "project changed while the objective target was being captured"));
    }

    std::vector<agent::TargetRef> targets;
    std::vector<agent::SceneNamedObjectFact> named_target_candidates;
    std::optional<scene::ObjectId> selected_named_target;
    const bool object_selection =
        authoring.value().selection_mode == editor::SelectionMode::object;
    const bool named_target = parsed_goal.value().exact_object_name.has_value();
    const bool nearest_spatial_target = parsed_goal.value().nearest_object_scope.has_value();
    const bool condition_tag_target = parsed_goal.value().condition_tag_scope.has_value();
    const bool selected_subtree_target =
        parsed_goal.value().selected_object_subtree_scope;
    std::vector<scene::ObjectId> selected_hierarchy_scope;
    if (selected_subtree_target) {
        if (authoring.value().selection_mode != editor::SelectionMode::object ||
            authoring.value().objects.size() != 1U) {
            return core::Result<void>::failure(invalid_state(
                "selected-subtree scope requires exactly one selected root object"));
        }
        if (source_snapshot.objects.empty() || source_snapshot.objects.size() > 512U) {
            return core::Result<void>::failure(invalid_state(
                "selected-subtree resolution requires a project with 1 to 512 objects"));
        }
        const scene::ObjectId root = authoring.value().objects.front();
        const auto root_object = std::find_if(source_snapshot.objects.begin(),
            source_snapshot.objects.end(), [root](const auto& object) {
                return object.object.id == root;
            });
        if (root_object == source_snapshot.objects.end()) {
            return core::Result<void>::failure(stale(
                "selected hierarchy root no longer exists in the source project"));
        }
        if (root_object->object.parent.has_value() || root_object->object.locked) {
            return core::Result<void>::failure(invalid_state(
                "selected-subtree scope requires one unlocked root object"));
        }
        selected_hierarchy_scope.push_back(root);
        std::set<scene::ObjectId> visited{root};
        for (std::size_t cursor = 0U; cursor < selected_hierarchy_scope.size(); ++cursor) {
            for (const auto& object : source_snapshot.objects) {
                if (object.object.parent != selected_hierarchy_scope[cursor]) continue;
                if (!visited.insert(object.object.id).second) {
                    return core::Result<void>::failure(validation(
                        "source object hierarchy contains a cycle or duplicate descendant"));
                }
                if (object.object.locked) {
                    return core::Result<void>::failure(invalid_state(
                        "selected-subtree scope contains a locked descendant; no object was omitted"));
                }
                selected_hierarchy_scope.push_back(object.object.id);
                if (selected_hierarchy_scope.size() > 512U) {
                    return core::Result<void>::failure(invalid_state(
                        "selected-subtree scope exceeds the 512-object resolution limit"));
                }
            }
        }
        std::sort(selected_hierarchy_scope.begin(), selected_hierarchy_scope.end());
    }
    if (named_target) {
        constexpr std::size_t kMaxNamedTargetQueryScope = 512U;
        if (source_snapshot.objects.empty() ||
            source_snapshot.objects.size() > kMaxNamedTargetQueryScope) {
            return core::Result<void>::failure(invalid_state(
                "exact-name target resolution requires a project with 1 to 512 objects"));
        }
        std::vector<scene::ObjectId> allowed_scope;
        allowed_scope.reserve(source_snapshot.objects.size());
        for (const auto& object : source_snapshot.objects) {
            allowed_scope.push_back(object.object.id);
        }
        std::sort(allowed_scope.begin(), allowed_scope.end());
        if (std::adjacent_find(allowed_scope.begin(), allowed_scope.end()) !=
            allowed_scope.end()) {
            return core::Result<void>::failure(validation(
                "source project contains duplicate object identities"));
        }
        agent::SceneQueryBudget query_budget;
        const auto query = agent::SceneQuery::execute(session_,
            agent::SceneQueryRequest{
                agent::ObjectsByStableNameQuery{
                    *parsed_goal.value().exact_object_name},
                512U},
            query_budget, allowed_scope, source_snapshot.project_revision);
        if (!query) {
            return core::Result<void>::failure(query.error().with_context(
                "resolving the explicit exact-name goal target"));
        }
        if (query.value().source_revision != source_snapshot.project_revision ||
            query.value().truncated || !query.value().diagnostics.empty()) {
            return core::Result<void>::failure(stale(
                "exact-name target query is stale or incomplete"));
        }
        if (query.value().rows.empty()) {
            return core::Result<void>::failure(invalid_state(
                "the exact-name goal target was not found in the current project"));
        }
        named_target_candidates.reserve(query.value().rows.size());
        for (const auto& row : query.value().rows) {
            const auto* fact = std::get_if<agent::SceneNamedObjectFact>(&row);
            if (fact == nullptr ||
                fact->stable_name != *parsed_goal.value().exact_object_name) {
                return core::Result<void>::failure(validation(
                    "exact-name target query returned an unexpected fact"));
            }
            named_target_candidates.push_back(*fact);
        }
        std::sort(named_target_candidates.begin(), named_target_candidates.end(),
            [](const auto& left, const auto& right) {
                return left.object < right.object;
            });
        std::vector<scene::ObjectId> named_target_objects;
        named_target_objects.reserve(named_target_candidates.size());
        for (const auto& candidate : named_target_candidates) {
            const auto object = std::find_if(source_snapshot.objects.begin(),
                source_snapshot.objects.end(), [&candidate](const auto& value) {
                    return value.object.id == candidate.object;
                });
            if (object == source_snapshot.objects.end() ||
                object->object.name != *parsed_goal.value().exact_object_name) {
                return core::Result<void>::failure(stale(
                    "an exact-name candidate changed after the source snapshot was captured"));
            }
            if (object->object.parent.has_value() || object->object.locked) {
                return core::Result<void>::failure(invalid_state(
                    "exact-name target choices must all be unlocked root objects"));
            }
            named_target_objects.push_back(candidate.object);
        }
        if (std::adjacent_find(named_target_objects.begin(),
                named_target_objects.end()) != named_target_objects.end()) {
            return core::Result<void>::failure(validation(
                "exact-name target query returned duplicate object identities"));
        }
        if (named_target_resolution.has_value()) {
            const auto& pending = named_target_resolution->pending;
            std::vector<scene::ObjectId> expected_objects;
            expected_objects.reserve(pending.candidates.size());
            for (const auto& candidate : pending.candidates) {
                expected_objects.push_back(candidate.object);
            }
            if (pending.exact_name != *parsed_goal.value().exact_object_name ||
                named_target_objects != expected_objects ||
                named_target_resolution->selected_candidate_id.empty() ||
                std::none_of(pending.candidates.begin(), pending.candidates.end(),
                    [&named_target_resolution](const auto& candidate) {
                        return candidate.id == named_target_resolution->selected_candidate_id &&
                            candidate.object == named_target_resolution->selected_object;
                    }) ||
                !std::binary_search(named_target_objects.begin(), named_target_objects.end(),
                    named_target_resolution->selected_object)) {
                return core::Result<void>::failure(stale(
                    "the exact-name candidate set changed before the human choice was applied"));
            }
            selected_named_target = named_target_resolution->selected_object;
        } else if (named_target_candidates.size() == 1U) {
            selected_named_target = named_target_candidates.front().object;
        } else {
            constexpr std::size_t kMaxNamedTargetChoices = 16U;
            if (named_target_candidates.size() > kMaxNamedTargetChoices) {
                return core::Result<void>::failure(invalid_state(
                    "the exact-name target has more than 16 matches; narrow the name before compiling"));
            }
            PendingAgentNamedTargetClarification pending;
            pending.goal = goal;
            pending.exact_name = *parsed_goal.value().exact_object_name;
            pending.prompt = "Which object named \"" + pending.exact_name +
                "\" should this goal target?";
            pending.rationale =
                "Multiple unlocked root objects share this exact name. Choose one explicitly; "
                "the other object identities remain read-only alternatives.";
            pending.source_revision = source_snapshot.project_revision;
            pending.source_generation = source_snapshot.project_generation;
            pending.candidates.reserve(named_target_candidates.size());
            for (std::size_t index = 0U; index < named_target_candidates.size(); ++index) {
                const auto& candidate = named_target_candidates[index];
                pending.candidates.push_back(AgentNamedTargetCandidate{
                    "target-choice-" + std::to_string(index + 1U),
                    pending.exact_name + " (object #" +
                        std::to_string(candidate.object.value) + ")",
                    candidate.object});
            }
            agent_goal_ = goal;
            agent_named_target_clarification_ = std::move(pending);
            return core::Result<void>::success();
        }
        const auto object = std::find_if(source_snapshot.objects.begin(),
            source_snapshot.objects.end(), [selected_named_target](const auto& value) {
                return value.object.id == *selected_named_target;
            });
        if (object == source_snapshot.objects.end() ||
            object->object.name != *parsed_goal.value().exact_object_name) {
            return core::Result<void>::failure(stale(
                "the exact-name target changed after the source snapshot was captured"));
        }
        if (object->object.parent.has_value() || object->object.locked) {
            return core::Result<void>::failure(invalid_state(
                "exact-name goal targets must be unlocked root objects"));
        }
        targets.push_back(agent::TargetRef{*selected_named_target, std::monostate{}});
    } else if (nearest_spatial_target) {
        constexpr std::size_t kMaxSpatialTargetQueryScope = 512U;
        if (source_snapshot.objects.empty() ||
            source_snapshot.objects.size() > kMaxSpatialTargetQueryScope) {
            return core::Result<void>::failure(invalid_state(
                "nearest-object target resolution requires a project with 1 to 512 objects"));
        }
        std::vector<scene::ObjectId> allowed_scope;
        allowed_scope.reserve(source_snapshot.objects.size());
        for (const auto& object : source_snapshot.objects) {
            allowed_scope.push_back(object.object.id);
        }
        std::sort(allowed_scope.begin(), allowed_scope.end());
        if (std::adjacent_find(allowed_scope.begin(), allowed_scope.end()) !=
            allowed_scope.end()) {
            return core::Result<void>::failure(validation(
                "source project contains duplicate object identities"));
        }

        agent::SceneQueryBudget query_budget;
        const auto& spatial_scope = *parsed_goal.value().nearest_object_scope;
        const auto anchor_query = agent::SceneQuery::execute(session_,
            agent::SceneQueryRequest{
                agent::ObjectsByStableNameQuery{spatial_scope.anchor_name},
                kMaxSpatialTargetQueryScope},
            query_budget, allowed_scope, source_snapshot.project_revision);
        if (!anchor_query) {
            return core::Result<void>::failure(anchor_query.error().with_context(
                "resolving the named anchor for nearest-object target resolution"));
        }
        if (anchor_query.value().source_revision != source_snapshot.project_revision ||
            anchor_query.value().truncated || !anchor_query.value().diagnostics.empty()) {
            return core::Result<void>::failure(stale(
                "nearest-object anchor query is stale or incomplete"));
        }
        if (anchor_query.value().rows.empty()) {
            return core::Result<void>::failure(invalid_state(
                "the nearest-object scope anchor was not found in the current project"));
        }
        if (anchor_query.value().rows.size() != 1U) {
            return core::Result<void>::failure(invalid_state(
                "nearest-object scope requires a uniquely named anchor"));
        }
        const auto* anchor_fact = std::get_if<agent::SceneNamedObjectFact>(
            &anchor_query.value().rows.front());
        if (anchor_fact == nullptr || anchor_fact->stable_name != spatial_scope.anchor_name) {
            return core::Result<void>::failure(validation(
                "nearest-object anchor query returned an unexpected fact"));
        }
        const auto anchor_object = std::find_if(source_snapshot.objects.begin(),
            source_snapshot.objects.end(), [anchor_fact](const auto& object) {
                return object.object.id == anchor_fact->object;
            });
        if (anchor_object == source_snapshot.objects.end() ||
            anchor_object->object.name != spatial_scope.anchor_name) {
            return core::Result<void>::failure(stale(
                "nearest-object anchor changed after the source snapshot was captured"));
        }
        const auto* anchor_instance = source_snapshot.viewport.scene.find(anchor_fact->object);
        if (anchor_instance == nullptr ||
            !anchor_instance->world_transform.translation.finite()) {
            return core::Result<void>::failure(stale(
                "nearest-object anchor has no current finite world origin"));
        }
        const auto spatial_query = agent::SceneQuery::execute(session_,
            agent::SceneQueryRequest{
                agent::ObjectsWithinDistanceQuery{
                    anchor_instance->world_transform.translation,
                    spatial_scope.radius_world_units},
                kMaxSpatialTargetQueryScope},
            query_budget, allowed_scope, source_snapshot.project_revision);
        if (!spatial_query) {
            return core::Result<void>::failure(spatial_query.error().with_context(
                "resolving the nearest object around the named anchor"));
        }
        if (spatial_query.value().source_revision != source_snapshot.project_revision ||
            spatial_query.value().truncated || !spatial_query.value().diagnostics.empty()) {
            return core::Result<void>::failure(stale(
                "nearest-object spatial query is stale or incomplete"));
        }
        constexpr double kDistanceTieTolerance = 1e-9;
        std::optional<agent::SceneSpatialObjectFact> nearest_candidate;
        bool nearest_is_ambiguous = false;
        for (const auto& row : spatial_query.value().rows) {
            const auto* fact = std::get_if<agent::SceneSpatialObjectFact>(&row);
            if (fact == nullptr || !fact->object || !fact->world_origin.finite() ||
                !std::isfinite(fact->distance) || fact->distance < 0.0 ||
                fact->distance > spatial_scope.radius_world_units) {
                return core::Result<void>::failure(validation(
                    "nearest-object spatial query returned an invalid fact"));
            }
            if (fact->object == anchor_fact->object) continue;
            if (!nearest_candidate.has_value() ||
                fact->distance < nearest_candidate->distance - kDistanceTieTolerance) {
                nearest_candidate = *fact;
                nearest_is_ambiguous = false;
            } else if (std::abs(fact->distance - nearest_candidate->distance) <=
                kDistanceTieTolerance) {
                nearest_is_ambiguous = true;
            }
        }
        if (!nearest_candidate.has_value()) {
            return core::Result<void>::failure(invalid_state(
                "no other object origin lies within the nearest-object target radius"));
        }
        if (nearest_is_ambiguous) {
            return core::Result<void>::failure(invalid_state(
                "nearest-object target is tied; use an exact name or select one object"));
        }
        const auto target_object = std::find_if(source_snapshot.objects.begin(),
            source_snapshot.objects.end(), [&nearest_candidate](const auto& object) {
                return object.object.id == nearest_candidate->object;
            });
        if (target_object == source_snapshot.objects.end()) {
            return core::Result<void>::failure(stale(
                "nearest-object target changed after the source snapshot was captured"));
        }
        if (target_object->object.parent.has_value() || target_object->object.locked) {
            return core::Result<void>::failure(invalid_state(
                "nearest-object target must be an unlocked root object; no farther object was substituted"));
        }
        targets.push_back(agent::TargetRef{nearest_candidate->object, std::monostate{}});
    } else if (condition_tag_target) {
        constexpr std::size_t kMaxConditionTagTargetQueryScope = 512U;
        if (source_snapshot.objects.empty() ||
            source_snapshot.objects.size() > kMaxConditionTagTargetQueryScope) {
            return core::Result<void>::failure(invalid_state(
                "CONDITION tag target resolution requires a project with 1 to 512 objects"));
        }
        std::vector<scene::ObjectId> allowed_scope;
        allowed_scope.reserve(source_snapshot.objects.size());
        for (const auto& object : source_snapshot.objects) {
            allowed_scope.push_back(object.object.id);
        }
        std::sort(allowed_scope.begin(), allowed_scope.end());
        if (std::adjacent_find(allowed_scope.begin(), allowed_scope.end()) !=
            allowed_scope.end()) {
            return core::Result<void>::failure(validation(
                "source project contains duplicate object identities"));
        }

        agent::SceneQueryBudget query_budget;
        const auto query = agent::SceneQuery::execute(session_,
            agent::SceneQueryRequest{
                agent::ConditionAssetsByTagQuery{
                    *parsed_goal.value().condition_tag_scope},
                kMaxConditionTagTargetQueryScope},
            query_budget, allowed_scope, source_snapshot.project_revision);
        if (!query) {
            return core::Result<void>::failure(query.error().with_context(
                "resolving the explicit CONDITION tag goal scope"));
        }
        if (query.value().source_revision != source_snapshot.project_revision ||
            query.value().truncated || !query.value().diagnostics.empty()) {
            return core::Result<void>::failure(stale(
                "CONDITION tag target query is stale, incomplete, or unavailable"));
        }
        if (query.value().rows.empty()) {
            return core::Result<void>::failure(invalid_state(
                "the CONDITION tag goal scope matched no current project objects"));
        }

        std::set<scene::ObjectId> condition_targets;
        std::set<std::uint64_t> seen_assets;
        for (const auto& row : query.value().rows) {
            const auto* fact = std::get_if<agent::ConditionAssetTagFact>(&row);
            if (fact == nullptr || fact->asset == 0U || !fact->authored_object ||
                fact->source_id == 0U || fact->source_revision.empty() ||
                !seen_assets.insert(fact->asset).second ||
                !std::binary_search(allowed_scope.begin(), allowed_scope.end(),
                    fact->authored_object)) {
                return core::Result<void>::failure(validation(
                    "CONDITION tag query returned a malformed or out-of-scope fact"));
            }
            if (!fact->source_current || !fact->source_reviewed) {
                return core::Result<void>::failure(stale(
                    "CONDITION tag scope requires current, reviewed source evidence"));
            }
            if (!fact->protected_features.empty()) {
                return core::Result<void>::failure(invalid_state(
                    "CONDITION tag target has protected features without a feature-level preservation constraint"));
            }
            condition_targets.insert(fact->authored_object);
        }
        constexpr std::size_t kMaxConditionTagTargets = 16U;
        if (condition_targets.empty() ||
            condition_targets.size() > kMaxConditionTagTargets) {
            return core::Result<void>::failure(invalid_state(
                "CONDITION tag scope must resolve to 1 to 16 unique objects"));
        }
        for (const auto object_id : condition_targets) {
            const auto object = std::find_if(source_snapshot.objects.begin(),
                source_snapshot.objects.end(), [object_id](const auto& value) {
                    return value.object.id == object_id;
                });
            if (object == source_snapshot.objects.end()) {
                return core::Result<void>::failure(stale(
                    "a CONDITION tag target no longer exists in the source project"));
            }
            if (object->object.parent.has_value() || object->object.locked) {
                return core::Result<void>::failure(invalid_state(
                    "CONDITION tag targets must be unlocked root objects; no alternate target was substituted"));
            }
            targets.push_back(agent::TargetRef{object_id, std::monostate{}});
        }
    } else if (object_selection && !authoring.value().objects.empty()) {
        constexpr std::size_t kMaxSelectedObjectTargets = 16U;
        if (authoring.value().objects.size() > kMaxSelectedObjectTargets) {
            return core::Result<void>::failure(invalid_state(
                "goal compilation supports at most 16 explicitly selected root objects"));
        }
        auto selected_objects = authoring.value().objects;
        std::sort(selected_objects.begin(), selected_objects.end());
        for (const auto object_id : selected_objects) {
            const auto object = std::find_if(source_snapshot.objects.begin(),
                source_snapshot.objects.end(), [object_id](const auto& value) {
                    return value.object.id == object_id;
                });
            if (object == source_snapshot.objects.end()) {
                return core::Result<void>::failure(stale(
                    "a selected goal target no longer exists in the source project"));
            }
            if (object->object.parent.has_value() || object->object.locked) {
                return core::Result<void>::failure(invalid_state(
                    "goal compilation requires unlocked root-object targets"));
            }
            targets.push_back(agent::TargetRef{object_id, std::monostate{}});
        }
    } else if (authoring.value().selection_mode == editor::SelectionMode::face &&
        authoring.value().component_object.has_value() &&
        authoring.value().faces.size() == 1U) {
        targets.push_back(agent::TargetRef{
            *authoring.value().component_object, authoring.value().faces.front()});
    } else if (authoring.value().selection_mode == editor::SelectionMode::vertex &&
        authoring.value().component_object.has_value() &&
        authoring.value().vertices.size() == 1U) {
        targets.push_back(agent::TargetRef{
            *authoring.value().component_object, authoring.value().vertices.front()});
    } else {
        return core::Result<void>::failure(invalid_state(
            "select one or more root objects, or exactly one face or vertex, before compiling the goal"));
    }
    for (const auto& target : targets) {
        if (auto valid = target.validate(); !valid) return valid;
    }

    const auto commands = split_agent_goal_sequence(parsed_goal.value().commands);
    if (!commands) return core::Result<void>::failure(commands.error());
    constexpr std::size_t kMaxCompiledSteps = 16U;
    if (targets.empty() || commands.value().size() > kMaxCompiledSteps / targets.size()) {
        return core::Result<void>::failure(invalid_state(
            "expanded goal DAG exceeds the 16-step work budget"));
    }
    auto constraints = compile_objective_constraints(goal, agent_hard_constraints_draft_);
    if (!constraints) return core::Result<void>::failure(constraints.error());

    const std::uint32_t compile_effects =
        ai::effect_mask(ai::CapabilityEffect::geometry) |
        ai::effect_mask(ai::CapabilityEffect::topology) |
        ai::effect_mask(ai::CapabilityEffect::transform) |
        ai::effect_mask(ai::CapabilityEffect::material) |
        ai::effect_mask(ai::CapabilityEffect::uv);
    std::vector<agent::AgentPlanStep> steps;
    steps.reserve(commands.value().size() * targets.size());
    for (std::size_t target_index = 0U; target_index < targets.size(); ++target_index) {
        auto target_authoring = authoring.value();
        if (named_target || condition_tag_target) {
            target_authoring.selection_mode = editor::SelectionMode::object;
            target_authoring.objects = {targets[target_index].object};
            target_authoring.vertices.clear();
            target_authoring.edges.clear();
            target_authoring.faces.clear();
            target_authoring.component_object.reset();
            target_authoring.component_mesh_revision.reset();
        } else if (object_selection) {
            target_authoring.objects = {targets[target_index].object};
        }
        if (auto valid = target_authoring.validate(); !valid) {
            return core::Result<void>::failure(valid.error().with_context(
                "validating selected goal target"));
        }
        const auto compile_context = make_ai_context(
            source_snapshot, target_authoring, compile_effects);
        std::optional<std::string> previous_step_id;
        for (std::size_t command_index = 0U;
             command_index < commands.value().size(); ++command_index) {
            const auto proposal = native_planner_.propose(
                commands.value()[command_index], compile_context);
            if (!proposal) {
                return core::Result<void>::failure(proposal.error().with_context(
                    "compiling target " + std::to_string(target_index + 1U) +
                    ", objective step " + std::to_string(command_index + 1U)));
            }
            if (selected_subtree_target &&
                proposal.value().preview_kind != editor::PreviewKind::object_translation_delta) {
                return core::Result<void>::failure(invalid_state(
                    "selected-subtree scope currently supports root-object translation commands only"));
            }
            if (proposal.value().base_revision != source_snapshot.project_revision ||
                proposal.value().context != target_authoring) {
                return core::Result<void>::failure(stale(
                    "source revision or selection changed while compiling the goal DAG"));
            }
            const std::string step_id = targets.size() == 1U
                ? "step-" + std::to_string(command_index + 1U)
                : "target-" + std::to_string(target_index + 1U) + "-step-" +
                    std::to_string(command_index + 1U);
            std::vector<std::string> dependencies;
            if (previous_step_id.has_value()) dependencies.push_back(*previous_step_id);
            steps.push_back(agent::AgentPlanStep{
                step_id, targets[target_index], commands.value()[command_index],
                std::move(dependencies)});
            previous_step_id = step_id;
        }
    }

    std::vector<scene::ObjectId> objective_scope;
    objective_scope.reserve(targets.size());
    for (const auto& target : targets) objective_scope.push_back(target.object);
    if (selected_subtree_target) objective_scope = selected_hierarchy_scope;

    const std::uint64_t task_sequence = next_agent_task_id_ ==
        std::numeric_limits<std::uint64_t>::max() ? 1U : next_agent_task_id_;
    const std::string task_id = agent_plan_id_.empty()
        ? "agent-task-" + std::to_string(task_sequence) : agent_plan_id_;
    auto clarifications = agent_clarifications_draft_;
    std::string named_target_question_id;
    if (named_target_resolution.has_value()) {
        const auto& pending = named_target_resolution->pending;
        agent::ClarificationQuestion question;
        question.id = "question-" + std::to_string(clarifications.size() + 1U);
        question.prompt = pending.prompt;
        question.rationale = pending.rationale;
        question.impacts = {agent::ClarificationImpact::object_scope};
        question.affected_objects = objective_scope;
        question.downstream_plan_branches = steps.size();
        question.requires_explicit_answer = true;
        question.candidates.reserve(pending.candidates.size());
        for (const auto& candidate : pending.candidates) {
            question.candidates.push_back(agent::ClarificationCandidate{
                candidate.id, candidate.label, {}, candidate.object});
        }
        named_target_question_id = question.id;
        clarifications.push_back(std::move(question));
    }

    agent::AuthoringObjective objective{
        agent_objective_id_.empty() ? "agent-objective-draft" : agent_objective_id_,
        goal, source_snapshot.project_revision, std::move(objective_scope), {},
        std::move(constraints.value()), std::move(clarifications), agent_recipe_id_};
    agent::AgentPlan plan{
        named_target_resolution.has_value() ? task_id : "agent-plan-draft",
        std::move(objective), steps};
    if (named_target_resolution.has_value()) {
        if (auto answered = application::HumanApplicationAccess::answer_agent_clarification(
                plan, named_target_question_id,
                named_target_resolution->selected_candidate_id, std::nullopt); !answered) {
            return core::Result<void>::failure(answered.error().with_context(
                "recording the explicit exact-name target choice"));
        }
    }
    if (auto valid = plan.validate(); !valid) {
        return core::Result<void>::failure(valid.error().with_context(
            "validating the compiled objective plan"));
    }
    const auto final_authoring = session_.authoring_context();
    const auto final_snapshot = session_.snapshot();
    if (final_snapshot.project_revision != source_snapshot.project_revision ||
        final_snapshot.project_generation != source_snapshot.project_generation ||
        !final_authoring || final_authoring.value() != authoring.value()) {
        return core::Result<void>::failure(stale(
            "source revision or selection changed before the compiled plan was installed"));
    }

    agent_plan_base_revision_ = source_snapshot.project_revision;
    agent_plan_draft_ = std::move(steps);
    agent_clarifications_draft_ = std::move(plan.objective.clarifications);
    agent_goal_ = std::move(goal);
    if (agent_objective_id_.empty()) agent_objective_id_ = "agent-objective-draft";
    if (named_target_resolution.has_value()) agent_plan_id_ = task_id;
    agent_condition_inventory_.reset();
    return core::Result<void>::success();
}

core::Result<void> UiController::resolve_agent_named_goal_target(
    std::string_view candidate_id) {
    if (!agent_named_target_clarification_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "there is no pending exact-name target clarification"));
    }
    const auto pending = *agent_named_target_clarification_;
    const auto candidate = std::find_if(pending.candidates.begin(), pending.candidates.end(),
        [candidate_id](const auto& value) { return value.id == candidate_id; });
    if (candidate == pending.candidates.end()) {
        return core::Result<void>::failure(invalid(
            "exact-name target choice does not match a displayed candidate"));
    }
    const auto current = session_.snapshot();
    if (current.project_generation != pending.source_generation ||
        current.project_revision != pending.source_revision) {
        agent_named_target_clarification_.reset();
        agent_named_target_resolution_.reset();
        agent_goal_.clear();
        return core::Result<void>::failure(stale(
            "the source project changed; compile the exact-name goal again"));
    }
    if (agent_task_.has_value() || !agent_plan_draft_.empty() ||
        agent_checkpoint_pending_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "the exact-name target choice cannot replace an active plan or checkpoint"));
    }

    agent_named_target_clarification_.reset();
    agent_named_target_resolution_ = AgentNamedTargetResolution{
        pending, candidate->id, candidate->object};
    auto compiled = compile_agent_goal_sequence(pending.goal);
    if (!compiled) {
        agent_named_target_resolution_.reset();
        const auto after = session_.snapshot();
        if (after.project_generation == pending.source_generation &&
            after.project_revision == pending.source_revision) {
            agent_goal_ = pending.goal;
            agent_named_target_clarification_ = pending;
        } else {
            agent_goal_.clear();
        }
    }
    return compiled;
}

core::Result<application::DispatchReceipt> UiController::set_project_authoring_standards(
    project::ProjectAuthoringStandards standards) {
    const auto source = session_.snapshot();
    return dispatch_with_category(
        application::SetProjectAuthoringStandardsAction{
            source.project_generation, source.project_revision, std::move(standards)},
        OperationCategory::committed_command);
}

core::Result<void> UiController::set_agent_recipe(std::string recipe_id) {
    if (agent_named_target_clarification_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "resolve or clear the exact-name target clarification before changing the recipe"));
    }
    if (agent_checkpoint_pending_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "a loaded checkpoint recipe cannot be edited; resume or clear it first"));
    }
    if (!recipe_id.empty() && agent::find_agent_recipe(recipe_id) == nullptr) {
        return core::Result<void>::failure(invalid_state(
            "selected agent recipe is not registered"));
    }
    if (recipe_id == agent_recipe_id_) return core::Result<void>::success();
    if (std::any_of(agent_clarifications_draft_.begin(),
            agent_clarifications_draft_.end(), [](const auto& question) {
                return question.human_receipt.has_value();
            })) {
        return core::Result<void>::failure(invalid_state(
            "clear and re-answer clarifications before changing the objective recipe"));
    }
    if (agent_task_.has_value()) {
        const auto status = agent_task_->snapshot().status;
        if (status != agent::TaskStatus::accepted && status != agent::TaskStatus::rejected) {
            return core::Result<void>::failure(invalid_state(
                "the recipe is locked while a speculative task is active"));
        }
        agent_task_.reset();
        agent_condition_inventory_.reset();
        agent_plan_draft_.clear();
        agent_hard_constraints_draft_.clear();
        agent_clarifications_draft_.clear();
        agent_plan_base_revision_.reset();
        agent_goal_.clear();
        agent_plan_id_.clear();
        agent_objective_id_.clear();
        agent_repair_mode_ = false;
    }
    agent_recipe_id_ = std::move(recipe_id);
    return core::Result<void>::success();
}

core::Result<void> UiController::set_agent_hard_constraints(
    std::vector<agent::HardConstraint> constraints) {
    if (agent_named_target_clarification_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "resolve or clear the exact-name target clarification before changing constraints"));
    }
    if (agent_checkpoint_pending_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "a loaded checkpoint objective cannot be edited; resume or clear it first"));
    }
    if (agent_task_.has_value()) {
        const auto status = agent_task_->snapshot().status;
        if (status != agent::TaskStatus::accepted && status != agent::TaskStatus::rejected) {
            return core::Result<void>::failure(invalid_state(
                "objective constraints are locked while a speculative task is active"));
        }
        agent_task_.reset();
        agent_condition_inventory_.reset();
        agent_plan_draft_.clear();
        agent_hard_constraints_draft_.clear();
        agent_clarifications_draft_.clear();
        agent_plan_base_revision_.reset();
        agent_goal_.clear();
        agent_plan_id_.clear();
        agent_objective_id_.clear();
        agent_repair_mode_ = false;
    }
    if (agent_plan_draft_.empty() || !agent_plan_base_revision_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "capture at least one plan target before setting objective constraints"));
    }
    if (session_.snapshot().project_revision != *agent_plan_base_revision_) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "project changed after the first agent plan target was captured"));
    }
    if (std::any_of(agent_clarifications_draft_.begin(),
            agent_clarifications_draft_.end(), [](const auto& question) {
                return question.human_receipt.has_value();
            })) {
        return core::Result<void>::failure(invalid_state(
            "clear and re-answer clarifications before changing objective constraints"));
    }
    if (constraints.size() > 256U) {
        return core::Result<void>::failure(invalid_state(
            "objective exceeds the 256-constraint safety limit"));
    }

    std::vector<scene::ObjectId> scope;
    for (const auto& step : agent_plan_draft_) {
        if (std::find(scope.begin(), scope.end(), step.target.object) == scope.end()) {
            scope.push_back(step.target.object);
        }
    }
    std::set<std::string> constraint_ids;
    for (const auto& constraint : constraints) {
        if (auto result = constraint.validate(); !result) {
            return result;
        }
        if (!constraint_ids.insert(constraint.id).second) {
            return core::Result<void>::failure(invalid(
                "objective constraints contain a duplicate identity"));
        }
        if (constraint.object.has_value() &&
            std::find(scope.begin(), scope.end(), *constraint.object) == scope.end()) {
            return core::Result<void>::failure(invalid_state(
                "objective constraint target is outside the captured plan scope"));
        }
    }
    for (const auto& question : agent_clarifications_draft_) {
        if (auto result = question.validate(scope, constraints); !result) return result;
    }
    agent_hard_constraints_draft_ = std::move(constraints);
    return core::Result<void>::success();
}

core::Result<void> UiController::queue_agent_clarification(
    std::string prompt,
    agent::ClarificationImpact impact,
    std::vector<agent::ClarificationCandidate> candidates,
    std::string rationale) {
    if (agent_checkpoint_pending_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "a loaded checkpoint objective cannot be edited; resume or clear it first"));
    }
    if (agent_task_.has_value()) {
        const auto status = agent_task_->snapshot().status;
        if (status != agent::TaskStatus::accepted && status != agent::TaskStatus::rejected) {
            return core::Result<void>::failure(invalid_state(
                "accept or reject the current speculative task before editing its objective"));
        }
        agent_task_.reset();
        agent_condition_inventory_.reset();
        agent_plan_draft_.clear();
        agent_hard_constraints_draft_.clear();
        agent_clarifications_draft_.clear();
        agent_plan_base_revision_.reset();
        agent_goal_.clear();
        agent_plan_id_.clear();
        agent_objective_id_.clear();
        agent_repair_mode_ = false;
    }
    if (agent_plan_draft_.empty() || !agent_plan_base_revision_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "capture at least one plan target before adding an objective clarification"));
    }
    const auto snapshot = session_.snapshot();
    if (snapshot.project_revision != *agent_plan_base_revision_) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "project changed after the first agent plan target was captured"));
    }
    if (!agent_goal_.empty() || std::any_of(
            agent_clarifications_draft_.begin(), agent_clarifications_draft_.end(),
            [](const auto& question) { return question.human_receipt.has_value(); })) {
        return core::Result<void>::failure(invalid_state(
            "clarifications are fixed after the first human answer; clear and rebuild the objective"));
    }
    if (agent_clarifications_draft_.size() >= 128U) {
        return core::Result<void>::failure(invalid_state(
            "objective reached the 128-question safety limit"));
    }
    if (!candidates.empty() &&
        (candidates.size() < 2U || candidates.size() > 16U)) {
        return core::Result<void>::failure(invalid(
            "candidate clarification requires 2 to 16 choices"));
    }

    std::vector<scene::ObjectId> scope;
    for (const auto& step : agent_plan_draft_) {
        if (std::find(scope.begin(), scope.end(), step.target.object) == scope.end()) {
            scope.push_back(step.target.object);
        }
    }
    agent::ClarificationQuestion question;
    question.id = "question-" + std::to_string(agent_clarifications_draft_.size() + 1U);
    question.prompt = std::move(prompt);
    question.rationale = rationale.empty()
        ? "The operator requires an explicit answer before this plan may run."
        : std::move(rationale);
    question.impacts = {impact};
    question.affected_objects = std::move(scope);
    question.downstream_plan_branches = agent_plan_draft_.size();
    question.candidates = std::move(candidates);
    question.requires_explicit_answer = true;
    if (auto result = question.validate(question.affected_objects, {}); !result) {
        return result;
    }
    agent_clarifications_draft_.push_back(std::move(question));
    return core::Result<void>::success();
}

core::Result<void> UiController::answer_agent_clarification(
    std::string goal,
    std::string_view question_id,
    std::string answer) {
    return record_agent_clarification_answer(
        std::move(goal), question_id, std::nullopt, std::move(answer));
}

core::Result<void> UiController::choose_agent_clarification_candidate(
    std::string goal,
    std::string_view question_id,
    std::string candidate_id) {
    return record_agent_clarification_answer(
        std::move(goal), question_id, std::move(candidate_id), std::nullopt);
}

core::Result<void> UiController::record_agent_clarification_answer(
    std::string goal,
    std::string_view question_id,
    std::optional<std::string> candidate_id,
    std::optional<std::string> freeform_answer) {
    if (agent_task_.has_value() &&
        (!agent_repair_mode_ ||
         agent_task_->snapshot().status != agent::TaskStatus::blocked)) {
        return core::Result<void>::failure(invalid_state(
            "clarification answers can be changed only while reviewing a blocked-plan repair"));
    }
    if (agent_plan_draft_.empty() || !agent_plan_base_revision_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "capture at least one plan target before answering an objective clarification"));
    }
    if (session_.snapshot().project_revision != *agent_plan_base_revision_) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "project changed after the first agent plan target was captured"));
    }
    if (!agent_goal_.empty() && agent_goal_ != goal) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "goal changed after a human clarification was recorded; clear and answer again"));
    }
    auto constraints = compile_objective_constraints(goal, agent_hard_constraints_draft_);
    if (!constraints) {
        return core::Result<void>::failure(constraints.error());
    }
    std::vector<scene::ObjectId> scope;
    for (const auto& step : agent_plan_draft_) {
        if (std::find(scope.begin(), scope.end(), step.target.object) == scope.end()) {
            scope.push_back(step.target.object);
        }
    }
    const std::uint64_t task_sequence = next_agent_task_id_ ==
        std::numeric_limits<std::uint64_t>::max() ? 1U : next_agent_task_id_;
    const std::string task_id = agent_plan_id_.empty()
        ? "agent-task-" + std::to_string(task_sequence) : agent_plan_id_;
    const std::string objective_id = agent_objective_id_.empty()
        ? task_id : agent_objective_id_;
    agent::AuthoringObjective objective{
        objective_id, std::move(goal),
        *agent_plan_base_revision_, std::move(scope), {},
        std::move(constraints.value()), agent_clarifications_draft_, agent_recipe_id_};
    agent::AgentPlan plan{task_id, std::move(objective), agent_plan_draft_};
    const auto answered = application::HumanApplicationAccess::answer_agent_clarification(
        plan, question_id, std::move(candidate_id), std::move(freeform_answer));
    if (!answered) return answered;
    agent_goal_ = plan.objective.goal;
    agent_clarifications_draft_ = std::move(plan.objective.clarifications);
    return core::Result<void>::success();
}

core::Result<agent::AgentTaskSnapshot> UiController::prepare_agent_plan(
    std::string goal,
    std::optional<agent::AgentWorkEnvelope> requested_envelope) {
    if (agent_named_target_clarification_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "resolve or clear the pending exact-name target clarification before preparing a task"));
    }
    if (agent_checkpoint_pending_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "resume the loaded checkpoint through its revalidation boundary"));
    }
    if (agent_plan_draft_.empty() || !agent_plan_base_revision_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "capture at least one selected object, face, or vertex before running an agent plan"));
    }
    if (agent_task_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "a speculative task is already active"));
    }
    const auto snapshot = session_.snapshot();
    if (snapshot.project_revision != *agent_plan_base_revision_) {
        return core::Result<agent::AgentTaskSnapshot>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "agent plan targets were captured against an older project revision"));
    }
    if (!agent_goal_.empty() && agent_goal_ != goal) {
        return core::Result<agent::AgentTaskSnapshot>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "goal changed after a human clarification was recorded; clear and answer again"));
    }
    auto constraints = compile_objective_constraints(goal, agent_hard_constraints_draft_);
    if (!constraints) {
        return core::Result<agent::AgentTaskSnapshot>::failure(constraints.error());
    }
    const std::uint64_t task_sequence = next_agent_task_id_ ==
        std::numeric_limits<std::uint64_t>::max() ? 1U : next_agent_task_id_;
    const std::string task_id = "agent-task-" + std::to_string(task_sequence);
    std::vector<scene::ObjectId> scope;
    for (const auto& step : agent_plan_draft_) {
        if (std::find(scope.begin(), scope.end(), step.target.object) == scope.end()) {
            scope.push_back(step.target.object);
        }
    }
    const bool permits_transform = requested_envelope.has_value() &&
        (requested_envelope->permitted_effects &
            agent::effect_mask(agent::Effect::transform)) != 0U &&
        std::any_of(agent_plan_draft_.begin(), agent_plan_draft_.end(),
            [](const auto& step) {
                return starts_with_agent_command_words(
                    step.intent, "translate", "object", "by");
            });
    if (permits_transform) {
        std::vector<scene::ObjectId> transform_roots;
        for (const auto& step : agent_plan_draft_) {
            if (starts_with_agent_command_words(
                    step.intent, "translate", "object", "by") &&
                std::holds_alternative<std::monostate>(step.target.component) &&
                std::find(transform_roots.begin(), transform_roots.end(),
                    step.target.object) == transform_roots.end()) {
                transform_roots.push_back(step.target.object);
            }
        }
        if (transform_roots.empty()) {
            return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
                "transform permission requires at least one captured object target"));
        }
        for (std::size_t cursor = 0U; cursor < transform_roots.size(); ++cursor) {
            const scene::ObjectId parent = transform_roots[cursor];
            for (const auto& object : snapshot.objects) {
                if (object.object.parent.has_value() && *object.object.parent == parent &&
                    std::find(scope.begin(), scope.end(), object.object.id) == scope.end()) {
                    scope.push_back(object.object.id);
                    transform_roots.push_back(object.object.id);
                }
            }
        }
    }
    if (requested_envelope.has_value() &&
        !requested_envelope->scope_objects.empty()) {
        auto requested_scope = requested_envelope->scope_objects;
        auto captured_scope = scope;
        std::sort(requested_scope.begin(), requested_scope.end());
        std::sort(captured_scope.begin(), captured_scope.end());
        if (requested_scope != captured_scope) {
            return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
                "requested work envelope scope must match the captured target subtree"));
        }
    }
    agent::AgentPlan plan{
        task_id,
        agent::AuthoringObjective{
            agent_objective_id_.empty() ? task_id : agent_objective_id_,
            std::move(goal), *agent_plan_base_revision_, scope, {},
            std::move(constraints.value()),
            agent_clarifications_draft_, agent_recipe_id_},
        agent_plan_draft_};
    const std::string task_goal = plan.objective.goal;
    agent::AgentWorkEnvelope envelope = requested_envelope.value_or(
        agent::AgentWorkEnvelope{});
    envelope.scope_objects = scope;
    envelope.max_commands = std::min<std::size_t>(envelope.max_commands, 16U);
    if (!requested_envelope.has_value()) envelope.max_objects_touched = scope.size();
    auto task = agent::AgentTask::begin(session_, std::move(plan), std::move(envelope));
    if (!task) {
        record_ui_problem(task.error().with_context("agent workbench plan"));
        return core::Result<agent::AgentTaskSnapshot>::failure(task.error());
    }
    next_agent_task_id_ = task_sequence == std::numeric_limits<std::uint64_t>::max()
        ? 1U : task_sequence + 1U;
    agent_goal_ = task_goal;
    agent_plan_id_ = task_id;
    if (agent_objective_id_.empty()) agent_objective_id_ = task_id;
    agent_repair_mode_ = false;
    agent_condition_inventory_.reset();
    agent_task_.emplace(std::move(task.value()));
    return core::Result<agent::AgentTaskSnapshot>::success(agent_task_->snapshot());
}

core::Result<agent::AgentTaskSnapshot> UiController::run_agent_plan(
    std::string goal,
    std::optional<agent::AgentWorkEnvelope> requested_envelope) {
    if (agent_task_.has_value()) {
        const auto task = agent_task_->snapshot();
        if (task.status != agent::TaskStatus::prepared) {
            return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
                "a speculative task is already active"));
        }
        if (goal != agent_goal_) {
            return core::Result<agent::AgentTaskSnapshot>::failure(stale(
                "prepared task goal changed; clear and prepare the objective again"));
        }
        if (requested_envelope.has_value()) {
            return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
                "the work envelope is locked after task preparation"));
        }
        return run_prepared_agent_plan();
    }
    auto prepared = prepare_agent_plan(std::move(goal), std::move(requested_envelope));
    if (!prepared) return prepared;
    return run_prepared_agent_plan();
}

core::Result<agent::AgentTaskSnapshot> UiController::run_prepared_agent_plan() {
    if (!agent_task_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "there is no prepared speculative agent task to run"));
    }
    const auto task = agent_task_->snapshot();
    if (task.status != agent::TaskStatus::prepared) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "only a prepared agent task can start execution"));
    }
    if (session_.snapshot().project_revision != task.base_revision) {
        return core::Result<agent::AgentTaskSnapshot>::failure(stale(
            "project changed after task preparation; discard and prepare against the current revision"));
    }
    auto result = agent_task_->run();
    if (!result) {
        record_ui_problem(result.error().with_context("agent workbench execution"));
        return result;
    }
    return result;
}

core::Result<agent::SceneQueryResult> UiController::query_agent_condition_inventory() {
    core::Result<agent::SceneQueryResult> queried =
        core::Result<agent::SceneQueryResult>::failure(invalid_state(
            "CONDITION inventory query was not initialized"));
    const std::optional<agent::AgentTaskSnapshot> current_task =
        agent_task_.has_value()
            ? std::optional<agent::AgentTaskSnapshot>(agent_task_->snapshot())
            : std::nullopt;
    const bool active_task = current_task.has_value() &&
        current_task->status != agent::TaskStatus::accepted &&
        current_task->status != agent::TaskStatus::rejected;
    if (active_task) {
        agent_condition_inventory_scope_ = current_task->scope_objects;
        queried = agent::SceneQuery::execute(*agent_task_, {
            agent::ConditionAssetInventoryQuery{std::nullopt}, 512U});
    } else {
        const auto source_snapshot = session_.snapshot();
        agent_condition_inventory_scope_ = source_snapshot.selection.objects;
        if (source_snapshot.selection.component_object.has_value() &&
            std::find(agent_condition_inventory_scope_.begin(),
                agent_condition_inventory_scope_.end(),
                *source_snapshot.selection.component_object) ==
                agent_condition_inventory_scope_.end()) {
            agent_condition_inventory_scope_.push_back(
                *source_snapshot.selection.component_object);
        }
        std::sort(agent_condition_inventory_scope_.begin(),
            agent_condition_inventory_scope_.end());
        agent_condition_inventory_scope_.erase(std::unique(
            agent_condition_inventory_scope_.begin(),
            agent_condition_inventory_scope_.end()),
            agent_condition_inventory_scope_.end());
        if (agent_condition_inventory_scope_.empty()) {
            return core::Result<agent::SceneQueryResult>::failure(invalid_state(
                "select one or more objects before inspecting CONDITION inventory"));
        }
        if (!agent_condition_inventory_query_revision_.has_value() ||
            *agent_condition_inventory_query_revision_ !=
                source_snapshot.project_revision) {
            agent_condition_inventory_query_budget_ = {};
            agent_condition_inventory_query_revision_ =
                source_snapshot.project_revision;
        }
        queried = agent::SceneQuery::execute(session_, {
            agent::ConditionAssetInventoryQuery{std::nullopt}, 512U},
            agent_condition_inventory_query_budget_,
            agent_condition_inventory_scope_, source_snapshot.project_revision);
    }
    if (!queried) {
        record_ui_problem(queried.error().with_context(
            "agent CONDITION inventory query"));
        return core::Result<agent::SceneQueryResult>::failure(queried.error());
    }
    agent_condition_inventory_ = queried.value();
    return queried;
}

core::Result<void> UiController::revise_agent_plan_step(
    agent::AgentPlanStep revised_step) {
    if (!agent_task_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "there is no speculative task to revise for repair"));
    }
    const auto task_snapshot = agent_task_->snapshot();
    const bool failed_required_gate = std::any_of(
        task_snapshot.gates.begin(), task_snapshot.gates.end(),
        [](const auto& gate) { return gate.required && !gate.passed; });
    if (task_snapshot.status != agent::TaskStatus::blocked &&
        !(task_snapshot.status == agent::TaskStatus::review && failed_required_gate)) {
        return core::Result<void>::failure(invalid_state(
            "repair requires a blocked task or a review whose required gate failed"));
    }
    if (task_snapshot.repair_attempts_remaining == 0U) {
        return core::Result<void>::failure(invalid_state(
            "the task repair-attempt budget is exhausted"));
    }
    if (auto valid = revised_step.validate(); !valid) return valid;
    const auto existing = std::find_if(agent_plan_draft_.begin(), agent_plan_draft_.end(),
        [&revised_step](const agent::AgentPlanStep& step) {
            return step.id == revised_step.id;
        });
    if (existing == agent_plan_draft_.end()) {
        return core::Result<void>::failure(invalid(
            "repair can revise only an existing plan step"));
    }
    if (existing->target.object != revised_step.target.object) {
        return core::Result<void>::failure(invalid_state(
            "repair cannot expand the target object scope"));
    }
    if (existing->intent == revised_step.intent &&
        existing->target.component == revised_step.target.component &&
        existing->dependencies == revised_step.dependencies) {
        return core::Result<void>::failure(invalid(
            "repair revision must change the step intent, component, or dependencies"));
    }
    *existing = std::move(revised_step);
    agent_repair_mode_ = true;
    const std::uint64_t task_sequence = next_agent_task_id_ ==
        std::numeric_limits<std::uint64_t>::max() ? 1U : next_agent_task_id_;
    agent_plan_id_ = "agent-task-" + std::to_string(task_sequence);
    for (auto& question : agent_clarifications_draft_) {
        question.selected_candidate_id.reset();
        question.freeform_answer.reset();
        question.human_receipt.reset();
    }
    return core::Result<void>::success();
}

core::Result<agent::AgentTaskSnapshot> UiController::repair_agent_plan(
    std::string justification) {
    if (!agent_task_.has_value() || !agent_repair_mode_) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "revise a failed plan step before requesting bounded repair"));
    }
    const auto task_snapshot = agent_task_->snapshot();
    const bool failed_required_gate = std::any_of(
        task_snapshot.gates.begin(), task_snapshot.gates.end(),
        [](const auto& gate) { return gate.required && !gate.passed; });
    if (task_snapshot.status != agent::TaskStatus::blocked &&
        !(task_snapshot.status == agent::TaskStatus::review && failed_required_gate)) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "repair requires a blocked task or a review whose required gate failed"));
    }
    if (!agent_plan_base_revision_.has_value() ||
        session_.snapshot().project_revision != *agent_plan_base_revision_) {
        return core::Result<agent::AgentTaskSnapshot>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "repair cannot use a source project that changed after the failed task"));
    }
    const std::uint64_t task_sequence = next_agent_task_id_ ==
        std::numeric_limits<std::uint64_t>::max() ? 1U : next_agent_task_id_;
    const std::string task_id = "agent-task-" + std::to_string(task_sequence);
    if (agent_plan_id_ != task_id) {
        return core::Result<agent::AgentTaskSnapshot>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "repair plan identity changed while its operator review was open"));
    }
    std::vector<scene::ObjectId> scope;
    for (const auto& step : agent_plan_draft_) {
        if (std::find(scope.begin(), scope.end(), step.target.object) == scope.end()) {
            scope.push_back(step.target.object);
        }
    }
    const auto previous = agent_task_->snapshot();
    agent::AgentPlan revised_plan{
        task_id,
        agent::AuthoringObjective{
            agent_objective_id_, agent_goal_, *agent_plan_base_revision_, scope, {},
            previous.hard_constraints, agent_clarifications_draft_, agent_recipe_id_},
        agent_plan_draft_};
    agent::AgentWorkEnvelope envelope;
    envelope.scope_objects = scope;
    envelope.max_commands = 16U;
    envelope.max_objects_touched = std::max<std::size_t>(scope.size(), 1U);
    auto repaired = agent::AgentTask::repair(
        session_, *agent_task_, std::move(revised_plan), std::move(envelope),
        justification);
    if (!repaired) {
        record_ui_problem(repaired.error().with_context("agent plan repair"));
        return core::Result<agent::AgentTaskSnapshot>::failure(repaired.error());
    }
    agent_task_.reset();
    agent_condition_inventory_.reset();
    agent_task_.emplace(std::move(repaired.value()));
    next_agent_task_id_ = task_sequence == std::numeric_limits<std::uint64_t>::max()
        ? 1U : task_sequence + 1U;
    agent_plan_id_ = task_id;
    agent_repair_mode_ = false;
    auto result = agent_task_->run();
    if (!result) {
        record_ui_problem(result.error().with_context("agent repair execution"));
        return result;
    }
    return result;
}

core::Result<void> UiController::save_agent_checkpoint(
    const std::filesystem::path& path) const {
    if (!agent_task_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "there is no agent task to checkpoint"));
    }
    return agent_task_->save_checkpoint(path);
}


core::Result<void> UiController::save_agent_demonstration(
    const std::filesystem::path& path) const {
    if (!agent_task_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "there is no agent task to record as a demonstration"));
    }
    const auto demonstration = agent_task_->create_demonstration();
    if (!demonstration) {
        return core::Result<void>::failure(demonstration.error());
    }
    return demonstration.value().save(path);
}

core::Result<void> UiController::load_agent_demonstration(
    const std::filesystem::path& path) {
    auto demonstration = agent::AgentDemonstration::load(path);
    if (!demonstration) {
        record_ui_problem(demonstration.error().with_context("agent demonstration"));
        return core::Result<void>::failure(demonstration.error());
    }
    agent_demonstration_.emplace(std::move(demonstration.value()));
    return core::Result<void>::success();
}

core::Result<void> UiController::clear_agent_demonstration() {
    agent_demonstration_.reset();
    return core::Result<void>::success();
}

core::Result<void> UiController::capture_agent_demonstration_trace(
    application::OperationId first_operation,
    application::OperationId last_operation) {
    if (first_operation == 0U || last_operation < first_operation) {
        return core::Result<void>::failure(invalid_state(
            "demonstration trace range identities are invalid"));
    }
    const auto snapshot = session_.snapshot();
    const auto& available = snapshot.native_operation_trace;
    const auto first = std::find_if(available.begin(), available.end(),
        [first_operation](const auto& operation) {
            return operation.operation_id == first_operation;
        });
    const auto last = std::find_if(available.begin(), available.end(),
        [last_operation](const auto& operation) {
            return operation.operation_id == last_operation;
        });
    if (first == available.end() || last == available.end() || last < first) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "selected demonstration trace range is no longer in recent native history"));
    }
    const auto first_index = static_cast<std::size_t>(std::distance(available.begin(), first));
    const auto count = static_cast<std::size_t>(std::distance(first, last)) + 1U;
    const auto selected = std::span<const application::NativeOperationTraceEntry>(
        available.data() + first_index, count);
    auto trace = agent::AgentDemonstrationTrace::capture(selected);
    if (!trace) {
        record_ui_problem(trace.error().with_context("capture native demonstration range"));
        return core::Result<void>::failure(trace.error());
    }
    agent_demonstration_trace_.emplace(std::move(trace.value()));
    agent_demonstration_recipe_name_.clear();
    agent_demonstration_bindings_.clear();
    agent_demonstration_binding_source_.reset();
    agent_demonstration_target_set_count_ = 1U;
    return core::Result<void>::success();
}

core::Result<void> UiController::set_agent_demonstration_target_set_count(
    std::size_t target_set_count) {
    if (!agent_demonstration_trace_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "load or capture a demonstration trace before configuring target sets"));
    }
    if (target_set_count == 0U ||
        target_set_count > kMaxAgentDemonstrationTargetSets) {
        return core::Result<void>::failure(invalid(
            "demonstration target set count must be between 1 and 16"));
    }
    if (agent_demonstration_trace_->steps.size() >
        kMaxExpandedDemonstrationPlanSteps / target_set_count) {
        return core::Result<void>::failure(invalid(
            "expanded demonstration plan exceeds the 256-step limit"));
    }
    if (target_set_count == agent_demonstration_target_set_count_) {
        return core::Result<void>::success();
    }
    if (agent_task_.has_value() || agent_checkpoint_pending_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "clear the current task or checkpoint before changing demonstration target sets"));
    }
    agent_demonstration_target_set_count_ = target_set_count;
    agent_demonstration_bindings_.clear();
    agent_demonstration_binding_source_.reset();
    return core::Result<void>::success();
}

core::Result<void> UiController::bind_agent_demonstration_target(
    std::uint32_t target_alias,
    std::uint32_t component_alias,
    std::size_t target_set_index) {
    if (!agent_demonstration_trace_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "load or capture a demonstration trace before binding targets"));
    }
    if (auto valid_trace = agent_demonstration_trace_->validate(); !valid_trace) {
        return valid_trace;
    }
    if (target_set_index >= agent_demonstration_target_set_count_) {
        return core::Result<void>::failure(invalid(
            "demonstration target set index is outside the configured selection"));
    }
    const auto snapshot = session_.snapshot();
    const DemonstrationBindingSource binding_source{
        snapshot.project_generation, snapshot.project_revision};
    if (agent_demonstration_binding_source_ != binding_source) {
        agent_demonstration_bindings_.clear();
    }
    agent_demonstration_binding_source_ = binding_source;

    const auto requirements = demonstration_binding_requirements(
        *agent_demonstration_trace_, agent_demonstration_target_set_count_);
    const auto requirement = std::find_if(requirements.begin(), requirements.end(),
        [target_set_index, target_alias, component_alias](const auto& value) {
            return value.target_set_index == target_set_index &&
                value.target_alias == target_alias &&
                value.component_alias == component_alias;
        });
    if (requirement == requirements.end()) {
        return core::Result<void>::failure(invalid(
            "selected target alias is not required by this demonstration trace"));
    }

    agent::TargetRef target;
    if (requirement->target_kind == agent::AgentDemonstrationTargetKind::object) {
        if (snapshot.selection.mode != editor::SelectionMode::object ||
            snapshot.selection.objects.size() != 1U ||
            snapshot.selection.component_object.has_value()) {
            return core::Result<void>::failure(invalid_state(
                "bind an object trace target by selecting exactly one scene object"));
        }
        target.object = snapshot.selection.objects.front();
        target.component = std::monostate{};
    } else if (requirement->target_kind == agent::AgentDemonstrationTargetKind::face) {
        if (snapshot.selection.mode != editor::SelectionMode::face ||
            !snapshot.selection.component_object.has_value() ||
            snapshot.selection.faces.size() != 1U ||
            !snapshot.selection.vertices.empty()) {
            return core::Result<void>::failure(invalid_state(
                "bind a face trace target by selecting exactly one face"));
        }
        target.object = *snapshot.selection.component_object;
        target.component = snapshot.selection.faces.front();
        const auto* instance = snapshot.viewport.scene.find(target.object);
        if (instance == nullptr || instance->mesh == nullptr ||
            std::find(instance->mesh->triangle_faces.begin(),
                instance->mesh->triangle_faces.end(), snapshot.selection.faces.front()) ==
                instance->mesh->triangle_faces.end()) {
            return core::Result<void>::failure(stale(
                "selected demonstration face is absent from the current viewport snapshot"));
        }
    } else if (requirement->target_kind == agent::AgentDemonstrationTargetKind::vertex) {
        if (snapshot.selection.mode != editor::SelectionMode::vertex ||
            !snapshot.selection.component_object.has_value() ||
            snapshot.selection.vertices.size() != 1U ||
            !snapshot.selection.faces.empty()) {
            return core::Result<void>::failure(invalid_state(
                "bind a vertex trace target by selecting exactly one vertex"));
        }
        target.object = *snapshot.selection.component_object;
        target.component = snapshot.selection.vertices.front();
        const auto* instance = snapshot.viewport.scene.find(target.object);
        if (instance == nullptr || instance->mesh == nullptr ||
            std::find(instance->mesh->vertex_ids.begin(), instance->mesh->vertex_ids.end(),
                snapshot.selection.vertices.front()) == instance->mesh->vertex_ids.end()) {
            return core::Result<void>::failure(stale(
                "selected demonstration vertex is absent from the current viewport snapshot"));
        }
    } else if (requirement->target_kind == agent::AgentDemonstrationTargetKind::edge) {
        if (snapshot.selection.mode != editor::SelectionMode::edge ||
            !snapshot.selection.component_object.has_value() ||
            snapshot.selection.edges.size() != 1U || !snapshot.selection.edges.front() ||
            !snapshot.selection.faces.empty() || !snapshot.selection.vertices.empty() ||
            snapshot.selection.component_groups.size() > 1U) {
            return core::Result<void>::failure(invalid_state(
                "bind an edge trace target by selecting exactly one edge"));
        }
        target.object = *snapshot.selection.component_object;
        target.component = snapshot.selection.edges.front();
    } else {
        return core::Result<void>::failure(invalid(
            "demonstration target kind is unknown"));
    }

    for (const auto& existing : agent_demonstration_bindings_) {
        if (existing.target_set_index == target_set_index) {
            if (existing.target_alias == target_alias &&
                existing.target.object != target.object) {
                return core::Result<void>::failure(invalid_state(
                    "all components for one demonstration object alias must map to the same object within a target set"));
            }
            if (existing.target_alias != target_alias &&
                existing.target.object == target.object) {
                return core::Result<void>::failure(invalid_state(
                    "different demonstration object aliases must map to different scene objects within a target set"));
            }
        } else if (existing.target.object == target.object) {
            return core::Result<void>::failure(invalid_state(
                "one scene object cannot be reused across demonstration target sets"));
        }
    }

    for (const auto& step : agent_demonstration_trace_->steps) {
        if (step.target_alias != target_alias || step.edge_reference_alias == 0U ||
            (step.component_alias != component_alias && step.edge_reference_alias != component_alias)) {
            continue;
        }
        const auto counterpart_alias = step.component_alias == component_alias
            ? step.edge_reference_alias : step.component_alias;
        const auto counterpart = std::find_if(
            agent_demonstration_bindings_.begin(), agent_demonstration_bindings_.end(),
            [target_set_index, target_alias, counterpart_alias](const auto& binding) {
                return binding.target_set_index == target_set_index &&
                    binding.target_alias == target_alias && binding.component_alias == counterpart_alias;
            });
        if (counterpart == agent_demonstration_bindings_.end()) continue;

        const auto* edge = std::get_if<geometry::EdgeId>(&target.component);
        const auto* vertex = std::get_if<geometry::VertexId>(&counterpart->target.component);
        if (edge == nullptr) {
            edge = std::get_if<geometry::EdgeId>(&counterpart->target.component);
            vertex = std::get_if<geometry::VertexId>(&target.component);
        }
        if (edge == nullptr || vertex == nullptr) {
            return core::Result<void>::failure(invalid("demonstration requires one edge and one vertex"));
        }
        const auto basis = session_.native_edge_basis(target.object, *edge,
            snapshot.project_generation, snapshot.project_revision);
        if (!basis) return core::Result<void>::failure(basis.error());
        if (*vertex != basis.value().first && *vertex != basis.value().second) {
            return core::Result<void>::failure(invalid(
                "the bound edge must meet the bound vertex in this demonstration"));
        }
    }

    const auto existing = std::find_if(
        agent_demonstration_bindings_.begin(), agent_demonstration_bindings_.end(),
        [target_set_index, target_alias, component_alias](const auto& value) {
            return value.target_set_index == target_set_index &&
                value.target_alias == target_alias &&
                value.component_alias == component_alias;
        });
    if (existing == agent_demonstration_bindings_.end()) {
        agent_demonstration_bindings_.push_back({
            target_set_index, target_alias, component_alias, target});
    } else {
        existing->target = target;
    }
    return core::Result<void>::success();
}

core::Result<std::size_t> UiController::apply_agent_demonstration_to_similar() {
    if (!agent_demonstration_trace_.has_value()) {
        return core::Result<std::size_t>::failure(invalid_state(
            "load or capture a demonstration trace before finding similar targets"));
    }
    if (agent_task_.has_value() || agent_checkpoint_pending_.has_value()) {
        return core::Result<std::size_t>::failure(invalid_state(
            "clear the current task or checkpoint before finding similar targets"));
    }
    if (auto valid_trace = agent_demonstration_trace_->validate(); !valid_trace) {
        return core::Result<std::size_t>::failure(valid_trace.error());
    }
    const auto& trace_step = agent_demonstration_trace_->steps.front();
    if (!trace_step.structure_signature.has_value()) {
        return core::Result<std::size_t>::failure(unsupported(
            "this legacy or unsupported demonstration has no structural correspondence evidence"));
    }
    if (!trace_step.result_object_structure_signature.has_value()) {
        return core::Result<std::size_t>::failure(unsupported(
            "this demonstration has no post-command exemplar evidence"));
    }
    if (!supports_demonstration_structural_matching(*agent_demonstration_trace_)) {
        return core::Result<std::size_t>::failure(unsupported(
            "multi-command correspondence requires a single alias chain of unchanged transforms, topology-stable edits to one vertex, or face-topology edits on one object"));
    }

    const auto snapshot = session_.snapshot();
    if (snapshot.selection.mode != editor::SelectionMode::object ||
        snapshot.selection.objects.size() != 1U ||
        snapshot.selection.component_object.has_value()) {
        return core::Result<std::size_t>::failure(invalid_state(
            "select exactly one completed demonstration object as the exemplar"));
    }
    const scene::ObjectId exemplar_object = snapshot.selection.objects.front();
    const auto exemplar_view = std::find_if(
        snapshot.objects.begin(), snapshot.objects.end(), [exemplar_object](const auto& value) {
            return value.object.id == exemplar_object;
        });
    if (exemplar_view == snapshot.objects.end() || !exemplar_view->object.visible ||
        exemplar_view->object.locked ||
        (trace_step.target_kind == agent::AgentDemonstrationTargetKind::object &&
         exemplar_view->object.parent.has_value())) {
        return core::Result<std::size_t>::failure(invalid_state(
            "the exemplar must be a visible, unlocked target of the recorded kind"));
    }

    // The exemplar has completed the whole recorded chain, so it must match
    // the final step's post-command evidence (identical to the first step's
    // for single commands and signature-stable chains).
    const auto& final_step = agent_demonstration_trace_->steps.back();
    if (!final_step.result_object_structure_signature.has_value()) {
        return core::Result<std::size_t>::failure(unsupported(
            "this demonstration has no final post-command exemplar evidence"));
    }
    const auto exemplar_signature = session_.native_structure_signature(
        exemplar_object, std::monostate{});
    if (!exemplar_signature ||
        exemplar_signature.value() != *final_step.result_object_structure_signature) {
        return core::Result<std::size_t>::failure(stale(
            "selected object no longer matches the captured post-command exemplar evidence"));
    }

    const auto target_kind = trace_step.target_kind ==
            agent::AgentDemonstrationTargetKind::object
        ? application::NativeTraceTargetKind::object
        : (trace_step.target_kind == agent::AgentDemonstrationTargetKind::face
            ? application::NativeTraceTargetKind::face
            : application::NativeTraceTargetKind::vertex);
    const auto matches = session_.find_native_structure_matches(
        target_kind, *trace_step.structure_signature, exemplar_object);
    if (!matches) {
        return core::Result<std::size_t>::failure(matches.error());
    }

    std::map<scene::ObjectId, std::optional<
        std::variant<std::monostate, geometry::FaceId, geometry::VertexId>>> candidates;
    std::set<scene::ObjectId> ambiguous_objects;
    for (const auto& match : matches.value()) {
        if (ambiguous_objects.contains(match.object)) continue;
        const auto [candidate, inserted] = candidates.emplace(
            match.object, std::optional{match.component});
        if (!inserted) {
            candidates.erase(candidate);
            ambiguous_objects.insert(match.object);
        }
    }
    if (trace_step.target_kind != agent::AgentDemonstrationTargetKind::object) {
        if (!exemplar_view->object.mesh_asset.has_value()) {
            return core::Result<std::size_t>::failure(stale(
                "selected exemplar has no current mesh asset"));
        }
        std::map<std::uint64_t, std::size_t> asset_owners;
        for (const auto& object : snapshot.objects) {
            if (object.object.mesh_asset.has_value()) {
                ++asset_owners[*object.object.mesh_asset];
            }
        }
        for (const auto& [object, component] : candidates) {
            static_cast<void>(component);
            const auto candidate_view = std::find_if(
                snapshot.objects.begin(), snapshot.objects.end(), [&object](const auto& value) {
                    return value.object.id == object;
                });
            if (candidate_view == snapshot.objects.end() ||
                !candidate_view->object.mesh_asset.has_value()) {
                return core::Result<std::size_t>::failure(stale(
                    "structural match is no longer an authored mesh object"));
            }
        }
        for (auto candidate = candidates.begin(); candidate != candidates.end();) {
            const auto candidate_view = std::find_if(
                snapshot.objects.begin(), snapshot.objects.end(), [&candidate](const auto& value) {
                    return value.object.id == candidate->first;
                });
            const auto candidate_asset = *candidate_view->object.mesh_asset;
            if (candidate_asset == *exemplar_view->object.mesh_asset ||
                asset_owners[candidate_asset] > 1U) {
                candidate = candidates.erase(candidate);
            } else {
                ++candidate;
            }
        }
    }
    if (candidates.empty()) {
        return core::Result<std::size_t>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "no unique matching structural signatures were found for the selected exemplar"));
    }
    if (candidates.size() > kMaxAgentDemonstrationTargetSets) {
        return core::Result<std::size_t>::failure(unsupported(
            "more than 16 matching structural signatures were found; narrow the target scope"));
    }

    agent_demonstration_target_set_count_ = candidates.size();
    agent_demonstration_bindings_.clear();
    agent_demonstration_binding_source_ = DemonstrationBindingSource{
        snapshot.project_generation, snapshot.project_revision};
    std::size_t target_set_index = 0U;
    for (const auto& [object, component] : candidates) {
        if (!component.has_value()) {
            return core::Result<std::size_t>::failure(invalid_state(
                "structural match did not resolve a unique target component"));
        }
        agent::TargetRef target;
        target.object = object;
        if (std::holds_alternative<geometry::FaceId>(*component)) {
            target.component = std::get<geometry::FaceId>(*component);
        } else if (std::holds_alternative<geometry::VertexId>(*component)) {
            target.component = std::get<geometry::VertexId>(*component);
        } else {
            target.component = std::monostate{};
        }
        agent_demonstration_bindings_.push_back({
            target_set_index++, trace_step.target_alias,
            trace_step.component_alias, target});
    }
    return core::Result<std::size_t>::success(candidates.size());
}

core::Result<void> UiController::clear_agent_demonstration_target_bindings() {
    agent_demonstration_bindings_.clear();
    agent_demonstration_binding_source_.reset();
    return core::Result<void>::success();
}

core::Result<agent::AgentTaskSnapshot> UiController::preview_agent_demonstration_trace() {
    if (!agent_demonstration_trace_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "load or capture a demonstration trace before previewing it"));
    }
    if (agent_task_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "clear the current AgentTask before previewing a demonstration trace"));
    }
    if (agent_checkpoint_pending_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "resume or clear the loaded checkpoint before previewing a demonstration trace"));
    }
    if (auto valid_trace = agent_demonstration_trace_->validate(); !valid_trace) {
        return core::Result<agent::AgentTaskSnapshot>::failure(valid_trace.error());
    }
    const auto snapshot = session_.snapshot();
    const DemonstrationBindingSource binding_source{
        snapshot.project_generation, snapshot.project_revision};
    if (agent_demonstration_binding_source_ != binding_source) {
        agent_demonstration_bindings_.clear();
        agent_demonstration_binding_source_.reset();
        return core::Result<agent::AgentTaskSnapshot>::failure(stale(
            "project changed after target binding; bind the demonstration targets again"));
    }

    if (agent_demonstration_target_set_count_ == 0U ||
        agent_demonstration_target_set_count_ > kMaxAgentDemonstrationTargetSets ||
        agent_demonstration_trace_->steps.size() >
            kMaxExpandedDemonstrationPlanSteps / agent_demonstration_target_set_count_) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid(
            "expanded demonstration target selection exceeds the supported bound"));
    }
    const auto requirements = demonstration_binding_requirements(
        *agent_demonstration_trace_, agent_demonstration_target_set_count_);
    const std::size_t expanded_step_count =
        agent_demonstration_trace_->steps.size() * agent_demonstration_target_set_count_;
    std::vector<scene::ObjectId> scope;
    std::vector<std::vector<scene::ObjectId>> target_set_scopes(
        agent_demonstration_target_set_count_);
    std::vector<std::vector<scene::ObjectId>> transform_roots(
        agent_demonstration_target_set_count_);
    std::vector<agent::AgentPlanStep> steps;
    steps.reserve(expanded_step_count);
    std::map<std::uint64_t, std::pair<std::size_t, scene::ObjectId>> changed_mesh_assets;
    std::map<std::pair<scene::ObjectId, geometry::VertexId>, core::Vec3d>
        planned_vertex_positions;
    const bool sequential_vertex_trace = agent_demonstration_trace_->steps.size() > 1U &&
        agent_demonstration_trace_->steps.front().target_kind ==
            agent::AgentDemonstrationTargetKind::vertex &&
        supports_demonstration_structural_matching(*agent_demonstration_trace_);
    const bool face_topology_chain =
        is_demonstration_face_topology_chain(*agent_demonstration_trace_);
    std::uint32_t permitted_effects = 0U;
    double transform_distance_budget = 0.0;
    bool has_topology_operation = false;

    for (const auto& requirement : requirements) {
        const auto binding = std::find_if(
            agent_demonstration_bindings_.begin(), agent_demonstration_bindings_.end(),
            [&requirement](const auto& value) {
                return value.target_set_index == requirement.target_set_index &&
                    value.target_alias == requirement.target_alias &&
                    value.component_alias == requirement.component_alias;
            });
        if (binding == agent_demonstration_bindings_.end()) {
            return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
                "bind every object and component alias before previewing the trace"));
        }
        auto& target_scope = target_set_scopes[requirement.target_set_index];
        if (std::find(target_scope.begin(), target_scope.end(), binding->target.object) ==
            target_scope.end()) {
            target_scope.push_back(binding->target.object);
        }
        if (requirement.target_kind == agent::AgentDemonstrationTargetKind::object &&
            std::find(transform_roots[requirement.target_set_index].begin(),
                transform_roots[requirement.target_set_index].end(),
                binding->target.object) ==
                transform_roots[requirement.target_set_index].end()) {
            transform_roots[requirement.target_set_index].push_back(binding->target.object);
        }
    }

    for (std::size_t target_set_index = 0U;
         target_set_index < agent_demonstration_target_set_count_; ++target_set_index) {
        auto& target_scope = target_set_scopes[target_set_index];
        auto& roots = transform_roots[target_set_index];
        for (std::size_t cursor = 0U; cursor < roots.size(); ++cursor) {
            const scene::ObjectId parent = roots[cursor];
            const auto parent_view = std::find_if(snapshot.objects.begin(), snapshot.objects.end(),
                [parent](const auto& value) { return value.object.id == parent; });
            if (parent_view == snapshot.objects.end() || parent_view->object.parent.has_value()) {
                return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
                    "object demonstration targets must bind to existing root objects"));
            }
            for (const auto& object : snapshot.objects) {
                if (!object.object.parent.has_value() || *object.object.parent != parent) continue;
                if (std::find(target_scope.begin(), target_scope.end(), object.object.id) ==
                    target_scope.end()) {
                    target_scope.push_back(object.object.id);
                    roots.push_back(object.object.id);
                }
            }
        }
        for (std::size_t prior_set = 0U; prior_set < target_set_index; ++prior_set) {
            for (const auto object : target_scope) {
                if (std::find(target_set_scopes[prior_set].begin(),
                        target_set_scopes[prior_set].end(), object) !=
                    target_set_scopes[prior_set].end()) {
                    return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
                        "demonstration target sets cannot overlap through object hierarchy"));
                }
            }
        }
        for (const auto object : target_scope) {
            if (std::find(scope.begin(), scope.end(), object) == scope.end()) {
                scope.push_back(object);
            }
        }
    }

    for (std::size_t target_set_index = 0U;
         target_set_index < agent_demonstration_target_set_count_; ++target_set_index) {
      std::vector<application::NativeFaceChainResolution> chain_resolution;
      for (std::size_t index = 0U; index < agent_demonstration_trace_->steps.size(); ++index) {
        const auto& trace_step = agent_demonstration_trace_->steps[index];
        // Face chains bind only their first face; every later step reuses
        // that object binding and takes its face from the chain replay.
        const auto& binding_step = face_topology_chain
            ? agent_demonstration_trace_->steps.front() : trace_step;
        const auto binding = std::find_if(
            agent_demonstration_bindings_.begin(), agent_demonstration_bindings_.end(),
            [target_set_index, &binding_step](const auto& value) {
                return value.target_set_index == target_set_index &&
                    value.target_alias == binding_step.target_alias &&
                    value.component_alias == binding_step.component_alias;
            });
        if (binding == agent_demonstration_bindings_.end()) {
            return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
                "demonstration trace target binding is missing"));
        }
        if (face_topology_chain && index == 0U) {
            const auto* first_face = std::get_if<geometry::FaceId>(&binding->target.component);
            if (first_face == nullptr) {
                return core::Result<agent::AgentTaskSnapshot>::failure(invalid(
                    "face-topology chain binding must select a face"));
            }
            std::vector<application::NativeFaceChainStep> chain;
            chain.reserve(agent_demonstration_trace_->steps.size());
            for (std::size_t chain_index = 0U;
                 chain_index < agent_demonstration_trace_->steps.size(); ++chain_index) {
                const auto& recorded = agent_demonstration_trace_->steps[chain_index];
                chain.push_back(application::NativeFaceChainStep{
                    recorded.tool_id,
                    recorded.parameters.normalized_distance,
                    *recorded.structure_signature,
                    *recorded.result_object_structure_signature,
                    chain_index > 0U && recorded.component_alias ==
                        agent_demonstration_trace_->steps[chain_index - 1U].component_alias});
            }
            auto resolved = session_.resolve_native_face_chain(
                binding->target.object, *first_face, chain);
            if (!resolved) {
                return core::Result<agent::AgentTaskSnapshot>::failure(
                    resolved.error().with_context("demonstration face-topology chain"));
            }
            chain_resolution = std::move(resolved.value());
        }

        if (trace_step.target_kind == agent::AgentDemonstrationTargetKind::object) {
            permitted_effects |= agent::effect_mask(agent::Effect::transform);
            transform_distance_budget +=
                trace_step.parameters.relative_displacement.length();
        } else {
            const auto object = std::find_if(snapshot.objects.begin(), snapshot.objects.end(),
                [&binding](const auto& value) {
                    return value.object.id == binding->target.object;
                });
            if (object == snapshot.objects.end() || !object->object.mesh_asset.has_value()) {
                return core::Result<agent::AgentTaskSnapshot>::failure(stale(
                    "bound mesh target has no current authored mesh asset"));
            }
            const auto [asset_entry, inserted] = changed_mesh_assets.emplace(
                *object->object.mesh_asset,
                std::pair{target_set_index, binding->target.object});
            if (!inserted && (!(sequential_vertex_trace || face_topology_chain) ||
                    asset_entry->second != std::pair{target_set_index, binding->target.object})) {
                return core::Result<agent::AgentTaskSnapshot>::failure(unsupported(
                    "trace preview requires separate mesh assets across targets; repeated edits are supported only for one topology-stable vertex target"));
            }
            permitted_effects |= agent::effect_mask(agent::Effect::geometry);
            if ((trace_step.target_kind == agent::AgentDemonstrationTargetKind::face &&
                 trace_step.tool_id != "mesh.set-face-normal") ||
                (trace_step.target_kind == agent::AgentDemonstrationTargetKind::edge &&
                 trace_step.tool_id != "mesh.set-edge-sharp")) {
                permitted_effects |= agent::effect_mask(agent::Effect::topology);
                has_topology_operation = true;
            }
        }

        std::optional<geometry::EdgeId> slide_support;
        std::optional<double> edge_edit_size;
        if (trace_step.tool_id == "mesh.loop-cut") {
            const auto* seed = std::get_if<geometry::EdgeId>(&binding->target.component);
            if (seed == nullptr || !trace_step.structure_signature) {
                return core::Result<agent::AgentTaskSnapshot>::failure(invalid(
                    "bind a seed edge for the loop-cut demonstration"));
            }
            const auto signature = session_.native_loop_cut_signature(
                binding->target.object, *seed, snapshot.project_generation, snapshot.project_revision);
            if (!signature) {
                return core::Result<agent::AgentTaskSnapshot>::failure(signature.error());
            }
            if (signature.value() != *trace_step.structure_signature) {
                return core::Result<agent::AgentTaskSnapshot>::failure(invalid(
                    "bound edge does not match the demonstrated quad-strip topology"));
            }
        }
        if (trace_step.parameters.parameterization ==
            agent::AgentDemonstrationParameterization::normalized_edge_bevel_width) {
            const auto* edge = std::get_if<geometry::EdgeId>(&binding->target.component);
            if (edge == nullptr) {
                return core::Result<agent::AgentTaskSnapshot>::failure(invalid(
                    "select an edge for the bevel demonstration"));
            }
            const auto basis = session_.native_edge_basis(binding->target.object, *edge,
                snapshot.project_generation, snapshot.project_revision);
            if (!basis) return core::Result<agent::AgentTaskSnapshot>::failure(basis.error());
            const double width = trace_step.parameters.normalized_distance * basis.value().length;
            if (!std::isfinite(width) || width <= 0.0) {
                return core::Result<agent::AgentTaskSnapshot>::failure(invalid(
                    "demonstration bevel width is not representable on the bound edge"));
            }
            edge_edit_size = width;
        }
        if (trace_step.edge_reference_alias != 0U) {
            const auto reference = std::find_if(
                agent_demonstration_bindings_.begin(), agent_demonstration_bindings_.end(),
                [&](const auto& value) {
                    return value.target_set_index == target_set_index &&
                        value.target_alias == trace_step.target_alias &&
                        value.component_alias == trace_step.edge_reference_alias &&
                        value.target.object == binding->target.object;
                });
            if (reference == agent_demonstration_bindings_.end()) {
                return core::Result<agent::AgentTaskSnapshot>::failure(invalid(
                    "bind the second component on the same object as the edited component"));
            }
            if (trace_step.target_kind == agent::AgentDemonstrationTargetKind::edge) {
                const auto* edge = std::get_if<geometry::EdgeId>(&binding->target.component);
                const auto* from = std::get_if<geometry::VertexId>(&reference->target.component);
                if (edge == nullptr || from == nullptr) {
                    return core::Result<agent::AgentTaskSnapshot>::failure(invalid(
                        "bind an edge and a starting vertex for the directed split"));
                }
                const auto resolved = session_.directed_split_factor(binding->target.object, *edge, *from,
                    trace_step.parameters.edge_fraction, snapshot.project_generation, snapshot.project_revision);
                if (!resolved) return core::Result<agent::AgentTaskSnapshot>::failure(resolved.error());
                edge_edit_size = resolved.value();
            } else {
                const auto* edge = std::get_if<geometry::EdgeId>(&reference->target.component);
                if (edge == nullptr || !*edge) {
                    return core::Result<agent::AgentTaskSnapshot>::failure(invalid(
                        "select a support edge for the vertex slide"));
                }
                slide_support = *edge;
            }
        }
        std::optional<core::Vec3d> vertex_base_position;
        const auto* vertex_id = std::get_if<geometry::VertexId>(&binding->target.component);
        if (vertex_id != nullptr && !slide_support.has_value()) {
            const auto key = std::pair{binding->target.object, *vertex_id};
            const auto planned_position = planned_vertex_positions.find(key);
            if (planned_position != planned_vertex_positions.end()) {
                vertex_base_position = planned_position->second;
            } else {
                const auto* instance = snapshot.viewport.scene.find(binding->target.object);
                if (instance == nullptr || instance->mesh == nullptr) {
                    return core::Result<agent::AgentTaskSnapshot>::failure(stale(
                        "bound demonstration vertex has no current source mesh"));
                }
                const auto vertex = std::find(instance->mesh->vertex_ids.begin(),
                    instance->mesh->vertex_ids.end(), *vertex_id);
                if (vertex == instance->mesh->vertex_ids.end()) {
                    return core::Result<agent::AgentTaskSnapshot>::failure(stale(
                        "bound demonstration vertex is absent from the source mesh"));
                }
                const auto vertex_index = static_cast<std::size_t>(std::distance(
                    instance->mesh->vertex_ids.begin(), vertex));
                vertex_base_position = instance->mesh->positions[vertex_index];
            }
        }
        agent::TargetRef step_target = binding->target;
        core::Result<std::string> intent = core::Result<std::string>::failure(
            invalid("demonstration step intent was not resolved"));
        if (face_topology_chain) {
            if (index >= chain_resolution.size()) {
                return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
                    "face-topology chain resolution is incomplete"));
            }
            const auto& resolved = chain_resolution[index];
            step_target.component = resolved.face;
            if (trace_step.tool_id == "mesh.poke-face") {
                intent = core::Result<std::string>::success("poke face");
            } else {
                if (!resolved.distance.has_value()) {
                    return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
                        "face-topology chain step has no resolved distance"));
                }
                const auto formatted = demonstration_number_text(*resolved.distance);
                if (!formatted) {
                    return core::Result<agent::AgentTaskSnapshot>::failure(formatted.error());
                }
                intent = core::Result<std::string>::success(
                    (trace_step.tool_id == "mesh.inset-face" ? "inset face " : "extrude face ") +
                    formatted.value());
            }
        } else {
            intent = demonstration_step_intent(
                trace_step, binding->target, snapshot, vertex_base_position, slide_support, edge_edit_size);
        }
        if (!intent) {
            return core::Result<agent::AgentTaskSnapshot>::failure(intent.error());
        }
        if (vertex_id != nullptr && vertex_base_position.has_value()) {
            planned_vertex_positions[{binding->target.object, *vertex_id}] =
                *vertex_base_position + trace_step.parameters.relative_displacement;
        }
        std::vector<std::string> dependencies;
        const std::string step_id = "demonstration-set-" +
            std::to_string(target_set_index + 1U) + "-step-" +
            std::to_string(index + 1U);
        if (index > 0U) {
            dependencies.push_back("demonstration-set-" +
                std::to_string(target_set_index + 1U) + "-step-" +
                std::to_string(index));
        }
        steps.push_back(agent::AgentPlanStep{
            step_id,
            step_target,
            std::move(intent.value()),
            std::move(dependencies)});
      }
    }

    if (!std::isfinite(transform_distance_budget) ||
        transform_distance_budget > 1'000'000.0) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid(
            "demonstration transform budget exceeds the supported limit"));
    }
    const std::uint64_t task_sequence = next_agent_task_id_ ==
        std::numeric_limits<std::uint64_t>::max() ? 1U : next_agent_task_id_;
    const std::string task_id = "agent-demonstration-" + std::to_string(task_sequence);
    constexpr std::string_view goal =
        "Preview a captured demonstration on explicitly bound targets";
    agent::AgentPlan plan{
        task_id,
        agent::AuthoringObjective{
            task_id, std::string(goal), snapshot.project_revision, scope, {}, {}, {}, {}},
        std::move(steps)};
    agent::AgentWorkEnvelope envelope;
    envelope.scope_objects = scope;
    envelope.permitted_effects = permitted_effects;
    envelope.max_commands = expanded_step_count;
    envelope.max_objects_touched = scope.size();
    envelope.max_topology_operations = has_topology_operation
        ? 512U * agent_demonstration_target_set_count_ : 0U;
    envelope.max_repair_attempts = 0U;
    envelope.max_additional_operations = 0U;
    envelope.max_transform_distance_meters = transform_distance_budget;

    auto plan_draft = plan.steps;
    auto task = agent::AgentTask::begin(session_, std::move(plan), std::move(envelope));
    if (!task) {
        record_ui_problem(task.error().with_context("demonstration speculative preview"));
        return core::Result<agent::AgentTaskSnapshot>::failure(task.error());
    }
    next_agent_task_id_ = task_sequence == std::numeric_limits<std::uint64_t>::max()
        ? 1U : task_sequence + 1U;
    agent_goal_ = std::string(goal);
    agent_plan_id_ = task_id;
    agent_objective_id_ = task_id;
    agent_plan_base_revision_ = snapshot.project_revision;
    agent_plan_draft_ = std::move(plan_draft);
    agent_hard_constraints_draft_.clear();
    agent_clarifications_draft_.clear();
    agent_recipe_id_.clear();
    agent_repair_mode_ = false;
    agent_condition_inventory_.reset();
    agent_task_.emplace(std::move(task.value()));
    return run_prepared_agent_plan();
}

core::Result<void> UiController::save_agent_demonstration_trace(
    const std::filesystem::path& path) const {
    if (!agent_demonstration_trace_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "there is no captured native command range to save"));
    }
    return agent_demonstration_trace_->save(path);
}

core::Result<void> UiController::load_agent_demonstration_trace(
    const std::filesystem::path& path) {
    auto trace = agent::AgentDemonstrationTrace::load(path);
    if (!trace) {
        record_ui_problem(trace.error().with_context("agent demonstration trace"));
        return core::Result<void>::failure(trace.error());
    }
    agent_demonstration_trace_.emplace(std::move(trace.value()));
    agent_demonstration_recipe_name_.clear();
    agent_demonstration_bindings_.clear();
    agent_demonstration_binding_source_.reset();
    agent_demonstration_target_set_count_ = 1U;
    return core::Result<void>::success();
}

core::Result<void> UiController::save_agent_demonstration_recipe(
    const std::filesystem::path& path) {
    if (!agent_demonstration_trace_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "there is no captured native command range to save as a recipe"));
    }
    const auto utf8_name = path.stem().u8string();
    std::string name;
    name.reserve(utf8_name.size());
    for (const char8_t character : utf8_name) {
        name.push_back(static_cast<char>(character));
    }
    agent::AgentDemonstrationRecipe recipe{
        std::move(name), *agent_demonstration_trace_};
    auto saved = recipe.save(path);
    if (saved) agent_demonstration_recipe_name_ = recipe.name;
    return saved;
}

core::Result<void> UiController::load_agent_demonstration_recipe(
    const std::filesystem::path& path) {
    auto recipe = agent::AgentDemonstrationRecipe::load(path);
    if (!recipe) {
        record_ui_problem(recipe.error().with_context("agent demonstration recipe"));
        return core::Result<void>::failure(recipe.error());
    }
    agent_demonstration_recipe_name_ = recipe.value().name;
    agent_demonstration_trace_.emplace(std::move(recipe.value().trace));
    agent_demonstration_bindings_.clear();
    agent_demonstration_binding_source_.reset();
    agent_demonstration_target_set_count_ = 1U;
    return core::Result<void>::success();
}

core::Result<void> UiController::clear_agent_demonstration_trace() {
    agent_demonstration_trace_.reset();
    agent_demonstration_recipe_name_.clear();
    agent_demonstration_bindings_.clear();
    agent_demonstration_binding_source_.reset();
    agent_demonstration_target_set_count_ = 1U;
    return core::Result<void>::success();
}

core::Result<void> UiController::load_agent_checkpoint(
    const std::filesystem::path& path) {
    if (agent_checkpoint_pending_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "clear the currently loaded checkpoint before opening another"));
    }
    if (agent_task_.has_value()) {
        const auto status = agent_task_->snapshot().status;
        if (status != agent::TaskStatus::accepted && status != agent::TaskStatus::rejected) {
            return core::Result<void>::failure(invalid_state(
                "accept, reject, or clear the active speculative task before opening a checkpoint"));
        }
    }
    auto checkpoint = agent::AgentTask::load_checkpoint(path);
    if (!checkpoint) {
        record_ui_problem(checkpoint.error().with_context("agent task checkpoint"));
        return core::Result<void>::failure(checkpoint.error());
    }
    if (checkpoint.value().status == agent::TaskStatus::accepted ||
        checkpoint.value().status == agent::TaskStatus::rejected) {
        return core::Result<void>::failure(invalid_state(
            "accepted and rejected checkpoints are history records and cannot resume"));
    }
    agent_task_.reset();
    agent_condition_inventory_.reset();
    agent_plan_draft_ = checkpoint.value().plan.steps;
    agent_hard_constraints_draft_ = checkpoint.value().plan.objective.hard_constraints;
    agent_clarifications_draft_ = checkpoint.value().plan.objective.clarifications;
    agent_plan_base_revision_ = checkpoint.value().source_revision;
    agent_goal_ = checkpoint.value().plan.objective.goal;
    agent_recipe_id_ = checkpoint.value().plan.objective.recipe_id;
    agent_plan_id_ = checkpoint.value().plan.id;
    agent_objective_id_ = checkpoint.value().plan.objective.id;
    agent_repair_mode_ = false;
    agent_checkpoint_rebased_ = false;
    agent_checkpoint_directly_conflicting_steps_.clear();
    agent_checkpoint_invalidated_steps_.clear();
    agent_checkpoint_pending_.emplace(std::move(checkpoint.value()));
    return core::Result<void>::success();
}

core::Result<void> UiController::rebase_agent_checkpoint() {
    if (!agent_checkpoint_pending_.has_value() || agent_task_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "load one saved checkpoint before requesting a rebase"));
    }
    agent_checkpoint_directly_conflicting_steps_.clear();
    agent_checkpoint_invalidated_steps_.clear();
    const auto analysis = agent::AgentTask::analyze_checkpoint_rebase(
        session_, *agent_checkpoint_pending_);
    if (!analysis) {
        record_ui_problem(analysis.error().with_context("agent task rebase analysis"));
        return core::Result<void>::failure(analysis.error());
    }
    agent_checkpoint_directly_conflicting_steps_ =
        analysis.value().directly_conflicting_step_ids;
    agent_checkpoint_invalidated_steps_ = analysis.value().invalidated_step_ids;
    if (!analysis.value().can_rebase()) {
        std::string message = "checkpoint rebase is blocked";
        for (std::size_t index = 0U;
             index < analysis.value().blockers.size() && index < 3U; ++index) {
            message += index == 0U ? ": " : "; ";
            message += analysis.value().blockers[index];
        }
        const auto diagnostic = core::Diagnostic(
            core::ErrorCode::stale_data, std::move(message));
        record_ui_problem(diagnostic.with_context("agent task rebase analysis"));
        return core::Result<void>::failure(diagnostic);
    }
    if (analysis.value().current_revision ==
            analysis.value().checkpoint_revision &&
        analysis.value().current_source_digest == agent_checkpoint_pending_->source_digest) {
        agent_checkpoint_rebased_ = false;
        agent_plan_base_revision_ = analysis.value().current_revision;
        return core::Result<void>::success();
    }
    if (!agent_plan_base_revision_.has_value() ||
        *agent_plan_base_revision_ != analysis.value().current_revision) {
        for (auto& question : agent_clarifications_draft_) {
            question.selected_candidate_id.reset();
            question.freeform_answer.reset();
            question.human_receipt.reset();
        }
    }
    agent_checkpoint_rebased_ = true;
    agent_plan_base_revision_ = analysis.value().current_revision;
    return core::Result<void>::success();
}

core::Result<agent::AgentTaskSnapshot> UiController::resume_agent_checkpoint() {
    if (!agent_checkpoint_pending_.has_value() || agent_task_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "load one saved checkpoint before requesting resume"));
    }
    auto plan = agent_checkpoint_pending_->plan;
    plan.steps = agent_plan_draft_;
    plan.objective.goal = agent_goal_;
    plan.objective.hard_constraints = agent_hard_constraints_draft_;
    plan.objective.clarifications = agent_clarifications_draft_;
    if (agent_checkpoint_rebased_ && agent_plan_base_revision_.has_value()) {
        plan.objective.base_revision = *agent_plan_base_revision_;
    }
    auto resumed = agent_checkpoint_rebased_
        ? agent::AgentTask::rebase_checkpoint(
            session_, *agent_checkpoint_pending_, std::move(plan))
        : agent::AgentTask::resume_checkpoint(
            session_, *agent_checkpoint_pending_, std::move(plan));
    if (!resumed) {
        record_ui_problem(resumed.error().with_context("agent task checkpoint resume"));
        return core::Result<agent::AgentTaskSnapshot>::failure(resumed.error());
    }
    agent_condition_inventory_.reset();
    agent_task_.emplace(std::move(resumed.value()));
    agent_checkpoint_pending_.reset();
    agent_checkpoint_rebased_ = false;
    agent_checkpoint_directly_conflicting_steps_.clear();
    agent_checkpoint_invalidated_steps_.clear();
    agent_repair_mode_ = false;
    const auto result = agent_task_->snapshot();
    return core::Result<agent::AgentTaskSnapshot>::success(result);
}

core::Result<std::set<scene::ObjectId>> UiController::agent_ghost_transform_hierarchy(
    scene::ObjectId object, std::string_view task_id, core::Revision branch_revision) const {
    if (!agent_task_) {
        return core::Result<std::set<scene::ObjectId>>::failure(invalid_state(
            "there is no speculative ghost to preview"));
    }
    return agent_task_->ghost_transform_hierarchy(object, task_id, branch_revision);
}

core::Result<agent::AgentTaskSnapshot> UiController::correct_agent_ghost_transform(
    scene::ObjectId object,
    core::Transform transform,
    std::string justification) {
    if (!agent_task_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "there is no speculative ghost to correct"));
    }
    const auto corrected = application::HumanApplicationAccess::correct_agent_ghost_transform(
        *agent_task_, object, transform, std::move(justification));
    if (!corrected) {
        record_ui_problem(corrected.error().with_context("agent ghost correction"));
        return core::Result<agent::AgentTaskSnapshot>::failure(corrected.error());
    }
    return core::Result<agent::AgentTaskSnapshot>::success(agent_task_->snapshot());
}

core::Result<agent::AgentTaskSnapshot> UiController::correct_agent_ghost_vertex_position(
    scene::ObjectId object,
    geometry::VertexId vertex,
    core::Vec3d position,
    std::string justification) {
    if (!agent_task_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "there is no speculative ghost to correct"));
    }
    const auto corrected =
        application::HumanApplicationAccess::correct_agent_ghost_vertex_position(
            *agent_task_, object, vertex, position, std::move(justification));
    if (!corrected) {
        record_ui_problem(corrected.error().with_context("agent ghost vertex correction"));
        return core::Result<agent::AgentTaskSnapshot>::failure(corrected.error());
    }
    return core::Result<agent::AgentTaskSnapshot>::success(agent_task_->snapshot());
}

core::Result<agent::AgentTaskSnapshot> UiController::correct_agent_ghost_face(
    scene::ObjectId object,
    geometry::FaceId face,
    agent::GhostCorrectionKind kind,
    double distance,
    std::string justification) {
    if (!agent_task_.has_value()) {
        return core::Result<agent::AgentTaskSnapshot>::failure(invalid_state(
            "there is no speculative ghost to correct"));
    }
    const auto corrected = application::HumanApplicationAccess::correct_agent_ghost_face(
        *agent_task_, object, face, kind, distance, std::move(justification));
    if (!corrected) {
        record_ui_problem(corrected.error().with_context("agent ghost face correction"));
        return core::Result<agent::AgentTaskSnapshot>::failure(corrected.error());
    }
    return core::Result<agent::AgentTaskSnapshot>::success(agent_task_->snapshot());
}

core::Result<application::DispatchReceipt> UiController::accept_agent_plan() {
    if (!agent_task_.has_value()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "there is no speculative agent result to accept"));
    }
    auto result = application::HumanApplicationAccess::accept_agent_task(*agent_task_);
    if (result) {
        clear_agent_project_merge();
        record_operation(result.value(), OperationCategory::provider);
    } else {
        record_ui_problem(result.error().with_context("agent result acceptance"));
    }
    return result;
}

core::Result<AgentProjectMergeView> UiController::compare_agent_project_merge() {
    if (!agent_task_.has_value()) {
        return core::Result<AgentProjectMergeView>::failure(invalid_state(
            "there is no retained agent task to compare against the current project"));
    }
    const auto compared = agent_task_->compare_current_project_merge();
    if (!compared) {
        return core::Result<AgentProjectMergeView>::failure(compared.error());
    }
    const auto current_diff = agent_task_->project_merge_source_diff(
        compared.value(), agent::ProjectMergeSource::left);
    if (!current_diff) {
        return core::Result<AgentProjectMergeView>::failure(current_diff.error());
    }
    const auto speculative_diff = agent_task_->project_merge_source_diff(
        compared.value(), agent::ProjectMergeSource::right);
    if (!speculative_diff) {
        return core::Result<AgentProjectMergeView>::failure(speculative_diff.error());
    }
    const auto summarize_diff = [](const agent::ProjectDiff& diff) {
        return AgentProjectMergeDiffSummary{
            diff.changed_object_count(),
            diff.changed_mesh_count(),
            diff.changed_material_binding_count(),
            diff.changed_material_source_count(),
            diff.changed_texture_source_count(),
            diff.project_metadata.changed_field_count,
            diff.has_unclassified_source_changes(),
            diff.source_projection_is_partial(),
            diff.changed_spatial_field_count(),
            diff.changed_source_asset_record_count(),
            diff.connection_port_graph.changed_port_count,
            diff.connection_port_graph.changed_edge_count,
            diff.authoring_standards.changed_record_count,
            diff.world_model.changed ? 1U : 0U,
            diff.scientific_model.changed ? 1U : 0U,
            diff.procedural_sources.changed_record_count,
            diff.biological_authoring_sources.changed_record_count,
            diff.rig_module_template_sources.changed_record_count,
            diff.decal_placement_sources.changed_record_count,
            diff.pose_libraries.changed_record_count,
            diff.kinematic_graphs.changed_record_count,
            diff.edit_receipts.changed_record_count,
            diff.instance_receipts.changed_record_count,
            diff.mesh_authoring_sources.changed_record_count,
            diff.semantic_sidecar_changed ? 1U : 0U,
            diff.engineering_changed ? 1U : 0U,
            diff.condition_changed ? 1U : 0U};
    };
    const auto compare_details = [](
            const agent::ProjectDiff& current,
            const agent::ProjectDiff& speculative) {
        constexpr std::size_t kMaxRowsPerSide = 64U;
        AgentProjectMergeDetails result;
        std::map<std::string, AgentProjectMergeDetailRow> rows;
        std::size_t current_rows = 0U;
        std::size_t speculative_rows = 0U;
        const auto append_detail = [&](bool is_current, std::string record,
                                       std::string changes) {
            auto found = rows.find(record);
            if (found == rows.end()) {
                auto& count = is_current ? current_rows : speculative_rows;
                if (count >= kMaxRowsPerSide) {
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                    return;
                }
                AgentProjectMergeDetailRow row;
                row.record = record;
                auto [inserted, unused] = rows.emplace(record, std::move(row));
                static_cast<void>(unused);
                found = inserted;
            }
            std::string& side_changes = is_current
                ? found->second.current_changes : found->second.speculative_changes;
            if (side_changes.empty()) {
                auto& count = is_current ? current_rows : speculative_rows;
                if (count >= kMaxRowsPerSide) {
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                    return;
                }
                side_changes = std::move(changes);
                ++count;
            }
        };
        const auto summarize_object = [](const agent::ObjectChange& change) {
            std::string fields;
            const auto add = [&fields](bool changed, std::string_view name) {
                if (!changed) return;
                if (!fields.empty()) fields += ", ";
                fields += name;
            };
            if (change.added) return std::string{"added"};
            if (change.removed) return std::string{"removed"};
            add(change.name_changed, "name");
            add(change.transform_changed, "transform");
            add(change.parent_changed, "parent");
            add(change.mesh_binding_changed, "mesh binding");
            add(change.mesh_content_changed, "mesh content");
            add(change.visibility_changed, "visibility");
            add(change.lock_changed, "lock state");
            return fields.empty() ? std::string{"record changed"} : fields;
        };
        const auto summarize_mesh = [](const agent::MeshChange& change) {
            if (change.added) return std::string{"added"};
            if (change.removed) return std::string{"removed"};
            std::string fields;
            const auto add_count = [&fields](std::size_t count, std::string_view name) {
                if (count == 0U) return;
                if (!fields.empty()) fields += "; ";
                fields += std::to_string(count);
                fields += ' ';
                fields += name;
            };
            add_count(change.vertices.size(), "vertex changes");
            add_count(change.faces.size(), "face changes");
            add_count(change.attribute_layers.size(), "attribute layers");
            add_count(change.uv_sets.size(), "UV sets");
            if (fields.empty()) fields = "source revision/content changed";
            fields += " · revision ";
            fields += std::to_string(change.before_revision.value());
            fields += " → ";
            fields += std::to_string(change.after_revision.value());
            fields += " · vertices ";
            fields += std::to_string(change.before_vertices);
            fields += " → ";
            fields += std::to_string(change.after_vertices);
            fields += " · faces ";
            fields += std::to_string(change.before_faces);
            fields += " → ";
            fields += std::to_string(change.after_faces);
            return fields;
        };
        const auto summarize_fields = [](
                std::initializer_list<std::pair<bool, std::string_view>> fields) {
            std::string result;
            for (const auto& [changed, name] : fields) {
                if (!changed) continue;
                if (!result.empty()) result += ", ";
                result += name;
            }
            return result.empty() ? std::string{"record changed"} : result;
        };
        const auto presence = [](bool added, bool removed) -> std::string {
            if (added) return "added";
            if (removed) return "removed";
            return {};
        };
        const auto digest_prefix = [](
                const std::optional<assets::Sha256Digest>& digest) {
            return digest.has_value() ? digest->hex().substr(0U, 12U)
                                      : std::string{"(absent)"};
        };
        const auto optional_id_text = [](const auto& value) {
            return value.has_value() ? std::to_string(*value) : std::string{"(absent)"};
        };
        const auto revision_text = [](const std::optional<core::Revision>& revision) {
            return revision.has_value()
                ? std::to_string(revision->value()) : std::string{"(absent)"};
        };
        const auto sampler_address_text = [](project::SamplerAddressMode mode) {
            switch (mode) {
            case project::SamplerAddressMode::repeat: return std::string{"repeat"};
            case project::SamplerAddressMode::mirrored_repeat:
                return std::string{"mirrored repeat"};
            case project::SamplerAddressMode::clamp_to_edge:
                return std::string{"clamp to edge"};
            }
            return std::string{"(invalid)"};
        };
        const auto sampler_filter_text = [](project::SamplerFilter filter) {
            switch (filter) {
            case project::SamplerFilter::nearest: return std::string{"nearest"};
            case project::SamplerFilter::linear: return std::string{"linear"};
            case project::SamplerFilter::none: return std::string{"none (base level)"};
            }
            return std::string{"(invalid)"};
        };
        const auto texture_channel_text = [](render::TextureChannel channel) {
            switch (channel) {
            case render::TextureChannel::red: return std::string{"red"};
            case render::TextureChannel::green: return std::string{"green"};
            case render::TextureChannel::blue: return std::string{"blue"};
            case render::TextureChannel::alpha: return std::string{"alpha"};
            case render::TextureChannel::one_minus_red: return std::string{"1-red"};
            case render::TextureChannel::one_minus_green: return std::string{"1-green"};
            case render::TextureChannel::one_minus_blue: return std::string{"1-blue"};
            case render::TextureChannel::one_minus_alpha: return std::string{"1-alpha"};
            case render::TextureChannel::constant_zero: return std::string{"zero"};
            case render::TextureChannel::constant_one: return std::string{"one"};
            }
            return std::string{"(invalid)"};
        };
        const auto texture_interpretation_text = [](render::TextureInterpretation value) {
            switch (value) {
            case render::TextureInterpretation::asset: return std::string{"asset"};
            case render::TextureInterpretation::linear: return std::string{"linear"};
            case render::TextureInterpretation::srgb: return std::string{"sRGB"};
            }
            return std::string{"(invalid)"};
        };
        const auto normal_convention_text = [](render::NormalConvention value) {
            switch (value) {
            case render::NormalConvention::directx_y_minus:
                return std::string{"DirectX Y-"};
            case render::NormalConvention::opengl_y_plus:
                return std::string{"OpenGL Y+"};
            }
            return std::string{"(invalid)"};
        };
        const auto alpha_mode_text = [](render::AlphaMode value) {
            switch (value) {
            case render::AlphaMode::opaque: return std::string{"opaque"};
            case render::AlphaMode::masked: return std::string{"masked"};
            case render::AlphaMode::blended: return std::string{"blended"};
            }
            return std::string{"(invalid)"};
        };
        const auto graph_node_kind_text = [](project::MaterialGraphNodeKind kind) {
            switch (kind) {
            case project::MaterialGraphNodeKind::constant_scalar:
                return std::string{"constant scalar"};
            case project::MaterialGraphNodeKind::constant_color:
                return std::string{"constant color"};
            case project::MaterialGraphNodeKind::parameter_scalar:
                return std::string{"scalar parameter"};
            case project::MaterialGraphNodeKind::parameter_color:
                return std::string{"color parameter"};
            case project::MaterialGraphNodeKind::texture_sample:
                return std::string{"texture sample"};
            case project::MaterialGraphNodeKind::surface_input:
                return std::string{"surface input"};
            case project::MaterialGraphNodeKind::add: return std::string{"add"};
            case project::MaterialGraphNodeKind::multiply: return std::string{"multiply"};
            case project::MaterialGraphNodeKind::mix: return std::string{"mix"};
            case project::MaterialGraphNodeKind::color_channel: return std::string{"color channel"};
            case project::MaterialGraphNodeKind::unsupported:
                return std::string{"unsupported"};
            }
            return std::string{"(invalid)"};
        };
        const auto graph_value_type_text = [](project::MaterialGraphValueType type) {
            switch (type) {
            case project::MaterialGraphValueType::scalar: return std::string{"scalar"};
            case project::MaterialGraphValueType::color: return std::string{"color"};
            case project::MaterialGraphValueType::normal: return std::string{"normal"};
            }
            return std::string{"(invalid)"};
        };
        const auto graph_surface_input_text = [](project::MaterialSurfaceInput input) {
            switch (input) {
            case project::MaterialSurfaceInput::unknown: return std::string{"unknown"};
            case project::MaterialSurfaceInput::curvature: return std::string{"curvature"};
            case project::MaterialSurfaceInput::thickness: return std::string{"thickness"};
            case project::MaterialSurfaceInput::contact: return std::string{"contact"};
            case project::MaterialSurfaceInput::weathering: return std::string{"weathering"};
            case project::MaterialSurfaceInput::edge_process:
                return std::string{"edge process"};
            case project::MaterialSurfaceInput::surface_domain:
                return std::string{"surface domain"};
            case project::MaterialSurfaceInput::material_stratigraphy:
                return std::string{"material stratigraphy"};
            case project::MaterialSurfaceInput::authored_mask:
                return std::string{"authored mask"};
            }
            return std::string{"(invalid)"};
        };
        const auto attribute_type_text = [](attributes::AttributeType type) {
            switch (type) {
            case attributes::AttributeType::boolean: return std::string{"boolean"};
            case attributes::AttributeType::int32: return std::string{"int32"};
            case attributes::AttributeType::uint32: return std::string{"uint32"};
            case attributes::AttributeType::float32: return std::string{"float32"};
            case attributes::AttributeType::float64: return std::string{"float64"};
            case attributes::AttributeType::vec2: return std::string{"vec2"};
            case attributes::AttributeType::vec3: return std::string{"vec3"};
            case attributes::AttributeType::vec4: return std::string{"vec4"};
            case attributes::AttributeType::color4: return std::string{"color4"};
            case attributes::AttributeType::string_id: return std::string{"string_id"};
            case attributes::AttributeType::object_id: return std::string{"object_id"};
            case attributes::AttributeType::vertex_id: return std::string{"vertex_id"};
            }
            return std::string{"unknown"};
        };
        const auto attribute_descriptor_text = [&attribute_type_text](
                const std::optional<attributes::AttributeLayerDescriptor>& descriptor) {
            if (!descriptor.has_value()) return std::string{"(absent)"};
            return std::string{attributes::domain_name(descriptor->domain)} + "/" +
                attribute_type_text(descriptor->type);
        };
        const auto bounded_source_label = [](std::string_view value) {
            constexpr std::size_t kMaxSourceLabelBytes = 64U;
            if (value.size() <= kMaxSourceLabelBytes) return std::string{value};
            std::size_t end = kMaxSourceLabelBytes;
            while (end > 0U && end < value.size() &&
                (static_cast<unsigned char>(value[end]) & 0xc0U) == 0x80U) {
                --end;
            }
            return std::string{value.substr(0U, end)} + "… (" +
                std::to_string(value.size() - end) + " more bytes)";
        };
        const auto uv_descriptor_text = [&bounded_source_label](
                const std::optional<attributes::UvSetDescriptor>& descriptor) {
            if (!descriptor.has_value()) return std::string{"(absent)"};
            return "name=" + bounded_source_label(descriptor->name) +
                " · layer=" + bounded_source_label(descriptor->layer_id) +
                " · editing=" + (descriptor->active_for_editing ? "yes" : "no") +
                " · render=" + (descriptor->active_for_render ? "yes" : "no") +
                " · lightmap=" + (descriptor->lightmap_candidate ? "yes" : "no") +
                " · tile policy v" + std::to_string(descriptor->tile_policy_version);
        };
        const auto append_transition = [](
                std::string& summary, std::string_view field,
                const std::string& before, const std::string& after) {
            summary += " · ";
            summary += field;
            summary += ": ";
            summary += before;
            summary += " → ";
            summary += after;
        };
        const auto number_text = [](double value) {
            std::array<char, 64U> buffer{};
            const auto converted = std::to_chars(
                buffer.data(), buffer.data() + buffer.size(),
                value, std::chars_format::general);
            if (converted.ec != std::errc{}) return std::string{"(unavailable)"};
            return std::string(buffer.data(), converted.ptr);
        };
        const auto transform_value = [&number_text](const core::Transform& transform) {
            return "T(" + number_text(transform.translation.x) + "," +
                number_text(transform.translation.y) + "," +
                number_text(transform.translation.z) + ") R(" +
                number_text(transform.rotation.x) + "," +
                number_text(transform.rotation.y) + "," +
                number_text(transform.rotation.z) + "," +
                number_text(transform.rotation.w) + ") S(" +
                number_text(transform.scale.x) + "," +
                number_text(transform.scale.y) + "," +
                number_text(transform.scale.z) + ")";
        };
        const auto object_field_value = [](const auto& state, auto field_value) {
            return state.has_value() ? field_value(*state) : std::string{"(absent)"};
        };
        const auto object_transform_value = [&transform_value](const agent::ObjectStateDetail& state) {
            return transform_value(state.local_transform);
        };
        const auto object_parent_value = [](const agent::ObjectStateDetail& state) {
            return state.parent.has_value()
                ? "#" + std::to_string(state.parent->value) : std::string{"(none)"};
        };
        const auto object_mesh_value = [](const agent::ObjectStateDetail& state) {
            return state.mesh_asset.has_value()
                ? "#" + std::to_string(*state.mesh_asset) : std::string{"(none)"};
        };
        const auto vec2_text = [&number_text](core::Vec2d value) {
            return "(" + number_text(value.x) + "," + number_text(value.y) + ")";
        };
        const auto vec3_text = [&number_text](core::Vec3d value) {
            return "(" + number_text(value.x) + "," + number_text(value.y) + "," +
                number_text(value.z) + ")";
        };
        const auto vec4_text = [&number_text](core::Vec4d value) {
            return "(" + number_text(value.x) + "," + number_text(value.y) + "," +
                number_text(value.z) + "," + number_text(value.w) + ")";
        };
        const auto texture_binding_text = [&vec2_text, &number_text,
                &texture_channel_text, &texture_interpretation_text,
                &normal_convention_text](const render::TextureRef& binding) {
            if (binding == render::TextureRef{}) return std::string{"(none)"};
            std::string channels;
            for (std::size_t index = 0U; index < binding.channels.rgba.size(); ++index) {
                if (index != 0U) channels += ",";
                channels += texture_channel_text(binding.channels.rgba[index]);
            }
            return "asset #" + std::to_string(binding.asset) + " · UV #" +
                std::to_string(binding.uv_set) + " · sampler #" +
                std::to_string(binding.sampler) + " · offset=" +
                vec2_text(binding.transform.offset) + " · scale=" +
                vec2_text(binding.transform.scale) + " · rotation=" +
                number_text(binding.transform.rotation) + " · pivot=" +
                vec2_text(binding.transform.pivot) + " · channels=" + channels +
                " · interpretation=" + texture_interpretation_text(binding.interpretation) +
                " · normal=" + normal_convention_text(binding.normal_convention);
        };
        const auto graph_node_text = [&graph_node_kind_text, &graph_value_type_text,
                &graph_surface_input_text, &number_text](
                const std::optional<project::MaterialGraphNode>& node) {
            if (!node.has_value()) return std::string{"(absent)"};
            std::string value = graph_node_kind_text(node->kind) + " · " +
                graph_value_type_text(node->value_type);
            if (!node->inputs.empty()) {
                value += " · inputs=[";
                for (std::size_t index = 0U; index < node->inputs.size(); ++index) {
                    if (index != 0U) value += ", ";
                    value += "#" + std::to_string(node->inputs[index]);
                }
                value += ']';
            }
            switch (node->kind) {
            case project::MaterialGraphNodeKind::constant_scalar:
            case project::MaterialGraphNodeKind::constant_color:
                value += " · constants=(";
                for (std::size_t index = 0U; index < node->constants.size(); ++index) {
                    if (index != 0U) value += ",";
                    value += number_text(node->constants[index]);
                }
                value += ')';
                break;
            case project::MaterialGraphNodeKind::parameter_scalar:
            case project::MaterialGraphNodeKind::parameter_color:
                value += " · parameter=" + node->parameter_name;
                break;
            case project::MaterialGraphNodeKind::texture_sample:
                value += " · texture=#" + std::to_string(node->texture_asset) +
                    " · UV=#" + std::to_string(node->uv_set);
                break;
            case project::MaterialGraphNodeKind::surface_input:
                value += " · surface=" + graph_surface_input_text(node->surface_input);
                break;
            case project::MaterialGraphNodeKind::color_channel:
                value += " · channel=" + number_text(node->constants[0]);
                break;
            case project::MaterialGraphNodeKind::unsupported:
                value += " · identity=" + node->unsupported_identity;
                break;
            case project::MaterialGraphNodeKind::add:
            case project::MaterialGraphNodeKind::multiply:
            case project::MaterialGraphNodeKind::mix:
                break;
            }
            return value;
        };
        const auto graph_outputs_text = [](
                const std::optional<project::MaterialGraphOutputs>& outputs) {
            if (!outputs.has_value()) return std::string{"(absent)"};
            const auto reference = [](std::uint64_t node) {
                return node == 0U ? std::string{"(unbound)"}
                                 : "#" + std::to_string(node);
            };
            const auto& value = *outputs;
            return "base color=" + reference(value.base_color) +
                ", alpha=" + reference(value.alpha) +
                ", roughness=" + reference(value.roughness) +
                ", metallic=" + reference(value.metallic) +
                ", normal=" + reference(value.normal) +
                ", occlusion=" + reference(value.occlusion) +
                ", emissive=" + reference(value.emissive) +
                ", transmission=" + reference(value.transmission) +
                ", subsurface=" + reference(value.subsurface) +
                ", sheen=" + reference(value.sheen) +
                ", anisotropy=" + reference(value.anisotropy) +
                ", clearcoat=" + reference(value.clearcoat) +
                ", clearcoat roughness=" + reference(value.clearcoat_roughness) +
                ", opacity=" + reference(value.opacity) +
                ", displacement=" + reference(value.displacement);
        };
        const auto material_binding_value = [](
                const std::optional<project::MaterialRegionAssignment>& assignment,
                const std::optional<std::string>& material_name) {
            if (!assignment.has_value()) return std::string{"(absent)"};
            std::string result = "#" + std::to_string(assignment->material);
            if (material_name.has_value()) result += " " + *material_name;
            result += " / variant ";
            result += assignment->variant.has_value()
                ? std::to_string(*assignment->variant) : std::string{"(none)"};
            return result;
        };
        const auto summarize_sidecar = [&digest_prefix](const agent::SidecarChange& change) {
            const std::string disposition = change.before_present == change.after_present
                ? "changed" : change.after_present ? "added" : "removed";
            return disposition + " · " + digest_prefix(change.before_digest) + " → " +
                digest_prefix(change.after_digest) + " · bytes " +
                std::to_string(change.before_bytes) + " → " +
                std::to_string(change.after_bytes);
        };
        const auto sidecar_merge_status = [](
                const std::optional<agent::SidecarChange>& left,
                const std::optional<agent::SidecarChange>& right) {
            if (left.has_value() && !right.has_value()) {
                return std::string{"current-only"};
            }
            if (!left.has_value() && right.has_value()) {
                return std::string{"speculative-only"};
            }
            if (!left.has_value()) return std::string{"unchanged"};
            const bool identical_result =
                left->after_present == right->after_present &&
                left->after_digest == right->after_digest &&
                left->after_bytes == right->after_bytes;
            return identical_result
                ? std::string{"identical edits"}
                : std::string{"contested"};
        };
        const auto append_side = [&](const agent::ProjectDiff& diff, bool is_current) {
            const auto quoted_text = [](std::string_view value) {
                return std::string{"\""} + std::string(value) + "\"";
            };
            if (diff.material_catalog_changed) {
                append_detail(is_current, "Material catalog",
                    "changed; record-level detail unavailable");
            }
            if (diff.project_metadata.changed) {
                const auto& metadata = diff.project_metadata;
                std::string changes;
                const auto append_transition_text = [&changes](
                        std::string_view label,
                        std::string before,
                        std::string after) {
                    if (!changes.empty()) changes += "; ";
                    changes += std::string(label) + " " + before + " → " + after;
                };
                if (metadata.name_changed) {
                    append_transition_text("name", quoted_text(metadata.before_name),
                        quoted_text(metadata.after_name));
                }
                if (metadata.source_namespace_changed) {
                    append_transition_text("source namespace",
                        quoted_text(metadata.before_source_namespace),
                        quoted_text(metadata.after_source_namespace));
                }
                if (metadata.evaluation_graph_changed) {
                    append_transition_text("evaluation graph digest",
                        metadata.before_evaluation_graph_digest.has_value()
                            ? digest_prefix(*metadata.before_evaluation_graph_digest)
                            : std::string{"(none)"},
                        metadata.after_evaluation_graph_digest.has_value()
                            ? digest_prefix(*metadata.after_evaluation_graph_digest)
                            : std::string{"(none)"});
                }
                append_detail(is_current, "Project metadata", std::move(changes));
            }
            if (diff.presentation_catalog_changed) {
                std::string changes = "changed · camera records " +
                    std::to_string(diff.presentation_camera_change_count) +
                    ", light records " +
                    std::to_string(diff.presentation_light_change_count) +
                    ", reference planes " +
                    std::to_string(diff.presentation_plane_change_count);
                if (!diff.presentation_records_details_available) {
                    changes += "; record identities unavailable";
                }
                if (diff.presentation_records_truncated) {
                    changes += "; record sample truncated";
                }
                append_detail(is_current, "Presentation catalog",
                    std::move(changes));
            }
            const auto presentation_record_kind_name = [](
                    agent::PresentationRecordKind kind) {
                switch (kind) {
                case agent::PresentationRecordKind::camera:
                    return std::string{"Camera"};
                case agent::PresentationRecordKind::light:
                    return std::string{"Light"};
                case agent::PresentationRecordKind::reference_plane:
                    return std::string{"Reference plane"};
                }
                return std::string{"Presentation record"};
            };
            const auto number_text = [](double value) {
                char buffer[64]{};
                const auto converted = std::to_chars(buffer, buffer + sizeof(buffer), value,
                    std::chars_format::general, std::numeric_limits<double>::max_digits10);
                return converted.ec == std::errc{}
                    ? std::string(buffer, converted.ptr) : std::string{"(invalid)"};
            };
            const auto vector_text = [&number_text](core::Vec3d value) {
                return "(" + number_text(value.x) + "," + number_text(value.y) + "," +
                    number_text(value.z) + ")";
            };
            const auto vector2_text = [&number_text](core::Vec2d value) {
                return "(" + number_text(value.x) + "," + number_text(value.y) + ")";
            };
            const auto camera_projection_name = [](project::CameraProjection value) {
                switch (value) {
                case project::CameraProjection::perspective: return std::string{"perspective"};
                case project::CameraProjection::orthographic: return std::string{"orthographic"};
                }
                return std::string{"invalid"};
            };
            const auto camera_purpose_name = [](project::CameraReviewPurpose value) {
                switch (value) {
                case project::CameraReviewPurpose::general: return std::string{"general"};
                case project::CameraReviewPurpose::familiarity_baseline:
                    return std::string{"familiarity baseline"};
                case project::CameraReviewPurpose::silhouette_review:
                    return std::string{"silhouette review"};
                case project::CameraReviewPurpose::screenshot_evidence:
                    return std::string{"screenshot evidence"};
                }
                return std::string{"invalid"};
            };
            const auto light_kind_name = [](project::AuthoredLightKind value) {
                switch (value) {
                case project::AuthoredLightKind::directional: return std::string{"directional"};
                case project::AuthoredLightKind::point: return std::string{"point"};
                case project::AuthoredLightKind::spot: return std::string{"spot"};
                case project::AuthoredLightKind::area: return std::string{"area"};
                }
                return std::string{"invalid"};
            };
            const auto light_normal_name = [](project::LightNormalState value) {
                switch (value) {
                case project::LightNormalState::steady: return std::string{"steady"};
                case project::LightNormalState::switchable:
                    return std::string{"switchable"};
                case project::LightNormalState::intermittent:
                    return std::string{"intermittent"};
                }
                return std::string{"invalid"};
            };
            const auto light_failure_name = [](project::LightFailureState value) {
                switch (value) {
                case project::LightFailureState::none: return std::string{"none"};
                case project::LightFailureState::dark: return std::string{"dark"};
                case project::LightFailureState::intermittent:
                    return std::string{"intermittent"};
                }
                return std::string{"invalid"};
            };
            const auto plane_view_name = [](project::ReferencePlaneView value) {
                switch (value) {
                case project::ReferencePlaneView::front: return std::string{"front"};
                case project::ReferencePlaneView::side: return std::string{"side"};
                case project::ReferencePlaneView::top: return std::string{"top"};
                case project::ReferencePlaneView::perspective:
                    return std::string{"perspective"};
                case project::ReferencePlaneView::camera_pinned:
                    return std::string{"camera pinned"};
                }
                return std::string{"invalid"};
            };
            const auto presentation_record_value = [&](
                    const agent::PresentationRecordChange& change,
                    bool before) {
                if (change.kind == agent::PresentationRecordKind::camera) {
                    const auto& camera = before ? change.camera_before : change.camera_after;
                    if (!camera.has_value()) return std::string{"(absent)"};
                    return "identity=" + quoted_text(camera->identity) +
                        ", bookmark=" + quoted_text(camera->bookmark_identity) +
                        ", reference=" + quoted_text(camera->reference_image_identity) +
                        ", projection=" + camera_projection_name(camera->projection) +
                        ", purpose=" + camera_purpose_name(camera->review_purpose) +
                        ", fov=" + number_text(camera->vertical_fov_radians) +
                        ", ortho height=" + number_text(camera->orthographic_height) +
                        ", near/far=" + number_text(camera->near_plane) + "/" +
                        number_text(camera->far_plane) +
                        ", active=" + (camera->active_for_review ? "yes" : "no") +
                        ", revision=" + std::to_string(camera->revision.value());
                }
                if (change.kind == agent::PresentationRecordKind::light) {
                    const auto& light = before ? change.light_before : change.light_after;
                    if (!light.has_value()) return std::string{"(absent)"};
                    return "identity=" + quoted_text(light->identity) +
                        ", semantic=" + quoted_text(light->semantic_class) +
                        ", kind=" + light_kind_name(light->kind) +
                        ", color=" + vector_text(light->linear_color) +
                        ", intensity=" + number_text(light->intensity) +
                        ", range=" + number_text(light->range) +
                        ", cones=" + number_text(light->inner_cone_radians) + "/" +
                        number_text(light->outer_cone_radians) +
                        ", area=" + number_text(light->area_width) + "x" +
                        number_text(light->area_height) +
                        ", color temperature=" + (light->color_temperature_kelvin.has_value()
                            ? number_text(*light->color_temperature_kelvin) + " K"
                            : std::string{"(none)"}) +
                        ", normal/failure=" + light_normal_name(light->normal_state) + "/" +
                        light_failure_name(light->failure_state) +
                        ", fixture/power/switch=" + quoted_text(light->fixture_owner) + "/" +
                        quoted_text(light->power_owner) + "/" + quoted_text(light->switch_owner) +
                        ", shadows/flicker=" + (light->casts_shadows ? "yes" : "no") + "/" +
                        (light->flicker_eligible ? "yes" : "no") +
                        ", revision=" + std::to_string(light->revision.value());
                }
                const auto& plane = before ? change.plane_before : change.plane_after;
                if (!plane.has_value()) return std::string{"(absent)"};
                std::string calibration = "(none)";
                if (plane->calibration.has_value()) {
                    calibration = "first=" + vector2_text(plane->calibration->first_pixel) +
                        ", second=" + vector2_text(plane->calibration->second_pixel) +
                        ", known distance=" +
                        number_text(plane->calibration->known_distance_meters);
                }
                std::string result = "identity=" + quoted_text(plane->identity) +
                    ", source=" + quoted_text(plane->source_asset_identity) +
                    ", locator=" + quoted_text(plane->source_locator) +
                    ", digest=" + plane->source_digest.hex().substr(0U, 12U) +
                    ", generation=" + std::to_string(plane->source_generation.value()) +
                    ", pixels=" + std::to_string(plane->image_width_pixels) + "x" +
                    std::to_string(plane->image_height_pixels) +
                    ", view=" + plane_view_name(plane->view) +
                    ", view set=" + quoted_text(plane->view_set_identity) +
                    ", camera=" + (plane->pinned_camera.has_value()
                        ? std::to_string(plane->pinned_camera->value)
                        : std::string{"(none)"}) +
                    ", origin=" + vector_text(plane->origin) +
                    ", normal=" + vector_text(plane->normal) +
                    ", up=" + vector_text(plane->up) +
                    ", camera local=" + (plane->camera_local_placement ? "yes" : "no") +
                    ", width=" + number_text(plane->width_meters) +
                    ", opacity=" + number_text(plane->opacity) +
                    ", visible/locked=" + (plane->visible ? "yes" : "no") + "/" +
                    (plane->locked ? "yes" : "no") +
                    ", calibration=" + calibration +
                    ", revision=" + std::to_string(plane->revision.value());
                return result;
            };
            for (const auto& change : diff.presentation_records) {
                std::string record = presentation_record_kind_name(change.kind);
                record += change.object.has_value()
                    ? " · object " + std::to_string(change.object->value)
                    : " · " + change.identity;
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += " · revision " + revision_text(change.before_revision) +
                    " → " + revision_text(change.after_revision) +
                    " · before {" + presentation_record_value(change, true) +
                    "} → after {" + presentation_record_value(change, false) + "}";
                append_detail(is_current, std::move(record), std::move(changes));
            }
            const auto spatial_field_source_text = [&](
                    const agent::SpatialFieldSourceSummary& field) {
                return "semantic=" + std::string(
                        spatial_field::field_semantic_name(field.semantic)) +
                    ", grid=" + std::to_string(field.width) + "x" +
                    std::to_string(field.height) +
                    ", origin=" + vector2_text(field.origin_uv) +
                    ", cell=" + number_text(field.cell_size) +
                    ", range=" + number_text(field.minimum_value) + ".." +
                    number_text(field.maximum_value) +
                    ", revision=" + std::to_string(field.source_revision.value()) +
                    ", digest=" + digest_prefix(field.digest) +
                    ", samples=" + std::to_string(field.sample_count);
            };
            const auto spatial_field_value_text = [](
                    const std::optional<double>& value,
                    const auto& number_formatter) {
                return value.has_value() ? number_formatter(*value)
                                         : std::string{"(absent)"};
            };
            for (const auto& change : diff.spatial_fields) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? spatial_field_source_text(*change.before) : std::string{"(absent)"}) +
                    "} → after {" + (change.after.has_value()
                    ? spatial_field_source_text(*change.after) : std::string{"(absent)"}) + "}";
                if (change.added || change.removed ||
                    change.sample_correspondence_available) {
                    changes += "; changed samples " +
                        std::to_string(change.changed_sample_count);
                    for (const auto& sample : change.samples) {
                        changes += "; (" + std::to_string(sample.u) + "," +
                            std::to_string(sample.v) + ") " +
                            spatial_field_value_text(sample.before, number_text) + " → " +
                            spatial_field_value_text(sample.after, number_text);
                    }
                    if (change.samples_truncated) {
                        changes += "; sample values truncated";
                    }
                } else {
                    changes += "; sample comparison unavailable because grid geometry changed";
                }
                append_detail(is_current, "Spatial field · " + change.identity,
                    std::move(changes));
            }
            if (diff.source_asset_registry_changed) {
                std::string registry_changes = "changed · source records " +
                    std::to_string(diff.changed_source_asset_record_count());
                if (!diff.source_asset_record_details_available) {
                    registry_changes += "; active record details unavailable";
                }
                if (diff.source_asset_records_truncated) {
                    registry_changes += "; record sample truncated";
                }
                append_detail(is_current, "Source asset registry",
                    std::move(registry_changes));
            }
            const auto source_asset_kind_name = [](assets::SourceAssetKind kind) {
                switch (kind) {
                case assets::SourceAssetKind::mesh: return std::string{"mesh"};
                case assets::SourceAssetKind::material: return std::string{"material"};
                case assets::SourceAssetKind::texture: return std::string{"texture"};
                case assets::SourceAssetKind::image: return std::string{"image"};
                case assets::SourceAssetKind::audio: return std::string{"audio"};
                case assets::SourceAssetKind::terrain: return std::string{"terrain"};
                case assets::SourceAssetKind::other: return std::string{"other"};
                }
                return std::string{"invalid"};
            };
            const auto source_domain_name = [](assets::SourceAssetDomain domain) {
                switch (domain) {
                case assets::SourceAssetDomain::geometry:
                    return std::string{"geometry"};
                case assets::SourceAssetDomain::hierarchy:
                    return std::string{"hierarchy"};
                case assets::SourceAssetDomain::material:
                    return std::string{"material"};
                }
                return std::string{"invalid"};
            };
            const auto source_asset_options_text = [&number_text](
                    const assets::SourceImportOptions& options) {
                const auto yes_no = [](bool value) {
                    return value ? std::string{"yes"} : std::string{"no"};
                };
                return "units=" + number_text(options.meters_per_source_unit) +
                    ", up-axis=" + std::to_string(options.up_axis) +
                    ", right-handed=" + yes_no(options.right_handed) +
                    ", triangulate=" + yes_no(options.triangulate) +
                    ", hierarchy/materials/normals=" +
                    yes_no(options.import_hierarchy) + "/" +
                    yes_no(options.import_materials) + "/" +
                    yes_no(options.import_normals) +
                    ", weld=" + yes_no(options.weld_vertices) +
                    ", weld tolerance=" + number_text(options.weld_tolerance_meters);
            };
            const auto source_asset_record_summary_text = [&] (
                    const agent::SourceAssetRecordSummary& source) {
                std::string result = "kind=" + source_asset_kind_name(source.kind) +
                    ", path=" + quoted_text(source.relative_source_path) +
                    ", generation=" + std::to_string(source.source_generation.value()) +
                    ", source=" + source.source_digest.hex().substr(0U, 12U) +
                    ", importer=" + quoted_text(source.importer_identity) + " v" +
                    std::to_string(source.importer_version) +
                    ", options={" + source_asset_options_text(source.options) + "}" +
                    ", artifact=" + quoted_text(source.artifact_identity) + "/" +
                    source.artifact_digest.hex().substr(0U, 12U) +
                    ", record=" + source.record_digest.hex().substr(0U, 12U);
                if (!source.domain_digests.empty()) {
                    result += ", domains={";
                    for (std::size_t index = 0U; index < source.domain_digests.size(); ++index) {
                        if (index != 0U) result += ", ";
                        result += source_domain_name(source.domain_digests[index].domain) +
                            ":" + source.domain_digests[index].digest.hex().substr(0U, 12U);
                    }
                    result += "}";
                }
                const auto append_labels = [&quoted_text](std::string& output,
                        std::string_view label,
                        std::size_t count,
                        const std::vector<std::string>& sample,
                        bool truncated) {
                    output += ", " + std::string(label) + "=" + std::to_string(count) + " [";
                    for (std::size_t index = 0U; index < sample.size(); ++index) {
                        if (index != 0U) output += ", ";
                        output += quoted_text(sample[index]);
                    }
                    output += "]";
                    if (truncated) output += " (sample truncated)";
                };
                append_labels(result, "tags", source.authored_tag_count,
                    source.authored_tag_sample, source.authored_tags_truncated);
                append_labels(result, "dependencies", source.dependency_count,
                    source.dependency_sample, source.dependencies_truncated);
                if (source.botanical_receipt.has_value()) {
                    result += ", botanical receipt=" +
                        source.botanical_receipt->job_identity_digest.hex().substr(0U, 12U) +
                        "/" + source.botanical_receipt->input_artifact_digest.hex().substr(0U, 12U) +
                        "/" + source.botanical_receipt->output_artifact_digest.hex().substr(0U, 12U);
                }
                return result;
            };
            for (const auto& change : diff.source_asset_records) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? source_asset_record_summary_text(*change.before)
                    : std::string{"(absent)"}) +
                    "} → after {" + (change.after.has_value()
                    ? source_asset_record_summary_text(*change.after)
                    : std::string{"(absent)"}) + "}";
                append_detail(is_current, "Source asset · " + change.identity,
                    std::move(changes));
            }
            const auto compatibility_tags_text = [&quoted_text](
                    std::size_t count,
                    const std::vector<connection::PortCompatibilityTag>& sample,
                    bool truncated) {
                std::string result = std::to_string(count) + " [";
                for (std::size_t index = 0U; index < sample.size(); ++index) {
                    if (index != 0U) result += ", ";
                    result += quoted_text(sample[index].space) + ":" +
                        quoted_text(sample[index].term);
                }
                result += "]";
                if (truncated) result += " (sample truncated)";
                return result;
            };
            const auto capability_text = [&quoted_text](
                    std::size_t count, const std::vector<std::string>& sample,
                    bool truncated) {
                std::string result = std::to_string(count) + " [";
                for (std::size_t index = 0U; index < sample.size(); ++index) {
                    if (index != 0U) result += ", ";
                    result += quoted_text(sample[index]);
                }
                result += "]";
                if (truncated) result += " (sample truncated)";
                return result;
            };
            const auto connection_port_text = [&](const agent::ConnectionPortSourceSummary& port) {
                return "owner=#" + std::to_string(port.owner_object) +
                    ", frame=" + quoted_text(port.frame_identity) +
                    ", parent=" + (port.parent_frame.has_value()
                        ? quoted_text(*port.parent_frame) : std::string{"(root)"}) +
                    ", local=" + transform_value(port.transform_to_parent) +
                    ", convention=" + quoted_text(port.coordinate_convention) +
                    ", compatibility tags=" + compatibility_tags_text(
                        port.compatibility_tag_count, port.compatibility_tag_sample,
                        port.compatibility_tags_truncated) +
                    ", required capabilities=" + capability_text(
                        port.required_capability_count, port.required_capability_sample,
                        port.required_capabilities_truncated) +
                    ", offered capabilities=" + capability_text(
                        port.offered_capability_count, port.offered_capability_sample,
                        port.offered_capabilities_truncated) +
                    ", record=" + port.record_digest.hex().substr(0U, 12U);
            };
            const auto connection_edge_text = [&](const agent::ConnectionEdgeSourceSummary& edge) {
                return "ports=#" + std::to_string(edge.first_port) + "/#" +
                    std::to_string(edge.second_port) + ", kind=" +
                    std::string(connection::connection_kind_name(edge.kind)) +
                    ", shared compatibility tags=" + compatibility_tags_text(
                        edge.shared_tag_count, edge.shared_tag_sample,
                        edge.shared_tags_truncated) +
                    ", first satisfied requirements=" + capability_text(
                        edge.first_requirement_count, edge.first_requirement_sample,
                        edge.first_requirements_truncated) +
                    ", second satisfied requirements=" + capability_text(
                        edge.second_requirement_count, edge.second_requirement_sample,
                        edge.second_requirements_truncated) +
                    ", record=" + edge.record_digest.hex().substr(0U, 12U);
            };
            const auto& connection_graph = diff.connection_port_graph;
            if (connection_graph.changed) {
                constexpr std::size_t kMaxConnectionPortRowsPerSide = 4U;
                constexpr std::size_t kMaxConnectionEdgeRowsPerSide = 4U;
                const bool connection_rows_truncated =
                    connection_graph.ports.size() > kMaxConnectionPortRowsPerSide ||
                    connection_graph.edges.size() > kMaxConnectionEdgeRowsPerSide;
                std::string graph_changes = "changed · ports " +
                    std::to_string(connection_graph.before_port_count) + " → " +
                    std::to_string(connection_graph.after_port_count) +
                    " · edges " + std::to_string(connection_graph.before_edge_count) +
                    " → " + std::to_string(connection_graph.after_edge_count) +
                    " · changed port records " +
                    std::to_string(connection_graph.changed_port_count) +
                    " · changed edge records " +
                    std::to_string(connection_graph.changed_edge_count);
                if (connection_graph.before_digest.has_value() &&
                    connection_graph.after_digest.has_value()) {
                    graph_changes += " · digest " +
                        connection_graph.before_digest->hex().substr(0U, 12U) +
                        " → " + connection_graph.after_digest->hex().substr(0U, 12U);
                }
                if (!connection_graph.details_available) {
                    graph_changes += " · record-level details unavailable";
                }
                if (connection_graph.ports_truncated || connection_graph.edges_truncated) {
                    graph_changes += " · record samples truncated";
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                }
                if (connection_rows_truncated) {
                    graph_changes += " · this view shows at most 4 port and 4 edge records per side";
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                }
                graph_changes += " · structural compatibility evidence only; runtime/game acceptance is separate";
                append_detail(is_current, "Connection port graph", std::move(graph_changes));
            }
            for (std::size_t index = 0U;
                 index < std::min<std::size_t>(connection_graph.ports.size(), 4U); ++index) {
                const auto& change = connection_graph.ports[index];
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? connection_port_text(*change.before) : std::string{"(absent)"}) +
                    "} → after {" + (change.after.has_value()
                    ? connection_port_text(*change.after) : std::string{"(absent)"}) + "}";
                append_detail(is_current, "Connection port · #" +
                    std::to_string(change.identity), std::move(changes));
            }
            for (std::size_t index = 0U;
                 index < std::min<std::size_t>(connection_graph.edges.size(), 4U); ++index) {
                const auto& change = connection_graph.edges[index];
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? connection_edge_text(*change.before) : std::string{"(absent)"}) +
                    "} → after {" + (change.after.has_value()
                    ? connection_edge_text(*change.after) : std::string{"(absent)"}) + "}";
                append_detail(is_current, "Connection edge · #" +
                    std::to_string(change.identity), std::move(changes));
            }
            const auto project_standard_category_name = [](
                    project::ProjectStandardCategory category) {
                switch (category) {
                case project::ProjectStandardCategory::interior_door_width:
                    return std::string{"interior door width"};
                case project::ProjectStandardCategory::guest_room_wall_height:
                    return std::string{"guest room wall height"};
                case project::ProjectStandardCategory::stair_rise:
                    return std::string{"stair rise"};
                case project::ProjectStandardCategory::stair_run:
                    return std::string{"stair run"};
                case project::ProjectStandardCategory::bevel_width:
                    return std::string{"bevel width"};
                case project::ProjectStandardCategory::texel_density:
                    return std::string{"texel density"};
                case project::ProjectStandardCategory::lightmap_density:
                    return std::string{"lightmap density"};
                case project::ProjectStandardCategory::grid_increment:
                    return std::string{"grid increment"};
                case project::ProjectStandardCategory::material_family:
                    return std::string{"material family"};
                case project::ProjectStandardCategory::naming_policy:
                    return std::string{"naming policy"};
                case project::ProjectStandardCategory::collision_profile:
                    return std::string{"collision profile"};
                case project::ProjectStandardCategory::common_socket:
                    return std::string{"common socket"};
                case project::ProjectStandardCategory::unit_convention:
                    return std::string{"unit convention"};
                }
                return std::string{"invalid"};
            };
            const auto project_standard_summary_text = [&number_text,
                    &project_standard_category_name, &quoted_text](
                    const agent::ProjectAuthoringStandardSummary& standard) {
                std::string result = "label=" + quoted_text(standard.label) +
                    ", category=" + project_standard_category_name(standard.category) +
                    ", value=" + quoted_text(standard.value) +
                    ", unit=" + quoted_text(standard.unit) +
                    ", rationale=" + std::to_string(standard.rationale_byte_count) +
                    " bytes / " + standard.rationale_digest.hex().substr(0U, 12U) +
                    ", record=" + standard.record_digest.hex().substr(0U, 12U);
                if (standard.evidence.has_value()) {
                    const auto& evidence = *standard.evidence;
                    result += ", evidence revision=" +
                        std::to_string(evidence.source_revision.value()) +
                        ", tolerance=" + number_text(evidence.tolerance_meters) +
                        "m, measurements=" + std::to_string(evidence.measurement_count) +
                        ", evidence digest=" + evidence.digest.hex().substr(0U, 12U) + " [";
                    for (std::size_t index = 0U; index < evidence.measurements.size(); ++index) {
                        if (index != 0U) result += ", ";
                        const auto& measurement = evidence.measurements[index];
                        result += "object #" + std::to_string(measurement.object_id) +
                            "/mesh #" + std::to_string(measurement.mesh_asset) +
                            " r" + std::to_string(measurement.mesh_revision.value()) +
                            "=" + number_text(measurement.measured_value_meters) + "m";
                    }
                    result += "]";
                    if (evidence.measurements_truncated) result += " (sample truncated)";
                }
                return result;
            };
            const auto& standards = diff.authoring_standards;
            if (standards.changed) {
                std::string standard_changes = "changed · records " +
                    std::to_string(standards.before_record_count) + " → " +
                    std::to_string(standards.after_record_count) +
                    " · changed records " + std::to_string(standards.changed_record_count);
                if (standards.before_digest.has_value() && standards.after_digest.has_value()) {
                    standard_changes += " · digest " +
                        standards.before_digest->hex().substr(0U, 12U) + " → " +
                        standards.after_digest->hex().substr(0U, 12U);
                }
                if (!standards.details_available) {
                    standard_changes += " · record-level details unavailable";
                }
                if (standards.records_truncated) {
                    standard_changes += " · record sample truncated";
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                }
                append_detail(is_current, "Project authoring standards",
                    std::move(standard_changes));
            }
            for (const auto& change : standards.records) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? project_standard_summary_text(*change.before)
                    : std::string{"(absent)"}) + "} → after {" +
                    (change.after.has_value()
                        ? project_standard_summary_text(*change.after)
                        : std::string{"(absent)"}) + "}";
                append_detail(is_current, "Project standard · " + change.identity,
                    std::move(changes));
            }
            if (diff.world_model.changed) {
                const auto world_model_summary_text = [](const auto& summary) {
                    return "areas=" + std::to_string(summary.areas) +
                        ", paths=" + std::to_string(summary.paths) +
                        ", regions=" + std::to_string(summary.regions) +
                        ", structure graphs=" + std::to_string(summary.structure_graphs) +
                        ", instance fields=" + std::to_string(summary.instance_fields) +
                        ", variant layers=" + std::to_string(summary.variant_layers) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                };
                const auto& world = diff.world_model;
                std::string world_changes = "changed · before {" +
                    (world.before.has_value()
                        ? world_model_summary_text(*world.before)
                        : std::string{"(unavailable)"}) + "} → after {" +
                    (world.after.has_value()
                        ? world_model_summary_text(*world.after)
                        : std::string{"(unavailable)"}) + "}";
                if (!world.details_available) {
                    world_changes += " · canonical model digest unavailable";
                }
                world_changes += "; regions changed=" +
                    std::to_string(world.changed_region_count) + " (" +
                    std::to_string(world.before_region_count) + "→" +
                    std::to_string(world.after_region_count) + ")";
                world_changes += "; areas changed=" +
                    std::to_string(world.changed_area_count) + " (" +
                    std::to_string(world.before_area_count) + "→" +
                    std::to_string(world.after_area_count) + ")";
                world_changes += "; paths changed=" +
                    std::to_string(world.changed_path_count) + " (" +
                    std::to_string(world.before_path_count) + "→" +
                    std::to_string(world.after_path_count) + ")";
                world_changes += "; instance fields changed=" +
                    std::to_string(world.changed_instance_field_count) + " (" +
                    std::to_string(world.before_instance_field_count) + "→" +
                    std::to_string(world.after_instance_field_count) + ")";
                world_changes += "; variant layers changed=" +
                    std::to_string(world.changed_variant_layer_count) + " (" +
                    std::to_string(world.before_variant_layer_count) + "→" +
                    std::to_string(world.after_variant_layer_count) + ")";
                world_changes += "; structure graphs changed=" +
                    std::to_string(world.changed_structure_graph_count) + " (" +
                    std::to_string(world.before_structure_graph_count) + "→" +
                    std::to_string(world.after_structure_graph_count) + ")";
                if (world.region_records_truncated) {
                    world_changes += " · region sample truncated";
                }
                if (world.areas_truncated) {
                    world_changes += " · area sample truncated";
                }
                if (world.paths_truncated) {
                    world_changes += " · path sample truncated";
                }
                if (world.instance_fields_truncated) {
                    world_changes += " · instance-field sample truncated";
                }
                if (world.variant_layers_truncated) {
                    world_changes += " · variant-layer sample truncated";
                }
                if (world.structure_graphs_truncated) {
                    world_changes += " · structure-graph sample truncated";
                }
                if (!world.area_details_available) {
                    world_changes += " · one or more area summaries unavailable";
                }
                if (!world.path_details_available) {
                    world_changes += " · one or more path summaries unavailable";
                }
                if (!world.instance_field_details_available) {
                    world_changes += " · one or more instance-field summaries unavailable";
                }
                if (!world.variant_layer_details_available) {
                    world_changes += " · one or more variant-layer summaries unavailable";
                }
                if (!world.structure_graph_details_available) {
                    world_changes += " · one or more graph summaries unavailable";
                }
                append_detail(is_current, "World model", std::move(world_changes));
                const auto id_sample_text = [](const auto& ids) {
                    std::string result = "[";
                    for (std::size_t index = 0U; index < ids.size(); ++index) {
                        if (index != 0U) result += ", ";
                        result += "#" + std::to_string(ids[index]);
                    }
                    return result + "]";
                };
                const auto region_summary_text = [&id_sample_text](const auto& summary) {
                    std::string result = "revision=" + std::to_string(summary.revision) +
                        ", cell=(" + std::to_string(summary.cell_x) + "," +
                        std::to_string(summary.cell_y) + ")" +
                        ", areas=" + std::to_string(summary.area_count) + " " +
                        id_sample_text(summary.area_id_sample) +
                        ", paths=" + std::to_string(summary.path_count) + " " +
                        id_sample_text(summary.path_id_sample) +
                        ", neighbors=" + std::to_string(summary.neighbor_count) + " " +
                        id_sample_text(summary.neighbor_id_sample) +
                        ", cross-region paths=" +
                        std::to_string(summary.cross_region_path_count) + " " +
                        id_sample_text(summary.cross_region_path_id_sample);
                    if (summary.membership_ids_truncated) {
                        result += " · membership IDs truncated";
                    }
                    return result;
                };
                for (const auto& change : world.regions) {
                    std::string changes = presence(change.added, change.removed);
                    if (changes.empty()) changes = "changed";
                    changes += "; before {" + (change.before.has_value()
                        ? region_summary_text(*change.before) : std::string{"(absent)"}) +
                        "} → after {" + (change.after.has_value()
                            ? region_summary_text(*change.after)
                            : std::string{"(absent)"}) + "}";
                    append_detail(is_current,
                        "World region · #" + std::to_string(change.id.value),
                        std::move(changes));
                    if ((change.before.has_value() &&
                            change.before->membership_ids_truncated) ||
                        (change.after.has_value() &&
                            change.after->membership_ids_truncated)) {
                        if (is_current) result.current_truncated = true;
                        else result.speculative_truncated = true;
                    }
                }
                if (world.region_records_truncated) {
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                }
                const auto area_summary_text = [&quoted_text](const auto& summary) {
                    std::string result = "type=" + quoted_text(summary.semantic_type) +
                        ", geometry=" + std::string(carto::world::authoring_binding_kind_name(
                            summary.geometry_kind)) + "#" +
                        std::to_string(summary.geometry_identity) +
                        ", parent=" + (summary.parent_id.has_value()
                            ? "#" + std::to_string(*summary.parent_id)
                            : std::string{"(none)"}) +
                        ", tags=" + std::to_string(summary.tag_count) + " [";
                    for (std::size_t index = 0U; index < summary.tag_sample.size(); ++index) {
                        if (index != 0U) result += ", ";
                        result += quoted_text(summary.tag_sample[index]);
                    }
                    result += "], bytes=" + std::to_string(summary.serialized_bytes) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                    if (summary.tags_truncated) result += " · tags truncated";
                    return result;
                };
                for (const auto& change : world.areas) {
                    std::string changes = presence(change.added, change.removed);
                    if (changes.empty()) changes = "changed";
                    changes += "; before {" + (change.before.has_value()
                        ? area_summary_text(*change.before)
                        : std::string{"(absent or unavailable)"}) +
                        "} → after {" + (change.after.has_value()
                            ? area_summary_text(*change.after)
                            : std::string{"(absent or unavailable)"}) + "}";
                    append_detail(is_current,
                        "World area · #" + std::to_string(change.id.value),
                        std::move(changes));
                    if ((change.before.has_value() && change.before->tags_truncated) ||
                        (change.after.has_value() && change.after->tags_truncated)) {
                        if (is_current) result.current_truncated = true;
                        else result.speculative_truncated = true;
                    }
                }
                if (world.areas_truncated) {
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                }
                const auto path_summary_text = [&quoted_text, &vector_text, &number_text](
                        const auto& summary) {
                    std::string result = "type=" + quoted_text(summary.semantic_type) +
                        ", start=" + (summary.start_area_id.has_value()
                            ? "#" + std::to_string(*summary.start_area_id)
                            : std::string{"(none)"}) +
                        ", end=" + (summary.end_area_id.has_value()
                            ? "#" + std::to_string(*summary.end_area_id)
                            : std::string{"(none)"}) +
                        ", width=" + number_text(summary.width) +
                        ", closed=" + (summary.closed ? "yes" : "no") +
                        ", points=" + std::to_string(summary.control_point_count) + " [";
                    for (std::size_t index = 0U;
                         index < summary.control_point_sample.size(); ++index) {
                        if (index != 0U) result += ", ";
                        result += vector_text(summary.control_point_sample[index]);
                    }
                    result += "], bytes=" + std::to_string(summary.serialized_bytes) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                    if (summary.control_points_truncated) result += " · points truncated";
                    return result;
                };
                for (const auto& change : world.paths) {
                    std::string changes = presence(change.added, change.removed);
                    if (changes.empty()) changes = "changed";
                    changes += "; before {" + (change.before.has_value()
                        ? path_summary_text(*change.before)
                        : std::string{"(absent or unavailable)"}) +
                        "} → after {" + (change.after.has_value()
                            ? path_summary_text(*change.after)
                            : std::string{"(absent or unavailable)"}) + "}";
                    append_detail(is_current,
                        "World path · #" + std::to_string(change.id.value),
                        std::move(changes));
                    if ((change.before.has_value() &&
                            change.before->control_points_truncated) ||
                        (change.after.has_value() &&
                            change.after->control_points_truncated)) {
                        if (is_current) result.current_truncated = true;
                        else result.speculative_truncated = true;
                    }
                }
                if (world.paths_truncated) {
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                }
                const auto instance_field_summary_text = [
                        &quoted_text, &vector_text, &id_sample_text](
                        const auto& summary) {
                    std::string result = "type=" + quoted_text(summary.semantic_type) +
                        ", area=" + (summary.area_id.has_value()
                            ? "#" + std::to_string(*summary.area_id)
                            : std::string{"(none)"}) +
                        ", bounds=" + vector_text(summary.bounds_minimum) + "→" +
                        vector_text(summary.bounds_maximum) +
                        ", recipe=" + quoted_text(summary.recipe_identity) + "/" +
                        summary.recipe_digest.hex().substr(0U, 12U) +
                        ", seed=" + std::to_string(summary.seed) +
                        ", maximum=" + std::to_string(summary.maximum_instances) +
                        ", suppressed=" + std::to_string(summary.suppressed_instance_count) +
                        " " + id_sample_text(summary.suppressed_instance_sample) +
                        ", geometry evidence=" + (summary.geometry_evidence.has_value()
                            ? summary.geometry_evidence->hex().substr(0U, 12U)
                            : std::string{"(none)"}) +
                        ", material intent=" + quoted_text(summary.physical_material_intent) +
                        ", construction=" + quoted_text(summary.construction_profile) +
                        ", surface=" + quoted_text(summary.surface_domain_identity) +
                        ", bytes=" + std::to_string(summary.serialized_bytes) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                    if (summary.suppressed_instances_truncated) {
                        result += " · suppressed IDs truncated";
                    }
                    return result;
                };
                for (const auto& change : world.instance_fields) {
                    std::string changes = presence(change.added, change.removed);
                    if (changes.empty()) changes = "changed";
                    changes += "; before {" + (change.before.has_value()
                        ? instance_field_summary_text(*change.before)
                        : std::string{"(absent or unavailable)"}) +
                        "} → after {" + (change.after.has_value()
                            ? instance_field_summary_text(*change.after)
                            : std::string{"(absent or unavailable)"}) + "}";
                    append_detail(is_current,
                        "World instance field · #" + std::to_string(change.id.value),
                        std::move(changes));
                    if ((change.before.has_value() &&
                            change.before->suppressed_instances_truncated) ||
                        (change.after.has_value() &&
                            change.after->suppressed_instances_truncated)) {
                        if (is_current) result.current_truncated = true;
                        else result.speculative_truncated = true;
                    }
                }
                if (world.instance_fields_truncated) {
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                }
                const auto variant_layer_summary_text = [&quoted_text](const auto& summary) {
                    std::string result = "name=" + quoted_text(summary.name) +
                        ", base revision=" +
                        std::to_string(summary.base_project_revision) +
                        ", edits=" + std::to_string(summary.edit_count) + " [";
                    for (std::size_t index = 0U; index < summary.edit_sample.size(); ++index) {
                        if (index != 0U) result += "; ";
                        const auto& edit = summary.edit_sample[index];
                        result += std::string(carto::world::variant_target_kind_name(
                            edit.target_kind)) + "#" + std::to_string(edit.target_identity) +
                            " " + std::string(carto::world::variant_operation_name(
                                edit.operation)) +
                            " " + quoted_text(edit.property) + "=" +
                            quoted_text(edit.value_sample) + " (" +
                            std::to_string(edit.value_bytes) + " bytes, digest=" +
                            edit.value_digest.hex().substr(0U, 12U) + ")";
                        if (edit.value_truncated) result += " [value sample truncated]";
                    }
                    result += "], bytes=" + std::to_string(summary.serialized_bytes) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                    if (summary.edits_truncated) result += " · edit sample truncated";
                    return result;
                };
                for (const auto& change : world.variant_layers) {
                    std::string changes = presence(change.added, change.removed);
                    if (changes.empty()) changes = "changed";
                    changes += "; before {" + (change.before.has_value()
                        ? variant_layer_summary_text(*change.before)
                        : std::string{"(absent or unavailable)"}) +
                        "} → after {" + (change.after.has_value()
                            ? variant_layer_summary_text(*change.after)
                            : std::string{"(absent or unavailable)"}) + "}";
                    append_detail(is_current,
                        "World variant layer · #" + std::to_string(change.id.value),
                        std::move(changes));
                    const auto sample_truncated = [](const auto& summary) {
                        return summary.has_value() && (summary->edits_truncated ||
                            std::any_of(summary->edit_sample.begin(),
                                summary->edit_sample.end(), [](const auto& edit) {
                                    return edit.value_truncated;
                                }));
                    };
                    if (sample_truncated(change.before) || sample_truncated(change.after)) {
                        if (is_current) result.current_truncated = true;
                        else result.speculative_truncated = true;
                    }
                }
                if (world.variant_layers_truncated) {
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                }
                const auto graph_summary_text = [&id_sample_text, &quoted_text](
                        const auto& summary) {
                    std::string result = "type=" + quoted_text(summary.semantic_type) +
                        ", bytes=" + std::to_string(summary.serialized_bytes) +
                        ", nodes=" + std::to_string(summary.node_count) + " " +
                        id_sample_text(summary.node_id_sample) +
                        ", edges=" + std::to_string(summary.edge_count) + " " +
                        id_sample_text(summary.edge_id_sample) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                    if (summary.ids_truncated) result += " · IDs truncated";
                    return result;
                };
                for (const auto& change : world.structure_graphs) {
                    std::string changes = presence(change.added, change.removed);
                    if (changes.empty()) changes = "changed";
                    changes += "; before {" + (change.before.has_value()
                        ? graph_summary_text(*change.before)
                        : std::string{"(details unavailable or absent)"}) +
                        "} → after {" + (change.after.has_value()
                            ? graph_summary_text(*change.after)
                            : std::string{"(details unavailable or absent)"}) + "}";
                    append_detail(is_current,
                        "World structure graph · #" + std::to_string(change.id.value),
                        std::move(changes));
                    if ((change.before.has_value() && change.before->ids_truncated) ||
                        (change.after.has_value() && change.after->ids_truncated)) {
                        if (is_current) result.current_truncated = true;
                        else result.speculative_truncated = true;
                    }
                }
                if (world.structure_graphs_truncated) {
                    if (is_current) result.current_truncated = true;
                    else result.speculative_truncated = true;
                }
            }
            if (diff.scientific_model.changed) {
                const auto scientific_summary_text = [](const auto& summary) {
                    std::string result = "bytes=" + std::to_string(summary.serialized_bytes) +
                        ", regions=" + std::to_string(summary.regions) +
                        ", boundaries=" + std::to_string(summary.boundaries) +
                        ", interfaces=" + std::to_string(summary.interfaces) +
                        ", sources=" + std::to_string(summary.sources) +
                        ", loads=" + std::to_string(summary.loads) +
                        ", parameters=" + std::to_string(summary.parameters) +
                        ", fields=" + std::to_string(summary.fields) +
                        ", probes=" + std::to_string(summary.probes) +
                        ", studies=" + std::to_string(summary.studies) +
                        ", result sets=" + std::to_string(summary.result_sets) +
                        ", extensions={";
                    for (std::size_t index = 0U;
                         index < summary.populated_extensions.size(); ++index) {
                        if (index != 0U) result += ", ";
                        result += summary.populated_extensions[index];
                    }
                    result += "}, digest=" + summary.digest.hex().substr(0U, 12U);
                    return result;
                };
                const auto& scientific = diff.scientific_model;
                std::string scientific_changes = "changed · before {" +
                    (scientific.before.has_value()
                        ? scientific_summary_text(*scientific.before)
                        : std::string{"(unavailable)"}) + "} → after {" +
                    (scientific.after.has_value()
                        ? scientific_summary_text(*scientific.after)
                        : std::string{"(unavailable)"}) +
                    "} · scientific record values are not projected";
                append_detail(is_current, "Scientific model", std::move(scientific_changes));
            }
            const auto procedural_kind_name = [](agent::ProceduralSourceKind kind) {
                switch (kind) {
                case agent::ProceduralSourceKind::curve_path: return std::string{"Curve path"};
                case agent::ProceduralSourceKind::road: return std::string{"Road source"};
                case agent::ProceduralSourceKind::sweep: return std::string{"Sweep source"};
                case agent::ProceduralSourceKind::sign_text: return std::string{"Sign-text source"};
                }
                return std::string{"Procedural source"};
            };
            const auto road_surface_name = [](project::RoadSurfaceClass value) {
                switch (value) {
                case project::RoadSurfaceClass::asphalt: return std::string{"asphalt"};
                case project::RoadSurfaceClass::concrete: return std::string{"concrete"};
                case project::RoadSurfaceClass::gravel: return std::string{"gravel"};
                case project::RoadSurfaceClass::dirt: return std::string{"dirt"};
                case project::RoadSurfaceClass::trail: return std::string{"trail"};
                }
                return std::string{"invalid"};
            };
            const auto road_function_name = [](project::RoadFunctionClass value) {
                switch (value) {
                case project::RoadFunctionClass::local: return std::string{"local"};
                case project::RoadFunctionClass::collector: return std::string{"collector"};
                case project::RoadFunctionClass::arterial: return std::string{"arterial"};
                case project::RoadFunctionClass::service: return std::string{"service"};
                case project::RoadFunctionClass::driveway: return std::string{"driveway"};
                case project::RoadFunctionClass::pedestrian: return std::string{"pedestrian"};
                }
                return std::string{"invalid"};
            };
            const auto road_access_name = [](project::RoadAccessState value) {
                switch (value) {
                case project::RoadAccessState::open: return std::string{"open"};
                case project::RoadAccessState::restricted: return std::string{"restricted"};
                case project::RoadAccessState::closed: return std::string{"closed"};
                }
                return std::string{"invalid"};
            };
            const auto road_drainage_name = [](project::RoadDrainageIntent value) {
                switch (value) {
                case project::RoadDrainageIntent::none: return std::string{"none"};
                case project::RoadDrainageIntent::roadside_ditch:
                    return std::string{"roadside ditch"};
                case project::RoadDrainageIntent::culvert: return std::string{"culvert"};
                case project::RoadDrainageIntent::swale_crossing:
                    return std::string{"swale crossing"};
                }
                return std::string{"invalid"};
            };
            const auto sweep_cap_name = [](geometry::SweepCapPolicy value) {
                switch (value) {
                case geometry::SweepCapPolicy::open: return std::string{"open"};
                case geometry::SweepCapPolicy::both: return std::string{"both"};
                case geometry::SweepCapPolicy::start: return std::string{"start"};
                case geometry::SweepCapPolicy::end: return std::string{"end"};
                case geometry::SweepCapPolicy::loop: return std::string{"loop"};
                }
                return std::string{"invalid"};
            };
            const auto sign_alignment_name = [](geometry::SignTextAlignment value) {
                switch (value) {
                case geometry::SignTextAlignment::left: return std::string{"left"};
                case geometry::SignTextAlignment::center: return std::string{"center"};
                case geometry::SignTextAlignment::right: return std::string{"right"};
                }
                return std::string{"invalid"};
            };
            const auto procedural_summary_text = [&](const auto& value) {
                return std::visit([&](const auto& summary) {
                    using Summary = std::decay_t<decltype(summary)>;
                    std::string result = "revision=" +
                        std::to_string(summary.revision.value()) +
                        ", bytes=" + std::to_string(summary.serialized_bytes) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                    if constexpr (std::is_same_v<Summary, agent::CurvePathSourceSummary>) {
                        result += ", segments=" + std::to_string(summary.segment_count);
                    } else if constexpr (std::is_same_v<Summary, agent::RoadSourceSummary>) {
                        result += ", centerline=" + quoted_text(summary.centerline_identity) +
                            " r" + std::to_string(summary.centerline_revision.value()) +
                            ", width=" + number_text(summary.width_meters) + "m" +
                            ", shoulder=" + number_text(summary.shoulder_meters) + "m" +
                            ", max grade=" + number_text(summary.maximum_grade_ratio) +
                            ", min curve radius=" +
                            number_text(summary.minimum_curve_radius_meters) + "m" +
                            ", surface=" + road_surface_name(summary.surface_class) +
                            ", function=" + road_function_name(summary.function_class) +
                            ", access=" + road_access_name(summary.access_state) +
                            ", drainage=" + road_drainage_name(summary.drainage_intent);
                    } else if constexpr (std::is_same_v<Summary, agent::SweepSourceSummary>) {
                        result += ", centerline=" + quoted_text(summary.centerline_identity) +
                            " r" + std::to_string(summary.centerline_revision.value()) +
                            ", profile points=" + std::to_string(summary.profile_point_count) +
                            ", samples/segment=" +
                            std::to_string(summary.samples_per_segment) +
                            ", scale=" + number_text(summary.start_scale) + " → " +
                            number_text(summary.end_scale) +
                            ", caps=" + sweep_cap_name(summary.cap_policy) +
                            ", inner scale=" + number_text(summary.inner_profile_scale);
                    } else if constexpr (std::is_same_v<Summary, agent::SignTextSourceSummary>) {
                        result += ", text=" + std::to_string(summary.text_bytes) +
                            " bytes / " + summary.text_digest.hex().substr(0U, 12U) +
                            ", alignment=" + sign_alignment_name(summary.alignment) +
                            ", board=" + number_text(summary.board_width) + "×" +
                            number_text(summary.board_height) + "×" +
                            number_text(summary.board_depth) + "m" +
                            ", glyph=" + number_text(summary.glyph_height) + "×" +
                            number_text(summary.glyph_depth) + "m" +
                            ", tracking=" + number_text(summary.tracking) +
                            ", line spacing=" + number_text(summary.line_spacing);
                    }
                    return result;
                }, value);
            };
            const auto procedural_counts_text = [](
                    const agent::ProceduralSourceRecordCounts& counts) {
                return "curve paths=" + std::to_string(counts.curve_paths) +
                    ", roads=" + std::to_string(counts.roads) +
                    ", sweeps=" + std::to_string(counts.sweeps) +
                    ", sign texts=" + std::to_string(counts.sign_texts);
            };
            if (diff.procedural_sources.changed) {
                const auto& sources = diff.procedural_sources;
                std::string changes = "changed records=" +
                    std::to_string(sources.changed_record_count) +
                    "; collections before {" + procedural_counts_text(sources.before_counts) +
                    "} → after {" + procedural_counts_text(sources.after_counts) + "}";
                if (sources.records_truncated) changes += "; record samples truncated";
                append_detail(is_current, "Procedural source collections", std::move(changes));
            }
            for (const auto& change : diff.procedural_sources.records) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? procedural_summary_text(*change.before)
                    : std::string{"(absent)"}) + "} → after {" +
                    (change.after.has_value()
                        ? procedural_summary_text(*change.after)
                        : std::string{"(absent)"}) + "}";
                append_detail(is_current,
                    procedural_kind_name(change.kind) + " · " + quoted_text(change.identity),
                    std::move(changes));
            }
            if (diff.procedural_sources.records_truncated) {
                if (is_current) result.current_truncated = true;
                else result.speculative_truncated = true;
            }
            if (diff.biological_authoring_sources.changed) {
                const auto& sources = diff.biological_authoring_sources;
                std::string changes = "changed records=" +
                    std::to_string(sources.changed_record_count) +
                    "; sources " + std::to_string(sources.before_record_count) +
                    " → " + std::to_string(sources.after_record_count) +
                    "; review uses serialized byte counts and digests only";
                if (!sources.details_available) {
                    changes += "; record-level details unavailable";
                }
                if (sources.records_truncated) changes += "; record sample truncated";
                append_detail(is_current, "Biological authoring sources",
                    std::move(changes));
            }
            const auto biological_summary_text = [&quoted_text](const auto& summary) {
                return "namespace=" + quoted_text(summary.source_namespace) +
                    ", asset=#" + std::to_string(summary.asset_id) +
                    ", bytes=" + std::to_string(summary.serialized_bytes) +
                    ", digest=" + summary.digest.hex().substr(0U, 12U);
            };
            for (const auto& change : diff.biological_authoring_sources.records) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? biological_summary_text(*change.before)
                    : std::string{"(absent)"}) + "} → after {" +
                    (change.after.has_value()
                        ? biological_summary_text(*change.after)
                        : std::string{"(absent)"}) + "}";
                append_detail(is_current,
                    "Biological authoring source · " + quoted_text(change.identity),
                    std::move(changes));
            }
            if (diff.biological_authoring_sources.records_truncated) {
                if (is_current) result.current_truncated = true;
                else result.speculative_truncated = true;
            }
            if (diff.rig_module_template_sources.changed) {
                const auto& sources = diff.rig_module_template_sources;
                std::string changes = "changed templates=" +
                    std::to_string(sources.changed_record_count) +
                    "; records " + std::to_string(sources.before_record_count) +
                    " → " + std::to_string(sources.after_record_count) +
                    "; review uses revisions, serialized byte counts, and digests only";
                if (!sources.details_available) {
                    changes += "; record-level details unavailable";
                }
                if (sources.records_truncated) changes += "; record sample truncated";
                append_detail(is_current, "Rig module templates", std::move(changes));
            }
            const auto rig_module_summary_text = [](const auto& summary) {
                return "revision=" + std::to_string(summary.revision.value()) +
                    ", bytes=" + std::to_string(summary.serialized_bytes) +
                    ", digest=" + summary.digest.hex().substr(0U, 12U);
            };
            for (const auto& change : diff.rig_module_template_sources.records) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? rig_module_summary_text(*change.before)
                    : std::string{"(absent)"}) + "} → after {" +
                    (change.after.has_value()
                        ? rig_module_summary_text(*change.after)
                        : std::string{"(absent)"}) + "}";
                append_detail(is_current,
                    "Rig module template · " + quoted_text(change.identity),
                    std::move(changes));
            }
            if (diff.rig_module_template_sources.records_truncated) {
                if (is_current) result.current_truncated = true;
                else result.speculative_truncated = true;
            }
            if (diff.decal_placement_sources.changed) {
                const auto& placements = diff.decal_placement_sources;
                std::string changes = "changed placements=" +
                    std::to_string(placements.changed_record_count) +
                    "; records " + std::to_string(placements.before_record_count) +
                    " → " + std::to_string(placements.after_record_count) +
                    "; review uses revisions, serialized byte counts, and digests only";
                if (placements.records_truncated) changes += "; record sample truncated";
                append_detail(is_current, "Decal placements", std::move(changes));
            }
            for (const auto& change : diff.decal_placement_sources.records) {
                const auto summary_text = [](const auto& summary) {
                    return "revision=" + std::to_string(summary.revision.value()) +
                        ", bytes=" + std::to_string(summary.serialized_bytes) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                };
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? summary_text(*change.before) : std::string{"(absent)"}) +
                    "} → after {" + (change.after.has_value()
                    ? summary_text(*change.after) : std::string{"(absent)"}) + "}";
                append_detail(is_current,
                    "Decal placement · #" + std::to_string(change.placement_id),
                    std::move(changes));
            }
            if (diff.decal_placement_sources.records_truncated) {
                if (is_current) result.current_truncated = true;
                else result.speculative_truncated = true;
            }
            if (diff.pose_libraries.changed) {
                const auto& libraries = diff.pose_libraries;
                std::string changes = "changed libraries=" +
                    std::to_string(libraries.changed_record_count) +
                    "; records " + std::to_string(libraries.before_record_count) +
                    " → " + std::to_string(libraries.after_record_count) +
                    "; review uses revisions, serialized byte counts, and digests only";
                if (libraries.records_truncated) changes += "; record sample truncated";
                append_detail(is_current, "Pose libraries", std::move(changes));
            }
            for (const auto& change : diff.pose_libraries.records) {
                const auto summary_text = [](const auto& summary) {
                    return "revision=" + std::to_string(summary.revision.value()) +
                        ", bytes=" + std::to_string(summary.serialized_bytes) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                };
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? summary_text(*change.before) : std::string{"(absent)"}) +
                    "} → after {" + (change.after.has_value()
                    ? summary_text(*change.after) : std::string{"(absent)"}) + "}";
                append_detail(is_current,
                    "Pose library · " + quoted_text(change.identity),
                    std::move(changes));
            }
            if (diff.pose_libraries.records_truncated) {
                if (is_current) result.current_truncated = true;
                else result.speculative_truncated = true;
            }
            if (diff.kinematic_graphs.changed) {
                const auto& graphs = diff.kinematic_graphs;
                std::string changes = "changed graphs=" +
                    std::to_string(graphs.changed_record_count) +
                    "; records " + std::to_string(graphs.before_record_count) +
                    " → " + std::to_string(graphs.after_record_count) +
                    "; review uses revisions, serialized byte counts, and digests only";
                if (graphs.records_truncated) changes += "; record sample truncated";
                append_detail(is_current, "Kinematic graphs", std::move(changes));
            }
            for (const auto& change : diff.kinematic_graphs.records) {
                const auto summary_text = [](const auto& summary) {
                    return "revision=" + std::to_string(summary.revision.value()) +
                        ", bytes=" + std::to_string(summary.serialized_bytes) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                };
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? summary_text(*change.before) : std::string{"(absent)"}) +
                    "} → after {" + (change.after.has_value()
                    ? summary_text(*change.after) : std::string{"(absent)"}) + "}";
                append_detail(is_current,
                    "Kinematic graph · " + quoted_text(change.identity),
                    std::move(changes));
            }
            if (diff.kinematic_graphs.records_truncated) {
                if (is_current) result.current_truncated = true;
                else result.speculative_truncated = true;
            }
            if (diff.edit_receipts.changed) {
                const auto& receipts = diff.edit_receipts;
                std::string changes = "changed receipts=" +
                    std::to_string(receipts.changed_record_count) +
                    "; weight " + std::to_string(receipts.before_counts.weight) +
                    " → " + std::to_string(receipts.after_counts.weight) +
                    ", keyed curve " +
                    std::to_string(receipts.before_counts.keyed_curve) + " → " +
                    std::to_string(receipts.after_counts.keyed_curve) +
                    ", topology " + std::to_string(receipts.before_counts.topology) +
                    " → " + std::to_string(receipts.after_counts.topology) +
                    ", mesh patches " +
                    std::to_string(receipts.before_counts.mesh_patch) + " → " +
                    std::to_string(receipts.after_counts.mesh_patch) +
                    "; receipt payloads remain opaque";
                if (receipts.records_truncated) changes += "; record sample truncated";
                append_detail(is_current, "Historical edit receipts", std::move(changes));
            }
            const auto edit_receipt_kind_name = [](agent::ProjectEditReceiptKind kind) {
                switch (kind) {
                case agent::ProjectEditReceiptKind::weight:
                    return std::string{"Weight edit receipt"};
                case agent::ProjectEditReceiptKind::keyed_curve:
                    return std::string{"Keyed-curve edit receipt"};
                case agent::ProjectEditReceiptKind::topology:
                    return std::string{"Topology edit receipt"};
                case agent::ProjectEditReceiptKind::mesh_patch:
                    return std::string{"Persistent mesh patch"};
                }
                return std::string{"Edit receipt"};
            };
            for (const auto& change : diff.edit_receipts.records) {
                const auto summary_text = [](const auto& summary) {
                    std::string result = "bytes=" +
                        std::to_string(summary.serialized_bytes) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                    if (summary.mesh_asset != 0U) {
                        result += ", mesh #" + std::to_string(summary.mesh_asset);
                    }
                    if (summary.source_mesh_digest.has_value()) {
                        result += ", source mesh=" +
                            summary.source_mesh_digest->hex().substr(0U, 12U);
                    }
                    if (summary.result_mesh_digest.has_value()) {
                        result += ", result mesh=" +
                            summary.result_mesh_digest->hex().substr(0U, 12U);
                    }
                    return result;
                };
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? summary_text(*change.before) : std::string{"(absent)"}) +
                    "} → after {" + (change.after.has_value()
                    ? summary_text(*change.after) : std::string{"(absent)"}) + "}";
                append_detail(is_current,
                    edit_receipt_kind_name(change.kind) + " · sequence #" +
                        std::to_string(change.sequence_index),
                    std::move(changes));
            }
            if (diff.edit_receipts.records_truncated) {
                if (is_current) result.current_truncated = true;
                else result.speculative_truncated = true;
            }
            if (diff.instance_receipts.changed) {
                const auto& receipts = diff.instance_receipts;
                std::string changes = "changed receipts=" +
                    std::to_string(receipts.changed_record_count) +
                    "; changed by kind {sign=" + std::to_string(
                        receipts.changed_record_counts.sign_text) +
                    ", road=" + std::to_string(
                        receipts.changed_record_counts.road_surface) +
                    ", biological=" + std::to_string(
                        receipts.changed_record_counts.biological_proxy) +
                    ", CONDITION vegetation=" + std::to_string(
                        receipts.changed_record_counts.condition_vegetation) +
                    "}; collections {sign=" + std::to_string(
                        receipts.before_counts.sign_text) + "→" +
                        std::to_string(receipts.after_counts.sign_text) +
                    ", road=" + std::to_string(receipts.before_counts.road_surface) + "→" +
                        std::to_string(receipts.after_counts.road_surface) +
                    ", biological=" + std::to_string(
                        receipts.before_counts.biological_proxy) + "→" +
                        std::to_string(receipts.after_counts.biological_proxy) +
                    ", CONDITION vegetation=" + std::to_string(
                        receipts.before_counts.condition_vegetation) + "→" +
                        std::to_string(receipts.after_counts.condition_vegetation) +
                    "}; provenance summaries only";
                if (receipts.records_truncated) changes += "; record sample truncated";
                append_detail(is_current, "Generated instance provenance", std::move(changes));
            }
            const auto instance_receipt_kind_name = [](
                    agent::ProjectInstanceReceiptKind kind) {
                switch (kind) {
                case agent::ProjectInstanceReceiptKind::sign_text:
                    return std::string{"Sign-text instance receipt"};
                case agent::ProjectInstanceReceiptKind::road_surface:
                    return std::string{"Road-surface instance receipt"};
                case agent::ProjectInstanceReceiptKind::biological_proxy:
                    return std::string{"Biological-proxy instance receipt"};
                case agent::ProjectInstanceReceiptKind::condition_vegetation:
                    return std::string{"CONDITION vegetation placement receipt"};
                }
                return std::string{"Instance receipt"};
            };
            const auto instance_receipt_summary_text = [&](
                    const agent::ProjectInstanceReceiptSummary& receipt) {
                return std::visit([&](const auto& summary) {
                    using Summary = std::decay_t<decltype(summary)>;
                    if constexpr (std::is_same_v<Summary,
                            agent::SignTextInstanceReceiptSummary>) {
                        return "mesh=#" + std::to_string(summary.mesh_asset) +
                            ", source=" + quoted_text(summary.source_identity) +
                            " r" + std::to_string(summary.source_revision.value()) +
                            ", snapshot=" + std::to_string(summary.source_snapshot_bytes) +
                            " bytes / " + digest_prefix(summary.source_digest);
                    } else if constexpr (std::is_same_v<Summary,
                            agent::RoadSurfaceInstanceReceiptSummary>) {
                        return "mesh=#" + std::to_string(summary.mesh_asset) +
                            ", surface=" + road_surface_name(summary.surface_class) +
                            ", road=" + quoted_text(summary.road_identity) + " r" +
                            std::to_string(summary.road_revision.value()) + " / " +
                            std::to_string(summary.road_snapshot_bytes) + " bytes / " +
                            digest_prefix(summary.road_digest) +
                            ", centerline=" + quoted_text(summary.centerline_identity) +
                            " r" + std::to_string(summary.centerline_revision.value()) +
                            " / " + std::to_string(summary.centerline_snapshot_bytes) +
                            " bytes / " + digest_prefix(summary.centerline_digest) +
                            ", samples/segment=" +
                            std::to_string(summary.samples_per_segment) +
                            ", generated mesh=" + digest_prefix(summary.generated_mesh_digest);
                    } else if constexpr (std::is_same_v<Summary,
                            agent::BiologicalProxyInstanceReceiptSummary>) {
                        return "mesh=#" + std::to_string(summary.mesh_asset) +
                            ", source=" + quoted_text(summary.source_namespace) +
                            " / asset #" + std::to_string(summary.source_asset_id) +
                            " r" + std::to_string(summary.source_revision.value()) +
                            ", structure #" + std::to_string(summary.structure_id) +
                            ", snapshot=" + std::to_string(summary.source_snapshot_bytes) +
                            " bytes / " + digest_prefix(summary.source_snapshot_digest) +
                            ", product=" + digest_prefix(summary.product_digest);
                    } else {
                        std::string fields;
                        for (std::size_t index = 0U; index < summary.fields.size(); ++index) {
                            if (index != 0U) fields += "; ";
                            const auto& field = summary.fields[index];
                            fields += quoted_text(field.identity) + " · " +
                                std::string(spatial_field::field_semantic_name(
                                    field.semantic)) + " r" +
                                std::to_string(field.source_revision.value()) + " · " +
                                digest_prefix(field.digest);
                        }
                        return "mesh=#" + std::to_string(summary.mesh_asset) +
                            ", placement #" + std::to_string(summary.stable_placement_id) +
                            ", recipe/species #" + std::to_string(summary.recipe_id) + "/#" +
                            std::to_string(summary.species_asset_id) +
                            ", plant=" + quoted_text(summary.plant_source_identity) +
                            " r" + std::to_string(summary.plant_source_generation.value()) +
                            " / " + digest_prefix(summary.plant_source_digest) +
                            ", project r" +
                            std::to_string(summary.source_project_revision.value()) +
                            ", authoring r" + std::to_string(summary.authoring_revision.value()) +
                            " / " + digest_prefix(summary.authoring_digest) +
                            ", preview=" + digest_prefix(summary.preview_digest) +
                            ", fields=[" + fields + "]" +
                            ", position=" + vector_text(summary.position) +
                            ", yaw/scale/suitability=" + number_text(summary.yaw_radians) + "/" +
                            number_text(summary.uniform_scale) + "/" +
                            number_text(summary.suitability);
                    }
                }, receipt);
            };
            for (const auto& change : diff.instance_receipts.records) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? instance_receipt_summary_text(*change.before)
                    : std::string{"(absent)"}) + "} → after {" +
                    (change.after.has_value()
                        ? instance_receipt_summary_text(*change.after)
                        : std::string{"(absent)"}) + "}";
                append_detail(is_current,
                    instance_receipt_kind_name(change.kind) + " · object #" +
                        std::to_string(change.object.value),
                    std::move(changes));
            }
            if (diff.instance_receipts.records_truncated) {
                if (is_current) result.current_truncated = true;
                else result.speculative_truncated = true;
            }
            if (diff.mesh_authoring_sources.changed) {
                const auto& sources = diff.mesh_authoring_sources;
                std::string changes = "changed records=" +
                    std::to_string(sources.changed_record_count) +
                    "; changed by kind {SculptStack=" + std::to_string(
                        sources.changed_record_counts.sculpt_stack) +
                    ", GarmentAsset=" + std::to_string(
                        sources.changed_record_counts.garment_asset) +
                    ", cloth receipt=" + std::to_string(
                        sources.changed_record_counts.cloth_rest_pose_receipt) +
                    "}; collections {SculptStack=" + std::to_string(
                        sources.before_counts.sculpt_stack) + "→" +
                        std::to_string(sources.after_counts.sculpt_stack) +
                    ", GarmentAsset=" + std::to_string(
                        sources.before_counts.garment_asset) + "→" +
                        std::to_string(sources.after_counts.garment_asset) +
                    ", cloth receipt=" + std::to_string(
                        sources.before_counts.cloth_rest_pose_receipt) + "→" +
                        std::to_string(sources.after_counts.cloth_rest_pose_receipt) +
                    "}; opaque bytes and digests only";
                if (sources.records_truncated) changes += "; record sample truncated";
                append_detail(is_current, "Mesh authoring sources", std::move(changes));
            }
            const auto mesh_authoring_source_kind_name = [](
                    agent::ProjectMeshAuthoringSourceKind kind) {
                switch (kind) {
                case agent::ProjectMeshAuthoringSourceKind::sculpt_stack:
                    return std::string{"SculptStack source"};
                case agent::ProjectMeshAuthoringSourceKind::garment_asset:
                    return std::string{"GarmentAsset source"};
                case agent::ProjectMeshAuthoringSourceKind::cloth_rest_pose_receipt:
                    return std::string{"Cloth rest-pose receipt"};
                }
                return std::string{"Mesh authoring source"};
            };
            for (const auto& change : diff.mesh_authoring_sources.records) {
                const auto summary_text = [](const auto& summary) {
                    return "bytes=" + std::to_string(summary.serialized_bytes) +
                        ", digest=" + summary.digest.hex().substr(0U, 12U);
                };
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) changes = "changed";
                changes += "; before {" + (change.before.has_value()
                    ? summary_text(*change.before) : std::string{"(absent)"}) +
                    "} → after {" + (change.after.has_value()
                        ? summary_text(*change.after) : std::string{"(absent)"}) + "}";
                append_detail(is_current,
                    mesh_authoring_source_kind_name(change.kind) + " · mesh #" +
                        std::to_string(change.mesh_asset),
                    std::move(changes));
            }
            if (diff.mesh_authoring_sources.records_truncated) {
                if (is_current) result.current_truncated = true;
                else result.speculative_truncated = true;
            }
            for (const auto& change : diff.objects) {
                std::string changes = summarize_object(change);
                const bool all_fields = change.added || change.removed;
                if (all_fields || change.name_changed) {
                    append_transition(changes, "name",
                        object_field_value(change.before_state, [](const auto& state) {
                            return state.name;
                        }),
                        object_field_value(change.after_state, [](const auto& state) {
                            return state.name;
                        }));
                }
                if (all_fields || change.transform_changed) {
                    append_transition(changes, "transform",
                        object_field_value(change.before_state, object_transform_value),
                        object_field_value(change.after_state, object_transform_value));
                }
                if (all_fields || change.parent_changed) {
                    append_transition(changes, "parent",
                        object_field_value(change.before_state, object_parent_value),
                        object_field_value(change.after_state, object_parent_value));
                }
                if (all_fields || change.mesh_binding_changed) {
                    append_transition(changes, "mesh",
                        object_field_value(change.before_state, object_mesh_value),
                        object_field_value(change.after_state, object_mesh_value));
                }
                if (all_fields || change.visibility_changed) {
                    append_transition(changes, "visibility",
                        object_field_value(change.before_state, [](const auto& state) {
                            return state.visible ? std::string{"visible"}
                                                 : std::string{"hidden"};
                        }),
                        object_field_value(change.after_state, [](const auto& state) {
                            return state.visible ? std::string{"visible"}
                                                 : std::string{"hidden"};
                        }));
                }
                if (all_fields || change.lock_changed) {
                    append_transition(changes, "lock",
                        object_field_value(change.before_state, [](const auto& state) {
                            return state.locked ? std::string{"locked"}
                                                : std::string{"unlocked"};
                        }),
                        object_field_value(change.after_state, [](const auto& state) {
                            return state.locked ? std::string{"locked"}
                                                : std::string{"unlocked"};
                        }));
                }
                append_detail(is_current,
                    "Object " + std::to_string(change.id.value), std::move(changes));
            }
            for (const auto& change : diff.meshes) {
                append_detail(is_current,
                    "Mesh asset " + std::to_string(change.asset_id), summarize_mesh(change));

                constexpr std::size_t kMaxRowsPerMeshValueKind = 8U;
                const auto mark_mesh_samples_truncated = [&]() {
                    if (is_current) result.current_mesh_samples_truncated = true;
                    else result.speculative_mesh_samples_truncated = true;
                };
                const auto position_text = [&vec3_text](
                        const agent::VertexValueChange& vertex, bool before) {
                    if ((before && vertex.added) || (!before && vertex.removed)) {
                        return std::string{"(absent)"};
                    }
                    return vec3_text(before ? vertex.before_position : vertex.after_position);
                };
                for (std::size_t index = 0U;
                     index < std::min(change.vertices.size(), kMaxRowsPerMeshValueKind);
                     ++index) {
                    const auto& vertex = change.vertices[index];
                    std::string details = vertex.added ? "added"
                        : vertex.removed ? "removed" : "position changed";
                    append_transition(details, "position",
                        position_text(vertex, true), position_text(vertex, false));
                    append_detail(is_current,
                        "Mesh asset " + std::to_string(change.asset_id) + " / vertex #" +
                            std::to_string(vertex.id.value), std::move(details));
                }
                if (change.vertices.size() > kMaxRowsPerMeshValueKind) {
                    mark_mesh_samples_truncated();
                }

                const auto face_vertices_text = [](const std::vector<geometry::VertexId>& ids) {
                    constexpr std::size_t kMaxFaceVerticesInDetail = 12U;
                    std::string value{"["};
                    const std::size_t count = std::min(ids.size(), kMaxFaceVerticesInDetail);
                    for (std::size_t index = 0U; index < count; ++index) {
                        if (index != 0U) value += ", ";
                        value += "#" + std::to_string(ids[index].value);
                    }
                    if (ids.size() > count) {
                        if (count != 0U) value += ", ";
                        value += "... +" + std::to_string(ids.size() - count);
                    }
                    value += ']';
                    return value;
                };
                for (std::size_t index = 0U;
                     index < std::min(change.faces.size(), kMaxRowsPerMeshValueKind);
                     ++index) {
                    const auto& face = change.faces[index];
                    std::string details = face.added ? "added"
                        : face.removed ? "removed" : "connectivity changed";
                    append_transition(details, "vertices",
                        face.added ? "(absent)" : face_vertices_text(face.before_vertices),
                        face.removed ? "(absent)" : face_vertices_text(face.after_vertices));
                    append_detail(is_current,
                        "Mesh asset " + std::to_string(change.asset_id) + " / face #" +
                            std::to_string(face.id.value), std::move(details));
                }
                if (change.faces.size() > kMaxRowsPerMeshValueKind) {
                    mark_mesh_samples_truncated();
                }

                for (std::size_t index = 0U;
                     index < std::min(change.attribute_layers.size(),
                         kMaxRowsPerMeshValueKind); ++index) {
                    const auto& layer = change.attribute_layers[index];
                    std::string details = layer.added ? "added"
                        : layer.removed ? "removed"
                        : layer.descriptor_changed ? "descriptor changed" : "values changed";
                    append_transition(details, "value count",
                        std::to_string(layer.before_value_count),
                        std::to_string(layer.after_value_count));
                    if (layer.added || layer.removed || layer.descriptor_changed) {
                        append_transition(details, "descriptor",
                            attribute_descriptor_text(layer.before_descriptor),
                            attribute_descriptor_text(layer.after_descriptor));
                    }
                    if (layer.changed_value_count != 0U) {
                        details += " · ";
                        details += std::to_string(layer.changed_value_count);
                        details += " changed values";
                    }
                    append_detail(is_current,
                        "Mesh asset " + std::to_string(change.asset_id) +
                            " / attribute " + layer.layer_id, std::move(details));
                }
                if (change.attribute_layers.size() > kMaxRowsPerMeshValueKind) {
                    mark_mesh_samples_truncated();
                }

                for (std::size_t index = 0U;
                     index < std::min(change.uv_sets.size(), kMaxRowsPerMeshValueKind);
                     ++index) {
                    const auto& uv_set = change.uv_sets[index];
                    std::string set_details = uv_set.descriptor_changed
                        ? "UV descriptor changed" : "UV values changed";
                    set_details += " · ";
                    set_details += std::to_string(uv_set.changed_corner_count);
                    set_details += " changed corners";
                    if (uv_set.descriptor_changed) {
                        append_transition(set_details, "descriptor",
                            uv_descriptor_text(uv_set.before),
                            uv_descriptor_text(uv_set.after));
                    }
                    if (!uv_set.details_available) {
                        set_details += " · corner detail unavailable";
                    }
                    append_detail(is_current,
                        "Mesh asset " + std::to_string(change.asset_id) + " / UV set #" +
                            std::to_string(uv_set.id), std::move(set_details));
                    if (!uv_set.details_available) continue;
                    for (std::size_t sample_index = 0U;
                         sample_index < std::min(uv_set.samples.size(),
                             kMaxRowsPerMeshValueKind); ++sample_index) {
                        const auto& corner = uv_set.samples[sample_index];
                        std::string details = "UV coordinate changed";
                        append_transition(details, "value",
                            corner.before.has_value()
                                ? vec2_text(*corner.before) : "(absent)",
                            corner.after.has_value()
                                ? vec2_text(*corner.after) : "(absent)");
                        append_detail(is_current,
                            "Mesh asset " + std::to_string(change.asset_id) + " / UV set #" +
                                std::to_string(uv_set.id) + " / corner #" +
                                std::to_string(corner.corner.value), std::move(details));
                    }
                    if (uv_set.samples_truncated ||
                        uv_set.samples.size() > kMaxRowsPerMeshValueKind) {
                        mark_mesh_samples_truncated();
                    }
                }
                if (change.uv_sets.size() > kMaxRowsPerMeshValueKind) {
                    mark_mesh_samples_truncated();
                }
            }
            for (const auto& change : diff.material_bindings) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) {
                    changes = summarize_fields({
                        {change.material_changed, "material"},
                        {change.variant_changed, "variant"}});
                }
                append_transition(changes, "binding",
                    material_binding_value(change.before, change.before_material_name),
                    material_binding_value(change.after, change.after_material_name));
                append_detail(is_current,
                    "Material binding mesh " + std::to_string(change.key.mesh_asset) +
                        " / region " + std::to_string(change.key.region_id),
                    std::move(changes));
            }
            for (const auto& change : diff.material_sources) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) {
                    changes = summarize_fields({
                        {change.source_changed, "source"},
                        {change.definition_changed, "definition"},
                        {change.texture_dependencies_changed, "texture dependencies"}});
                }
                const std::string name = change.after_name.value_or(
                    change.before_name.value_or("unnamed"));
                append_transition(changes, "name",
                    change.before_name.value_or("(absent)"),
                    change.after_name.value_or("(absent)"));
                append_transition(changes, "revision",
                    revision_text(change.before_revision), revision_text(change.after_revision));
                const auto append_definition_transition = [&](std::string_view field,
                        const auto& value_for, const auto& format_value) {
                    if (change.before_definition.has_value() &&
                        change.after_definition.has_value()) {
                        const std::string before_value =
                            format_value(value_for(*change.before_definition));
                        const std::string after_value =
                            format_value(value_for(*change.after_definition));
                        if (before_value != after_value) {
                            append_transition(changes, field, before_value, after_value);
                        }
                        return;
                    }
                    const bool added = !change.before_definition.has_value();
                    const render::StandardMaterial& present = added
                        ? *change.after_definition : *change.before_definition;
                    const render::StandardMaterial defaults{};
                    const std::string present_value = format_value(value_for(present));
                    if (present_value == format_value(value_for(defaults))) return;
                    append_transition(changes, field,
                        added ? "(absent)" : present_value,
                        added ? present_value : "(absent)");
                };
                append_definition_transition("base color", [](const auto& definition) {
                    return definition.base_color_factor;
                }, vec4_text);
                append_definition_transition("metallic", [](const auto& definition) {
                    return definition.metallic;
                }, number_text);
                append_definition_transition("roughness", [](const auto& definition) {
                    return definition.roughness;
                }, number_text);
                append_definition_transition("normal scale", [](const auto& definition) {
                    return definition.normal_scale;
                }, number_text);
                append_definition_transition("occlusion strength", [](const auto& definition) {
                    return definition.occlusion_strength;
                }, number_text);
                append_definition_transition("emissive", [](const auto& definition) {
                    return definition.emissive_factor;
                }, vec3_text);
                append_definition_transition("emissive strength", [](const auto& definition) {
                    return definition.emissive_strength;
                }, number_text);
                append_definition_transition("dielectric F0", [](const auto& definition) {
                    return definition.dielectric_f0;
                }, number_text);
                append_definition_transition("clearcoat", [](const auto& definition) {
                    return definition.clearcoat;
                }, number_text);
                append_definition_transition("clearcoat roughness", [](const auto& definition) {
                    return definition.clearcoat_roughness;
                }, number_text);
                append_definition_transition("IOR", [](const auto& definition) {
                    return definition.ior;
                }, number_text);
                append_definition_transition("transmission", [](const auto& definition) {
                    return definition.transmission;
                }, number_text);
                append_definition_transition("thickness", [](const auto& definition) {
                    return definition.thickness;
                }, number_text);
                append_definition_transition("absorption colour", [](const auto& definition) {
                    return definition.attenuation_color;
                }, vec3_text);
                append_definition_transition("absorption distance", [](const auto& definition) {
                    return definition.attenuation_distance;
                }, number_text);
                append_definition_transition("anisotropy", [](const auto& definition) {
                    return definition.anisotropy;
                }, number_text);
                append_definition_transition("anisotropy rotation", [](const auto& definition) {
                    return definition.anisotropy_rotation;
                }, number_text);
                append_definition_transition("alpha mode", [](const auto& definition) {
                    return definition.alpha_mode;
                }, alpha_mode_text);
                append_definition_transition("alpha cutoff", [](const auto& definition) {
                    return definition.alpha_cutoff;
                }, number_text);
                append_definition_transition("base-color texture", [](const auto& definition)
                    -> const auto& { return definition.base_color; }, texture_binding_text);
                append_definition_transition("metallic-roughness texture",
                    [](const auto& definition) -> const auto& {
                        return definition.metallic_roughness;
                    }, texture_binding_text);
                append_definition_transition("normal texture", [](const auto& definition)
                    -> const auto& { return definition.normal; }, texture_binding_text);
                append_definition_transition("occlusion texture", [](const auto& definition)
                    -> const auto& { return definition.occlusion; }, texture_binding_text);
                append_definition_transition("emissive texture", [](const auto& definition)
                    -> const auto& { return definition.emissive; }, texture_binding_text);
                append_definition_transition("transmission texture", [](const auto& definition)
                    -> const auto& { return definition.transmission_map; }, texture_binding_text);
                append_definition_transition("thickness texture", [](const auto& definition)
                    -> const auto& { return definition.thickness_map; }, texture_binding_text);
                append_definition_transition("anisotropy texture", [](const auto& definition)
                    -> const auto& { return definition.anisotropy_map; }, texture_binding_text);
                append_definition_transition("clearcoat normal scale", [](const auto& definition) {
                    return definition.clearcoat_normal_scale; }, number_text);
                append_definition_transition("clearcoat texture", [](const auto& definition)
                    -> const auto& { return definition.clearcoat_map; }, texture_binding_text);
                append_definition_transition("clearcoat roughness texture", [](const auto& definition)
                    -> const auto& { return definition.clearcoat_roughness_map; }, texture_binding_text);
                append_definition_transition("clearcoat normal texture", [](const auto& definition)
                    -> const auto& { return definition.clearcoat_normal_map; }, texture_binding_text);
                append_detail(is_current,
                    "Material " + std::to_string(change.id) + " · " + name,
                    std::move(changes));
            }
            for (const auto& change : diff.texture_sources) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) {
                    changes = summarize_fields({
                        {change.source_changed, "source"},
                        {change.content_changed, "content"},
                        {change.metadata_changed, "metadata"}});
                }
                const std::string name = change.after_name.value_or(
                    change.before_name.value_or("unnamed"));
                const auto append_texture_field = [&](std::string_view field,
                        const auto& value_for, const auto& format_value) {
                    const auto format_record = [&](
                            const std::optional<project::TextureSourceRecord>& record) {
                        if (!record.has_value()) return std::string{"(absent)"};
                        return format_value(value_for(*record));
                    };
                    const std::string before_value = format_record(change.before);
                    const std::string after_value = format_record(change.after);
                    if (change.added || change.removed || before_value != after_value) {
                        append_transition(changes, field, before_value, after_value);
                    }
                };
                append_texture_field("name", [](const auto& record) -> const auto& {
                    return record.name;
                }, bounded_source_label);
                append_texture_field("locator", [](const auto& record) -> const auto& {
                    return record.relative_locator;
                }, bounded_source_label);
                append_texture_field("content digest", [](const auto& record) -> const auto& {
                    return record.content_digest;
                }, [](const assets::Sha256Digest& digest) {
                    return digest.hex().substr(0U, 12U);
                });
                append_texture_field("format", [](const auto& record) {
                    return record.format;
                }, [](assets::TextureSourceFormat format) {
                    return std::string{assets::texture_source_format_name(format)};
                });
                append_texture_field("dimensions", [](const auto& record) {
                    if (record.width == 0U && record.height == 0U) {
                        return std::string{"(unknown)"};
                    }
                    return std::to_string(record.width) + " × " +
                        std::to_string(record.height);
                }, [](const std::string& dimensions) {
                    return dimensions;
                });
                append_texture_field("provenance", [](const auto& record) -> const auto& {
                    return record.provenance;
                }, bounded_source_label);
                append_texture_field("revision", [](const auto& record) {
                    return record.revision;
                }, [](core::Revision revision) {
                    return std::to_string(revision.value());
                });
                append_detail(is_current,
                    "Texture " + std::to_string(change.id) + " · " + name,
                    std::move(changes));
            }
            for (const auto& change : diff.material_variants) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) {
                    changes = summarize_fields({
                        {change.name_changed, "name"},
                        {change.base_material_changed, "base material"},
                        {change.overrides_changed, "overrides"},
                        {change.mesh_scope_changed, "mesh scope"}});
                }
                const std::string name = change.after_name.value_or(
                    change.before_name.value_or("unnamed"));
                append_transition(changes, "name",
                    change.before_name.value_or("(absent)"),
                    change.after_name.value_or("(absent)"));
                append_transition(changes, "base material",
                    optional_id_text(change.before_base_material),
                    optional_id_text(change.after_base_material));
                if (change.added || change.removed || change.overrides_changed) {
                    append_transition(changes, "override count",
                        std::to_string(change.before_override_count),
                        std::to_string(change.after_override_count));
                }
                if (change.added || change.removed || change.mesh_scope_changed) {
                    append_transition(changes, "mesh scope count",
                        std::to_string(change.before_mesh_scope_count),
                        std::to_string(change.after_mesh_scope_count));
                }
                append_transition(changes, "revision",
                    revision_text(change.before_revision),
                    revision_text(change.after_revision));
                const auto append_override_transition = [&](std::string_view field,
                        const auto& value_for, const auto& format_value) {
                    const auto format_override = [&](const auto& overrides) {
                        if (!overrides.has_value()) return std::string{"(variant absent)"};
                        const auto& value = value_for(*overrides);
                        return value.has_value() ? format_value(*value)
                                                 : std::string{"(unset)"};
                    };
                    const std::string before_value = format_override(change.before_overrides);
                    const std::string after_value = format_override(change.after_overrides);
                    if (before_value != after_value) {
                        append_transition(changes, field, before_value, after_value);
                    }
                };
                append_override_transition("base color", [](const auto& overrides)
                        -> const auto& { return overrides.base_color_factor; }, vec4_text);
                append_override_transition("metallic", [](const auto& overrides)
                        -> const auto& { return overrides.metallic; }, number_text);
                append_override_transition("roughness", [](const auto& overrides)
                        -> const auto& { return overrides.roughness; }, number_text);
                append_override_transition("normal scale", [](const auto& overrides)
                        -> const auto& { return overrides.normal_scale; }, number_text);
                append_override_transition("occlusion strength", [](const auto& overrides)
                        -> const auto& { return overrides.occlusion_strength; }, number_text);
                append_override_transition("emissive", [](const auto& overrides)
                        -> const auto& { return overrides.emissive_factor; }, vec3_text);
                append_override_transition("emissive strength", [](const auto& overrides)
                        -> const auto& { return overrides.emissive_strength; }, number_text);
                append_override_transition("dielectric F0", [](const auto& overrides)
                        -> const auto& { return overrides.dielectric_f0; }, number_text);
                append_override_transition("clearcoat", [](const auto& overrides)
                        -> const auto& { return overrides.clearcoat; }, number_text);
                append_override_transition("clearcoat roughness", [](const auto& overrides)
                        -> const auto& { return overrides.clearcoat_roughness; }, number_text);
                append_override_transition("IOR", [](const auto& overrides)
                        -> const auto& { return overrides.ior; }, number_text);
                append_override_transition("transmission", [](const auto& overrides)
                        -> const auto& { return overrides.transmission; }, number_text);
                append_override_transition("thickness", [](const auto& overrides)
                        -> const auto& { return overrides.thickness; }, number_text);
                append_override_transition("absorption colour", [](const auto& overrides)
                        -> const auto& { return overrides.attenuation_color; }, vec3_text);
                append_override_transition("absorption distance", [](const auto& overrides)
                        -> const auto& { return overrides.attenuation_distance; }, number_text);
                append_override_transition("anisotropy", [](const auto& overrides)
                        -> const auto& { return overrides.anisotropy; }, number_text);
                append_override_transition("anisotropy rotation", [](const auto& overrides)
                        -> const auto& { return overrides.anisotropy_rotation; }, number_text);
                append_override_transition("alpha mode", [](const auto& overrides)
                        -> const auto& { return overrides.alpha_mode; }, alpha_mode_text);
                append_override_transition("alpha cutoff", [](const auto& overrides)
                        -> const auto& { return overrides.alpha_cutoff; }, number_text);
                append_override_transition("base-color texture", [](const auto& overrides)
                        -> const auto& { return overrides.base_color; }, texture_binding_text);
                append_override_transition("metallic-roughness texture",
                    [](const auto& overrides) -> const auto& {
                        return overrides.metallic_roughness;
                    }, texture_binding_text);
                append_override_transition("normal texture", [](const auto& overrides)
                        -> const auto& { return overrides.normal; }, texture_binding_text);
                append_override_transition("occlusion texture", [](const auto& overrides)
                        -> const auto& { return overrides.occlusion; }, texture_binding_text);
                append_override_transition("emissive texture", [](const auto& overrides)
                        -> const auto& { return overrides.emissive; }, texture_binding_text);
                append_override_transition("transmission texture", [](const auto& overrides)
                        -> const auto& { return overrides.transmission_map; }, texture_binding_text);
                append_override_transition("thickness texture", [](const auto& overrides)
                        -> const auto& { return overrides.thickness_map; }, texture_binding_text);
                append_override_transition("anisotropy texture", [](const auto& overrides)
                        -> const auto& { return overrides.anisotropy_map; }, texture_binding_text);
                append_override_transition("clearcoat normal scale", [](const auto& overrides)
                        -> const auto& { return overrides.clearcoat_normal_scale; }, number_text);
                append_override_transition("clearcoat texture", [](const auto& overrides)
                        -> const auto& { return overrides.clearcoat_map; }, texture_binding_text);
                append_override_transition("clearcoat roughness texture", [](const auto& overrides)
                        -> const auto& { return overrides.clearcoat_roughness_map; }, texture_binding_text);
                append_override_transition("clearcoat normal texture", [](const auto& overrides)
                        -> const auto& { return overrides.clearcoat_normal_map; }, texture_binding_text);
                if (change.added || change.removed || change.mesh_scope_changed) {
                    const auto mesh_scope_text = [](bool present,
                            const std::vector<std::uint64_t>& sample,
                            std::size_t total, bool truncated) {
                        if (!present) return std::string{"(absent)"};
                        if (total == 0U) return std::string{"(unrestricted)"};
                        std::string value{"["};
                        for (std::size_t index = 0U; index < sample.size(); ++index) {
                            if (index != 0U) value += ", ";
                            value += "#" + std::to_string(sample[index]);
                        }
                        if (truncated) {
                            if (!sample.empty()) value += ", ";
                            value += "... + " + std::to_string(total - sample.size()) + " more";
                        }
                        value += ']';
                        return value;
                    };
                    append_transition(changes, "permitted meshes",
                        mesh_scope_text(!change.added, change.before_mesh_scope_sample,
                            change.before_mesh_scope_count, change.before_mesh_scope_truncated),
                        mesh_scope_text(!change.removed, change.after_mesh_scope_sample,
                            change.after_mesh_scope_count, change.after_mesh_scope_truncated));
                }
                if (change.before_mesh_scope_truncated || change.after_mesh_scope_truncated) {
                    if (is_current) result.current_variant_scope_truncated = true;
                    else result.speculative_variant_scope_truncated = true;
                }
                append_detail(is_current,
                    "Material variant " + std::to_string(change.id) + " · " + name,
                    std::move(changes));
            }
            for (const auto& change : diff.samplers) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) {
                    changes = summarize_fields({
                        {change.name_changed, "name"},
                        {change.addressing_changed, "addressing"},
                        {change.filtering_changed, "filtering"}});
                }
                const std::string name = change.after.has_value()
                    ? change.after->name
                    : change.before.has_value() ? change.before->name : "unnamed";
                append_transition(changes, "name",
                    change.before.has_value() ? change.before->name : "(absent)",
                    change.after.has_value() ? change.after->name : "(absent)");
                const auto address_value = [&sampler_address_text](
                        const std::optional<project::SamplerIntent>& value) {
                    if (!value.has_value()) return std::string{"(absent)"};
                    return "U=" + sampler_address_text(value->address_u) + ", V=" +
                        sampler_address_text(value->address_v) + ", W=" +
                        sampler_address_text(value->address_w);
                };
                if (change.added || change.removed || change.addressing_changed) {
                    append_transition(changes, "addressing",
                        address_value(change.before), address_value(change.after));
                }
                if (change.added || change.removed || change.filtering_changed) {
                    const auto filter_value = [&sampler_filter_text](
                            const std::optional<project::SamplerIntent>& value) {
                        if (!value.has_value()) return std::string{"(absent)"};
                        return "min=" + sampler_filter_text(value->minification) +
                            ", mag=" + sampler_filter_text(value->magnification) +
                            ", mip=" + sampler_filter_text(value->mip);
                    };
                    append_transition(changes, "filtering",
                        filter_value(change.before), filter_value(change.after));
                }
                append_transition(changes, "revision",
                    change.before.has_value()
                        ? std::to_string(change.before->revision.value()) : "(absent)",
                    change.after.has_value()
                        ? std::to_string(change.after->revision.value()) : "(absent)");
                append_detail(is_current,
                    "Sampler " + std::to_string(change.id) + " · " + name,
                    std::move(changes));
            }
            for (const auto& change : diff.material_graphs) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) {
                    changes = summarize_fields({
                        {change.outputs_changed, "outputs"},
                        {change.content_changed, "content"}});
                    if (change.added_node_count != 0U || change.removed_node_count != 0U ||
                        change.changed_node_count != 0U) {
                        changes += "; ";
                        changes += std::to_string(change.added_node_count);
                        changes += " added, ";
                        changes += std::to_string(change.removed_node_count);
                        changes += " removed, ";
                        changes += std::to_string(change.changed_node_count);
                        changes += " changed nodes";
                    }
                }
                append_transition(changes, "digest",
                    digest_prefix(change.before_digest), digest_prefix(change.after_digest));
                append_transition(changes, "nodes",
                    std::to_string(change.before_node_count),
                    std::to_string(change.after_node_count));
                append_transition(changes, "revision",
                    revision_text(change.before_revision),
                    revision_text(change.after_revision));
                if (change.added || change.removed || change.outputs_changed) {
                    append_transition(changes, "outputs",
                        graph_outputs_text(change.before_outputs),
                        graph_outputs_text(change.after_outputs));
                }
                append_detail(is_current,
                    "Material graph " + change.identity, std::move(changes));
                for (const auto& node : change.node_samples) {
                    std::string node_changes = node.added ? "added"
                        : node.removed ? "removed" : "changed";
                    append_transition(node_changes, "node",
                        graph_node_text(node.before), graph_node_text(node.after));
                    append_detail(is_current,
                        "Material graph " + change.identity + " / node #" +
                            std::to_string(node.id), std::move(node_changes));
                }
                if (change.node_samples_truncated) {
                    if (is_current) result.current_graph_samples_truncated = true;
                    else result.speculative_graph_samples_truncated = true;
                }
            }
            for (const auto& change : diff.material_graph_bindings) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) {
                    changes = summarize_fields({
                        {change.graph_changed, "graph"},
                        {change.source_changed, "source"},
                        {change.inputs_changed, "inputs"}});
                }
                append_transition(changes, "graph",
                    change.before.has_value() ? change.before->graph_identity : "(absent)",
                    change.after.has_value() ? change.after->graph_identity : "(absent)");
                append_transition(changes, "source revision",
                    change.before.has_value()
                        ? std::to_string(change.before->source_revision.value()) : "(absent)",
                    change.after.has_value()
                        ? std::to_string(change.after->source_revision.value()) : "(absent)");
                append_transition(changes, "source digest",
                    change.before.has_value()
                        ? change.before->source_digest.hex().substr(0U, 12U) : "(absent)",
                    change.after.has_value()
                        ? change.after->source_digest.hex().substr(0U, 12U) : "(absent)");
                append_detail(is_current,
                    "Material graph binding " + std::to_string(change.material),
                    std::move(changes));
            }
            for (const auto& change : diff.texture_blobs) {
                std::string changes = presence(change.added, change.removed);
                if (changes.empty()) {
                    changes = "references changed (" +
                        std::to_string(change.before_textures.size()) + " → " +
                        std::to_string(change.after_textures.size()) + " textures)";
                }
                append_detail(is_current,
                    "Texture blob " + change.content_digest.hex().substr(0U, 12U),
                    std::move(changes));
            }
            if (diff.semantic_sidecar.has_value()) {
                const std::string merge_status = sidecar_merge_status(
                    current.semantic_sidecar, speculative.semantic_sidecar);
                append_detail(is_current, "Semantic sidecar",
                    summarize_sidecar(*diff.semantic_sidecar) +
                    "; opaque bytes; three-way status=" + merge_status);
            }
            if (diff.engineering.has_value()) {
                const std::string merge_status = sidecar_merge_status(
                    current.engineering, speculative.engineering);
                append_detail(is_current, "Engineering sidecar",
                    summarize_sidecar(*diff.engineering) +
                    "; three-way status=" + merge_status);
            }
            if (diff.condition.has_value()) {
                const std::string merge_status = sidecar_merge_status(
                    current.condition, speculative.condition);
                append_detail(is_current, "CONDITION sidecar",
                    summarize_sidecar(*diff.condition) +
                    "; three-way status=" + merge_status);
            }
            if (diff.source_projection_is_partial()) {
                append_detail(is_current, "Snapshot coverage",
                    "full-project digest binds complete snapshot; category rows are partial");
            }
        };
        append_side(current, true);
        append_side(speculative, false);
        result.rows.reserve(rows.size());
        for (auto& [key, row] : rows) {
            static_cast<void>(key);
            result.rows.push_back(std::move(row));
        }
        return result;
    };
    agent_project_merge_review_ = compared.value();
    agent_project_merge_current_diff_ = summarize_diff(current_diff.value());
    agent_project_merge_speculative_diff_ = summarize_diff(speculative_diff.value());
    agent_project_merge_details_ = compare_details(current_diff.value(), speculative_diff.value());
    agent_project_merge_resolution_.reset();
    agent_project_merge_candidate_diff_.reset();
    agent_project_merge_task_id_ = agent_task_->snapshot().task_id;

    AgentProjectMergeView view;
    view.task_id = agent_project_merge_task_id_;
    view.review = *agent_project_merge_review_;
    view.stale = session_.snapshot().project_revision != view.review.left_revision;
    view.current_diff = agent_project_merge_current_diff_;
    view.speculative_diff = agent_project_merge_speculative_diff_;
    view.details = agent_project_merge_details_;
    return core::Result<AgentProjectMergeView>::success(std::move(view));
}

core::Result<AgentProjectMergeView> UiController::resolve_agent_project_merge(
    std::optional<agent::ProjectMergeSource> contested_choice) {
    if (!agent_task_.has_value() || !agent_project_merge_review_.has_value() ||
        agent_project_merge_task_id_ != agent_task_->snapshot().task_id) {
        return core::Result<AgentProjectMergeView>::failure(invalid_state(
            "compare the current task before resolving its project merge"));
    }
    const auto resolved = agent_task_->resolve_current_project_merge(
        *agent_project_merge_review_, contested_choice);
    if (!resolved) {
        agent_project_merge_resolution_.reset();
        agent_project_merge_candidate_diff_.reset();
        return core::Result<AgentProjectMergeView>::failure(resolved.error());
    }
    agent_project_merge_resolution_.emplace(std::move(resolved.value()));
    agent_project_merge_candidate_diff_ = std::make_shared<const agent::ProjectDiff>(
        agent_project_merge_resolution_->candidate_diff);

    AgentProjectMergeView view;
    view.task_id = agent_project_merge_task_id_;
    view.review = *agent_project_merge_review_;
    view.stale = session_.snapshot().project_revision != view.review.left_revision;
    view.current_diff = agent_project_merge_current_diff_;
    view.speculative_diff = agent_project_merge_speculative_diff_;
    view.details = agent_project_merge_details_;
    view.selected_source = agent_project_merge_resolution_->selected_source;
    view.candidate_digest = agent_project_merge_resolution_->source_digest;
    view.candidate_diff = agent_project_merge_candidate_diff_;
    const auto& candidate_diff = *agent_project_merge_candidate_diff_;
    view.candidate_changed_objects = candidate_diff.changed_object_count();
    view.candidate_changed_meshes = candidate_diff.changed_mesh_count();
    view.candidate_changed_bindings = candidate_diff.changed_material_binding_count();
    view.candidate_changed_materials = candidate_diff.changed_material_source_count();
    view.candidate_changed_textures = candidate_diff.changed_texture_source_count();
    view.candidate_changed_project_metadata =
        candidate_diff.project_metadata.changed_field_count;
    view.candidate_changed_spatial_fields =
        candidate_diff.changed_spatial_field_count();
    view.candidate_changed_source_assets =
        candidate_diff.changed_source_asset_record_count();
    view.candidate_changed_connection_ports =
        candidate_diff.connection_port_graph.changed_port_count;
    view.candidate_changed_connection_edges =
        candidate_diff.connection_port_graph.changed_edge_count;
    view.candidate_changed_authoring_standards =
        candidate_diff.authoring_standards.changed_record_count;
    view.candidate_changed_world_models = candidate_diff.world_model.changed ? 1U : 0U;
    view.candidate_changed_scientific_models =
        candidate_diff.scientific_model.changed ? 1U : 0U;
    view.candidate_changed_procedural_sources =
        candidate_diff.procedural_sources.changed_record_count;
    view.candidate_changed_biological_sources =
        candidate_diff.biological_authoring_sources.changed_record_count;
    view.candidate_changed_rig_module_templates =
        candidate_diff.rig_module_template_sources.changed_record_count;
    view.candidate_changed_decal_placements =
        candidate_diff.decal_placement_sources.changed_record_count;
    view.candidate_changed_pose_libraries =
        candidate_diff.pose_libraries.changed_record_count;
    view.candidate_changed_kinematic_graphs =
        candidate_diff.kinematic_graphs.changed_record_count;
    view.candidate_changed_edit_receipts =
        candidate_diff.edit_receipts.changed_record_count;
    view.candidate_changed_instance_receipts =
        candidate_diff.instance_receipts.changed_record_count;
    view.candidate_changed_mesh_authoring_sources =
        candidate_diff.mesh_authoring_sources.changed_record_count;
    view.candidate_changed_semantic_sidecars =
        candidate_diff.semantic_sidecar_changed ? 1U : 0U;
    view.candidate_changed_engineering_sidecars =
        candidate_diff.engineering_changed ? 1U : 0U;
    view.candidate_changed_condition_sidecars =
        candidate_diff.condition_changed ? 1U : 0U;
    view.candidate_has_unclassified_source_changes =
        candidate_diff.has_unclassified_source_changes();
    view.candidate_source_projection_is_partial =
        candidate_diff.source_projection_is_partial();
    return core::Result<AgentProjectMergeView>::success(std::move(view));
}

core::Result<application::DispatchReceipt> UiController::accept_agent_project_merge(
    std::string justification) {
    if (!agent_task_.has_value() || !agent_project_merge_review_.has_value() ||
        !agent_project_merge_resolution_.has_value() ||
        agent_project_merge_task_id_ != agent_task_->snapshot().task_id) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "compare and select a project snapshot before accepting the merge"));
    }
    const auto current = session_.snapshot();
    if (current.project_revision != agent_project_merge_review_->left_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "project changed after merge review; compare the snapshots again"));
    }
    auto result = application::HumanApplicationAccess::accept_agent_project_merge(
        *agent_task_, *agent_project_merge_review_, *agent_project_merge_resolution_,
        std::move(justification));
    if (result) {
        clear_agent_project_merge();
        record_operation(result.value(), OperationCategory::provider);
    } else {
        record_ui_problem(result.error().with_context("agent project merge acceptance"));
    }
    return result;
}

void UiController::clear_agent_project_merge() noexcept {
    agent_project_merge_review_.reset();
    agent_project_merge_current_diff_ = {};
    agent_project_merge_speculative_diff_ = {};
    agent_project_merge_details_ = {};
    agent_project_merge_resolution_.reset();
    agent_project_merge_candidate_diff_.reset();
    agent_project_merge_task_id_.clear();
}

core::Result<void> UiController::reject_agent_plan() {
    if (!agent_task_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "there is no speculative agent result to reject"));
    }
    auto result = agent_task_->reject();
    if (result) clear_agent_project_merge();
    if (!result) record_ui_problem(result.error().with_context("agent result rejection"));
    return result;
}

core::Result<void> UiController::clear_agent_plan() {
    if (agent_task_.has_value()) {
        const auto status = agent_task_->snapshot().status;
        if (status == agent::TaskStatus::review || status == agent::TaskStatus::blocked ||
            status == agent::TaskStatus::prepared) {
            if (auto result = agent_task_->reject(); !result) return result;
        } else if (status == agent::TaskStatus::running) {
            return core::Result<void>::failure(invalid_state(
                "a running agent task cannot be cleared"));
        }
        agent_task_.reset();
        clear_agent_project_merge();
        agent_condition_inventory_.reset();
    }
    clear_agent_project_merge();
    agent_condition_inventory_.reset();
    agent_named_target_clarification_.reset();
    agent_named_target_resolution_.reset();
    agent_plan_draft_.clear();
    agent_hard_constraints_draft_.clear();
    agent_clarifications_draft_.clear();
    agent_checkpoint_pending_.reset();
    agent_checkpoint_rebased_ = false;
    agent_checkpoint_directly_conflicting_steps_.clear();
    agent_checkpoint_invalidated_steps_.clear();
    agent_plan_base_revision_.reset();
    agent_goal_.clear();
    agent_plan_id_.clear();
    agent_objective_id_.clear();
    agent_recipe_id_.clear();
    agent_repair_mode_ = false;
    return core::Result<void>::success();
}

core::Result<MeshImportReceipt> UiController::import_mesh(
    const std::filesystem::path& path,
    MeshImportFormat format) {
    return import_mesh_impl(path, format, std::nullopt);
}

core::Result<application::DispatchReceipt> UiController::import_static_gltf_scene(
    const std::filesystem::path& path,
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision,
    std::string_view expected_source_namespace,
    bool rights_confirmed, std::string justification,
    bool allow_default_material_projection,
    std::optional<assets::Sha256Digest> expected_embedded_source_digest,
    std::uint64_t max_image_decode_work_bytes) {
    const auto fail = [this](core::Diagnostic diagnostic) {
        auto surfaced = diagnostic.with_context("native static scene import");
        record_ui_problem(surfaced);
        return core::Result<application::DispatchReceipt>::failure(std::move(surfaced));
    };
    if (!rights_confirmed || justification.empty() || justification.size() > 1024U ||
        std::any_of(justification.begin(), justification.end(), [](unsigned char c) {
            return std::iscntrl(c) != 0;
        }) || std::all_of(justification.begin(), justification.end(), [](unsigned char c) {
            return std::isspace(c) != 0;
        })) {
        return fail(invalid("confirm source reuse rights and enter a single-line import reason"));
    }
    const auto context = session_.snapshot();
    if (!context.project_path || context.project_generation != expected_project_generation ||
        context.project_revision != expected_project_revision ||
        context.source_namespace != expected_source_namespace) {
        return fail(stale("save the project and reopen import after its context changes"));
    }
    constexpr std::size_t kMaxStaticSceneBytes = 128U * 1024U * 1024U;
    const auto encoded = read_bounded_file(path, kMaxStaticSceneBytes, "static scene source");
    if (!encoded) return fail(encoded.error());
    const auto* data = reinterpret_cast<const std::uint8_t*>(encoded.value().data());
    const std::span<const std::uint8_t> encoded_bytes(data, encoded.value().size());
    if (expected_embedded_source_digest.has_value()) {
        if (encoded_bytes.size() < 4U || encoded_bytes[0] != 0x67U ||
            encoded_bytes[1] != 0x6cU || encoded_bytes[2] != 0x54U || encoded_bytes[3] != 0x46U ||
            assets::sha256(encoded_bytes) != *expected_embedded_source_digest) {
            return fail(stale("selected market GLB bytes differ from the exact target pin"));
        }
    }
    // A market GLB is pinned as one self-contained file. Do not follow any
    // external source reference before validating the exact captured payload.
    const auto captured = expected_embedded_source_digest.has_value()
        ? core::Result<std::vector<std::uint8_t>>::success(
            std::vector<std::uint8_t>(encoded_bytes.begin(), encoded_bytes.end()))
        : io::capture_gltf_scene_source(path, encoded_bytes);
    if (!captured) return fail(captured.error());
    const std::span<const std::uint8_t> source(captured.value());
    if (expected_embedded_source_digest.has_value() &&
        assets::sha256(source) != *expected_embedded_source_digest) {
        return fail(validation("market static GLB must be self-contained; external source capture is not pinned"));
    }
    const auto parsed = io::import_gltf_scene(source,
        {.allow_default_material_projection = allow_default_material_projection,
         .material_limits = {.max_total_decoded_work_bytes = max_image_decode_work_bytes},
         .import_skins = true});
    if (!parsed) return fail(parsed.error());
    const auto digest = parsed.value().materials.artifact_digest;
    const auto identity = "gltf.scene." + digest.hex();
    if (std::any_of(context.source_assets.begin(), context.source_assets.end(),
            [&identity](const auto& record) { return record.identity == identity; })) {
        return fail(invalid("this scene source is already imported; reuse its existing assets"));
    }
    const auto retained = session_.source_asset_generation(identity, expected_source_namespace,
        expected_project_generation, expected_project_revision);
    if (!retained) return fail(retained.error());
    if (retained.value().exhausted()) return fail(invalid_state("scene source generation is exhausted"));

    // Parse/decode all inputs before any persistence. Only immutable verified
    // cache additions precede the independently validated application action.
    const auto staged_source = persist_managed_source_blob(*context.project_path, source,
        source.size() >= 12U && std::equal(source.begin(), source.begin() + 12,
            "CARTOGLTFPK1") ? "application/vnd.cartographer.gltf-source-package" :
        source.size() >= 4U && source[0] == 0x67U && source[1] == 0x6cU &&
            source[2] == 0x54U && source[3] == 0x46U ? "model/gltf-binary" : "model/gltf+json",
        kMaxStaticSceneBytes, "static scene source");
    if (!staged_source) return fail(staged_source.error());
    const auto& images = parsed.value().materials.encoded_images;
    const auto& textures = parsed.value().materials.catalog.textures();
    for (std::size_t i = 0U; i < images.size(); ++i) {
        const auto texture = textures.find(i + 1U);
        if (texture == textures.end() || assets::sha256(images[i]) != texture->second.content_digest) {
            return fail(validation("scene image no longer matches its parsed source binding"));
        }
        const auto staged_image = persist_managed_source_blob(*context.project_path, images[i],
            assets::texture_source_media_type(texture->second.format),
            io::kGltfMaterialMaxEncodedImageBytes, "scene texture source");
        if (!staged_image) return fail(staged_image.error());
    }
    application::ImportGltfSceneAction action;
    action.expected_project_generation = expected_project_generation;
    action.expected_project_revision = expected_project_revision;
    action.expected_source_namespace = expected_source_namespace;
    action.source_identity = identity;
    action.expected_source_generation = retained.value();
    action.source_digest = digest;
    action.rights_confirmed = rights_confirmed;
    action.justification = std::move(justification);
    action.allow_default_material_projection = allow_default_material_projection;
    action.max_image_decode_work_bytes = max_image_decode_work_bytes;
    auto admitted = dispatch(action);
    if (!admitted) return fail(admitted.error().with_context(
        "verified source bytes remain in the local asset cache"));
    return admitted;
}

core::Result<application::DispatchReceipt> UiController::import_static_gltf_scene(
    const std::filesystem::path& path, std::uint64_t expected_project_generation,
    core::Revision expected_project_revision, std::string_view expected_source_namespace,
    bool rights_confirmed, std::string justification, bool allow_default_material_projection,
    std::uint64_t max_image_decode_work_bytes) {
    return import_static_gltf_scene(path, expected_project_generation, expected_project_revision,
        expected_source_namespace, rights_confirmed, std::move(justification),
        allow_default_material_projection, std::nullopt, max_image_decode_work_bytes);
}

core::Result<market::ResolvedMarketTarget> UiController::inspect_market_static_glb_target(
    const MarketPackageView& package, const market::TargetArtifact& target) const {
    using Result = core::Result<market::ResolvedMarketTarget>;
    if (!market_library_) return Result::failure(invalid_state("market library is not configured"));
    if (target.engine != "cartographer" || target.profile != "static-glb" ||
        !target.digest.has_value() || std::filesystem::path(target.artifact).extension() != ".glb") {
        return Result::failure(validation("reuse requires an explicit digest-pinned Cartographer static-glb target"));
    }
    const auto reviewed = market_library_->inspect(package.package_id, package.listing_version_id);
    if (!reviewed) return Result::failure(reviewed.error());
    const auto& manifest = reviewed.value().manifest;
    if (package.package_digest != "sha256:" + reviewed.value().computed_package_digest.hex() ||
        std::find(manifest.targets.begin(), manifest.targets.end(), target) == manifest.targets.end()) {
        return Result::failure(stale("selected market GLB target differs from its reviewed package"));
    }
    const auto path = market_library_->root() / "packages" / manifest.package_id /
        manifest.listing_version_id / target.artifact;
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || !std::filesystem::is_regular_file(status) || std::filesystem::is_symlink(status)) {
        return Result::failure(validation("market static-glb target must be one regular file"));
    }
    return Result::success({path, reviewed.value().computed_package_digest,
        *target.digest, target.engine, target.profile});
}

core::Result<application::DispatchReceipt> UiController::import_market_static_glb(
    const MarketPackageView& package, const market::TargetArtifact& target,
    std::uint64_t expected_project_generation, core::Revision expected_project_revision,
    std::string_view expected_source_namespace, bool rights_confirmed,
    std::string justification, bool allow_default_material_projection,
    std::uint64_t max_image_decode_work_bytes) {
    const auto selected = inspect_market_static_glb_target(package, target);
    if (!selected) return core::Result<application::DispatchReceipt>::failure(selected.error());
    return import_static_gltf_scene(selected.value().artifact_path, expected_project_generation,
        expected_project_revision, expected_source_namespace, rights_confirmed,
        std::move(justification), allow_default_material_projection, selected.value().artifact_digest,
        max_image_decode_work_bytes);
}

core::Result<SourceMeshReimportReview> UiController::preview_source_mesh_reimport(
    std::string_view source_identity,
    const std::filesystem::path& path,
    MeshImportFormat format,
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision) {
    using Result = core::Result<SourceMeshReimportReview>;
    const auto fail = [this](core::Diagnostic diagnostic) {
        auto surfaced = diagnostic.with_context("source mesh reimport review");
        record_ui_problem(surfaced);
        return Result::failure(std::move(surfaced));
    };
    if (path.empty() || path.filename().empty()) {
        return fail(invalid("mesh reimport review path must name a file"));
    }
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        current.project_revision != expected_project_revision) {
        return fail(stale(
            "mesh reimport review belongs to an earlier project generation or revision"));
    }
    if (!current.project_path.has_value()) {
        return fail(invalid_state("mesh reimport review requires a saved project"));
    }
    const auto source = std::find_if(current.source_assets.begin(), current.source_assets.end(),
        [source_identity](const application::SourceAssetView& item) {
            return item.identity == source_identity;
        });
    if (source == current.source_assets.end()) {
        return fail(core::Diagnostic(core::ErrorCode::not_found,
            "mesh reimport review source identity is no longer registered"));
    }
    if (source->kind != assets::SourceAssetKind::mesh ||
        source->artifact_identity.empty() || !source->bound_mesh_asset.has_value() ||
        !source->bound_mesh_vertex_count.has_value() ||
        !source->bound_mesh_face_count.has_value()) {
        return fail(core::Diagnostic(core::ErrorCode::unsupported,
            "mesh reimport review requires a registered mesh artifact with current geometry"));
    }
    std::string expected_importer;
    std::string capability;
    switch (format) {
    case MeshImportFormat::obj:
        expected_importer = "carto.import.obj";
        capability = "geometry.import.obj";
        break;
    case MeshImportFormat::ply:
        expected_importer = "carto.import.ply";
        capability = "geometry.import.ply";
        break;
    case MeshImportFormat::stl:
        expected_importer = "carto.import.stl";
        capability = "geometry.import.stl";
        break;
    default:
        return fail(unsupported("mesh reimport review format is unsupported"));
    }
    if (source->importer_identity != expected_importer) {
        return fail(unsupported(
            "mesh reimport review must use the source record's existing built-in importer"));
    }
    providers::Registry providers;
    const auto registered = [&]() -> core::Result<void> {
        switch (format) {
        case MeshImportFormat::obj: return io::register_builtin_obj_providers(providers);
        case MeshImportFormat::ply: return io::register_builtin_ply_providers(providers);
        case MeshImportFormat::stl: return io::register_builtin_stl_providers(providers);
        }
        return core::Result<void>::failure(unsupported(
            "mesh reimport review format is unsupported"));
    }();
    if (!registered) return fail(registered.error());
    if (auto resolved = providers.resolve(capability); !resolved) {
        return fail(resolved.error());
    }

    auto pending = stage_mesh_source(path, *current.project_path);
    if (!pending) return fail(pending.error());
    const auto fail_staged = [&pending, &fail](core::Diagnostic diagnostic) {
        remove_pending_mesh_source(pending.value());
        return fail(std::move(diagnostic));
    };
    const auto staged_path = pending.value().staged_path;
    geometry::EditableMesh candidate_mesh;
    io::IoReport report;
    switch (format) {
    case MeshImportFormat::obj: {
        auto imported = io::import_obj(staged_path);
        if (!imported) return fail_staged(imported.error());
        candidate_mesh = std::move(imported.value().mesh);
        report = std::move(imported.value().report);
        break;
    }
    case MeshImportFormat::ply: {
        auto imported = io::import_ply(staged_path);
        if (!imported) return fail_staged(imported.error());
        candidate_mesh = std::move(imported.value().mesh);
        report = std::move(imported.value().report);
        break;
    }
    case MeshImportFormat::stl: {
        auto imported = io::import_stl(staged_path);
        if (!imported) return fail_staged(imported.error());
        candidate_mesh = std::move(imported.value().mesh);
        report = std::move(imported.value().report);
        break;
    }
    default:
        return fail_staged(unsupported("mesh reimport review format is unsupported"));
    }
    const auto staged_bytes = read_bounded_file(
        staged_path, 128U * 1024U * 1024U, "staged mesh review source");
    if (!staged_bytes) return fail_staged(staged_bytes.error());
    const auto* staged_data = reinterpret_cast<const std::uint8_t*>(staged_bytes.value().data());
    if (assets::sha256(std::span<const std::uint8_t>(
            staged_data, staged_bytes.value().size())) != pending.value().digest) {
        return fail_staged(stale("staged mesh source changed during reimport review"));
    }
    auto candidate_material_digest =
        application::canonical_mesh_material_region_digest(candidate_mesh);
    if (!candidate_material_digest) {
        return fail_staged(candidate_material_digest.error());
    }
    if (source->importer_identity == "carto.import.obj" &&
        source->importer_version == 3U &&
        !candidate_material_digest.value().has_value()) {
        return fail_staged(validation(
            "this OBJ source version requires candidate material regions"));
    }
    const auto candidate_artifact_digest =
        application::canonical_mesh_geometry_digest(candidate_mesh);
    const auto candidate_source_digest = pending.value().digest;
    std::shared_ptr<const geometry::CompiledMesh> candidate_mesh_preview;
    if (candidate_mesh.vertex_count() <= 8'192U && report.triangles <= 16'384U) {
        auto compiled_preview = candidate_mesh.compile();
        if (!compiled_preview) return fail_staged(compiled_preview.error());
        candidate_mesh_preview = std::make_shared<const geometry::CompiledMesh>(
            std::move(compiled_preview.value()));
    }
    const auto after = session_.snapshot();
    const auto after_source = std::find_if(after.source_assets.begin(), after.source_assets.end(),
        [&source](const application::SourceAssetView& item) { return item.identity == source->identity; });
    if (after.project_generation != current.project_generation || after.project_revision != current.project_revision ||
        after.project_path != current.project_path || after_source == after.source_assets.end() ||
        after_source->kind != source->kind || after_source->source_generation != source->source_generation ||
        after_source->source_digest != source->source_digest ||
        after_source->importer_identity != source->importer_identity ||
        after_source->importer_version != source->importer_version || after_source->options != source->options ||
        after_source->artifact_identity != source->artifact_identity ||
        after_source->artifact_digest != source->artifact_digest ||
        after_source->bound_mesh_asset != source->bound_mesh_asset ||
        after_source->bound_mesh_vertex_count != source->bound_mesh_vertex_count ||
        after_source->bound_mesh_face_count != source->bound_mesh_face_count) {
        return fail_staged(stale("project or source changed during mesh reimport review"));
    }
    remove_pending_mesh_source(pending.value());
    return Result::success(SourceMeshReimportReview{
        source->identity,
        current.project_generation,
        current.project_revision,
        source->source_generation,
        source->importer_identity,
        source->importer_version,
        source->options,
        source->artifact_identity,
        source->source_digest,
        source->artifact_digest,
        source->bound_mesh_asset,
        source->bound_mesh_vertex_count,
        source->bound_mesh_face_count,
        candidate_source_digest,
        candidate_artifact_digest,
        std::move(candidate_mesh_preview),
        report.vertices,
        report.faces,
        report.triangles,
        *current.project_path,
    });
}

core::Result<MeshImportReceipt> UiController::apply_source_mesh_reimport(
    const SourceMeshReimportReview& review,
    const std::filesystem::path& path,
    MeshImportFormat format) {
    const auto fail = [this](core::Diagnostic diagnostic) {
        auto surfaced = diagnostic.with_context("apply source mesh reimport review");
        record_ui_problem(surfaced);
        return core::Result<MeshImportReceipt>::failure(std::move(surfaced));
    };
    const auto current = session_.snapshot();
    if (current.project_generation != review.project_generation ||
        current.project_revision != review.project_revision || !current.project_path.has_value() ||
        *current.project_path != review.project_path) {
        return fail(stale("mesh reimport review expired because the project changed"));
    }
    const auto source = std::find_if(current.source_assets.begin(), current.source_assets.end(),
        [&review](const application::SourceAssetView& item) {
            return item.identity == review.source_identity;
        });
    if (source == current.source_assets.end() ||
        source->source_generation != review.source_generation ||
        source->importer_identity != review.importer_identity ||
        source->importer_version != review.importer_version ||
        source->options != review.options ||
        source->artifact_identity != review.artifact_identity ||
        source->source_digest != review.source_digest ||
        source->artifact_digest != review.artifact_digest ||
        source->bound_mesh_asset != review.bound_mesh_asset ||
        source->bound_mesh_vertex_count != review.current_vertex_count ||
        source->bound_mesh_face_count != review.current_face_count) {
        return fail(stale("mesh reimport source changed after review"));
    }
    if (review.candidate_source_digest.is_zero() ||
        review.candidate_artifact_digest.is_zero()) {
        return fail(invalid("mesh reimport review has incomplete candidate digests"));
    }
    std::string expected_importer;
    switch (format) {
    case MeshImportFormat::obj: expected_importer = "carto.import.obj"; break;
    case MeshImportFormat::ply: expected_importer = "carto.import.ply"; break;
    case MeshImportFormat::stl: expected_importer = "carto.import.stl"; break;
    default: return fail(unsupported("mesh reimport format is unsupported"));
    }
    if (review.importer_identity != expected_importer) {
        return fail(unsupported(
            "mesh reimport format does not match the reviewed source importer"));
    }
    return import_mesh_impl(path, format, SourceMeshReimportBinding{
        review.source_identity,
        review.source_generation,
        review.project_generation,
        review.project_revision,
        review.importer_identity,
        review.importer_version,
        review.options,
        review.artifact_identity,
        review.source_digest,
        review.artifact_digest,
        review.candidate_source_digest,
        review.candidate_artifact_digest,
        review.candidate_vertex_count,
        review.candidate_face_count,
        review.candidate_triangle_count,
        review.project_path,
        review.bound_mesh_asset,
        review.current_vertex_count,
        review.current_face_count,
    });
}

core::Result<MeshImportReceipt> UiController::import_mesh_impl(
    const std::filesystem::path& path,
    MeshImportFormat format,
    std::optional<SourceMeshReimportBinding> reimport_binding) {
    const auto fail = [this, &reimport_binding](core::Diagnostic diagnostic) {
        auto surfaced = diagnostic.with_context(reimport_binding.has_value()
            ? "source-specific mesh reimport" : "native mesh import");
        record_ui_problem(surfaced);
        return core::Result<MeshImportReceipt>::failure(std::move(surfaced));
    };
    if (path.empty() || path.filename().empty()) {
        return fail(invalid("mesh import path must name a file"));
    }

    providers::Registry providers;
    const auto registered = [&]() -> core::Result<void> {
        switch (format) {
        case MeshImportFormat::obj:
            return io::register_builtin_obj_providers(providers);
        case MeshImportFormat::ply:
            return io::register_builtin_ply_providers(providers);
        case MeshImportFormat::stl:
            return io::register_builtin_stl_providers(providers);
        }
        return core::Result<void>::failure(unsupported("mesh import format is unsupported"));
    }();
    if (!registered) return fail(registered.error());

    const std::string capability = [&]() -> std::string {
        switch (format) {
        case MeshImportFormat::obj: return "geometry.import.obj";
        case MeshImportFormat::ply: return "geometry.import.ply";
        case MeshImportFormat::stl: return "geometry.import.stl";
        }
        return {};
    }();
    if (capability.empty()) {
        return fail(unsupported("mesh import format has no provider capability"));
    }
    if (auto resolved = providers.resolve(capability); !resolved) {
        return fail(resolved.error());
    }

    const auto application_snapshot = session_.snapshot();
    const auto validate_reimport_scope = [this, &reimport_binding]()
        -> core::Result<void> {
        if (!reimport_binding.has_value()) return core::Result<void>::success();
        const auto latest = session_.snapshot();
        if (latest.project_generation != reimport_binding->project_generation ||
            latest.project_revision != reimport_binding->project_revision || !latest.project_path.has_value() ||
            *latest.project_path != reimport_binding->expected_project_path) {
            return core::Result<void>::failure(stale(
                "mesh reimport review expired because the project changed"));
        }
        const auto active = std::find_if(latest.source_assets.begin(), latest.source_assets.end(),
            [&reimport_binding](const application::SourceAssetView& item) {
                return item.identity == reimport_binding->identity;
            });
        if (active == latest.source_assets.end() ||
            active->kind != assets::SourceAssetKind::mesh ||
            active->source_generation != reimport_binding->source_generation ||
            active->importer_identity != reimport_binding->importer_identity ||
            active->importer_version != reimport_binding->importer_version ||
            active->options != reimport_binding->options ||
            active->artifact_identity != reimport_binding->artifact_identity ||
            active->source_digest != reimport_binding->source_digest ||
            active->artifact_digest != reimport_binding->artifact_digest ||
            !active->bound_mesh_asset.has_value() ||
            active->bound_mesh_asset != reimport_binding->expected_bound_mesh_asset ||
            active->bound_mesh_vertex_count != reimport_binding->expected_current_vertex_count ||
            active->bound_mesh_face_count != reimport_binding->expected_current_face_count) {
            return core::Result<void>::failure(stale(
                "mesh reimport source generation or artifact binding changed"));
        }
        return core::Result<void>::success();
    };
    if (auto scoped = validate_reimport_scope(); !scoped) return fail(scoped.error());
    std::optional<PendingMeshSource> pending_source;
    std::filesystem::path importer_path = path;
    if (application_snapshot.project_path.has_value()) {
        auto staged = stage_mesh_source(
            path, *application_snapshot.project_path);
        if (!staged) return fail(staged.error());
        importer_path = staged.value().staged_path;
        pending_source = std::move(staged.value());
    }
    const auto cleanup_pending_source = [&pending_source]() {
        if (pending_source.has_value()) remove_pending_mesh_source(*pending_source);
    };
    if (reimport_binding.has_value()) {
        if (!pending_source.has_value()) {
            return fail(invalid_state(
                "source-specific mesh reimport could not stage its exact source bytes"));
        }
        if (reimport_binding->expected_candidate_source_digest.has_value() &&
            pending_source->digest !=
                *reimport_binding->expected_candidate_source_digest) {
            cleanup_pending_source();
            return fail(stale("selected mesh source changed after its review"));
        }
        pending_source->identity = reimport_binding->identity;
    }

    geometry::EditableMesh mesh;
    io::IoReport report;
    switch (format) {
    case MeshImportFormat::obj: {
        auto imported = io::import_obj(importer_path);
        if (!imported) {
            cleanup_pending_source();
            return fail(imported.error());
        }
        mesh = std::move(imported.value().mesh);
        report = std::move(imported.value().report);
        break;
    }
    case MeshImportFormat::ply: {
        auto imported = io::import_ply(importer_path);
        if (!imported) {
            cleanup_pending_source();
            return fail(imported.error());
        }
        mesh = std::move(imported.value().mesh);
        report = std::move(imported.value().report);
        break;
    }
    case MeshImportFormat::stl: {
        auto imported = io::import_stl(importer_path);
        if (!imported) {
            cleanup_pending_source();
            return fail(imported.error());
        }
        mesh = std::move(imported.value().mesh);
        report = std::move(imported.value().report);
        break;
    }
    default:
        cleanup_pending_source();
        return fail(unsupported("mesh import format is unsupported"));
    }

    if (auto scoped = validate_reimport_scope(); !scoped) {
        cleanup_pending_source();
        return fail(scoped.error());
    }
    const auto imported_geometry_digest =
        application::canonical_mesh_geometry_digest(mesh);
    if (reimport_binding.has_value() &&
        reimport_binding->expected_candidate_artifact_digest.has_value() &&
        imported_geometry_digest !=
            *reimport_binding->expected_candidate_artifact_digest) {
        cleanup_pending_source();
        return fail(stale("imported mesh changed after its source review"));
    }
    if (reimport_binding.has_value() &&
        ((reimport_binding->expected_candidate_vertex_count.has_value() &&
          report.vertices != *reimport_binding->expected_candidate_vertex_count) ||
         (reimport_binding->expected_candidate_face_count.has_value() &&
          report.faces != *reimport_binding->expected_candidate_face_count) ||
         (reimport_binding->expected_candidate_triangle_count.has_value() &&
          report.triangles != *reimport_binding->expected_candidate_triangle_count))) {
        cleanup_pending_source();
        return fail(stale("imported mesh counts changed after their source review"));
    }
    if (!reimport_binding.has_value() && pending_source.has_value()) {
        const auto existing = std::find_if(
            application_snapshot.source_assets.begin(),
            application_snapshot.source_assets.end(),
            [&pending_source](const application::SourceAssetView& item) {
                return item.identity == pending_source->identity;
            });
        if (existing != application_snapshot.source_assets.end()) {
            std::string importer_identity;
            switch (format) {
            case MeshImportFormat::obj: importer_identity = "carto.import.obj"; break;
            case MeshImportFormat::ply: importer_identity = "carto.import.ply"; break;
            case MeshImportFormat::stl: importer_identity = "carto.import.stl"; break;
            }
            assets::SourceImportOptions default_options;
            default_options.import_hierarchy = false;
            default_options.import_materials = false;
            default_options.import_normals = false;
            const std::uint32_t importer_version =
                format == MeshImportFormat::obj ? 2U : 1U;
            if (existing->kind != assets::SourceAssetKind::mesh ||
                existing->importer_identity != importer_identity ||
                existing->importer_version != importer_version ||
                existing->options != default_options ||
                existing->source_digest != pending_source->digest ||
                existing->artifact_digest != imported_geometry_digest) {
                cleanup_pending_source();
                return fail(invalid_state(
                    "registered source changes require a source-browser reimport review"));
            }
        }
    }

    std::optional<StagedMeshSource> staged_source;
    if (pending_source.has_value()) {
        auto persisted = persist_mesh_source(*pending_source, format);
        cleanup_pending_source();
        if (!persisted) return fail(persisted.error());
        staged_source = std::move(persisted.value());
    }

    std::string object_name = path.stem().string();
    if (object_name.empty()) object_name = "Imported Mesh";
    std::optional<assets::SourceImportRecord> source_record;
    if (staged_source.has_value()) {
        assets::SourceImportRecord record;
        record.identity = pending_source->identity;
        record.relative_source_path = staged_source->relative_path;
        record.source_generation = core::Revision{1U};
        record.kind = assets::SourceAssetKind::mesh;
        record.source_digest = staged_source->digest;
        switch (format) {
        case MeshImportFormat::obj: record.importer_identity = "carto.import.obj"; break;
        case MeshImportFormat::ply: record.importer_identity = "carto.import.ply"; break;
        case MeshImportFormat::stl: record.importer_identity = "carto.import.stl"; break;
        }
        record.importer_version = reimport_binding.has_value()
            ? reimport_binding->importer_version
            : (format == MeshImportFormat::obj ? 2U : 1U);
        record.options.import_hierarchy = false;
        record.options.import_materials = false;
        record.options.import_normals = false;
        if (reimport_binding.has_value()) {
            record.options = reimport_binding->options;
        }
        record.artifact_identity = "pending.mesh";
        record.artifact_digest = imported_geometry_digest;
        record.domain_digests.push_back(assets::SourceDomainDigest{
            assets::SourceAssetDomain::geometry, record.artifact_digest});
        auto material_digest = application::canonical_mesh_material_region_digest(mesh);
        if (!material_digest) return fail(material_digest.error());
        if (material_digest.value().has_value()) {
            record.domain_digests.push_back(assets::SourceDomainDigest{
                assets::SourceAssetDomain::material,
                *material_digest.value()});
        }
        const auto active = std::find_if(
            application_snapshot.source_assets.begin(),
            application_snapshot.source_assets.end(),
            [&record](const application::SourceAssetView& item) {
                return item.identity == record.identity;
            });
        if (active != application_snapshot.source_assets.end()) {
            record.artifact_identity = active->artifact_identity;
        }
        if (auto result = record.validate(); !result) {
            return fail(result.error());
        }
        report.warnings.push_back(
            "Source bytes were verified and stored as a project-relative content-addressed snapshot.");
        source_record = std::move(record);
    } else {
        report.warnings.push_back(
            "This import is not source-linked because the workspace has not been saved; "
            "save the project and import again to bind it.");
    }

    if (auto scoped = validate_reimport_scope(); !scoped) {
        return fail(scoped.error());
    }

    auto admitted = dispatch(application::CreateMeshObjectAction{
        object_name, std::move(mesh), std::move(source_record)});
    if (!admitted) {
        return core::Result<MeshImportReceipt>::failure(admitted.error());
    }
    return core::Result<MeshImportReceipt>::success(MeshImportReceipt{
        format,
        std::move(object_name),
        report.vertices,
        report.faces,
        report.triangles,
        std::move(report.warnings),
        std::move(admitted).value(),
        staged_source.has_value(),
        staged_source.has_value() ? pending_source->identity : std::string{},
        staged_source.has_value() ? staged_source->relative_path : std::string{},
    });
}

core::Result<application::DispatchReceipt> UiController::import_generated_botanical_gltf(
    std::span<const std::uint8_t> gltf_bytes,
    const botanical::Source& source,
    const runtime_api::JobReceipt& job,
    std::string_view expected_organization_scope,
    std::string object_name) {
    const auto fail = [this](core::Diagnostic diagnostic) {
        auto surfaced = diagnostic.with_context("private botanical result promotion");
        record_ui_problem(surfaced);
        return core::Result<application::DispatchReceipt>::failure(std::move(surfaced));
    };
    if (auto valid = source.validate(); !valid) return fail(valid.error());
    if (expected_organization_scope.empty() ||
        job.organization_scope != expected_organization_scope) {
        return fail(core::Diagnostic(core::ErrorCode::validation_failed,
            "completed job receipt does not match the configured organization scope"));
    }
    const std::string source_snapshot = source.serialize();
    const auto* source_data = reinterpret_cast<const std::uint8_t*>(source_snapshot.data());
    const auto source_digest = assets::sha256(std::span<const std::uint8_t>(
        source_data, source_snapshot.size()));
    const auto valid_runtime_id = [](std::string_view value) {
        return !value.empty() && value.size() <= 128U &&
            value.find("..") == std::string_view::npos &&
            std::all_of(value.begin(), value.end(), [](unsigned char byte) {
                return std::isalnum(byte) != 0 || byte == '.' || byte == '_' || byte == '-';
            });
    };
    if (job.status != "succeeded" || job.source_identity != source.identity ||
        job.source_revision != source.revision ||
        !valid_runtime_id(job.job_id) || !valid_runtime_id(job.source_artifact_id) ||
        !valid_runtime_id(job.output_artifact_id) ||
        job.source_digest != source_digest || job.output_digest.is_zero() ||
        (job.output_kind != runtime_api::kBotanicalGltfOutputKind &&
         job.output_kind != runtime_api::kBotanicalGlbOutputKind)) {
        return fail(invalid(
            "completed job receipt does not bind the exact source and approved botanical interchange output"));
    }
    const auto current_authoring = session_.condition_authoring();
    if (!current_authoring) return fail(current_authoring.error().with_context(
        "current CONDITION source revision"));
    if (current_authoring.value().project_revision != source.revision) {
        return fail(core::Diagnostic(core::ErrorCode::stale_data,
            "CONDITION authoring changed after generation; submit the current revision again"));
    }
    const bool is_glb = job.output_kind == runtime_api::kBotanicalGlbOutputKind;
    const auto imported = is_glb
        ? io::import_generated_botanical_glb(
            gltf_bytes, source.identity, source.revision, job.output_digest)
        : io::import_generated_botanical_gltf(
            gltf_bytes, source.identity, source.revision, job.output_digest);
    if (!imported) return fail(imported.error());

    const auto application_snapshot = session_.snapshot();
    if (!application_snapshot.project_path.has_value()) {
        return fail(core::Diagnostic(core::ErrorCode::invalid_state,
            "save the project before promoting a source-linked generated mesh"));
    }
    const auto staged_source = persist_generated_botanical_source_blob(
        *application_snapshot.project_path, gltf_bytes);
    if (!staged_source) return fail(staged_source.error());

    const auto job_identity_digest = assets::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(job.job_id.data()), job.job_id.size()));
    const std::string job_identity_hash = job_identity_digest.hex();
    assets::SourceImportRecord record;
    record.identity = "botanical.generated." + job_identity_hash.substr(0U, 32U);
    record.relative_source_path = staged_source.value().relative_path;
    record.source_generation = core::Revision{1U};
    record.kind = assets::SourceAssetKind::mesh;
    record.source_digest = staged_source.value().digest;
    record.importer_identity = is_glb
        ? "carto.import.generated-glb" : "carto.import.generated-gltf";
    record.importer_version = 1U;
    record.options.import_hierarchy = false;
    record.options.import_materials = false;
    record.options.import_normals = false;
    record.artifact_identity = "pending.mesh";
    record.artifact_digest = application::canonical_mesh_geometry_digest(imported.value().mesh);
    record.domain_digests.push_back(assets::SourceDomainDigest{
        assets::SourceAssetDomain::geometry, record.artifact_digest});
    record.botanical_generation = assets::BotanicalGenerationReceipt{
        source_snapshot, job_identity_digest, job.source_digest, job.output_digest};

    const auto active = std::find_if(
        application_snapshot.source_assets.begin(), application_snapshot.source_assets.end(),
        [&record](const application::SourceAssetView& item) {
            return item.identity == record.identity;
        });
    if (active != application_snapshot.source_assets.end()) {
        record.artifact_identity = active->artifact_identity;
        record.source_generation = active->source_generation;
    }
    if (object_name.empty()) object_name = "Generated Botanical Mesh";
    if (auto valid = record.validate(); !valid) return fail(valid.error());

    auto admitted = dispatch(application::CreateMeshObjectAction{
        std::move(object_name), std::move(imported.value().mesh), std::move(record)});
    if (!admitted) return core::Result<application::DispatchReceipt>::failure(
        admitted.error());
    return admitted;
}

core::Result<application::TexturingReview> UiController::begin_texturing_review(
    const application::TexturingCommand& command) const {
    return session_.review_texturing(command);
}

core::Result<application::DispatchReceipt> UiController::commit_texturing_review(
    application::TexturingReview& review, std::string justification) {
    auto result = application::HumanApplicationAccess::accept_texturing(session_, review, std::move(justification));
    if (result) record_operation(result.value(), OperationCategory::committed_command);
    else record_ui_problem(result.error().with_context("texturing proposal acceptance"));
    return result;
}

core::Result<application::DispatchReceipt> UiController::import_material_texture(
    const std::filesystem::path& path) {
    const auto fail = [this](core::Diagnostic diagnostic) {
        auto surfaced = diagnostic.with_context("native material texture import");
        record_ui_problem(surfaced);
        return core::Result<application::DispatchReceipt>::failure(std::move(surfaced));
    };
    if (path.empty() || path.filename().empty()) {
        return fail(invalid("material texture import path must name a file"));
    }
    const auto application_snapshot = session_.snapshot();
    if (!application_snapshot.project_path.has_value()) {
        return fail(invalid_state(
            "save the project before importing a managed material texture source"));
    }

    const assets::TextureSourceLimits limits;
    const auto encoded = read_bounded_file(
        path, static_cast<std::size_t>(limits.max_source_bytes), "material texture source");
    if (!encoded) return fail(encoded.error());
    const auto* data = reinterpret_cast<const std::uint8_t*>(encoded.value().data());
    const std::span<const std::uint8_t> source(data, encoded.value().size());
    const auto inspected = assets::inspect_texture_source(source, {}, limits);
    if (!inspected) return fail(inspected.error());
    if (inspected.value().stage != assets::TextureSourceStage::container_inspected) {
        return fail(validation(
            "texture inspection returned an unsupported source stage"));
    }
    if (std::any_of(application_snapshot.texture_sources.begin(),
            application_snapshot.texture_sources.end(), [&inspected](const auto& source_record) {
                return source_record.content_digest == inspected.value().source.digest;
            })) {
        return fail(invalid(
            "this content-addressed texture source is already in the project"));
    }
    const auto locator = persist_texture_source_blob(
        *application_snapshot.project_path, encoded.value(), inspected.value(), limits);
    if (!locator) return fail(locator.error());

    auto imported = dispatch(application::ImportMaterialTextureSourceAction{
        application_snapshot.project_revision,
        inspected.value().source.digest,
        inspected.value().format,
        inspected.value().width,
        inspected.value().height,
        {}});
    if (!imported) return fail(imported.error());
    return imported;
}

core::Result<application::DispatchReceipt> UiController::adopt_baked_material_map(
    const std::filesystem::path& manifest, scene::ObjectId object,
    render::MaterialId material, std::string justification) {
    const auto fail = [this](core::Diagnostic diagnostic) {
        record_ui_problem(diagnostic);
        return core::Result<application::DispatchReceipt>::failure(std::move(diagnostic));
    };
    const auto snapshot = session_.snapshot();
    const auto found = std::find_if(snapshot.materials.begin(), snapshot.materials.end(),
        [material](const auto& entry) { return entry.id == material; });
    if (found == snapshot.materials.end()) return fail(invalid("select a current material before adopting a bake"));
    const auto text = read_bounded_file(manifest, production::ProductionReceiptLedger::max_serialized_bytes,
        "bake receipt manifest");
    if (!text) return fail(text.error());
    const auto ledger = production::ProductionReceiptLedger::deserialize(text.value());
    if (!ledger) return fail(ledger.error());
    if (ledger.value().size() != 1U)
        return fail(invalid("material adoption requires one published tile; UDIM material binding is unsupported"));
    const auto& receipt = ledger.value().records().front();
    assets::BlobStore store(manifest.parent_path() / "blobs", {68U * 1024U * 1024U, 256U});
    auto bytes = store.read(receipt.output_digest);
    if (!bytes) return fail(bytes.error());
    std::optional<application::AdoptBakedMaterialMapAction::PaddingInput> padding_input;
    if (receipt.key.algorithm == production::kBakePaddingAlgorithm) {
        const auto input_manifest = manifest.parent_path() / "receipts.carto-production-receipts";
        const auto input_text = read_bounded_file(input_manifest,
            production::ProductionReceiptLedger::max_serialized_bytes, "padding input receipt manifest");
        if (!input_text) return fail(input_text.error());
        const auto input_ledger = production::ProductionReceiptLedger::deserialize(input_text.value());
        if (!input_ledger) return fail(input_ledger.error());
        if (input_ledger.value().size() != 1U)
            return fail(invalid("padded material adoption requires one original bake tile"));
        const auto& input_receipt = input_ledger.value().records().front();
        auto input_bytes = store.read(input_receipt.output_digest);
        if (!input_bytes) return fail(input_bytes.error());
        padding_input.emplace(application::AdoptBakedMaterialMapAction::PaddingInput{
            input_receipt, std::move(input_bytes).value()});
    }
    return dispatch(application::AdoptBakedMaterialMapAction{snapshot.project_generation,
        snapshot.project_revision, object, material, found->revision, receipt,
        std::move(bytes).value(), std::move(justification), std::move(padding_input)});
}

core::Result<application::DispatchReceipt> UiController::reimport_material_texture(
    assets::TextureAssetId texture_id,
    const std::filesystem::path& path) {
    const auto fail = [this](core::Diagnostic diagnostic) {
        auto surfaced = diagnostic.with_context("native material texture reimport");
        record_ui_problem(surfaced);
        return core::Result<application::DispatchReceipt>::failure(std::move(surfaced));
    };
    if (texture_id == 0U || path.empty() || path.filename().empty()) {
        return fail(invalid(
            "material texture reimport requires a registered identity and source file"));
    }
    const auto application_snapshot = session_.snapshot();
    if (!application_snapshot.project_path.has_value()) {
        return fail(invalid_state(
            "save the project before reimporting a managed material texture source"));
    }
    const auto current = std::find_if(
        application_snapshot.texture_sources.begin(),
        application_snapshot.texture_sources.end(), [texture_id](const auto& source_record) {
            return source_record.id == texture_id;
        });
    if (current == application_snapshot.texture_sources.end()) {
        return fail(stale(
            "material texture source is no longer registered in the current project"));
    }

    const assets::TextureSourceLimits limits;
    const auto encoded = read_bounded_file(
        path, static_cast<std::size_t>(limits.max_source_bytes), "material texture source");
    if (!encoded) return fail(encoded.error());
    const auto* data = reinterpret_cast<const std::uint8_t*>(encoded.value().data());
    const std::span<const std::uint8_t> source(data, encoded.value().size());
    const auto inspected = assets::inspect_texture_source(source, {}, limits);
    if (!inspected) return fail(inspected.error());
    if (inspected.value().stage != assets::TextureSourceStage::container_inspected) {
        return fail(validation(
            "texture inspection returned an unsupported source stage"));
    }
    if (inspected.value().source.digest == current->content_digest) {
        return fail(invalid(
            "replacement texture source is identical to the current source bytes"));
    }
    if (std::any_of(application_snapshot.texture_sources.begin(),
            application_snapshot.texture_sources.end(),
            [texture_id, &inspected](const auto& source_record) {
                return source_record.id != texture_id &&
                    source_record.content_digest == inspected.value().source.digest;
            })) {
        return fail(invalid(
            "replacement texture bytes are already registered under another identity"));
    }
    const auto locator = persist_texture_source_blob(
        *application_snapshot.project_path, encoded.value(), inspected.value(), limits);
    if (!locator) return fail(locator.error());

    auto reimported = dispatch(application::ReimportMaterialTextureSourceAction{
        application_snapshot.project_generation,
        application_snapshot.project_revision,
        texture_id,
        current->revision,
        current->content_digest,
        inspected.value().source.digest,
        inspected.value().format,
        inspected.value().width,
        inspected.value().height});
    if (!reimported) return fail(reimported.error());
    return reimported;
}

core::Result<application::DispatchReceipt> UiController::import_reference_image(
    const std::filesystem::path& path) {
    const auto fail = [this](core::Diagnostic diagnostic) {
        auto surfaced = diagnostic.with_context("native reference-image import");
        record_ui_problem(surfaced);
        return core::Result<application::DispatchReceipt>::failure(std::move(surfaced));
    };
    if (path.empty() || path.filename().empty()) {
        return fail(invalid("reference-image import path must name a file"));
    }
    const auto initial = session_.snapshot();
    if (!initial.project_path.has_value()) {
        return fail(invalid_state(
            "save the project before importing a managed reference image"));
    }

    const assets::TextureSourceLimits limits;
    const auto encoded = read_bounded_file(
        path, static_cast<std::size_t>(limits.max_source_bytes), "reference image source");
    if (!encoded) return fail(encoded.error());
    const auto* data = reinterpret_cast<const std::uint8_t*>(encoded.value().data());
    const std::span<const std::uint8_t> source(data, encoded.value().size());
    const auto inspected = assets::inspect_texture_source(source, {}, limits);
    if (!inspected) return fail(inspected.error());
    if (inspected.value().stage != assets::TextureSourceStage::container_inspected) {
        return fail(validation(
            "reference-image inspection returned an unsupported source stage"));
    }

    std::error_code error;
    const auto requested_root = initial.project_path->parent_path().empty()
        ? std::filesystem::current_path(error)
        : initial.project_path->parent_path();
    if (error) return fail(io_error("unable to resolve the saved project directory"));
    const auto project_root = std::filesystem::weakly_canonical(requested_root, error);
    if (error || project_root.empty()) {
        return fail(io_error("unable to resolve the saved project directory"));
    }
    assets::BlobStore blob_store(
        project_root / ".carto-assets" / "source-blobs",
        assets::BlobStoreLimits{limits.max_source_bytes, 256U});
    const auto expected_blob = blob_store.path_for(inspected.value().source.digest);
    const auto relative_blob = expected_blob.lexically_relative(project_root);
    if (relative_blob.empty() || relative_blob.is_absolute() ||
        std::any_of(relative_blob.begin(), relative_blob.end(),
            [](const auto& component) { return component == ".."; })) {
        return fail(validation(
            "reference-image blob has no safe project-relative locator"));
    }
    const std::string relative_locator = relative_blob.generic_string();
    const std::string plane_identity =
        "reference.image." + inspected.value().source.digest.hex();
    const auto& current_catalog = initial.presentation_catalog;
    if (current_catalog.reference_planes().contains(plane_identity)) {
        return fail(invalid("this reference-image source already has a plane"));
    }

    const auto matching_source = std::find_if(
        initial.source_assets.begin(), initial.source_assets.end(),
        [&inspected, &relative_locator](const application::SourceAssetView& item) {
            return item.kind == assets::SourceAssetKind::image &&
                item.relative_source_path == relative_locator &&
                item.source_digest == inspected.value().source.digest;
        });
    const auto conflicting_path = std::find_if(
        initial.source_assets.begin(), initial.source_assets.end(),
        [&relative_locator](const application::SourceAssetView& item) {
            return item.relative_source_path == relative_locator;
        });
    const auto identity = "reference.image.source." + inspected.value().source.digest.hex();
    const auto identity_collision = std::find_if(
        initial.source_assets.begin(), initial.source_assets.end(),
        [&identity](const application::SourceAssetView& item) {
            return item.identity == identity;
        });
    if (matching_source == initial.source_assets.end() &&
        (conflicting_path != initial.source_assets.end() ||
         identity_collision != initial.source_assets.end())) {
        return fail(validation(
            "reference-image identity or content path conflicts with a registered source"));
    }

    core::Revision source_generation{1U};
    std::optional<assets::SourceReimportPlan> source_plan;
    if (matching_source != initial.source_assets.end()) {
        source_generation = matching_source->source_generation;
    } else {
        assets::SourceImportRecord record;
        record.identity = identity;
        record.relative_source_path = relative_locator;
        record.kind = assets::SourceAssetKind::image;
        record.source_digest = inspected.value().source.digest;
        record.importer_identity = "carto.import.image";
        record.importer_version = 1U;
        record.options.import_hierarchy = false;
        record.options.import_materials = false;
        record.options.import_normals = false;
        record.artifact_identity = "image." + plane_identity;
        record.artifact_digest = inspected.value().source.digest;
        auto plan = session_.preview_source_asset_addition(std::move(record));
        if (!plan) return fail(plan.error());
        const auto entry = std::find_if(plan.value().entries.begin(), plan.value().entries.end(),
            [&identity](const assets::SourceReimportPlanEntry& item) {
                return item.identity == identity;
            });
        if (entry == plan.value().entries.end() ||
            entry->change != assets::SourceReimportChange::added ||
            !entry->incoming.has_value()) {
            return fail(validation(
                "reference-image source plan did not contain the expected addition"));
        }
        source_generation = entry->incoming->source_generation;
        source_plan = std::move(plan.value());
    }

    project::ReferenceImagePlane plane;
    plane.identity = plane_identity;
    plane.source_asset_identity = matching_source != initial.source_assets.end()
        ? matching_source->identity : identity;
    plane.source_locator = relative_locator;
    plane.source_digest = inspected.value().source.digest;
    plane.source_generation = source_generation;
    plane.image_width_pixels = inspected.value().width;
    plane.image_height_pixels = inspected.value().height;
    plane.view = project::ReferencePlaneView::perspective;
    plane.width_meters = 1.0;
    plane.opacity = 1.0;
    plane.visible = true;
    plane.locked = false;
    if (auto valid = plane.validate(); !valid) return fail(valid.error());
    auto candidate_catalog = current_catalog;
    if (auto inserted = candidate_catalog.insert_reference_plane(plane); !inserted) {
        return fail(inserted.error());
    }
    if (auto valid = candidate_catalog.validate(); !valid) return fail(valid.error());

    const auto persisted = persist_texture_source_blob(
        *initial.project_path, encoded.value(), inspected.value(), limits);
    if (!persisted) return fail(persisted.error());
    if (persisted.value() != relative_locator) {
        return fail(stale(
            "reference-image locator changed while its bytes were being staged"));
    }

    if (source_plan.has_value()) {
        const auto registered = apply_source_reimport_plan(std::move(*source_plan));
        if (!registered) return fail(registered.error());
    }
    const auto before_catalog_commit = session_.snapshot();
    const auto committed = dispatch(application::SetPresentationCatalogAction{
        before_catalog_commit.project_generation,
        before_catalog_commit.project_revision,
        std::move(candidate_catalog)});
    if (!committed) {
        return fail(committed.error().with_context(
            "source bytes or registration may remain without a reference plane"));
    }
    return committed;
}

core::Result<application::DispatchReceipt> UiController::update_reference_image_plane(
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision,
    project::ReferenceImagePlane plane) {
    const auto fail = [this](core::Diagnostic diagnostic) {
        auto surfaced = diagnostic.with_context("reference-image plane edit");
        record_ui_problem(surfaced);
        return core::Result<application::DispatchReceipt>::failure(std::move(surfaced));
    };
    const auto before = session_.snapshot();
    if (before.project_generation != expected_project_generation ||
        before.project_revision != expected_project_revision) {
        return fail(stale(
            "reference-image edit snapshot no longer matches the project generation and revision"));
    }
    if (!before.project_path.has_value()) {
        return fail(invalid_state(
            "reference-image plane edits require a saved project"));
    }
    const auto current = before.presentation_catalog.reference_planes().find(plane.identity);
    if (current == before.presentation_catalog.reference_planes().end()) {
        return fail(stale("reference-image plane no longer exists in the project"));
    }
    const auto& original = current->second;
    if (plane.source_asset_identity != original.source_asset_identity ||
        plane.source_locator != original.source_locator ||
        plane.source_digest != original.source_digest ||
        plane.source_generation != original.source_generation ||
        plane.image_width_pixels != original.image_width_pixels ||
        plane.image_height_pixels != original.image_height_pixels) {
        return fail(validation(
            "reference-image plane edits cannot replace or rebind its source"));
    }

    auto normalized_candidate = plane;
    normalized_candidate.revision = original.revision;
    project::PresentationCatalog original_record;
    project::PresentationCatalog candidate_record;
    if (auto inserted = original_record.insert_reference_plane(original); !inserted) {
        return fail(inserted.error());
    }
    if (auto inserted = candidate_record.insert_reference_plane(normalized_candidate);
        !inserted) {
        return fail(inserted.error());
    }
    if (original_record.serialize() == candidate_record.serialize()) {
        return fail(invalid("reference-image plane edit contains no changes"));
    }
    if (original.revision.exhausted()) {
        return fail(invalid_state("reference-image plane revision space is exhausted"));
    }
    plane.revision = original.revision.next();
    if (auto valid = plane.validate(); !valid) return fail(valid.error());

    project::PresentationCatalog candidate;
    for (const auto& [object, camera] : before.presentation_catalog.cameras()) {
        static_cast<void>(object);
        if (auto inserted = candidate.insert_camera(camera); !inserted) {
            return fail(inserted.error());
        }
    }
    for (const auto& [object, light] : before.presentation_catalog.lights()) {
        static_cast<void>(object);
        if (auto inserted = candidate.insert_light(light); !inserted) {
            return fail(inserted.error());
        }
    }
    for (const auto& [identity, existing] :
            before.presentation_catalog.reference_planes()) {
        const auto& replacement = identity == plane.identity ? plane : existing;
        if (auto inserted = candidate.insert_reference_plane(replacement); !inserted) {
            return fail(inserted.error());
        }
    }
    if (auto valid = candidate.validate(); !valid) return fail(valid.error());
    return dispatch(application::SetPresentationCatalogAction{
        before.project_generation,
        before.project_revision,
        std::move(candidate)});
}

core::Result<application::DispatchReceipt>
UiController::update_reference_image_plane_views(
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision,
    std::vector<ReferenceImagePlaneViewEdit> edits) {
    const auto fail = [this](core::Diagnostic diagnostic) {
        auto surfaced = diagnostic.with_context("reference-image view-set edit");
        record_ui_problem(surfaced);
        return core::Result<application::DispatchReceipt>::failure(std::move(surfaced));
    };
    const auto before = session_.snapshot();
    constexpr std::size_t kMaxViewEdits = 4'096U;
    if (before.project_generation != expected_project_generation ||
        before.project_revision != expected_project_revision) {
        return fail(stale(
            "reference-image view edit snapshot no longer matches the project generation and revision"));
    }
    if (!before.project_path.has_value()) {
        return fail(invalid_state(
            "reference-image view-set edits require a saved project"));
    }
    if (edits.empty() || edits.size() > kMaxViewEdits) {
        return fail(validation(
            "reference-image view-set edit count is empty or exceeds its bound"));
    }

    std::set<std::string> seen;
    std::map<std::string, project::ReferenceImagePlane> replacements;
    const auto camera_world_transform = [&](scene::ObjectId camera_object)
            -> const core::Transform* {
        if (!before.presentation_catalog.cameras().contains(camera_object)) {
            return nullptr;
        }
        const auto object = std::find_if(before.objects.begin(), before.objects.end(),
            [camera_object](const application::ObjectView& item) {
                return item.object.id == camera_object;
            });
        return object == before.objects.end() ? nullptr : &object->world_transform;
    };
    const auto local_to_world_point = [](
            const core::Transform& transform, core::Vec3d point) {
        return transform.translation + transform.rotation.normalized().rotate(point);
    };
    const auto local_to_world_direction = [](
            const core::Transform& transform, core::Vec3d direction) {
        return transform.rotation.normalized().rotate(direction).normalized();
    };
    const auto world_to_local_point = [](
            const core::Transform& transform, core::Vec3d point) {
        const auto rotation = transform.rotation.normalized();
        const core::Quaternion inverse{-rotation.x, -rotation.y, -rotation.z, rotation.w};
        return inverse.rotate(point - transform.translation);
    };
    const auto world_to_local_direction = [](
            const core::Transform& transform, core::Vec3d direction) {
        const auto rotation = transform.rotation.normalized();
        const core::Quaternion inverse{-rotation.x, -rotation.y, -rotation.z, rotation.w};
        return inverse.rotate(direction).normalized();
    };
    for (auto& edit : edits) {
        if (!seen.insert(edit.identity).second) {
            return fail(validation(
                "reference-image view-set edit duplicates a plane identity"));
        }
        const auto current = before.presentation_catalog.reference_planes().find(
            edit.identity);
        if (current == before.presentation_catalog.reference_planes().end()) {
            return fail(stale("reference-image view edit names a missing plane"));
        }
        const auto& original = current->second;
        if (original.locked) {
            return fail(core::Diagnostic(
                core::ErrorCode::unsupported,
                "locked reference-image view placement cannot be changed"));
        }
        auto candidate = original;
        candidate.view = edit.view;
        candidate.view_set_identity = std::move(edit.view_set_identity);
        candidate.pinned_camera = edit.pinned_camera;
        if (candidate.view != project::ReferencePlaneView::camera_pinned) {
            candidate.camera_local_placement = false;
        }

        const bool same_camera_pin =
            original.camera_local_placement &&
            original.view == project::ReferencePlaneView::camera_pinned &&
            candidate.view == project::ReferencePlaneView::camera_pinned &&
            original.pinned_camera == candidate.pinned_camera;
        if (!same_camera_pin &&
            (original.view == project::ReferencePlaneView::camera_pinned ||
             candidate.view == project::ReferencePlaneView::camera_pinned)) {
            core::Vec3d world_origin = original.origin;
            core::Vec3d world_normal = original.normal;
            core::Vec3d world_up = original.up;
            if (original.view == project::ReferencePlaneView::camera_pinned &&
                original.camera_local_placement) {
                const auto* old_camera_transform = camera_world_transform(
                    *original.pinned_camera);
                if (old_camera_transform == nullptr || !old_camera_transform->finite()) {
                    return fail(core::Diagnostic(core::ErrorCode::stale_data,
                        "the reference plane's authored camera transform is unavailable"));
                }
                world_origin = local_to_world_point(*old_camera_transform, original.origin);
                world_normal = local_to_world_direction(*old_camera_transform, original.normal);
                world_up = local_to_world_direction(*old_camera_transform, original.up);
            }

            candidate.origin = world_origin;
            candidate.normal = world_normal;
            candidate.up = world_up;
            if (candidate.view == project::ReferencePlaneView::camera_pinned) {
                if (!candidate.pinned_camera.has_value()) {
                    return fail(validation(
                        "camera-pinned reference plane requires an authored camera"));
                }
                const auto* new_camera_transform = camera_world_transform(
                    *candidate.pinned_camera);
                if (new_camera_transform == nullptr || !new_camera_transform->finite()) {
                    return fail(core::Diagnostic(core::ErrorCode::stale_data,
                        "the selected authored camera transform is unavailable"));
                }
                candidate.origin = world_to_local_point(*new_camera_transform, world_origin);
                candidate.normal = world_to_local_direction(*new_camera_transform, world_normal);
                candidate.up = world_to_local_direction(*new_camera_transform, world_up);
                candidate.camera_local_placement = true;
            }
        }
        switch (candidate.view) {
        case project::ReferencePlaneView::front:
            candidate.normal = {0.0, 0.0, 1.0};
            candidate.up = {0.0, 1.0, 0.0};
            break;
        case project::ReferencePlaneView::side:
            candidate.normal = {1.0, 0.0, 0.0};
            candidate.up = {0.0, 1.0, 0.0};
            break;
        case project::ReferencePlaneView::top:
            candidate.normal = {0.0, -1.0, 0.0};
            candidate.up = {0.0, 0.0, 1.0};
            break;
        case project::ReferencePlaneView::perspective:
        case project::ReferencePlaneView::camera_pinned:
            break;
        }
        const auto same_vector = [](core::Vec3d first, core::Vec3d second) {
            return first.x == second.x && first.y == second.y && first.z == second.z;
        };
        if (candidate.view == original.view &&
            candidate.view_set_identity == original.view_set_identity &&
            candidate.pinned_camera == original.pinned_camera &&
            candidate.camera_local_placement == original.camera_local_placement &&
            same_vector(candidate.normal, original.normal) &&
            same_vector(candidate.up, original.up)) {
            continue;
        }
        if (original.revision.exhausted()) {
            return fail(invalid_state(
                "reference-image plane revision space is exhausted"));
        }
        candidate.revision = original.revision.next();
        if (auto valid = candidate.validate(); !valid) {
            return fail(valid.error());
        }
        replacements.emplace(candidate.identity, std::move(candidate));
    }
    if (replacements.empty()) {
        return fail(invalid("reference-image view-set edit contains no changes"));
    }

    project::PresentationCatalog candidate;
    for (const auto& [object, camera] : before.presentation_catalog.cameras()) {
        static_cast<void>(object);
        if (auto inserted = candidate.insert_camera(camera); !inserted) {
            return fail(inserted.error());
        }
    }
    for (const auto& [object, light] : before.presentation_catalog.lights()) {
        static_cast<void>(object);
        if (auto inserted = candidate.insert_light(light); !inserted) {
            return fail(inserted.error());
        }
    }
    for (const auto& [identity, existing] :
            before.presentation_catalog.reference_planes()) {
        const auto replacement = replacements.find(identity);
        const auto& plane = replacement == replacements.end()
            ? existing : replacement->second;
        if (auto inserted = candidate.insert_reference_plane(plane); !inserted) {
            return fail(inserted.error());
        }
    }
    if (auto valid = candidate.validate(); !valid) return fail(valid.error());
    return dispatch(application::SetPresentationCatalogAction{
        before.project_generation,
        before.project_revision,
        std::move(candidate)});
}

core::Result<std::vector<std::uint8_t>> UiController::read_reference_image_source_bytes(
    std::string_view identity) {
    auto source = session_.read_reference_image_source_bytes(identity);
    if (!source) {
        auto surfaced = source.error().with_context("native reference-image source read");
        record_ui_problem(surfaced);
        return core::Result<std::vector<std::uint8_t>>::failure(std::move(surfaced));
    }
    return source;
}

core::Result<assets::DecodedRgba8Texture> UiController::decode_reference_image_tga(
    std::string_view identity) {
    auto decoded = session_.decode_reference_image_tga(identity);
    if (!decoded) {
        auto surfaced = decoded.error().with_context("native reference-image preview");
        record_ui_problem(surfaced);
        return core::Result<assets::DecodedRgba8Texture>::failure(std::move(surfaced));
    }
    return decoded;
}

core::Result<assets::DecodedRgba8Texture> UiController::decode_reference_image(
    std::string_view identity, std::uint64_t expected_project_generation,
    core::Revision expected_project_revision) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        current.project_revision != expected_project_revision) {
        auto diagnostic = stale("reference-image preview belongs to an earlier project state");
        record_ui_problem(diagnostic);
        return core::Result<assets::DecodedRgba8Texture>::failure(std::move(diagnostic));
    }
    auto decoded = session_.decode_reference_image(identity);
    if (!decoded) {
        auto surfaced = decoded.error().with_context("native reference-image preview");
        record_ui_problem(surfaced);
        return core::Result<assets::DecodedRgba8Texture>::failure(std::move(surfaced));
    }
    const auto after = session_.snapshot();
    if (after.project_generation != expected_project_generation ||
        after.project_revision != expected_project_revision) {
        auto diagnostic = stale("project changed while reference-image pixels were decoding");
        record_ui_problem(diagnostic);
        return core::Result<assets::DecodedRgba8Texture>::failure(std::move(diagnostic));
    }
    return decoded;
}

core::Result<application::DispatchReceipt> UiController::apply_inspector_transform(
    const application::SetObjectTransformAction& action,
    std::uint64_t expected_project_generation) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        !action.expected_project_revision.has_value() ||
        current.project_revision != *action.expected_project_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "transform inspector belongs to an earlier project state"));
    }
    const auto selected = current.selection.component_object.value_or(
        current.selection.objects.empty() ? scene::ObjectId{} : current.selection.objects.front());
    if (!selected || selected != action.object) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "transform inspector selection changed"));
    }
    return dispatch(action);
}

core::Result<application::DispatchReceipt> UiController::apply_inspector_vertex_position(
    scene::ObjectId object, geometry::VertexId vertex, core::Vec3d position,
    std::uint64_t expected_project_generation, core::Revision expected_project_revision) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        current.project_revision != expected_project_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "vertex inspector belongs to an earlier project state"));
    }
    const auto& groups = current.selection.component_groups;
    if (current.selection.mode != editor::SelectionMode::vertex || groups.size() != 1U ||
        groups.front().object != object || groups.front().vertices.size() != 1U ||
        groups.front().vertices.front() != vertex) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "vertex inspector requires its exact selected owner and vertex"));
    }
    editor::ToolArguments arguments;
    arguments.position = position;
    return dispatch(application::InvokeToolAction{"mesh.set-vertex-position", arguments});
}

core::Result<application::DispatchReceipt> UiController::generate_unique_lightmap_uv(
    const application::GenerateUniqueLightmapUvAction& action,
    std::uint64_t expected_project_generation) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        current.project_revision != action.expected_project_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "lightmap UV controls belong to an earlier project state"));
    }
    if (current.selection.mode != editor::SelectionMode::object ||
        current.selection.objects.size() != 1U ||
        current.selection.objects.front() != action.object) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "lightmap UV generation requires one selected mesh object"));
    }
    return dispatch(action);
}

core::Result<application::DispatchReceipt> UiController::pack_uv_islands(
    const application::PackUvIslandsAction& action,
    std::uint64_t expected_project_generation) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        action.expected_project_generation != expected_project_generation ||
        current.project_revision != action.expected_project_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "UV island pack controls belong to an earlier project state"));
    }
    if (current.selection.mode != editor::SelectionMode::object ||
        current.selection.objects.size() != 1U ||
        current.selection.objects.front() != action.object) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "UV island packing requires one selected mesh object"));
    }
    return dispatch(action);
}

core::Result<application::DispatchReceipt> UiController::relax_uv_triangles(
    const application::RelaxUvTrianglesAction& action,
    std::uint64_t expected_project_generation) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        action.expected_project_generation != expected_project_generation ||
        current.project_revision != action.expected_project_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "UV relaxation controls belong to an earlier project state"));
    }
    if (current.selection.mode != editor::SelectionMode::object ||
        current.selection.objects.size() != 1U ||
        current.selection.objects.front() != action.object) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "UV relaxation requires one selected mesh object"));
    }
    return dispatch(action);
}

core::Result<application::DispatchReceipt> UiController::project_uv_planar(
    const application::ProjectUvPlanarAction& action,
    std::uint64_t expected_project_generation) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        action.expected_project_generation != expected_project_generation ||
        current.project_revision != action.expected_project_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "UV planar projection controls belong to an earlier project state"));
    }
    if (current.selection.mode != editor::SelectionMode::object ||
        current.selection.objects.size() != 1U ||
        current.selection.objects.front() != action.object) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "UV planar projection requires one selected mesh object"));
    }
    return dispatch(action);
}

core::Result<application::DispatchReceipt> UiController::set_uv_coordinate(
    const application::SetUvCoordinateAction& action,
    std::uint64_t expected_project_generation) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        action.expected_project_generation != expected_project_generation ||
        current.project_revision != action.expected_project_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "UV coordinate draft belongs to an earlier project state"));
    }
    if (current.selection.mode != editor::SelectionMode::face ||
        current.selection.component_object != action.object ||
        current.selection.component_mesh_revision != action.expected_mesh_revision ||
        current.selection.faces.size() != 1U ||
        current.selection.faces.front() != action.face) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "UV coordinate edit requires its exact selected face and mesh revision"));
    }
    return dispatch(action);
}

core::Result<application::DispatchReceipt> UiController::set_uv_seam_mark(
    const application::SetUvSeamMarkAction& action,
    std::uint64_t expected_project_generation) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        action.expected_project_generation != expected_project_generation ||
        current.project_revision != action.expected_project_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "UV seam marker draft belongs to an earlier project state"));
    }
    if (current.selection.mode != editor::SelectionMode::face ||
        current.selection.component_object != action.object ||
        current.selection.component_mesh_revision != action.expected_mesh_revision ||
        current.selection.faces.size() != 1U ||
        current.selection.faces.front() != action.selected_face) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "UV seam marker requires its exact selected face and mesh revision"));
    }
    return dispatch(action);
}

core::Result<application::DispatchReceipt> UiController::align_uv_seam(
    const application::AlignUvSeamAction& action,
    std::uint64_t expected_project_generation) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        action.expected_project_generation != expected_project_generation ||
        current.project_revision != action.expected_project_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "UV seam draft belongs to an earlier project state"));
    }
    if (current.selection.mode != editor::SelectionMode::face ||
        current.selection.component_object != action.object ||
        current.selection.component_mesh_revision != action.expected_mesh_revision ||
        current.selection.faces.size() != 1U ||
        current.selection.faces.front() != action.selected_face) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "UV seam edit requires its exact selected face and mesh revision"));
    }
    return dispatch(action);
}

core::Result<application::DispatchReceipt> UiController::relink_moved_source(
    const application::RelinkMovedSourceAction& action,
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision) {
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        current.project_revision != expected_project_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "source relink controls belong to an earlier project state"));
    }
    return dispatch(action);
}

core::Result<SourceFileObservation> observe_source_file(
    const std::filesystem::path& path, std::stop_token stop, assets::FileHashProgress* progress) {
    using Result = core::Result<SourceFileObservation>;
    constexpr std::size_t maximum_bytes = 128U * 1024U * 1024U;
    const auto observed = assets::hash_bounded_file(path, maximum_bytes, stop, progress);
    if (!observed) return Result::failure(observed.error());
    return Result::success(SourceFileObservation{observed.value().digest,
                                                  static_cast<std::size_t>(observed.value().bytes)});
}

core::Result<SourceFileComparison> UiController::compare_source_file(
    std::string identity, const std::filesystem::path& path,
    std::uint64_t expected_project_generation, core::Revision expected_project_revision) const {
    using Result = core::Result<SourceFileComparison>;
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation || current.project_revision != expected_project_revision)
        return Result::failure(stale("source comparison belongs to an earlier project state"));
    const auto source = std::find_if(current.source_assets.begin(), current.source_assets.end(),
        [&identity](const auto& candidate) { return candidate.identity == identity; });
    if (source == current.source_assets.end())
        return Result::failure(core::Diagnostic(core::ErrorCode::not_found, "source identity is not registered"));
    const auto observed = observe_source_file(path);
    if (!observed) return Result::failure(observed.error());
    const auto after = session_.snapshot();
    if (after.project_generation != expected_project_generation || after.project_revision != expected_project_revision ||
        after.project_path != current.project_path)
        return Result::failure(stale("project changed while the selected file was compared"));
    const auto latest = std::find_if(after.source_assets.begin(), after.source_assets.end(),
        [&identity](const auto& candidate) { return candidate.identity == identity; });
    if (latest == after.source_assets.end() || latest->source_generation != source->source_generation ||
        latest->source_digest != source->source_digest)
        return Result::failure(stale("registered source changed while the selected file was compared"));
    return Result::success(SourceFileComparison{
        std::move(identity), expected_project_generation, expected_project_revision,
        source->source_generation, source->source_digest, observed.value().digest, observed.value().bytes});
}

core::Result<application::RelinkMovedSourceAction> UiController::review_moved_source_relink(
    std::string identity, const std::filesystem::path& path,
    std::uint64_t expected_project_generation, core::Revision expected_project_revision) const {
    using Result = core::Result<application::RelinkMovedSourceAction>;
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation || current.project_revision != expected_project_revision)
        return Result::failure(stale("source review belongs to an earlier project state"));
    if (!current.project_path.has_value())
        return Result::failure(invalid_state("save the project before reviewing a moved source"));
    const auto source = std::find_if(current.source_assets.begin(), current.source_assets.end(),
        [&identity](const auto& candidate) { return candidate.identity == identity; });
    if (source == current.source_assets.end())
        return Result::failure(core::Diagnostic(core::ErrorCode::not_found, "source identity is not registered"));
    constexpr std::size_t maximum_bytes = 128U * 1024U * 1024U;
    const auto bytes = read_bounded_file(path, maximum_bytes, "moved source");
    if (!bytes) return Result::failure(bytes.error());
    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.value().data());
    const auto digest = assets::sha256(std::span<const std::uint8_t>{data, bytes.value().size()});
    if (digest != source->source_digest)
        return Result::failure(validation("moved source bytes differ from the registered source; use reimport for changed content"));
    const auto after = session_.snapshot();
    if (after.project_generation != expected_project_generation || after.project_revision != expected_project_revision ||
        after.project_path != current.project_path)
        return Result::failure(stale("project changed while the moved source was reviewed"));
    return Result::success(application::RelinkMovedSourceAction{std::move(identity), digest});
}

core::Result<application::DispatchReceipt> UiController::apply_reviewed_source_relink(
    const application::RelinkMovedSourceAction& reviewed, const std::filesystem::path& path,
    const std::filesystem::path& expected_project_path,
    std::uint64_t expected_project_generation, core::Revision expected_project_revision) {
    using Result = core::Result<application::DispatchReceipt>;
    if (expected_project_path.empty() || session_.snapshot().project_path != expected_project_path)
        return Result::failure(stale("saved project path changed after source review"));
    const auto current_review = review_moved_source_relink(
        reviewed.identity, path, expected_project_generation, expected_project_revision);
    if (!current_review) return Result::failure(current_review.error());
    if (current_review.value().staged_digest != reviewed.staged_digest)
        return Result::failure(stale("moved source bytes changed after review"));
    const auto staged = prepare_moved_source_relink(
        reviewed.identity, path, expected_project_generation, expected_project_revision);
    if (!staged) return Result::failure(staged.error());
    if (staged.value().staged_digest != reviewed.staged_digest)
        return Result::failure(stale("moved source bytes changed while staging"));
    if (session_.snapshot().project_path != expected_project_path)
        return Result::failure(stale("saved project path changed while staging"));
    return relink_moved_source(staged.value(), expected_project_generation, expected_project_revision);
}

core::Result<application::RelinkMovedSourceAction> UiController::prepare_moved_source_relink(
    std::string identity,
    const std::filesystem::path& path,
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision) {
    using Result = core::Result<application::RelinkMovedSourceAction>;
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        current.project_revision != expected_project_revision) {
        return Result::failure(stale("source relink preparation belongs to an earlier project state"));
    }
    if (!current.project_path.has_value()) {
        return Result::failure(invalid_state("save the project before preparing a moved source"));
    }
    const auto source = std::find_if(current.source_assets.begin(), current.source_assets.end(),
        [&identity](const auto& candidate) { return candidate.identity == identity; });
    if (source == current.source_assets.end()) {
        return Result::failure(core::Diagnostic(core::ErrorCode::not_found,
            "source relink identity is not registered in this project"));
    }
    constexpr std::size_t maximum_bytes = 128U * 1024U * 1024U;
    const auto bytes = read_bounded_file(path, maximum_bytes, "moved source");
    if (!bytes) return Result::failure(bytes.error());
    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.value().data());
    const auto digest = assets::sha256(std::span<const std::uint8_t>{data, bytes.value().size()});
    if (digest != source->source_digest) {
        return Result::failure(validation(
            "moved source bytes differ from the registered source; use reimport for changed content"));
    }
    std::error_code error;
    const auto requested_root = current.project_path->parent_path().empty()
        ? std::filesystem::current_path(error) : current.project_path->parent_path();
    if (error) return Result::failure(io_error("unable to resolve the saved project directory"));
    const auto native_root = core::native_io_path(requested_root, error);
    if (error) return Result::failure(io_error("unable to resolve the saved project directory"));
    const auto project_root = std::filesystem::weakly_canonical(native_root, error);
    if (error || project_root.empty()) {
        return Result::failure(io_error("unable to resolve the saved project directory"));
    }
    assets::BlobStore store(project_root / ".carto-assets" / "source-blobs");
    const auto destination = store.path_for(digest);
    if (auto checked = validate_managed_directory_chain(project_root, destination.parent_path()); !checked) {
        return Result::failure(checked.error());
    }
    const auto native_destination = core::native_io_path(destination, error);
    if (error) return Result::failure(io_error("unable to resolve the managed source blob"));
    const auto status = std::filesystem::symlink_status(native_destination, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        return Result::failure(io_error("unable to inspect the managed source blob"));
    }
    if (std::filesystem::is_symlink(status) ||
        (std::filesystem::exists(status) && !std::filesystem::is_regular_file(status))) {
        return Result::failure(validation("managed source blob is a link or non-file"));
    }
    const auto stored = store.put(std::string_view{bytes.value()}, "application/octet-stream");
    if (!stored) return Result::failure(stored.error());
    if (stored.value().digest != digest) {
        return Result::failure(validation("moved source digest changed during persistence"));
    }
    const auto canonical_destination = std::filesystem::canonical(native_destination, error);
    if (error || !is_within_directory(project_root, canonical_destination)) {
        return Result::failure(validation("moved source blob resolved outside the saved project directory"));
    }
    if (auto verified = store.verify(digest); !verified) return Result::failure(verified.error());
    const auto after = session_.snapshot();
    if (after.project_generation != expected_project_generation ||
        after.project_revision != expected_project_revision || after.project_path != current.project_path) {
        return Result::failure(stale("project changed while the moved source was staged"));
    }
    return Result::success(application::RelinkMovedSourceAction{std::move(identity), digest});
}

core::Result<assets::SourceReimportPlan> UiController::preview_source_reimport(
    std::vector<assets::SourceImportRecord> incoming) const {
    return session_.preview_source_reimport(std::move(incoming));
}

core::Result<assets::SourceReimportPlan> UiController::preview_source_asset_metadata(
    std::string_view identity,
    core::Revision expected_source_generation,
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision,
    std::vector<std::string> authored_tags,
    std::vector<std::string> dependencies) const {
    return session_.preview_source_asset_metadata(
        identity, expected_source_generation, expected_project_generation,
        expected_project_revision, std::move(authored_tags), std::move(dependencies));
}

core::Result<void> UiController::verify_source_asset_blob(
    std::string_view identity,
    core::Revision expected_source_generation,
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision) const {
    return session_.verify_source_asset_blob(identity, expected_source_generation,
        expected_project_generation, expected_project_revision);
}

core::Result<assets::BlobOrphanReport> UiController::inspect_source_blob_store(
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision,
    std::optional<application::PendingMeshReimportBlobReview> pending_mesh_reimport) const {
    return session_.inspect_source_blob_store(
        expected_project_generation, expected_project_revision,
        std::move(pending_mesh_reimport));
}

core::Result<condition::SweepEndpointSpatialReview>
UiController::inspect_sweep_endpoint_spatial_fit(
    const condition::SweepEndpointPortBinding& binding,
    const condition::SweepEndpointSpatialPolicy& policy,
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision) const {
    return session_.inspect_sweep_endpoint_spatial_fit(
        binding, policy, expected_project_generation, expected_project_revision);
}

core::Result<application::DispatchReceipt> UiController::apply_source_reimport_plan(
    assets::SourceReimportPlan plan) {
    return dispatch(application::ApplySourceReimportPlanAction{std::move(plan)});
}

core::Result<application::DispatchReceipt> UiController::import_engineering_fixture() {
    return dispatch_with_category(
        application::ImportEngineeringFixtureAction{},
        OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::import_engineering_authoring(
    const std::filesystem::path& path) {
    auto bytes = read_bounded_file(
        path, engineering::AuthoringDocument::kMaxSerializedBytes,
        "engineering authoring document");
    if (!bytes) return core::Result<application::DispatchReceipt>::failure(bytes.error());
    return dispatch_with_category(
        application::ImportEngineeringAuthoringAction{std::move(bytes).value()},
        OperationCategory::provider);
}

core::Result<engineering::ImportProbe> UiController::probe_engineering_step(
    const std::filesystem::path& path) const {
    auto prefix = read_file_prefix(path, engineering::kMaxStepHeaderProbeBytes,
        "STEP source");
    if (!prefix) return core::Result<engineering::ImportProbe>::failure(prefix.error());
    engineering::StepAp242Provider provider;
    return provider.probe(prefix.value());
}

core::Result<application::DispatchReceipt> UiController::import_engineering_bom_csv(
    const std::filesystem::path& path) {
    auto bytes = read_bounded_file(path, engineering::kMaxBomCsvBytes,
        "engineering BOM CSV");
    if (!bytes) return core::Result<application::DispatchReceipt>::failure(bytes.error());
    const auto snapshot = session_.snapshot();
    if (!snapshot.engineering.present) {
        return core::Result<application::DispatchReceipt>::failure(invalid(
            "import the engineering authoring document before importing its BOM"));
    }
    return dispatch_with_category(
        application::ImportEngineeringBomCsvAction{
            snapshot.project_revision,
            snapshot.engineering.authored_revision,
            path.filename().generic_string(),
            std::move(bytes).value()},
        OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::import_engineering_requirement_csv(
    const std::filesystem::path& path) {
    auto bytes = read_bounded_file(path, engineering::kMaxRequirementCsvBytes,
        "engineering requirement CSV");
    if (!bytes) return core::Result<application::DispatchReceipt>::failure(bytes.error());
    const auto snapshot = session_.snapshot();
    if (!snapshot.engineering.present) {
        return core::Result<application::DispatchReceipt>::failure(invalid(
            "import the engineering authoring document before importing requirements"));
    }
    return dispatch_with_category(
        application::ImportEngineeringRequirementCsvAction{
            snapshot.project_revision,
            snapshot.engineering.authored_revision,
            path.filename().generic_string(),
            std::move(bytes).value()},
        OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::import_engineering_path_result(
    const std::filesystem::path& path) {
    auto bytes = read_bounded_file(path, engineering::VantaPathResult::kMaxSerializedBytes,
        "VANTA path result");
    if (!bytes) return core::Result<application::DispatchReceipt>::failure(bytes.error());
    const auto snapshot = session_.snapshot();
    if (!snapshot.engineering.present) {
        return core::Result<application::DispatchReceipt>::failure(invalid(
            "import the engineering authoring document before importing a VANTA path result"));
    }
    return dispatch_with_category(
        application::ImportEngineeringPathResultAction{
            snapshot.project_revision,
            snapshot.engineering.authored_revision,
            std::move(bytes).value()},
        OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::attach_engineering_evidence(
    const std::filesystem::path& path,
    engineering::SourceKind kind) {
    if (kind != engineering::SourceKind::drawing &&
        kind != engineering::SourceKind::specification) {
        return core::Result<application::DispatchReceipt>::failure(invalid(
            "opaque engineering evidence supports drawing or specification sources only"));
    }
    auto bytes = read_bounded_file(path,
        engineering::kMaxEngineeringEvidenceBytes, "engineering evidence");
    if (!bytes) return core::Result<application::DispatchReceipt>::failure(bytes.error());
    const auto snapshot = session_.snapshot();
    if (!snapshot.engineering.present) {
        return core::Result<application::DispatchReceipt>::failure(invalid(
            "import engineering authoring before attaching source evidence"));
    }
    return dispatch_with_category(
        application::AttachEngineeringEvidenceAction{
            snapshot.project_revision,
            snapshot.engineering.authored_revision,
            kind,
            path.filename().generic_string(),
            std::move(bytes).value()},
        OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::create_engineering_characteristic(
    const application::CreateEngineeringCharacteristicAction& action) {
    return dispatch_with_category(action, OperationCategory::committed_command);
}

core::Result<application::DispatchReceipt> UiController::create_engineering_target(
    const application::CreateEngineeringTargetAction& action) {
    return dispatch_with_category(action, OperationCategory::committed_command);
}

core::Result<application::DispatchReceipt> UiController::update_engineering_workcell(
    const application::UpdateEngineeringWorkcellAction& action) {
    return dispatch_with_category(action, OperationCategory::committed_command);
}

core::Result<application::DispatchReceipt> UiController::create_engineering_keep_out(
    const application::CreateEngineeringKeepOutAction& action) {
    return dispatch_with_category(action, OperationCategory::committed_command);
}

core::Result<application::DispatchReceipt> UiController::create_engineering_workcell_frame(
    const application::CreateEngineeringWorkcellFrameAction& action) {
    return dispatch_with_category(action, OperationCategory::committed_command);
}

core::Result<void> UiController::export_engineering_authoring(
    const std::filesystem::path& path) const {
    const auto authoring = session_.engineering_authoring();
    if (!authoring) return core::Result<void>::failure(authoring.error());
    return write_atomic_file(
        path, authoring.value().serialize(), "engineering authoring document");
}

core::Result<application::DispatchReceipt> UiController::invalidate_engineering_source(
    engineering::Id source_id,
    std::string new_revision,
    assets::Sha256Digest new_digest) {
    return dispatch_with_category(
        application::InvalidateEngineeringSourceAction{
            source_id, std::move(new_revision), new_digest},
        OperationCategory::provider);
}

core::Result<engineering::InspectionPackage> UiController::build_engineering_package() const {
    const auto authoring = session_.engineering_authoring();
    if (!authoring) {
        return core::Result<engineering::InspectionPackage>::failure(authoring.error().with_context(
            "engineering publication"));
    }
    const auto snapshot = session_.snapshot();
    return engineering::InspectionPackage::publish(
        authoring.value(), snapshot.project_revision, authoring.value().project_namespace);
}

core::Result<engineering::PackageAdmissionResult> UiController::admit_engineering_package() const {
    const auto package = build_engineering_package();
    if (!package) {
        return core::Result<engineering::PackageAdmissionResult>::failure(package.error());
    }
    return engineering::admit_for_consumer(package.value());
}

core::Result<void> UiController::publish_engineering_package(
    const std::filesystem::path& path) const {
    if (path.empty() || path.filename().empty()) {
        return core::Result<void>::failure(invalid(
            "engineering publication path must name a file"));
    }
    const auto package = build_engineering_package();
    if (!package) return core::Result<void>::failure(package.error());
    const auto admission = engineering::admit_for_consumer(package.value());
    if (!admission) return core::Result<void>::failure(admission.error().with_context(
        "engineering publication admission"));
    if (admission.value().status != engineering::PackageAdmissionStatus::admit) {
        return core::Result<void>::failure(validation(
            "engineering publication was refused at the runtime boundary"));
    }
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code error;
        const bool exists = std::filesystem::exists(parent, error);
        if (error || !exists || !std::filesystem::is_directory(parent, error) || error) {
            return core::Result<void>::failure(io_error(
                "engineering publication parent is unavailable"));
        }
    }
    const auto temporary = preference_temporary_path(path);
    const std::string bytes = package.value().serialize();
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream) return core::Result<void>::failure(io_error(
        "unable to create engineering publication package"));
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.flush();
    stream.close();
    if (!stream) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return core::Result<void>::failure(io_error(
            "unable to write engineering publication package"));
    }
    const auto replaced = atomic_replace(temporary, path);
    if (!replaced) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return replaced;
    }
    return core::Result<void>::success();
}

core::Result<application::DispatchReceipt> UiController::import_condition_fixture() {
    return dispatch_with_category(
        application::ImportConditionFixtureAction{}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::import_condition_authoring(
    const std::filesystem::path& path) {
    auto bytes = read_bounded_file(
        path, condition::AuthoringDocument::kMaxSerializedBytes,
        "CONDITION authoring document");
    if (!bytes) return core::Result<application::DispatchReceipt>::failure(bytes.error());
    return dispatch_with_category(
        application::ImportConditionAuthoringAction{std::move(bytes).value()},
        OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::import_condition_audio_clip(
    const std::filesystem::path& path) {
    auto bytes = read_bounded_file(path, condition::kMaxWaveClipBytes, "WAVE audio clip");
    if (!bytes) return core::Result<application::DispatchReceipt>::failure(bytes.error());
    const std::string& encoded = bytes.value();
    const auto byte_span = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(encoded.data()), encoded.size()};
    const auto inspection = condition::inspect_wave_clip(byte_span);
    if (!inspection) return core::Result<application::DispatchReceipt>::failure(
        inspection.error().with_context("WAVE audio clip inspection"));

    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION audio clip import"));
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    if (authoring.value().sources.size() >=
        condition::AuthoringDocument::kMaxRecordsPerKind) {
        return core::Result<application::DispatchReceipt>::failure(validation(
            "CONDITION source evidence count exceeds its limit"));
    }
    const auto maximum = std::max_element(authoring.value().sources.begin(),
        authoring.value().sources.end(), [](const auto& left, const auto& right) {
            return left.id < right.id;
        });
    if (maximum != authoring.value().sources.end() &&
        maximum->id == std::numeric_limits<condition::Id>::max()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION source identity space is exhausted"));
    }

    const assets::Sha256Digest digest = assets::sha256(byte_span);
    constexpr std::string_view import_settings =
        "Cartographer.WaveImport/v1;RIFF-WAVE;PCM8-16-24-32-or-IEEE-F32-F64;metadata-only";
    const auto settings_bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(import_settings.data()), import_settings.size()};
    condition::SourceEvidence source;
    source.id = maximum == authoring.value().sources.end() ? 1U : maximum->id + 1U;
    source.kind = condition::SourceKind::imported_asset;
    source.label = "WAVE clip " + digest.hex().substr(0U, 12U);
    source.logical_locator = "audio/sha256/" + digest.hex() + ".wav";
    source.revision = "sha256:" + digest.hex();
    source.digest = digest;
    source.producer_identity = "Cartographer.WaveImport";
    source.producer_version = "1";
    source.import_settings_digest = assets::sha256(settings_bytes);
    source.reviewed = false;
    source.current = true;
    source.diagnostics.push_back("WAVE inspected: " +
        std::string(inspection.value().encoding_name()) + ", " +
        std::to_string(inspection.value().channels) + " channels, " +
        std::to_string(inspection.value().sample_rate) + " Hz, " +
        std::to_string(inspection.value().bits_per_sample) + " bit, " +
        std::to_string(inspection.value().frame_count) + " frames");
    authoring.value().sources.push_back(std::move(source));
    std::sort(authoring.value().sources.begin(), authoring.value().sources.end(),
        [](const auto& left, const auto& right) { return left.id < right.id; });
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::bind_condition_asset_to_object(
    condition::Id asset_id,
    scene::ObjectId object_id,
    core::Revision expected_project_revision,
    core::Revision expected_authoring_revision) {
    return dispatch_with_category(application::BindConditionAssetObjectAction{
        expected_project_revision,
        expected_authoring_revision,
        asset_id,
        object_id}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_interaction_anchor(
    condition::InteractionAnchor anchor,
    core::Revision expected_project_revision,
    core::Revision expected_authoring_revision) {
    return dispatch_with_category(application::AddConditionInteractionAnchorAction{
        expected_project_revision,
        expected_authoring_revision,
        std::move(anchor)}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_prefab(
    condition::PrefabRecord prefab,
    core::Revision expected_project_revision,
    core::Revision expected_authoring_revision) {
    return dispatch_with_category(application::AddConditionPrefabAction{
        expected_project_revision,
        expected_authoring_revision,
        std::move(prefab)}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::instantiate_condition_prefab(
    condition::Id prefab_id,
    std::string name,
    core::Vec3d world_position,
    core::Revision expected_project_revision,
    core::Revision expected_authoring_revision) {
    return dispatch_with_category(application::InstantiateConditionPrefabAction{
        expected_project_revision,
        expected_authoring_revision,
        prefab_id,
        std::move(name),
        world_position}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::rebase_condition_prefab(
    application::RebaseConditionPrefabAction action) {
    return dispatch_with_category(std::move(action), OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::replace_connection_port_graph(
    application::ReplaceConnectionPortGraphAction action) {
    return dispatch_with_category(std::move(action), OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_connection_port(
    application::AddConnectionPortAction action) {
    return dispatch_with_category(std::move(action), OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::remove_connection_port(
    application::RemoveConnectionPortAction action) {
    return dispatch_with_category(std::move(action), OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::remove_connection_edge(
    application::RemoveConnectionEdgeAction action) {
    return dispatch_with_category(std::move(action), OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::connect_condition_prefab_sockets(
    application::ConnectConditionPrefabSocketsAction action) {
    return dispatch_with_category(std::move(action), OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_collection(
    condition::CollectionRecord collection,
    core::Revision expected_project_revision,
    core::Revision expected_authoring_revision) {
    return dispatch_with_category(application::AddConditionCollectionAction{
        expected_project_revision,
        expected_authoring_revision,
        std::move(collection)}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_region_kit(
    condition::RegionKitManifest region_kit,
    core::Revision expected_project_revision,
    core::Revision expected_authoring_revision) {
    return dispatch_with_category(application::AddConditionRegionKitAction{
        expected_project_revision,
        expected_authoring_revision,
        std::move(region_kit)}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::replace_condition_authored_record(
    application::ConditionAuthoredRecord record,
    core::Revision expected_project_revision,
    core::Revision expected_authoring_revision) {
    return dispatch_with_category(
        application::ReplaceConditionAuthoredRecordAction{
            expected_project_revision, expected_authoring_revision,
            std::move(record)},
        OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::delete_condition_authored_record(
    application::ConditionAuthoredRecordKind kind,
    condition::Id id,
    core::Revision expected_project_revision,
    core::Revision expected_authoring_revision) {
    return dispatch_with_category(
        application::DeleteConditionAuthoredRecordAction{
            expected_project_revision, expected_authoring_revision, kind, id},
        OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::set_condition_source_reviewed(
    condition::Id source_id,
    bool reviewed) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION source review"));
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    const auto source = std::find_if(authoring.value().sources.begin(),
        authoring.value().sources.end(), [source_id](const auto& value) {
            return value.id == source_id;
        });
    if (source == authoring.value().sources.end()) {
        return core::Result<application::DispatchReceipt>::failure(
            core::Diagnostic(core::ErrorCode::not_found,
                "CONDITION source evidence does not exist"));
    }
    if (source->kind != condition::SourceKind::imported_asset) {
        return core::Result<application::DispatchReceipt>::failure(invalid(
            "only imported asset evidence can be reviewed through the clip workflow"));
    }
    if (reviewed && !source->current) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "stale CONDITION source evidence must be reimported before review"));
    }
    if (source->reviewed == reviewed) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION source review state already matches the requested state"));
    }
    source->reviewed = reviewed;
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<void> UiController::export_condition_authoring(
    const std::filesystem::path& path) const {
    const auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<void>::failure(authoring.error());
    return write_atomic_file(
        path, authoring.value().serialize(), "CONDITION authoring document");
}

core::Result<application::DispatchReceipt> UiController::invalidate_condition_source(
    condition::Id source_id,
    std::string new_revision,
    assets::Sha256Digest new_digest) {
    return dispatch_with_category(
        application::InvalidateConditionSourceAction{
            source_id, std::move(new_revision), new_digest},
        OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_audio_source(
    condition::AuthoredAudioSource source) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION audio source authoring"));
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    if (auto appended = append_condition_record(
            authoring.value().audio_sources, std::move(source), "audio source"); !appended) {
        return core::Result<application::DispatchReceipt>::failure(appended.error());
    }
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_acoustic_zone(
    condition::AuthoredAcousticZone zone) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION acoustic-zone authoring"));
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    if (auto appended = append_condition_record(
            authoring.value().acoustic_zones, std::move(zone), "acoustic zone"); !appended) {
        return core::Result<application::DispatchReceipt>::failure(appended.error());
    }
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::update_condition_audio_source_distances(
    condition::Id source_id,
    core::Revision expected_authoring_revision,
    double minimum_distance,
    double maximum_distance) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION audio distance edit"));
    if (authoring.value().project_revision != expected_authoring_revision) {
        return core::Result<application::DispatchReceipt>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "CONDITION audio distance edit was based on a stale authoring revision"));
    }
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    const auto found = std::find_if(authoring.value().audio_sources.begin(),
        authoring.value().audio_sources.end(), [source_id](const auto& source) {
            return source.id == source_id;
        });
    if (found == authoring.value().audio_sources.end()) {
        return core::Result<application::DispatchReceipt>::failure(core::Diagnostic(
            core::ErrorCode::not_found, "CONDITION audio source does not exist"));
    }
    found->minimum_distance = minimum_distance;
    found->maximum_distance = maximum_distance;
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::set_condition_audio_source_enabled(
    condition::Id source_id,
    core::Revision expected_authoring_revision,
    bool enabled) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION audio source state"));
    if (authoring.value().project_revision != expected_authoring_revision) {
        return core::Result<application::DispatchReceipt>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "CONDITION audio state edit was based on a stale authoring revision"));
    }
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    const auto found = std::find_if(authoring.value().audio_sources.begin(),
        authoring.value().audio_sources.end(), [source_id](const auto& source) {
            return source.id == source_id;
        });
    if (found == authoring.value().audio_sources.end()) {
        return core::Result<application::DispatchReceipt>::failure(core::Diagnostic(
            core::ErrorCode::not_found, "CONDITION audio source does not exist"));
    }
    found->enabled = enabled;
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::update_condition_acoustic_zone_volume(
    condition::Id zone_id,
    core::Revision expected_authoring_revision,
    core::Vec3d half_extents,
    double radius) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION acoustic-zone volume edit"));
    if (authoring.value().project_revision != expected_authoring_revision) {
        return core::Result<application::DispatchReceipt>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "CONDITION acoustic-zone edit was based on a stale authoring revision"));
    }
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    const auto found = std::find_if(authoring.value().acoustic_zones.begin(),
        authoring.value().acoustic_zones.end(), [zone_id](const auto& zone) {
            return zone.id == zone_id;
        });
    if (found == authoring.value().acoustic_zones.end()) {
        return core::Result<application::DispatchReceipt>::failure(core::Diagnostic(
            core::ErrorCode::not_found, "CONDITION acoustic zone does not exist"));
    }
    found->half_extents = half_extents;
    found->radius = radius;
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_effect_source(
    condition::EffectSource source) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION effect source authoring"));
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    if (auto appended = append_condition_record(
            authoring.value().effect_sources, std::move(source), "effect source"); !appended) {
        return core::Result<application::DispatchReceipt>::failure(appended.error());
    }
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_particle_emitter(
    condition::ParticleEmitterSource emitter) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION particle emitter authoring"));
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    if (auto appended = append_condition_record(
            authoring.value().particle_emitters, std::move(emitter), "particle emitter"); !appended) {
        return core::Result<application::DispatchReceipt>::failure(appended.error());
    }
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_field_influence(
    condition::FieldInfluenceBinding influence) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION field influence authoring"));
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    if (auto appended = append_condition_record(
            authoring.value().field_influences, std::move(influence), "field influence"); !appended) {
        return core::Result<application::DispatchReceipt>::failure(appended.error());
    }
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_vegetation_scatter(
    condition::VegetationScatterRecipe recipe) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION vegetation scatter authoring"));
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    if (auto appended = append_condition_record(
            authoring.value().vegetation_scatters, std::move(recipe),
            "vegetation scatter recipe"); !appended) {
        return core::Result<application::DispatchReceipt>::failure(appended.error());
    }
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt> UiController::add_condition_state_branch(
    condition::AuthoredStateBranch branch) {
    auto authoring = session_.condition_authoring();
    if (!authoring) return core::Result<application::DispatchReceipt>::failure(
        authoring.error().with_context("CONDITION state branch authoring"));
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    const condition::Id branch_id = branch.id;
    if (auto appended = append_condition_record(
            authoring.value().state_branches, std::move(branch), "state branch"); !appended) {
        return core::Result<application::DispatchReceipt>::failure(appended.error());
    }
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    const auto materialized = condition::compare_state_branches(
        authoring.value(), 0U, branch_id);
    if (!materialized) {
        return core::Result<application::DispatchReceipt>::failure(
            materialized.error().with_context(
                "CONDITION state branch does not match its source or parent before-values"));
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<application::DispatchReceipt>
UiController::resolve_condition_state_branch_merge(
    const condition::StateComparisonResult& comparison,
    const std::vector<condition::StateMergeChoice>& choices,
    std::string name,
    std::string applicability) {
    auto authoring = session_.condition_authoring();
    if (!authoring) {
        return core::Result<application::DispatchReceipt>::failure(
            authoring.error().with_context("CONDITION state branch merge"));
    }
    if (authoring.value().project_revision.exhausted()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION authoring revision space is exhausted"));
    }
    condition::Id maximum_branch_id = 0U;
    for (const auto& branch : authoring.value().state_branches) {
        maximum_branch_id = std::max(maximum_branch_id, branch.id);
    }
    if (maximum_branch_id == std::numeric_limits<condition::Id>::max()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION state branch identity space is exhausted"));
    }
    const condition::Id merged_branch_id = maximum_branch_id + 1U;
    auto merged = condition::resolve_state_branch_merge(authoring.value(), comparison,
        choices, merged_branch_id, std::move(name), std::move(applicability));
    if (!merged) {
        return core::Result<application::DispatchReceipt>::failure(
            merged.error().with_context("CONDITION state branch merge"));
    }
    if (auto appended = append_condition_record(
            authoring.value().state_branches, std::move(merged).value(),
            "state branch merge"); !appended) {
        return core::Result<application::DispatchReceipt>::failure(appended.error());
    }
    authoring.value().project_revision = authoring.value().project_revision.next();
    if (auto valid_document = authoring.value().validate(); !valid_document) {
        return core::Result<application::DispatchReceipt>::failure(valid_document.error());
    }
    const auto materialized = condition::compare_state_branches(authoring.value(),
        comparison.common_ancestor_branch_id, merged_branch_id);
    if (!materialized) {
        return core::Result<application::DispatchReceipt>::failure(
            materialized.error().with_context(
                "resolved state branch does not match its source or parent before-values"));
    }
    return dispatch_with_category(application::ImportConditionAuthoringAction{
        authoring.value().serialize()}, OperationCategory::provider);
}

core::Result<condition::EffectPreviewResult> UiController::preview_condition_effect(
    condition::Id effect_source_id,
    std::string_view operating_state,
    double elapsed_seconds) const {
    return session_.condition_effect_preview(
        effect_source_id, operating_state, elapsed_seconds);
}

core::Result<condition::VegetationPreviewResult> UiController::preview_condition_vegetation(
    condition::Id recipe_id) const {
    return session_.condition_vegetation_preview(recipe_id);
}

core::Result<application::DispatchReceipt>
UiController::commit_condition_vegetation_preview(
    const condition::VegetationPreviewResult& preview,
    scene::ObjectId botanical_source_object) {
    if (!botanical_source_object || preview.application_revision.value() == 0U ||
        preview.recipe_id == 0U || preview.preview_digest.is_zero()) {
        return core::Result<application::DispatchReceipt>::failure(invalid(
            "CONDITION vegetation commit requires a valid exact preview and source object"));
    }
    const auto current = session_.snapshot();
    if (current.project_revision != preview.application_revision) {
        return core::Result<application::DispatchReceipt>::failure(stale(
            "CONDITION vegetation preview belongs to an older project revision"));
    }
    if (!preview.plant_source.has_value()) {
        return core::Result<application::DispatchReceipt>::failure(invalid_state(
            "CONDITION vegetation commit requires an explicitly bound plant source"));
    }
    return dispatch(application::CreatePlantScatterBatchAction{
        preview.application_revision,
        preview.recipe_id,
        preview.preview_digest,
        botanical_source_object});
}

core::Result<ConditionKinematicPosePreview>
UiController::preview_condition_kinematic_hinge(
    const application::ApplicationSnapshot& snapshot,
    std::uint64_t assembly_id,
    std::uint64_t joint_id,
    double normalized_travel) const {
    if (snapshot.project_revision != session_.snapshot().project_revision) {
        return core::Result<ConditionKinematicPosePreview>::failure(stale(
            "hinge pose preview snapshot no longer matches the current project"));
    }
    const auto projected = std::find_if(
        snapshot.condition.kinematic_assemblies.begin(),
        snapshot.condition.kinematic_assemblies.end(),
        [assembly_id](const auto& item) { return item.id == assembly_id; });
    if (projected == snapshot.condition.kinematic_assemblies.end()) {
        return core::Result<ConditionKinematicPosePreview>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "hinge pose preview assembly is not present in this snapshot"));
    }
    if (!projected->part_bindings_current) {
        return core::Result<ConditionKinematicPosePreview>::failure(stale(
            "hinge pose preview is blocked by a missing or stale mesh binding"));
    }
    const auto authoring = session_.condition_authoring();
    if (!authoring) {
        return core::Result<ConditionKinematicPosePreview>::failure(
            authoring.error().with_context("CONDITION hinge pose preview"));
    }
    const auto source = std::find_if(
        authoring.value().kinematic_assemblies.begin(),
        authoring.value().kinematic_assemblies.end(),
        [assembly_id](const auto& item) { return item.id == assembly_id; });
    if (source == authoring.value().kinematic_assemblies.end() ||
        source->source_revision != projected->source_revision ||
        source->asset_id != projected->asset_id) {
        return core::Result<ConditionKinematicPosePreview>::failure(stale(
            "hinge pose preview source changed after the application snapshot"));
    }
    if (auto valid = source->validate(); !valid) {
        return core::Result<ConditionKinematicPosePreview>::failure(
            valid.error().with_context("CONDITION hinge pose preview source"));
    }
    const auto graph = kinematic::KinematicGraph::deserialize(source->graph_bytes);
    if (!graph) {
        return core::Result<ConditionKinematicPosePreview>::failure(
            graph.error().with_context("CONDITION hinge pose preview graph"));
    }
    const auto limits = kinematic::JointLimitSet::deserialize(source->joint_limit_bytes);
    if (!limits) {
        return core::Result<ConditionKinematicPosePreview>::failure(
            limits.error().with_context("CONDITION hinge pose preview limits"));
    }
    const auto local_pose = kinematic::preview_hinge_pose(
        graph.value(), limits.value(), kinematic::JointId{joint_id}, normalized_travel);
    if (!local_pose) {
        return core::Result<ConditionKinematicPosePreview>::failure(local_pose.error());
    }

    const auto owner = std::find_if(
        authoring.value().assets.begin(), authoring.value().assets.end(),
        [source](const auto& item) { return item.id == source->asset_id; });
    if (owner == authoring.value().assets.end() || owner->authored_object_id == 0U) {
        return core::Result<ConditionKinematicPosePreview>::failure(stale(
            "hinge pose preview source has no current authored root object"));
    }
    const auto root_object = std::find_if(
        snapshot.objects.begin(), snapshot.objects.end(), [&owner](const auto& item) {
            return item.object.id.value == owner->authored_object_id;
        });
    if (root_object == snapshot.objects.end() ||
        !root_object->world_transform.finite()) {
        return core::Result<ConditionKinematicPosePreview>::failure(stale(
            "hinge pose preview root transform is unavailable or invalid"));
    }
    const auto& root = root_object->world_transform;
    const double scale_tolerance = 1.0e-8 *
        std::max({1.0, std::abs(root.scale.x), std::abs(root.scale.y),
            std::abs(root.scale.z)});
    if (root.scale.x <= 0.0 || root.scale.y <= 0.0 || root.scale.z <= 0.0 ||
        std::abs(root.scale.x - root.scale.y) > scale_tolerance ||
        std::abs(root.scale.x - root.scale.z) > scale_tolerance) {
        return core::Result<ConditionKinematicPosePreview>::failure(unsupported(
            "hinge pose preview requires a positive uniform root scale"));
    }
    const core::Vec3d pivot = root.translation + root.rotation.rotate(
        core::componentwise_multiply(root.scale, local_pose.value().pivot_in_root));
    const core::Vec3d axis = root.rotation.rotate(local_pose.value().axis_in_root).normalized();
    if (!pivot.finite() || !axis.finite()) {
        return core::Result<ConditionKinematicPosePreview>::failure(validation(
            "hinge pose preview produced a non-finite world pivot or axis"));
    }
    const double half_angle = local_pose.value().angle_radians * 0.5;
    const double sine = std::sin(half_angle);
    const core::Quaternion rotation_delta{
        axis.x * sine, axis.y * sine, axis.z * sine, std::cos(half_angle)};

    ConditionKinematicPosePreview preview;
    preview.assembly_id = assembly_id;
    preview.joint_id = joint_id;
    preview.project_revision = snapshot.project_revision;
    preview.source_revision = source->source_revision;
    preview.angle_radians = local_pose.value().angle_radians;
    for (const auto& binding : source->part_bindings) {
        const auto part = std::find_if(
            snapshot.objects.begin(), snapshot.objects.end(), [&binding](const auto& item) {
                return item.object.id.value == binding.scene_object_id;
            });
        if (part == snapshot.objects.end() ||
            !part->object.mesh_asset.has_value() ||
            *part->object.mesh_asset != binding.mesh_asset_id ||
            !part->mesh_revision.has_value() ||
            *part->mesh_revision != binding.mesh_revision ||
            !part->world_transform.finite()) {
            return core::Result<ConditionKinematicPosePreview>::failure(stale(
                "hinge pose preview is blocked by a stale articulated mesh binding"));
        }
        if (binding.joint_id != joint_id) continue;
        core::Transform transformed = part->world_transform;
        transformed.translation = pivot + rotation_delta.rotate(
            part->world_transform.translation - pivot);
        transformed.rotation = (rotation_delta * part->world_transform.rotation).normalized();
        if (!transformed.finite()) {
            return core::Result<ConditionKinematicPosePreview>::failure(validation(
                "hinge pose preview produced an invalid part transform"));
        }
        preview.part_poses.push_back(ConditionKinematicPartPose{
            binding.scene_object_id, transformed});
    }
    if (preview.part_poses.empty()) {
        return core::Result<ConditionKinematicPosePreview>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "hinge pose preview joint has no bound scene mesh parts"));
    }
    return core::Result<ConditionKinematicPosePreview>::success(std::move(preview));
}

core::Result<condition::StateComparisonResult>
UiController::compare_condition_state_branches(
    condition::Id left_branch_id,
    condition::Id right_branch_id) const {
    return session_.condition_state_comparison(left_branch_id, right_branch_id);
}

core::Result<condition::Package> UiController::build_condition_package() const {
    const auto authoring = session_.condition_authoring();
    if (!authoring) {
        return core::Result<condition::Package>::failure(authoring.error().with_context(
            "CONDITION source publication"));
    }
    const auto snapshot = session_.snapshot();
    if (std::any_of(snapshot.condition.kinematic_assemblies.begin(),
            snapshot.condition.kinematic_assemblies.end(), [](const auto& assembly) {
                return assembly.part_binding_count == 0U ||
                    !assembly.part_bindings_current;
            })) {
        return core::Result<condition::Package>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "CONDITION publication is blocked by missing or stale articulated mesh bindings"));
    }
    if (std::any_of(snapshot.condition.prefab_instances.begin(),
            snapshot.condition.prefab_instances.end(), [](const auto& instance) {
                return !instance.current;
            })) {
        return core::Result<condition::Package>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "CONDITION publication is blocked by stale prefab instance source or scene bindings"));
    }
    return condition::Package::publish(
        authoring.value(), snapshot.project_revision, authoring.value().project_namespace);
}

core::Result<condition::AdmissionResult> UiController::admit_condition_package() const {
    const auto package = build_condition_package();
    if (!package) return core::Result<condition::AdmissionResult>::failure(package.error());
    return condition::admit_for_consumer(package.value());
}

core::Result<void> UiController::publish_condition_package(
    const std::filesystem::path& path) const {
    if (path.empty() || path.filename().empty()) {
        return core::Result<void>::failure(invalid(
            "CONDITION publication path must name a file"));
    }
    const auto package = build_condition_package();
    if (!package) return core::Result<void>::failure(package.error());
    const auto admission = condition::admit_for_consumer(package.value());
    if (!admission) return core::Result<void>::failure(admission.error().with_context(
        "CONDITION publication admission"));
    if (admission.value().status != condition::PackageAdmissionStatus::admit) {
        return core::Result<void>::failure(validation(
            "CONDITION source publication was refused at the public consumer boundary"));
    }
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code error;
        const bool exists = std::filesystem::exists(parent, error);
        if (error || !exists || !std::filesystem::is_directory(parent, error) || error) {
            return core::Result<void>::failure(io_error(
                "CONDITION publication parent is unavailable"));
        }
    }
    const auto temporary = preference_temporary_path(path);
    const std::string bytes = package.value().serialize();
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream) return core::Result<void>::failure(io_error(
        "unable to create CONDITION source package"));
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.flush();
    stream.close();
    if (!stream) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return core::Result<void>::failure(io_error(
            "unable to write CONDITION source package"));
    }
    const auto replaced = atomic_replace(temporary, path);
    if (!replaced) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return replaced;
    }
    return core::Result<void>::success();
}

core::Result<void> UiController::configure_market_library(
    const std::filesystem::path& root) {
    if (root.empty()) {
        return core::Result<void>::failure(invalid("market library root must not be empty"));
    }
    market_library_ = std::make_unique<market::MarketLibrary>(root);
    market_view_ = MarketView{};
    market_view_.library_root = root;
    return refresh_market_library();
}

core::Result<void> UiController::refresh_market_library() {
    if (!market_library_) {
        market_view_ = MarketView{};
        const auto diagnostic = invalid_state("market library is not configured");
        record_market_failure(diagnostic);
        return core::Result<void>::failure(diagnostic);
    }

    const auto listed = market_library_->list();
    if (!listed) {
        const auto diagnostic = listed.error().with_context("local market library refresh");
        record_market_failure(diagnostic);
        return core::Result<void>::failure(diagnostic);
    }

    MarketView next;
    next.library_root = market_library_->root();
    next.status = listed.value().empty() ? MarketStatus::empty : MarketStatus::ready;
    next.status_text = listed.value().empty()
        ? "No validated data-only packages are installed."
        : std::to_string(listed.value().size()) + " validated data-only package(s) installed.";
    next.packages.reserve(listed.value().size());
    for (const auto& receipt : listed.value()) {
        const auto report = market_library_->inspect(
            receipt.package_id, receipt.listing_version_id);
        if (!report) {
            const auto diagnostic = report.error().with_context(
                "local market package refresh: " + receipt.package_id + "@" +
                receipt.listing_version_id);
            record_market_failure(diagnostic);
            return core::Result<void>::failure(diagnostic);
        }
        const auto& manifest = report.value().manifest;
        next.packages.push_back(MarketPackageView{
            manifest.package_id,
            manifest.listing_id,
            manifest.listing_version_id,
            manifest.publisher_id,
            manifest.license_id,
            manifest.source_revision,
            "sha256:" + manifest.content_digest.hex(),
            "sha256:" + report.value().computed_package_digest.hex(),
            report.value().payload_bytes,
            report.value().payload_files,
            receipt.publication_receipt_digest.has_value(),
            manifest.entrypoints,
            manifest.targets,
            manifest.inventory,
        });
    }
    market_view_ = std::move(next);
    return core::Result<void>::success();
}

core::Result<market::MarketValidationReport> UiController::review_market_authoring_candidate(
    const std::filesystem::path& package_root) const {
    if (package_root.empty()) {
        return core::Result<market::MarketValidationReport>::failure(
            invalid("market candidate directory must not be empty"));
    }
    return market::MarketPackageValidator::validate_directory(package_root);
}

core::Result<market::MarketValidationReport> UiController::author_market_candidate(
    const std::filesystem::path& package_root, market::MarketPackageManifest draft) const {
    using Result = core::Result<market::MarketValidationReport>;
    if (package_root.empty()) return Result::failure(invalid("market candidate directory must not be empty"));
    const auto destination = package_root / "manifest.json";
    std::error_code error;
    if (market_library_) {
        const auto local_root = std::filesystem::weakly_canonical(market_library_->root(), error);
        if (error) return Result::failure(io_error("could not resolve market library boundary"));
        const auto authored_root = std::filesystem::weakly_canonical(package_root, error);
        if (error) return Result::failure(io_error("could not resolve authored package directory"));
        if (is_within_directory(local_root, authored_root)) {
            return Result::failure(validation("authoring cannot mutate the immutable installed library"));
        }
    }
    const auto destination_status = std::filesystem::symlink_status(destination, error);
    if (destination_status.type() != std::filesystem::file_type::not_found ||
        (error && error != std::errc::no_such_file_or_directory)) {
        return Result::failure(validation("authoring requires a dedicated directory without manifest.json"));
    }
    const market::MarketValidationLimits limits;
    const auto content = market::MarketPackageValidator::directory_payload_digest(package_root, limits);
    if (!content) return Result::failure(content.error());
    if (!draft.content_digest.is_zero() && draft.content_digest != content.value()) {
        return Result::failure(stale("authored payload differs from the caller's declared content digest"));
    }
    draft.content_digest = content.value();
    if (auto valid = draft.validate(); !valid) return Result::failure(valid.error());
    // This bounded authoring route accepts target files, not target directories.
    // Existing authored manifests may still use the full validator's directory targets.
    for (auto& target : draft.targets) {
        const auto path = package_root / target.artifact;
        error.clear();
        const auto status = std::filesystem::symlink_status(path, error);
        if (error || !std::filesystem::is_regular_file(status) ||
            std::filesystem::is_symlink(status)) {
            return Result::failure(validation("authored target must be an existing regular data file"));
        }
        const auto observed = assets::hash_bounded_file(path, limits.max_single_file_bytes);
        if (!observed) return Result::failure(observed.error());
        if (target.digest.has_value() && *target.digest != observed.value().digest) {
            return Result::failure(stale("authored target differs from its declared digest"));
        }
        target.digest = observed.value().digest;
    }
    const auto descriptor = draft.serialize();
    if (descriptor.size() > limits.max_manifest_bytes) {
        return Result::failure(validation("authored market manifest exceeds its bound"));
    }
    // A unique private temporary directory and no-replace hard link avoid
    // replacing a manifest that appeared during authoring. Filesystems without
    // this primitive explicitly refuse; they do not fall back to overwrite.
    const auto staging = preference_temporary_path(destination);
    error.clear();
    if (!std::filesystem::create_directory(staging, error) || error) {
        return Result::failure(io_error("could not reserve a private manifest staging directory"));
    }
    const auto temporary = staging / "manifest.json";
    const auto clean_staging = [&] {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        std::filesystem::remove(staging, ignored);
    };
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) {
            clean_staging();
            return Result::failure(io_error("could not create staged market manifest"));
        }
        stream.write(descriptor.data(), static_cast<std::streamsize>(descriptor.size()));
        stream.close();
        if (!stream) {
            clean_staging();
            return Result::failure(io_error("could not write staged market manifest"));
        }
    }
    std::filesystem::create_hard_link(temporary, destination, error);
    clean_staging();
    if (error) return Result::failure(io_error("could not publish a new manifest without overwrite"));
    const auto reviewed = market::MarketPackageValidator::validate_directory(package_root, limits);
    if (!reviewed) {
        // Remove only our newly created descriptor if it still contains exactly
        // the bytes we wrote. Never remove a changed or substituted path.
        std::error_code status_error;
        const auto status = std::filesystem::symlink_status(destination, status_error);
        if (!status_error && std::filesystem::is_regular_file(status) &&
            !std::filesystem::is_symlink(status)) {
            const auto current = read_bounded_file(destination, limits.max_manifest_bytes, "authored manifest");
            if (current && current.value() == descriptor) {
                std::error_code ignored;
                std::filesystem::remove(destination, ignored);
            }
        }
        return Result::failure(reviewed.error().with_context("authored market manifest validation"));
    }
    return reviewed;
}

core::Result<market::ResolvedMarketTarget> UiController::resolve_market_target(
    const market::LockedPackage& locked, std::string_view engine,
    std::string_view profile) const {
    if (!market_library_) {
        return core::Result<market::ResolvedMarketTarget>::failure(
            invalid_state("market library is not configured"));
    }
    return market_library_->resolve_target(locked, engine, profile);
}

core::Result<market::ProjectMarketLockfile> UiController::build_market_target_lock(
    const MarketPackageView& package, const market::TargetArtifact& target,
    std::string_view project_id, std::string_view license_snapshot_id) const {
    using Result = core::Result<market::ProjectMarketLockfile>;
    if (!market_library_) return Result::failure(invalid_state("market library is not configured"));
    if (!target.digest.has_value() || project_id.empty() || license_snapshot_id.empty()) {
        return Result::failure(validation(
            "target lock requires explicit digest, project and existing license-snapshot identifiers"));
    }
    const auto review = market_library_->inspect(package.package_id, package.listing_version_id);
    if (!review) return Result::failure(review.error());
    const auto& manifest = review.value().manifest;
    if (package.package_digest != "sha256:" + review.value().computed_package_digest.hex() ||
        std::find(manifest.targets.begin(), manifest.targets.end(), target) == manifest.targets.end()) {
        return Result::failure(stale("selected market package or target differs from its reviewed identity"));
    }
    market::LockedPackage pin{manifest.package_id, manifest.listing_version_id,
        manifest.listing_id, manifest.listing_version_id, review.value().computed_package_digest,
        std::string(license_snapshot_id), {{target.engine, target.profile, *target.digest}}};
    market::ProjectMarketLockfile lock;
    lock.project_id = std::string(project_id);
    lock.packages.push_back(pin);
    if (auto valid = lock.validate(); !valid) return Result::failure(valid.error());
    const auto resolved = market_library_->resolve_target(pin, target.engine, target.profile);
    if (!resolved) return Result::failure(resolved.error());
    return Result::success(std::move(lock));
}

core::Result<void> UiController::export_market_target_lock(
    const std::filesystem::path& path, const MarketPackageView& package,
    const market::TargetArtifact& target, std::string_view project_id,
    std::string_view license_snapshot_id) const {
    const auto lock = build_market_target_lock(package, target, project_id, license_snapshot_id);
    if (!lock) return core::Result<void>::failure(lock.error());
    // Handoff files belong to the user's project, never to installed package storage.
    if (path.empty() || path.filename().empty()) {
        return core::Result<void>::failure(invalid("market target lock path must name a file"));
    }
    std::error_code error;
    const auto local_root = std::filesystem::weakly_canonical(market_library_->root(), error);
    if (error) return core::Result<void>::failure(io_error("could not resolve market library boundary"));
    const auto destination = std::filesystem::weakly_canonical(path, error);
    if (error) return core::Result<void>::failure(io_error("could not resolve market target lock destination"));
    if (is_within_directory(local_root, destination)) {
        return core::Result<void>::failure(validation("target lock cannot overwrite installed library data"));
    }
    return write_atomic_file(path, lock.value().serialize(), "market target lock");
}

core::Result<assets::DecodedRgba8Texture> UiController::load_market_preview(
    const MarketPackageView& package, const market::TargetArtifact& target) const {
    using Result = core::Result<assets::DecodedRgba8Texture>;
    if (!market_library_) return Result::failure(invalid_state("market library is not configured"));
    if (target.profile != "preview" || !target.digest.has_value()) {
        return Result::failure(validation("asset preview requires an explicit digest-pinned preview target"));
    }
    const auto report = market_library_->inspect(package.package_id, package.listing_version_id);
    if (!report) return Result::failure(report.error());
    const auto& observed = report.value();
    if ("sha256:" + observed.computed_package_digest.hex() != package.package_digest ||
        std::find(observed.manifest.targets.begin(), observed.manifest.targets.end(), target) ==
            observed.manifest.targets.end()) {
        return Result::failure(stale("market package or preview target changed since review"));
    }
    // Use only the already validated store path and target declared in the
    // immutable manifest. Never guess a filename or decode unbound content.
    const auto path = market_library_->root() / "packages" / observed.manifest.package_id /
        observed.manifest.listing_version_id / target.artifact;
    constexpr std::size_t kMaxPreviewBytes = 8U * 1024U * 1024U;
    const auto encoded = read_bounded_file(path, kMaxPreviewBytes, "market preview");
    if (!encoded) return Result::failure(encoded.error());
    const auto bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(encoded.value().data()), encoded.value().size());
    if (assets::sha256(bytes) != *target.digest) {
        return Result::failure(stale("market preview bytes do not match the declared target digest"));
    }
    const auto revalidated = market_library_->inspect(package.package_id, package.listing_version_id);
    if (!revalidated) return Result::failure(revalidated.error());
    if (revalidated.value().computed_package_digest != observed.computed_package_digest) {
        return Result::failure(stale("market package changed while preview was read"));
    }
    const assets::TextureSourceLimits limits{kMaxPreviewBytes, 2048U, 4'194'304ULL, 1U};
    return assets::decode_texture_rgba8(bytes, limits);
}

core::Result<market::MarketInstallReceipt> UiController::install_market_directory(
    const std::filesystem::path& package_root,
    std::optional<assets::Sha256Digest> expected_digest) {
    if (!market_library_) {
        const auto diagnostic = invalid_state("market library is not configured");
        record_market_failure(diagnostic);
        return core::Result<market::MarketInstallReceipt>::failure(diagnostic);
    }
    if (package_root.empty()) {
        const auto diagnostic = invalid("market package directory must not be empty");
        record_market_failure(diagnostic);
        return core::Result<market::MarketInstallReceipt>::failure(diagnostic);
    }
    const auto installed = market_library_->install_directory(package_root, expected_digest);
    if (!installed) {
        const auto diagnostic = installed.error().with_context("local market package install");
        record_market_failure(diagnostic);
        return core::Result<market::MarketInstallReceipt>::failure(diagnostic);
    }
    if (auto refreshed = refresh_market_library(); !refreshed) {
        return core::Result<market::MarketInstallReceipt>::failure(
            refreshed.error().with_context("market package installed but refresh failed"));
    }
    return installed;
}

core::Result<market::MarketInstallReceipt> UiController::install_market_archive(
    const std::filesystem::path& archive_path) {
    if (!market_library_) {
        const auto diagnostic = invalid_state("market library is not configured");
        record_market_failure(diagnostic);
        return core::Result<market::MarketInstallReceipt>::failure(diagnostic);
    }
    if (archive_path.empty()) {
        const auto diagnostic = invalid("market archive path must not be empty");
        record_market_failure(diagnostic);
        return core::Result<market::MarketInstallReceipt>::failure(diagnostic);
    }
    const auto installed = market_library_->install_archive(archive_path);
    if (!installed) {
        const auto diagnostic = installed.error().with_context("local market archive install");
        record_market_failure(diagnostic);
        return core::Result<market::MarketInstallReceipt>::failure(diagnostic);
    }
    if (auto refreshed = refresh_market_library(); !refreshed) {
        return core::Result<market::MarketInstallReceipt>::failure(
            refreshed.error().with_context("market archive installed but refresh failed"));
    }
    return installed;
}

core::Result<application::DispatchReceipt> UiController::dispatch_with_category(
    const application::ApplicationAction& action,
    OperationCategory category) {
    const auto result = application::HumanApplicationAccess::dispatch(session_, action);
    if (!result) return result;
    if (is_operation_action(action)) record_operation(result.value(), category);
    return result;
}

core::Result<void> UiController::set_operator_mode(OperatorMode mode) {
    if (!valid(mode)) return core::Result<void>::failure(invalid("operator mode is invalid"));
    preferences_.operator_mode = mode;
    return core::Result<void>::success();
}

core::Result<void> UiController::set_workspace(Workspace workspace) {
    const auto definition = workspace_definition(workspace);
    if (!definition) return core::Result<void>::failure(definition.error());
    if (!definition.value().available) {
        return core::Result<void>::failure(invalid_state(
            definition.value().unavailable_reason));
    }
    UiPreferences next = preferences_;
    next.workspace = workspace;
    next.visible_panels = definition.value().default_panels;
    next.bottom_panel = definition.value().default_bottom_panel;
    return apply_preferences(next);
}

core::Result<void> UiController::set_density(Density density) {
    if (!valid(density)) return core::Result<void>::failure(invalid("density is invalid"));
    preferences_.density = density;
    return core::Result<void>::success();
}

core::Result<void> UiController::set_theme(Theme theme) {
    if (!valid(theme)) return core::Result<void>::failure(invalid("theme is invalid"));
    preferences_.theme = theme;
    return core::Result<void>::success();
}

core::Result<void> UiController::set_bottom_panel(BottomPanel panel) {
    if (!valid(panel)) return core::Result<void>::failure(invalid("bottom panel is invalid"));
    preferences_.bottom_panel = panel;
    return core::Result<void>::success();
}

core::Result<void> UiController::set_ai_auto_approve(bool enabled) {
    preferences_.ai_auto_approve = enabled;
    return core::Result<void>::success();
}

core::Result<void> UiController::set_panel_visible(Panel panel, bool visible) {
    if (!valid(panel)) return core::Result<void>::failure(invalid("panel is invalid"));
    if (panel == Panel::viewport && !visible) {
        return core::Result<void>::failure(
            invalid_state("the viewport is required by the Cartographer shell"));
    }
    UiPreferences next = preferences_;
    const auto found = std::find(next.visible_panels.begin(), next.visible_panels.end(), panel);
    if (visible && found == next.visible_panels.end()) next.visible_panels.push_back(panel);
    if (!visible && found != next.visible_panels.end()) next.visible_panels.erase(found);
    return apply_preferences(next);
}

core::Result<void> UiController::reset_preferences() {
    return apply_preferences(UiPreferences{});
}

core::Result<void> UiController::handle_shortcut(Shortcut shortcut) {
    switch (shortcut) {
    case Shortcut::save: {
        const auto result = dispatch_with_category(
            application::SaveProjectAction{}, OperationCategory::project);
        return result ? core::Result<void>::success() : core::Result<void>::failure(result.error());
    }
    case Shortcut::undo: {
        const auto result = dispatch_with_category(
            application::UndoAction{}, OperationCategory::undo);
        return result ? core::Result<void>::success() : core::Result<void>::failure(result.error());
    }
    case Shortcut::redo: {
        const auto result = dispatch_with_category(
            application::RedoAction{}, OperationCategory::redo);
        return result ? core::Result<void>::success() : core::Result<void>::failure(result.error());
    }
    case Shortcut::repeat_last_tool: {
        const auto result = dispatch_with_category(
            application::RepeatLastToolAction{}, OperationCategory::committed_command);
        return result ? core::Result<void>::success() : core::Result<void>::failure(result.error());
    }
    case Shortcut::object_mode: {
        const auto result = dispatch(application::SetSelectionModeAction{editor::SelectionMode::object});
        return result ? core::Result<void>::success() : core::Result<void>::failure(result.error());
    }
    case Shortcut::vertex_mode: {
        const auto result = dispatch(application::SetSelectionModeAction{editor::SelectionMode::vertex});
        return result ? core::Result<void>::success() : core::Result<void>::failure(result.error());
    }
    case Shortcut::face_mode: {
        const auto result = dispatch(application::SetSelectionModeAction{editor::SelectionMode::face});
        return result ? core::Result<void>::success() : core::Result<void>::failure(result.error());
    }
    case Shortcut::edge_mode: {
        const auto result = dispatch(application::SetSelectionModeAction{editor::SelectionMode::edge});
        return result ? core::Result<void>::success() : core::Result<void>::failure(result.error());
    }
    case Shortcut::toggle_command_palette:
        command_palette_open_ = !command_palette_open_;
        return core::Result<void>::success();
    case Shortcut::close_overlay:
        command_palette_open_ = false;
        return core::Result<void>::success();
    case Shortcut::person_first:
        return set_operator_mode(OperatorMode::person_first);
    case Shortcut::ai_first:
        return set_operator_mode(OperatorMode::ai_first);
    }
    return core::Result<void>::failure(invalid("shortcut is invalid"));
}

bool command_palette_matches(const CommandView& command, std::string_view query) noexcept {
    const auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    const auto contains = [&](std::string_view text) {
        return std::search(text.begin(), text.end(), query.begin(), query.end(),
            [&](unsigned char a, unsigned char b) { return lower(a) == lower(b); }) != text.end();
    };
    return query.empty() || contains(command.label) || contains(command.id);
}

std::vector<std::size_t> command_palette_results(
    const std::vector<CommandView>& commands, std::string_view query) {
    std::vector<std::size_t> result;
    for (std::size_t i = 0; i < commands.size(); ++i) {
        if (command_palette_matches(commands[i], query)) result.push_back(i);
    }
    return result;
}

std::optional<std::size_t> command_palette_next(
    const std::vector<CommandView>& commands, const std::vector<std::size_t>& results,
    std::optional<std::size_t> selected, int direction) noexcept {
    const auto valid = [&](std::size_t row) {
        return row < results.size() && results[row] < commands.size() && commands[results[row]].supported;
    };
    if (results.empty()) return std::nullopt;
    if (direction == 0 && selected && valid(*selected)) return selected;
    std::size_t row = selected && *selected < results.size() ? *selected :
        (direction < 0 ? 0U : results.size() - 1U);
    for (std::size_t count = 0; count < results.size(); ++count) {
        row = direction < 0 ? (row == 0 ? results.size() - 1U : row - 1U) : (row + 1U) % results.size();
        if (valid(row)) return row;
    }
    return std::nullopt;
}

core::Result<void> UiController::set_command_palette_query(std::string query) {
    if (query.size() > 1024U || query.find('\0') != std::string::npos) {
        return core::Result<void>::failure(invalid("command palette query is invalid or too long"));
    }
    command_palette_query_ = std::move(query);
    return core::Result<void>::success();
}

core::Result<application::DispatchReceipt> UiController::run_selection_command(
    std::string_view command_id,
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision,
    geometry::VertexId path_goal,
    std::optional<scene::ObjectId> path_owner) {
    const auto refuse = [this](core::Diagnostic diagnostic) {
        record_ui_problem(diagnostic.with_context("selection command"));
        return core::Result<application::DispatchReceipt>::failure(std::move(diagnostic));
    };
    const auto current = session_.snapshot();
    if (current.project_generation != expected_project_generation ||
        current.project_revision != expected_project_revision) {
        return refuse(stale("selection command belongs to an earlier project snapshot"));
    }

    static constexpr std::pair<std::string_view, editor::SelectionMode> conversions[]{
        {selection_commands::to_vertex, editor::SelectionMode::vertex},
        {selection_commands::to_edge, editor::SelectionMode::edge},
        {selection_commands::to_face, editor::SelectionMode::face},
    };
    for (const auto& [id, mode] : conversions) {
        if (command_id == id) return dispatch(application::ConvertSelectionAction{mode});
    }
    static constexpr std::pair<std::string_view, editor::SelectionExpansion> expansions[]{
        {selection_commands::linked, editor::SelectionExpansion::linked},
        {selection_commands::grow, editor::SelectionExpansion::grow},
        {selection_commands::shrink, editor::SelectionExpansion::shrink},
        {selection_commands::invert, editor::SelectionExpansion::invert},
        {selection_commands::loop, editor::SelectionExpansion::loop},
        {selection_commands::ring, editor::SelectionExpansion::ring},
        {selection_commands::boundary, editor::SelectionExpansion::boundary},
        {selection_commands::all_boundary_edges, editor::SelectionExpansion::all_boundary_edges},
        {selection_commands::triangle_faces, editor::SelectionExpansion::triangle_faces},
        {selection_commands::quad_faces, editor::SelectionExpansion::quad_faces},
        {selection_commands::ngon_faces, editor::SelectionExpansion::ngon_faces},
    };
    for (const auto& [id, expansion] : expansions) {
        if (command_id == id) return dispatch(application::ExpandSelectionAction{expansion});
    }
    if (command_id == selection_commands::shortest_path ||
        command_id == selection_commands::shortest_path_length) {
        if (!path_goal || !path_owner.has_value() || !*path_owner) {
            return refuse(invalid("shortest path requires an explicit owner and goal vertex"));
        }
        return dispatch(application::SelectShortestPathAction{path_goal, path_owner,
            command_id == selection_commands::shortest_path_length});
    }
    return refuse(core::Diagnostic(core::ErrorCode::not_found, "selection command is unknown"));
}

namespace {

const application::ObjectView* find_batch_object(
    const application::ApplicationSnapshot& current, scene::ObjectId id) {
    const auto found = std::lower_bound(current.objects.begin(), current.objects.end(), id,
        [](const auto& candidate, scene::ObjectId key) { return candidate.object.id < key; });
    return found != current.objects.end() && found->object.id == id ? &*found : nullptr;
}

const application::ObjectView* eligible_duplicate_batch_source(
    const application::ApplicationSnapshot& current, scene::ObjectId source, bool reviewed_array = false) {
    if (!source || current.selection.mode != editor::SelectionMode::object ||
        current.selection.objects.size() != 1U || current.selection.objects.front() != source) {
        return nullptr;
    }
    const auto* object = find_batch_object(current, source);
    if (!object || !object->mesh_revision || object->object.locked || !object->object.visible ||
        (object->object.parent && !reviewed_array)) {
        return nullptr;
    }
    auto parent = object->object.parent;
    for (std::size_t depth = 0; parent; ++depth) {
        const auto* ancestor = find_batch_object(current, *parent);
        if (depth >= 1024U || !ancestor || ancestor->object.locked || !ancestor->object.visible) return nullptr;
        parent = ancestor->object.parent;
    }
    return object;
}

struct MeshInstancePattern {
    const application::ObjectView* source{};
    std::vector<editor::MeshInstanceBatchInstance> instances;
};

core::Result<MeshInstancePattern> plan_mesh_instance_pattern(
    const application::ApplicationSnapshot& current, scene::ObjectId source,
    std::uint64_t columns, std::uint32_t rows, core::Vec3d column_step, core::Vec3d row_step,
    std::uint64_t expected_project_generation, core::Revision expected_project_revision, bool reviewed_array,
    const RadialMeshInstancePattern* radial = nullptr) {
    using Result = core::Result<MeshInstancePattern>;
    if (current.project_generation != expected_project_generation ||
        current.project_revision != expected_project_revision) {
        return Result::failure(stale("instance batch belongs to an earlier project snapshot"));
    }
    if (current.selection.mode != editor::SelectionMode::object ||
        current.selection.objects.size() != 1U || current.selection.objects.front() != source) {
        return Result::failure(invalid("instance batch requires exactly one selected source object"));
    }
    constexpr auto max_cells = editor::kMaxMeshInstanceBatchInstances + 1U;
    if (!radial && (columns == 0U || rows == 0U || columns > max_cells / rows ||
                    columns * rows == 1U || !column_step.finite() || !row_step.finite())) {
        return Result::failure(invalid("instance array dimensions or step are outside the supported bounds"));
    }
    const auto* object = eligible_duplicate_batch_source(current, source, reviewed_array);
    if (object == nullptr) {
        return Result::failure(invalid_state(reviewed_array ?
            "instance array requires a visible unlocked mesh object and visible unlocked ancestors" :
            "instance batch requires a visible unlocked root mesh object"));
    }
    MeshInstancePattern plan{object, {}};
    const auto add = [&](core::Vec3d offset, std::optional<core::Quaternion> rotation = std::nullopt) {
        if (!offset.finite() || std::hypot(offset.x, offset.y, offset.z) > editor::kMaxMeshInstanceBatchOffsetMagnitude)
            return false;
        plan.instances.push_back({object->object.name + " Copy " + std::to_string(plan.instances.size() + 1U),
            offset, rotation});
        return true;
    };
    if (radial) {
        constexpr std::array<core::Vec3d, 3U> axes{{{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}}};
        const auto axis_index = static_cast<std::size_t>(radial->axis);
        const auto center = radial->center_offset;
        const auto sweep = std::abs(radial->sweep_degrees);
        const double radius = std::hypot(center.x, center.y);
        if (!reviewed_array || radial->count < 2U || radial->count > max_cells || axis_index >= axes.size() ||
            !center.finite() || radius == 0.0 || radius > editor::kMaxMeshInstanceBatchOffsetMagnitude ||
            !std::isfinite(sweep) || sweep == 0.0 || sweep > 360.0) {
            return Result::failure(invalid("radial array needs a nonzero bounded center offset, sweep, and placement count"));
        }
        const std::array<core::Vec3d, 3U> centers{{
            {0.0, center.x, center.y}, {center.x, 0.0, center.y}, {center.x, center.y, 0.0}}};
        const auto axis = axes[axis_index];
        const auto orbit = centers[axis_index];
        const auto intervals = sweep == 360.0 ? radial->count : radial->count - 1U;
        const double half_step = radial->sweep_degrees * std::numbers::pi / (360.0 * intervals);
        plan.instances.reserve(radial->count - 1U);
        for (std::uint32_t copy = 1U; copy < radial->count; ++copy) {
            const double half_angle = half_step * copy;
            const auto vector = axis * std::sin(half_angle);
            const core::Quaternion rotation{vector.x, vector.y, vector.z, std::cos(half_angle)};
            if (!add(orbit - rotation.rotate(orbit), radial->rotate_copies ? std::optional{rotation} : std::nullopt))
                return Result::failure(invalid("instance translation exceeds the bounded authoring extent"));
        }
        return Result::success(std::move(plan));
    }
    plan.instances.reserve(static_cast<std::size_t>(columns * rows - 1U));
    for (std::uint32_t row = 0U; row < rows; ++row) {
        for (std::uint64_t column = 0U; column < columns; ++column) {
            if (row == 0U && column == 0U) continue;
            const auto offset = column_step * static_cast<double>(column) + row_step * static_cast<double>(row);
            if (!add(offset)) {
                return Result::failure(invalid("instance translation exceeds the bounded authoring extent"));
            }
        }
    }
    return Result::success(std::move(plan));
}

} // namespace

core::Result<application::DispatchReceipt> UiController::duplicate_mesh_instances(
    scene::ObjectId source,
    std::uint32_t copies,
    core::Vec3d translation_step,
    std::uint64_t expected_project_generation,
    core::Revision expected_project_revision) {
    return duplicate_mesh_instance_pattern(source, std::uint64_t{copies} + 1U, 1U, translation_step, {},
        expected_project_generation, expected_project_revision, false);
}

core::Result<application::DispatchReceipt> UiController::place_mesh_instance_array(
    const MeshInstanceArrayRequest& request) {
    return duplicate_mesh_instance_pattern(request.source, request.columns, request.rows, request.column_step,
        request.row_step, request.project_generation, request.project_revision, true,
        request.radial ? &*request.radial : nullptr);
}

core::Result<application::DispatchReceipt> UiController::place_mesh_instance_array(
    scene::ObjectId source, std::uint32_t columns, std::uint32_t rows,
    core::Vec3d column_step, core::Vec3d row_step,
    std::uint64_t expected_project_generation, core::Revision expected_project_revision) {
    return duplicate_mesh_instance_pattern(source, columns, rows, column_step, row_step,
        expected_project_generation, expected_project_revision, true);
}

core::Result<MeshInstanceArrayReview> UiController::review_mesh_instance_array(
    const MeshInstanceArrayRequest& request) const {
    using Result = core::Result<MeshInstanceArrayReview>;
    const auto current = session_.snapshot();
    const auto plan = plan_mesh_instance_pattern(current, request.source, request.columns, request.rows,
        request.column_step, request.row_step, request.project_generation, request.project_revision, true,
        request.radial ? &*request.radial : nullptr);
    if (!plan) return Result::failure(plan.error());
    const auto& source = plan.value().source->object;
    if (const auto valid = editor::validate_mesh_instance_array_positions(source.local_transform.translation,
            plan.value().instances); !valid) {
        return Result::failure(valid.error());
    }
    auto parent_world = core::Transform::identity();
    if (source.parent) {
        const auto* parent = find_batch_object(current, *source.parent);
        if (!parent) return Result::failure(stale("instance array parent is missing from the snapshot"));
        parent_world = parent->world_transform;
    }
    MeshInstanceArrayReview review{request, {}};
    review.placement_world_transforms.reserve(plan.value().instances.size());
    for (const auto& instance : plan.value().instances) {
        const auto local = editor::mesh_instance_local_placement(source.local_transform,
            instance.local_translation_offset, instance.parent_rotation);
        const auto world = parent_world.combine(local);
        if (!world.finite()) {
            return Result::failure(invalid("instance array produces a non-finite world transform"));
        }
        review.placement_world_transforms.push_back(world);
    }
    return Result::success(std::move(review));
}

core::Result<application::DispatchReceipt> UiController::duplicate_mesh_instance_pattern(
    scene::ObjectId source, std::uint64_t columns, std::uint32_t rows,
    core::Vec3d column_step, core::Vec3d row_step,
    std::uint64_t expected_project_generation, core::Revision expected_project_revision,
    bool reviewed_array, const RadialMeshInstancePattern* radial) {
    const auto refuse = [this](core::Diagnostic diagnostic) {
        record_ui_problem(diagnostic.with_context("duplicate mesh instances"));
        return core::Result<application::DispatchReceipt>::failure(std::move(diagnostic));
    };
    const auto current = session_.snapshot();
    auto plan = plan_mesh_instance_pattern(current, source, columns, rows, column_step, row_step,
        expected_project_generation, expected_project_revision, reviewed_array, radial);
    if (!plan) return refuse(plan.error());
    return dispatch(application::DuplicateMeshInstanceBatchAction{source, std::move(plan.value().instances),
        reviewed_array ? std::optional{expected_project_revision} : std::nullopt});
}

core::Result<editor::PointSightlineResult> UiController::evaluate_point_sightline(
    const editor::PointSightlineQuery& query,
    const editor::PointSightlineOptions& options) const {
    const auto current = session_.snapshot();
    if (current.viewport.error.has_value()) {
        return core::Result<editor::PointSightlineResult>::failure(
            current.viewport.error->with_context("native authoring sightline query"));
    }
    if (query.source_revision != current.project_revision ||
        query.source_revision != current.viewport.project_revision) {
        return core::Result<editor::PointSightlineResult>::failure(stale(
            "native authoring sightline query does not match the current viewport snapshot"));
    }
    return editor::evaluate_point_sightline(current.viewport.scene, query, options);
}

core::Result<editor::RouteVisibilityResult> UiController::evaluate_route_visibility(
    const editor::RouteVisibilityQuery& query,
    const editor::RouteVisibilityOptions& options) const {
    const auto current = session_.snapshot();
    if (current.viewport.error.has_value()) {
        return core::Result<editor::RouteVisibilityResult>::failure(
            current.viewport.error->with_context(
                "native authoring route-visibility query requires a current viewport"));
    }
    if (query.source_revision != current.project_revision ||
        query.source_revision != current.viewport.project_revision) {
        return core::Result<editor::RouteVisibilityResult>::failure(stale(
            "native authoring route-visibility query does not match the current viewport snapshot"));
    }
    return editor::evaluate_route_visibility(current.viewport.scene, query, options);
}

core::Result<editor::CurveRouteVisibilityResult>
UiController::evaluate_curve_route_visibility(
    std::string_view curve_identity,
    core::Revision expected_project_revision,
    core::Vec3d target,
    std::uint32_t samples_per_segment,
    std::optional<scene::ObjectId> observer_object,
    std::optional<scene::ObjectId> target_object,
    const editor::RouteVisibilityOptions& options) const {
    const auto initial = session_.snapshot();
    if (initial.project_revision != expected_project_revision ||
        initial.viewport.project_revision != expected_project_revision) {
        return core::Result<editor::CurveRouteVisibilityResult>::failure(stale(
            "curve route request does not match the expected project snapshot"));
    }
    if (initial.viewport.error.has_value()) {
        return core::Result<editor::CurveRouteVisibilityResult>::failure(
            initial.viewport.error->with_context(
                "native curve-route visibility requires a current viewport"));
    }
    auto curve = session_.curve_path_source(curve_identity);
    if (!curve) {
        return core::Result<editor::CurveRouteVisibilityResult>::failure(
            curve.error().with_context("native curve-route visibility"));
    }

    const auto current = session_.snapshot();
    if (current.project_revision != expected_project_revision ||
        current.viewport.project_revision != expected_project_revision ||
        current.project_generation != initial.project_generation) {
        return core::Result<editor::CurveRouteVisibilityResult>::failure(stale(
            "project changed while the curve-route source was being captured"));
    }
    if (current.viewport.error.has_value()) {
        return core::Result<editor::CurveRouteVisibilityResult>::failure(
            current.viewport.error->with_context(
                "native curve-route visibility requires a current viewport"));
    }
    const auto source_view = std::find_if(
        current.curve_paths.begin(), current.curve_paths.end(),
        [curve_identity](const auto& candidate) {
            return candidate.identity == curve_identity;
        });
    if (source_view == current.curve_paths.end() ||
        source_view->source_revision != curve.value().source_revision) {
        return core::Result<editor::CurveRouteVisibilityResult>::failure(stale(
            "curve-route source identity or revision is no longer current"));
    }
    auto query = editor::build_curve_route_visibility_query(
        curve.value(), target, expected_project_revision, samples_per_segment,
        observer_object, target_object, options);
    if (!query) {
        return core::Result<editor::CurveRouteVisibilityResult>::failure(query.error());
    }
    if (query.value().curve_digest != source_view->digest) {
        return core::Result<editor::CurveRouteVisibilityResult>::failure(stale(
            "curve-route source digest differs from the captured project receipt"));
    }
    return editor::evaluate_curve_route_visibility(
        current.viewport.scene, curve.value(), query.value(),
        current.project_revision, options);
}

core::Result<editor::LandmarkViewshedResult> UiController::evaluate_landmark_viewshed(
    const editor::LandmarkViewshedQuery& query,
    const editor::LandmarkViewshedOptions& options) const {
    const auto current = session_.snapshot();
    if (current.viewport.error.has_value()) {
        return core::Result<editor::LandmarkViewshedResult>::failure(
            current.viewport.error->with_context(
                "native authoring viewshed query requires a current viewport"));
    }
    if (query.source_revision != current.project_revision ||
        query.source_revision != current.viewport.project_revision) {
        return core::Result<editor::LandmarkViewshedResult>::failure(stale(
            "native authoring viewshed query does not match the current viewport snapshot"));
    }
    return editor::evaluate_landmark_viewshed(current.viewport.scene, query, options);
}

core::Result<editor::AuthoringObservationResult>
UiController::evaluate_authoring_observation(
    const editor::AuthoringObservationQuery& query,
    const editor::AuthoringObservationOptions& options) const {
    const auto current = session_.snapshot();
    if (current.viewport.error.has_value()) {
        return core::Result<editor::AuthoringObservationResult>::failure(
            current.viewport.error->with_context(
                "native authoring observation requires a current viewport"));
    }
    if (query.source_revision != current.project_revision ||
        query.source_revision != current.viewport.project_revision) {
        return core::Result<editor::AuthoringObservationResult>::failure(stale(
            "native authoring observation does not match the current viewport snapshot"));
    }
    return editor::evaluate_authoring_observation(
        current.viewport.scene, query, options);
}

core::Result<void> UiController::compile_surface_preview(
    std::uint32_t target_triangles,
    surface::RepresentationMode mode) {
    const auto current = session_.snapshot();
    SurfaceFidelityView view;
    view.project_generation = current.project_generation;
    view.project_revision = current.project_revision;
    view.target_triangles = target_triangles;
    view.mode = mode;

    const auto fail = [this, &view](
                           core::Diagnostic diagnostic,
                           SurfaceFidelityStatus status = SurfaceFidelityStatus::unavailable)
        -> core::Result<void> {
        view.status = status;
        view.status_text = diagnostic.message;
        view.diagnostic = diagnostic;
        surface_fidelity_ = view;
        return core::Result<void>::failure(std::move(diagnostic));
    };

    if (target_triangles == 0U) {
        return fail(invalid("surface fidelity preview requires at least one target triangle"));
    }
    if (target_triangles > kMaxSurfacePreviewTriangles) {
        return fail(unsupported(
            "surface fidelity preview exceeds the bounded native UI triangle budget"));
    }
    if (mode != surface::RepresentationMode::geometry_only &&
        mode != surface::RepresentationMode::fidelity_closure) {
        return fail(invalid("surface fidelity preview mode is invalid"));
    }

    const auto selected = selected_surface_object(current);
    if (!selected.has_value()) {
        return fail(invalid_state(
            "surface fidelity preview requires a selected object or mesh component"));
    }
    view.object = selected;
    const auto* instance = current.viewport.scene.find(*selected);
    if (instance == nullptr || instance->mesh == nullptr || !instance->mesh->valid()) {
        return fail(stale("selected object has no valid compiled viewport geometry"));
    }

    const auto source_triangles = instance->mesh->indices.size() / 3U;
    if (source_triangles == 0U || source_triangles > std::numeric_limits<std::uint32_t>::max()) {
        return fail(validation("selected object has no bounded source triangle set"));
    }
    if (source_triangles > kMaxSurfacePreviewTriangles) {
        return fail(unsupported(
            "selected object exceeds the bounded native UI source triangle budget"));
    }
    view.source_revision = instance->source_revision;
    view.source_triangles = static_cast<std::uint32_t>(source_triangles);
    if (target_triangles > view.source_triangles) {
        return fail(invalid(
            "surface fidelity target cannot exceed the selected source triangle count"));
    }

    const auto domain = surface::build_surface_domain(
        *instance->mesh,
        surface::SurfaceDomainId{selected->value},
        "scene-object",
        "unassigned");
    if (!domain) return fail(domain.error().with_context("surface fidelity domain"));

    surface::SurfaceClosureCompileOptions options;
    options.analysis.max_source_triangles = kMaxSurfacePreviewTriangles;
    options.target_triangles = target_triangles;
    const auto candidate = surface::compile_surface_representation(
        *instance->mesh, domain.value(), options, mode);
    if (!candidate) return fail(candidate.error().with_context("surface fidelity compile"));

    view.error = candidate.value().error;
    view.compiled = std::make_shared<const surface::SurfaceClosurePolygon>(candidate.value());
    view.domain_digest = domain.value().digest;
    view.representation_digest = candidate.value().digest;
    view.target_triangles = static_cast<std::uint32_t>(candidate.value().geometry.triangle_count());

    const auto admission = surface::admit_surface_representation(
        *instance->mesh, domain.value(), candidate.value());
    view.admitted = static_cast<bool>(admission);
    if (admission) {
        view.status = SurfaceFidelityStatus::ready;
        view.status_text = "Preview compiled and admitted by the appearance policy.";
        view.diagnostic.reset();
    } else {
        view.status = SurfaceFidelityStatus::rejected;
        view.status_text = "Preview compiled but was rejected by the appearance policy.";
        view.diagnostic = admission.error();
    }
    if (auto result = view.validate(); !result) return fail(result.error());
    surface_fidelity_ = std::move(view);
    return core::Result<void>::success();
}

core::Result<void> UiController::clear_surface_preview() {
    surface_fidelity_.reset();
    return core::Result<void>::success();
}

core::Result<void> UiController::can_close(bool discard_dirty) const {
    return session_.can_close(discard_dirty);
}

UiPreferences UiController::preferences() const {
    return preferences_;
}

core::Result<void> UiController::apply_preferences(const UiPreferences& preferences) {
    if (auto result = preferences.validate(); !result) return result;
    if (auto result = sync_application_workspace(preferences.visible_panels); !result) return result;
    preferences_ = preferences;
    return core::Result<void>::success();
}

core::Result<void> UiController::sync_application_workspace(
    const std::vector<Panel>& panels) {
    if (panels.empty()) return core::Result<void>::failure(invalid("panel set is empty"));
    const auto result = dispatch_with_category(
        application::SetWorkspaceAction{application::WorkspaceState{application_panes(panels)}},
        OperationCategory::project);
    if (!result) return core::Result<void>::failure(result.error());
    return core::Result<void>::success();
}

std::vector<CommandView> UiController::command_views(
    const application::ApplicationSnapshot& current) const {
    auto commands = std::vector<CommandView>{
        {"project.save", "Save Project", "Ctrl+S", true, {}},
        {"file.import-mesh", "Import Mesh", "Ctrl+I", true, {}},
        {"edit.duplicate", "Duplicate Selected Object", "Ctrl+D", true, {}},
        {"edit.undo", "Undo", "Ctrl+Z", true, {}},
        {"edit.redo", "Redo", "Ctrl+Y", true, {}},
        {"edit.repeat-last", "Repeat Last Tool", "Ctrl+R", true, {}},
        {"mode.object", "Object Mode", "1", true, {}},
        {"mode.vertex", "Vertex Mode", "2", true, {}},
        {"mode.edge", "Edge Mode", "3", true, {}},
        {"mode.face", "Face Mode", "4", true, {}},
        {"create.box", "Create Box", {}, true, {}},
        {"create.plane", "Create Plane", {}, true, {}},
        {"operator.person", "Person-First Mode", {}, true, {}},
        {"operator.ai", "AI-First Mode", {}, true, {}},
        {"workspace.reset", "Reset Workspace", {}, true, {}},
        {"market.refresh", "Refresh Local Market Library", {},
         market_library_ != nullptr, market_library_ == nullptr
             ? "The local market library is not configured" : ""},
    };
    const bool components = current.selection.mode != editor::SelectionMode::object &&
        !current.selection.component_groups.empty();
    const auto add_selection = [&](std::string_view id, const char* label) {
        commands.push_back({std::string(id), label, {}, components,
            components ? "" : "Select mesh components first"});
    };
    add_selection(selection_commands::to_vertex, "Convert Selection to Vertices");
    add_selection(selection_commands::to_edge, "Convert Selection to Edges");
    add_selection(selection_commands::to_face, "Convert Selection to Faces");
    add_selection(selection_commands::linked, "Select Linked Components");
    add_selection(selection_commands::grow, "Grow Selection");
    add_selection(selection_commands::shrink, "Shrink Selection");
    add_selection(selection_commands::invert, "Invert Component Selection");
    const bool edges = components && current.selection.mode == editor::SelectionMode::edge;
    for (const auto& [id, label] : {
             std::pair{selection_commands::boundary, "Select Component Boundary"},
             std::pair{selection_commands::all_boundary_edges, "Select All Open Boundary Edges"},
             std::pair{selection_commands::loop, "Select Edge Loop"},
             std::pair{selection_commands::ring, "Select Edge Ring"}}) {
        commands.push_back({std::string(id), label, {}, edges,
            edges ? "" : "Select mesh edges first"});
    }
    std::string sharp_unavailable;
    const auto& edge_groups = current.selection.component_groups;
    const bool grouped_sharp = edge_groups.size() > 1U;
    if (!edges || edge_groups.empty()) sharp_unavailable = "Select mesh edges first";
    std::size_t remaining_sharp_edges = editor::kMaxEdgeSharpBatchEdges;
    for (const auto& group : edge_groups) {
        if (!sharp_unavailable.empty()) break;
        if (group.edges.empty()) {
            sharp_unavailable = "Select edges on every mesh owner";
            break;
        }
        if (grouped_sharp && group.edges.size() > remaining_sharp_edges) {
            sharp_unavailable = "The edge sharp batch exceeds its selection limit";
            break;
        }
        if (grouped_sharp) remaining_sharp_edges -= group.edges.size();
        const auto owner = std::find_if(current.objects.begin(), current.objects.end(), [&group](const auto& view) {
            return view.object.id == group.object;
        });
        if (owner == current.objects.end() || !owner->object.mesh_asset ||
            owner->mesh_revision != group.mesh_revision) {
            sharp_unavailable = "Select edges from the current authored mesh";
        } else if (owner->object.locked) {
            sharp_unavailable = "Unlock the selected object first";
        } else if (grouped_sharp && !owner->object.visible) {
            sharp_unavailable = "Show each selected mesh owner first";
        } else if (std::any_of(current.objects.begin(), current.objects.end(), [&owner](const auto& view) {
            return view.object.id != owner->object.id && view.object.mesh_asset == owner->object.mesh_asset;
        })) {
            sharp_unavailable = "Select an object with an unshared mesh";
        }
    }
    commands.push_back({std::string(mesh_commands::mark_edge_sharp), "Mark Selected Edges Sharp", {},
        sharp_unavailable.empty(), sharp_unavailable});
    commands.push_back({std::string(mesh_commands::clear_edge_sharp), "Clear Selected Edge Sharp Marks", {},
        sharp_unavailable.empty(), sharp_unavailable});
    std::string split_unavailable = sharp_unavailable;
    if (split_unavailable.empty() && (edge_groups.size() != 1U || edge_groups.front().edges.size() != 1U)) {
        split_unavailable = "Select one edge to preview a split";
    }
    commands.push_back({std::string(mesh_commands::preview_edge_split), "Preview Selected Edge Split", {},
        split_unavailable.empty(), split_unavailable});
    std::string clear_normals_unavailable;
    if (current.selection.mode != editor::SelectionMode::object || current.selection.objects.size() != 1U) {
        clear_normals_unavailable = "Select one mesh in Object Mode";
    } else {
        const auto selected = current.selection.objects.front();
        const auto owner = std::find_if(current.objects.begin(), current.objects.end(), [selected](const auto& view) {
            return view.object.id == selected;
        });
        if (owner == current.objects.end() || !owner->has_authored_custom_normals) {
            clear_normals_unavailable = "Select a mesh with custom normals";
        } else if (owner->object.locked) {
            clear_normals_unavailable = "Unlock the selected object first";
        } else if (std::any_of(current.objects.begin(), current.objects.end(), [&owner](const auto& view) {
            return view.object.id != owner->object.id && view.object.mesh_asset == owner->object.mesh_asset;
        })) {
            clear_normals_unavailable = "Select an object with an unshared mesh";
        }
    }
    commands.push_back({std::string(mesh_commands::clear_custom_normals), "Clear Custom Normals and Tangents", {},
        clear_normals_unavailable.empty(), clear_normals_unavailable});
    const bool faces = components && current.selection.mode == editor::SelectionMode::face;
    for (const auto& [id, label] : {
             std::pair{selection_commands::triangle_faces, "Select Triangle Faces"},
             std::pair{selection_commands::quad_faces, "Select Quad Faces"},
             std::pair{selection_commands::ngon_faces, "Select N-gon Faces"}}) {
        commands.push_back({std::string(id), label, {}, faces,
            faces ? "" : "Select mesh faces first"});
    }
    const bool path = components && current.selection.mode == editor::SelectionMode::vertex &&
        current.selection.component_groups.size() == 1U &&
        current.selection.component_groups.front().vertices.size() == 1U;
    commands.push_back({std::string(selection_commands::shortest_path),
        "Choose Shortest Path Target in Modify", {}, path,
        path ? "" : "Select one start vertex first"});
    const bool duplicate = eligible_duplicate_batch_source(current,
        current.selection.objects.empty() ? scene::ObjectId{} : current.selection.objects.front()) !=
        nullptr;
    commands.push_back({"edit.duplicate-batch", "Duplicate Instance Batch in Modify", {}, duplicate,
        duplicate ? "" : "Select one visible unlocked root mesh object"});
    const bool array_available = eligible_duplicate_batch_source(current,
        current.selection.objects.empty() ? scene::ObjectId{} : current.selection.objects.front(), true) != nullptr;
    commands.push_back({"edit.instance-array", "Place Instance Array in Modify", {}, array_available,
        array_available ? "" : "Select one visible unlocked mesh object in a visible unlocked hierarchy"});
    return commands;
}

void UiController::record_operation(
    const application::DispatchReceipt& receipt,
    OperationCategory category) {
    if (operations_.size() >= kMaxOperations) operations_.erase(operations_.begin());
    operations_.push_back(OperationView{
        next_operation_id_++, category, receipt.action, receipt.revision_before,
        receipt.revision_after, receipt.document_changed});
}

void UiController::record_ui_problem(core::Diagnostic diagnostic) {
    if (ui_problems_.size() >= kMaxUiProblems) ui_problems_.erase(ui_problems_.begin());
    ui_problems_.push_back(std::move(diagnostic));
}

void UiController::record_market_failure(core::Diagnostic diagnostic) {
    market_view_.status = MarketStatus::error;
    market_view_.status_text = diagnostic.message;
    market_view_.packages.clear();
    if (ui_problems_.empty() || ui_problems_.back().code != diagnostic.code ||
        ui_problems_.back().message != diagnostic.message) {
        record_ui_problem(diagnostic);
    }
}

core::Result<void> UiController::save_preferences(
    const std::filesystem::path& path) const {
    std::lock_guard lock(g_preferences_mutex);
    if (path.empty() || path.filename().empty()) {
        return core::Result<void>::failure(invalid("workspace preference path must name a file"));
    }
    if (auto result = preferences_.validate(); !result) return result;
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code error;
        const bool exists = std::filesystem::exists(parent, error);
        if (error || !exists || !std::filesystem::is_directory(parent, error) || error) {
            return core::Result<void>::failure(io_error("workspace preference parent is unavailable"));
        }
    }
    const auto temporary = preference_temporary_path(path);
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream) return core::Result<void>::failure(io_error("unable to create workspace preferences"));
    const std::string text = serialize_preferences(preferences_);
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    stream.flush();
    stream.close();
    if (!stream) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return core::Result<void>::failure(io_error("unable to write workspace preferences"));
    }
    const auto replaced = atomic_replace(temporary, path);
    if (!replaced) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return replaced;
    }
    return core::Result<void>::success();
}

core::Result<void> UiController::load_preferences(
    const std::filesystem::path& path) {
    std::lock_guard lock(g_preferences_mutex);
    if (path.empty() || path.filename().empty()) {
        return core::Result<void>::failure(invalid("workspace preference path must name a file"));
    }
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        if (error) {
            if (error != std::errc::no_such_file_or_directory)
                return core::Result<void>::failure(io_error("unable to inspect workspace preferences"));
#ifdef _WIN32
            // The standard library also maps invalid/overlong Windows names to
            // ENOENT. Confirm actual absence without legacy MAX_PATH truncation.
            std::error_code absolute_error;
            auto native_path = std::filesystem::absolute(path, absolute_error).lexically_normal().native();
            if (absolute_error)
                return core::Result<void>::failure(io_error("unable to inspect workspace preferences"));
            if (!native_path.starts_with(LR"(\\?\)")) {
                native_path = native_path.starts_with(LR"(\\)")
                    ? LR"(\\?\UNC\)" + native_path.substr(2) : LR"(\\?\)" + native_path;
            }
            const auto attributes = GetFileAttributesW(native_path.c_str());
            const auto native_error = GetLastError();
            if (attributes != INVALID_FILE_ATTRIBUTES ||
                (native_error != ERROR_FILE_NOT_FOUND && native_error != ERROR_PATH_NOT_FOUND))
                return core::Result<void>::failure(io_error("unable to inspect workspace preferences"));
#endif
        }
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found, "workspace preferences do not exist"));
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error) return core::Result<void>::failure(io_error("unable to inspect workspace preference size"));
    if (size > kMaxPreferenceBytes || size > std::numeric_limits<std::size_t>::max()) {
        const auto diagnostic = validation("workspace preferences are too large");
        const auto reset = reset_preferences();
        if (!reset) {
            preferences_ = UiPreferences{};
            record_ui_problem(reset.error().with_context("default workspace reset failed"));
        }
        record_ui_problem(diagnostic.with_context("workspace preferences reset to defaults"));
        return core::Result<void>::failure(diagnostic);
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return core::Result<void>::failure(io_error("unable to open workspace preferences"));
    stream.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (!stream && !stream.eof()) return core::Result<void>::failure(io_error("unable to read workspace preferences"));
    const auto parsed = parse_preferences(text);
    if (!parsed) {
        const auto diagnostic = parsed.error().with_context("workspace preferences reset to defaults");
        const auto reset = reset_preferences();
        if (!reset) {
            preferences_ = UiPreferences{};
            record_ui_problem(reset.error().with_context("default workspace reset failed"));
        }
        record_ui_problem(diagnostic);
        return core::Result<void>::failure(parsed.error());
    }
    const auto applied = apply_preferences(parsed.value());
    if (!applied) {
        const auto reset = reset_preferences();
        if (!reset) {
            preferences_ = UiPreferences{};
            record_ui_problem(reset.error().with_context("default workspace reset failed"));
        }
        record_ui_problem(applied.error().with_context("workspace preferences reset to defaults"));
        return applied;
    }
    return core::Result<void>::success();
}

UiSnapshot UiController::snapshot() const {
    UiSnapshot result;
    static_cast<application::ApplicationSnapshot&>(result) = session_.snapshot();
    result.operator_mode = preferences_.operator_mode;
    result.workspace_kind = preferences_.workspace;
    result.density = preferences_.density;
    result.theme = preferences_.theme;
    result.bottom_panel = preferences_.bottom_panel;
    result.command_palette_open = command_palette_open_;
    result.command_palette_query = command_palette_query_;
    result.visible_panels = preferences_.visible_panels;
    result.operations = operations_;
    result.commands = command_views(result);
    result.ui_problems = ui_problems_;
    result.colors = color_tokens(preferences_.theme);
    result.ai_available = true;
    result.ai_auto_approve = preferences_.ai_auto_approve;
    result.ai_status = preferences_.ai_auto_approve
        ? "Native planner ready. Safe proposals auto-apply through the revision-bound command path."
        : "Native planner ready. Proposals require explicit Apply through the revision-bound command path.";
    result.agent_goal = agent_goal_;
    result.agent_recipe_id = agent_recipe_id_;
    result.agent_plan_draft = agent_plan_draft_;
    result.agent_hard_constraints_draft = agent_hard_constraints_draft_;
    result.agent_clarifications_draft = agent_clarifications_draft_;
    if (agent_named_target_clarification_.has_value()) {
        const auto& pending = *agent_named_target_clarification_;
        AgentNamedTargetClarificationView view;
        view.prompt = pending.prompt;
        view.rationale = pending.rationale;
        view.source_revision = pending.source_revision;
        view.source_generation = pending.source_generation;
        view.stale = result.project_generation != pending.source_generation ||
            result.project_revision != pending.source_revision;
        view.candidates.reserve(pending.candidates.size());
        for (const auto& candidate : pending.candidates) {
            view.candidates.push_back({candidate.id, candidate.label});
        }
        result.agent_named_target_clarification = std::move(view);
    }
    result.agent_repair_ready = agent_repair_mode_;
    result.agent_checkpoint_loaded = agent_checkpoint_pending_.has_value();
    result.agent_checkpoint_rebased = agent_checkpoint_rebased_;
    if (agent_checkpoint_pending_.has_value()) {
        result.agent_checkpoint_task_id = agent_checkpoint_pending_->plan.id;
        result.agent_checkpoint_base_revision = agent_checkpoint_pending_->source_revision;
        result.agent_checkpoint_rebase_revision = agent_plan_base_revision_.value_or(
            agent_checkpoint_pending_->source_revision);
    }
    result.agent_checkpoint_directly_conflicting_steps =
        agent_checkpoint_directly_conflicting_steps_;
    result.agent_checkpoint_invalidated_steps = agent_checkpoint_invalidated_steps_;
    if (agent_task_.has_value()) {
        const auto task = agent_task_->snapshot();
        result.agent_task = task;
        if (agent_project_merge_review_.has_value() &&
            agent_project_merge_task_id_ == task.task_id) {
            AgentProjectMergeView merge_view;
            merge_view.task_id = task.task_id;
            merge_view.review = *agent_project_merge_review_;
            merge_view.stale = result.project_revision != merge_view.review.left_revision;
            merge_view.current_diff = agent_project_merge_current_diff_;
            merge_view.speculative_diff = agent_project_merge_speculative_diff_;
            merge_view.details = agent_project_merge_details_;
            if (agent_project_merge_resolution_.has_value() &&
                agent_project_merge_resolution_->review_digest == merge_view.review.digest &&
                agent_project_merge_candidate_diff_ != nullptr) {
                merge_view.selected_source =
                    agent_project_merge_resolution_->selected_source;
                merge_view.candidate_digest =
                    agent_project_merge_resolution_->source_digest;
                merge_view.candidate_diff = agent_project_merge_candidate_diff_;
                const auto& candidate_diff = *agent_project_merge_candidate_diff_;
                merge_view.candidate_changed_objects =
                    candidate_diff.changed_object_count();
                merge_view.candidate_changed_meshes =
                    candidate_diff.changed_mesh_count();
                merge_view.candidate_changed_bindings =
                    candidate_diff.changed_material_binding_count();
                merge_view.candidate_changed_materials =
                    candidate_diff.changed_material_source_count();
                merge_view.candidate_changed_textures =
                    candidate_diff.changed_texture_source_count();
                merge_view.candidate_changed_project_metadata =
                    candidate_diff.project_metadata.changed_field_count;
                merge_view.candidate_changed_spatial_fields =
                    candidate_diff.changed_spatial_field_count();
                merge_view.candidate_changed_source_assets =
                    candidate_diff.changed_source_asset_record_count();
                merge_view.candidate_changed_connection_ports =
                    candidate_diff.connection_port_graph.changed_port_count;
                merge_view.candidate_changed_connection_edges =
                    candidate_diff.connection_port_graph.changed_edge_count;
                merge_view.candidate_changed_authoring_standards =
                    candidate_diff.authoring_standards.changed_record_count;
                merge_view.candidate_changed_world_models =
                    candidate_diff.world_model.changed ? 1U : 0U;
                merge_view.candidate_changed_scientific_models =
                    candidate_diff.scientific_model.changed ? 1U : 0U;
                merge_view.candidate_changed_procedural_sources =
                    candidate_diff.procedural_sources.changed_record_count;
                merge_view.candidate_changed_biological_sources =
                    candidate_diff.biological_authoring_sources.changed_record_count;
                merge_view.candidate_changed_rig_module_templates =
                    candidate_diff.rig_module_template_sources.changed_record_count;
                merge_view.candidate_changed_decal_placements =
                    candidate_diff.decal_placement_sources.changed_record_count;
                merge_view.candidate_changed_pose_libraries =
                    candidate_diff.pose_libraries.changed_record_count;
                merge_view.candidate_changed_kinematic_graphs =
                    candidate_diff.kinematic_graphs.changed_record_count;
                merge_view.candidate_changed_edit_receipts =
                    candidate_diff.edit_receipts.changed_record_count;
                merge_view.candidate_changed_instance_receipts =
                    candidate_diff.instance_receipts.changed_record_count;
                merge_view.candidate_changed_mesh_authoring_sources =
                    candidate_diff.mesh_authoring_sources.changed_record_count;
                merge_view.candidate_changed_semantic_sidecars =
                    candidate_diff.semantic_sidecar_changed ? 1U : 0U;
                merge_view.candidate_changed_engineering_sidecars =
                    candidate_diff.engineering_changed ? 1U : 0U;
                merge_view.candidate_changed_condition_sidecars =
                    candidate_diff.condition_changed ? 1U : 0U;
                merge_view.candidate_has_unclassified_source_changes =
                    candidate_diff.has_unclassified_source_changes();
                merge_view.candidate_source_projection_is_partial =
                    candidate_diff.source_projection_is_partial();
            }
            result.agent_project_merge = std::move(merge_view);
        }
        if (preferences_.workspace != Workspace::ai &&
            task.status != agent::TaskStatus::accepted &&
            task.status != agent::TaskStatus::rejected) {
            AgentTaskStripView strip;
            strip.task_id = task.task_id;
            strip.status = task.status;
            strip.total_steps = task.plan_steps.size();
            strip.blocker = task.diagnostic;
            for (const auto& step : task.plan_steps) {
                if (step.status == agent::StepStatus::passed) ++strip.passed_steps;
            }
            for (const auto& gate : task.gates) {
                if (!gate.required) continue;
                ++strip.required_gates;
                if (gate.passed) ++strip.passed_required_gates;
            }
            result.agent_task_strip = std::move(strip);
        }
    }
    if (agent_condition_inventory_.has_value()) {
        const bool active_task = result.agent_task.has_value() &&
            result.agent_task->status != agent::TaskStatus::accepted &&
            result.agent_task->status != agent::TaskStatus::rejected;
        if (active_task) {
            if (agent_condition_inventory_->source_revision ==
                    result.agent_task->speculative_revision &&
                agent_condition_inventory_scope_ == result.agent_task->scope_objects) {
                result.agent_condition_inventory = agent_condition_inventory_;
            }
        } else {
            std::vector<scene::ObjectId> current_scope = result.selection.objects;
            if (result.selection.component_object.has_value() &&
                std::find(current_scope.begin(), current_scope.end(),
                    *result.selection.component_object) == current_scope.end()) {
                current_scope.push_back(*result.selection.component_object);
            }
            std::sort(current_scope.begin(), current_scope.end());
            current_scope.erase(std::unique(current_scope.begin(), current_scope.end()),
                current_scope.end());
            if (agent_condition_inventory_->source_revision == result.project_revision &&
                agent_condition_inventory_scope_ == current_scope) {
                result.agent_condition_inventory = agent_condition_inventory_;
            }
        }
    }
    result.market = market_view_;
    if (surface_fidelity_.has_value()) {
        result.surface_fidelity = *surface_fidelity_;
        const auto& preview = *surface_fidelity_;
        if (preview.status == SurfaceFidelityStatus::ready ||
            preview.status == SurfaceFidelityStatus::rejected) {
            const auto selected = selected_surface_object(result);
            const auto* instance = selected.has_value()
                ? result.viewport.scene.find(*selected) : nullptr;
            const bool stale_preview = !selected.has_value() ||
                !preview.object.has_value() || *selected != *preview.object ||
                preview.project_generation != result.project_generation ||
                preview.project_revision != result.project_revision ||
                instance == nullptr || instance->mesh == nullptr ||
                instance->source_revision != preview.source_revision;
            if (stale_preview) {
                result.surface_fidelity.status = SurfaceFidelityStatus::stale;
                result.surface_fidelity.status_text =
                    "Preview is stale; selection or authored geometry changed.";
                result.surface_fidelity.admitted = false;
            }
        }
    }
    if (!result.ui_problems.empty()) {
        result.project_status = ProjectStatus::ui_error;
        result.project_status_text = "UI attention required";
    } else if (result.viewport.error.has_value()) {
        result.project_status = ProjectStatus::render_error;
        result.project_status_text = "Render unavailable";
    } else if (!result.project_path.has_value()) {
        result.project_status = ProjectStatus::unsaved;
        result.project_status_text = "Not saved";
    } else if (result.dirty) {
        result.project_status = ProjectStatus::modified;
        result.project_status_text = "Modified";
    } else {
        result.project_status = ProjectStatus::saved;
        result.project_status_text = "Saved";
    }
    result.agent_demonstration = agent_demonstration_;
    result.agent_demonstration_trace = agent_demonstration_trace_;
    result.agent_demonstration_recipe_name = agent_demonstration_recipe_name_;
    result.agent_demonstration_target_set_count =
        agent_demonstration_target_set_count_;
    if (agent_demonstration_trace_.has_value()) {
        result.agent_demonstration_similar_targets_supported =
            supports_demonstration_structural_matching(*agent_demonstration_trace_);
        const bool bindings_current = agent_demonstration_binding_source_ == DemonstrationBindingSource{
            result.project_generation, result.project_revision};
        auto requirements = demonstration_binding_requirements(
            *agent_demonstration_trace_, agent_demonstration_target_set_count_);
        result.agent_demonstration_ready_to_preview = !requirements.empty() &&
            bindings_current && !agent_task_.has_value() &&
            !agent_checkpoint_pending_.has_value();
        for (auto& requirement : requirements) {
            const auto binding = std::find_if(
                agent_demonstration_bindings_.begin(),
                agent_demonstration_bindings_.end(), [&requirement](const auto& binding) {
                    return binding.target_set_index == requirement.target_set_index &&
                        binding.target_alias == requirement.target_alias &&
                        binding.component_alias == requirement.component_alias;
                });
            const auto object = binding == agent_demonstration_bindings_.end()
                ? result.objects.end()
                : std::find_if(result.objects.begin(), result.objects.end(),
                    [&binding](const auto& candidate) {
                        return candidate.object.id == binding->target.object;
                    });
            requirement.bound = bindings_current &&
                binding != agent_demonstration_bindings_.end() &&
                object != result.objects.end();
            if (requirement.bound) {
                requirement.target_label = object->object.name.empty()
                    ? "(unnamed object)"
                    : object->object.name;
                requirement.target_label += " (#" +
                    std::to_string(object->object.id.value) + ")";
                if (const auto* face = std::get_if<geometry::FaceId>(
                        &binding->target.component)) {
                    requirement.target_label += ", face #" +
                        std::to_string(face->value);
                } else if (const auto* vertex = std::get_if<geometry::VertexId>(
                        &binding->target.component)) {
                    requirement.target_label += ", vertex #" +
                        std::to_string(vertex->value);
                } else if (const auto* edge = std::get_if<geometry::EdgeId>(
                        &binding->target.component)) {
                    requirement.target_label += ", edge #" +
                        std::to_string(edge->value);
                }
            }
            result.agent_demonstration_ready_to_preview =
                result.agent_demonstration_ready_to_preview && requirement.bound;
            result.agent_demonstration_bindings.push_back(requirement);
        }
    }
    return result;
}

} // namespace carto::ui
