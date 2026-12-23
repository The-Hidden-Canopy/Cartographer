#pragma once

#include <carto/geometry/mesh.hpp>
#include <carto/geometry/primitives.hpp>
#include <carto/geometry/solidify.hpp>
#include <carto/geometry/subdivision.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace carto::geometry {

struct MirrorModifier {
    MeshMirrorAxis axis = MeshMirrorAxis::x;
    double plane = 0.0;
};

struct SubdivideModifier {
    SubdivisionOptions options{};
};

struct SolidifyModifier {
    SolidifyOptions options{};
};

using ModifierParameters = std::variant<MirrorModifier, SubdivideModifier, SolidifyModifier>;

// One non-destructive stage. A disabled stage passes its input through.
struct Modifier {
    std::string name;
    bool enabled = true;
    ModifierParameters parameters{};
};

struct ModifierStageReport {
    std::size_t index = 0U;
    bool enabled = true;
    // True when the stage's output came from the cache.
    bool reused = false;
    std::size_t vertex_count = 0U;
    std::size_t face_count = 0U;
};

struct ModifierStackEvaluation {
    EditableMesh mesh;
    std::vector<ModifierStageReport> stages{};
    std::size_t evaluated_stages = 0U;
    std::size_t reused_stages = 0U;
};

// Remembers each stage's last input, parameters and output. A stage is
// reused only when its input geometry (vertex IDs and exact positions, face
// IDs and vertex order) and its parameters are identical to the remembered
// ones, so editing stage k re-evaluates k and the stages after it, and a
// downstream stage whose input comes out unchanged is still reused. Inputs
// carrying attribute payloads are never reused, because the comparison
// covers geometry only.
class ModifierStackCache {
public:
    static constexpr std::size_t max_stages = 64U;

    void clear() noexcept { entries_.clear(); }
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

private:
    struct Entry {
        std::vector<Vertex> input_vertices{};
        std::vector<Face> input_faces{};
        ModifierParameters parameters{};
        EditableMesh output;
    };

    std::vector<std::optional<Entry>> entries_{};

    friend core::Result<ModifierStackEvaluation> evaluate_modifier_stack(
        const EditableMesh&, std::span<const Modifier>, ModifierStackCache*);
};

// Evaluates the stack in order over a copy of `source`; the source is never
// modified. The first failing stage refuses the whole evaluation with its
// index and name in the diagnostic context, and leaves the cache entries of
// earlier stages intact.
[[nodiscard]] core::Result<ModifierStackEvaluation> evaluate_modifier_stack(
    const EditableMesh& source, std::span<const Modifier> stack,
    ModifierStackCache* cache = nullptr);

} // namespace carto::geometry
