#define IMGUI_DEFINE_MATH_OPERATORS
#include "engineering_studio.hpp"

#include "studio_style.hpp"

#include <carto/application/application.hpp>
#include <carto/engineering/authoring.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace carto::studio {
namespace {

[[nodiscard]] ImVec4 color(carto::ui::UiColor value) noexcept {
    return ImVec4(value.red, value.green, value.blue, value.alpha);
}

} // namespace

void EngineeringStudio::publish_engineering_package() {
    const auto path = host_.studio_choose_file(true, FileDialogKind::engineering);
    if (!path.has_value()) return;
    const auto published = host_.studio_ui().publish_engineering_package(*path);
    if (!published) {
        host_.studio_feedback_message() = published.error().message;
        host_.studio_feedback_error() = true;
        return;
    }
    const auto package = host_.studio_ui().build_engineering_package();
    host_.studio_feedback_message() = "Published immutable inspection package " +
        (package ? package.value().publication_digest.hex() : std::string{"unknown"}) +
        " to " + path->filename().string() + ".";
    host_.studio_feedback_error() = false;
}

void EngineeringStudio::import_engineering_path_result() {
    const auto path = host_.studio_choose_file(false, FileDialogKind::engineering_path_result);
    if (!path.has_value()) return;
    const auto imported = host_.studio_ui().import_engineering_path_result(*path);
    if (!imported) {
        host_.studio_feedback_message() = imported.error().message;
        host_.studio_feedback_error() = true;
        return;
    }
    const auto snapshot = host_.studio_ui().snapshot();
    host_.studio_feedback_message() = "Imported a digest-bound path result from " +
        path->filename().string() + "; its provider identity is recorded but not "
        "authenticated, and the path remains unverified.";
    if (snapshot.engineering.path.has_value() &&
        snapshot.engineering.path->vanta_receipt.has_value()) {
        host_.studio_feedback_message() += " Run " + snapshot.engineering.path->vanta_receipt->run_id + ".";
    }
    host_.studio_feedback_error() = false;
    host_.studio_mark_custom_workbench();
}

void EngineeringStudio::import_engineering_authoring() {
    const auto path = host_.studio_choose_file(false, FileDialogKind::engineering_authoring);
    if (!path.has_value()) return;
    const auto imported = host_.studio_ui().import_engineering_authoring(*path);
    if (!imported) {
        host_.studio_feedback_message() = imported.error().message;
        host_.studio_feedback_error() = true;
        return;
    }
    engineering_source_update_id.reset();
    engineering_source_revision.fill('\0');
    engineering_source_digest.fill('\0');
    const auto snapshot = host_.studio_ui().snapshot();
    host_.studio_feedback_message() = "Imported validated engineering authoring from " +
        path->filename().string() + " (" +
        std::to_string(snapshot.engineering.source_count) + " sources).";
    host_.studio_feedback_error() = false;
}

void EngineeringStudio::probe_engineering_step() {
    const auto path = host_.studio_choose_file(false, FileDialogKind::engineering_step);
    if (!path.has_value()) return;
    const auto probed = host_.studio_ui().probe_engineering_step(*path);
    if (!probed) {
        host_.studio_feedback_message() = probed.error().message;
        host_.studio_feedback_error() = true;
        return;
    }
    const auto& result = probed.value();
    host_.studio_feedback_message() = "Read-only STEP header probe for " + path->filename().string() +
        ": " + (result.recognized
            ? "recognized schema " + result.schema_profile
            : "no supported Part 21 header recognized") +
        ". No assembly or project source was imported.";
    for (const auto& diagnostic : result.diagnostics) {
        host_.studio_feedback_message() += " " + diagnostic + ".";
    }
    host_.studio_feedback_error() = false;
}

void EngineeringStudio::import_engineering_bom_csv() {
    const auto path = host_.studio_choose_file(false, FileDialogKind::engineering_bom_csv);
    if (!path.has_value()) return;
    const auto imported = host_.studio_ui().import_engineering_bom_csv(*path);
    if (!imported) {
        host_.studio_feedback_message() = imported.error().message;
        host_.studio_feedback_error() = true;
        return;
    }
    const auto snapshot = host_.studio_ui().snapshot();
    host_.studio_feedback_message() = "Imported and reconciled BOM source " +
        path->filename().string() + " into " +
        std::to_string(snapshot.engineering.bom_count) + " source and reconciliation rows.";
    host_.studio_feedback_error() = false;
}

void EngineeringStudio::import_engineering_requirement_csv() {
    const auto path = host_.studio_choose_file(false, FileDialogKind::engineering_requirement_csv);
    if (!path.has_value()) return;
    const auto imported = host_.studio_ui().import_engineering_requirement_csv(*path);
    if (!imported) {
        host_.studio_feedback_message() = imported.error().message;
        host_.studio_feedback_error() = true;
        return;
    }
    const auto snapshot = host_.studio_ui().snapshot();
    engineering_review_requirement_id.reset();
    engineering_review_loaded_requirement_id = 0U;
    const auto proposal_count = std::count_if(
        snapshot.engineering.requirements.begin(),
        snapshot.engineering.requirements.end(), [](const auto& requirement) {
            return requirement.extraction == "machine-extracted-proposed";
        });
    host_.studio_feedback_message() = "Imported " + path->filename().string() + "; " +
        std::to_string(proposal_count) +
        " imported proposals remain blocked until human review.";
    host_.studio_feedback_error() = false;
}

void EngineeringStudio::attach_engineering_evidence(carto::engineering::SourceKind kind) {
    const auto path = host_.studio_choose_file(false, FileDialogKind::engineering_evidence);
    if (!path.has_value()) return;
    const auto attached = host_.studio_ui().attach_engineering_evidence(*path, kind);
    if (!attached) {
        host_.studio_feedback_message() = attached.error().message;
        host_.studio_feedback_error() = true;
        return;
    }
    const char* source_kind = kind == carto::engineering::SourceKind::drawing
        ? "drawing" : "specification";
    host_.studio_feedback_message() = std::string("Attached ") + source_kind + " evidence " +
        path->filename().string() + "; no source interpretation was performed.";
    host_.studio_feedback_error() = false;
}

void EngineeringStudio::export_engineering_authoring() {
    const auto path = host_.studio_choose_file(true, FileDialogKind::engineering_authoring);
    if (!path.has_value()) return;
    const auto exported = host_.studio_ui().export_engineering_authoring(*path);
    if (!exported) {
        host_.studio_feedback_message() = exported.error().message;
        host_.studio_feedback_error() = true;
        return;
    }
    host_.studio_feedback_message() = "Exported the validated engineering authoring document to " +
        path->filename().string() + ".";
    host_.studio_feedback_error() = false;
}

void EngineeringStudio::record_engineering_source_change() {
    if (!engineering_source_update_id.has_value()) return;
    const std::string revision(engineering_source_revision.data());
    const auto digest = carto::assets::Sha256Digest::from_hex(
        std::string_view(engineering_source_digest.data()));
    if (revision.empty() || !digest) {
        host_.studio_feedback_message() = revision.empty()
            ? "Enter the source revision before recording drift."
            : digest.error().message;
        host_.studio_feedback_error() = true;
        return;
    }
    const auto updated = host_.studio_ui().invalidate_engineering_source(
        *engineering_source_update_id, revision, digest.value());
    if (!updated) {
        host_.studio_feedback_message() = updated.error().message;
        host_.studio_feedback_error() = true;
        return;
    }
    host_.studio_feedback_message() = "Recorded the new engineering source evidence. Dependent authored "
        "records are stale until reconciled in an updated authoring document.";
    host_.studio_feedback_error() = false;
    engineering_source_update_id.reset();
    engineering_source_revision.fill('\0');
    engineering_source_digest.fill('\0');
}

void EngineeringStudio::draw_engineering_requirement_authoring(const UiSnapshot& snapshot) {
    const auto& engineering = snapshot.engineering;
    if (!engineering_form_digest.has_value() ||
        *engineering_form_digest != engineering.digest) {
        engineering_form_digest = engineering.digest;
        engineering_requirement_source_id = engineering.sources.empty()
            ? 0U : engineering.sources.front().id;
        engineering_requirement_topology_id.reset();
        engineering_review_requirement_id.reset();
        engineering_review_loaded_requirement_id = 0U;
        engineering_review_justification.fill('\0');
        engineering_requirement_page = 0U;
        engineering_requirement_section.fill('\0');
        engineering_requirement_callout.fill('\0');
        engineering_requirement_original_text.fill('\0');
        engineering_requirement_acceptance.fill('\0');
        engineering_characteristic_requirement_id = 0U;
        engineering_target_characteristic_id = 0U;
        engineering_target_topology_id = 0U;
        engineering_target_justification.fill('\0');
        engineering_workcell_selection_id = 0U;
        engineering_workcell_selection_is_keep_out = false;
        engineering_workcell_new_revision.fill('\0');
        engineering_workcell_justification.fill('\0');
        engineering_workcell_new_keep_out_purpose.fill('\0');
        engineering_workcell_new_keep_out_revision.fill('\0');
        engineering_workcell_new_keep_out_justification.fill('\0');
        engineering_workcell_new_keep_out_x = 0.0;
        engineering_workcell_new_keep_out_y = 0.0;
        engineering_workcell_new_keep_out_z = 0.0;
        engineering_workcell_new_keep_out_dimension_x = 1.0;
        engineering_workcell_new_keep_out_dimension_y = 1.0;
        engineering_workcell_new_keep_out_dimension_z = 1.0;
        engineering_workcell_new_frame_name.fill('\0');
        engineering_workcell_new_frame_revision.fill('\0');
        engineering_workcell_new_frame_justification.fill('\0');
        engineering_workcell_new_frame_position_x = 0.0;
        engineering_workcell_new_frame_position_y = 0.0;
        engineering_workcell_new_frame_position_z = 0.0;
        engineering_workcell_new_frame_rotation_x = 0.0;
        engineering_workcell_new_frame_rotation_y = 0.0;
        engineering_workcell_new_frame_rotation_z = 0.0;
        engineering_workcell_new_frame_rotation_w = 1.0;
    }

    struct RequirementOption {
        carto::engineering::RequirementKind kind;
        const char* label;
    };
    static constexpr std::array<RequirementOption, 6> supported_kinds{{
        {carto::engineering::RequirementKind::dimensional_distance, "Distance"},
        {carto::engineering::RequirementKind::diameter, "Diameter"},
        {carto::engineering::RequirementKind::radius, "Radius"},
        {carto::engineering::RequirementKind::angle, "Angle"},
        {carto::engineering::RequirementKind::thickness, "Thickness"},
        {carto::engineering::RequirementKind::clearance, "Clearance"},
    }};
    static const std::array<std::string, 3> length_units{
        "millimeters", "meters", "inches"};
    engineering_requirement_kind = std::clamp(
        engineering_requirement_kind, 0,
        static_cast<int>(supported_kinds.size() - 1U));

    if (engineering_review_requirement_id.has_value()) {
        const auto reviewed = std::find_if(
            engineering.requirements.begin(), engineering.requirements.end(),
            [this](const auto& requirement) {
                return requirement.id == *engineering_review_requirement_id;
            });
        if (reviewed == engineering.requirements.end() || !reviewed->enabled ||
            reviewed->extraction != "machine-extracted-proposed") {
            engineering_review_requirement_id.reset();
            engineering_review_loaded_requirement_id = 0U;
        } else if (engineering_review_loaded_requirement_id != reviewed->id) {
            const auto copy_to_buffer = [](auto& buffer, std::string_view value) {
                buffer.fill('\0');
                const std::size_t count = std::min(value.size(), buffer.size() - 1U);
                std::copy_n(value.begin(), count, buffer.begin());
            };
            engineering_review_loaded_requirement_id = reviewed->id;
            engineering_requirement_source_id = reviewed->source_id;
            engineering_requirement_topology_id = reviewed->topology_ids.empty()
                ? std::nullopt
                : std::optional<std::uint64_t>{reviewed->topology_ids.front()};
            engineering_requirement_nominal = reviewed->nominal;
            engineering_requirement_plus = reviewed->plus;
            engineering_requirement_minus = reviewed->minus;
            engineering_requirement_page = reviewed->source_page;
            engineering_requirement_unit = 0;
            copy_to_buffer(engineering_requirement_section, reviewed->source_section);
            copy_to_buffer(engineering_requirement_callout, reviewed->callout);
            copy_to_buffer(engineering_requirement_original_text, reviewed->original_text);
            copy_to_buffer(engineering_requirement_acceptance, reviewed->acceptance_rule);
            const auto kind_option = std::find_if(
                supported_kinds.begin(), supported_kinds.end(),
                [&reviewed](const auto& option) {
                    return option.kind == reviewed->model_kind;
                });
            if (kind_option != supported_kinds.end()) {
                engineering_requirement_kind = static_cast<int>(
                    std::distance(supported_kinds.begin(), kind_option));
            }
            engineering_review_justification.fill('\0');
        }
    }

    ImGui::Separator();
    ImGui::TextDisabled("Manual requirement · source evidence retained");
    ImGui::TextWrapped(
        "This adds a new operator-authored record bound to one current engineering topology. "
        "It does not overwrite imported or extracted source assertions.");
    ImGui::TextDisabled("Existing requirements");
    if (ImGui::BeginChild("Engineering requirement records", ImVec2(0, 84), true)) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(engineering.requirements.size()), 42.0F);
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto& requirement =
                    engineering.requirements[static_cast<std::size_t>(index)];
                const std::string requirement_id = std::to_string(requirement.id);
                ImGui::PushID(requirement_id.c_str());
                ImGui::Text("Requirement %llu · %s · %s",
                    static_cast<unsigned long long>(requirement.id),
                    requirement.kind.c_str(), requirement.extraction.c_str());
                ImGui::TextWrapped("%s · %s", requirement.callout.c_str(),
                                   requirement.original_text.c_str());
                ImGui::TextDisabled("%zu topology binding(s) · %s %g +%g/-%g",
                    requirement.topology_ids.size(), requirement.unit.c_str(),
                    requirement.nominal, requirement.plus, requirement.minus);
                if (requirement.extraction == "machine-extracted-proposed" &&
                    requirement.enabled && ImGui::SmallButton(
                        engineering_review_requirement_id == requirement.id
                            ? "Selected for human review" : "Review proposal")) {
                    engineering_review_requirement_id = requirement.id;
                    engineering_review_loaded_requirement_id = 0U;
                }
                if (!requirement.human_review_justification.empty()) {
                    ImGui::TextDisabled("Human review: %s",
                        requirement.human_review_justification.c_str());
                }
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();

    auto selected_source = std::find_if(
        engineering.sources.begin(), engineering.sources.end(), [this](const auto& source) {
            return source.id == engineering_requirement_source_id;
        });
    const std::string source_preview = selected_source == engineering.sources.end()
        ? "Choose a source" : "Source " + std::to_string(selected_source->id) +
            " · " + selected_source->kind + " · revision " + selected_source->revision;
    if (ImGui::BeginCombo("Evidence source", source_preview.c_str())) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(engineering.sources.size()), 20.0F);
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto& source = engineering.sources[static_cast<std::size_t>(index)];
                const std::string label = "Source " + std::to_string(source.id) +
                    " · " + source.kind + " · revision " + source.revision;
                const std::string source_id = std::to_string(source.id);
                ImGui::PushID(source_id.c_str());
                if (ImGui::Selectable(label.c_str(),
                        source.id == engineering_requirement_source_id)) {
                    engineering_requirement_source_id = source.id;
                    selected_source = engineering.sources.begin() + index;
                }
                if (source.id == engineering_requirement_source_id) {
                    ImGui::SetItemDefaultFocus();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndCombo();
    }
    if (selected_source != engineering.sources.end()) {
        ImGui::TextDisabled("%s", selected_source->locator.c_str());
        host_.studio_mono_text_disabled(selected_source->digest.hex().c_str());
    }

    ImGui::TextDisabled("Current topology binding");
    if (ImGui::BeginChild("Engineering topology choices", ImVec2(0, 96), true)) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(engineering.topology.size()), 20.0F);
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto& binding = engineering.topology[static_cast<std::size_t>(index)];
                const auto source = std::find_if(
                    engineering.sources.begin(), engineering.sources.end(),
                    [&binding](const auto& value) { return value.id == binding.source_id; });
                const bool stale_binding = source == engineering.sources.end() ||
                    binding.source_revision != source->revision;
                if (stale_binding && engineering_requirement_topology_id == binding.id) {
                    engineering_requirement_topology_id.reset();
                }
                const std::string label = "Topology " + std::to_string(binding.id) +
                    " · " + binding.kind + " · part " + std::to_string(binding.part_id) +
                    (stale_binding ? " · stale" : "");
                const std::string binding_id = std::to_string(binding.id);
                ImGui::PushID(binding_id.c_str());
                ImGui::BeginDisabled(stale_binding);
                if (ImGui::Selectable(label.c_str(),
                        engineering_requirement_topology_id == binding.id)) {
                    engineering_requirement_topology_id = binding.id;
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();

    const auto selected_topology = std::find_if(
        engineering.topology.begin(), engineering.topology.end(), [this](const auto& binding) {
            return engineering_requirement_topology_id == binding.id;
        });
    const auto selected_topology_source = selected_topology == engineering.topology.end()
        ? engineering.sources.end()
        : std::find_if(engineering.sources.begin(), engineering.sources.end(),
            [&selected_topology](const auto& source) {
                return source.id == selected_topology->source_id;
            });
    const bool topology_current = selected_topology != engineering.topology.end() &&
        selected_topology_source != engineering.sources.end() &&
        selected_topology->source_revision == selected_topology_source->revision;
    if (topology_current) {
        ImGui::TextDisabled("External CAD identity: %s · source revision %s",
            selected_topology->external_id.c_str(),
            selected_topology->source_revision.c_str());
    } else {
        ImGui::TextDisabled("Choose a current topology binding.");
    }

    const auto requirement_kind_index = [&]() {
        return static_cast<std::size_t>(engineering_requirement_kind);
    };
    const auto kind_preview = supported_kinds[requirement_kind_index()].label;
    if (ImGui::BeginCombo("Requirement kind", kind_preview)) {
        for (std::size_t index = 0U; index < supported_kinds.size(); ++index) {
            const std::string id = std::to_string(index);
            ImGui::PushID(id.c_str());
            if (ImGui::Selectable(supported_kinds[index].label,
                    static_cast<int>(index) == engineering_requirement_kind)) {
                engineering_requirement_kind = static_cast<int>(index);
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const bool angular = supported_kinds[requirement_kind_index()].kind ==
        carto::engineering::RequirementKind::angle;
    if (angular) {
        ImGui::TextDisabled("Unit: degrees (bounded angular profile)");
    } else {
        engineering_requirement_unit = std::clamp(engineering_requirement_unit, 0, 2);
        const auto unit_index = static_cast<std::size_t>(engineering_requirement_unit);
        if (ImGui::BeginCombo("Unit", length_units[unit_index].c_str())) {
            for (std::size_t index = 0U; index < length_units.size(); ++index) {
                if (ImGui::Selectable(length_units[index].c_str(),
                        static_cast<int>(index) == engineering_requirement_unit)) {
                    engineering_requirement_unit = static_cast<int>(index);
                }
            }
            ImGui::EndCombo();
        }
    }
    ImGui::InputDouble("Nominal", &engineering_requirement_nominal, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Plus tolerance", &engineering_requirement_plus, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Minus tolerance", &engineering_requirement_minus, 0.001, 0.01, "%.6g");
    ImGui::InputScalar("Source page", ImGuiDataType_U32, &engineering_requirement_page);
    ImGui::InputText("Source section", engineering_requirement_section.data(),
                     engineering_requirement_section.size());
    ImGui::InputText("Callout", engineering_requirement_callout.data(),
                     engineering_requirement_callout.size());
    ImGui::InputTextMultiline("Original source text",
        engineering_requirement_original_text.data(),
        engineering_requirement_original_text.size(), ImVec2(-1, 50));
    ImGui::InputText("Acceptance rule", engineering_requirement_acceptance.data(),
                     engineering_requirement_acceptance.size());

    const bool positive_nominal = angular ? false :
        supported_kinds[requirement_kind_index()].kind ==
            carto::engineering::RequirementKind::diameter ||
        supported_kinds[requirement_kind_index()].kind ==
            carto::engineering::RequirementKind::radius ||
        supported_kinds[requirement_kind_index()].kind ==
            carto::engineering::RequirementKind::thickness;
    const bool nominal_valid = std::isfinite(engineering_requirement_nominal) &&
        (positive_nominal ? engineering_requirement_nominal > 0.0
                          : engineering_requirement_nominal >= 0.0) &&
        (!angular || engineering_requirement_nominal <= 360.0);
    const bool tolerances_valid = std::isfinite(engineering_requirement_plus) &&
        std::isfinite(engineering_requirement_minus) &&
        engineering_requirement_plus >= 0.0 && engineering_requirement_minus >= 0.0 &&
        (!angular || (engineering_requirement_nominal - engineering_requirement_minus >= 0.0 &&
                      engineering_requirement_nominal + engineering_requirement_plus <= 360.0));
    const auto has_text = [](const auto& value) {
        return std::any_of(value.begin(), value.end(), [](char byte) {
            return byte != '\0' && byte != ' ' && byte != '\t' && byte != '\r' &&
                byte != '\n' && byte != '\v' && byte != '\f';
        });
    };
    const bool fields_valid = engineering_requirement_source_id != 0U && topology_current &&
        has_text(engineering_requirement_original_text) &&
        has_text(engineering_requirement_acceptance) && nominal_valid && tolerances_valid;
    ImGui::BeginDisabled(!fields_valid);
    if (ImGui::Button("Add manual engineering requirement", ImVec2(-1, 30))) {
        carto::application::CreateEngineeringRequirementAction action;
        action.expected_project_revision = snapshot.project_revision;
        action.expected_authoring_revision = engineering.authored_revision;
        action.source_id = engineering_requirement_source_id;
        action.topology_ids = {*engineering_requirement_topology_id};
        action.kind = supported_kinds[requirement_kind_index()].kind;
        action.nominal = engineering_requirement_nominal;
        action.plus = engineering_requirement_plus;
        action.minus = engineering_requirement_minus;
        action.unit = angular ? "degrees" : length_units[
            static_cast<std::size_t>(engineering_requirement_unit)];
        action.source_page = engineering_requirement_page;
        action.source_section = engineering_requirement_section.data();
        action.source_callout = engineering_requirement_callout.data();
        action.original_text = engineering_requirement_original_text.data();
        action.acceptance_rule = engineering_requirement_acceptance.data();
        static_cast<void>(host_.studio_dispatch(action));
    }
    ImGui::EndDisabled();
    if (!fields_valid) {
        ImGui::TextDisabled(
            "Requires a source, current topology, source text, acceptance rule, and valid bounds.");
    }
    if (engineering_review_requirement_id.has_value()) {
        const auto reviewed = std::find_if(
            engineering.requirements.begin(), engineering.requirements.end(),
            [this](const auto& requirement) {
                return requirement.id == *engineering_review_requirement_id;
            });
        if (reviewed != engineering.requirements.end() &&
            reviewed->extraction == "machine-extracted-proposed" && reviewed->enabled) {
            ImGui::SeparatorText("Human review of imported proposal");
            ImGui::TextWrapped(
                "The original source text and source binding stay intact. Corrections update only the normalized requirement fields.");
            ImGui::InputText("Review justification",
                engineering_review_justification.data(),
                engineering_review_justification.size());
            const bool reason_present = has_text(engineering_review_justification);
            ImGui::BeginDisabled(!reason_present);
            if (ImGui::Button("Verify imported values", ImVec2(-1, 28))) {
                carto::application::ReviewEngineeringRequirementAction action;
                action.expected_project_revision = snapshot.project_revision;
                action.expected_authoring_revision = engineering.authored_revision;
                action.requirement_id = reviewed->id;
                action.decision = carto::application::RequirementReviewDecision::verify;
                action.justification = engineering_review_justification.data();
                if (host_.studio_dispatch(action)) {
                    engineering_review_requirement_id.reset();
                    engineering_review_loaded_requirement_id = 0U;
                }
            }
            if (ImGui::Button("Reject proposal", ImVec2(-1, 28))) {
                carto::application::ReviewEngineeringRequirementAction action;
                action.expected_project_revision = snapshot.project_revision;
                action.expected_authoring_revision = engineering.authored_revision;
                action.requirement_id = reviewed->id;
                action.decision = carto::application::RequirementReviewDecision::reject;
                action.justification = engineering_review_justification.data();
                if (host_.studio_dispatch(action)) {
                    engineering_review_requirement_id.reset();
                    engineering_review_loaded_requirement_id = 0U;
                }
            }
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!reason_present || !fields_valid);
            if (ImGui::Button("Correct values and accept", ImVec2(-1, 28))) {
                carto::application::ReviewEngineeringRequirementAction action;
                action.expected_project_revision = snapshot.project_revision;
                action.expected_authoring_revision = engineering.authored_revision;
                action.requirement_id = reviewed->id;
                action.decision = carto::application::RequirementReviewDecision::correct;
                action.corrected_kind = supported_kinds[requirement_kind_index()].kind;
                action.corrected_nominal = engineering_requirement_nominal;
                action.corrected_plus = engineering_requirement_plus;
                action.corrected_minus = engineering_requirement_minus;
                action.corrected_unit = angular ? "degrees" : length_units[
                    static_cast<std::size_t>(engineering_requirement_unit)];
                action.corrected_acceptance_rule =
                    engineering_requirement_acceptance.data();
                action.justification = engineering_review_justification.data();
                if (host_.studio_dispatch(action)) {
                    engineering_review_requirement_id.reset();
                    engineering_review_loaded_requirement_id = 0U;
                }
            }
            ImGui::EndDisabled();
        }
    }
}

void EngineeringStudio::draw_engineering_characteristic_authoring(const UiSnapshot& snapshot) {
    const auto& engineering = snapshot.engineering;
    struct KindOption {
        carto::engineering::InspectionKind kind;
        const char* label;
    };
    static constexpr std::array<KindOption, 11> kind_options{{
        {carto::engineering::InspectionKind::point_measurement, "Point measurement"},
        {carto::engineering::InspectionKind::distance, "Distance"},
        {carto::engineering::InspectionKind::angle, "Angle"},
        {carto::engineering::InspectionKind::diameter, "Diameter"},
        {carto::engineering::InspectionKind::thickness, "Thickness"},
        {carto::engineering::InspectionKind::clearance, "Clearance"},
        {carto::engineering::InspectionKind::surface_scan, "Surface scan"},
        {carto::engineering::InspectionKind::visual_surface_check, "Visual surface check"},
        {carto::engineering::InspectionKind::feature_presence, "Feature presence"},
        {carto::engineering::InspectionKind::datum_capture, "Datum capture"},
        {carto::engineering::InspectionKind::dimensional_feature_check,
            "Dimensional feature check"}}};
    const auto requirement_eligible = [](const auto& requirement) {
        return requirement.enabled && requirement.extraction != "stale" &&
            requirement.extraction != "rejected" &&
            requirement.extraction != "machine-extracted-proposed" &&
            !requirement.topology_ids.empty();
    };
    if (engineering_characteristic_requirement_id != 0U) {
        const auto current = std::find_if(engineering.requirements.begin(),
            engineering.requirements.end(), [this](const auto& requirement) {
                return requirement.id == engineering_characteristic_requirement_id;
            });
        if (current == engineering.requirements.end() || !requirement_eligible(*current)) {
            engineering_characteristic_requirement_id = 0U;
        }
    }

    ImGui::SeparatorText("Inspection characteristics");
    ImGui::TextWrapped(
        "Characteristics translate a verified requirement into an explicit sensor and access "
        "contract. Values here are operator-authored; no sensor capability or runtime result is inferred.");
    if (engineering.characteristics.empty()) {
        ImGui::TextDisabled("No inspection characteristics are authored.");
    } else {
        const bool visible = ImGui::BeginChild(
            "Engineering inspection characteristics", ImVec2(0, 88), true);
        if (visible) {
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(engineering.characteristics.size()), 32.0F);
            while (clipper.Step()) {
                for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                    const auto& characteristic =
                        engineering.characteristics[static_cast<std::size_t>(index)];
                    ImGui::Text("Characteristic %llu · requirement %llu · %s · %s",
                        static_cast<unsigned long long>(characteristic.id),
                        static_cast<unsigned long long>(characteristic.requirement_id),
                        characteristic.kind.c_str(), characteristic.status.c_str());
                }
            }
        }
        ImGui::EndChild();
    }

    const auto selected_requirement = std::find_if(
        engineering.requirements.begin(), engineering.requirements.end(), [this](const auto& value) {
            return value.id == engineering_characteristic_requirement_id &&
                value.enabled && value.extraction != "stale" && value.extraction != "rejected" &&
                value.extraction != "machine-extracted-proposed" && !value.topology_ids.empty();
        });
    const std::string requirement_preview = selected_requirement == engineering.requirements.end()
        ? "Choose a verified requirement"
        : "Requirement " + std::to_string(selected_requirement->id) + " · " +
            selected_requirement->kind + " · " + selected_requirement->extraction;
    if (ImGui::BeginCombo("Requirement for characteristic", requirement_preview.c_str())) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(engineering.requirements.size()), 22.0F);
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto& requirement =
                    engineering.requirements[static_cast<std::size_t>(index)];
                if (!requirement_eligible(requirement)) continue;
                const std::string label = "Requirement " + std::to_string(requirement.id) +
                    " · " + requirement.kind + " · " + requirement.extraction;
                const std::string id = std::to_string(requirement.id);
                ImGui::PushID(id.c_str());
                if (ImGui::Selectable(label.c_str(),
                        engineering_characteristic_requirement_id == requirement.id)) {
                    engineering_characteristic_requirement_id = requirement.id;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndCombo();
    }
    if (selected_requirement == engineering.requirements.end()) {
        ImGui::TextDisabled("Choose a current enabled requirement to continue.");
        return;
    }

    std::vector<const KindOption*> compatible_options;
    const auto model_requirement = std::find_if(
        engineering.requirements.begin(), engineering.requirements.end(),
        [&selected_requirement](const auto& value) {
            return value.id == selected_requirement->id;
        });
    if (model_requirement != engineering.requirements.end()) {
        for (const auto& option : kind_options) {
            if (carto::engineering::inspection_kind_compatible(
                    model_requirement->model_kind, option.kind)) {
                compatible_options.push_back(&option);
            }
        }
    }
    if (compatible_options.empty()) {
        ImGui::TextDisabled(
            "This requirement has no supported characteristic mapping in the current authoring profile.");
        return;
    }
    engineering_characteristic_kind = std::clamp(engineering_characteristic_kind, 0,
        static_cast<int>(compatible_options.size() - 1U));
    const auto* preview_kind = compatible_options[
        static_cast<std::size_t>(engineering_characteristic_kind)];
    if (ImGui::BeginCombo("Inspection kind", preview_kind->label)) {
        for (std::size_t index = 0U; index < compatible_options.size(); ++index) {
            const auto* option = compatible_options[index];
            const std::string id = std::to_string(index);
            ImGui::PushID(id.c_str());
            if (ImGui::Selectable(option->label,
                    static_cast<int>(index) == engineering_characteristic_kind)) {
                engineering_characteristic_kind = static_cast<int>(index);
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const auto* selected_kind = compatible_options[
        static_cast<std::size_t>(engineering_characteristic_kind)];

    ImGui::InputText("Sensor type", engineering_characteristic_sensor.data(),
                     engineering_characteristic_sensor.size());
    ImGui::InputText("Tool center frame", engineering_characteristic_tool_frame.data(),
                     engineering_characteristic_tool_frame.size());
    ImGui::InputDouble("Minimum standoff", &engineering_characteristic_min_standoff,
                       0.001, 0.01, "%.6g");
    ImGui::InputDouble("Maximum standoff", &engineering_characteristic_max_standoff,
                       0.001, 0.01, "%.6g");
    ImGui::InputDouble("Preferred standoff", &engineering_characteristic_preferred_standoff,
                       0.001, 0.01, "%.6g");
    ImGui::InputDouble("Orientation cone degrees", &engineering_characteristic_orientation_cone,
                       1.0, 5.0, "%.6g");
    ImGui::InputDouble("Field of view degrees", &engineering_characteristic_field_of_view,
                       1.0, 5.0, "%.6g");
    ImGui::InputDouble("Minimum sensor clearance", &engineering_characteristic_min_clearance,
                       0.001, 0.01, "%.6g");
    ImGui::Checkbox("Require line of sight", &engineering_characteristic_line_of_sight);
    ImGui::Checkbox("Require contact", &engineering_characteristic_contact);
    ImGui::InputDouble("Measurement duration seconds",
                       &engineering_characteristic_duration, 0.1, 1.0, "%.6g");
    ImGui::InputText("Coverage rule", engineering_characteristic_coverage_kind.data(),
                     engineering_characteristic_coverage_kind.size());
    ImGui::InputDouble("Coverage percent", &engineering_characteristic_coverage_percentage,
                       1.0, 5.0, "%.6g");
    ImGui::InputText("Allowed approach directions (+x,-z)",
                     engineering_characteristic_allowed_direction.data(),
                     engineering_characteristic_allowed_direction.size());
    ImGui::InputText("Forbidden approach directions (+x,-z)",
                     engineering_characteristic_forbidden_direction.data(),
                     engineering_characteristic_forbidden_direction.size());
    ImGui::InputDouble("Minimum approach clearance",
                       &engineering_characteristic_approach_clearance,
                       0.001, 0.01, "%.6g");
    ImGui::Checkbox("Fixture occlusion allowed",
                    &engineering_characteristic_fixture_occlusion);
    ImGui::Checkbox("Robot base reposition permitted",
                    &engineering_characteristic_base_reposition);
    ImGui::InputScalar("Priority", ImGuiDataType_U32,
                       &engineering_characteristic_priority);
    ImGui::TextDisabled(
        "Approach directions use the workcell axes +x, -x, +y, -y, +z, -z. Enter comma-separated values.");

    const auto parse_directions = [](std::string_view input)
        -> std::optional<std::vector<std::string>> {
        std::vector<std::string> result;
        if (input.empty()) return result;
        while (!input.empty()) {
            const std::size_t separator = input.find(',');
            std::string_view item = input.substr(0U, separator);
            while (!item.empty() && std::isspace(static_cast<unsigned char>(item.front()))) {
                item.remove_prefix(1U);
            }
            while (!item.empty() && std::isspace(static_cast<unsigned char>(item.back()))) {
                item.remove_suffix(1U);
            }
            if (item.empty()) return std::nullopt;
            result.emplace_back(item);
            if (separator == std::string_view::npos) break;
            input.remove_prefix(separator + 1U);
            if (input.empty()) return std::nullopt;
        }
        return result;
    };
    const auto allowed_directions = parse_directions(
        engineering_characteristic_allowed_direction.data());
    const auto forbidden_directions = parse_directions(
        engineering_characteristic_forbidden_direction.data());
    carto::engineering::SensorConstraint sensor{
        engineering_characteristic_sensor.data(),
        engineering_characteristic_tool_frame.data(),
        engineering_characteristic_min_standoff,
        engineering_characteristic_max_standoff,
        engineering_characteristic_preferred_standoff,
        engineering_characteristic_orientation_cone,
        engineering_characteristic_field_of_view,
        engineering_characteristic_min_clearance,
        engineering_characteristic_line_of_sight,
        engineering_characteristic_contact,
        engineering_characteristic_duration};
    carto::engineering::CoverageConstraint coverage{
        engineering_characteristic_coverage_kind.data(),
        engineering_characteristic_coverage_percentage};
    carto::engineering::AccessConstraint access;
    if (allowed_directions.has_value()) {
        access.allowed_approach_directions = *allowed_directions;
    }
    if (forbidden_directions.has_value()) {
        access.forbidden_approach_directions = *forbidden_directions;
    }
    access.minimum_approach_clearance = engineering_characteristic_approach_clearance;
    access.fixture_occlusion_allowed = engineering_characteristic_fixture_occlusion;
    access.robot_base_reposition_permitted = engineering_characteristic_base_reposition;
    const auto has_text = [](std::string_view value) {
        return std::any_of(value.begin(), value.end(), [](unsigned char byte) {
            return !std::isspace(byte);
        });
    };
    const bool fields_valid = has_text(sensor.sensor_type) &&
        has_text(sensor.tool_center_frame) && has_text(coverage.kind) &&
        allowed_directions.has_value() && !allowed_directions->empty() &&
        forbidden_directions.has_value() && sensor.validate() && coverage.validate() &&
        access.validate() &&
        (sensor.contact_required || sensor.max_standoff > 0.0);
    ImGui::BeginDisabled(!fields_valid);
    if (ImGui::Button("Add inspection characteristic", ImVec2(-1, 30))) {
        carto::application::CreateEngineeringCharacteristicAction action;
        action.expected_project_revision = snapshot.project_revision;
        action.expected_authoring_revision = engineering.authored_revision;
        action.requirement_id = selected_requirement->id;
        action.kind = selected_kind->kind;
        action.sensor = std::move(sensor);
        action.coverage = std::move(coverage);
        action.access = std::move(access);
        action.priority = engineering_characteristic_priority;
        static_cast<void>(host_.studio_dispatch(action));
    }
    ImGui::EndDisabled();
    if (!fields_valid) {
        ImGui::TextDisabled(
            "Complete sensor, coverage, allowed approach, and physically valid standoff fields.");
    }
}

void EngineeringStudio::draw_engineering_path_review(const UiSnapshot& snapshot) {
    const auto& path = snapshot.engineering.path;
    ImGui::SeparatorText("Stored inspection path samples");
    if (ImGui::Button("Import VANTA path result…", ImVec2(-1, 30))) {
        import_engineering_path_result();
    }
    if (!path.has_value()) {
        ImGui::TextDisabled("No path result is stored in this project.");
        return;
    }
    ImGui::Text("Path %llu · %s · %zu samples · basis revision %llu",
        static_cast<unsigned long long>(path->id), path->status.c_str(),
        path->samples.size(),
        static_cast<unsigned long long>(path->basis_revision.value()));
    if (path->vanta_receipt.has_value()) {
        const auto& receipt = *path->vanta_receipt;
        ImGui::TextWrapped("Provider %s · version %s · run %s · reported status %s",
            receipt.provider_identity.c_str(), receipt.provider_version.c_str(),
            receipt.run_id.c_str(),
            carto::engineering::derived_product_status_name(receipt.reported_status));
        ImGui::TextWrapped("Request publication %s · request authoring %s · result %s",
            receipt.publication_digest.hex().c_str(),
            receipt.authoring_digest.hex().c_str(), receipt.result_digest.hex().c_str());
        ImGui::TextWrapped(
            "The result digest and current request binding were checked. Provider identity "
            "and execution are not authenticated; all imported path values remain unverified.");
    }
    ImGui::TextWrapped(
        "Stored path data is shown as received. This panel does not calculate reachability, "
        "collision, clearance, or execution feasibility.");
    ImGui::SeparatorText("Tool pose projection · workcell X/Z");
    ImGui::TextDisabled(
        "Shows frame markers and keep-out envelopes only; workcell meshes and feasibility checks are omitted.");
    const auto projection = carto::ui::project_engineering_path_xz(
        *path, snapshot.engineering.workcell.has_value()
            ? &*snapshot.engineering.workcell : nullptr);
    if (!projection) {
        ImGui::TextColored(color(snapshot.colors.semantic_error),
            "Path projection unavailable: %s", projection.error().message.c_str());
    } else if (projection.value().points.empty()) {
        ImGui::TextDisabled("The stored path has no pose samples to project.");
    } else {
        const bool projection_visible = ImGui::BeginChild(
            "Engineering path pose projection", ImVec2(0, 190), true,
            ImGuiWindowFlags_NoScrollbar);
        if (projection_visible) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 extent = ImGui::GetContentRegionAvail();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const auto color_with_alpha = [](carto::ui::UiColor token, float alpha) {
                auto value = color(token);
                value.w *= alpha;
                return ImGui::ColorConvertFloat4ToU32(value);
            };
            draw->AddRectFilled(origin, origin + extent,
                color_with_alpha(snapshot.colors.canvas_0, 1.0F));
            draw->AddRect(origin, origin + extent,
                color_with_alpha(snapshot.colors.border_soft, 0.9F));
            const float inset = 18.0F;
            const float drawable_width = std::max(1.0F, extent.x - inset * 2.0F);
            const float drawable_height = std::max(1.0F, extent.y - inset * 2.0F);
            const double range_x = std::max(
                projection.value().maximum_x - projection.value().minimum_x, 1.0e-9);
            const double range_z = std::max(
                projection.value().maximum_z - projection.value().minimum_z, 1.0e-9);
            const double scale = std::min(
                static_cast<double>(drawable_width) / range_x,
                static_cast<double>(drawable_height) / range_z);
            const double center_x = projection.value().minimum_x + range_x * 0.5;
            const double center_z = projection.value().minimum_z + range_z * 0.5;
            const ImVec2 center{origin.x + extent.x * 0.5F,
                origin.y + extent.y * 0.5F};
            const auto project_point = [&](double x, double z) {
                return ImVec2(
                    center.x + static_cast<float>((x - center_x) * scale),
                    center.y - static_cast<float>((z - center_z) * scale));
            };
            for (const auto& keep_out : projection.value().keep_outs) {
                const auto minimum = project_point(
                    keep_out.minimum_x, keep_out.maximum_z);
                const auto maximum = project_point(
                    keep_out.maximum_x, keep_out.minimum_z);
                draw->AddRect(minimum, maximum,
                    color_with_alpha(snapshot.colors.semantic_warning, 0.85F),
                    0.0F, ImDrawFlags_None, 1.5F);
                const std::string label = keep_out.kind + " envelope · " +
                    std::to_string(keep_out.id);
                draw->AddText(minimum + ImVec2(3.0F, 2.0F),
                    color_with_alpha(snapshot.colors.semantic_warning, 0.95F),
                    label.c_str());
            }
            std::vector<ImVec2> screen_points;
            screen_points.reserve(projection.value().points.size());
            for (const auto& point : projection.value().points) {
                screen_points.push_back(project_point(point.position.x, point.position.z));
            }
            const auto line_token = path->status == "stale"
                ? snapshot.colors.semantic_warning
                : path->status == "rejected"
                    ? snapshot.colors.semantic_error
                    : snapshot.colors.accent_primary;
            if (screen_points.size() > 1U) {
                draw->AddPolyline(screen_points.data(),
                    static_cast<int>(screen_points.size()),
                    color_with_alpha(line_token, 0.95F), ImDrawFlags_None, 2.0F);
            }
            for (std::size_t index = 0U; index < screen_points.size(); ++index) {
                const float radius = (index == 0U || index + 1U == screen_points.size())
                    ? 4.0F : 2.5F;
                draw->AddCircleFilled(screen_points[index], radius,
                    color_with_alpha(snapshot.colors.accent_secondary, 1.0F));
                const auto target_id = projection.value().points[index].target_id;
                const auto previous_target_id = index == 0U
                    ? std::optional<std::uint64_t>{}
                    : projection.value().points[index - 1U].target_id;
                if (target_id.has_value() && target_id != previous_target_id) {
                    const std::string label = "T" + std::to_string(*target_id);
                    draw->AddText(screen_points[index] + ImVec2(5.0F, 2.0F),
                        color_with_alpha(snapshot.colors.text_primary, 1.0F),
                        label.c_str());
                }
            }
            for (const auto& marker : projection.value().workcell_markers) {
                const auto screen = project_point(marker.position.x, marker.position.z);
                const auto marker_color = marker.reference_frame
                    ? snapshot.colors.accent_secondary
                    : snapshot.colors.text_secondary;
                draw->AddLine(screen + ImVec2(-5.0F, 0.0F),
                    screen + ImVec2(5.0F, 0.0F),
                    color_with_alpha(marker_color, 0.95F), 1.5F);
                draw->AddLine(screen + ImVec2(0.0F, -5.0F),
                    screen + ImVec2(0.0F, 5.0F),
                    color_with_alpha(marker_color, 0.95F), 1.5F);
                const std::string label = marker.name.empty()
                    ? marker.kind : marker.name;
                draw->AddText(screen + ImVec2(6.0F, 5.0F),
                    color_with_alpha(snapshot.colors.text_secondary, 0.95F),
                    label.c_str());
            }
            draw->AddText(origin + ImVec2(inset, inset),
                color_with_alpha(snapshot.colors.text_secondary, 0.95F), "Z ↑");
            draw->AddText(origin + ImVec2(inset, extent.y - inset - 14.0F),
                color_with_alpha(snapshot.colors.text_secondary, 0.95F), "X →");
            draw->AddText(screen_points.front() + ImVec2(6.0F, -7.0F),
                color_with_alpha(snapshot.colors.text_primary, 1.0F), "Start");
            if (screen_points.size() > 1U) {
                draw->AddText(screen_points.back() + ImVec2(6.0F, -7.0F),
                    color_with_alpha(snapshot.colors.text_primary, 1.0F), "End");
            }
            if (projection.value().omitted_sample_count > 0U) {
                ImGui::Dummy(ImVec2(0.0F, std::max(0.0F, extent.y - 32.0F)));
                ImGui::TextDisabled("Plot decimated for display; %zu samples omitted.",
                    projection.value().omitted_sample_count);
            }
        }
        ImGui::EndChild();
    }
    const bool samples_visible = ImGui::BeginChild(
        "Engineering stored path samples", ImVec2(0, 112), true,
        ImGuiWindowFlags_HorizontalScrollbar);
    if (samples_visible) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(path->samples.size()), 24.0F);
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto& sample = path->samples[static_cast<std::size_t>(index)];
                std::string target_status = "unbound";
                if (sample.target_id.has_value()) {
                    const auto target = std::find_if(snapshot.engineering.targets.begin(),
                        snapshot.engineering.targets.end(), [&sample](const auto& candidate) {
                            return candidate.id == *sample.target_id;
                        });
                    target_status = target == snapshot.engineering.targets.end()
                        ? "missing" : target->status;
                }
                ImGui::Text("Sample %u · u %.4f · %s · target %s · reported clearance %.5g",
                    sample.sequence, sample.normalized, sample.status.c_str(),
                    target_status.c_str(), sample.clearance);
                const std::string target_id_text = sample.target_id.has_value()
                    ? std::to_string(*sample.target_id) : "none";
                ImGui::SetItemTooltip(
                    "Target: %s\nRecorded tool pose: (%+.7g, %+.7g, %+.7g)\n"
                    "Rotation: (%+.7g, %+.7g, %+.7g, %+.7g)",
                    target_id_text.c_str(),
                    sample.tool_pose.translation.x, sample.tool_pose.translation.y,
                    sample.tool_pose.translation.z, sample.tool_pose.rotation.x,
                    sample.tool_pose.rotation.y, sample.tool_pose.rotation.z,
                    sample.tool_pose.rotation.w);
            }
        }
    }
    ImGui::EndChild();
}

void EngineeringStudio::draw_engineering_workcell_authoring(const UiSnapshot& snapshot) {
    const auto& engineering = snapshot.engineering;
    ImGui::SeparatorText("Static workcell authoring");
    if (!engineering.workcell.has_value()) {
        ImGui::TextDisabled("Import an engineering authoring record with a workcell before editing static context.");
        return;
    }
    const auto& workcell = *engineering.workcell;
    ImGui::Text("Workcell %llu · revision %s",
        static_cast<unsigned long long>(workcell.id), workcell.revision.c_str());
    ImGui::TextDisabled("Robot %s · source %s · tool %s · sensor %s",
        workcell.robot_model_identity.c_str(), workcell.robot_source_identity.c_str(),
        workcell.active_tool_frame.c_str(), workcell.sensor_identity.c_str());
    ImGui::TextWrapped(
        "Edit an existing static entity, reference frame, or keep-out with an operator revision and reason. "
        "Cartographer does not validate robot reachability, collision, or calibration.");

    ImGui::SeparatorText("Add box keep-out");
    ImGui::TextDisabled(
        "Creates a human-authored axis-aligned box in workcell coordinates. Dimensions are full extents; this record does not certify collision safety.");
    ImGui::InputText("Keep-out purpose", engineering_workcell_new_keep_out_purpose.data(),
        engineering_workcell_new_keep_out_purpose.size());
    ImGui::InputDouble("Keep-out center X", &engineering_workcell_new_keep_out_x, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Keep-out center Y", &engineering_workcell_new_keep_out_y, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Keep-out center Z", &engineering_workcell_new_keep_out_z, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Keep-out extent X", &engineering_workcell_new_keep_out_dimension_x, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Keep-out extent Y", &engineering_workcell_new_keep_out_dimension_y, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Keep-out extent Z", &engineering_workcell_new_keep_out_dimension_z, 0.001, 0.01, "%.6g");
    ImGui::InputText("New workcell revision for keep-out",
        engineering_workcell_new_keep_out_revision.data(),
        engineering_workcell_new_keep_out_revision.size());
    ImGui::InputText("Keep-out authoring reason",
        engineering_workcell_new_keep_out_justification.data(),
        engineering_workcell_new_keep_out_justification.size());
    const std::string_view keep_out_purpose(engineering_workcell_new_keep_out_purpose.data());
    const std::string_view keep_out_revision(engineering_workcell_new_keep_out_revision.data());
    const std::string_view keep_out_reason(engineering_workcell_new_keep_out_justification.data());
    const bool keep_out_reason_present = std::any_of(
        keep_out_reason.begin(), keep_out_reason.end(), [](unsigned char byte) {
            return !std::isspace(byte);
        });
    const bool keep_out_geometry_valid = std::isfinite(engineering_workcell_new_keep_out_x) &&
        std::isfinite(engineering_workcell_new_keep_out_y) &&
        std::isfinite(engineering_workcell_new_keep_out_z) &&
        std::isfinite(engineering_workcell_new_keep_out_dimension_x) &&
        std::isfinite(engineering_workcell_new_keep_out_dimension_y) &&
        std::isfinite(engineering_workcell_new_keep_out_dimension_z) &&
        engineering_workcell_new_keep_out_dimension_x > 0.0 &&
        engineering_workcell_new_keep_out_dimension_y > 0.0 &&
        engineering_workcell_new_keep_out_dimension_z > 0.0;
    const bool keep_out_fields_valid = !keep_out_purpose.empty() && keep_out_reason_present &&
        !keep_out_revision.empty() && keep_out_revision != workcell.revision &&
        keep_out_geometry_valid;
    ImGui::BeginDisabled(!keep_out_fields_valid);
    if (ImGui::Button("Add box keep-out as new workcell revision", ImVec2(-1, 30))) {
        carto::application::CreateEngineeringKeepOutAction action;
        action.expected_project_revision = snapshot.project_revision;
        action.expected_authoring_revision = engineering.authored_revision;
        action.expected_workcell_revision = workcell.revision;
        action.new_workcell_revision = std::string(keep_out_revision);
        action.purpose = std::string(keep_out_purpose);
        action.center = {engineering_workcell_new_keep_out_x,
            engineering_workcell_new_keep_out_y, engineering_workcell_new_keep_out_z};
        action.dimensions = {engineering_workcell_new_keep_out_dimension_x,
            engineering_workcell_new_keep_out_dimension_y,
            engineering_workcell_new_keep_out_dimension_z};
        action.justification = std::string(keep_out_reason);
        if (host_.studio_dispatch(action)) {
            const std::string suggested_revision = action.new_workcell_revision + ".1";
            engineering_workcell_new_keep_out_revision.fill('\0');
            std::copy_n(suggested_revision.begin(),
                std::min(suggested_revision.size(),
                    engineering_workcell_new_keep_out_revision.size() - 1U),
                engineering_workcell_new_keep_out_revision.begin());
            engineering_workcell_new_keep_out_purpose.fill('\0');
            engineering_workcell_new_keep_out_justification.fill('\0');
        }
    }
    ImGui::EndDisabled();
    if (!keep_out_fields_valid) {
        ImGui::TextDisabled(
            "Requires a purpose, positive finite dimensions, a new revision label, and a reason.");
    }

    ImGui::SeparatorText("Add reference frame");
    ImGui::TextDisabled(
        "Creates a human-authored reference frame in workcell coordinates. It records a pose and provenance; it does not verify calibration.");
    ImGui::InputText("Reference frame name", engineering_workcell_new_frame_name.data(),
        engineering_workcell_new_frame_name.size());
    ImGui::InputDouble("Frame position X", &engineering_workcell_new_frame_position_x, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Frame position Y", &engineering_workcell_new_frame_position_y, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Frame position Z", &engineering_workcell_new_frame_position_z, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Frame quaternion X", &engineering_workcell_new_frame_rotation_x, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Frame quaternion Y", &engineering_workcell_new_frame_rotation_y, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Frame quaternion Z", &engineering_workcell_new_frame_rotation_z, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Frame quaternion W", &engineering_workcell_new_frame_rotation_w, 0.01, 0.1, "%.6g");
    ImGui::InputText("New workcell revision for frame",
        engineering_workcell_new_frame_revision.data(),
        engineering_workcell_new_frame_revision.size());
    ImGui::InputText("Reference frame authoring reason",
        engineering_workcell_new_frame_justification.data(),
        engineering_workcell_new_frame_justification.size());
    const std::string_view frame_name(engineering_workcell_new_frame_name.data());
    const std::string_view frame_revision(engineering_workcell_new_frame_revision.data());
    const std::string_view frame_reason(engineering_workcell_new_frame_justification.data());
    const bool frame_reason_present = std::any_of(
        frame_reason.begin(), frame_reason.end(), [](unsigned char byte) {
            return !std::isspace(byte);
        });
    const carto::core::Transform frame_transform{
        {engineering_workcell_new_frame_position_x,
         engineering_workcell_new_frame_position_y,
         engineering_workcell_new_frame_position_z},
        {engineering_workcell_new_frame_rotation_x,
         engineering_workcell_new_frame_rotation_y,
         engineering_workcell_new_frame_rotation_z,
         engineering_workcell_new_frame_rotation_w},
        {1.0, 1.0, 1.0}};
    const bool frame_fields_valid = !frame_name.empty() && frame_reason_present &&
        !frame_revision.empty() && frame_revision != workcell.revision &&
        frame_transform.finite() && frame_transform.rotation.normalizable();
    ImGui::BeginDisabled(!frame_fields_valid);
    if (ImGui::Button("Add reference frame as new workcell revision", ImVec2(-1, 30))) {
        carto::application::CreateEngineeringWorkcellFrameAction action;
        action.expected_project_revision = snapshot.project_revision;
        action.expected_authoring_revision = engineering.authored_revision;
        action.expected_workcell_revision = workcell.revision;
        action.new_workcell_revision = std::string(frame_revision);
        action.name = std::string(frame_name);
        action.transform = frame_transform;
        action.justification = std::string(frame_reason);
        if (host_.studio_dispatch(action)) {
            const std::string suggested_revision = action.new_workcell_revision + ".1";
            engineering_workcell_new_frame_revision.fill('\0');
            std::copy_n(suggested_revision.begin(),
                std::min(suggested_revision.size(),
                    engineering_workcell_new_frame_revision.size() - 1U),
                engineering_workcell_new_frame_revision.begin());
            engineering_workcell_new_frame_name.fill('\0');
            engineering_workcell_new_frame_justification.fill('\0');
        }
    }
    ImGui::EndDisabled();
    if (!frame_fields_valid) {
        ImGui::TextDisabled(
            "Requires a name, finite normalizable pose, new revision label, and reason.");
    }

    const auto selected_entity = [&]() {
        return std::find_if(workcell.entities.begin(), workcell.entities.end(), [this](const auto& value) {
            return !engineering_workcell_selection_is_keep_out &&
                value.id == engineering_workcell_selection_id;
        });
    };
    const auto selected_frame = [&]() {
        return std::find_if(workcell.entities.begin(), workcell.entities.end(), [this](const auto& value) {
            return engineering_workcell_selection_id == value.id && value.reference_frame;
        });
    };
    const auto selected_keep_out = [&]() {
        return std::find_if(workcell.keep_outs.begin(), workcell.keep_outs.end(), [this](const auto& value) {
            return engineering_workcell_selection_is_keep_out &&
                value.id == engineering_workcell_selection_id;
        });
    };
    const auto entity_exists = std::any_of(workcell.entities.begin(), workcell.entities.end(), [this](const auto& value) {
        return !engineering_workcell_selection_is_keep_out &&
            value.id == engineering_workcell_selection_id;
    });
    const auto keep_out_exists = std::any_of(workcell.keep_outs.begin(), workcell.keep_outs.end(), [this](const auto& value) {
        return engineering_workcell_selection_is_keep_out &&
            value.id == engineering_workcell_selection_id;
    });
    if (engineering_workcell_selection_id != 0U && !entity_exists && !keep_out_exists) {
        engineering_workcell_selection_id = 0U;
    }
    const auto load_selection = [this, &workcell](
        std::uint64_t id, bool keep_out, const carto::core::Transform& transform,
        const carto::core::Vec3d& dimensions) {
        engineering_workcell_selection_id = id;
        engineering_workcell_selection_is_keep_out = keep_out;
        engineering_workcell_position_x = transform.translation.x;
        engineering_workcell_position_y = transform.translation.y;
        engineering_workcell_position_z = transform.translation.z;
        engineering_workcell_rotation_x = transform.rotation.x;
        engineering_workcell_rotation_y = transform.rotation.y;
        engineering_workcell_rotation_z = transform.rotation.z;
        engineering_workcell_rotation_w = transform.rotation.w;
        engineering_workcell_dimension_x = dimensions.x;
        engineering_workcell_dimension_y = dimensions.y;
        engineering_workcell_dimension_z = dimensions.z;
        engineering_workcell_new_revision.fill('\0');
        const std::string suggested_revision = workcell.revision + ".1";
        std::copy_n(suggested_revision.begin(),
            std::min(suggested_revision.size(), engineering_workcell_new_revision.size() - 1U),
            engineering_workcell_new_revision.begin());
        engineering_workcell_justification.fill('\0');
    };

    std::string entity_preview = "Choose an entity or frame";
    const auto entity = selected_entity();
    if (entity != workcell.entities.end()) {
        entity_preview = entity->name + " · " + entity->kind + " · " +
            std::to_string(entity->id);
    }
    if (ImGui::BeginCombo("Workcell entity or frame", entity_preview.c_str())) {
        for (const auto& candidate : workcell.entities) {
            const std::string label = candidate.name + " · " + candidate.kind + " · " +
                std::to_string(candidate.id);
            const std::string id = "workcell-entity-" + std::to_string(candidate.id);
            ImGui::PushID(id.c_str());
            if (ImGui::Selectable(label.c_str(),
                    !engineering_workcell_selection_is_keep_out &&
                        engineering_workcell_selection_id == candidate.id)) {
                load_selection(candidate.id, false, candidate.transform, {1.0, 1.0, 1.0});
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    std::string keep_out_preview = "Choose a keep-out region";
    const auto keep_out = selected_keep_out();
    if (keep_out != workcell.keep_outs.end()) {
        keep_out_preview = keep_out->purpose + " · " + keep_out->kind + " · " +
            std::to_string(keep_out->id);
    }
    if (ImGui::BeginCombo("Keep-out region", keep_out_preview.c_str())) {
        for (const auto& candidate : workcell.keep_outs) {
            const std::string label = candidate.purpose + " · " + candidate.kind + " · " +
                std::to_string(candidate.id);
            const std::string id = "workcell-keepout-" + std::to_string(candidate.id);
            ImGui::PushID(id.c_str());
            if (ImGui::Selectable(label.c_str(),
                    engineering_workcell_selection_is_keep_out &&
                        engineering_workcell_selection_id == candidate.id)) {
                load_selection(candidate.id, true, candidate.transform, candidate.dimensions);
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    const auto current_entity = selected_entity();
    const auto current_frame = selected_frame();
    const auto current_keep_out = selected_keep_out();
    const bool selection_valid = current_entity != workcell.entities.end() ||
        current_frame != workcell.entities.end() ||
        current_keep_out != workcell.keep_outs.end();
    if (!selection_valid) {
        ImGui::TextDisabled("Choose an existing workcell item to edit.");
        return;
    }
    const std::string_view source = current_keep_out != workcell.keep_outs.end()
        ? std::string_view(current_keep_out->source)
        : std::string_view(current_frame != workcell.entities.end()
            ? current_frame->source : current_entity->source);
    ImGui::TextDisabled("Recorded source locator: %.*s",
        static_cast<int>(source.size()), source.data());
    ImGui::InputDouble("Workcell position X", &engineering_workcell_position_x, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Workcell position Y", &engineering_workcell_position_y, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Workcell position Z", &engineering_workcell_position_z, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Workcell quaternion X", &engineering_workcell_rotation_x, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Workcell quaternion Y", &engineering_workcell_rotation_y, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Workcell quaternion Z", &engineering_workcell_rotation_z, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Workcell quaternion W", &engineering_workcell_rotation_w, 0.01, 0.1, "%.6g");
    if (current_keep_out != workcell.keep_outs.end()) {
        ImGui::InputDouble("Keep-out dimension X", &engineering_workcell_dimension_x, 0.001, 0.01, "%.6g");
        ImGui::InputDouble("Keep-out dimension Y", &engineering_workcell_dimension_y, 0.001, 0.01, "%.6g");
        ImGui::InputDouble("Keep-out dimension Z", &engineering_workcell_dimension_z, 0.001, 0.01, "%.6g");
    }
    ImGui::InputText("New workcell revision", engineering_workcell_new_revision.data(),
        engineering_workcell_new_revision.size());
    ImGui::InputTextMultiline("Workcell edit reason",
        engineering_workcell_justification.data(), engineering_workcell_justification.size(),
        ImVec2(-1, 52));

    const carto::core::Transform transform{
        {engineering_workcell_position_x, engineering_workcell_position_y,
         engineering_workcell_position_z},
        {engineering_workcell_rotation_x, engineering_workcell_rotation_y,
         engineering_workcell_rotation_z, engineering_workcell_rotation_w},
        {1.0, 1.0, 1.0}};
    const std::string_view justification(engineering_workcell_justification.data());
    const bool reason_present = std::any_of(
        justification.begin(), justification.end(), [](unsigned char byte) {
            return !std::isspace(byte);
        });
    const std::string_view new_revision(engineering_workcell_new_revision.data());
    const bool revision_changed = !new_revision.empty() &&
        new_revision != workcell.revision;
    const bool dimensions_valid = current_keep_out == workcell.keep_outs.end() ||
        (std::isfinite(engineering_workcell_dimension_x) && engineering_workcell_dimension_x > 0.0 &&
         std::isfinite(engineering_workcell_dimension_y) && engineering_workcell_dimension_y > 0.0 &&
         std::isfinite(engineering_workcell_dimension_z) && engineering_workcell_dimension_z > 0.0);
    const bool fields_valid = transform.finite() && revision_changed && reason_present &&
        dimensions_valid;
    ImGui::BeginDisabled(!fields_valid);
    if (ImGui::Button("Save workcell revision", ImVec2(-1, 30))) {
        carto::application::UpdateEngineeringWorkcellAction action;
        action.expected_project_revision = snapshot.project_revision;
        action.expected_authoring_revision = engineering.authored_revision;
        action.expected_workcell_revision = workcell.revision;
        action.new_workcell_revision = std::string(new_revision);
        if (current_keep_out != workcell.keep_outs.end()) {
            action.keep_out_id = current_keep_out->id;
            action.dimensions = {engineering_workcell_dimension_x,
                engineering_workcell_dimension_y, engineering_workcell_dimension_z};
        } else {
            action.entity_id = current_frame != workcell.entities.end()
                ? current_frame->id : current_entity->id;
        }
        action.transform = transform;
        action.justification = std::string(justification);
        if (host_.studio_dispatch(action)) {
            engineering_workcell_selection_id = 0U;
        }
    }
    ImGui::EndDisabled();
    if (!fields_valid) {
        ImGui::TextDisabled("Requires a normalizable finite pose, a new revision label, and a reason.");
    }
    if (!workcell.revision_history.empty()) {
        const auto& last_change = workcell.revision_history.back();
        ImGui::TextDisabled("Last change: %s → %s · %s %llu",
            last_change.previous_revision.c_str(), last_change.revision.c_str(),
            last_change.subject_kind.c_str(),
            static_cast<unsigned long long>(last_change.subject_id));
        ImGui::SetItemTooltip("%s", last_change.justification.c_str());
    }
}

void EngineeringStudio::draw_engineering_target_authoring(const UiSnapshot& snapshot) {
    const auto& engineering = snapshot.engineering;
    if (engineering_target_characteristic_id != 0U &&
        std::none_of(engineering.characteristics.begin(), engineering.characteristics.end(),
            [this](const auto& characteristic) {
                return characteristic.id == engineering_target_characteristic_id &&
                    characteristic.status == "authored";
            })) {
        engineering_target_characteristic_id = 0U;
        engineering_target_topology_id = 0U;
    }

    ImGui::SeparatorText("Proposed inspection targets");
    ImGui::TextWrapped(
        "Enter a target pose in the workcell frame and explain its basis. New targets remain proposed "
        "until a human accepts or rejects them; Cartographer does not check reachability or collision.");
    if (!engineering.workcell_present) {
        ImGui::TextDisabled("An authored workcell is required before target poses can be authored.");
        return;
    }
    const auto selected_characteristic = std::find_if(
        engineering.characteristics.begin(), engineering.characteristics.end(),
        [this](const auto& characteristic) {
            return characteristic.id == engineering_target_characteristic_id &&
                characteristic.status == "authored";
        });
    const std::string characteristic_preview =
        selected_characteristic == engineering.characteristics.end()
            ? "Choose an authored characteristic"
            : "Characteristic " + std::to_string(selected_characteristic->id) +
                " · " + selected_characteristic->kind + " · sensor " +
                selected_characteristic->sensor_type;
    if (ImGui::BeginCombo("Characteristic for target", characteristic_preview.c_str())) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(engineering.characteristics.size()), 22.0F);
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto& characteristic =
                    engineering.characteristics[static_cast<std::size_t>(index)];
                if (characteristic.status != "authored") continue;
                const std::string label = "Characteristic " +
                    std::to_string(characteristic.id) + " · " + characteristic.kind +
                    " · requirement " + std::to_string(characteristic.requirement_id);
                const std::string id = std::to_string(characteristic.id);
                ImGui::PushID(id.c_str());
                if (ImGui::Selectable(label.c_str(),
                        engineering_target_characteristic_id == characteristic.id)) {
                    engineering_target_characteristic_id = characteristic.id;
                    engineering_target_topology_id = 0U;
                    engineering_target_standoff = characteristic.preferred_standoff;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndCombo();
    }
    if (selected_characteristic == engineering.characteristics.end()) {
        ImGui::TextDisabled("Choose a current characteristic to continue.");
        return;
    }
    ImGui::TextDisabled("Sensor standoff bounds %.6g to %.6g",
        selected_characteristic->min_standoff, selected_characteristic->max_standoff);

    const auto topology_is_current = [&engineering](std::uint64_t topology_id) {
        const auto binding = std::find_if(engineering.topology.begin(),
            engineering.topology.end(), [topology_id](const auto& candidate) {
                return candidate.id == topology_id;
            });
        if (binding == engineering.topology.end()) return false;
        const auto source = std::find_if(engineering.sources.begin(),
            engineering.sources.end(), [&binding](const auto& candidate) {
                return candidate.id == binding->source_id;
            });
        return source != engineering.sources.end() &&
            source->revision == binding->source_revision;
    };
    if (engineering_target_topology_id != 0U &&
        (std::find(selected_characteristic->topology_ids.begin(),
            selected_characteristic->topology_ids.end(), engineering_target_topology_id) ==
                selected_characteristic->topology_ids.end() ||
         !topology_is_current(engineering_target_topology_id))) {
        engineering_target_topology_id = 0U;
    }
    const auto selected_topology = std::find_if(
        selected_characteristic->topology_ids.begin(),
        selected_characteristic->topology_ids.end(), [this](std::uint64_t id) {
            return id == engineering_target_topology_id;
        });
    std::string topology_preview = "Choose characteristic topology";
    if (selected_topology != selected_characteristic->topology_ids.end()) {
        const auto binding = std::find_if(engineering.topology.begin(),
            engineering.topology.end(), [&selected_topology](const auto& candidate) {
                return candidate.id == *selected_topology;
            });
        if (binding != engineering.topology.end()) {
            topology_preview = "Topology " + std::to_string(binding->id) + " · " +
                binding->kind + " · " + binding->external_id;
        }
    }
    if (ImGui::BeginCombo("Target topology", topology_preview.c_str())) {
        for (const auto topology_id : selected_characteristic->topology_ids) {
            const auto binding = std::find_if(engineering.topology.begin(),
                engineering.topology.end(), [topology_id](const auto& candidate) {
                    return candidate.id == topology_id;
                });
            if (binding == engineering.topology.end() || !topology_is_current(topology_id)) {
                continue;
            }
            const std::string label = "Topology " + std::to_string(binding->id) +
                " · " + binding->kind + " · " + binding->external_id;
            const std::string id = std::to_string(binding->id);
            ImGui::PushID(id.c_str());
            if (ImGui::Selectable(label.c_str(),
                    engineering_target_topology_id == binding->id)) {
                engineering_target_topology_id = binding->id;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    ImGui::InputDouble("Target position X", &engineering_target_position_x, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Target position Y", &engineering_target_position_y, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Target position Z", &engineering_target_position_z, 0.001, 0.01, "%.6g");
    ImGui::InputDouble("Target quaternion X", &engineering_target_rotation_x, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Target quaternion Y", &engineering_target_rotation_y, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Target quaternion Z", &engineering_target_rotation_z, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Target quaternion W", &engineering_target_rotation_w, 0.01, 0.1, "%.6g");
    ImGui::InputDouble("Target standoff", &engineering_target_standoff, 0.001, 0.01, "%.6g");
    ImGui::InputTextMultiline("Target justification",
        engineering_target_justification.data(), engineering_target_justification.size(),
        ImVec2(-1, 56));
    ImGui::TextDisabled("Pose frame: workcell. Rotation is normalized when recorded.");

    const carto::core::Transform pose{
        {engineering_target_position_x, engineering_target_position_y,
         engineering_target_position_z},
        {engineering_target_rotation_x, engineering_target_rotation_y,
         engineering_target_rotation_z, engineering_target_rotation_w},
        {1.0, 1.0, 1.0}};
    const std::string_view justification(engineering_target_justification.data());
    const bool justification_present = std::any_of(
        justification.begin(), justification.end(), [](unsigned char byte) {
            return !std::isspace(byte);
        });
    const bool fields_valid = engineering_target_topology_id != 0U &&
        topology_is_current(engineering_target_topology_id) && pose.finite() &&
        (selected_characteristic->contact_required ||
            engineering_target_standoff > 0.0) &&
        std::isfinite(engineering_target_standoff) &&
        engineering_target_standoff >= selected_characteristic->min_standoff &&
        engineering_target_standoff <= selected_characteristic->max_standoff &&
        justification_present;
    ImGui::BeginDisabled(!fields_valid);
    if (ImGui::Button("Add proposed inspection target", ImVec2(-1, 30))) {
        carto::application::CreateEngineeringTargetAction action;
        action.expected_project_revision = snapshot.project_revision;
        action.expected_authoring_revision = engineering.authored_revision;
        action.characteristic_id = selected_characteristic->id;
        action.source_topology_id = engineering_target_topology_id;
        action.sensor_pose = pose;
        action.standoff = engineering_target_standoff;
        action.pose_frame = "workcell";
        action.justification = engineering_target_justification.data();
        static_cast<void>(host_.studio_dispatch(action));
    }
    ImGui::EndDisabled();
    if (!fields_valid) {
        ImGui::TextDisabled(
            "Requires current topology, a finite pose, positive non-contact standoff within bounds, and a justification.");
    }
}

void EngineeringStudio::draw_instrument(const UiSnapshot& snapshot, bool& open) {
    if (!host_.studio_begin_instrument(snapshot, carto::ui::WorkbenchInstrument::references,
                          "Engineering", open, ImVec2(250, 90),
                          ImVec2(500, 680), snapshot.colors.accent_primary)) return;
    ImGui::TextDisabled("DV012 authoring boundary");
    ImGui::TextWrapped(
        "Engineering records stay authoritative in the project. Source evidence and exact "
        "topology bindings remain visible while requirements, inspection constraints, and target decisions are authored as separate records.");
    ImGui::Separator();
    if (ImGui::Button("Inspect STEP/AP242 header (read-only)...", ImVec2(-1, 28))) {
        probe_engineering_step();
    }
    ImGui::TextDisabled(
        "The current public build checks only the bounded header; it does not import CAD geometry.");
    ImGui::Separator();
    if (!snapshot.engineering.present) {
        ImGui::TextDisabled("No engineering authoring is loaded.");
        if (ImGui::Button("Import authoring document...", ImVec2(-1, 30))) {
            import_engineering_authoring();
        }
        if (ImGui::Button("Load DV012 demo fixture", ImVec2(-1, 30))) {
            static_cast<void>(host_.studio_dispatch(
                carto::application::ImportEngineeringFixtureAction{}));
        }
    } else {
        const auto& engineering = snapshot.engineering;
        ImGui::Text("Sources %zu  ·  Parts %zu  ·  Occurrences %zu",
                    engineering.source_count, engineering.part_count,
                    engineering.occurrence_count);
        ImGui::Text("Topology %zu  ·  BOM %zu  ·  Requirements %zu",
                    engineering.topology_count, engineering.bom_count,
                    engineering.requirement_count);
        ImGui::Text("Characteristics %zu  ·  Targets %zu",
                    engineering.characteristic_count, engineering.target_count);
        ImGui::Text("Derived products %zu  ·  %s",
                    engineering.derived_product_count,
                    engineering.workcell_present ? "Workcell bound" : "Workcell missing");
        draw_engineering_path_review(snapshot);
        ImGui::SeparatorText("BOM source reconciliation");
        if (engineering.bom.empty()) {
            ImGui::TextDisabled("No BOM rows are present.");
        } else {
            const bool bom_visible = ImGui::BeginChild(
                "Engineering BOM reconciliation", ImVec2(0, 136), true);
            if (bom_visible) {
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(engineering.bom.size()), 52.0F);
                while (clipper.Step()) {
                    for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                        const auto& line = engineering.bom[static_cast<std::size_t>(index)];
                        const std::string line_id = std::to_string(line.id);
                        ImGui::PushID(line_id.c_str());
                        ImGui::Text("%s · %s rev %s · material %s · %.4g %s · source %llu",
                            line.reconciliation.c_str(), line.part_number.c_str(),
                            line.revision.c_str(),
                            line.material.empty() ? "(unspecified)" : line.material.c_str(),
                            line.quantity, line.unit.c_str(),
                            static_cast<unsigned long long>(line.source_id));
                        if (line.mapped_part_id.has_value()) {
                            if (line.assembly_quantity.has_value()) {
                                ImGui::TextDisabled(
                                    "Assembly part %llu · rev %s · material %s · quantity %.4g",
                                    static_cast<unsigned long long>(*line.mapped_part_id),
                                    line.mapped_revision.c_str(), line.mapped_material.c_str(),
                                    *line.assembly_quantity);
                            } else {
                                ImGui::TextDisabled(
                                    "Assembly part %llu · rev %s · material %s · quantity unresolved",
                                    static_cast<unsigned long long>(*line.mapped_part_id),
                                    line.mapped_revision.c_str(), line.mapped_material.c_str());
                            }
                        } else {
                            ImGui::TextDisabled("No unique assembly part mapping.");
                        }
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndChild();
        }
        if (ImGui::Button("Import BOM CSV...", ImVec2(-1, 28))) {
            import_engineering_bom_csv();
        }
        if (ImGui::Button("Import structured requirement CSV...", ImVec2(-1, 28))) {
            import_engineering_requirement_csv();
        }
        ImGui::TextDisabled(
            "Imported requirement rows stay proposals until reviewed and justified by a person.");
        if (ImGui::Button("Attach drawing evidence...", ImVec2(-1, 28))) {
            attach_engineering_evidence(carto::engineering::SourceKind::drawing);
        }
        if (ImGui::Button("Attach specification evidence...", ImVec2(-1, 28))) {
            attach_engineering_evidence(carto::engineering::SourceKind::specification);
        }
        ImGui::SeparatorText("Inspection target review");
        if (engineering.targets.empty()) {
            ImGui::TextDisabled("No inspection targets are authored.");
        } else {
            const bool targets_visible = ImGui::BeginChild(
                "Engineering inspection targets", ImVec2(0, 170), true);
            if (targets_visible) {
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(engineering.targets.size()), 72.0F);
                while (clipper.Step()) {
                    for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                        const auto& target = engineering.targets[static_cast<std::size_t>(index)];
                        const std::string target_id = std::to_string(target.id);
                        ImGui::PushID(target_id.c_str());
                        ImGui::Text("Target %llu · %s",
                            static_cast<unsigned long long>(target.id), target.status.c_str());
                        ImGui::TextDisabled("Characteristic %llu · topology %llu · %.4g standoff · %s",
                            static_cast<unsigned long long>(target.characteristic_id),
                            static_cast<unsigned long long>(target.source_topology_id),
                            target.standoff,
                            target.human_authored ? "human-authored" :
                                target.generation_basis.c_str());
                        ImGui::SetItemTooltip("Pose: (%+.6g, %+.6g, %+.6g) in workcell frame\nBasis: %s",
                            target.pose_translation.x, target.pose_translation.y,
                            target.pose_translation.z, target.generation_basis.c_str());
                        if (target.status == "proposed") {
                            if (ImGui::SmallButton("Accept target")) {
                                static_cast<void>(host_.studio_dispatch(
                                    carto::application::ReviewEngineeringTargetAction{
                                        snapshot.project_revision,
                                        engineering.authored_revision,
                                        target.id,
                                        carto::engineering::TargetStatus::accepted}));
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Reject target")) {
                                static_cast<void>(host_.studio_dispatch(
                                    carto::application::ReviewEngineeringTargetAction{
                                        snapshot.project_revision,
                                        engineering.authored_revision,
                                        target.id,
                                        carto::engineering::TargetStatus::rejected}));
                            }
                        }
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndChild();
        }
        if (!engineering.digest.is_zero()) {
            host_.studio_mono_text_disabled(("Authoring " + engineering.digest.hex()).c_str());
        }
        if (ImGui::BeginChild("Engineering source records", ImVec2(0, 92), true)) {
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(engineering.sources.size()), 70.0F);
            while (clipper.Step()) {
                for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                    const auto& source = engineering.sources[static_cast<std::size_t>(index)];
                    const std::string source_id = std::to_string(source.id);
                    ImGui::PushID(source_id.c_str());
                    ImGui::Text("Source %s · %s", source_id.c_str(), source.kind.c_str());
                    ImGui::TextDisabled("%s · revision %s", source.locator.c_str(),
                                        source.revision.c_str());
                    host_.studio_mono_text_disabled(source.digest.hex().c_str());
                    if (ImGui::SmallButton("Record changed source...")) {
                        engineering_source_update_id = source.id;
                        engineering_source_revision.fill('\0');
                        engineering_source_digest.fill('\0');
                    }
                    ImGui::PopID();
                }
            }
        }
        ImGui::EndChild();
        if (engineering_source_update_id.has_value()) {
            ImGui::InputText("New source revision", engineering_source_revision.data(),
                             engineering_source_revision.size());
            ImGui::InputText("New source SHA-256", engineering_source_digest.data(),
                             engineering_source_digest.size());
            if (ImGui::Button("Record drift and stale dependent evidence")) {
                record_engineering_source_change();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Cancel source update")) {
                engineering_source_update_id.reset();
                engineering_source_revision.fill('\0');
                engineering_source_digest.fill('\0');
            }
        }
        draw_engineering_requirement_authoring(snapshot);
        draw_engineering_characteristic_authoring(snapshot);
        draw_engineering_workcell_authoring(snapshot);
        draw_engineering_target_authoring(snapshot);
        if (engineering.stale) {
            ImGui::TextColored(color(snapshot.colors.semantic_error),
                "Source drift is recorded; import reconciled authoring to restore admission.");
        }
        const ImVec4 status_color = engineering.consumer_admissible
            ? color(snapshot.colors.semantic_success)
            : engineering.publication_ready
                ? color(snapshot.colors.semantic_warning)
                : color(snapshot.colors.semantic_error);
        ImGui::TextColored(status_color, "%s", engineering.status.c_str());
        ImGui::Spacing();
        if (ImGui::Button("Import replacement authoring...", ImVec2(-1, 30))) {
            import_engineering_authoring();
        }
        if (ImGui::Button("Export authoring document...", ImVec2(-1, 30))) {
            export_engineering_authoring();
        }
        ImGui::BeginDisabled(!engineering.publication_ready || engineering.stale);
        if (ImGui::Button("Publish .carto-inspection...", ImVec2(-1, 30))) {
            publish_engineering_package();
        }
        ImGui::EndDisabled();
        if (ImGui::Button("Replace with DV012 demo fixture", ImVec2(-1, 30))) {
            if (host_.studio_dispatch(carto::application::ImportEngineeringFixtureAction{})) {
                engineering_source_update_id.reset();
                engineering_source_revision.fill('\0');
                engineering_source_digest.fill('\0');
            }
        }
    }
    if (!host_.studio_feedback_message().empty()) {
        ImGui::Separator();
        host_.studio_draw_action_feedback(snapshot);
    }
    host_.studio_end_instrument(carto::ui::WorkbenchInstrument::references, open);
}
} // namespace carto::studio
