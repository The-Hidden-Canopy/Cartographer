#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/core/result.hpp>
#include <carto/core/revision.hpp>
#include <carto/geometry/mesh.hpp>
#include <carto/motion/retarget.hpp>
#include <carto/pose/fk.hpp>
#include <carto/character/time.hpp>
#include <carto/scene/scene.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace carto::project {
class ProjectDocument;
}

namespace carto::application {
class ApplicationSession;
}

namespace carto::production {
class AuthoringTextureLibrary;
}

namespace carto::io {

// The export is deliberately glTF rather than a second authoring document
// dialect.  Cartographer remains the source of truth; this profile is a
// bounded, derived interchange artifact for consumers that implement the
// supported Cartographer glTF profile.
struct GltfExportReport {
    static constexpr std::uint32_t kProfileVersion = 1U;

    std::filesystem::path path;
    core::Revision source_revision;
    std::size_t objects = 0U;
    std::size_t meshes = 0U;
    std::size_t vertices = 0U;
    std::size_t triangles = 0U;
    std::size_t index_bytes = 0U;
    bool used_uint32_indices = false;
    std::size_t materials = 0, textures = 0, images = 0;
    std::uint64_t embedded_image_bytes = 0;
    std::vector<std::string> warnings;
};

// Disposable source pixels or a saved-project location for the existing
// digest-addressed asset store. No arbitrary source locator is dereferenced.
struct GltfEvaluatedSculpt {
    assets::Sha256Digest source_document_digest;
    assets::Sha256Digest stack_digest;
    geometry::MeshPatch positions;
};

struct GltfRetargetLineage {
    std::string source_rig;
    assets::Sha256Digest workspace_digest;
    assets::Sha256Digest source_rig_digest;
    assets::Sha256Digest destination_rig_digest;
    motion::RetargetMap mapping;
    motion::RetargetPolicy policy;
    motion::RetargetReceipt interval_receipt;
    std::optional<motion::RootMotionProposal> root_proposal;
};

struct GltfSavedClipPin {
    std::string name;
    assets::Sha256Digest content_digest;
    std::int64_t baked_first_tick = 0;
    std::size_t baked_samples = 0U;
};

// An exact-tick snapshot derived from the adopted control workspace. The
// exporter resolves the skeleton and weights again from the pinned document.
class GltfRigAnimation {
public:
    static constexpr std::size_t kMaxSamples = 481U;
    static constexpr std::size_t kMaxJointSamples = 131'072U;

    [[nodiscard]] const assets::Sha256Digest& source_digest() const noexcept { return source_digest_; }
    [[nodiscard]] scene::ObjectId object() const noexcept { return object_; }
    [[nodiscard]] const std::string& rig_identity() const noexcept { return rig_identity_; }
    [[nodiscard]] character::RationalTime first() const noexcept { return first_; }
    [[nodiscard]] const std::vector<pose::LocalPose>& samples() const noexcept { return samples_; }
    [[nodiscard]] const std::optional<GltfRetargetLineage>& retarget() const noexcept { return retarget_; }
    [[nodiscard]] const std::optional<GltfSavedClipPin>& saved_clip() const noexcept { return saved_clip_; }

private:
    friend class application::ApplicationSession;
    GltfRigAnimation() = default;

    assets::Sha256Digest source_digest_;
    scene::ObjectId object_;
    std::string rig_identity_;
    character::RationalTime first_;
    std::vector<pose::LocalPose> samples_;
    std::optional<GltfRetargetLineage> retarget_;
    std::optional<GltfSavedClipPin> saved_clip_;
};

struct GltfExportOptions {
    std::filesystem::path project_path;
    std::shared_ptr<const production::AuthoringTextureLibrary> textures{};
    // Opt-in approximation only; zero preserves strict analytic projection.
    // Explicitly requested baking also lowers normal bindings whose channel or
    // UV-frame transforms cannot be projected directly. One [0,1] UV tile.
    // RGBA16 supports powers of two 4..4096 subject to
    // explicit texel and memory budgets below; RGBA8 retains its 1024 limit.
    std::uint32_t graph_bake_resolution = 0;
    std::size_t embedded_image_limit = 64U;
    std::uint64_t embedded_image_byte_limit = 64ULL * 1024ULL * 1024ULL;
    // Adds one world-level conversion for legacy scenes authored with Z
    // elevation, leaving all source node transforms untouched.
    bool source_z_up = false;
    // Explicit, transient position-only products keyed by sculpted mesh asset.
    // Every stored sculpt stack must have one patch, even if it changes no
    // positions. Document and stack digests, source revision, and before values
    // are checked before export so stack-only edits invalidate old products.
    std::map<std::uint64_t, GltfEvaluatedSculpt> evaluated_sculpt{};
    // Conservative transient allowance for decoding and converting one
    // 16-bit PNG. The texture library and accumulated artifact are separate.
    std::uint64_t high_precision_work_byte_limit = 1024ULL * 1024ULL * 1024ULL;
    // Explicit graph bakes default to 16-bit output. Extent/working budgets
    // are separate from embedded-image and texture-residency budgets.
    bool graph_bake_high_precision = true;
    std::uint64_t graph_bake_texel_limit = 1024ULL * 1024ULL;
    std::uint64_t graph_bake_work_byte_limit = 128ULL * 1024ULL * 1024ULL;

    // A saved source object and all its descendants. Preserve world
    // placement at the export root and emit only reachable mesh assets.
    std::optional<scene::ObjectId> subtree_root{};
    std::optional<GltfRigAnimation> rig_animation{};
};

struct GltfExportScope {
    std::set<scene::ObjectId> objects;
    std::set<std::uint64_t> mesh_assets;
};

[[nodiscard]] core::Result<GltfExportScope> resolve_gltf_export_scope(
    const project::ProjectDocument& document, std::optional<scene::ObjectId> root = std::nullopt);

// Emits a deterministic, single-file glTF 2.0 artifact. The artifact keeps
// Cartographer scene hierarchy and source revision in glTF extras, emits
// float32 POSITION/NORMAL attributes, up to two bound corner-domain UV payloads,
// authored corner normals (cartographer.normal0), one vertex- or corner-domain
// color4 layer as linear float32 COLOR_0, shared derived tangent frames
// when present, and triangle-list indices, and uses the
// smallest supported unsigned index width for each mesh. Corner-domain UV seams
// and custom normal discontinuities use the same production render-mesh stream
// as the authoring viewport, without mutating the project.
// The CONDITION face-domain `condition.material_region` table and source
// face identity are retained in extras. Visual assignments follow the
// viewport's material-region alias and resolved catalog variants. Unsupported
// appearance features fail before replacing a prior good artifact. Consumer
// lighting and back-face shading may differ from the authoring viewport.
// Unrecognized authored attribute layers also fail before publication. Declared
// UV streams retain per-material selection and omission warnings; mixed
// one/two-stream or tangent layouts on a mesh are explicitly refused;
// imported originals and reimport links remain in the source project and are
// explicitly reported as absent from this derived artifact.
[[nodiscard]] core::Result<GltfExportReport> export_gltf(
    const project::ProjectDocument& document,
    const std::filesystem::path& path);

// Emits the same bounded Cartographer profile in a GLB 2.0 container. JSON
// and BIN chunk padding is canonical, and export remains a derived artifact.
[[nodiscard]] core::Result<GltfExportReport> export_glb(const project::ProjectDocument &document,
                                                        const std::filesystem::path &path);

// Constant graphs project directly. Texture/UV-dependent graphs fail unless
// an explicit bounded bake is requested; the receipt labels its approximation.
[[nodiscard]] core::Result<GltfExportReport> export_gltf(const project::ProjectDocument &,
                                                         const std::filesystem::path &,
                                                         const GltfExportOptions &);
[[nodiscard]] core::Result<GltfExportReport> export_glb(const project::ProjectDocument &,
                                                        const std::filesystem::path &,
                                                        const GltfExportOptions &);

// Writes the reviewed skeleton, skin, scoped geometry and sampled joint motion
// as a text OpenUSD layer. The options must name a prepared animation and its
// owning subtree. Material slot and vertex data travel with the mesh.
[[nodiscard]] core::Result<GltfExportReport> export_animated_usda(const project::ProjectDocument &,
    const std::filesystem::path &, const GltfExportOptions &);

} // namespace carto::io
