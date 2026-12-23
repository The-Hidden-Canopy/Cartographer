#pragma once

// The controller keeps no undo history; the application's project history
// owns it. Tests stand in for that history with this wrapper, which records
// every receipt's undo record and replays the newest through apply_undo().

#include <carto/workspace/controller.hpp>

#include <filesystem>
#include <utility>
#include <vector>

class UndoableWorkspace final {
public:
    explicit UndoableWorkspace(std::filesystem::path journal_path)
        : controller_(std::move(journal_path)) {}

    [[nodiscard]] carto::workspace::CharacterSourceStore& store() noexcept { return controller_.store(); }
    [[nodiscard]] const carto::workspace::CharacterSourceStore& store() const noexcept { return controller_.store(); }
    [[nodiscard]] carto::journal::Journal& journal() noexcept { return controller_.journal(); }
    [[nodiscard]] const carto::journal::Journal& journal() const noexcept { return controller_.journal(); }
    [[nodiscard]] carto::workspace::WorkspaceSession& session(carto::workspace::CharacterMode domain) noexcept {
        return controller_.session(domain);
    }
    [[nodiscard]] carto::workspace::WorkspaceController& controller() noexcept { return controller_; }

    [[nodiscard]] carto::core::Result<carto::workspace::WorkspaceApplyReceipt> apply(
        const carto::workspace::WorkspaceCommand& command) {
        auto receipt = controller_.apply(command);
        if (receipt) history_.push_back(receipt.value().undo);
        return receipt;
    }

    // Undoes the newest commit; a refused undo keeps its record for retry.
    [[nodiscard]] carto::core::Result<carto::workspace::WorkspaceApplyReceipt> undo() {
        if (history_.empty())
            return carto::core::Result<carto::workspace::WorkspaceApplyReceipt>::failure(
                carto::core::Diagnostic(carto::core::ErrorCode::invalid_state, "workspace has nothing to undo"));
        auto receipt = controller_.apply_undo(history_.back());
        if (receipt) history_.pop_back();
        return receipt;
    }

private:
    carto::workspace::WorkspaceController controller_;
    std::vector<carto::workspace::WorkspaceUndoRecord> history_;
};
