#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/core/result.hpp>
#include <filesystem>
#include <optional>

namespace carto::io {

struct ConditionPreviewSourceReceipt {
    std::uint64_t project_revision;
    assets::Sha256Digest project_sha256;
    assets::Sha256Digest bundle_sha256;
    std::uint64_t bundle_bytes;
};

// Package one saved project and its exact sibling CONDITION surface files
// as a local, create-only preview source. This operation performs no network
// requests and grants no publication or ownership.
[[nodiscard]] core::Result<ConditionPreviewSourceReceipt> export_condition_preview_source(
    const std::filesystem::path& project_path, const std::filesystem::path& output,
    std::optional<std::uint64_t> expected_revision = std::nullopt);

} // namespace carto::io
