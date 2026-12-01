#include <carto/weights/paint_record.hpp>
#include <carto/character/autorig_analysis.hpp>

#include "weights_internal.hpp"

#include <locale>
#include <sstream>
#include <utility>

namespace carto::weights {
namespace {
constexpr std::string_view kMagic = "CARTOGRAPHER_PAINTED_WEIGHT_CANDIDATE 1";

core::Result<void> mismatch(const char* message) {
    return core::Result<void>::failure(detail::validation(message));
}

bool read_component(std::string_view text, std::size_t& offset,
                    std::string_view name, std::size_t maximum,
                    std::string_view& component) {
    const auto end = text.find('\n', offset);
    if (end == std::string_view::npos) return false;
    std::istringstream header{std::string(text.substr(offset, end - offset))};
    header.imbue(std::locale::classic());
    std::string token, trailing;
    std::size_t size = 0U;
    if (!(header >> token) || token != name ||
        !detail::read_count(header, maximum, size) || (header >> trailing)) return false;
    offset = end + 1U;
    if (size > text.size() - offset) return false;
    component = text.substr(offset, size);
    offset += size;
    return true;
}
} // namespace

core::Result<void> PaintedWeightCandidate::validate() const {
    if (accepted_rig_digest.is_zero() || source_geometry_digest.is_zero())
        return mismatch("paint candidate source pins must be present");
    if (auto result = output.binding.validate(); !result) return result;
    if (auto result = output.receipt.validate(); !result) return result;
    const auto& receipt = output.receipt;
    if (receipt.stamp_index != 0U || !receipt.mask_digest.is_zero() ||
        !receipt.locks_digest.is_zero() || receipt.input_binding_digest.is_zero() ||
        receipt.output_binding_digest.is_zero() ||
        receipt.input_binding_digest == receipt.output_binding_digest ||
        receipt.affected_vertex_count == 0U ||
        receipt.affected_vertex_count > kinematic::SkinBinding::kMaxInfluencedVertices)
        return mismatch("paint candidate must contain one changed unconstrained stamp");
    const auto digest = output.binding.canonical_digest();
    if (!digest) return core::Result<void>::failure(digest.error());
    if (digest.value() != receipt.output_binding_digest)
        return mismatch("paint candidate binding does not match its receipt");
    if (output.binding.serialize().size() > kinematic::SkinBinding::kMaxSerializedBytes ||
        receipt.serialize().size() > PaintReceipt::kMaxSerializedBytes)
        return mismatch("paint candidate component exceeds its byte bound");
    return core::Result<void>::success();
}

core::Result<void> PaintedWeightCandidate::validate_against(
    const geometry::EditableMesh& mesh, const kinematic::KinematicGraph& graph,
    const kinematic::SkinBinding& input, const assets::Sha256Digest& expected_rig_digest) const {
    if (auto result = validate(); !result) return result;
    if (expected_rig_digest.is_zero() || expected_rig_digest != accepted_rig_digest)
        return mismatch("paint candidate accepted rig pin differs from the resolved source");
    if (mesh.revision() != source_mesh_revision)
        return mismatch("paint candidate mesh revision differs from the source");
    const auto geometry_digest = character::autorig_mesh_geometry_digest(mesh);
    if (!geometry_digest) return core::Result<void>::failure(geometry_digest.error());
    if (geometry_digest.value() != source_geometry_digest)
        return mismatch("paint candidate geometry differs from the source");
    if (auto result = input.validate(); !result) return result;
    const auto graph_digest = graph.canonical_digest();
    if (!graph_digest) return core::Result<void>::failure(graph_digest.error());
    if (graph_digest.value() != input.graph_digest || graph.find(output.receipt.joint) == nullptr)
        return mismatch("paint candidate graph or joint differs from the source");
    const auto input_digest = input.canonical_digest();
    if (!input_digest) return core::Result<void>::failure(input_digest.error());
    if (input_digest.value() != output.receipt.input_binding_digest)
        return mismatch("paint candidate input binding differs from the source");
    auto compiled = mesh.compile();
    if (!compiled) return core::Result<void>::failure(compiled.error());
    if (!compiled.value().valid()) return mismatch("paint candidate source mesh is invalid");
    for (const auto& [vertex, influences] : input.influences) {
        if (vertex >= compiled.value().positions.size())
            return mismatch("paint candidate source binding references an absent vertex");
        for (const auto& influence : influences)
            if (graph.find(influence.joint) == nullptr)
                return mismatch("paint candidate source binding references an absent joint");
    }
    const auto& receipt = output.receipt;
    const BrushStamp stamp{receipt.center, receipt.radius, receipt.strength, receipt.falloff, receipt.op};
    auto replay = apply_brush_stamp(input, compiled.value(), stamp, receipt.joint, nullptr, nullptr);
    if (!replay) return core::Result<void>::failure(replay.error());
    if (replay.value().binding.serialize() != output.binding.serialize() ||
        replay.value().receipt.serialize() != receipt.serialize())
        return mismatch("paint candidate does not match replay against the source");
    return core::Result<void>::success();
}

std::string PaintedWeightCandidate::serialize() const {
    const auto binding = output.binding.serialize();
    const auto receipt = output.receipt.serialize();
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << kMagic << '\n' << "PINS " << accepted_rig_digest.hex() << ' '
           << source_geometry_digest.hex() << ' ' << source_mesh_revision.value() << '\n'
           << "BINDING " << binding.size() << '\n' << binding
           << "RECEIPT " << receipt.size() << '\n' << receipt << "END\n";
    return stream.str();
}

core::Result<PaintedWeightCandidate> PaintedWeightCandidate::deserialize(std::string_view text) {
    const auto fail = [] { return core::Result<PaintedWeightCandidate>::failure(
        detail::parse_error("invalid or non-canonical painted weight candidate")); };
    if (text.empty() || text.size() > kMaxSerializedBytes) return fail();
    const auto first = text.find('\n');
    if (first == std::string_view::npos || text.substr(0, first) != kMagic) return fail();
    const auto second = text.find('\n', first + 1U);
    if (second == std::string_view::npos) return fail();
    std::istringstream line{std::string(text.substr(first + 1U, second - first - 1U))};
    line.imbue(std::locale::classic());
    PaintedWeightCandidate candidate;
    std::uint64_t revision = 0U;
    std::string trailing;
    if (!detail::require_token(line, "PINS") || !detail::read_digest(line, candidate.accepted_rig_digest) ||
        !detail::read_digest(line, candidate.source_geometry_digest) ||
        !detail::read_integer(line, revision) || (line >> trailing)) return fail();
    candidate.source_mesh_revision = core::Revision{revision};
    std::size_t offset = second + 1U;
    std::string_view binding_text, receipt_text;
    if (!read_component(text, offset, "BINDING", kinematic::SkinBinding::kMaxSerializedBytes, binding_text) ||
        !read_component(text, offset, "RECEIPT", PaintReceipt::kMaxSerializedBytes, receipt_text) ||
        text.substr(offset) != "END\n") return fail();
    auto binding = kinematic::SkinBinding::deserialize(binding_text);
    auto receipt = PaintReceipt::deserialize(receipt_text);
    if (!binding || !receipt) return fail();
    candidate.output.binding = std::move(binding.value());
    candidate.output.receipt = std::move(receipt.value());
    if (!candidate.validate() || candidate.serialize() != text) return fail();
    return core::Result<PaintedWeightCandidate>::success(std::move(candidate));
}

core::Result<assets::Sha256Digest> PaintedWeightCandidate::canonical_digest() const {
    if (auto result = validate(); !result)
        return core::Result<assets::Sha256Digest>::failure(result.error());
    return core::Result<assets::Sha256Digest>::success(detail::digest_of(serialize()));
}
} // namespace carto::weights
