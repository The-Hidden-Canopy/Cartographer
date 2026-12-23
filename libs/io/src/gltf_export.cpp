#include <carto/core/filesystem.hpp>
#include <carto/production/material_binding.hpp>
#include <carto/production/authoring_aging.hpp>
#include "gltf_material.hpp"
#include <carto/io/gltf_export.hpp>

#include <carto/production/render_mesh.hpp>
#include <carto/project/accepted_autorig.hpp>
#include <carto/project/project.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <streambuf>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

// Every file operation below goes through the extended-length spelling, so
// imports and exports keep working when a project folder passes MAX_PATH.
static std::filesystem::path carto_io_native_path(const std::filesystem::path& path) {
    std::error_code error;
    auto native = carto::core::native_io_path(path, error);
    return error ? path : native;
}


namespace carto::io {

namespace {

using core::Diagnostic;
using core::ErrorCode;

constexpr std::uint32_t kGlFloat = 5126U;
constexpr std::uint32_t kGlUnsignedShort = 5123U;
constexpr std::uint32_t kGlUnsignedInt = 5125U;
constexpr std::uint32_t kGlArrayBuffer = 34962U;
constexpr std::uint32_t kGlElementArrayBuffer = 34963U;
constexpr std::uint32_t kGlTriangles = 4U;
constexpr std::size_t kMaxExportBufferBytes = 256ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxExportJsonBytes = 512ULL * 1024ULL * 1024ULL;

std::mutex g_gltf_export_mutex;
std::atomic<std::uint64_t> g_gltf_export_temp_counter{0U};

Diagnostic invalid(std::string message) {
    return Diagnostic(ErrorCode::invalid_argument, std::move(message));
}

Diagnostic validation(std::string message) {
    return Diagnostic(ErrorCode::validation_failed, std::move(message));
}

constexpr std::string_view kLegacyConditionSlotLayer = "condition.native.material_slot";

core::Result<void> validate_legacy_condition_slots(const geometry::EditableMesh& mesh,
                                                  const attributes::AttributeLayer& legacy,
                                                  bool export_materials) {
    using Result = core::Result<void>;
    const auto face_slots = [&](const attributes::AttributeLayer& layer) {
        return layer.descriptor.domain == attributes::AttributeDomain::face &&
            layer.descriptor.type == attributes::AttributeType::uint32 &&
            layer.values.size() == mesh.face_count();
    };
    if (!face_slots(legacy))
        return Result::failure(validation("legacy CONDITION slots need one uint32 per face"));

    const auto layer = production::authoring_material_slot_layer(mesh);
    if (!layer) return Result::failure(layer.error());
    const auto* canonical = layer.value() ? mesh.attributes().find(*layer.value()) : nullptr;
    if (canonical && (!face_slots(*canonical) || !std::ranges::equal(
        legacy.values, canonical->values, [](const auto& first, const auto& second) {
            const auto* legacy_slot = std::get_if<std::uint32_t>(&first);
            const auto* canonical_slot = std::get_if<std::uint32_t>(&second);
            return legacy_slot && canonical_slot && *legacy_slot == *canonical_slot;
        }))) {
        return Result::failure(validation("legacy CONDITION slots differ from the canonical face regions"));
    }

    const bool unassigned = std::ranges::all_of(legacy.values, [](const auto& value) {
        const auto* slot = std::get_if<std::uint32_t>(&value);
        return slot && *slot == 0U;
    });
    if (!unassigned && (!canonical || !export_materials))
        return Result::failure(validation("nonzero legacy CONDITION slots need matching canonical face regions and material bindings"));
    return Result::success();
}

Diagnostic io_error(std::string message) {
    return Diagnostic(ErrorCode::io_error, std::move(message));
}

std::filesystem::path temporary_path(const std::filesystem::path &target) {
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto thread = std::hash<std::thread::id>{}(std::this_thread::get_id());
    const auto counter = g_gltf_export_temp_counter.fetch_add(1U, std::memory_order_relaxed);
    return target.parent_path() / (target.filename().string() + ".carto.tmp-" +
                                   std::to_string(static_cast<unsigned long long>(ticks)) + "-" +
                                   std::to_string(static_cast<unsigned long long>(thread)) + "-" +
                                   std::to_string(static_cast<unsigned long long>(counter)));
}

core::Result<void> atomic_replace(const std::filesystem::path &temporary,
                                  const std::filesystem::path &target) {
#ifdef _WIN32
    if (!MoveFileExW(carto_io_native_path(temporary).wstring().c_str(), carto_io_native_path(target).wstring().c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return core::Result<void>::failure(io_error("atomic glTF replacement failed on Windows"));
    }
    return core::Result<void>::success();
#else
    std::error_code error;
    std::filesystem::rename(carto_io_native_path(temporary), carto_io_native_path(target), error);
    if (error) {
        return core::Result<void>::failure(
            io_error("atomic glTF replacement failed: " + error.message()));
    }
    return core::Result<void>::success();
#endif
}

std::string json_escape(std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    std::string escaped;
    escaped.reserve(value.size());
    for (const char raw : value) {
        const auto byte = static_cast<unsigned char>(raw);
        switch (byte) {
        case '\\':
            escaped += "\\\\";
            break;
        case '"':
            escaped += "\\\"";
            break;
        case '\b':
            escaped += "\\b";
            break;
        case '\f':
            escaped += "\\f";
            break;
        case '\n':
            escaped += "\\n";
            break;
        case '\r':
            escaped += "\\r";
            break;
        case '\t':
            escaped += "\\t";
            break;
        default:
            if (byte < 0x20U) {
                escaped += "\\u00";
                escaped.push_back(hex[byte >> 4U]);
                escaped.push_back(hex[byte & 0x0fU]);
            } else {
                escaped.push_back(static_cast<char>(byte));
            }
            break;
        }
    }
    return escaped;
}

void append_bytes(std::vector<std::uint8_t> &buffer, const void *data, std::size_t bytes) {
    const auto *source = static_cast<const std::uint8_t *>(data);
    buffer.insert(buffer.end(), source, source + bytes);
}

void align_four(std::vector<std::uint8_t> &buffer) {
    while ((buffer.size() & 3U) != 0U)
        buffer.push_back(0U);
}

template <typename T>
void append_vector(std::vector<std::uint8_t> &buffer, const std::vector<T> &values) {
    if (!values.empty())
        append_bytes(buffer, values.data(), values.size() * sizeof(T));
}

std::string base64(std::span<const std::uint8_t> bytes) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    encoded.reserve((bytes.size() + 2U) / 3U * 4U);
    for (std::size_t offset = 0U; offset < bytes.size(); offset += 3U) {
        const std::size_t remaining = bytes.size() - offset;
        const std::uint32_t first = bytes[offset];
        const std::uint32_t second = remaining > 1U ? bytes[offset + 1U] : 0U;
        const std::uint32_t third = remaining > 2U ? bytes[offset + 2U] : 0U;
        const std::uint32_t packed = (first << 16U) | (second << 8U) | third;
        encoded.push_back(alphabet[(packed >> 18U) & 0x3fU]);
        encoded.push_back(alphabet[(packed >> 12U) & 0x3fU]);
        encoded.push_back(remaining > 1U ? alphabet[(packed >> 6U) & 0x3fU] : '=');
        encoded.push_back(remaining > 2U ? alphabet[packed & 0x3fU] : '=');
    }
    return encoded;
}

struct BufferView {
    std::size_t offset = 0U;
    std::size_t length = 0U;
    std::uint32_t target = 0U;
};

struct Accessor {
    std::size_t buffer_view = 0U;
    std::uint32_t component_type = 0U;
    std::size_t count = 0U;
    std::string type;
    std::array<float, 3> minimum{};
    std::array<float, 3> maximum{};
    bool has_bounds = false;
};

struct PrimitiveRecord {
    std::size_t position_accessor = 0, normal_accessor = 0, index_accessor = 0, material = 0;
    std::optional<std::size_t> uv_accessor, uv1_accessor, tangent_accessor, color_accessor;
    std::array<std::optional<std::pair<std::size_t, std::size_t>>, 2U> skin_accessors;
    std::optional<std::uint32_t> slot;
    std::vector<geometry::FaceId> triangle_faces;
    std::optional<detail::UsdaPreviewSurface> usda_preview;
};
struct MeshRecord {
    std::uint64_t source_id = 0;
    std::uint64_t source_mesh_revision = 0;
    std::string region_layer;
    std::string name;
    std::vector<PrimitiveRecord> primitives;
    std::optional<std::vector<std::pair<std::uint64_t, std::uint32_t>>> material_regions;
};

struct NodeRecord {
    scene::ObjectId id;
    std::string name;
    std::optional<std::size_t> parent;
    std::optional<std::size_t> mesh;
    core::Transform transform;
    bool visible = true;
    bool locked = false;
};

core::Result<float> finite_float(double value, std::string_view field) {
    const float narrowed = static_cast<float>(value);
    if (!std::isfinite(narrowed)) {
        return core::Result<float>::failure(
            validation("glTF export cannot represent " + std::string(field) + " as float32"));
    }
    return core::Result<float>::success(narrowed);
}

core::Result<std::array<float, 3>> finite_vec3(core::Vec3d value, std::string_view field) {
    const auto x = finite_float(value.x, field);
    const auto y = finite_float(value.y, field);
    const auto z = finite_float(value.z, field);
    if (!x || !y || !z) {
        return core::Result<std::array<float, 3>>::failure((!x   ? x.error()
                                                            : !y ? y.error()
                                                                 : z.error()));
    }
    return core::Result<std::array<float, 3>>::success({x.value(), y.value(), z.value()});
}

core::Result<std::array<float, 2>> finite_vec2(core::Vec2d value, std::string_view field) {
    const auto x = finite_float(value.x, field);
    const auto y = finite_float(value.y, field);
    if (!x || !y) {
        return core::Result<std::array<float, 2>>::failure(!x ? x.error() : y.error());
    }
    return core::Result<std::array<float, 2>>::success({x.value(), y.value()});
}

using MaterialRegionPayload = std::vector<std::pair<std::uint64_t, std::uint32_t>>;

core::Result<std::optional<MaterialRegionPayload>>
condition_material_regions(const geometry::EditableMesh &mesh) {
    constexpr std::string_view kLayerId = "condition.material_region";
    const auto *layer = mesh.attributes().find(kLayerId);
    if (layer == nullptr) {
        return core::Result<std::optional<MaterialRegionPayload>>::success(std::nullopt);
    }
    if (layer->descriptor.domain != attributes::AttributeDomain::face ||
        layer->descriptor.type != attributes::AttributeType::uint32) {
        return core::Result<std::optional<MaterialRegionPayload>>::failure(
            validation("condition.material_region must be a face-domain uint32 layer"));
    }
    const auto faces = mesh.faces_sorted();
    const auto face_count = mesh.attributes().domain_count(attributes::AttributeDomain::face);
    if (!face_count.has_value() || *face_count != faces.size() ||
        layer->values.size() != faces.size()) {
        return core::Result<std::optional<MaterialRegionPayload>>::failure(
            validation("condition.material_region cardinality does not match mesh faces"));
    }

    MaterialRegionPayload payload;
    payload.reserve(faces.size());
    for (std::size_t index = 0U; index < faces.size(); ++index) {
        const auto *value = std::get_if<std::uint32_t>(&layer->values[index]);
        if (value == nullptr || *value == 0U) {
            return core::Result<std::optional<MaterialRegionPayload>>::failure(
                validation("condition.material_region values must be non-zero uint32 "
                           "region IDs"));
        }
        payload.emplace_back(faces[index].id.value, *value);
    }
    return core::Result<std::optional<MaterialRegionPayload>>::success(std::move(payload));
}

core::Result<void> append_transform_json(std::ostringstream &json,
                                         const core::Transform &transform) {
    const auto translation = finite_vec3(transform.translation, "transform translation");
    const auto scale = finite_vec3(transform.scale, "transform scale");
    const auto rotation = transform.rotation.normalized();
    const auto rotation_x = finite_float(rotation.x, "transform rotation");
    const auto rotation_y = finite_float(rotation.y, "transform rotation");
    const auto rotation_z = finite_float(rotation.z, "transform rotation");
    const auto rotation_w = finite_float(rotation.w, "transform rotation");
    if (!translation || !scale || !rotation_x || !rotation_y || !rotation_z || !rotation_w) {
        if (!translation)
            return core::Result<void>::failure(translation.error());
        if (!scale)
            return core::Result<void>::failure(scale.error());
        if (!rotation_x)
            return core::Result<void>::failure(rotation_x.error());
        if (!rotation_y)
            return core::Result<void>::failure(rotation_y.error());
        if (!rotation_z)
            return core::Result<void>::failure(rotation_z.error());
        return core::Result<void>::failure(rotation_w.error());
    }
    json << std::setprecision(9) << "\"translation\":[" << translation.value()[0] << ','
         << translation.value()[1] << ',' << translation.value()[2] << "],\"rotation\":["
         << rotation_x.value() << ',' << rotation_y.value() << ',' << rotation_z.value() << ','
         << rotation_w.value() << "],\"scale\":[" << scale.value()[0] << ',' << scale.value()[1]
         << ',' << scale.value()[2] << ']';
    return core::Result<void>::success();
}

void append_float_array(std::ostringstream &json, const std::array<float, 3> &values) {
    json << std::setprecision(9) << '[' << values[0] << ',' << values[1] << ',' << values[2] << ']';
}

struct SkinInfluences {
    std::array<std::uint16_t, 8U> joints{};
    std::array<float, 8U> weights{};
};

struct SkinJoint {
    std::string name;
    core::Transform rest;
    std::optional<std::size_t> parent;
    std::vector<std::size_t> children;
    std::optional<std::pair<std::size_t, std::size_t>> animation_accessors;
    std::uint64_t source_id = 0U;
    core::Transform bind = core::Transform::identity();
};

struct GltfSkin {
    std::uint64_t mesh_asset = 0U;
    std::size_t inverse_binds = 0U;
    std::size_t times = 0U;
    bool second_weight_set = false;
    std::optional<SkinInfluences> rigid_influences;
    std::map<geometry::VertexId, SkinInfluences> influences;
    std::vector<SkinJoint> joints;
};

template <typename T>
core::Result<std::size_t> append_skin_accessor(std::vector<std::uint8_t>& buffer, std::vector<BufferView>& views,
    std::vector<Accessor>& accessors, const std::vector<T>& values, const char* type,
    std::uint32_t component_type = kGlFloat, std::uint32_t target = 0U) {
    using Result = core::Result<std::size_t>;
    const auto offset = (buffer.size() + 3U) & ~std::size_t{3U};
    if (offset > kMaxExportBufferBytes || values.size() > (kMaxExportBufferBytes - offset) / sizeof(T))
        return Result::failure(validation("glTF skin or animation exceeds the derived-buffer limit"));
    align_four(buffer);
    append_vector(buffer, values);
    views.push_back({offset, values.size() * sizeof(T), target});
    accessors.push_back({views.size() - 1U, component_type, values.size(), type, {}, {}, false});
    return Result::success(accessors.size() - 1U);
}

bool unit_scale(core::Vec3d scale) {
    return scale.x == 1.0 && scale.y == 1.0 && scale.z == 1.0;
}

core::Result<GltfSkin> project_skin(const project::ProjectDocument& document, const GltfExportScope& scope,
    const GltfRigAnimation& animation, std::vector<std::uint8_t>& buffer, std::vector<BufferView>& views,
    std::vector<Accessor>& accessors) {
    using Result = core::Result<GltfSkin>;
    const auto& samples = animation.samples();
    const auto& workspace = document.control_workspace();
    const auto accepted = document.accepted_autorigs().find(animation.rig_identity());
    const auto* owner = document.scene().find(animation.object());
    if (!owner || !owner->mesh_asset || !scope.objects.contains(animation.object()) ||
        accepted == document.accepted_autorigs().end() ||
        !animation.first().validate() || samples.size() < 2U || samples.size() > GltfRigAnimation::kMaxSamples)
        return Result::failure(validation("animated GLB workspace or export scope does not match the saved rig"));
    const auto& retarget = animation.retarget();
    if (const auto& pin = animation.saved_clip()) {
        const auto record = document.retarget_clips().find(pin->name);
        if (!retarget || record == document.retarget_clips().end() || record->second.digest != pin->content_digest ||
            retarget->destination_rig_digest != accepted->second.digest)
            return Result::failure(validation("saved animation clip or its destination rig changed"));
    } else {
        const auto source = retarget ? document.accepted_autorigs().find(retarget->source_rig) : accepted;
        if (!workspace || source == document.accepted_autorigs().end() || workspace->rig_identity != source->first ||
            workspace->rig_revision != source->second.revision || workspace->rig_digest != source->second.digest)
            return Result::failure(validation("animated GLB source workspace has a stale accepted rig"));
        if (retarget && (retarget->workspace_digest != workspace->digest || retarget->source_rig_digest != source->second.digest ||
            retarget->destination_rig_digest != accepted->second.digest || !retarget->interval_receipt.validate()))
            return Result::failure(validation("retargeted GLB source or destination provenance has changed"));
    }

    auto rig = project::decode_accepted_autorig_bundle(accepted->second.bytes);
    if (!rig) return Result::failure(rig.error());
    if (const auto current = project::validate_accepted_autorig_current(document, rig.value()); !current)
        return Result::failure(current.error());
    for (const auto& [identity, row] : document.accepted_autorigs()) {
        if (identity == animation.rig_identity()) continue;
        const auto other = project::decode_accepted_autorig_bundle(row.bytes);
        if (!other) return Result::failure(other.error());
        if (scope.mesh_assets.contains(other.value().effective_skin_binding().mesh_asset))
            return Result::failure(validation("animated GLB scope contains another accepted skin"));
    }
    const auto& binding = rig.value().effective_skin_binding();
    if (binding.mesh_asset != *owner->mesh_asset || document.sculpt_stacks().contains(binding.mesh_asset))
        return Result::failure(validation("animated GLB requires the accepted, unsculpted mesh"));
    const auto& bind = binding.mesh_bind_transform;
    const auto rotation = bind.rotation.normalized();
    if (!unit_scale(bind.scale) || bind.translation.x != 0.0 || bind.translation.y != 0.0 || bind.translation.z != 0.0 ||
        rotation.x != 0.0 || rotation.y != 0.0 || rotation.z != 0.0 || std::abs(rotation.w) != 1.0)
        return Result::failure(validation("animated GLB requires the native identity mesh bind transform"));

    const auto graph = kinematic::KinematicGraph::deserialize(rig.value().reviewed.graph_bytes);
    if (!graph) return Result::failure(graph.error());
    const auto& nodes = graph.value().nodes();
    const auto rest_pose = pose::evaluate_fk(graph.value());
    if (!rest_pose) return Result::failure(rest_pose.error());
    const auto compiled = document.meshes().at(binding.mesh_asset).compile();
    if (!compiled) return Result::failure(compiled.error());
    const auto& vertex_ids = compiled.value().vertex_ids;
    const bool needs_rigid = binding.influences.size() < vertex_ids.size();
    if (nodes.size() > GltfRigAnimation::kMaxJointSamples / samples.size() ||
        nodes.size() + static_cast<std::size_t>(needs_rigid) > 65'536U)
        return Result::failure(validation("animated GLB exceeds the joint or sample budget"));

    GltfSkin skin;
    skin.mesh_asset = binding.mesh_asset;
    std::map<kinematic::JointId, std::uint16_t> indices;
    for (const auto& entry : nodes) {
        indices.emplace(entry.first, static_cast<std::uint16_t>(indices.size()));
    }
    for (const auto& [vertex, weights] : binding.influences) {
        if (vertex >= vertex_ids.size() || weights.empty() || weights.size() > SkinInfluences{}.joints.size())
            return Result::failure(validation("animated GLB skin influence is outside the source mesh or joint limit"));
        SkinInfluences packed;
        double total = 0.0;
        for (const auto& weight : weights) total += weight.weight;
        for (std::size_t i = 0; i < weights.size(); ++i) {
            const auto joint = indices.find(weights[i].joint);
            if (joint == indices.end()) return Result::failure(validation("animated GLB skin influence names a missing joint"));
            packed.joints[i] = joint->second;
            packed.weights[i] = static_cast<float>(weights[i].weight / total);
        }
        skin.second_weight_set |= weights.size() > 4U;
        skin.influences.emplace(vertex_ids[vertex], packed);
    }

    std::vector<float> seconds;
    seconds.reserve(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i)
        seconds.push_back(static_cast<float>(static_cast<double>(i) / animation.first().ticks_per_second));
    const auto time = append_skin_accessor(buffer, views, accessors, seconds, "SCALAR");
    if (!time) return Result::failure(time.error());
    skin.times = time.value();
    accessors[skin.times].has_bounds = true;
    accessors[skin.times].maximum[0] = seconds.back();

    std::vector<std::array<float, 16U>> inverse_binds;
    inverse_binds.reserve(nodes.size() + static_cast<std::size_t>(needs_rigid));
    skin.joints.reserve(inverse_binds.capacity());
    for (const auto& [id, node] : nodes) {
        const auto& world = rest_pose.value().world.at(id);
        if (!unit_scale(world.scale) || !unit_scale(node.rest.scale))
            return Result::failure(validation("animated GLB requires unit joint scales"));
        const auto q = world.rotation.normalized();
        const core::Quaternion inverse{-q.x, -q.y, -q.z, q.w};
        const auto x = inverse.rotate({1.0, 0.0, 0.0});
        const auto y = inverse.rotate({0.0, 1.0, 0.0});
        const auto z = inverse.rotate({0.0, 0.0, 1.0});
        const auto t = finite_vec3(inverse.rotate(world.translation * -1.0), "inverse bind translation");
        if (!t) return Result::failure(t.error());
        inverse_binds.push_back({static_cast<float>(x.x), static_cast<float>(x.y), static_cast<float>(x.z), 0.0F,
            static_cast<float>(y.x), static_cast<float>(y.y), static_cast<float>(y.z), 0.0F,
            static_cast<float>(z.x), static_cast<float>(z.y), static_cast<float>(z.z), 0.0F,
            t.value()[0], t.value()[1], t.value()[2], 1.0F});

        SkinJoint joint;
        joint.name = node.semantic_type.empty() ? "Joint " + std::to_string(id.value) : node.semantic_type;
        joint.rest = node.rest;
        joint.source_id = id.value;
        joint.bind = world;
        if (node.parent) joint.parent = indices.at(*node.parent);
        std::vector<std::array<float, 3U>> translations;
        std::vector<std::array<float, 4U>> rotations;
        translations.reserve(samples.size());
        rotations.reserve(samples.size());
        for (const auto& sample : samples) {
            const auto local_override = sample.find(id);
            const auto& local = local_override == sample.end() ? node.rest : local_override->second;
            const auto translation = finite_vec3(local.translation, "animated joint translation");
            if (!translation) return Result::failure(translation.error());
            if (!local.rotation.normalizable() || !unit_scale(local.scale))
                return Result::failure(validation("animated GLB requires finite rotations and unit joint scales"));
            const auto r = local.rotation.normalized();
            translations.push_back(translation.value());
            rotations.push_back({static_cast<float>(r.x), static_cast<float>(r.y),
                                 static_cast<float>(r.z), static_cast<float>(r.w)});
        }
        auto translation = append_skin_accessor(buffer, views, accessors, translations, "VEC3");
        if (!translation) return Result::failure(translation.error());
        auto rotation_accessor = append_skin_accessor(buffer, views, accessors, rotations, "VEC4");
        if (!rotation_accessor) return Result::failure(rotation_accessor.error());
        joint.animation_accessors.emplace(translation.value(), rotation_accessor.value());
        skin.joints.push_back(std::move(joint));
    }
    for (std::size_t i = 0; i < skin.joints.size(); ++i) {
        if (const auto parent = skin.joints[i].parent) skin.joints[*parent].children.push_back(i);
    }
    if (needs_rigid) {
        skin.rigid_influences.emplace();
        skin.rigid_influences->joints[0] = static_cast<std::uint16_t>(skin.joints.size());
        skin.rigid_influences->weights[0] = 1.0F;
        skin.joints.push_back({"Rigid vertices", core::Transform::identity(), {}, {}, {}});
        inverse_binds.push_back({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    }
    const auto matrices = append_skin_accessor(buffer, views, accessors, inverse_binds, "MAT4");
    if (!matrices) return Result::failure(matrices.error());
    skin.inverse_binds = matrices.value();
    return Result::success(std::move(skin));
}

core::Result<void> append_skin_attributes(const GltfSkin& skin, const production::RenderMeshArtifact& mesh,
    std::vector<std::uint8_t>& buffer, std::vector<BufferView>& views, std::vector<Accessor>& accessors,
    PrimitiveRecord& primitive) {
    using Result = core::Result<void>;
    for (std::size_t set = 0; set < (skin.second_weight_set ? 2U : 1U); ++set) {
        std::vector<std::array<std::uint16_t, 4U>> joints;
        std::vector<std::array<float, 4U>> weights;
        joints.reserve(mesh.vertices.size());
        weights.reserve(mesh.vertices.size());
        for (const auto& vertex : mesh.vertices) {
            const auto entry = skin.influences.find(vertex.source_vertex);
            const auto* source = entry != skin.influences.end() ? &entry->second :
                skin.rigid_influences ? &*skin.rigid_influences : nullptr;
            if (!source) return Result::failure(validation("glTF render vertex is missing its accepted influences"));
            const auto index = 4U * set;
            joints.push_back({source->joints[index], source->joints[index + 1U],
                              source->joints[index + 2U], source->joints[index + 3U]});
            weights.push_back({source->weights[index], source->weights[index + 1U],
                               source->weights[index + 2U], source->weights[index + 3U]});
        }
        const auto joint_stream = append_skin_accessor(buffer, views, accessors, joints, "VEC4", kGlUnsignedShort, kGlArrayBuffer);
        if (!joint_stream) return Result::failure(joint_stream.error());
        const auto weight_stream = append_skin_accessor(buffer, views, accessors, weights, "VEC4", kGlFloat, kGlArrayBuffer);
        if (!weight_stream) return Result::failure(weight_stream.error());
        primitive.skin_accessors[set].emplace(joint_stream.value(), weight_stream.value());
    }
    return Result::success();
}

void append_skin_animation_json(std::ostringstream& json, const GltfSkin& skin, std::size_t joint_base,
                                const GltfRigAnimation& animation) {
    json << "  \"skins\":[{\"inverseBindMatrices\":" << skin.inverse_binds << ",\"joints\":[";
    for (std::size_t i = 0U; i < skin.joints.size(); ++i) {
        if (i) json << ',';
        json << joint_base + i;
    }
    json << "]}],\n  \"animations\":[{\"name\":\""
         << (animation.retarget() ? "Retargeted IK/FK" : "Authored IK/FK") << "\",\"samplers\":[";
    bool first = true;
    for (const auto& joint : skin.joints) {
        if (!joint.animation_accessors) continue;
        const auto [translation, rotation] = *joint.animation_accessors;
        for (const auto output : {translation, rotation}) {
            if (!first) json << ',';
            first = false;
            json << "{\"input\":" << skin.times << ",\"output\":" << output << ",\"interpolation\":\"STEP\"}";
        }
    }
    json << "],\"channels\":[";
    std::size_t sampler = 0U;
    for (std::size_t i = 0U; i < skin.joints.size(); ++i) {
        if (!skin.joints[i].animation_accessors) continue;
        for (const auto path : {"translation", "rotation"}) {
            if (sampler) json << ',';
            json << "{\"sampler\":" << sampler++ << ",\"target\":{\"node\":" << joint_base + i
                 << ",\"path\":\"" << path << "\"}}";
        }
    }
    json << "],\"extras\":{\"cartographer_first_tick\":\"" << animation.first().tick
         << "\",\"cartographer_ticks_per_second\":" << animation.first().ticks_per_second
         << ",\"cartographer_accepted_rig\":\"" << json_escape(animation.rig_identity()) << '"';
    if (const auto& saved = animation.saved_clip())
        json << ",\"cartographer_clip_name\":\"" << json_escape(saved->name)
             << "\",\"cartographer_clip_sha256\":\"" << saved->content_digest.hex()
             << "\",\"cartographer_baked_first_tick\":\"" << saved->baked_first_tick
             << "\",\"cartographer_baked_samples\":" << saved->baked_samples;
    if (const auto& retarget = animation.retarget()) {
        const auto& receipt = retarget->interval_receipt;
        json << std::setprecision(std::numeric_limits<double>::max_digits10)
             << ",\"cartographer_retarget\":{\"source_rig\":\"" << json_escape(retarget->source_rig)
             << "\",\"workspace_sha256\":\"" << retarget->workspace_digest.hex()
             << "\",\"source_rig_sha256\":\"" << retarget->source_rig_digest.hex()
             << "\",\"destination_rig_sha256\":\"" << retarget->destination_rig_digest.hex()
             << "\",\"source_rest_sha256\":\"" << receipt.source_digest.hex()
             << "\",\"destination_rest_sha256\":\"" << receipt.destination_digest.hex()
             << "\",\"map_sha256\":\"" << receipt.map_digest.hex()
             << "\",\"policy_sha256\":\"" << receipt.policy_digest.hex()
             << "\",\"interval_receipt_sha256\":\"" << receipt.receipt_digest.hex()
             << "\",\"translation_scale\":" << retarget->policy.translation_scale
             << ",\"max_position_residual\":" << receipt.max_position_residual
             << ",\"max_orientation_residual\":" << receipt.max_orientation_residual
             << ",\"joint_map\":[";
        for (std::size_t i = 0U; i < retarget->mapping.entries.size(); ++i) {
            if (i) json << ',';
            const auto& pair = retarget->mapping.entries[i];
            json << "[\"" << pair.source.value << "\",\"" << pair.target.value << "\"]";
        }
        const auto append_unmapped = [&](const char* name, const std::vector<kinematic::JointId>& joints) {
            json << "],\"" << name << "\":[";
            for (std::size_t i = 0U; i < joints.size(); ++i) {
                if (i) json << ',';
                json << '"' << joints[i].value << '"';
            }
        };
        append_unmapped("unmapped_source_joints", receipt.unmapped_source_joints);
        append_unmapped("unmapped_destination_joints", receipt.unmapped_target_joints);
        json << ']';
        if (const auto& proposal = retarget->root_proposal) {
            json << ",\"root_motion_proposal\":{\"source_root\":\"" << retarget->policy.root.value
                 << "\",\"samples\":[";
            for (std::size_t i = 0U; i < proposal->times.size(); ++i) {
                if (i) json << ',';
                const auto& t = proposal->translations[i];
                const auto& q = proposal->rotations[i];
                json << "{\"tick\":\"" << proposal->times[i].tick << "\",\"translation\":[" << t.x << ',' << t.y << ',' << t.z
                     << "],\"rotation\":[" << q.x << ',' << q.y << ',' << q.z << ',' << q.w << "]}";
            }
            json << "]}";
        }
        json << '}';
    }
    json << "}}],\n";
}

void write_u32_le(std::ofstream &output, std::uint32_t value) {
    const std::array<std::uint8_t, 4U> bytes{
        static_cast<std::uint8_t>(value & 0xffU),
        static_cast<std::uint8_t>((value >> 8U) & 0xffU),
        static_cast<std::uint8_t>((value >> 16U) & 0xffU),
        static_cast<std::uint8_t>((value >> 24U) & 0xffU),
    };
    output.write(reinterpret_cast<const char *>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
}

} // namespace

namespace {
core::Result<GltfExportScope> resolve_scope_objects(
    const project::ProjectDocument& document, std::optional<scene::ObjectId> root);
} // namespace

// Imported skins are not written by this exporter yet; a scope that contains
// one is refused rather than exported without its rig.
core::Result<GltfExportScope> resolve_gltf_export_scope(
    const project::ProjectDocument& document, std::optional<scene::ObjectId> root) {
    auto scope = resolve_scope_objects(document, root);
    if (!scope) return scope;
    for (const auto& [identity, entry] : document.imported_skins()) {
        static_cast<void>(identity);
        const auto skin = project::ImportedSkin::deserialize(entry.bytes);
        if (!skin || scope.value().objects.contains(skin.value().skinned_object))
            return core::Result<GltfExportScope>::failure(validation(
                "The export scope contains an imported skin; exporting it would drop the rig."));
    }
    return scope;
}

namespace {
core::Result<GltfExportScope> resolve_scope_objects(
    const project::ProjectDocument& document, std::optional<scene::ObjectId> root) {
    using Result = core::Result<GltfExportScope>;
    GltfExportScope scope;
    const auto objects = document.scene().objects_sorted();
    if (!root) {
        for (const auto& object : objects) scope.objects.insert(object.id);
        for (const auto& entry : document.meshes()) scope.mesh_assets.insert(entry.first);
        return Result::success(std::move(scope));
    }
    if (!document.scene().find(*root)) {
        return Result::failure({ErrorCode::not_found, "The selected export root is missing from the saved scene."});
    }
    std::map<scene::ObjectId, std::vector<scene::ObjectId>> children;
    for (const auto& object : objects) {
        if (object.parent) children[*object.parent].push_back(object.id);
    }
    std::vector<scene::ObjectId> pending{*root};
    while (!pending.empty()) {
        const auto id = pending.back();
        pending.pop_back();
        const auto* object = document.scene().find(id);
        if (!object || !scope.objects.insert(id).second) {
            return Result::failure(validation("The selected export hierarchy is missing a node or contains a cycle."));
        }
        if (object->mesh_asset) scope.mesh_assets.insert(*object->mesh_asset);
        const auto descendants = children.find(id);
        if (descendants != children.end()) pending.insert(pending.end(), descendants->second.begin(), descendants->second.end());
    }
    if (scope.mesh_assets.empty()) {
        return Result::failure(validation("The selected export hierarchy contains no mesh assets."));
    }
    return Result::success(std::move(scope));
}
} // namespace

namespace {

struct UsdaStreams {
    std::span<const std::uint8_t> buffer;
    std::span<const BufferView> views;
    std::span<const Accessor> accessors;

    template <typename T>
    T read(std::size_t accessor, std::size_t index) const {
        T value{};
        const auto offset = views[accessors[accessor].buffer_view].offset + index * sizeof(T);
        std::memcpy(&value, buffer.data() + offset, sizeof(T));
        return value;
    }

    std::uint32_t index(std::size_t accessor, std::size_t position) const {
        return accessors[accessor].component_type == kGlUnsignedShort ? read<std::uint16_t>(accessor, position)
                                                                      : read<std::uint32_t>(accessor, position);
    }
};

class BoundedUsdaOutput final : public std::streambuf {
public:
    explicit BoundedUsdaOutput(std::streambuf& target) : target_(target) {}

protected:
    std::streamsize xsputn(const char* bytes, std::streamsize size) override {
        if (size < 0 || static_cast<std::uint64_t>(size) > kMaxExportJsonBytes - written_) return 0;
        const auto count = target_.sputn(bytes, size);
        written_ += static_cast<std::size_t>(count);
        return count;
    }

    int_type overflow(int_type ch) override {
        if (traits_type::eq_int_type(ch, traits_type::eof())) return traits_type::not_eof(ch);
        if (written_ == kMaxExportJsonBytes) return traits_type::eof();
        const auto result = target_.sputc(traits_type::to_char_type(ch));
        if (!traits_type::eq_int_type(result, traits_type::eof())) ++written_;
        return result;
    }

    int sync() override { return target_.pubsync(); }

private:
    std::streambuf& target_;
    std::size_t written_ = 0U;
};

template <typename Append>
void usda_array(std::ostream& out, std::size_t count, Append append) {
    out << '[';
    for (std::size_t i = 0U; i < count; ++i) {
        if (i) out << ',';
        append(i);
    }
    out << ']';
}

template <typename T, std::size_t N>
void usda_tuple(std::ostream& out, const std::array<T, N>& values) {
    out << '(';
    for (std::size_t i = 0U; i < N; ++i) {
        if (i) out << ',';
        out << values[i];
    }
    out << ')';
}

void usda_matrix(std::ostream& out, const core::Transform& frame) {
    const auto row = [&](core::Vec3d v, double w) { usda_tuple(out, std::array{v.x, v.y, v.z, w}); };
    out << '(';
    row(frame.rotation.rotate({frame.scale.x, 0, 0}), 0.0); out << ',';
    row(frame.rotation.rotate({0, frame.scale.y, 0}), 0.0); out << ',';
    row(frame.rotation.rotate({0, 0, frame.scale.z}), 0.0); out << ',';
    row(frame.translation, 1.0);
    out << ')';
}

bool append_usda_skeleton(std::ostream& out, const GltfSkin& skin, const UsdaStreams& streams,
    const GltfRigAnimation& animation, std::vector<std::size_t>& palette) {
    std::vector<std::size_t> ordered, pending;
    std::vector<std::string> paths(skin.joints.size());
    palette.resize(skin.joints.size());
    for (std::size_t i = skin.joints.size(); i != 0U; --i)
        if (!skin.joints[i - 1U].parent) pending.push_back(i - 1U);
    std::size_t path_bytes = 0U;
    while (!pending.empty()) {
        const auto index = pending.back();
        pending.pop_back();
        const auto& joint = skin.joints[index];
        auto name = joint.source_id ? "j_" + std::to_string(joint.source_id) : std::string("rigid");
        if (joint.parent) name = paths[*joint.parent] + '/' + name;
        if (name.size() > kMaxExportBufferBytes - path_bytes) return false;
        path_bytes += name.size();
        paths[index] = std::move(name);
        palette[index] = ordered.size();
        ordered.push_back(index);
        pending.insert(pending.end(), joint.children.rbegin(), joint.children.rend());
    }
    const auto joints = [&] {
        usda_array(out, ordered.size(), [&](std::size_t i) { out << '"' << paths[ordered[i]] << '"'; });
    };
    out << "def Skeleton \"Skeleton\" (prepend apiSchemas = [\"SkelBindingAPI\"]) {\n"
        << "uniform token[] joints = "; joints();
    out << "\ncustom uint64[] cartographer:jointIds = ";
    usda_array(out, ordered.size(), [&](std::size_t i) { out << skin.joints[ordered[i]].source_id; });
    out << "\nuniform matrix4d[] bindTransforms = ";
    usda_array(out, ordered.size(), [&](std::size_t i) { usda_matrix(out, skin.joints[ordered[i]].bind); });
    out << "\nuniform matrix4d[] restTransforms = ";
    usda_array(out, ordered.size(), [&](std::size_t i) { usda_matrix(out, skin.joints[ordered[i]].rest); });
    out << "\nrel skel:animationSource = </CartoRig/Skeleton/Animation>\n"
        << "def SkelAnimation \"Animation\" {\nuniform token[] joints = "; joints();
    out << "\nhalf3[] scales = ";
    usda_array(out, ordered.size(), [&](std::size_t) { out << "(1,1,1)"; });
    if (!out) return false;

    // Use USD's recommended safe time step for jump discontinuities. Pairs
    // preserve exact authored ticks and approximate held values in linear readers.
    constexpr double guard = 2.0 * std::numeric_limits<double>::epsilon() * 1'000'000.0 * 10.0;
    const auto channels = [&](const char* declaration, auto emit) {
        out << '\n' << declaration << ".timeSamples = {\n";
        const auto sample = [&](std::size_t i, double time) {
            out << time << ": ";
            usda_array(out, ordered.size(), [&](std::size_t j) { emit(skin.joints[ordered[j]], i); });
            out << ",\n";
        };
        for (std::size_t i = 0; i < animation.samples().size(); ++i) {
            sample(i, static_cast<double>(i));
            if (i + 1U != animation.samples().size()) sample(i, static_cast<double>(i + 1U) - guard);
            if (!out) return false;
        }
        out << "}\n";
        return true;
    };
    if (!channels("float3[] translations", [&](const SkinJoint& joint, std::size_t sample) {
        if (!joint.animation_accessors) out << "(0,0,0)";
        else usda_tuple(out, streams.read<std::array<float, 3U>>(joint.animation_accessors->first, sample));
    }) || !channels("quatf[] rotations", [&](const SkinJoint& joint, std::size_t sample) {
        if (!joint.animation_accessors) out << "(1,0,0,0)";
        else {
            const auto q = streams.read<std::array<float, 4U>>(joint.animation_accessors->second, sample);
            usda_tuple(out, std::array{q[3], q[0], q[1], q[2]});
        }
    })) return false;
    out << "}\n}\n";
    return true;
}

bool append_usda_mesh(std::ostream& out, const MeshRecord& mesh, const UsdaStreams& streams,
    std::span<const std::size_t> palette, GltfExportReport& report) {
    for (std::size_t part = 0; part < mesh.primitives.size(); ++part) {
        const auto& primitive = mesh.primitives[part];
        const auto& points = streams.accessors[primitive.position_accessor];
        const auto index_count = streams.accessors[primitive.index_accessor].count;
        constexpr auto missing = std::numeric_limits<std::uint32_t>::max();
        std::vector<std::uint32_t> remap(points.count, missing), vertices, indices;
        indices.reserve(index_count);
        for (std::size_t i = 0; i < index_count; ++i) {
            const auto source = streams.index(primitive.index_accessor, i);
            auto& index = remap.at(source);
            if (index == missing) {
                index = static_cast<std::uint32_t>(vertices.size());
                vertices.push_back(source);
            }
            indices.push_back(index);
        }
        const bool skinned = !palette.empty() && primitive.skin_accessors[0].has_value();
        const bool use_material = primitive.usda_preview && !primitive.color_accessor;
        out << "def Mesh \"Part_" << part << '"';
        if (skinned || use_material) {
            out << " (prepend apiSchemas = [";
            if (skinned) out << "\"SkelBindingAPI\"";
            if (skinned && use_material) out << ',';
            if (use_material) out << "\"MaterialBindingAPI\"";
            out << "])";
        }
        out << " {\nuniform token subdivisionScheme = \"none\"\nuniform bool doubleSided = true\n"
            << "custom uint64 cartographer:meshId = " << mesh.source_id << '\n';
        if (use_material) out << "rel material:binding = </CartoRig/Looks/Material_" << primitive.material << ">\n";
        if (primitive.slot) out << "custom uint cartographer:materialSlot = " << *primitive.slot << '\n';
        out << "int[] faceVertexCounts = ";
        usda_array(out, indices.size() / 3U, [&](std::size_t) { out << '3'; });
        out << "\nint[] faceVertexIndices = ";
        usda_array(out, indices.size(), [&](std::size_t i) { out << indices[i]; });
        out << "\npoint3f[] points = ";
        usda_array(out, vertices.size(), [&](std::size_t i) { usda_tuple(out, streams.read<std::array<float, 3U>>(primitive.position_accessor, vertices[i])); });
        out << "\nfloat3[] extent = [";
        usda_tuple(out, points.minimum); out << ','; usda_tuple(out, points.maximum);
        out << "]\nnormal3f[] normals = ";
        usda_array(out, vertices.size(), [&](std::size_t i) { usda_tuple(out, streams.read<std::array<float, 3U>>(primitive.normal_accessor, vertices[i])); });
        out << " (interpolation = \"vertex\")\n";
        if (primitive.uv_accessor) {
            out << "texCoord2f[] primvars:st = ";
            usda_array(out, vertices.size(), [&](std::size_t i) { usda_tuple(out, streams.read<std::array<float, 2U>>(*primitive.uv_accessor, vertices[i])); });
            out << " (interpolation = \"vertex\")\n";
        }
        if (primitive.color_accessor) {
            out << "color3f[] primvars:displayColor = ";
            usda_array(out, vertices.size(), [&](std::size_t i) {
                const auto c = streams.read<std::array<float, 4U>>(*primitive.color_accessor, vertices[i]);
                usda_tuple(out, std::array{c[0], c[1], c[2]});
            });
            out << " (interpolation = \"vertex\")\nfloat[] primvars:displayOpacity = ";
            usda_array(out, vertices.size(), [&](std::size_t i) { out << streams.read<std::array<float, 4U>>(*primitive.color_accessor, vertices[i])[3]; });
            out << " (interpolation = \"vertex\")\n";
        }
        if (!primitive.triangle_faces.empty()) {
            out << "custom uint64[] cartographer:triangleFaces = ";
            usda_array(out, primitive.triangle_faces.size(), [&](std::size_t i) { out << primitive.triangle_faces[i].value; });
            out << '\n';
        }
        if (skinned) {
            out << "rel skel:skeleton = </CartoRig/Skeleton>\n"
                << "matrix4d primvars:skel:geomBindTransform = ((1,0,0,0),(0,1,0,0),(0,0,1,0),(0,0,0,1))\n";
            const auto element_size = primitive.skin_accessors[1] ? 8U : 4U;
            const auto settings = " (\ninterpolation = \"vertex\"\nelementSize = ";
            out << "int[] primvars:skel:jointIndices = ";
            usda_array(out, vertices.size() * element_size, [&](std::size_t i) {
                const auto k = i % element_size;
                const auto source = streams.read<std::array<std::uint16_t, 4U>>(primitive.skin_accessors[k / 4U]->first, vertices[i / element_size]);
                out << palette[source[k % 4U]];
            });
            out << settings << element_size << "\n)\nfloat[] primvars:skel:jointWeights = ";
            usda_array(out, vertices.size() * element_size, [&](std::size_t i) {
                const auto k = i % element_size;
                out << streams.read<std::array<float, 4U>>(primitive.skin_accessors[k / 4U]->second, vertices[i / element_size])[k % 4U];
            });
            out << settings << element_size << "\n)\n";
        }
        out << "}\n";
        if (!out) return false;
        ++report.meshes;
        report.vertices += vertices.size();
        report.triangles += indices.size() / 3U;
    }
    return true;
}

std::size_t append_usda_materials(std::ostream& out, const std::vector<MeshRecord>& meshes) {
    std::map<std::size_t, detail::UsdaPreviewSurface> materials;
    for (const auto& mesh : meshes) {
        for (const auto& part : mesh.primitives) {
            if (part.usda_preview && !part.color_accessor) materials.try_emplace(part.material, *part.usda_preview);
        }
    }
    if (materials.empty()) return 0U;
    out << "def Scope \"Looks\" {\n";
    for (const auto& [index, surface] : materials) {
        const auto& color = surface.diffuse_opacity;
        const auto& emission = surface.emission;
        out << "def Material \"Material_" << index << "\" {\n"
            << "token outputs:surface.connect = </CartoRig/Looks/Material_" << index << "/Preview.outputs:surface>\n"
            << "def Shader \"Preview\" {\nuniform token info:id = \"UsdPreviewSurface\"\ncolor3f inputs:diffuseColor = ";
        usda_tuple(out, std::array{color.x, color.y, color.z});
        out << "\ncolor3f inputs:emissiveColor = "; usda_tuple(out, std::array{emission.x, emission.y, emission.z});
        out << "\nfloat inputs:metallic = " << surface.metallic << "\nfloat inputs:roughness = " << surface.roughness
            << "\nfloat inputs:ior = " << surface.ior << "\nfloat inputs:opacity = " << color.w
            << "\nfloat inputs:opacityThreshold = " << surface.opacity_threshold << "\nfloat inputs:clearcoat = " << surface.clearcoat
            << "\nfloat inputs:clearcoatRoughness = " << surface.clearcoat_roughness << "\ntoken outputs:surface\n}\n}\n";
    }
    out << "}\n";
    return materials.size();
}

core::Result<void> write_animated_usda(const std::filesystem::path& path, const UsdaStreams& streams,
    const std::vector<NodeRecord>& nodes, const std::vector<MeshRecord>& meshes, std::size_t root,
    const GltfSkin& skin, const GltfRigAnimation& animation, bool z_up, GltfExportReport& report) {
    using Result = core::Result<void>;
    const auto stage = temporary_path(path);
    struct StageCleanup {
        const std::filesystem::path& path;
        ~StageCleanup() { std::error_code ignored; std::filesystem::remove(carto_io_native_path(path), ignored); }
    } cleanup{stage};
    std::ofstream file(carto_io_native_path(stage), std::ios::binary | std::ios::trunc);
    if (!file) return Result::failure(io_error("could not stage animated USDA output"));
    BoundedUsdaOutput buffer(*file.rdbuf());
    std::ostream out(&buffer);
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10)
        << "#usda 1.0\n(\ndefaultPrim = \"CartoRig\"\nmetersPerUnit = 1\nupAxis = \"" << (z_up ? 'Z' : 'Y')
        << "\"\nstartTimeCode = 0\nendTimeCode = " << animation.samples().size() - 1U
        << "\ntimeCodesPerSecond = " << animation.first().ticks_per_second
        << "\nframesPerSecond = " << animation.first().ticks_per_second << "\n)\n"
        << "def SkelRoot \"CartoRig\" (kind = \"component\") {\n"
        << "custom int64 cartographer:firstTick = " << animation.first().tick
        << "\ncustom string cartographer:acceptedRig = \"" << json_escape(animation.rig_identity())
        << "\"\ncustom string cartographer:sourceSHA256 = \"" << animation.source_digest().hex() << "\"\n";
    if (const auto& clip = animation.saved_clip())
        out << "custom string cartographer:clipName = \"" << json_escape(clip->name)
            << "\"\ncustom string cartographer:clipSHA256 = \"" << clip->content_digest.hex()
            << "\"\ncustom int64 cartographer:bakedFirstTick = " << clip->baked_first_tick
            << "\ncustom uint cartographer:bakedSampleCount = " << clip->baked_samples << '\n';
    if (const auto& retarget = animation.retarget()) {
        out << "custom string cartographer:retargetReceiptSHA256 = \"" << retarget->interval_receipt.receipt_digest.hex() << "\"\n";
        if (const auto& proposal = retarget->root_proposal) {
            out << "custom double3[] cartographer:rootTranslationProposal = ";
            usda_array(out, proposal->translations.size(), [&](std::size_t i) {
                const auto t = proposal->translations[i]; usda_tuple(out, std::array{t.x, t.y, t.z});
            });
            out << "\ncustom quatd[] cartographer:rootRotationProposal = ";
            usda_array(out, proposal->rotations.size(), [&](std::size_t i) {
                const auto q = proposal->rotations[i]; usda_tuple(out, std::array{q.w, q.x, q.y, q.z});
            });
            out << '\n';
        }
    }
    report.materials = append_usda_materials(out, meshes);
    std::vector<std::size_t> palette;
    if (!append_usda_skeleton(out, skin, streams, animation, palette))
        return Result::failure(io_error("could not write bounded USDA skeleton and animation"));

    std::vector<std::vector<std::size_t>> children(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) if (nodes[i].parent) children[*nodes[i].parent].push_back(i);
    struct Visit { std::size_t index; bool closing = false; };
    std::vector<Visit> pending{{root, false}};
    while (!pending.empty()) {
        const auto visit = pending.back();
        pending.pop_back();
        if (visit.closing) { out << "}\n"; continue; }
        const auto& node = nodes[visit.index];
        if (visit.index != root) out << "def Xform \"Object_" << node.id.value << "\" {\n";
        out << "custom uint64 cartographer:objectId = " << node.id.value
            << "\ncustom string cartographer:objectName = \"" << json_escape(node.name) << "\"\n"
            << "custom bool cartographer:locked = " << (node.locked ? "true" : "false") << '\n'
            << "matrix4d xformOp:transform = ";
        usda_matrix(out, node.transform);
        out << "\nuniform token[] xformOpOrder = [\"xformOp:transform\"]\n";
        if (!node.visible) out << "token visibility = \"invisible\"\n";
        if (node.mesh && !append_usda_mesh(out, meshes[*node.mesh], streams,
                visit.index == root ? std::span<const std::size_t>(palette) : std::span<const std::size_t>{}, report))
            return Result::failure(io_error("could not write bounded USDA mesh geometry"));
        if (!out) return Result::failure(io_error("animated USDA exceeds its output bound"));
        pending.push_back({visit.index, true});
        for (auto i = children[visit.index].rbegin(); i != children[visit.index].rend(); ++i) pending.push_back({*i, false});
    }
    out.flush();
    if (!out) return Result::failure(io_error("animated USDA could not be written within its byte bound"));
    file.close();
    if (!file) return Result::failure(io_error("animated USDA output could not be closed"));
    return atomic_replace(stage, path);
}

} // namespace

static core::Result<GltfExportReport> export_interchange(const project::ProjectDocument &document,
                                                         const std::filesystem::path &path,
                                                         bool binary_container,
                                                         const GltfExportOptions &export_options,
                                                         bool usd_ascii = false) {
    std::lock_guard lock(g_gltf_export_mutex);
    if (path.empty() || path.filename().empty()) {
        return core::Result<GltfExportReport>::failure(
            invalid("glTF export path must name a file"));
    }
    if (usd_ascii && (!export_options.rig_animation || path.extension() != ".usda"))
        return core::Result<GltfExportReport>::failure(invalid("animated USD export requires a prepared animation and a .usda path"));
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code parent_error;
        const bool parent_exists = std::filesystem::exists(carto_io_native_path(parent), parent_error);
        if (parent_error || !parent_exists ||
            !std::filesystem::is_directory(parent, parent_error) || parent_error) {
            return core::Result<GltfExportReport>::failure(
                io_error("glTF export parent directory is unavailable"));
        }
    }
    if (auto valid = document.validate(); !valid) {
        return core::Result<GltfExportReport>::failure(
            valid.error().with_context("glTF export source project"));
    }
    const auto resolved_scope = resolve_gltf_export_scope(document, export_options.subtree_root);
    if (!resolved_scope) return core::Result<GltfExportReport>::failure(resolved_scope.error());
    const auto& scope = resolved_scope.value();
    const bool subtree_export = export_options.subtree_root.has_value();
    if (scope.mesh_assets.empty()) {
        return core::Result<GltfExportReport>::failure(
            validation("glTF export requires at least one mesh asset"));
    }

    const auto& catalog = document.material_catalog();
    const bool export_materials = !catalog.empty();
    if ((!export_options.rig_animation && !document.accepted_autorigs().empty()) || !document.unadmitted_mode_key_drafts().empty() ||
        !document.kinematic_graphs().empty() || !document.pose_libraries().empty() ||
        !document.rig_module_templates().empty() || !document.garment_assets().empty()) {
        return core::Result<GltfExportReport>::failure(validation(
            "glTF export cannot preserve the authored rig or deformation records"));
    }
    const auto canonical = document.serialize();
#ifndef CARTOGRAPHER_PROJECT_TEXT_LIMIT_BYTES
#define CARTOGRAPHER_PROJECT_TEXT_LIMIT_BYTES 134217728ULL
#endif
    if (canonical.size() > CARTOGRAPHER_PROJECT_TEXT_LIMIT_BYTES)
        return core::Result<GltfExportReport>::failure(
            validation("glTF export source identity exceeds the configured project size limit"));
    const auto document_digest = assets::sha256(
        {reinterpret_cast<const std::uint8_t *>(canonical.data()), canonical.size()});
    if (export_options.rig_animation && (!binary_container || export_options.subtree_root != export_options.rig_animation->object() ||
        export_options.rig_animation->source_digest() != document_digest))
        return core::Result<GltfExportReport>::failure(validation(
            "animated GLB requires the saved control workspace and its owning export root"));
    const auto aging_in_scope = [&](scene::ObjectId id) {
        if (scope.objects.contains(id)) return true;
        const auto* object = document.scene().find(id);
        return object && object->mesh_asset && scope.mesh_assets.contains(*object->mesh_asset);
    };
    const bool has_aging = std::any_of(document.aging_layers().begin(), document.aging_layers().end(),
        [&](const auto& entry) { return aging_in_scope(entry.first); });
    const auto required_sculpts = static_cast<std::size_t>(std::count_if(
        document.sculpt_stacks().begin(), document.sculpt_stacks().end(),
        [&](const auto& entry) { return scope.mesh_assets.contains(entry.first); }));
    // A position patch is the only accepted override: topology, attributes,
    // material assignments and the authoritative document remain unchanged.
    // Require complete coverage, including no-op stacks, to avoid silent loss.
    if (export_options.evaluated_sculpt.size() != required_sculpts)
        return core::Result<GltfExportReport>::failure(validation(
            "glTF export requires an evaluated position product for every sculpt stack"));
    std::map<std::uint64_t, geometry::EditableMesh> sculpt_meshes;
    for (const auto& [mesh_id, product] : export_options.evaluated_sculpt) {
        const auto& patch = product.positions;
        const auto source = document.meshes().find(mesh_id);
        const auto stack = document.sculpt_stacks().find(mesh_id);
        if (!scope.mesh_assets.contains(mesh_id) || source == document.meshes().end() ||
            stack == document.sculpt_stacks().end() ||
            product.source_document_digest != document_digest || product.stack_digest != stack->second.digest ||
            patch.expected_revision != source->second.revision())
            return core::Result<GltfExportReport>::failure(validation(
                "glTF evaluated sculpt does not match a source mesh and stack"));
        auto copy = source->second;
        if (!patch.vertex_changes.empty()) {
            if (has_aging)
                return core::Result<GltfExportReport>::failure(validation(
                    "glTF evaluated sculpt with aging appearance requires rebaking"));
            for (const auto& [id, layer] : copy.attributes().layers()) {
                (void)layer;
                if (id == "cartographer.normal0" || id.starts_with("cartographer.tangent."))
                    return core::Result<GltfExportReport>::failure(validation(
                        "glTF evaluated sculpt cannot preserve authored normals or tangents"));
            }
            if (auto applied = copy.apply_patch(patch); !applied)
                return core::Result<GltfExportReport>::failure(applied.error().with_context(
                    "glTF evaluated sculpt position patch"));
        }
        sculpt_meshes.emplace(mesh_id, std::move(copy));
    }
    const auto effective_mesh = [&](std::uint64_t id, const geometry::EditableMesh& source)
        -> const geometry::EditableMesh& {
        const auto found = sculpt_meshes.find(id);
        return found == sculpt_meshes.end() ? source : found->second;
    };
    std::map<std::uint64_t, std::set<attributes::UvSetId>> authored_tangent_sets;
    // One authored color4 layer per mesh travels as COLOR_0 (linear RGBA).
    std::map<std::uint64_t, std::string> color_layers;
    bool has_edge_sharp_marks = false;
    bool has_legacy_condition_slots = false;
    for (const auto& [mesh_id, source_mesh] : document.meshes()) {
        if (!scope.mesh_assets.contains(mesh_id)) continue;
        const auto& mesh = effective_mesh(mesh_id, source_mesh);
        if (const auto* legacy = mesh.attributes().find(kLegacyConditionSlotLayer)) {
            const auto checked = validate_legacy_condition_slots(mesh, *legacy, export_materials);
            if (!checked) return core::Result<GltfExportReport>::failure(
                checked.error().with_context("glTF mesh " + std::to_string(mesh_id)));
            has_legacy_condition_slots = true;
        }
        for (const auto& [id, layer] : mesh.attributes().layers()) {
            if (id.starts_with("cartographer.tangent.") || id.starts_with("cartographer.tangent_uv.")) {
                const auto descriptor = std::find_if(mesh.uv_sets().descriptors().begin(),
                    mesh.uv_sets().descriptors().end(), [&](const auto& entry) {
                        const auto suffix = std::to_string(entry.first);
                        return id == "cartographer.tangent." + suffix ||
                               id == "cartographer.tangent_uv." + suffix;
                    });
                if (descriptor == mesh.uv_sets().descriptors().end())
                    return core::Result<GltfExportReport>::failure(validation(
                        "authored tangent has no matching UV set on mesh " + std::to_string(mesh_id)));
                const auto suffix = std::to_string(descriptor->first);
                const auto* tangent = mesh.attributes().find("cartographer.tangent." + suffix);
                const auto* original = mesh.attributes().find("cartographer.tangent_uv." + suffix);
                const auto* current = mesh.attributes().find(descriptor->second.layer_id);
                if (!tangent || !original || !current ||
                    tangent->descriptor.domain != attributes::AttributeDomain::corner ||
                    tangent->descriptor.type != attributes::AttributeType::vec4 ||
                    original->descriptor.domain != attributes::AttributeDomain::corner ||
                    original->descriptor.type != attributes::AttributeType::vec2 ||
                    current->descriptor.domain != attributes::AttributeDomain::corner ||
                    current->descriptor.type != attributes::AttributeType::vec2 ||
                    tangent->values.size() != current->values.size() ||
                    original->values.size() != current->values.size())
                    return core::Result<GltfExportReport>::failure(validation(
                        "authored tangent correspondence is incomplete on mesh " + std::to_string(mesh_id)));
                for (std::size_t i = 0; i < current->values.size(); ++i) {
                    const auto* before = std::get_if<core::Vec2d>(&original->values[i]);
                    const auto* now = std::get_if<core::Vec2d>(&current->values[i]);
                    if (!before || !now || before->x != now->x || before->y != now->y)
                        return core::Result<GltfExportReport>::failure(validation(
                            "authored tangent UV correspondence changed on mesh " + std::to_string(mesh_id)));
                }
                authored_tangent_sets[mesh_id].insert(descriptor->first);
            }
            if (layer.descriptor.type == attributes::AttributeType::color4) {
                if (layer.descriptor.domain != attributes::AttributeDomain::vertex &&
                    layer.descriptor.domain != attributes::AttributeDomain::corner)
                    return core::Result<GltfExportReport>::failure(validation(
                        "glTF COLOR_0 needs a vertex- or corner-domain color layer on mesh " + std::to_string(mesh_id)));
                if (!color_layers.emplace(mesh_id, id).second)
                    return core::Result<GltfExportReport>::failure(validation(
                        "glTF export carries one color layer per mesh; mesh " + std::to_string(mesh_id) +
                        " authors several"));
                continue;
            }
        }
        if (!export_materials && mesh.attributes().find("cartographer.material_slot") != nullptr)
            return core::Result<GltfExportReport>::failure(validation(
                "glTF export cannot preserve authored material slots without a catalog on mesh " + std::to_string(mesh_id)));
        const auto& uv_sets = mesh.uv_sets();
        if (!export_materials && (uv_sets.descriptors().size() > 1U ||
            (!uv_sets.descriptors().empty() && uv_sets.active_for_render() == nullptr)))
            return core::Result<GltfExportReport>::failure(validation(
                "glTF export cannot preserve all authored UV sets on mesh " + std::to_string(mesh_id)));
        for (const auto& [id, layer] : mesh.attributes().layers()) {
            // The shared render compiler applies marks to derived normals.
            // glTF carries the resulting normals, while source keeps the marks.
            const bool edge_sharp_marks = id == "cartographer.edge_sharp" &&
                layer.descriptor.domain == attributes::AttributeDomain::edge &&
                layer.descriptor.type == attributes::AttributeType::boolean;
            has_edge_sharp_marks = has_edge_sharp_marks || edge_sharp_marks;
            const bool declared_uv = std::any_of(uv_sets.descriptors().begin(),
                uv_sets.descriptors().end(), [&](const auto& entry) {
                    return id == entry.second.layer_id;
                });
            // Tangent pairs were validated above and every authored frame must
            // still be consumed below. Material primitives may select any
            // declared UV set; the existing report discloses unused streams.
            const bool authored_tangent = id.starts_with("cartographer.tangent.") ||
                id.starts_with("cartographer.tangent_uv.");
            const bool supported = id == "cartographer.normal0" ||
                id == "condition.material_region" || edge_sharp_marks ||
                id == kLegacyConditionSlotLayer ||
                (id == "cartographer.material_slot" && export_materials) ||
                declared_uv || authored_tangent ||
                (color_layers.contains(mesh_id) && color_layers.at(mesh_id) == id);
            if (!supported) {
                return core::Result<GltfExportReport>::failure(validation(
                    "glTF export cannot preserve attribute layer '" + id +
                    "' on mesh " + std::to_string(mesh_id)));
            }
        }
    }

    std::vector<std::uint8_t> buffer;
    std::vector<BufferView> views;
    std::vector<Accessor> accessors;
    std::optional<GltfSkin> skin;
    if (export_options.rig_animation) {
        auto projection = project_skin(document, scope, *export_options.rig_animation, buffer, views, accessors);
        if (!projection) return core::Result<GltfExportReport>::failure(projection.error());
        skin = std::move(projection).value();
    }
    std::vector<MeshRecord> meshes;
    meshes.reserve(scope.mesh_assets.size());
    std::map<std::uint64_t, std::size_t> mesh_indices;
    GltfExportReport report;
    report.path = path;
    report.source_revision = document.revision();
    report.objects = scope.objects.size();
    report.meshes = scope.mesh_assets.size();
    if (subtree_export) report.warnings.push_back("Export contains the selected hierarchy and its referenced meshes and materials.");
    if (skin) report.warnings.push_back(
        "Animation holds each evaluated IK/FK pose until the next exact tick. Editable control curves stay in the source project.");
    for (const auto& [object, layer] : document.aging_layers()) {
        if (aging_in_scope(object) && production::aging_needs_rebake(document, layer)) {
            return core::Result<GltfExportReport>::failure(validation("Aging appearance is stale. Re-bake or unlink the operation before exporting."));
        }
    }
    if (has_edge_sharp_marks) {
        report.warnings.push_back("Edge sharp marks stay editable in the .carto source. "
            "glTF/GLB exports the resolved corner normals.");
    }
    if (has_aging) report.warnings.push_back("Aging is exported as its supported baked material appearance; editable cause recipes and seed/operation identity remain in the .carto source, not glTF/GLB.");
    if (has_legacy_condition_slots) report.warnings.push_back(
        "Legacy CONDITION slot markers stay in the source project. glTF uses validated canonical material bindings.");
    if (!color_layers.empty()) report.warnings.push_back(
        "Vertex colors export as linear float32 COLOR_0; layer names, original domains and unreferenced vertex colors remain in the source project.");
    if (!sculpt_meshes.empty()) report.warnings.push_back(
        "Sculpt is exported as evaluated geometry; editable strokes remain in the source project.");
    bool any_active_uv = false;
    bool any_missing_uv = false;
    bool any_missing_tangent = false;
    bool any_material_regions = false;
    detail::GltfMaterialWriter material_writer(document, export_options, report);
    if (export_materials && !subtree_export) {
        auto prepared = material_writer.prepare_catalog();
        if (!prepared) return core::Result<GltfExportReport>::failure(prepared.error());
    }

    // One enclosing-project identity for the shared viewport/export compiler.
    const production::AuthoritativeSource source_identity{
        "gltf.export", document.revision(), document_digest};
    std::set<std::uint64_t> bound_meshes;
    if (subtree_export) {
        for (const auto& [region, assignment] : catalog.assignments()) {
            static_cast<void>(assignment);
            if (scope.mesh_assets.contains(region.mesh_asset)) bound_meshes.insert(region.mesh_asset);
        }
    }
    for (const auto &[mesh_id, source_mesh] : document.meshes()) {
        if (!scope.mesh_assets.contains(mesh_id)) continue;
        const auto& mesh = effective_mesh(mesh_id, source_mesh);
        auto remaining_authored_tangents = authored_tangent_sets[mesh_id];
        production::RenderMeshCompileOptions base_options;
        auto slots=production::authoring_material_slot_layer(mesh);
        if(!slots)return core::Result<GltfExportReport>::failure(slots.error());
        base_options.material_slot_layer=slots.value();
        const bool require_assignments = export_materials &&
            (!subtree_export || slots.value() || bound_meshes.contains(mesh_id));
        if (mesh.attributes().find("cartographer.normal0") != nullptr)
            base_options.normal_layer = "cartographer.normal0";
        if (const auto colors = color_layers.find(mesh_id); colors != color_layers.end())
            base_options.vertex_color_layer = colors->second;
        auto base = production::compile_render_mesh_artifact(source_identity, mesh, base_options);
        if (!base)
            return core::Result<GltfExportReport>::failure(base.error());
        if (require_assignments && (base.value().submeshes.size() > 128U || !slots.value()))
            return core::Result<GltfExportReport>::failure(validation(
                "glTF material catalog exceeds the 128-region limit or lacks an assigned face-region layer"));
        const auto material_regions = condition_material_regions(mesh);
        if (!material_regions)
            return core::Result<GltfExportReport>::failure(material_regions.error());
        any_material_regions = any_material_regions || material_regions.value().has_value();
        if (mesh.uv_sets().descriptors().size() > 1U)
            report.warnings.push_back("Each material primitive exports its bound UV sets; any unbound UV streams remain in the source project");
        MeshRecord record{
            mesh_id, source_mesh.revision().value(), slots.value().value_or(""),
            "cartographer-mesh-" + std::to_string(mesh_id), {}, material_regions.value()};
        struct Stream {
            production::RenderMeshArtifact artifact;
            PrimitiveRecord primitive;
        };
        std::map<std::vector<render::UvSetId>, Stream> streams;
        std::optional<std::vector<render::UvSetId>> two_uv_layout;
        bool saw_single_uv_layout = false;
        for (const auto &group : base.value().submeshes) {
            if (require_assignments && (!group.material_slot || *group.material_slot == 0U ||
                !catalog.assignments().contains({mesh_id, *group.material_slot})))
                return core::Result<GltfExportReport>::failure(validation(
                    "glTF material export requires an explicit assignment for every face region"));
            auto material = material_writer.material(mesh_id, group.material_slot);
            if (!material)
                return core::Result<GltfExportReport>::failure(
                    material.error().with_context("mesh asset " + std::to_string(mesh_id)));
            auto uv = material.value().uv;
            if (!uv)
                if (const auto *active = mesh.uv_sets().active_for_render())
                    uv = active->id;
            if (!uv && !mesh.uv_sets().descriptors().empty())
                return core::Result<GltfExportReport>::failure(validation(
                    "glTF material primitive requires an explicitly bound or active authored UV set"));
            auto uv_streams = material.value().uv_sets;
            if (uv && uv_streams.empty()) uv_streams.push_back(*uv);
            // The scene importer builds full corner-domain UV and tangent
            // layers for the mesh. Do not emit mixed layouts it cannot restore.
            if (uv_streams.size() > 1U) {
                if (saw_single_uv_layout || (two_uv_layout && *two_uv_layout != uv_streams))
                    return core::Result<GltfExportReport>::failure(validation(
                        "glTF reimport cannot preserve mixed primitive UV/tangent layouts on one mesh"));
                two_uv_layout = uv_streams;
            } else {
                if (two_uv_layout)
                    return core::Result<GltfExportReport>::failure(validation(
                        "glTF reimport cannot preserve mixed one- and two-UV primitives on one mesh"));
                saw_single_uv_layout = true;
            }
            auto found = streams.find(uv_streams);
            if (found == streams.end()) {
                auto options = base_options;
                options.uv_set = uv;
                if (uv_streams.size() > 1U) options.uv1_set = uv_streams[1];
                options.generate_tangents = uv.has_value();
                auto artifact =
                    production::compile_render_mesh_artifact(source_identity, mesh, options);
                if (!artifact && uv && !material.value().requires_tangent_frame) {
                    options.generate_tangents = false;
                    artifact =
                        production::compile_render_mesh_artifact(source_identity, mesh, options);
                    if (artifact)
                        any_missing_tangent = true;
                }
                if (!artifact)
                    return core::Result<GltfExportReport>::failure(
                        artifact.error().with_context("mesh asset " + std::to_string(mesh_id)));
                any_active_uv = any_active_uv || uv.has_value();
                any_missing_uv = any_missing_uv || !uv.has_value();
                const auto &source = artifact.value();
                // Consume the same corner-normal/UV seam splitting and tangent domains
                // used by the authoring viewport, rather than averaged compiled
                // normals.
                std::vector<core::Vec3d> render_positions, render_normals;
                std::vector<std::array<float, 2>> texcoords, texcoords1;
                std::vector<std::array<float, 4>> tangents;
                std::vector<std::array<float, 4>> colors;
                render_positions.reserve(source.vertices.size());
                render_normals.reserve(source.vertices.size());
                for (const auto &vertex : source.vertices) {
                    render_positions.push_back(vertex.position);
                    render_normals.push_back(vertex.normal);
                    if (vertex.color) {
                        std::array<float, 4> color{};
                        const auto c = *vertex.color;
                        const std::array<double, 4> input{c.x, c.y, c.z, c.w};
                        for (unsigned component = 0; component < 4; ++component) {
                            auto narrowed = finite_float(input[component], "mesh color");
                            if (!narrowed) return core::Result<GltfExportReport>::failure(narrowed.error());
                            color[component] = narrowed.value();
                        }
                        colors.push_back(color);
                    }
                    if (vertex.uv) {
                        auto coord = finite_vec2(*vertex.uv, "mesh UV");
                        if (!coord)
                            return core::Result<GltfExportReport>::failure(coord.error());
                        texcoords.push_back(coord.value());
                    }
                    if (vertex.uv1) {
                        auto coord = finite_vec2(*vertex.uv1, "mesh UV1");
                        if (!coord)
                            return core::Result<GltfExportReport>::failure(coord.error());
                        texcoords1.push_back(coord.value());
                    }
                    if (vertex.tangent) {
                        std::array<float, 4> value{};
                        const auto t = *vertex.tangent;
                        const core::Vec3d direction{t.x, t.y, t.z};
                        if (!direction.finite() || !std::isfinite(t.w) ||
                            std::abs(direction.length_squared() - 1.0) > 1e-4 ||
                            std::abs(core::dot(direction, vertex.normal)) > 1e-4 ||
                            std::abs(t.w) != 1.0)
                            return core::Result<GltfExportReport>::failure(validation(
                                "glTF export cannot preserve a tangent inconsistent with its normal"));
                        const std::array<double, 4> input{t.x, t.y, t.z, t.w};
                        for (unsigned c = 0; c < 4; ++c) {
                            auto v = finite_float(input[c], "mesh tangent");
                            if (!v)
                                return core::Result<GltfExportReport>::failure(v.error());
                            value[c] = v.value();
                        }
                        tangents.push_back(value);
                    }
                }
                std::vector<std::array<float, 3>> positions;
                std::vector<std::array<float, 3>> normals;
                positions.reserve(render_positions.size());
                normals.reserve(render_normals.size());
                std::array<float, 3> minimum{
                    std::numeric_limits<float>::infinity(),
                    std::numeric_limits<float>::infinity(),
                    std::numeric_limits<float>::infinity(),
                };
                std::array<float, 3> maximum{
                    -std::numeric_limits<float>::infinity(),
                    -std::numeric_limits<float>::infinity(),
                    -std::numeric_limits<float>::infinity(),
                };
                for (const auto position : render_positions) {
                    const auto narrowed = finite_vec3(position, "mesh position");
                    if (!narrowed)
                        return core::Result<GltfExportReport>::failure(narrowed.error());
                    positions.push_back(narrowed.value());
                    for (std::size_t axis = 0U; axis < 3U; ++axis) {
                        minimum[axis] = std::min(minimum[axis], narrowed.value()[axis]);
                        maximum[axis] = std::max(maximum[axis], narrowed.value()[axis]);
                    }
                }
                // Judge the actual float32 payload using double arithmetic, as
                // native PBR upload does. Float area arithmetic would overflow
                // for otherwise representable large triangles. A nonzero area
                // alone also cannot detect a winding reversal from rounding.
                for (std::size_t triangle = 0; triangle < source.indices.size(); triangle += 3U) {
                    const auto ia = source.indices[triangle];
                    const auto ib = source.indices[triangle + 1U];
                    const auto ic = source.indices[triangle + 2U];
                    const auto position = [&](std::uint32_t index) {
                        const auto& value = positions[index];
                        return core::Vec3d{value[0], value[1], value[2]};
                    };
                    const auto projected_area = core::cross(
                        position(ib) - position(ia), position(ic) - position(ia));
                    const double area_squared = projected_area.length_squared();
                    if (!projected_area.finite() || !std::isfinite(area_squared) || area_squared <= 4e-24)
                        return core::Result<GltfExportReport>::failure(validation(
                            "glTF float32 narrowing collapses a triangle or makes its area non-finite"));
                    const auto source_area = core::cross(
                        render_positions[ib] - render_positions[ia],
                        render_positions[ic] - render_positions[ia]);
                    if (!(core::dot(source_area, projected_area) > 0.0))
                        return core::Result<GltfExportReport>::failure(validation(
                            "glTF float32 narrowing reverses or loses a triangle orientation"));
                }
                for (const auto normal : render_normals) {
                    const auto narrowed = finite_vec3(normal, "mesh normal");
                    if (!narrowed)
                        return core::Result<GltfExportReport>::failure(narrowed.error());
                    const float magnitude = std::sqrt(narrowed.value()[0] * narrowed.value()[0] +
                                                      narrowed.value()[1] * narrowed.value()[1] +
                                                      narrowed.value()[2] * narrowed.value()[2]);
                    if (!(magnitude > 1.0e-6F) || !std::isfinite(magnitude)) {
                        return core::Result<GltfExportReport>::failure(
                            validation("glTF export produced a zero-length mesh normal"));
                    }
                    normals.push_back({
                        narrowed.value()[0] / magnitude,
                        narrowed.value()[1] / magnitude,
                        narrowed.value()[2] / magnitude,
                    });
                }

                align_four(buffer);
                const std::size_t position_offset = buffer.size();
                append_vector(buffer, positions);
                views.push_back({position_offset, positions.size() * sizeof(positions.front()),
                                 kGlArrayBuffer});
                const std::size_t position_view = views.size() - 1U;
                accessors.push_back({
                    position_view,
                    kGlFloat,
                    positions.size(),
                    "VEC3",
                    minimum,
                    maximum,
                    true,
                });
                const std::size_t position_accessor = accessors.size() - 1U;

                align_four(buffer);
                const std::size_t normal_offset = buffer.size();
                append_vector(buffer, normals);
                views.push_back(
                    {normal_offset, normals.size() * sizeof(normals.front()), kGlArrayBuffer});
                const std::size_t normal_view = views.size() - 1U;
                accessors.push_back({
                    normal_view,
                    kGlFloat,
                    normals.size(),
                    "VEC3",
                    {},
                    {},
                    false,
                });
                const std::size_t normal_accessor = accessors.size() - 1U;

                std::optional<std::size_t> uv_accessor;
                if (!texcoords.empty()) {
                    align_four(buffer);
                    const std::size_t uv_offset = buffer.size();
                    append_vector(buffer, texcoords);
                    views.push_back(
                        {uv_offset, texcoords.size() * sizeof(texcoords.front()), kGlArrayBuffer});
                    const std::size_t uv_view = views.size() - 1U;
                    accessors.push_back({
                        uv_view,
                        kGlFloat,
                        texcoords.size(),
                        "VEC2",
                        {},
                        {},
                        false,
                    });
                    uv_accessor = accessors.size() - 1U;
                }
                std::optional<std::size_t> uv1_accessor;
                if (!texcoords1.empty()) {
                    if (texcoords1.size() != positions.size())
                        return core::Result<GltfExportReport>::failure(validation(
                            "glTF TEXCOORD_1 must cover every exported vertex"));
                    align_four(buffer);
                    const std::size_t uv1_offset = buffer.size();
                    append_vector(buffer, texcoords1);
                    views.push_back({uv1_offset, texcoords1.size() * sizeof(texcoords1.front()), kGlArrayBuffer});
                    accessors.push_back({views.size() - 1U, kGlFloat, texcoords1.size(), "VEC2", {}, {}, false});
                    uv1_accessor = accessors.size() - 1U;
                }

                std::optional<std::size_t> tangent_accessor;
                if (!tangents.empty()) {
                    align_four(buffer);
                    const std::size_t tangent_offset = buffer.size();
                    append_vector(buffer, tangents);
                    views.push_back({tangent_offset, tangents.size() * sizeof(tangents.front()),
                                     kGlArrayBuffer});
                    const std::size_t tangent_view = views.size() - 1U;
                    accessors.push_back({
                        tangent_view,
                        kGlFloat,
                        tangents.size(),
                        "VEC4",
                        {},
                        {},
                        false,
                    });
                    tangent_accessor = accessors.size() - 1U;
                }

                std::optional<std::size_t> color_accessor;
                if (!colors.empty()) {
                    if (colors.size() != positions.size())
                        return core::Result<GltfExportReport>::failure(validation(
                            "glTF COLOR_0 must cover every exported vertex"));
                    align_four(buffer);
                    const std::size_t color_offset = buffer.size();
                    append_vector(buffer, colors);
                    views.push_back({color_offset, colors.size() * sizeof(colors.front()), kGlArrayBuffer});
                    accessors.push_back({views.size() - 1U, kGlFloat, colors.size(), "VEC4", {}, {}, false});
                    color_accessor = accessors.size() - 1U;
                }

                PrimitiveRecord primitive;
                primitive.color_accessor = color_accessor;
                primitive.position_accessor = position_accessor;
                primitive.normal_accessor = normal_accessor;
                primitive.uv_accessor = uv_accessor;
                primitive.uv1_accessor = uv1_accessor;
                primitive.tangent_accessor = tangent_accessor;
                if (skin && skin->mesh_asset == mesh_id) {
                    auto attributes = append_skin_attributes(*skin, source, buffer, views, accessors, primitive);
                    if (!attributes) return core::Result<GltfExportReport>::failure(attributes.error());
                }
                report.vertices += source.vertices.size();
                found = streams.emplace(uv_streams, Stream{std::move(artifact.value()), primitive}).first;
            }
            auto &stream = found->second;
            if (uv && stream.primitive.tangent_accessor)
                remaining_authored_tangents.erase(*uv);
            if (material.value().requires_tangent_frame && !stream.primitive.tangent_accessor)
                return core::Result<GltfExportReport>::failure(
                    validation("mapped normals or anisotropy require an authored UV set with a valid tangent frame"));
            const auto range = std::find_if(
                stream.artifact.submeshes.begin(), stream.artifact.submeshes.end(),
                [&](const auto &value) { return value.material_slot == group.material_slot; });
            if (range == stream.artifact.submeshes.end())
                return core::Result<GltfExportReport>::failure(
                    validation("material range changed during UV projection"));
            const auto indices =
                std::span(stream.artifact.indices).subspan(range->first_index, range->index_count);
            // Validate only emitted primitive triangles, not unrelated faces
            // in another material's UV stream. This also runs when tangent
            // generation falls back to UV-only export.
            if (stream.primitive.uv_accessor) {
                for (std::size_t triangle = 0U; triangle < indices.size(); triangle += 3U) {
                    std::array<core::Vec2d, 3U> source_uvs;
                    std::array<core::Vec2d, 3U> projected_uvs;
                    for (std::size_t corner = 0U; corner < 3U; ++corner) {
                        const auto coordinate = *stream.artifact.vertices[indices[triangle + corner]].uv;
                        source_uvs[corner] = coordinate;
                        // These are the same finite float32 values already
                        // encoded into this stream's TEXCOORD_0 accessor.
                        projected_uvs[corner] = {
                            static_cast<float>(coordinate.x), static_cast<float>(coordinate.y)};
                    }
                    const auto valid_projection = production::validate_uv_triangle_projection(
                        source_uvs, projected_uvs);
                    if (!valid_projection) {
                        return core::Result<GltfExportReport>::failure(validation(
                            "glTF float32 UV narrowing: " + valid_projection.error().message));
                    }
                }
            }
            if (stream.primitive.uv1_accessor) {
                for (std::size_t triangle = 0U; triangle < indices.size(); triangle += 3U) {
                    std::array<core::Vec2d, 3U> original, projected;
                    for (std::size_t corner = 0U; corner < 3U; ++corner) {
                        const auto coordinate = *stream.artifact.vertices[indices[triangle + corner]].uv1;
                        original[corner] = coordinate;
                        projected[corner] = {static_cast<float>(coordinate.x), static_cast<float>(coordinate.y)};
                    }
                    const auto valid_projection = production::validate_uv_triangle_projection(original, projected);
                    if (!valid_projection)
                        return core::Result<GltfExportReport>::failure(validation(
                            "glTF float32 UV1 narrowing: " + valid_projection.error().message));
                }
            }
            if (const auto baked_texcoord = material.value().baked_texcoord) {
                for (auto index : indices) {
                    const auto& vertex = stream.artifact.vertices.at(index);
                    const auto& coord = *baked_texcoord == 0U ? vertex.uv : vertex.uv1;
                    if (!coord || coord->x < 0 || coord->x > 1 || coord->y < 0 || coord->y > 1)
                        return core::Result<GltfExportReport>::failure(validation(
                            "explicit material graph bake requires all bound primitive UVs within the unit tile; UDIM/out-of-tile baking is unsupported"));
                }
            }
            const bool short_index = stream.artifact.vertices.size() <= 65535;
            align_four(buffer);
            const auto offset = buffer.size();
            if (short_index) {
                std::vector<std::uint16_t> packed;
                packed.reserve(indices.size());
                for (auto index : indices) {
                    if (index > 65535)
                        return core::Result<GltfExportReport>::failure(
                            validation("unsafe 16-bit index"));
                    packed.push_back(static_cast<std::uint16_t>(index));
                }
                append_vector(buffer, packed);
            } else {
                for (auto index : indices)
                    append_bytes(buffer, &index, sizeof(index));
                report.used_uint32_indices = true;
            }
            const std::size_t width = short_index ? 2 : 4;
            views.push_back({offset, indices.size() * width, kGlElementArrayBuffer});
            accessors.push_back({views.size() - 1,
                                 short_index ? kGlUnsignedShort : kGlUnsignedInt,
                                 indices.size(),
                                 "SCALAR",
                                 {},
                                 {},
                                 false});
            auto primitive = stream.primitive;
            primitive.index_accessor = accessors.size() - 1;
            primitive.material = material.value().index;
            primitive.usda_preview = material.value().usda_preview;
            primitive.slot = group.material_slot;
            if (export_materials) {
                const auto first = stream.artifact.triangle_faces.begin() + range->first_index / 3U;
                primitive.triangle_faces.assign(first, first + range->index_count / 3U);
            }
            record.primitives.push_back(primitive);
            report.triangles += indices.size() / 3;
            report.index_bytes += indices.size() * width;
            if (buffer.size() > kMaxExportBufferBytes)
                return core::Result<GltfExportReport>::failure(
                    validation("glTF export exceeds 256 MiB derived-buffer limit"));
        }
        if (!remaining_authored_tangents.empty())
            return core::Result<GltfExportReport>::failure(validation(
                "glTF export cannot preserve unused authored tangent frames on mesh " + std::to_string(mesh_id)));
        mesh_indices.emplace(mesh_id, meshes.size());
        meshes.push_back(std::move(record));
    }
    auto material_json = material_writer.finish();
    if (!material_json)
        return core::Result<GltfExportReport>::failure(material_json.error());

    if (any_missing_uv) {
        if (any_active_uv) {
            report.warnings.push_back(
                "Some Cartographer meshes have no active render UV set; those meshes "
                "omit UVs and tangents; material bindings requiring UVs fail explicitly");
        } else {
            report.warnings.push_back("Meshes without an active render UV set omit "
                                      "UVs and tangents; visual material "
                                      "bindings requiring UVs fail explicitly");
        }
    }
    if (any_active_uv && any_missing_tangent) {
        report.warnings.push_back(
            "Some UV-bearing Cartographer meshes do not produce a valid tangent "
            "frame; those meshes use the default tangent path");
    }
    if (any_material_regions) {
        report.warnings.push_back(
            "condition.material_region face identity is retained in extras; visual "
            "assignment uses the single authored material-region alias");
    }
    report.warnings.push_back(
        "Export disables face culling like the authoring viewport; glTF back-face normal reversal "
        "and consumer lighting still require rendered acceptance");
    report.warnings.push_back(
        "float64 authoring positions and normals are narrowed to glTF float32");
    if (!document.source_asset_registry().records().empty()) {
        report.warnings.push_back(
            "Imported source files and reimport links are not included in this glTF artifact; "
            "retain the Cartographer project and original source files for reimport");
    }
    const auto& presentation = document.presentation_catalog();
    if (presentation.environment() || !presentation.lights().empty() || !presentation.cameras().empty()) {
        report.warnings.push_back(
            "This derived mesh/material profile does not export authored cameras, lights or "
            "HDR environment lighting; configure consumer lighting before judging appearance parity");
    }

    std::map<scene::ObjectId, std::size_t> node_indices;
    std::vector<NodeRecord> nodes;
    nodes.reserve(scope.objects.size());
    for (const auto id : scope.objects) {
        const auto& object = *document.scene().find(id);
        std::optional<std::size_t> mesh_index;
        if (object.mesh_asset) {
            const auto mesh = mesh_indices.find(*object.mesh_asset);
            if (mesh == mesh_indices.end()) {
                return core::Result<GltfExportReport>::failure(
                    validation("scene object references a mesh missing from the export"));
            }
            mesh_index = mesh->second;
        }
        auto transform = object.local_transform;
        if (object.parent && export_options.subtree_root == object.id) {
            const auto world = document.scene().world_transform(object.id);
            if (!world) {
                return core::Result<GltfExportReport>::failure(world.error().with_context("selected GLB root world transform"));
            }
            transform = world.value();
        }
        node_indices.emplace(object.id, nodes.size());
        nodes.push_back({
            object.id,
            object.name,
            std::nullopt,
            mesh_index,
            transform,
            object.visible,
            object.locked,
        });
    }
    for (auto& node : nodes) {
        const auto source_parent = document.scene().find(node.id)->parent;
        if (source_parent && export_options.subtree_root != node.id) {
            const auto node_parent = node_indices.find(*source_parent);
            if (node_parent == node_indices.end()) {
                return core::Result<GltfExportReport>::failure(
                    validation("scene object parent is missing from the export"));
            }
            node.parent = node_parent->second;
        }
    }

    std::optional<std::size_t> skin_node;
    const std::size_t joint_base = nodes.size() + (export_options.source_z_up ? 1U : 0U);
    if (skin) skin_node = node_indices.at(export_options.rig_animation->object());
    if (usd_ascii) {
        report.meshes = report.vertices = report.triangles = report.index_bytes = 0U;
        report.used_uint32_indices = false;
        report.materials = report.textures = report.images = report.embedded_image_bytes = 0U;
        report.warnings = {"USD carries supported constant preview surfaces, vertex colors and source material slot identities. Textured and extended materials stay in the authoring project.",
                           "Exact ticks are retained. Adjacent guard samples preserve the authored holds to a small fraction of a tick in linear USD readers."};
        const auto written = write_animated_usda(path, {buffer, views, accessors}, nodes, meshes, *skin_node,
            *skin, *export_options.rig_animation, export_options.source_z_up, report);
        if (!written) return core::Result<GltfExportReport>::failure(written.error());
        return core::Result<GltfExportReport>::success(std::move(report));
    }

    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << "{\n"
         << "  \"asset\":{\"version\":\"2.0\",\"generator\":\"Cartographer " << CARTOGRAPHER_VERSION
         << "\"},\n"
         << "  \"scene\":0,\n"
         << "  \"scenes\":[{\"nodes\":[";
    if (export_options.source_z_up) {
        json << nodes.size();
    } else {
        bool first = true;
        for (std::size_t index = 0U; index < nodes.size(); ++index) {
            if (nodes[index].parent.has_value())
                continue;
            if (!first)
                json << ',';
            first = false;
            json << index;
        }
    }
    json << "]}],\n  \"nodes\":[\n";
    for (std::size_t index = 0U; index < nodes.size(); ++index) {
        const auto &node = nodes[index];
        json << "    {\"name\":\"" << json_escape(node.name) << "\"";
        if (node.mesh.has_value())
            json << ",\"mesh\":" << *node.mesh;
        if (skin_node == index) json << ",\"skin\":0";
        json << ',';
        if (auto transform = append_transform_json(json, node.transform); !transform) {
            return core::Result<GltfExportReport>::failure(transform.error());
        }
        json << ",\"extras\":{\"cartographer_object_id\":" << node.id.value
             << ",\"vanta_object_id\":" << node.id.value
             << ",\"visible\":" << (node.visible ? "true" : "false")
             << ",\"locked\":" << (node.locked ? "true" : "false")
             << ",\"vanta_visible\":" << (node.visible ? "true" : "false")
             << ",\"vanta_locked\":" << (node.locked ? "true" : "false") << "}";
        std::vector<std::size_t> children;
        for (std::size_t child = 0U; child < nodes.size(); ++child) {
            if (nodes[child].parent == index)
                children.push_back(child);
        }
        if (skin_node == index) {
            for (std::size_t joint = 0U; joint < skin->joints.size(); ++joint) {
                if (!skin->joints[joint].parent) children.push_back(joint_base + joint);
            }
        }
        if (!children.empty()) {
            json << ",\"children\":[";
            for (std::size_t child = 0U; child < children.size(); ++child) {
                if (child != 0U)
                    json << ',';
                json << children[child];
            }
            json << ']';
        }
        json << "}" << (index + 1U == nodes.size() ? "\n" : ",\n");
    }
    if (export_options.source_z_up) {
        json << "    ,{\"name\":\"Source Z-up to glTF Y-up\","
                "\"matrix\":[1,0,0,0,0,0,-1,0,0,1,0,0,0,0,0,1],\"children\":[";
        bool first = true;
        for (std::size_t index = 0U; index < nodes.size(); ++index) {
            if (nodes[index].parent.has_value()) continue;
            if (!first) json << ',';
            first = false;
            json << index;
        }
        json << "],\"extras\":{\"source_frame\":\"right_handed_z_up\","
                "\"conversion\":\"x,z,-y\",\"source_transforms_preserved\":true}}\n";
    }
    if (skin) {
        for (const auto& joint : skin->joints) {
            json << "    ,{\"name\":\"" << json_escape(joint.name) << "\",";
            if (const auto transform = append_transform_json(json, joint.rest); !transform)
                return core::Result<GltfExportReport>::failure(transform.error());
            if (!joint.children.empty()) {
                json << ",\"children\":[";
                for (std::size_t i = 0; i < joint.children.size(); ++i) {
                    if (i) json << ',';
                    json << joint_base + joint.children[i];
                }
                json << ']';
            }
            json << "}\n";
        }
    }
    json << "  ],\n  \"meshes\":[\n";
    for (std::size_t index = 0U; index < meshes.size(); ++index) {
        const auto &mesh = meshes[index];
        json << "    {\"name\":\"" << json_escape(mesh.name) << "\",\"primitives\":[";
        for (std::size_t n = 0; n < mesh.primitives.size(); ++n) {
            const auto &primitive = mesh.primitives[n];
            if (n)
                json << ',';
            json << "{\"attributes\":{\"POSITION\":" << primitive.position_accessor
                 << ",\"NORMAL\":" << primitive.normal_accessor;
            if (primitive.uv_accessor)
                json << ",\"TEXCOORD_0\":" << *primitive.uv_accessor;
            if (primitive.uv1_accessor)
                json << ",\"TEXCOORD_1\":" << *primitive.uv1_accessor;
            if (primitive.tangent_accessor)
                json << ",\"TANGENT\":" << *primitive.tangent_accessor;
            if (primitive.color_accessor)
                json << ",\"COLOR_0\":" << *primitive.color_accessor;
            for (std::size_t set = 0U; set < primitive.skin_accessors.size(); ++set) {
                if (const auto& attributes = primitive.skin_accessors[set])
                    json << ",\"JOINTS_" << set << "\":" << attributes->first
                         << ",\"WEIGHTS_" << set << "\":" << attributes->second;
            }
            json << "},\"indices\":" << primitive.index_accessor
                 << ",\"material\":" << primitive.material << ",\"mode\":" << kGlTriangles
                 << ",\"extras\":{\"cartographer_mesh_id\":" << mesh.source_id;
            if (primitive.slot)
                json << ",\"cartographer_material_slot\":" << *primitive.slot;
            if (export_materials && primitive.slot) {
                json << ",\"cartographer_material_region\":" << *primitive.slot
                     << ",\"cartographer_material_region_layer\":\"" << json_escape(mesh.region_layer) << "\""
                     << ",\"cartographer_mesh_revision\":" << mesh.source_mesh_revision
                     << ",\"cartographer_triangle_faces\":[";
                for (std::size_t f = 0; f < primitive.triangle_faces.size(); ++f) {
                    if (f) json << ',';
                    json << primitive.triangle_faces[f].value;
                }
                json << ']';
            }
            if (n == 0U && mesh.material_regions.has_value()) {
                json << ",\"condition_material_region\":{\"layer\":\"condition.material_region\","
                        "\"domain\":\"face\",\"faces\":[";
                for (std::size_t f = 0; f < mesh.material_regions->size(); ++f) {
                    if (f) json << ',';
                    const auto [face, region] = (*mesh.material_regions)[f];
                    json << "{\"id\":" << face << ",\"region\":" << region << '}';
                }
                json << "]}";
            }
            json << "}}";
        }
        json << "],\"extras\":{\"cartographer_mesh_id\":" << mesh.source_id;
        if (mesh.material_regions.has_value()) {
            json << ",\"condition_material_region\":{\"layer\":\"condition.material_"
                    "region\","
                    "\"domain\":\"face\",\"faces\":[";
            for (std::size_t region_index = 0U; region_index < mesh.material_regions->size();
                 ++region_index) {
                if (region_index != 0U)
                    json << ',';
                const auto [face_id, region_id] = (*mesh.material_regions)[region_index];
                json << "{\"id\":" << face_id << ",\"region\":" << region_id << '}';
            }
            json << "]}";
        }
        json << "}}" << (index + 1U == meshes.size() ? "\n" : ",\n");
    }
    json << "  ],\n";
    if (skin) append_skin_animation_json(json, *skin, joint_base, *export_options.rig_animation);
    json << material_json.value() << "  \"accessors\":[\n";
    for (std::size_t index = 0U; index < accessors.size(); ++index) {
        const auto &accessor = accessors[index];
        json << "    {\"bufferView\":" << accessor.buffer_view
             << ",\"componentType\":" << accessor.component_type << ",\"count\":" << accessor.count
             << ",\"type\":\"" << accessor.type << '"';
        if (accessor.has_bounds && accessor.type == "SCALAR") {
            json << std::setprecision(9) << ",\"min\":[" << accessor.minimum[0]
                 << "],\"max\":[" << accessor.maximum[0] << ']';
        } else if (accessor.has_bounds) {
            json << ",\"min\":";
            append_float_array(json, accessor.minimum);
            json << ",\"max\":";
            append_float_array(json, accessor.maximum);
        }
        json << '}' << (index + 1U == accessors.size() ? "\n" : ",\n");
    }
    json << "  ],\n  \"bufferViews\":[\n";
    for (std::size_t index = 0U; index < views.size(); ++index) {
        const auto &view = views[index];
        json << "    {\"buffer\":0,\"byteOffset\":" << view.offset << ",\"byteLength\":" << view.length;
        if (view.target != 0U) json << ",\"target\":" << view.target;
        json << '}' << (index + 1U == views.size() ? "\n" : ",\n");
    }
    json << "  ],\n  \"buffers\":[{\"byteLength\":" << buffer.size();
    if (!binary_container) {
        json << ",\"uri\":\"data:application/octet-stream;base64," << base64(buffer) << '\"';
    }
    json << "}],\n"
         << "  \"extras\":{\"cartographer\":{\"profile\":\"cartographer-gltf\","
         << "\"profile_version\":" << GltfExportReport::kProfileVersion
         << ",\"project_schema\":" << document.schema_version()
         << ",\"project_revision\":" << document.revision().value();
    if (export_materials) json << ",\"material_regions_version\":1";
    if (export_materials || subtree_export || has_legacy_condition_slots)
        json << ",\"canonical_project_sha256\":\"" << source_identity.content_digest.hex() << "\"";
    if (subtree_export) json << ",\"source_subtree_root\":" << export_options.subtree_root->value;
    json << ",\"project_name\":\"" << json_escape(document.name()) << "\"}}\n"
         << "}\n";
    const std::string text = json.str();
    if (text.size() > kMaxExportJsonBytes) {
        return core::Result<GltfExportReport>::failure(
            validation("interchange export exceeds the 512 MiB JSON limit"));
    }
    if (text.size() + (binary_container ? buffer.size() + 32U : 0U) > 128ULL * 1024ULL * 1024ULL)
        report.warnings.push_back("Cartographer reimport currently limits the complete glTF/GLB source to 128 MiB; this export exceeds that limit.");
    std::size_t padded_json_size = text.size();
    std::size_t padded_buffer_size = buffer.size();
    std::size_t glb_size = 0U;
    if (binary_container) {
        padded_json_size += (4U - padded_json_size % 4U) % 4U;
        padded_buffer_size += (4U - padded_buffer_size % 4U) % 4U;
        glb_size = 12U + 8U + padded_json_size + 8U + padded_buffer_size;
        if (text.size() > std::numeric_limits<std::uint32_t>::max() ||
            buffer.size() > std::numeric_limits<std::uint32_t>::max() ||
            padded_json_size > std::numeric_limits<std::uint32_t>::max() ||
            padded_buffer_size > std::numeric_limits<std::uint32_t>::max() ||
            glb_size > std::numeric_limits<std::uint32_t>::max()) {
            return core::Result<GltfExportReport>::failure(
                validation("GLB export exceeds the version 2 container size limit"));
        }
    }

    const auto temporary = temporary_path(path);
    std::ofstream output(carto_io_native_path(temporary), std::ios::binary | std::ios::trunc);
    if (!output) {
        return core::Result<GltfExportReport>::failure(
            io_error("unable to open glTF temporary output"));
    }
    if (binary_container) {
        constexpr std::uint32_t kGlbMagic = 0x46546c67U;
        constexpr std::uint32_t kGlbVersion = 2U;
        constexpr std::uint32_t kJsonChunkType = 0x4e4f534aU;
        constexpr std::uint32_t kBinChunkType = 0x004e4942U;
        const auto json_chunk_length = static_cast<std::uint32_t>(padded_json_size);
        const auto bin_chunk_length = static_cast<std::uint32_t>(padded_buffer_size);
        write_u32_le(output, kGlbMagic);
        write_u32_le(output, kGlbVersion);
        write_u32_le(output, static_cast<std::uint32_t>(glb_size));
        write_u32_le(output, json_chunk_length);
        write_u32_le(output, kJsonChunkType);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        constexpr std::array<char, 3U> json_padding{' ', ' ', ' '};
        const auto json_padding_size = padded_json_size - text.size();
        output.write(json_padding.data(), static_cast<std::streamsize>(json_padding_size));
        write_u32_le(output, bin_chunk_length);
        write_u32_le(output, kBinChunkType);
        if (!buffer.empty()) {
            output.write(reinterpret_cast<const char *>(buffer.data()),
                         static_cast<std::streamsize>(buffer.size()));
        }
        constexpr std::array<char, 3U> binary_padding{};
        const auto binary_padding_size = padded_buffer_size - buffer.size();
        output.write(binary_padding.data(), static_cast<std::streamsize>(binary_padding_size));
    } else {
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
    }
    output.flush();
    if (!output) {
        output.close();
        std::error_code ignored;
        std::filesystem::remove(carto_io_native_path(temporary), ignored);
        return core::Result<GltfExportReport>::failure(
            io_error("failed while writing glTF temporary output"));
    }
    output.close();
    if (!output) {
        std::error_code ignored;
        std::filesystem::remove(carto_io_native_path(temporary), ignored);
        return core::Result<GltfExportReport>::failure(
            io_error("failed while closing glTF temporary output"));
    }
    auto replacement = atomic_replace(temporary, path);
    if (!replacement) {
        std::error_code ignored;
        std::filesystem::remove(carto_io_native_path(temporary), ignored);
        return core::Result<GltfExportReport>::failure(replacement.error());
    }
    return core::Result<GltfExportReport>::success(std::move(report));
}

core::Result<GltfExportReport> export_gltf(const project::ProjectDocument &document,
                                           const std::filesystem::path &path) {
    return export_interchange(document, path, false, {});
}

core::Result<GltfExportReport> export_glb(const project::ProjectDocument &document,
                                          const std::filesystem::path &path) {
    return export_interchange(document, path, true, {});
}

core::Result<GltfExportReport> export_gltf(const project::ProjectDocument &document,
                                           const std::filesystem::path &path,
                                           const GltfExportOptions &options) {
    return export_interchange(document, path, false, options);
}
core::Result<GltfExportReport> export_glb(const project::ProjectDocument &document,
                                          const std::filesystem::path &path,
                                          const GltfExportOptions &options) {
    return export_interchange(document, path, true, options);
}

core::Result<GltfExportReport> export_animated_usda(const project::ProjectDocument& document,
    const std::filesystem::path& path, const GltfExportOptions& options) {
    return export_interchange(document, path, true, options, true);
}
} // namespace carto::io
