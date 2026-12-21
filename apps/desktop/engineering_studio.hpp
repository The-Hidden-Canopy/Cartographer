#pragma once

// The Engineering studio: inspection requirements, characteristics, targets,
// workcells and path review. It owns its own authoring drafts and reaches the
// shell only through StudioHost, so it compiles as its own translation unit.

#include "studio_host.hpp"

#include <carto/assets/blob_store.hpp>
#include <carto/ui/ui.hpp>

#include <array>
#include <cstdint>
#include <optional>

namespace carto::studio {

class EngineeringStudio final {
public:
    explicit EngineeringStudio(StudioHost& host) noexcept : host_(host) {}
    EngineeringStudio(const EngineeringStudio&) = delete;
    EngineeringStudio& operator=(const EngineeringStudio&) = delete;

    // Draws the Engineering instrument; `open` is the shell's instrument toggle.
    void draw_instrument(const carto::ui::UiSnapshot& snapshot, bool& open);

private:
    using UiSnapshot = carto::ui::UiSnapshot;

    StudioHost& host_;

    std::optional<std::uint64_t> engineering_source_update_id;
    std::array<char, 129> engineering_source_revision{};
    std::array<char, 65> engineering_source_digest{};
    std::optional<carto::assets::Sha256Digest> engineering_form_digest;
    std::uint64_t engineering_requirement_source_id = 0U;
    std::optional<std::uint64_t> engineering_requirement_topology_id;
    std::optional<std::uint64_t> engineering_review_requirement_id;
    std::uint64_t engineering_review_loaded_requirement_id = 0U;
    std::array<char, 513> engineering_review_justification{};
    int engineering_requirement_kind = 0;
    int engineering_requirement_unit = 0;
    double engineering_requirement_nominal = 12.5;
    double engineering_requirement_plus = 0.05;
    double engineering_requirement_minus = 0.05;
    std::uint32_t engineering_requirement_page = 0U;
    std::array<char, 129> engineering_requirement_section{};
    std::array<char, 129> engineering_requirement_callout{};
    std::array<char, 1025> engineering_requirement_original_text{};
    std::array<char, 513> engineering_requirement_acceptance{};
    std::uint64_t engineering_characteristic_requirement_id = 0U;
    int engineering_characteristic_kind = 0;
    std::array<char, 129> engineering_characteristic_sensor{};
    std::array<char, 129> engineering_characteristic_tool_frame{};
    double engineering_characteristic_min_standoff = 0.0;
    double engineering_characteristic_max_standoff = 0.0;
    double engineering_characteristic_preferred_standoff = 0.0;
    double engineering_characteristic_orientation_cone = 0.0;
    double engineering_characteristic_field_of_view = 0.0;
    double engineering_characteristic_min_clearance = 0.0;
    bool engineering_characteristic_line_of_sight = false;
    bool engineering_characteristic_contact = false;
    double engineering_characteristic_duration = 0.0;
    std::array<char, 129> engineering_characteristic_coverage_kind{};
    double engineering_characteristic_coverage_percentage = 0.0;
    std::array<char, 129> engineering_characteristic_allowed_direction{};
    std::array<char, 129> engineering_characteristic_forbidden_direction{};
    double engineering_characteristic_approach_clearance = 0.0;
    bool engineering_characteristic_fixture_occlusion = false;
    bool engineering_characteristic_base_reposition = false;
    std::uint32_t engineering_characteristic_priority = 0U;
    std::uint64_t engineering_target_characteristic_id = 0U;
    std::uint64_t engineering_target_topology_id = 0U;
    double engineering_target_position_x = 0.0;
    double engineering_target_position_y = 0.0;
    double engineering_target_position_z = 0.0;
    double engineering_target_rotation_x = 0.0;
    double engineering_target_rotation_y = 0.0;
    double engineering_target_rotation_z = 0.0;
    double engineering_target_rotation_w = 1.0;
    double engineering_target_standoff = 0.0;
    std::array<char, 1025> engineering_target_justification{};
    std::uint64_t engineering_workcell_selection_id = 0U;
    bool engineering_workcell_selection_is_keep_out = false;
    double engineering_workcell_position_x = 0.0;
    double engineering_workcell_position_y = 0.0;
    double engineering_workcell_position_z = 0.0;
    double engineering_workcell_rotation_x = 0.0;
    double engineering_workcell_rotation_y = 0.0;
    double engineering_workcell_rotation_z = 0.0;
    double engineering_workcell_rotation_w = 1.0;
    double engineering_workcell_dimension_x = 1.0;
    double engineering_workcell_dimension_y = 1.0;
    double engineering_workcell_dimension_z = 1.0;
    std::array<char, 129> engineering_workcell_new_revision{};
    std::array<char, 1025> engineering_workcell_justification{};
    double engineering_workcell_new_keep_out_x = 0.0;
    double engineering_workcell_new_keep_out_y = 0.0;
    double engineering_workcell_new_keep_out_z = 0.0;
    double engineering_workcell_new_keep_out_dimension_x = 1.0;
    double engineering_workcell_new_keep_out_dimension_y = 1.0;
    double engineering_workcell_new_keep_out_dimension_z = 1.0;
    std::array<char, 257> engineering_workcell_new_keep_out_purpose{};
    std::array<char, 129> engineering_workcell_new_keep_out_revision{};
    std::array<char, 1025> engineering_workcell_new_keep_out_justification{};
    double engineering_workcell_new_frame_position_x = 0.0;
    double engineering_workcell_new_frame_position_y = 0.0;
    double engineering_workcell_new_frame_position_z = 0.0;
    double engineering_workcell_new_frame_rotation_x = 0.0;
    double engineering_workcell_new_frame_rotation_y = 0.0;
    double engineering_workcell_new_frame_rotation_z = 0.0;
    double engineering_workcell_new_frame_rotation_w = 1.0;
    std::array<char, 257> engineering_workcell_new_frame_name{};
    std::array<char, 129> engineering_workcell_new_frame_revision{};
    std::array<char, 1025> engineering_workcell_new_frame_justification{};

    void publish_engineering_package();
    void import_engineering_path_result();
    void import_engineering_authoring();
    void probe_engineering_step();
    void import_engineering_bom_csv();
    void import_engineering_requirement_csv();
    void attach_engineering_evidence(carto::engineering::SourceKind kind);
    void export_engineering_authoring();
    void record_engineering_source_change();
    void draw_engineering_requirement_authoring(const UiSnapshot& snapshot);
    void draw_engineering_characteristic_authoring(const UiSnapshot& snapshot);
    void draw_engineering_path_review(const UiSnapshot& snapshot);
    void draw_engineering_workcell_authoring(const UiSnapshot& snapshot);
    void draw_engineering_target_authoring(const UiSnapshot& snapshot);
};

} // namespace carto::studio
