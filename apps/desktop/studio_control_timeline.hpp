#pragma once

#include <carto/ui/ui.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace carto::studio {

class ControlTimeline final {
public:
    template <class ReadWorkspace>
    void draw(ui::UiController& ui, const ui::UiSnapshot& snapshot, ReadWorkspace&& read_workspace) {
        if (workspace_ && (generation_ != snapshot.project_generation || revision_ != snapshot.project_revision)) {
            clear();
            message_ = "Project changed. Load the current control workspace.";
        }
        ImGui::BeginDisabled(!snapshot.project_path);
        if (ImGui::Button("Load control workspace")) load(ui, snapshot);
        ImGui::EndDisabled();
        if (!workspace_) {
            if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
            if (snapshot.project_path) draw_adoption(ui, snapshot, read_workspace);
            else ImGui::TextDisabled("Open a saved project to use its control workspace.");
            return;
        }

        const auto& bundle = workspace_->source.bundles().begin()->second;
        const auto& tracks = bundle.control_axis_tracks;
        ImGui::Text("%s | %u ticks per second", workspace_->rig_identity.c_str(), timebase_);
        bool tick_changed = ImGui::InputScalar("Exact tick", ImGuiDataType_S64, &tick_);
        constexpr std::int64_t slider_limit = 1'000'000'000;
        if (first_ < last_ && first_ >= -slider_limit && last_ <= slider_limit) {
            auto scrub_tick = std::clamp(tick_, first_, last_);
            if (ImGui::SliderScalar("Scrub authored ticks", ImGuiDataType_S64, &scrub_tick, &first_, &last_)) {
                tick_ = scrub_tick;
                tick_changed = true;
            }
        }
        tick_changed |= draw_dope_sheet(tracks);
        if (tick_changed) {
            review_.reset();
            message_.clear();
            move_tick_ = next_tick(tick_);
            evaluate(ui);
        }
        if (selected_track_ < tracks.size()) draw_step_curve(tracks[selected_track_]);
        if (pose_) {
            ImGui::Text("Evaluated authored pose | %s", pose_->mode == pose::IkFkMode::fk ? "FK" : "IK");
            ImGui::SameLine();
            ImGui::Checkbox("Side view", &side_view_);
            draw_pose(bundle.graph);
        } else if (!evaluation_error_.empty()) {
            ImGui::TextWrapped("%s", evaluation_error_.c_str());
        }

        ImGui::BeginDisabled(!pose_ || tick_ <= 0);
        if (ImGui::Button("Review FK to IK keys")) {
            show_review(ui.review_ik_fk_key(workspace_->rig_identity, character_, {tick_, timebase_}, generation_, revision_));
        }
        ImGui::EndDisabled();
        const bool at_terminal_group = pose_ && pose_->mode == pose::IkFkMode::ik && tick_ > 0 &&
            std::all_of(tracks.begin(), tracks.end(), [this](const auto& track) {
                return track.curve.keys.size() >= 2U && track.curve.keys.back().time.tick == tick_;
            });
        if (at_terminal_group && ImGui::TreeNode("Edit final FK to IK group")) {
            if (ImGui::InputScalar("Destination tick", ImGuiDataType_S64, &move_tick_) &&
                review_ && review_->change() == application::IkFkKeyChange::move) review_.reset();
            ImGui::BeginDisabled(move_tick_ == tick_ || move_tick_ <= 0);
            if (ImGui::Button("Review move")) {
                show_review(ui.review_ik_fk_key_edit(workspace_->rig_identity, character_, {tick_, timebase_},
                    character::RationalTime{move_tick_, timebase_}, generation_, revision_));
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Review removal")) {
                show_review(ui.review_ik_fk_key_edit(workspace_->rig_identity, character_, {tick_, timebase_},
                    std::nullopt, generation_, revision_));
            }
            ImGui::TreePop();
        }
        if (review_) {
            if (review_->change() == application::IkFkKeyChange::remove) {
                ImGui::Text("Remove seven keys at tick %lld", static_cast<long long>(review_->source_tick().tick));
                ImGui::TextDisabled("The preceding FK pose will hold from that tick.");
            } else if (review_->change() == application::IkFkKeyChange::move) {
                ImGui::Text("Move seven keys from tick %lld to %lld", static_cast<long long>(review_->source_tick().tick),
                    static_cast<long long>(review_->tick().tick));
            }
            if (review_->change() != application::IkFkKeyChange::remove) {
                ImGui::Text("Tick %lld | Matched position error %.6g", static_cast<long long>(review_->tick().tick),
                    review_->proposal().decoded_position_jump);
            }
            ImGui::InputText("Justification", justification_.data(), justification_.size());
            ImGui::BeginDisabled(justification_.front() == '\0');
            const bool apply = ImGui::Button("Accept reviewed key change");
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Discard key review")) {
                review_.reset();
            } else if (apply) {
                const auto reviewed_tick = review_->tick().tick;
                const auto admitted = ui.accept_ik_fk_key(*review_, justification_.data());
                if (admitted) {
                    load(ui, ui.snapshot(), reviewed_tick);
                    if (workspace_) message_ = "Key change accepted into project history. Save the project to retain it.";
                } else {
                    message_ = admitted.error().message;
                }
            }
        }
        if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
    }

private:
    static std::int64_t next_tick(std::int64_t tick) noexcept {
        return tick < std::numeric_limits<std::int64_t>::max() ? tick + 1 : tick;
    }

    void show_review(core::Result<application::IkFkKeyReview> result) {
        review_.reset();
        if (result) {
            review_.emplace(std::move(result.value()));
            justification_.fill('\0');
            message_.clear();
        } else {
            message_ = result.error().message;
        }
    }

    struct AdoptionDraft {
        std::uint64_t generation = 0U;
        core::Revision revision;
        std::string rig;
        core::Revision rig_revision;
        assets::Sha256Digest rig_digest;
        assets::Sha256Digest workspace_digest;
        std::string bytes;
    };

    template <class ReadWorkspace>
    void draw_adoption(ui::UiController& ui, const ui::UiSnapshot& snapshot, ReadWorkspace& read_workspace) {
        if (!ImGui::TreeNode("Adopt a detached control workspace")) return;
        if (adoption_ && (adoption_->generation != snapshot.project_generation || adoption_->revision != snapshot.project_revision)) {
            adoption_.reset();
            message_ = "The project changed. Choose the workspace again.";
        }
        if (ImGui::InputText("Accepted rig identity", adoption_rig_.data(), adoption_rig_.size())) adoption_.reset();
        ImGui::BeginDisabled(adoption_rig_.front() == '\0');
        if (ImGui::Button("Choose workspace file")) {
            const auto rig = ui.accepted_autorig(adoption_rig_.data(), snapshot.project_generation, snapshot.project_revision);
            if (!rig) {
                message_ = rig.error().message;
            } else {
                auto input = read_workspace();
                if (!input) message_ = input.error().message;
                else if (input.value()) {
                    adoption_.reset();
                    auto& bytes = *input.value();
                    const auto decoded = workspace::CharacterSourceStore::deserialize(bytes);
                    if (!decoded || decoded.value().serialize() != bytes || decoded.value().bundles().size() != 1U ||
                        decoded.value().bundles().begin()->second.control_axis_tracks.size() != 7U) {
                        message_ = "Choose a canonical workspace with one character and seven authored control tracks.";
                    } else {
                        const auto digest = decoded.value().canonical_digest();
                        if (!digest) message_ = digest.error().message;
                        else {
                            adoption_ = AdoptionDraft{snapshot.project_generation, snapshot.project_revision, adoption_rig_.data(),
                                rig.value().record_revision, rig.value().record_digest, digest.value(), std::move(bytes)};
                            justification_.fill('\0');
                            message_.clear();
                        }
                    }
                }
            }
        }
        ImGui::EndDisabled();
        if (adoption_) {
            ImGui::TextWrapped("Selected workspace %s", adoption_->workspace_digest.hex().c_str());
            ImGui::InputText("Adoption justification", justification_.data(), justification_.size());
            ImGui::BeginDisabled(justification_.front() == '\0');
            const bool apply = ImGui::Button("Adopt reviewed workspace");
            ImGui::EndDisabled();
            if (apply) {
                const auto& draft = *adoption_;
                const auto admitted = ui.adopt_control_workspace({draft.generation, draft.revision, draft.rig,
                    draft.rig_revision, draft.rig_digest, draft.bytes, justification_.data()});
                if (admitted) {
                    load(ui, ui.snapshot());
                    if (workspace_) message_ = "Workspace adopted into project history. Save the project to retain it.";
                } else {
                    message_ = admitted.error().message;
                }
            }
        }
        ImGui::TreePop();
    }

    void clear() {
        workspace_.reset();
        review_.reset();
        pose_.reset();
        adoption_.reset();
        evaluation_error_.clear();
        message_.clear();
        selected_track_ = 0U;
    }

    void load(ui::UiController& ui, const ui::UiSnapshot& snapshot, std::optional<std::int64_t> keep_tick = {}) {
        clear();
        auto result = ui.control_workspace_source(snapshot.project_generation, snapshot.project_revision);
        if (!result) {
            message_ = result.error().message;
            return;
        }
        const auto& bundles = result.value().source.bundles();
        if (bundles.size() != 1U || bundles.begin()->second.control_axis_tracks.size() != 7U) {
            message_ = "The timeline requires one adopted character with target, pole and mode tracks.";
            return;
        }
        const auto& tracks = bundles.begin()->second.control_axis_tracks;
        timebase_ = tracks.front().curve.timebase_ticks_per_second;
        if (std::any_of(tracks.begin(), tracks.end(), [this](const auto& track) {
                return track.curve.keys.empty() || track.curve.timebase_ticks_per_second != timebase_;
            })) {
            message_ = "The control tracks need a common authored timebase and at least one key each.";
            return;
        }
        first_ = tracks.front().curve.keys.front().time.tick;
        last_ = first_;
        auto first_common = first_;
        for (const auto& track : tracks) {
            first_ = std::min(first_, track.curve.keys.front().time.tick);
            first_common = std::max(first_common, track.curve.keys.front().time.tick);
            last_ = std::max(last_, track.curve.keys.back().time.tick);
        }
        tick_ = keep_tick.value_or(first_common);
        move_tick_ = next_tick(tick_);
        character_ = bundles.begin()->first;
        generation_ = snapshot.project_generation;
        revision_ = snapshot.project_revision;
        workspace_.emplace(std::move(result.value()));
        evaluate(ui);
    }

    void evaluate(ui::UiController& ui) {
        pose_.reset();
        evaluation_error_.clear();
        auto result = ui.evaluate_control_workspace_pose(workspace_->rig_identity, character_, {tick_, timebase_}, generation_, revision_);
        if (!result) evaluation_error_ = result.error().message;
        else if (result.value().workspace_digest != workspace_->digest) evaluation_error_ = "Control workspace changed during evaluation.";
        else pose_.emplace(std::move(result.value()));
    }

    float tick_fraction(std::int64_t value) const {
        if (value <= first_) return 0.0F;
        if (value >= last_) return 1.0F;
        // Unsigned differences stay exact even when an authored range spans
        // the signed endpoints. The ratio is used only for screen positions.
        const auto distance = static_cast<std::uint64_t>(value) - static_cast<std::uint64_t>(first_);
        const auto extent = static_cast<std::uint64_t>(last_) - static_cast<std::uint64_t>(first_);
        return static_cast<float>(static_cast<double>(distance) / static_cast<double>(extent));
    }

    bool draw_dope_sheet(const std::vector<workspace::ControlAxisTrack>& tracks) {
        bool changed = false;
        if (!ImGui::BeginTable("Control dope sheet", 3, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg)) return false;
        ImGui::TableSetupColumn("Control", ImGuiTableColumnFlags_WidthFixed, 90.0F);
        ImGui::TableSetupColumn("Authored keys", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, 76.0F);
        ImGui::TableHeadersRow();
        for (std::size_t index = 0; index < tracks.size(); ++index) {
            const auto& track = tracks[index];
            ImGui::PushID(static_cast<int>(index));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto title = std::to_string(track.control.value) + " / " + std::to_string(track.axis);
            if (ImGui::Selectable(title.c_str(), selected_track_ == index)) selected_track_ = index;

            ImGui::TableNextColumn();
            const auto top = ImGui::GetCursorScreenPos();
            const auto width = std::max(8.0F, ImGui::GetContentRegionAvail().x);
            const auto height = ImGui::GetTextLineHeight();
            const bool choose = ImGui::InvisibleButton("Keys", {width, height});
            const auto key_x = [&](std::int64_t tick) { return top.x + 3.0F + tick_fraction(tick) * (width - 6.0F); };
            auto* draw = ImGui::GetWindowDrawList();
            const auto ruler_x = key_x(tick_);
            draw->AddLine({ruler_x, top.y}, {ruler_x, top.y + height}, ImGui::GetColorU32(ImGuiCol_SeparatorActive));
            const float mouse_x = ImGui::GetIO().MousePos.x;
            const motion::CurveKey* nearest = nullptr;
            float distance = width + 1.0F;
            float last_marker = top.x - 3.0F;
            for (const auto& key : track.curve.keys) {
                const auto x = key_x(key.time.tick);
                if (x - last_marker >= 3.0F) {
                    draw->AddCircleFilled({x, top.y + height * 0.5F}, 2.5F, ImGui::GetColorU32(ImGuiCol_Text));
                    last_marker = x;
                }
                const auto candidate = std::abs(x - mouse_x);
                if (choose && candidate < distance) {
                    nearest = &key;
                    distance = candidate;
                }
            }
            if (nearest) {
                changed |= tick_ != nearest->time.tick;
                tick_ = nearest->time.tick;
                selected_track_ = index;
            }
            ImGui::TableNextColumn();
            if (tick_ >= track.curve.keys.front().time.tick) {
                const auto sampled = track.curve.sample({tick_, timebase_});
                if (sampled) ImGui::Text("%.6g", sampled.value());
                else ImGui::TextDisabled("Unavailable");
            } else {
                ImGui::TextDisabled("No key yet");
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
        return changed;
    }

    void draw_step_curve(const workspace::ControlAxisTrack& track) const {
        if (!ImGui::TreeNode("Selected control curve")) return;
        const auto& keys = track.curve.keys;
        const auto [minimum, maximum] = std::minmax_element(keys.begin(), keys.end(),
            [](const auto& left, const auto& right) { return left.value < right.value; });
        const auto top = ImGui::GetCursorScreenPos();
        const auto width = std::max(8.0F, ImGui::GetContentRegionAvail().x);
        constexpr float height = 62.0F;
        ImGui::Dummy({width, height});
        auto* draw = ImGui::GetWindowDrawList();
        const auto paint = ImGui::GetColorU32(ImGuiCol_PlotLines);
        const auto x_at = [&](std::int64_t tick) { return top.x + 3.0F + tick_fraction(tick) * (width - 6.0F); };
        const auto y_at = [&](double value) {
            const auto span = maximum->value * 0.5 - minimum->value * 0.5;
            const auto fraction = span > 0.0 ? (value * 0.5 - minimum->value * 0.5) / span : 0.5;
            return top.y + 3.0F + (1.0F - static_cast<float>(fraction)) * (height - 6.0F);
        };
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const auto from = x_at(keys[i].time.tick);
            const auto to = x_at(i + 1U < keys.size() ? keys[i + 1U].time.tick : last_);
            const auto y = y_at(keys[i].value);
            draw->AddLine({from, y}, {to, y}, paint, 1.5F);
            draw->AddCircleFilled({from, y}, 2.5F, paint);
            if (i + 1U < keys.size()) draw->AddLine({to, y}, {to, y_at(keys[i + 1U].value)}, paint, 1.5F);
        }
        ImGui::TreePop();
    }

    void draw_pose(const kinematic::KinematicGraph& graph) const {
        const auto& joints = pose_->pose.world;
        if (joints.empty()) return;
        const auto horizontal = [this](const core::Vec3d& point) { return side_view_ ? point.z : point.x; };
        const auto middle = joints.begin()->second.translation;
        double extent = 0.0;
        for (const auto& entry : joints) {
            const auto position = entry.second.translation - middle;
            extent = std::max({extent, std::abs(horizontal(position)), std::abs(position.y)});
        }
        if (!std::isfinite(extent)) return;
        const auto top = ImGui::GetCursorScreenPos();
        const auto width = std::max(8.0F, ImGui::GetContentRegionAvail().x);
        constexpr float height = 92.0F;
        ImGui::Dummy({width, height});
        const auto screen = [&](const core::Vec3d& point) {
            const auto offset = point - middle;
            const auto scale = std::min(width, height) * 0.41F;
            return ImVec2{top.x + width * 0.5F + (extent > 0.0 ? static_cast<float>(horizontal(offset) / extent) * scale : 0.0F),
                          top.y + height * 0.5F - (extent > 0.0 ? static_cast<float>(offset.y / extent) * scale : 0.0F)};
        };
        auto* draw = ImGui::GetWindowDrawList();
        for (const auto& [id, node] : graph.nodes()) {
            const auto joint = joints.find(id);
            if (joint == joints.end()) continue;
            const auto point = screen(joint->second.translation);
            if (node.parent) {
                const auto parent = joints.find(*node.parent);
                if (parent != joints.end())
                    draw->AddLine(screen(parent->second.translation), point, ImGui::GetColorU32(ImGuiCol_PlotLines), 2.0F);
            }
            draw->AddCircleFilled(point, 3.0F, ImGui::GetColorU32(ImGuiCol_Text));
        }
    }

    std::optional<application::ControlWorkspaceView> workspace_;
    std::optional<application::ControlWorkspacePoseView> pose_;
    std::optional<application::IkFkKeyReview> review_;
    std::optional<AdoptionDraft> adoption_;
    std::array<char, 129> adoption_rig_{};
    std::array<char, 512> justification_{};
    character::CharacterId character_;
    std::uint64_t generation_ = 0U;
    core::Revision revision_;
    std::uint32_t timebase_ = 0U;
    std::int64_t first_ = 0;
    std::int64_t last_ = 0;
    std::int64_t tick_ = 0;
    std::int64_t move_tick_ = 0;
    std::size_t selected_track_ = 0U;
    bool side_view_ = false;
    std::string evaluation_error_;
    std::string message_;
};

} // namespace carto::studio
