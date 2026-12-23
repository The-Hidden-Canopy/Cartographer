#include <carto/geometry/modifier_stack.hpp>

#include <bit>
#include <cstdint>
#include <string>
#include <utility>

namespace carto::geometry {

using core::Diagnostic;
using core::ErrorCode;

namespace {

bool same_bits(double a, double b) noexcept {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

bool same_parameters(const ModifierParameters& a, const ModifierParameters& b) noexcept {
    if (a.index() != b.index()) return false;
    if (const auto* m = std::get_if<MirrorModifier>(&a)) {
        const auto& n = std::get<MirrorModifier>(b);
        return m->axis == n.axis && same_bits(m->plane, n.plane);
    }
    if (const auto* s = std::get_if<SubdivideModifier>(&a)) {
        const auto& t = std::get<SubdivideModifier>(b);
        return s->options.levels == t.options.levels &&
            s->options.use_sharp_edges == t.options.use_sharp_edges;
    }
    const auto& s = std::get<SolidifyModifier>(a);
    const auto& t = std::get<SolidifyModifier>(b);
    return same_bits(s.options.thickness, t.options.thickness) &&
        same_bits(s.options.offset, t.options.offset);
}

bool same_geometry(const std::vector<Vertex>& av, const std::vector<Face>& af,
                   const std::vector<Vertex>& bv, const std::vector<Face>& bf) noexcept {
    if (av.size() != bv.size() || af.size() != bf.size()) return false;
    for (std::size_t i = 0; i < av.size(); ++i) {
        if (av[i].id != bv[i].id || !same_bits(av[i].position.x, bv[i].position.x) ||
            !same_bits(av[i].position.y, bv[i].position.y) ||
            !same_bits(av[i].position.z, bv[i].position.z)) {
            return false;
        }
    }
    for (std::size_t i = 0; i < af.size(); ++i) {
        if (af[i].id != bf[i].id || af[i].vertices != bf[i].vertices) return false;
    }
    return true;
}

core::Result<EditableMesh> apply_modifier(const EditableMesh& input, const ModifierParameters& parameters) {
    if (const auto* m = std::get_if<MirrorModifier>(&parameters)) {
        return mirror_mesh(input, m->axis, m->plane);
    }
    if (const auto* s = std::get_if<SubdivideModifier>(&parameters)) {
        return subdivide_mesh(input, s->options);
    }
    return solidify_mesh(input, std::get<SolidifyModifier>(parameters).options);
}

} // namespace

core::Result<ModifierStackEvaluation> evaluate_modifier_stack(
    const EditableMesh& source, std::span<const Modifier> stack, ModifierStackCache* cache) {
    using Result = core::Result<ModifierStackEvaluation>;
    if (stack.size() > ModifierStackCache::max_stages) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "modifier stack exceeds the stage limit"));
    }
    if (cache != nullptr && cache->entries_.size() < stack.size()) {
        cache->entries_.resize(stack.size());
    }

    ModifierStackEvaluation evaluation{source, {}, 0U, 0U};
    for (std::size_t index = 0; index < stack.size(); ++index) {
        const auto& modifier = stack[index];
        ModifierStageReport report{index, modifier.enabled, false, 0U, 0U};
        if (modifier.enabled) {
            const bool cacheable = cache != nullptr && !evaluation.mesh.has_attribute_payload();
            auto vertices = cacheable ? evaluation.mesh.vertices_sorted() : std::vector<Vertex>{};
            auto faces = cacheable ? evaluation.mesh.faces_sorted() : std::vector<Face>{};
            std::optional<ModifierStackCache::Entry>* entry = cache != nullptr ? &cache->entries_[index] : nullptr;
            if (cacheable && entry->has_value() && same_parameters((*entry)->parameters, modifier.parameters) &&
                same_geometry((*entry)->input_vertices, (*entry)->input_faces, vertices, faces)) {
                evaluation.mesh = (*entry)->output;
                report.reused = true;
                ++evaluation.reused_stages;
            } else {
                auto produced = apply_modifier(evaluation.mesh, modifier.parameters);
                if (!produced) {
                    return Result::failure(produced.error()
                        .with_context("modifier " + std::to_string(index) + " '" + modifier.name + "'"));
                }
                if (cacheable) {
                    *entry = ModifierStackCache::Entry{std::move(vertices), std::move(faces),
                                                      modifier.parameters, produced.value()};
                } else if (entry != nullptr) {
                    entry->reset();
                }
                evaluation.mesh = std::move(produced).value();
                ++evaluation.evaluated_stages;
            }
        }
        report.vertex_count = evaluation.mesh.vertex_count();
        report.face_count = evaluation.mesh.face_count();
        evaluation.stages.push_back(report);
    }
    if (cache != nullptr) cache->entries_.resize(stack.size());
    return Result::success(std::move(evaluation));
}

} // namespace carto::geometry
