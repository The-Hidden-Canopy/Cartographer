#pragma once

// A UV-set inspection captured for one exact project, object, mesh and UV set.

#include "uv_inspector.hpp"

#include <carto/assets/blob_store.hpp>
#include <carto/attributes/uv.hpp>
#include <carto/core/math.hpp>
#include <carto/core/revision.hpp>
#include <carto/scene/scene.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>

namespace carto::studio {

struct UvInspectionCapture {
    std::uint64_t project_generation = 0U;
    carto::core::Revision project_revision;
    carto::assets::Sha256Digest project_digest;
    std::filesystem::path project_path;
    carto::scene::ObjectId object;
    std::uint64_t mesh_asset = 0U;
    carto::core::Revision mesh_revision;
    carto::assets::Sha256Digest target_digest;
    carto::attributes::UvSetId uv_set = 0U;
    std::optional<carto::core::Vec3d> world_scale;
    carto::desktop::UvSetInspectionReport report;
};

} // namespace carto::studio
