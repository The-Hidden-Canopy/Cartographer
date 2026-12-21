#pragma once

// The narrow boundary between the desktop shell and an individual studio.
// A studio owns its own drafts and drawing code; everything it needs from the
// shell (the UI controller, actions, file dialogs, feedback and the instrument
// frame) goes through this interface, so a studio can live in its own
// translation unit instead of inside the shell's state.

#include "studio_file_dialog.hpp"

#include <carto/application/application.hpp>
#include <carto/ui/ui.hpp>

#include <imgui.h>

#include <filesystem>
#include <optional>
#include <string>

namespace carto::studio {

class StudioHost {
public:
    [[nodiscard]] virtual carto::ui::UiController& studio_ui() = 0;
    virtual bool studio_dispatch(const carto::application::ApplicationAction& action) = 0;
    [[nodiscard]] virtual std::optional<std::filesystem::path> studio_choose_file(
        bool save, FileDialogKind kind) = 0;
    // The shell's one-line feedback, shown under the toolbar.
    [[nodiscard]] virtual std::string& studio_feedback_message() = 0;
    [[nodiscard]] virtual bool& studio_feedback_error() = 0;
    virtual void studio_mark_custom_workbench() = 0;
    // Shared presentation the shell already styles: monospace digests and the
    // feedback line itself.
    virtual void studio_mono_text_disabled(const char* text) const = 0;
    virtual void studio_draw_action_feedback(const carto::ui::UiSnapshot& snapshot,
                                             bool compact = false) const = 0;
    // Opens and closes the floating instrument window that frames a studio.
    virtual bool studio_begin_instrument(const carto::ui::UiSnapshot& snapshot,
                                         carto::ui::WorkbenchInstrument instrument,
                                         const char* title, bool& open, ImVec2 offset,
                                         ImVec2 size, carto::ui::UiColor accent) = 0;
    virtual void studio_end_instrument(carto::ui::WorkbenchInstrument instrument,
                                       bool& open) = 0;

protected:
    StudioHost() = default;
    StudioHost(const StudioHost&) = default;
    StudioHost& operator=(const StudioHost&) = default;
    ~StudioHost() = default;
};

} // namespace carto::studio
