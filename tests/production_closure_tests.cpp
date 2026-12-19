#include <carto/production/closure.hpp>
#include <carto/production/decision.hpp>
#include <carto/production/dependency.hpp>
#include <carto/production/artifact_store.hpp>
#include <carto/production/render_mesh.hpp>

#include <carto/attributes/set.hpp>
#include <carto/attributes/uv.hpp>
#include <carto/geometry/mesh.hpp>
#include <carto/project/transaction.hpp>
#include <carto/world/model.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <span>
#include <sstream>
#include <string_view>
#include <utility>

namespace {

using carto::assets::Sha256Digest;

Sha256Digest digest(std::string_view value) {
    return carto::assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(value.data()), value.size()});
}

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

carto::geometry::EditableMesh render_mesh_fixture(
    bool degenerate_uvs = false,
    bool with_uv_seam = true,
    bool out_of_range_color = false,
    bool with_additional_uv_seam = false,
    bool with_mirrored_uvs = false) {
    using namespace carto;
    geometry::EditableMesh mesh;
    const auto v0 = mesh.add_vertex({0.0, 0.0, 0.0});
    const auto v1 = mesh.add_vertex({1.0, 0.0, 0.0});
    const auto v2 = mesh.add_vertex({1.0, 1.0, 0.0});
    const auto v3 = mesh.add_vertex({0.0, 1.0, 0.0});
    require(v0 && v1 && v2 && v3, "render mesh fixture vertices are valid");
    const auto f0 = mesh.add_face({v0.value(), v1.value(), v2.value()});
    const auto f1 = mesh.add_face({v0.value(), v2.value(), v3.value()});
    require(f0 && f1, "render mesh fixture faces are valid");

    const auto topology = mesh.topology();
    const auto faces = mesh.faces_sorted();
    require(topology && topology.value().corners.size() == 6U && faces.size() == 2U,
            "render mesh fixture exposes stable face-corner ordering");

    const std::map<geometry::VertexId, core::Vec2d> authored_uvs{
        {v0.value(), {0.0, 0.0}},
        {v1.value(), {1.0, 0.0}},
        {v2.value(), {1.0, 1.0}},
        {v3.value(), {0.0, 1.0}},
    };
    attributes::AttributeSet attributes({
        {attributes::AttributeDomain::corner, 6U},
        {attributes::AttributeDomain::face, 2U},
        {attributes::AttributeDomain::vertex, 4U},
    });
    std::vector<attributes::AttributeValue> uv_values;
    uv_values.reserve(topology.value().corners.size());
    for (const auto& corner : topology.value().corners) {
        core::Vec2d uv = degenerate_uvs ? core::Vec2d{} : authored_uvs.at(corner.vertex);
        if (!degenerate_uvs && with_uv_seam && corner.face == f1.value() &&
            corner.vertex == v0.value()) {
            uv.x += 2.0;
        }
        if (!degenerate_uvs && with_mirrored_uvs && corner.face == f1.value() &&
            corner.vertex == v3.value()) {
            // Both shared-edge UV endpoints stay equal, but this triangle
            // folds across that edge and needs the opposite handedness.
            uv = {1.0, 0.0};
        }
        uv_values.emplace_back(uv);
    }
    require(static_cast<bool>(attributes.add_layer({
                {"uv.render", attributes::AttributeDomain::corner,
                 attributes::AttributeType::vec2},
                std::move(uv_values)})),
            "render mesh fixture UV layer is valid");
    std::vector<attributes::AttributeValue> uv1_values;
    uv1_values.reserve(topology.value().corners.size());
    for (const auto& corner : topology.value().corners) {
        const core::Vec2d source_uv = authored_uvs.at(corner.vertex);
        uv1_values.emplace_back(core::Vec2d{source_uv.x * 0.5, source_uv.y * 0.5});
    }
    require(static_cast<bool>(attributes.add_layer({
                {"uv.lightmap", attributes::AttributeDomain::corner,
                 attributes::AttributeType::vec2},
                std::move(uv1_values)})),
            "render mesh fixture UV1 layer is valid");
    std::vector<attributes::AttributeValue> detail_uv_values;
    detail_uv_values.reserve(topology.value().corners.size());
    for (const auto& corner : topology.value().corners) {
        core::Vec2d detail_uv = authored_uvs.at(corner.vertex);
        detail_uv = {detail_uv.x + 0.25, detail_uv.y * 0.75};
        if (with_additional_uv_seam && corner.face == f1.value() &&
            corner.vertex == v0.value()) {
            detail_uv.x += 2.0;
        }
        detail_uv_values.emplace_back(detail_uv);
    }
    require(static_cast<bool>(attributes.add_layer({
                {"uv.detail", attributes::AttributeDomain::corner,
                 attributes::AttributeType::vec2},
                std::move(detail_uv_values)})),
            "render mesh fixture additional UV layer is valid");
    std::vector<attributes::AttributeValue> vertex_colors{
        core::Vec4d{1.0, 0.0, 0.0, 1.0},
        core::Vec4d{0.0, 1.0, 0.0, 1.0},
        core::Vec4d{0.0, 0.0, 1.0, 1.0},
        core::Vec4d{1.0, 1.0, 1.0, out_of_range_color ? 1.5 : 1.0},
    };
    require(static_cast<bool>(attributes.add_layer({
                {"color.display", attributes::AttributeDomain::vertex,
                 attributes::AttributeType::color4},
                std::move(vertex_colors)})),
            "render mesh fixture vertex-color layer is valid");
    std::vector<attributes::AttributeValue> material_slots;
    material_slots.reserve(faces.size());
    for (const auto& face : faces) {
        material_slots.emplace_back(face.id == f0.value() ? 9U : 3U);
    }
    require(static_cast<bool>(attributes.add_layer({
                {"cartographer.material_slot", attributes::AttributeDomain::face,
                 attributes::AttributeType::uint32},
                std::move(material_slots)})),
            "render mesh fixture material-slot layer is valid");
    attributes::UvSetTable uv_sets;
    require(static_cast<bool>(uv_sets.add({7U, "Render UV", "uv.render", false, true, false, 1U})),
            "render mesh fixture UV identity is valid");
    require(static_cast<bool>(uv_sets.add({
                8U, "Lightmap UV", "uv.lightmap", false, false, true, 1U})),
            "render mesh fixture UV1 identity is valid");
    require(static_cast<bool>(uv_sets.add({
                9U, "Detail UV", "uv.detail", false, false, false, 1U})),
            "render mesh fixture additional UV identity is valid");
    require(static_cast<bool>(mesh.set_attribute_payload(std::move(attributes), std::move(uv_sets))),
            "render mesh fixture attributes bind to the mesh topology");
    return mesh;
}

carto::geometry::EditableMesh render_mesh_with_normal_seam() {
    using namespace carto;
    geometry::EditableMesh mesh = render_mesh_fixture();
    attributes::AttributeSet payload = mesh.attributes();
    const auto topology = mesh.topology();
    require(static_cast<bool>(topology), "normal seam fixture exposes source corners");
    std::vector<attributes::AttributeValue> values;
    values.reserve(topology.value().corners.size());
    for (const auto& corner : topology.value().corners) {
        values.emplace_back(corner.face.value == 1U
            ? core::Vec3d{0.0, 0.0, 2.0}
            : core::Vec3d{1.0, 0.0, 10.0});
    }
    require(static_cast<bool>(payload.add_layer({
                {"cartographer.normal0", attributes::AttributeDomain::corner,
                 attributes::AttributeType::vec3},
                std::move(values)})),
            "normal seam fixture adds a valid authored corner-normal layer");
    require(static_cast<bool>(mesh.set_attribute_payload(
                std::move(payload), mesh.uv_sets())),
            "normal seam fixture binds its normals to the source mesh");
    return mesh;
}

carto::geometry::EditableMesh render_mesh_with_zero_normal() {
    using namespace carto;
    geometry::EditableMesh mesh = render_mesh_fixture();
    attributes::AttributeSet payload = mesh.attributes();
    const auto topology = mesh.topology();
    require(static_cast<bool>(topology), "invalid-normal fixture exposes source corners");
    std::vector<attributes::AttributeValue> values(
        topology.value().corners.size(), core::Vec3d{});
    require(static_cast<bool>(payload.add_layer({
                {"normal.custom", attributes::AttributeDomain::corner,
                 attributes::AttributeType::vec3},
                std::move(values)})),
            "invalid-normal fixture preserves finite zero values for admission testing");
    require(static_cast<bool>(mesh.set_attribute_payload(
                std::move(payload), mesh.uv_sets())),
            "invalid-normal fixture binds its generic attribute payload");
    return mesh;
}

carto::production::ProductionArtifactReceipt admitted_receipt() {
    carto::production::ProductionArtifactReceipt receipt;
    receipt.key.source = {"scene/house", carto::core::Revision{7U}, digest("source-v7")};
    receipt.key.kind = carto::production::ArtifactKind::render_mesh;
    receipt.key.form = carto::production::ExecutionForm::cached;
    receipt.key.algorithm = "surface-closure-v1";
    receipt.key.settings_digest = digest("settings");
    receipt.key.platform_profile = "cpu-reference";
    receipt.status = carto::production::ReceiptStatus::admitted;
    receipt.output_digest = digest("render-mesh-output");
    receipt.output_bytes = 4096U;
    receipt.quality = {.measured_error = 0.02, .importance = 0.9, .confidence = 0.98};
    receipt.cost = {.cook_milliseconds = 4.5,
                    .cpu_milliseconds = 0.6,
                    .gpu_milliseconds = 0.0,
                    .resident_bytes = 8192U,
                    .disk_bytes = 4096U};
    require(static_cast<bool>(receipt.refresh_digest()), "valid receipt refreshes its digest");
    return receipt;
}

std::string legacy_v1_ledger(
    const carto::production::ProductionArtifactReceipt& receipt) {
    std::ostringstream output;
    output << "CARTOGRAPHER_PRODUCTION_LEDGER_V1\nrecords 1\n";
    output << std::setprecision(17);
    const auto& key = receipt.key;
    output << "record " << std::quoted(key.source.identity) << ' '
           << key.source.revision.value() << ' '
           << key.source.content_digest.hex() << ' '
           << carto::production::artifact_kind_name(key.kind) << ' '
           << carto::production::execution_form_name(key.form) << ' '
           << std::quoted(key.algorithm) << ' '
           << key.settings_digest.hex() << ' '
           << std::quoted(key.platform_profile) << ' '
           << carto::production::receipt_status_name(receipt.status) << ' '
           << receipt.output_digest.hex() << ' ' << receipt.output_bytes << ' '
           << receipt.quality.measured_error << ' '
           << receipt.quality.importance << ' '
           << receipt.quality.confidence << ' '
           << receipt.cost.cook_milliseconds << ' '
           << receipt.cost.cpu_milliseconds << ' '
           << receipt.cost.gpu_milliseconds << ' '
           << receipt.cost.resident_bytes << ' '
           << receipt.cost.disk_bytes << ' '
           << receipt.receipt_digest.hex() << '\n';
    return output.str();
}

void valid_receipt_round_trips_through_admission() {
    const auto receipt = admitted_receipt();
    require(static_cast<bool>(receipt.validate()), "valid receipt validates");
    const carto::production::AdmissionPolicy policy{
        .max_measured_error = 0.05,
        .min_confidence = 0.9,
        .max_resident_bytes = 16'384U,
        .max_cook_milliseconds = std::nullopt,
        .max_cpu_milliseconds = std::nullopt,
        .max_gpu_milliseconds = std::nullopt,
        .max_disk_bytes = std::nullopt,
        .max_output_bytes = std::nullopt,
    };
    require(static_cast<bool>(carto::production::validate_publication(
        receipt, receipt.key.source, policy)), "valid receipt is admitted");
}

void stale_source_and_budget_fail_closed() {
    auto receipt = admitted_receipt();
    auto stale_source = receipt.key.source;
    stale_source.revision = carto::core::Revision{8U};
    const carto::production::AdmissionPolicy policy{
        .max_measured_error = 0.05,
        .min_confidence = 0.9,
        .max_resident_bytes = 16'384U,
        .max_cook_milliseconds = std::nullopt,
        .max_cpu_milliseconds = std::nullopt,
        .max_gpu_milliseconds = std::nullopt,
        .max_disk_bytes = std::nullopt,
        .max_output_bytes = std::nullopt,
    };
    const auto stale_result = carto::production::validate_publication(
        receipt, stale_source, policy);
    require(!stale_result && stale_result.error().code == carto::core::ErrorCode::stale_data,
            "stale source is rejected before publication");

    auto bad_quality = receipt;
    bad_quality.quality.measured_error = 0.2;
    require(static_cast<bool>(bad_quality.refresh_digest()), "bad-quality receipt refreshes evidence");
    require(!carto::production::validate_publication(
        bad_quality, bad_quality.key.source, policy),
        "error budget rejects an admitted artifact");
}

void cost_budgets_fail_closed_and_allow_exact_limits() {
    const auto receipt = admitted_receipt();
    carto::production::AdmissionPolicy policy{
        .max_measured_error = 0.05,
        .min_confidence = 0.9,
        .max_resident_bytes = 8192U,
        .max_cook_milliseconds = 4.5,
        .max_cpu_milliseconds = 0.6,
        .max_gpu_milliseconds = 0.0,
        .max_disk_bytes = 4096U,
        .max_output_bytes = 4096U,
    };
    require(static_cast<bool>(carto::production::validate_publication(
                receipt, receipt.key.source, policy)),
            "cost budgets admit values exactly at their limits");

    policy.max_cook_milliseconds = 4.49;
    require(!carto::production::validate_publication(
                receipt, receipt.key.source, policy),
            "cook time over budget is rejected");
    policy.max_cook_milliseconds = 4.5;

    policy.max_cpu_milliseconds = 0.59;
    require(!carto::production::validate_publication(
                receipt, receipt.key.source, policy),
            "CPU time over budget is rejected");
    policy.max_cpu_milliseconds = 0.6;

    policy.max_gpu_milliseconds = 0.0;
    auto over_gpu = receipt;
    over_gpu.cost.gpu_milliseconds = 0.01;
    require(static_cast<bool>(over_gpu.refresh_digest()),
            "GPU-cost receipt refreshes its evidence digest");
    require(!carto::production::validate_publication(
                over_gpu, over_gpu.key.source, policy),
            "GPU time over budget is rejected");

    policy.max_disk_bytes = 4095U;
    require(!carto::production::validate_publication(
                receipt, receipt.key.source, policy),
            "disk use over budget is rejected");
    policy.max_disk_bytes = 4096U;

    policy.max_resident_bytes = 8191U;
    require(!carto::production::validate_publication(
                receipt, receipt.key.source, policy),
            "resident memory over budget is rejected");
    policy.max_resident_bytes = 8192U;

    policy.max_output_bytes = 4095U;
    require(!carto::production::validate_publication(
                receipt, receipt.key.source, policy),
            "artifact output over budget is rejected");

    policy.max_cook_milliseconds = -1.0;
    require(!carto::production::validate_publication(
                receipt, receipt.key.source, policy),
            "negative time budget is rejected as an invalid policy");

    policy.max_cook_milliseconds = 4.5;
    policy.max_cpu_milliseconds = std::numeric_limits<double>::quiet_NaN();
    require(!carto::production::validate_publication(
                receipt, receipt.key.source, policy),
            "NaN time budget is rejected as an invalid policy");

    policy.max_cpu_milliseconds = 0.6;
    policy.max_gpu_milliseconds = std::numeric_limits<double>::infinity();
    require(!carto::production::validate_publication(
                receipt, receipt.key.source, policy),
            "infinite time budget is rejected as an invalid policy");
}

void failed_receipts_cannot_publish_output() {
    auto receipt = admitted_receipt();
    receipt.status = carto::production::ReceiptStatus::failed;
    require(!receipt.refresh_digest(), "failed receipt with output is rejected");

    receipt.output_digest = {};
    receipt.output_bytes = 0U;
    require(static_cast<bool>(receipt.refresh_digest()), "failed receipt records no output");
    require(static_cast<bool>(receipt.validate()), "failed receipt remains valid evidence");
}

void ledger_never_falls_back_to_stale_evidence() {
    auto receipt = admitted_receipt();
    carto::production::ProductionReceiptLedger ledger;
    require(static_cast<bool>(ledger.append(receipt)), "admitted receipt enters ledger");
    auto found = ledger.query(receipt.key);
    require(found && found.value().has_value(), "admitted receipt is queryable");

    auto stale = receipt;
    stale.status = carto::production::ReceiptStatus::stale;
    stale.output_digest = {};
    stale.output_bytes = 0U;
    require(static_cast<bool>(stale.refresh_digest()), "stale receipt refreshes evidence");
    require(static_cast<bool>(ledger.append(stale)), "stale receipt enters ledger");
    found = ledger.query(receipt.key);
    require(found && !found.value().has_value(), "stale evidence masks older admission");
    require(static_cast<bool>(ledger.validate()), "ledger validates after stale evidence");
}

void ledger_round_trips_and_rejects_malformed_input() {
    auto receipt = admitted_receipt();
    receipt.key.representation_kind = "consumer/beauty";
    receipt.key.spatial_scope = "tile/0/0";
    receipt.key.decision_context = {
        .truth_class = "derived",
        .observer_class = "consumer/beauty",
        .precision_requirement = "precision/standard",
        .materialization_requirement = "materialization/on-demand",
    };
    require(static_cast<bool>(receipt.refresh_digest()),
            "scoped receipt refreshes its evidence digest");
    carto::production::ProductionReceiptLedger ledger;
    require(static_cast<bool>(ledger.append(receipt)), "round-trip receipt enters ledger");
    const auto encoded = ledger.serialize();
    const auto restored = carto::production::ProductionReceiptLedger::deserialize(encoded);
    require(restored && restored.value().size() == 1U, "ledger round-trips one receipt");
    const auto found = restored.value().query(receipt.key);
    require(found && found.value().has_value(), "round-tripped receipt remains queryable");
    require(found.value()->receipt_digest == receipt.receipt_digest,
            "round-tripped receipt preserves evidence digest");
    require(found.value()->key.representation_kind == "consumer/beauty" &&
                found.value()->key.spatial_scope == "tile/0/0" &&
                found.value()->key.decision_context == receipt.key.decision_context,
            "versioned ledger preserves representation, scope, and decision context");

    const auto malformed = carto::production::ProductionReceiptLedger::deserialize(
        "CARTOGRAPHER_PRODUCTION_LEDGER_V1\nrecords 4097\n");
    require(!malformed, "oversized ledger is rejected before allocation");

    std::string oversized(carto::production::ProductionReceiptLedger::max_serialized_bytes + 1U, 'x');
    require(!carto::production::ProductionReceiptLedger::deserialize(oversized),
            "oversized serialized input is rejected before parsing");

    const auto trailing = carto::production::ProductionReceiptLedger::deserialize(
        encoded + "unexpected");
    require(!trailing, "trailing serialized data is rejected");
}

void cloth_simulation_receipt_round_trips() {
    auto receipt = admitted_receipt();
    receipt.key.kind = carto::production::ArtifactKind::cloth_simulation;
    require(static_cast<bool>(receipt.refresh_digest()), "cloth simulation receipt refreshes");
    carto::production::ProductionReceiptLedger ledger;
    require(static_cast<bool>(ledger.append(receipt)), "cloth simulation receipt is admitted");
    const auto encoded = ledger.serialize();
    const auto restored = carto::production::ProductionReceiptLedger::deserialize(encoded);
    require(static_cast<bool>(restored), "cloth simulation ledger round-trips");
    const auto found = restored.value().query(receipt.key);
    require(found && found.value().has_value() &&
                found.value()->key.kind == carto::production::ArtifactKind::cloth_simulation &&
                found.value()->receipt_digest == receipt.receipt_digest,
            "cloth simulation kind and evidence remain bound after reload");
    auto rest_pose_key = receipt.key;
    rest_pose_key.kind = carto::production::ArtifactKind::cloth_rest_pose;
    const auto other = restored.value().query(rest_pose_key);
    require(other && !other.value().has_value(),
            "cloth simulation is distinct from a baked rest pose");
}

void legacy_v1_ledger_remains_readable_and_upgrades() {
    const auto receipt = admitted_receipt();
    const auto legacy = legacy_v1_ledger(receipt);
    const auto restored = carto::production::ProductionReceiptLedger::deserialize(legacy);
    require(restored && restored.value().size() == 1U,
            "version-one production ledger remains readable");
    const auto found = restored.value().query(receipt.key);
    require(found && found.value().has_value() &&
                found.value()->receipt_digest == receipt.receipt_digest,
            "legacy receipt digest and key remain valid after reading");

    const auto upgraded_text = restored.value().serialize();
    require(upgraded_text.starts_with("CARTOGRAPHER_PRODUCTION_LEDGER_V2\n"),
            "legacy ledger serializes in the current version");
    const auto upgraded = carto::production::ProductionReceiptLedger::deserialize(
        upgraded_text);
    require(upgraded && upgraded.value().size() == 1U,
            "upgraded legacy ledger remains readable");
    const auto upgraded_record = upgraded.value().query(receipt.key);
    require(upgraded_record && upgraded_record.value().has_value() &&
                upgraded_record.value()->receipt_digest == receipt.receipt_digest,
            "upgrading an unscoped key preserves its receipt digest");
}

carto::production::ProductionCookKey cook_key(
    std::string identity,
    std::string token) {
    carto::production::ProductionCookKey key;
    key.source = {std::move(identity), carto::core::Revision{1U}, digest(token + "-source")};
    key.kind = carto::production::ArtifactKind::render_mesh;
    key.form = carto::production::ExecutionForm::cached;
    key.algorithm = "cook-v1";
    key.settings_digest = digest(token + "-settings");
    key.platform_profile = "cpu-reference";
    return key;
}

void cook_graph_is_deterministic_and_minimally_invalidating() {
    const auto source = cook_key("source", "source");
    const auto material = cook_key("material", "material");
    const auto mesh = cook_key("mesh", "mesh");
    const auto unrelated = cook_key("unrelated", "unrelated");
    const auto external = cook_key("external", "external");

    carto::production::ProductionCookGraph graph;
    require(static_cast<bool>(graph.add_node(source)), "source node enters cook graph");
    require(static_cast<bool>(graph.add_node(material, {source})),
            "material node enters cook graph");
    require(static_cast<bool>(graph.add_node(mesh, {material, external})),
            "mesh node enters cook graph with external input");
    require(static_cast<bool>(graph.add_node(unrelated)),
            "unrelated node enters cook graph");

    const auto order = graph.topological_order();
    require(order && order.value().size() == 4U, "cook graph has a full topological order");
    require(order.value()[0] == source && order.value()[1] == material &&
                order.value()[2] == mesh,
            "registered dependencies precede their derived products");

    const auto material_invalidation = graph.invalidation_order(material);
    require(material_invalidation && material_invalidation.value().size() == 2U,
            "material invalidation is bounded to dependent products");
    require(material_invalidation.value()[0] == material &&
                material_invalidation.value()[1] == mesh,
            "material invalidation is deterministic and downstream-only");

    const auto external_invalidation = graph.invalidation_order(external);
    require(external_invalidation && external_invalidation.value().size() == 1U &&
                external_invalidation.value()[0] == mesh,
            "external source invalidation reaches only direct dependents");

    carto::production::ProductionCookGraph cyclic;
    const auto left = cook_key("left", "left");
    const auto right = cook_key("right", "right");
    require(static_cast<bool>(cyclic.add_node(left, {right})),
            "incomplete graph may name an external dependency");
    const auto cycle = cyclic.add_node(right, {left});
    require(!cycle, "cycle is rejected when it becomes closed");
    require(cycle.error().message.find("left") != std::string::npos &&
                cycle.error().message.find("right") != std::string::npos &&
                cycle.error().message.find(" -> ") != std::string::npos,
            "cycle refusal names the closed dependency path");
    require(cyclic.size() == 1U, "rejected cycle does not mutate the graph");

    carto::production::ProductionCookGraph invalid;
    require(!invalid.add_node(left, {left}), "self-dependency is rejected");
    require(!invalid.add_node(left, {right, right}), "duplicate dependency is rejected");
    require(invalid.size() == 0U, "rejected graph nodes do not mutate the graph");
}

void cook_graph_inspection_classifies_inputs_and_explains_invalidation() {
    using namespace carto::production;
    const auto source = cook_key("inspect-source", "inspect-source");
    const auto material = cook_key("inspect-material", "inspect-material");
    const auto mesh = cook_key("inspect-mesh", "inspect-mesh");
    const auto external = cook_key("inspect-external", "inspect-external");
    const auto missing = cook_key("inspect-missing", "inspect-missing");
    const auto unrelated = cook_key("inspect-unrelated", "inspect-unrelated");

    ProductionCookGraph graph;
    require(static_cast<bool>(graph.add_node(source)),
            "inspected source enters the graph");
    require(static_cast<bool>(graph.add_node(material, {source})),
            "inspected material records its source dependency");
    require(static_cast<bool>(graph.add_node(mesh, {missing, external, material})),
            "inspected mesh records registered and unresolved inputs");
    require(static_cast<bool>(graph.add_node(unrelated)),
            "unrelated product enters the graph");

    const auto inspection = graph.inspect({external});
    require(inspection && inspection.value().ordered_nodes.size() == 4U,
            "inspection exposes the complete deterministic cook node order");
    require(inspection.value().ordered_nodes[0U].key == source &&
                inspection.value().ordered_nodes[1U].key == material &&
                inspection.value().ordered_nodes[2U].key == mesh,
            "inspection keeps registered prerequisites before derived products");
    require(inspection.value().edges.size() == 4U,
            "inspection exposes every declared dependency edge");
    const auto edge_for = [&inspection](const auto& product, const auto& dependency) {
        return std::find_if(inspection.value().edges.begin(),
            inspection.value().edges.end(), [&](const auto& edge) {
                return edge.product == product && edge.dependency == dependency;
            });
    };
    const auto registered_edge = edge_for(mesh, material);
    const auto external_edge = edge_for(mesh, external);
    const auto missing_edge = edge_for(mesh, missing);
    require(registered_edge != inspection.value().edges.end() &&
                registered_edge->resolution ==
                    ProductionDependencyResolution::registered_node,
            "registered source edges are distinguished from external inputs");
    require(external_edge != inspection.value().edges.end() &&
                external_edge->resolution ==
                    ProductionDependencyResolution::declared_external_input &&
                inspection.value().external_inputs == std::vector{external},
            "caller-declared authoritative inputs are shown explicitly");
    require(missing_edge != inspection.value().edges.end() &&
                missing_edge->resolution ==
                    ProductionDependencyResolution::missing_input &&
                inspection.value().missing_inputs == std::vector{missing},
            "unregistered, undeclared dependencies produce an exact missing-input diagnostic");
    const auto no_external_inventory = graph.inspect();
    require(no_external_inventory && no_external_inventory.value().missing_inputs.size() == 2U,
            "inspection does not guess that an unregistered dependency is authoritative");
    require(!graph.inspect({external, external}),
            "duplicate declared external inputs are rejected");
    require(!graph.inspect({source}),
            "a graph node cannot also be claimed as an external input");

    const auto explanations = graph.explain_invalidation(material);
    require(explanations && explanations.value().size() == graph.size(),
            "invalidation explanation returns one row for every registered product");
    const auto explanation_for = [&explanations](const auto& product) {
        return std::find_if(explanations.value().begin(),
            explanations.value().end(), [&](const auto& explanation) {
                return explanation.product == product;
            });
    };
    const auto changed_row = explanation_for(material);
    const auto mesh_row = explanation_for(mesh);
    const auto unrelated_row = explanation_for(unrelated);
    require(changed_row != explanations.value().end() &&
                changed_row->invalidated &&
                changed_row->reason == ProductionInvalidationReason::changed_source,
            "inspection identifies the changed source node");
    require(mesh_row != explanations.value().end() && mesh_row->invalidated &&
                mesh_row->reason ==
                    ProductionInvalidationReason::direct_dependency_changed,
            "inspection explains a derived product through its changed dependency");
    require(mesh_row->via_dependency.has_value() &&
                *mesh_row->via_dependency == material,
            "invalidation explanation preserves the exact upstream dependency key");
    require(unrelated_row != explanations.value().end() &&
                !unrelated_row->invalidated &&
                unrelated_row->reason == ProductionInvalidationReason::not_affected,
            "inspection distinguishes unaffected products from invalidated products");
}

void representation_and_spatial_scope_are_cook_identity() {
    const auto base = cook_key("shared-source", "shared-output");
    auto beauty = base;
    beauty.representation_kind = "consumer/beauty";
    auto shadow = base;
    shadow.representation_kind = "consumer/shadow";
    auto tile = beauty;
    tile.spatial_scope = "tile/12/4";
    auto predicted = base;
    predicted.decision_context.truth_class = "predicted";
    auto sensor = base;
    sensor.decision_context.observer_class = "consumer/sensor";
    auto high_precision = base;
    high_precision.decision_context.precision_requirement = "precision/high";
    auto deferred = base;
    deferred.decision_context.materialization_requirement = "materialization/deferred";

    require(static_cast<bool>(beauty.validate()) &&
                static_cast<bool>(shadow.validate()) &&
                static_cast<bool>(tile.validate()) &&
                static_cast<bool>(predicted.validate()) &&
                static_cast<bool>(sensor.validate()) &&
                static_cast<bool>(high_precision.validate()) &&
                static_cast<bool>(deferred.validate()),
            "scoped cook keys validate");
    require(base != beauty && beauty != shadow && beauty != tile,
            "representation and spatial scope distinguish cook identities");
    require(base != predicted && base != sensor && base != high_precision &&
                base != deferred,
            "truth, observer, precision, and materialization context distinguish cook keys");
    require(base.canonical() != beauty.canonical() &&
                beauty.canonical() != tile.canonical() &&
                base.canonical() != predicted.canonical(),
            "canonical cook identity binds representation, scope, and decision context");

    auto overlong = base;
    overlong.representation_kind = std::string(129U, 'r');
    require(!overlong.validate(), "overlong representation identity is rejected");
    auto unsafe_scope = base;
    unsafe_scope.spatial_scope = "tile/12\n4";
    require(!unsafe_scope.validate(), "unsafe spatial scope is rejected");
    auto overlong_context = base;
    overlong_context.decision_context.truth_class = std::string(129U, 't');
    require(!overlong_context.validate(), "overlong decision context identifier is rejected");
    auto unsafe_context = base;
    unsafe_context.decision_context.observer_class = "consumer/\nprivate";
    require(!unsafe_context.validate(), "unsafe decision context identifier is rejected");

    carto::production::ProductionCookGraph first;
    require(static_cast<bool>(first.add_node(base)) &&
                static_cast<bool>(first.add_node(beauty)) &&
                static_cast<bool>(first.add_node(shadow)) &&
                static_cast<bool>(first.add_node(tile)) &&
                static_cast<bool>(first.add_node(predicted)) &&
                static_cast<bool>(first.add_node(sensor)) &&
                static_cast<bool>(first.add_node(high_precision)) &&
                static_cast<bool>(first.add_node(deferred)),
            "distinct scoped products coexist in the cook graph");
    const auto first_order = first.topological_order();
    require(first_order && first_order.value().size() == 8U,
            "cook graph retains every scoped product");

    carto::production::ProductionCookGraph reordered;
    require(static_cast<bool>(reordered.add_node(deferred)) &&
                static_cast<bool>(reordered.add_node(high_precision)) &&
                static_cast<bool>(reordered.add_node(sensor)) &&
                static_cast<bool>(reordered.add_node(predicted)) &&
                static_cast<bool>(reordered.add_node(tile)) &&
                static_cast<bool>(reordered.add_node(shadow)) &&
                static_cast<bool>(reordered.add_node(beauty)) &&
                static_cast<bool>(reordered.add_node(base)),
            "scoped products can be registered in a different order");
    const auto reordered_order = reordered.topological_order();
    require(reordered_order && reordered_order.value() == first_order.value(),
            "scoped cook ordering stays deterministic across insertion order");
}

void spatial_cook_invalidation_is_sparse_and_fail_closed() {
    using namespace carto::production;
    const auto changed = cook_key("road-source", "road-source");

    const SpatialTileRange left_range{
        .grid_identity = "world-grid",
        .level = 4U,
        .minimum_x = 0,
        .minimum_y = 0,
        .minimum_z = 0,
        .maximum_x = 3,
        .maximum_y = 3,
        .maximum_z = 0,
    };
    const SpatialTileRange right_range{
        .grid_identity = "world-grid",
        .level = 4U,
        .minimum_x = 4,
        .minimum_y = 0,
        .minimum_z = 0,
        .maximum_x = 7,
        .maximum_y = 3,
        .maximum_z = 0,
    };
    const SpatialTileRange dirty{
        .grid_identity = "world-grid",
        .level = 4U,
        .minimum_x = 1,
        .minimum_y = 1,
        .minimum_z = 0,
        .maximum_x = 2,
        .maximum_y = 2,
        .maximum_z = 0,
    };
    require(left_range.intersects(dirty) &&
                left_range.intersects(dirty).value() &&
                right_range.intersects(dirty) &&
                !right_range.intersects(dirty).value(),
            "typed tile ranges distinguish overlapping and unrelated regions");

    auto left = cook_key("terrain-left", "terrain-left");
    left.spatial_scope = left_range.canonical();
    auto right = cook_key("terrain-right", "terrain-right");
    right.spatial_scope = right_range.canonical();
    auto vegetation = cook_key("vegetation-left", "vegetation-left");
    vegetation.spatial_scope = left_range.canonical();
    const auto vegetation_right = cook_key(
        "vegetation-right", "vegetation-right");
    auto global_navigation = cook_key("navigation-global", "navigation-global");

    ProductionCookGraph graph;
    require(static_cast<bool>(graph.add_spatial_node(left, left_range, {changed})),
            "left spatial product enters the graph");
    require(static_cast<bool>(graph.add_spatial_node(right, right_range, {changed})),
            "right spatial product enters the graph");
    require(static_cast<bool>(graph.add_spatial_node(
                vegetation, left_range, {left})),
            "left downstream spatial product enters the graph");
    require(static_cast<bool>(graph.add_node(vegetation_right, {right})),
            "global downstream product enters behind a spatially filtered node");
    require(static_cast<bool>(graph.add_node(global_navigation, {left})),
            "global downstream product enters the graph");

    const auto sparse = graph.invalidation_order(changed, dirty);
    require(sparse && sparse.value().size() == 3U &&
                std::find(sparse.value().begin(), sparse.value().end(), left) !=
                    sparse.value().end() &&
                std::find(sparse.value().begin(), sparse.value().end(), vegetation) !=
                    sparse.value().end() &&
                std::find(sparse.value().begin(), sparse.value().end(), global_navigation) !=
                    sparse.value().end() &&
                std::find(sparse.value().begin(), sparse.value().end(), right) ==
                    sparse.value().end(),
            "dirty region invalidates only overlap plus downstream global products");
    const auto explanation = graph.explain_invalidation(changed, dirty);
    require(explanation && explanation.value().size() == graph.size(),
            "spatial invalidation explanation includes every graph product");
    const auto row_for = [&explanation](const auto& key) {
        return std::find_if(explanation.value().begin(), explanation.value().end(),
            [&key](const auto& row) { return row.product == key; });
    };
    const auto left_row = row_for(left);
    const auto right_row = row_for(right);
    const auto vegetation_row = row_for(vegetation);
    const auto vegetation_right_row = row_for(vegetation_right);
    const auto navigation_row = row_for(global_navigation);
    require(left_row != explanation.value().end() && left_row->invalidated &&
                left_row->reason == ProductionInvalidationReason::spatial_overlap,
            "overlapping spatial products explain their invalidation");
    require(right_row != explanation.value().end() && !right_row->invalidated &&
                right_row->reason == ProductionInvalidationReason::spatially_disjoint,
            "disjoint spatial products explain why work is skipped");
    require(vegetation_row != explanation.value().end() && vegetation_row->invalidated &&
                vegetation_row->via_dependency == left,
            "spatial invalidation explanation retains its downstream dependency cause");
    require(vegetation_right_row != explanation.value().end() &&
                !vegetation_right_row->invalidated &&
                vegetation_right_row->reason ==
                    ProductionInvalidationReason::upstream_spatially_disjoint &&
                vegetation_right_row->via_dependency == right,
            "a global descendant stays clean when its only spatial dependency is disjoint");
    require(navigation_row != explanation.value().end() && navigation_row->invalidated &&
                navigation_row->reason == ProductionInvalidationReason::global_footprint,
            "global products explicitly explain conservative spatial invalidation");

    auto mismatched_scope = left;
    mismatched_scope.spatial_scope = "unbound-scope";
    ProductionCookGraph rejected;
    require(!rejected.add_spatial_node(mismatched_scope, left_range, {changed}) &&
                rejected.size() == 0U,
            "spatial footprint must be part of the immutable cook identity");

    auto incompatible = dirty;
    incompatible.grid_identity = "another-grid";
    require(!graph.invalidation_order(changed, incompatible),
            "incompatible spatial frames fail closed instead of skipping work");

    auto invalid_range = dirty;
    invalid_range.minimum_x = invalid_range.maximum_x + 1;
    require(!graph.invalidation_order(changed, invalid_range),
            "invalid dirty bounds are rejected before traversal");

    auto unsafe_grid = dirty;
    unsafe_grid.grid_identity = "world\ngrid";
    require(!unsafe_grid.validate(), "unsafe grid identities are rejected");
}

void artifact_store_binds_bytes_to_admitted_receipts() {
    const auto root = std::filesystem::temp_directory_path() /
        "cartographer-production-closure-test";
    std::error_code cleanup_error;
    std::filesystem::remove_all(root, cleanup_error);
    carto::assets::BlobStore blobs(root / "blobs");
    carto::production::ProductionArtifactStore store(blobs);

    const std::string payload_text = "derived-render-mesh";
    const auto payload = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(payload_text.data()), payload_text.size()};
    auto receipt = admitted_receipt();
    receipt.output_digest = digest(payload_text);
    receipt.output_bytes = payload.size();
    require(static_cast<bool>(receipt.refresh_digest()),
            "artifact receipt refreshes after binding its payload");
    const carto::production::AdmissionPolicy policy{
        .max_measured_error = 0.05,
        .min_confidence = 0.9,
        .max_resident_bytes = 16'384U,
        .max_cook_milliseconds = std::nullopt,
        .max_cpu_milliseconds = std::nullopt,
        .max_gpu_milliseconds = std::nullopt,
        .max_disk_bytes = std::nullopt,
        .max_output_bytes = std::nullopt,
    };
    require(static_cast<bool>(store.publish(receipt, payload, receipt.key.source, policy)),
            "matching derived bytes publish with their receipt");
    const auto restored = store.read(receipt.key, receipt.key.source, policy);
    require(restored && std::string(reinterpret_cast<const char*>(restored.value().data()),
                                    restored.value().size()) == payload_text,
            "admitted derived bytes reopen through the receipt key");

    const auto wrong_payload = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>("tampered"), 8U};
    require(!store.publish(receipt, wrong_payload, receipt.key.source, policy),
            "payload digest mismatch is rejected before publication");
    require(store.ledger().size() == 1U,
            "rejected payload does not append evidence");

    const carto::production::AdmissionPolicy over_budget{
        .max_measured_error = 0.05,
        .min_confidence = 0.9,
        .max_resident_bytes = 16'384U,
        .max_cook_milliseconds = std::nullopt,
        .max_cpu_milliseconds = std::nullopt,
        .max_gpu_milliseconds = 0.0,
        .max_disk_bytes = std::nullopt,
        .max_output_bytes = std::nullopt,
    };
    auto expensive = receipt;
    expensive.cost.gpu_milliseconds = 1.0;
    require(static_cast<bool>(expensive.refresh_digest()),
            "over-budget receipt refreshes its evidence digest");
    require(!store.publish(expensive, payload, expensive.key.source, over_budget),
            "artifact store rejects an over-budget production receipt");
    require(store.ledger().size() == 1U,
            "over-budget publication does not append a receipt");

    const carto::production::AdmissionPolicy low_output_budget{
        .max_measured_error = 0.05,
        .min_confidence = 0.9,
        .max_resident_bytes = 16'384U,
        .max_cook_milliseconds = std::nullopt,
        .max_cpu_milliseconds = std::nullopt,
        .max_gpu_milliseconds = std::nullopt,
        .max_disk_bytes = std::nullopt,
        .max_output_bytes = static_cast<std::uint64_t>(payload.size() - 1U),
    };
    require(!store.publish(receipt, payload, receipt.key.source, low_output_budget),
            "artifact store rejects output above the per-publication size budget");
    require(store.ledger().size() == 1U,
            "over-sized output does not append a receipt");

    auto stale_source = receipt.key.source;
    stale_source.revision = carto::core::Revision{2U};
    const auto stale_read = store.read(receipt.key, stale_source, policy);
    require(!stale_read && stale_read.error().code == carto::core::ErrorCode::stale_data,
            "stale source cannot read an admitted derived artifact");

    std::filesystem::remove_all(root, cleanup_error);
}

void mirrored_uv_tangent_domains_preserve_corner_fidelity() {
    using namespace carto;
    using namespace production;
    const AuthoritativeSource source{
        "project/mirrored-uv-fixture", core::Revision{17U}, digest("mirrored-uv-source")};
    const auto mesh = render_mesh_fixture(false, false, false, false, true);
    const auto source_revision = mesh.revision();
    RenderMeshCompileOptions options;
    options.uv_set = 7U;
    options.uv1_set = 8U;
    options.vertex_color_layer = "color.display";
    options.additional_uv_sets = {9U};
    const auto without_tangents = compile_render_mesh_artifact(source, mesh, options);
    require(without_tangents && without_tangents.value().vertices.size() == 4U,
        "mirrored UV coordinates alone share the two source-edge vertices");
    const auto source_snapshot = without_tangents.value().serialize();
    require(static_cast<bool>(source_snapshot), "source projection serializes before tangent compile");
    options.generate_tangents = true;

    for (const bool group_by_material : {false, true}) {
        options.material_slot_layer = group_by_material
            ? std::optional<std::string>{"cartographer.material_slot"} : std::nullopt;
        const auto compiled = compile_render_mesh_artifact(source, mesh, options);
        require(compiled && compiled.value().vertices.size() == 6U,
            "opposite UV orientations split both shared tangent-domain vertices");
        const auto& artifact = compiled.value();
        require(static_cast<bool>(artifact.validate()), "mirrored tangent artifact validates");
        require(artifact.tangent_handedness_repairs == 0U,
            "valid mirrored tangent domains require no handedness repair");
        require(artifact.triangle_faces.front().value == (group_by_material ? 2U : 1U),
            "material grouping can reorder triangles without changing tangent domains");
        for (std::size_t triangle = 0U; triangle < artifact.triangle_faces.size(); ++triangle) {
            const bool mirrored = artifact.triangle_faces[triangle].value == 2U;
            for (std::size_t corner = 0U; corner < 3U; ++corner) {
                const auto& vertex = artifact.vertices[artifact.indices[triangle * 3U + corner]];
                require(vertex.tangent.has_value(), "every mirrored chart corner has a frame");
                const auto tangent = *vertex.tangent;
                require(tangent.w == (mirrored ? -1.0 : 1.0) &&
                        std::abs(tangent.x - (mirrored ? 0.0 : 1.0)) < 1e-12 &&
                        std::abs(tangent.y - (mirrored ? 1.0 : 0.0)) < 1e-12 &&
                        std::abs(tangent.z) < 1e-12,
                    "each mirrored chart retains its own tangent direction and handedness");
                const auto source_color = std::get<core::Vec4d>(
                    mesh.attributes().find("color.display")->values.at(
                        static_cast<std::size_t>(vertex.source_vertex.value - 1U)));
                require(vertex.uv1 && vertex.additional_uvs.size() == 1U && vertex.color &&
                        vertex.uv1->x == vertex.position.x * 0.5 &&
                        vertex.uv1->y == vertex.position.y * 0.5 &&
                        vertex.additional_uvs[0].x == vertex.position.x + 0.25 &&
                        vertex.additional_uvs[0].y == vertex.position.y * 0.75 &&
                        vertex.color->x == source_color.x && vertex.color->y == source_color.y &&
                        vertex.color->z == source_color.z && vertex.color->w == source_color.w,
                    "tangent splitting retains unrelated authored UV streams and color");
            }
        }
        for (const auto id : {geometry::VertexId{1U}, geometry::VertexId{3U}}) {
            require(std::count_if(artifact.vertices.begin(), artifact.vertices.end(),
                        [id](const auto& vertex) { return vertex.source_vertex == id; }) == 2,
                "both mirrored edge endpoints retain two frames and stable source identity");
        }
        const auto upload = pack_pbr_mesh_upload(artifact);
        require(upload && upload.value().vertices.size() == artifact.vertices.size(),
            "mirrored tangent splits reach the native PBR vertex stream");
        for (std::size_t index = 0U; index < artifact.vertices.size(); ++index) {
            require(upload.value().vertices[index].tangent[3U] ==
                    artifact.vertices[index].tangent->w,
                "PBR upload preserves the chart handedness");
        }
        const auto bytes = artifact.serialize();
        const auto repeated = compile_render_mesh_artifact(source, mesh, options);
        require(bytes && repeated, "mirrored artifact and deterministic repeat compile");
        const auto repeated_bytes = repeated.value().serialize();
        require(repeated_bytes && repeated_bytes.value() == bytes.value(),
            "mirrored tangent generation is byte deterministic");
        const auto reopened = RenderMeshArtifact::deserialize(bytes.value());
        require(static_cast<bool>(reopened), "mirrored tangent artifact reopens");
        const auto reopened_bytes = reopened.value().serialize();
        require(reopened_bytes && reopened_bytes.value() == bytes.value(),
            "mirrored frames persist without an artifact-format change");
    }

    auto without_frame_options = options;
    without_frame_options.generate_tangents = false;
    without_frame_options.material_slot_layer = std::nullopt;
    const auto after = compile_render_mesh_artifact(source, mesh, without_frame_options);
    require(static_cast<bool>(after), "source projection recompiles after tangent generation");
    const auto after_bytes = after.value().serialize();
    require(mesh.revision() == source_revision && after_bytes &&
            after_bytes.value() == source_snapshot.value() &&
            mesh.attributes().find("cartographer.tangent.7") == nullptr,
        "generated tangent seams never mutate source geometry, UVs, attributes, or revision");

    auto secondary_seam_mesh = render_mesh_fixture(false, false, false, true);
    auto secondary_payload = secondary_seam_mesh.attributes();
    auto skewed_uv = *secondary_payload.find("uv.render");
    const auto secondary_topology = secondary_seam_mesh.topology();
    require(static_cast<bool>(secondary_topology), "secondary seam fixture exposes topology");
    for (std::size_t i = 0U; i < secondary_topology.value().corners.size(); ++i) {
        if (secondary_topology.value().corners[i].vertex == geometry::VertexId{4U}) {
            skewed_uv.values[i] = core::Vec2d{0.0, 0.5};
        }
    }
    require(static_cast<bool>(secondary_payload.remove_layer("uv.render")) &&
            static_cast<bool>(secondary_payload.add_layer(std::move(skewed_uv))) &&
            static_cast<bool>(secondary_seam_mesh.set_attribute_payload(
                std::move(secondary_payload), secondary_seam_mesh.uv_sets())),
        "same-orientation chart fixture has unequal per-triangle tangent directions");
    const auto secondary = compile_render_mesh_artifact(source, secondary_seam_mesh, options);
    require(secondary && secondary.value().vertices.size() == 5U,
        "unrelated additional UV seam retains only its authored vertex split");
    const auto smoothed_direction = core::Vec3d{2.0, -1.0, 0.0}.normalized();
    for (const auto& vertex : secondary.value().vertices) {
        if (vertex.source_vertex != geometry::VertexId{1U}) continue;
        require(vertex.tangent &&
                std::abs(vertex.tangent->x - smoothed_direction.x) < 1e-12 &&
                std::abs(vertex.tangent->y - smoothed_direction.y) < 1e-12 &&
                vertex.tangent->w == 1.0,
            "UV0 tangent smoothing crosses unrelated UV and material splits");
    }

    auto authored_mesh = mesh;
    auto payload = authored_mesh.attributes();
    const auto topology = authored_mesh.topology();
    require(static_cast<bool>(topology), "authored-frame fixture exposes corner topology");
    std::vector<attributes::AttributeValue> authored_frames;
    for (const auto& corner : topology.value().corners) {
        authored_frames.emplace_back(core::Vec4d{
            0.6, 0.8, 0.0, corner.face.value == 2U ? -1.0 : 1.0});
    }
    require(static_cast<bool>(payload.add_layer({
                {"cartographer.tangent.7", attributes::AttributeDomain::corner,
                    attributes::AttributeType::vec4}, std::move(authored_frames)})) &&
            static_cast<bool>(authored_mesh.set_attribute_payload(
                std::move(payload), authored_mesh.uv_sets())),
        "authored mirrored tangent fixture binds exact source frames");
    const auto authored = compile_render_mesh_artifact(source, authored_mesh, options);
    require(authored && authored.value().vertices.size() == 6U &&
            std::all_of(authored.value().vertices.begin(), authored.value().vertices.end(),
                [](const auto& vertex) {
                    return vertex.tangent && vertex.tangent->x == 0.6 &&
                        vertex.tangent->y == 0.8 && vertex.tangent->z == 0.0;
                }),
        "valid imported tangent frames remain authoritative instead of being regenerated");

    // A normal can legitimately oppose geometric winding. Both generated and
    // authored frames must use that normal when determining handedness.
    auto reverse_normal_mesh = mesh;
    auto reverse_payload = reverse_normal_mesh.attributes();
    std::vector<attributes::AttributeValue> reverse_normals(
        topology.value().corners.size(), core::Vec3d{0.0, 0.0, -1.0});
    require(static_cast<bool>(reverse_payload.add_layer({
                {"cartographer.normal0", attributes::AttributeDomain::corner,
                    attributes::AttributeType::vec3}, std::move(reverse_normals)})) &&
            static_cast<bool>(reverse_normal_mesh.set_attribute_payload(
                std::move(reverse_payload), reverse_normal_mesh.uv_sets())),
        "opposite normal fixture preserves source winding and UVs");
    const auto reversed_generated = compile_render_mesh_artifact(source, reverse_normal_mesh, options);
    require(static_cast<bool>(reversed_generated), "opposite normals generate tangent frames");
    require(reversed_generated.value().tangent_handedness_repairs == 0U,
        "valid generated frames with opposite normals need no repair");
    for (std::size_t triangle = 0U; triangle < reversed_generated.value().triangle_faces.size(); ++triangle) {
        const double expected = reversed_generated.value().triangle_faces[triangle].value == 2U ? 1.0 : -1.0;
        for (std::size_t corner = 0U; corner < 3U; ++corner) {
            const auto& vertex = reversed_generated.value().vertices[
                reversed_generated.value().indices[triangle * 3U + corner]];
            require(vertex.tangent && vertex.tangent->w == expected,
                "generated handedness follows normal and UV orientation");
        }
    }
    auto reverse_authored_payload = reverse_normal_mesh.attributes();
    std::vector<attributes::AttributeValue> reverse_frames;
    for (const auto& corner : topology.value().corners)
        reverse_frames.emplace_back(core::Vec4d{0.6, 0.8, 0.0,
            corner.face.value == 2U ? 1.0 : -1.0});
    require(static_cast<bool>(reverse_authored_payload.add_layer({
                {"cartographer.tangent.7", attributes::AttributeDomain::corner,
                    attributes::AttributeType::vec4}, std::move(reverse_frames)})) &&
            static_cast<bool>(reverse_normal_mesh.set_attribute_payload(
                std::move(reverse_authored_payload), reverse_normal_mesh.uv_sets())),
        "opposite normal fixture binds authored frames");
    const auto reversed_authored = compile_render_mesh_artifact(source, reverse_normal_mesh, options);
    require(static_cast<bool>(reversed_authored), "valid authored frames with opposite normals are accepted");
    for (std::size_t triangle = 0U; triangle < reversed_authored.value().triangle_faces.size(); ++triangle) {
        const double expected = reversed_authored.value().triangle_faces[triangle].value == 2U ? 1.0 : -1.0;
        for (std::size_t corner = 0U; corner < 3U; ++corner) {
            const auto& vertex = reversed_authored.value().vertices[
                reversed_authored.value().indices[triangle * 3U + corner]];
            require(vertex.tangent && vertex.tangent->x == 0.6 && vertex.tangent->y == 0.8 &&
                    vertex.tangent->w == expected,
                "authored frame remains unchanged for opposite normals");
        }
    }

    auto ambiguous_mesh = reverse_normal_mesh;
    auto ambiguous_payload = ambiguous_mesh.attributes();
    const auto normal_descriptor = ambiguous_payload.find("cartographer.normal0")->descriptor;
    const auto tangent_descriptor = ambiguous_payload.find("cartographer.tangent.7")->descriptor;
    std::vector<attributes::AttributeValue> in_plane_normals(
        topology.value().corners.size(), core::Vec3d{1.0, 0.0, 0.0});
    std::vector<attributes::AttributeValue> in_plane_frames(
        topology.value().corners.size(), core::Vec4d{0.0, 1.0, 0.0, 1.0});
    require(static_cast<bool>(ambiguous_payload.remove_layer(normal_descriptor.id)) &&
            static_cast<bool>(ambiguous_payload.remove_layer(tangent_descriptor.id)) &&
            static_cast<bool>(ambiguous_payload.add_layer({normal_descriptor, std::move(in_plane_normals)})) &&
            static_cast<bool>(ambiguous_payload.add_layer({tangent_descriptor, std::move(in_plane_frames)})) &&
            static_cast<bool>(ambiguous_mesh.set_attribute_payload(
                std::move(ambiguous_payload), ambiguous_mesh.uv_sets())),
        "ambiguous frame fixture binds a normal in the face plane");
    const auto ambiguous = compile_render_mesh_artifact(source, ambiguous_mesh, options);
    require(!ambiguous && ambiguous.error().message.find("ambiguous") != std::string::npos,
        "a frame with undefined normal-to-face orientation is rejected explicitly");

    auto invalid_authored = authored_mesh;
    auto invalid_payload = invalid_authored.attributes();
    const auto invalid_descriptor = invalid_payload.find("cartographer.tangent.7")->descriptor;
    auto invalid_frames = invalid_payload.find("cartographer.tangent.7")->values;
    auto& invalid_frame = std::get<core::Vec4d>(invalid_frames.front());
    invalid_frame.w = -invalid_frame.w;
    require(static_cast<bool>(invalid_payload.remove_layer(invalid_descriptor.id)) &&
            static_cast<bool>(invalid_payload.add_layer({invalid_descriptor, std::move(invalid_frames)})) &&
            static_cast<bool>(invalid_authored.set_attribute_payload(
                std::move(invalid_payload), invalid_authored.uv_sets())),
            "authored tangent corruption changes only the test fixture's frame");
    const auto rejected = compile_render_mesh_artifact(source, invalid_authored, options);
    require(!rejected && rejected.error().message.find("handedness") != std::string::npos,
            "an authored frame that contradicts its UV triangle is rejected explicitly");

}

void pbr_float32_projection_preserves_triangle_and_uv_orientation() {
    using namespace carto;
    using namespace production;
    const AuthoritativeSource source{
        "project/float32-fixture", core::Revision{2U}, digest("float32-upload-source")};
    RenderMeshCompileOptions options;
    options.uv_set = 7U;
    options.generate_tangents = true;
    const auto compiled = compile_render_mesh_artifact(
        source, render_mesh_fixture(false, false), options);
    require(static_cast<bool>(compiled), "float32 upload fixture compiles");
    auto artifact = compiled.value();
    // Keep one valid triangle so every numerical case isolates one boundary.
    std::vector<RenderMeshVertex> triangle_vertices;
    for (std::size_t i = 0U; i < 3U; ++i) {
        triangle_vertices.push_back(artifact.vertices[artifact.indices[i]]);
    }
    artifact.vertices = std::move(triangle_vertices);
    artifact.indices = {0U, 1U, 2U};
    artifact.triangle_faces.resize(1U);
    artifact.submeshes = {{std::nullopt, 0U, 3U}};
    require(static_cast<bool>(artifact.validate()), "single-triangle source artifact validates");
    const auto baseline = pack_pbr_mesh_upload(artifact);
    require(static_cast<bool>(baseline), "representable baseline packs for native PBR");

    auto repeated_index = baseline.value();
    repeated_index.indices[1U] = repeated_index.indices[0U];
    require(!repeated_index.validate(), "standalone upload rejects repeated triangle indices");
    auto collinear = baseline.value();
    collinear.vertices[0U].position = {0.0F, 0.0F, 0.0F, 1.0F};
    collinear.vertices[1U].position = {1.0F, 0.0F, 0.0F, 1.0F};
    collinear.vertices[2U].position = {2.0F, 0.0F, 0.0F, 1.0F};
    require(!collinear.validate(), "standalone upload rejects distinct but collinear vertices");

    const auto require_narrowing_refusal = [](const RenderMeshArtifact& candidate,
                                             std::string_view reason) {
        require(static_cast<bool>(candidate.validate()), "narrowing fixture is valid in double precision");
        const auto before = candidate.serialize();
        require(static_cast<bool>(before), "narrowing fixture serializes before conversion");
        const auto packed = pack_pbr_mesh_upload(candidate);
        require(!packed && packed.error().message.find(reason) != std::string::npos,
            "native PBR narrowing refuses the specific fidelity loss");
        const auto after = candidate.serialize();
        require(after && after.value() == before.value(),
            "refused float32 projection leaves the input artifact unchanged");
    };

    auto collapsed_geometry = artifact;
    for (auto& vertex : collapsed_geometry.vertices) vertex.position.x += 100'000'000.0;
    require_narrowing_refusal(collapsed_geometry, "collapsed or degenerate triangle");
    auto collapsed_uv = artifact;
    for (auto& vertex : collapsed_uv.vertices) vertex.uv->x += 100'000'000.0;
    require_narrowing_refusal(collapsed_uv, "authored UV orientation");

    // These corners have negative double-precision area but positive area
    // after float32 rounding. No corner is merged, so a zero-area check alone
    // cannot detect the reversed surface/UV orientation.
    const double unit = std::ldexp(1.0, -23);
    const std::array<core::Vec2d, 3U> reversed_coordinates{{
        {0.0, 0.0}, {1.0 + 0.6 * unit, 1.0 + 0.4 * unit},
        {2.0 + 0.98 * unit, 2.0 - 0.98 * unit}}};
    auto reversed_geometry = artifact;
    auto reversed_uv = artifact;
    for (std::size_t i = 0U; i < 3U; ++i) {
        const auto value = reversed_coordinates[i];
        reversed_geometry.vertices[i].position = {value.x, value.y, 0.0};
        reversed_uv.vertices[i].uv = value;
    }
    require_narrowing_refusal(reversed_geometry, "reverses a triangle orientation");
    require_narrowing_refusal(reversed_uv, "authored UV orientation");

    auto invented_uv_area = artifact;
    invented_uv_area.vertices[0U].uv = core::Vec2d{0.0, 0.0};
    invented_uv_area.vertices[1U].uv = core::Vec2d{1.0 + unit, 1.0 + 2.0 * unit};
    invented_uv_area.vertices[2U].uv = core::Vec2d{3.0 + 3.0 * unit, 3.0 + 6.0 * unit};
    require_narrowing_refusal(invented_uv_area, "authored UV orientation");

    auto large_geometry = artifact;
    for (auto& vertex : large_geometry.vertices) vertex.position = vertex.position * 1e30;
    require(static_cast<bool>(pack_pbr_mesh_upload(large_geometry)),
        "representable large triangles do not overflow the validation arithmetic");
    auto tiny_uv = artifact;
    for (auto& vertex : tiny_uv.vertices) *vertex.uv = *vertex.uv * 1e-8;
    require(static_cast<bool>(pack_pbr_mesh_upload(tiny_uv)),
        "small but representable UV area is not rejected by an absolute area threshold");
    auto underflow_uv = artifact;
    underflow_uv.vertices[0U].uv = core::Vec2d{0.0, 0.0};
    underflow_uv.vertices[1U].uv = core::Vec2d{1e-170, 0.0};
    underflow_uv.vertices[2U].uv = core::Vec2d{0.0, 1e-170};
    require_narrowing_refusal(underflow_uv, "authored UV orientation");
    auto anisotropic_uv = artifact;
    anisotropic_uv.vertices[0U].uv = core::Vec2d{0.0, 0.0};
    anisotropic_uv.vertices[1U].uv = core::Vec2d{1e-10, 1e-320};
    anisotropic_uv.vertices[2U].uv = core::Vec2d{2e-10, 1e-320};
    require_narrowing_refusal(anisotropic_uv, "authored UV orientation");
    auto subtraction_loss_uv = artifact;
    subtraction_loss_uv.vertices[0U].uv = core::Vec2d{1.0, 1.0};
    subtraction_loss_uv.vertices[1U].uv = core::Vec2d{1e-170, 0.0};
    subtraction_loss_uv.vertices[2U].uv = core::Vec2d{0.0, 1e-170};
    require_narrowing_refusal(subtraction_loss_uv, "cannot certify authored UV orientation");
    auto mirrored_uv = artifact;
    for (auto& vertex : mirrored_uv.vertices) {
        vertex.uv->x = -vertex.uv->x;
        vertex.tangent->x = -vertex.tangent->x;
        vertex.tangent->w = -vertex.tangent->w;
    }
    require(static_cast<bool>(pack_pbr_mesh_upload(mirrored_uv)),
        "representable negative UV orientation remains supported");
    auto degenerate_uv = artifact;
    for (auto& vertex : degenerate_uv.vertices) vertex.uv = core::Vec2d{};
    require(static_cast<bool>(pack_pbr_mesh_upload(degenerate_uv)),
        "explicit authored constant UVs remain constant without fabricating area");

    auto no_uv = artifact;
    no_uv.uv_set_id.reset();
    no_uv.uv1_set_id.reset();
    for (auto& vertex : no_uv.vertices) {
        vertex.uv.reset();
        vertex.uv1.reset();
        vertex.tangent.reset();
    }
    // Removing the UV streams removes their identities with them.
    no_uv.uv_set_id.reset();
    const auto constants = render::pack_material_for_gpu(render::StandardMaterial{});
    require(static_cast<bool>(constants), "texture-free proof is valid");
    const std::array materials{constants.value()};
    const auto neutral_projection = pack_pbr_mesh_upload(no_uv, materials);
    if (!neutral_projection)
        std::cerr << "texture-free neutral projection: " << neutral_projection.error().message << '\n';
    require(static_cast<bool>(neutral_projection), "texture-free neutral UV projection remains valid");
    for (auto& vertex : no_uv.vertices) vertex.position.x += 100'000'000.0;
    require(!pack_pbr_mesh_upload(no_uv, materials),
        "texture-free proof does not bypass the geometry-collapse gate");
}

void render_mesh_artifact_is_deterministic_and_fail_closed() {
    using namespace carto;
    using namespace production;
    const AuthoritativeSource source{
        "project/fixture",
        core::Revision{17U},
        digest("serialized-cartographer-project-v17"),
    };
    const geometry::EditableMesh mesh = render_mesh_fixture();
    const RenderMeshCompileOptions options{
        .uv_set = 7U,
        .uv1_set = 8U,
        .generate_tangents = true,
        .material_slot_layer = "cartographer.material_slot",
        .vertex_color_layer = "color.display",
        .normal_layer = std::nullopt,
        .additional_uv_sets = {9U},
    };
    const auto compiled = compile_render_mesh_artifact(source, mesh, options);
    require(static_cast<bool>(compiled), "authored mesh compiles to a render artifact");
    const RenderMeshArtifact& artifact = compiled.value();
    require(static_cast<bool>(artifact.validate()), "render artifact validates");
    require(std::all_of(artifact.vertices.begin(), artifact.vertices.end(),
                [](const auto& vertex) {
                    return std::abs(vertex.normal.x) < 1e-12 &&
                        std::abs(vertex.normal.y) < 1e-12 && vertex.normal.z > 0.99;
                }),
            "missing authored normals retain geometry-derived render normals");
    const auto artifact_bounds = artifact.bounds();
    const auto cluster_bounds = artifact.submesh_bounds();
    require(artifact_bounds && cluster_bounds && cluster_bounds.value().size() == 2U,
            "render artifact derives global and material-cluster bounds");
    require(artifact_bounds.value().aabb.minimum.x == 0.0 &&
                artifact_bounds.value().aabb.minimum.y == 0.0 &&
                artifact_bounds.value().aabb.maximum.x == 1.0 &&
                artifact_bounds.value().aabb.maximum.y == 1.0 &&
                artifact_bounds.value().sphere_center.x == 0.5 &&
                artifact_bounds.value().sphere_center.y == 0.5 &&
                std::abs(artifact_bounds.value().sphere_radius - std::sqrt(0.5)) < 1e-12,
            "render artifact bounds are deterministic in authored coordinates");
    require(std::all_of(cluster_bounds.value().begin(), cluster_bounds.value().end(),
                [](const RenderMeshBounds& bounds) {
                    return static_cast<bool>(bounds.validate()) && bounds.sphere_radius > 0.0;
                }),
            "each material submesh has a finite non-empty cluster bound");
    auto malformed_bounds = artifact_bounds.value();
    malformed_bounds.sphere_center.x = malformed_bounds.aabb.maximum.x + 1.0;
    require(!malformed_bounds.validate(),
            "render-mesh bounds reject a sphere center outside the AABB");
    require(artifact.source_revision == source.revision &&
                artifact.mesh_revision == mesh.revision() &&
                artifact.source_digest == source.content_digest,
            "artifact binds enclosing source and exact mesh revisions");
    require(artifact.vertices.size() == 5U && artifact.indices.size() == 6U &&
                artifact.triangle_faces.size() == 2U,
            "artifact splits the authored UV seam and shares seam-compatible vertices");
    require(artifact.additional_uv_set_ids == std::vector<attributes::UvSetId>{9U} &&
                std::all_of(artifact.vertices.begin(), artifact.vertices.end(),
                    [](const auto& vertex) {
                        return vertex.additional_uvs.size() == 1U &&
                            vertex.additional_uvs.front().finite();
                    }),
            "artifact carries an identity-bound third authored UV stream");
    require(artifact.submeshes.size() == 2U &&
                artifact.submeshes[0].material_slot == 3U &&
                artifact.submeshes[1].material_slot == 9U &&
                artifact.submeshes[0].first_index == 0U &&
                artifact.submeshes[0].index_count == 3U &&
                artifact.submeshes[1].first_index == 3U &&
                artifact.submeshes[1].index_count == 3U,
            "material slots become deterministic sorted contiguous submeshes");
    require(artifact.triangle_faces[0].value == 2U &&
                artifact.triangle_faces[1].value == 1U,
            "triangle provenance follows deterministic material grouping");
    require(std::all_of(artifact.vertices.begin(), artifact.vertices.end(), [](const auto& vertex) {
                return vertex.uv.has_value() && vertex.uv1.has_value() &&
                    vertex.color.has_value() && vertex.tangent.has_value();
            }),
            "explicit UV0, UV1, color, and tangent requests produce complete vertex attributes");
    require(std::count_if(artifact.vertices.begin(), artifact.vertices.end(), [&](const auto& vertex) {
                return vertex.source_vertex == geometry::VertexId{1U};
            }) == 2,
            "one stable source vertex is duplicated at the authored UV seam");
    const auto additional_uv_seam = compile_render_mesh_artifact(
        source, render_mesh_fixture(false, false, false, true), options);
    require(additional_uv_seam && additional_uv_seam.value().vertices.size() == 5U &&
                std::count_if(additional_uv_seam.value().vertices.begin(),
                    additional_uv_seam.value().vertices.end(), [](const auto& vertex) {
                        return vertex.source_vertex == geometry::VertexId{1U};
                    }) == 2,
            "an additional UV seam splits the render vertex without losing lineage");

    const geometry::EditableMesh normal_seam_mesh = render_mesh_with_normal_seam();
    RenderMeshCompileOptions normal_seam_options;
    normal_seam_options.uv_set = 7U;
    normal_seam_options.generate_tangents = true;
    const auto normal_seam_artifact = compile_render_mesh_artifact(
        source, normal_seam_mesh, normal_seam_options);
    require(normal_seam_artifact && normal_seam_artifact.value().vertices.size() == 6U,
            "authored hard-normal seams split render vertices independently of UV seams");
    for (const geometry::VertexId source_vertex :
         {geometry::VertexId{1U}, geometry::VertexId{3U}}) {
        std::vector<core::Vec3d> normals;
        for (const auto& vertex : normal_seam_artifact.value().vertices) {
            if (vertex.source_vertex == source_vertex) normals.push_back(vertex.normal);
        }
        require(normals.size() == 2U &&
                    std::abs(carto::core::dot(normals[0], normals[1])) < 0.999 &&
                    normals[0].z > 0.99 && normals[1].z > 0.99,
                "shared source corners retain distinct normalized authored normals");
    }
    require(std::all_of(
                normal_seam_artifact.value().vertices.begin(),
                normal_seam_artifact.value().vertices.end(),
                [](const auto& vertex) { return vertex.tangent.has_value(); }),
            "tangent generation uses each authored normal seam frame");
    const auto normal_seam_upload = pack_pbr_mesh_upload(normal_seam_artifact.value());
    require(normal_seam_upload &&
                normal_seam_upload.value().vertices.size() ==
                    normal_seam_artifact.value().vertices.size(),
            "authored normal seams reach the native PBR vertex stream");
    const auto normal_seam_bytes = normal_seam_artifact.value().serialize();
    require(static_cast<bool>(normal_seam_bytes),
            "derived normal seam artifact serializes");
    require(normal_seam_bytes.value()[12U] >= 4U &&
                normal_seam_bytes.value()[12U] == carto::production::kRenderMeshArtifactFormatVersion,
            "authored normal seam semantics use the current render-mesh artifact (v4 or later)");
    const auto reopened_normal_seam =
        RenderMeshArtifact::deserialize(normal_seam_bytes.value());
    require(static_cast<bool>(reopened_normal_seam),
            "serialized hard-normal seam artifact reopens");
    const auto reencoded_normal_seam = reopened_normal_seam.value().serialize();
    require(reencoded_normal_seam &&
                reencoded_normal_seam.value() == normal_seam_bytes.value(),
            "derived hard-normal seams survive deterministic render-artifact reopen");
    auto mislabeled_v2_normal_seam = normal_seam_bytes.value();
    mislabeled_v2_normal_seam[12U] = 2U;
    require(!RenderMeshArtifact::deserialize(mislabeled_v2_normal_seam),
            "v2 decoder rejects v3 normal-seam semantics mislabeled as legacy data");

    RenderMeshCompileOptions missing_normal_options;
    missing_normal_options.normal_layer = "normal.missing";
    require(!compile_render_mesh_artifact(
                source, normal_seam_mesh, missing_normal_options),
            "explicit missing normal-layer requests fail closed");
    RenderMeshCompileOptions invalid_normal_options;
    invalid_normal_options.normal_layer = "normal.custom";
    require(!compile_render_mesh_artifact(
                source, render_mesh_with_zero_normal(), invalid_normal_options),
            "zero-length authored normals fail closed before render publication");
    geometry::EditableMesh wrong_domain_mesh = render_mesh_fixture();
    attributes::AttributeSet wrong_domain_payload = wrong_domain_mesh.attributes();
    std::vector<attributes::AttributeValue> vertex_normals(
        4U, core::Vec3d{0.0, 0.0, 1.0});
    require(static_cast<bool>(wrong_domain_payload.add_layer({
                {"normal.vertex", attributes::AttributeDomain::vertex,
                 attributes::AttributeType::vec3},
                std::move(vertex_normals)})),
            "wrong-domain fixture has a structurally valid vertex-normal layer");
    require(static_cast<bool>(wrong_domain_mesh.set_attribute_payload(
                std::move(wrong_domain_payload), wrong_domain_mesh.uv_sets())),
            "wrong-domain fixture binds its attribute payload");
    RenderMeshCompileOptions wrong_domain_options;
    wrong_domain_options.normal_layer = "normal.vertex";
    require(!compile_render_mesh_artifact(
                source, wrong_domain_mesh, wrong_domain_options),
            "render compilation rejects vertex normals where per-corner normals are required");

    const auto upload = pack_pbr_mesh_upload(artifact);
    require(upload && static_cast<bool>(upload.value().validate()),
            "compiled render artifact packs into the native PBR vertex ABI");
    require(upload.value().source_revision == artifact.source_revision &&
                upload.value().mesh_revision == artifact.mesh_revision &&
                upload.value().source_digest == artifact.source_digest &&
                upload.value().indices == artifact.indices &&
                upload.value().submeshes == artifact.submeshes,
            "native PBR upload preserves source identity, topology, and material ranges");
    require(upload.value().resident_bytes() ==
                upload.value().vertices.size() * sizeof(PbrUploadVertex) +
                    upload.value().indices.size() * sizeof(std::uint32_t),
            "native PBR upload reports exact vertex and index residency bytes");
    require(std::all_of(upload.value().vertices.begin(), upload.value().vertices.end(),
                [](const PbrUploadVertex& vertex) {
                    return vertex.position[3U] == 1.0F &&
                        (vertex.tangent[3U] == -1.0F || vertex.tangent[3U] == 1.0F);
                }),
            "native PBR upload emits positional W and tangent handedness explicitly");

    auto invalid_upload = upload.value();
    invalid_upload.indices.front() = static_cast<std::uint32_t>(invalid_upload.vertices.size());
    require(!invalid_upload.validate(), "native PBR upload rejects out-of-range indices");

    auto float_overflow = artifact;
    const auto overflow_vertex = std::find_if(
        float_overflow.vertices.begin(), float_overflow.vertices.end(),
        [&](const auto& candidate) {
            return std::count_if(
                float_overflow.vertices.begin(), float_overflow.vertices.end(),
                [&](const auto& other) {
                    return other.source_vertex == candidate.source_vertex;
                }) == 1;
        });
    require(overflow_vertex != float_overflow.vertices.end(),
            "float-overflow fixture has a non-seam source vertex");
    overflow_vertex->position.z = 1e40;
    require(static_cast<bool>(float_overflow.validate()) &&
                !pack_pbr_mesh_upload(float_overflow),
            "native PBR upload rejects finite doubles outside the float32 range");

    auto inconsistent_seam = artifact;
    const auto seam_vertex = std::find_if(
        inconsistent_seam.vertices.begin(), inconsistent_seam.vertices.end(),
        [&](const auto& vertex) { return vertex.source_vertex == geometry::VertexId{1U}; });
    require(seam_vertex != inconsistent_seam.vertices.end(),
            "seam fixture exposes its source vertex");
    seam_vertex->position.x += 0.25;
    require(!inconsistent_seam.validate(),
            "UV duplicates cannot claim conflicting source geometry");
    auto degenerate_geometry = artifact;
    const std::uint32_t collapsed_vertex = degenerate_geometry.indices[2U];
    const std::uint32_t other_vertex = degenerate_geometry.indices[1U];
    degenerate_geometry.vertices[collapsed_vertex].position =
        degenerate_geometry.vertices[other_vertex].position;
    require(!degenerate_geometry.validate(),
            "artifact validation rejects triangles collapsed after compilation");

    const auto encoded = artifact.serialize();
    require(static_cast<bool>(encoded), "valid render artifact serializes");
    const auto encoded_again = artifact.serialize();
    require(encoded_again && encoded_again.value() == encoded.value(),
            "artifact serialization is byte-for-byte deterministic");
    const auto decoded = RenderMeshArtifact::deserialize(encoded.value());
    require(static_cast<bool>(decoded), "valid render artifact deserializes");
    const auto reencoded = decoded.value().serialize();
    require(reencoded && reencoded.value() == encoded.value(),
            "artifact deserialization preserves its canonical bytes");
    const auto& reopened_additional_uvs =
        decoded.value().vertices.front().additional_uvs;
    const auto& source_additional_uvs = artifact.vertices.front().additional_uvs;
    require(decoded.value().additional_uv_set_ids == artifact.additional_uv_set_ids &&
                reopened_additional_uvs.size() == source_additional_uvs.size() &&
                std::equal(reopened_additional_uvs.begin(),
                    reopened_additional_uvs.end(), source_additional_uvs.begin(),
                    [](core::Vec2d left, core::Vec2d right) {
                        return left.x == right.x && left.y == right.y;
                    }),
            "additional UV identities and corner-split coordinates survive artifact reopen");
    // UV authoring uses 64-bit identities, while artifact v4 has 32-bit
    // additional-stream IDs. Exact maximum values must survive; wider IDs
    // must never silently become a different, otherwise valid identity.
    const attributes::UvSetId wire_max_uv =
        std::numeric_limits<std::uint32_t>::max();
    auto maximum_uv_identity = artifact;
    maximum_uv_identity.additional_uv_set_ids.front() = wire_max_uv;
    const auto maximum_uv_bytes = maximum_uv_identity.serialize();
    require(static_cast<bool>(maximum_uv_bytes),
            "maximum wire-width additional UV identity remains supported");
    const auto maximum_uv_restored = RenderMeshArtifact::deserialize(maximum_uv_bytes.value());
    require(maximum_uv_restored &&
                maximum_uv_restored.value().additional_uv_set_ids ==
                    maximum_uv_identity.additional_uv_set_ids,
            "maximum wire-width additional UV identity survives exact round trip");
    const attributes::UvSetId wider_uv = wire_max_uv + 10ULL; // would alias ID 9
    auto oversized_uv_identity = artifact;
    oversized_uv_identity.additional_uv_set_ids.front() = wider_uv;
    const auto oversized_uv_bytes = oversized_uv_identity.serialize();
    if (oversized_uv_bytes) {
        const auto restored_wide_uv = RenderMeshArtifact::deserialize(oversized_uv_bytes.value());
        require(restored_wide_uv &&
                    restored_wide_uv.value().additional_uv_set_ids ==
                        oversized_uv_identity.additional_uv_set_ids,
                "additional UV identity must never silently narrow to a different valid ID");
    }
    require(!oversized_uv_identity.validate() && !oversized_uv_identity.serialize(),
            "artifact v4 refuses additional UV identities beyond its wire width");
    for (const auto boundary_identity : {wire_max_uv, wider_uv}) {
        auto boundary_mesh = render_mesh_fixture();
        auto boundary_payload = boundary_mesh.attributes();
        auto boundary_layer = *boundary_payload.find("uv.detail");
        boundary_layer.descriptor.id = "uv.wire-boundary";
        require(static_cast<bool>(boundary_payload.add_layer(std::move(boundary_layer))),
                "wire-boundary fixture has a separate authored UV layer");
        auto boundary_sets = boundary_mesh.uv_sets();
        require(static_cast<bool>(boundary_sets.add({boundary_identity, "Wire boundary",
                    "uv.wire-boundary", false, false, false, 1U})),
                "64-bit authoring preserves the requested boundary identity");
        require(static_cast<bool>(boundary_mesh.set_attribute_payload(
                    std::move(boundary_payload), std::move(boundary_sets))),
                "wire-boundary fixture remains a valid authored mesh");
        auto boundary_options = options;
        boundary_options.additional_uv_sets = {boundary_identity};
        const auto boundary_product = compile_render_mesh_artifact(
            source, boundary_mesh, boundary_options);
        if (boundary_identity == wire_max_uv) {
            require(boundary_product && boundary_product.value().validate(),
                    "compiler preserves the largest supported additional UV identity");
            const auto boundary_bytes = boundary_product.value().serialize();
            require(static_cast<bool>(boundary_bytes), "maximum-ID compiled artifact serializes");
            const auto boundary_restored = RenderMeshArtifact::deserialize(boundary_bytes.value());
            require(boundary_restored &&
                        boundary_restored.value().additional_uv_set_ids ==
                            std::vector<attributes::UvSetId>{boundary_identity},
                    "largest supported compiled identity survives consumer decode");
        } else {
            require(!boundary_product,
                    "compiler refuses unrepresentable additional UV identity before publication");
        }
    }

    auto zero_additional_uv_identity = artifact;
    zero_additional_uv_identity.additional_uv_set_ids.front() = 0U;
    require(!zero_additional_uv_identity.validate(),
            "render artifact rejects zero additional UV-set identities");
    auto incomplete_additional_uv_vertex = artifact;
    incomplete_additional_uv_vertex.vertices.front().additional_uvs.clear();
    require(!incomplete_additional_uv_vertex.validate(),
            "render artifact rejects vertices missing a declared additional UV value");

    auto trailing = encoded.value();
    trailing.push_back(0U);
    require(!RenderMeshArtifact::deserialize(trailing),
            "artifact decoder rejects trailing bytes");
    auto unsupported_flags = encoded.value();
    unsupported_flags[16U] |= 0x80U;
    require(!RenderMeshArtifact::deserialize(unsupported_flags),
            "artifact decoder rejects unknown schema flags");
    auto missing_additional_uv_flag = encoded.value();
    missing_additional_uv_flag[16U] &= static_cast<std::uint8_t>(~0x20U);
    require(!RenderMeshArtifact::deserialize(missing_additional_uv_flag),
            "artifact decoder rejects additional UV metadata without its format flag");
    auto zero_additional_uv_id = encoded.value();
    std::fill(zero_additional_uv_id.begin() + 84,
        zero_additional_uv_id.begin() + 88, std::uint8_t{0U});
    require(!RenderMeshArtifact::deserialize(zero_additional_uv_id),
            "artifact decoder rejects a zero serialized additional UV identity");
    auto hostile_uv_count = encoded.value();
    std::fill(hostile_uv_count.begin() + 80,
        hostile_uv_count.begin() + 84, std::uint8_t{0xffU});
    require(!RenderMeshArtifact::deserialize(hostile_uv_count),
            "artifact decoder rejects an over-bound UV stream count before allocation");
    auto hostile_total_uv_count = encoded.value();
    hostile_total_uv_count[80U] = 8U;
    hostile_total_uv_count[81U] = 0U;
    hostile_total_uv_count[82U] = 0U;
    hostile_total_uv_count[83U] = 0U;
    require(!RenderMeshArtifact::deserialize(hostile_total_uv_count),
        "artifact decoder rejects UV metadata that exceeds the total stream bound before reading IDs");
    auto hostile_counts = encoded.value();
    std::fill(hostile_counts.begin() + 68, hostile_counts.begin() + 72, std::uint8_t{0U});
    require(!RenderMeshArtifact::deserialize(hostile_counts),
            "artifact decoder rejects hostile vertex counts before allocation");
    auto zero_digest = encoded.value();
    std::fill(zero_digest.begin() + 36, zero_digest.begin() + 68, std::uint8_t{0U});
    require(!RenderMeshArtifact::deserialize(zero_digest),
            "artifact decoder rejects missing source provenance");
    auto non_finite_position = encoded.value();
    constexpr std::array<std::uint8_t, 8U> quiet_nan{
        0U, 0U, 0U, 0U, 0U, 0U, 0xf8U, 0x7fU};
    // v5 layout: 84-byte header, additional UV-set IDs, the primary and
    // secondary UV-set IDs (two u64), then 168-byte vertices that begin with
    // a u64 source vertex followed by the f64 position.
    const std::size_t first_vertex_byte = 84U +
        artifact.additional_uv_set_ids.size() * sizeof(std::uint32_t) + 2U * sizeof(std::uint64_t);
    std::copy(quiet_nan.begin(), quiet_nan.end(), non_finite_position.begin() +
        static_cast<std::ptrdiff_t>(first_vertex_byte + sizeof(std::uint64_t)));
    require(!RenderMeshArtifact::deserialize(non_finite_position),
            "artifact decoder rejects non-finite vertex data");
    auto out_of_range_index = encoded.value();
    const std::size_t first_index_byte = first_vertex_byte + artifact.vertices.size() * 168U;
    std::fill(out_of_range_index.begin() + static_cast<std::ptrdiff_t>(first_index_byte),
              out_of_range_index.begin() + static_cast<std::ptrdiff_t>(first_index_byte + 4U),
              std::uint8_t{0xffU});
    require(!RenderMeshArtifact::deserialize(out_of_range_index),
            "artifact decoder rejects out-of-range geometry indices");

    const auto no_uv = compile_render_mesh_artifact(source, render_mesh_fixture(false, false));
    require(no_uv && std::all_of(no_uv.value().vertices.begin(), no_uv.value().vertices.end(),
                [](const auto& vertex) { return !vertex.uv && !vertex.tangent; }) &&
                no_uv.value().submeshes.size() == 1U &&
                !no_uv.value().submeshes.front().material_slot,
            "omitted UV/material data remains explicitly absent, not fabricated");
    require(!pack_pbr_mesh_upload(no_uv.value()),
            "native PBR upload does not fabricate missing UV or tangent data");
    const auto untextured_constants = render::pack_material_for_gpu(
        render::StandardMaterial{});
    require(static_cast<bool>(untextured_constants),
        "fixture produces validated texture-free material constants");
    const std::array untextured_materials{untextured_constants.value()};
    const auto untextured_upload = pack_pbr_mesh_upload(
        no_uv.value(), untextured_materials);
    require(untextured_upload &&
            std::all_of(untextured_upload.value().vertices.begin(),
                untextured_upload.value().vertices.end(), [](const auto& vertex) {
                    return vertex.uv0 == std::array<float, 2U>{0.0F, 0.0F} &&
                        std::abs(core::dot(
                            core::Vec3d{vertex.normal[0U], vertex.normal[1U],
                                vertex.normal[2U]},
                            core::Vec3d{vertex.tangent[0U], vertex.tangent[1U],
                                vertex.tangent[2U]})) < 1e-5;
                }),
        "explicit texture-free upload supplies neutral UVs and a valid unused tangent frame");
    render::StandardMaterial textured_material;
    textured_material.base_color.asset = 7U;
    const auto textured_constants = render::pack_material_for_gpu(textured_material);
    require(static_cast<bool>(textured_constants),
        "fixture produces validated textured material constants");
    const std::array textured_materials{textured_constants.value()};
    require(!pack_pbr_mesh_upload(no_uv.value(), textured_materials),
        "material evidence with a texture cannot enable neutral UV/tangent fallback");

    const auto legacy_artifact = compile_render_mesh_artifact(
        source,
        mesh,
        RenderMeshCompileOptions{
            .uv_set = 7U,
            .uv1_set = std::nullopt,
            .generate_tangents = true,
            .material_slot_layer = "cartographer.material_slot",
            .vertex_color_layer = std::nullopt,
            .normal_layer = std::nullopt,
        });
    require(static_cast<bool>(legacy_artifact),
            "legacy-compatible render-mesh fixture compiles");
    auto legacy_bytes = legacy_artifact.value().serialize();
    require(static_cast<bool>(legacy_bytes), "legacy-compatible fixture serializes");
    auto compatible_v3_bytes = legacy_bytes.value();
    // v3 has neither the additional-UV count nor the v5 UV-set identities.
    require(legacy_artifact.value().additional_uv_set_ids.empty(),
            "legacy-compatible fixture has no additional UV streams");
    compatible_v3_bytes.erase(compatible_v3_bytes.begin() + 80,
        compatible_v3_bytes.begin() + 84 + 2 * static_cast<std::ptrdiff_t>(sizeof(std::uint64_t)));
    compatible_v3_bytes[12U] = 3U;
    const auto compatible_v3_decoded = RenderMeshArtifact::deserialize(
        compatible_v3_bytes);
    require(static_cast<bool>(compatible_v3_decoded),
            "v3 decoder retains artifacts predating additional UV streams");
    auto compatible_v2_bytes = compatible_v3_bytes;
    compatible_v2_bytes[12U] = 2U;
    const auto compatible_v2_decoded = RenderMeshArtifact::deserialize(compatible_v2_bytes);
    require(static_cast<bool>(compatible_v2_decoded),
            "v2 decoder retains old artifacts with source-consistent normals");
    auto compatible_v1_bytes = compatible_v3_bytes;
    compatible_v1_bytes[12U] = 1U;
    compatible_v1_bytes[13U] = 0U;
    compatible_v1_bytes[14U] = 0U;
    compatible_v1_bytes[15U] = 0U;
    const auto legacy_decoded = RenderMeshArtifact::deserialize(compatible_v1_bytes);
    require(legacy_decoded &&
                std::all_of(
                    legacy_decoded.value().vertices.begin(),
                    legacy_decoded.value().vertices.end(),
                    [](const auto& vertex) {
                        return vertex.uv.has_value() && !vertex.uv1.has_value() &&
                            !vertex.color.has_value() && vertex.tangent.has_value();
                    }),
            "V2 decoder retains bounded V1 render-mesh readability");

    auto missing_uv = options;
    missing_uv.uv_set = 99U;
    require(!compile_render_mesh_artifact(source, mesh, missing_uv),
            "missing requested UV set is rejected");
    auto missing_uv1 = options;
    missing_uv1.uv1_set = 99U;
    require(!compile_render_mesh_artifact(source, mesh, missing_uv1),
            "missing requested UV1 set is rejected");
    auto missing_additional_uv = options;
    missing_additional_uv.additional_uv_sets = {99U};
    require(!compile_render_mesh_artifact(source, mesh, missing_additional_uv),
            "missing additional UV sets are rejected");
    auto aliased_additional_uv = options;
    aliased_additional_uv.additional_uv_sets = {7U};
    require(!compile_render_mesh_artifact(source, mesh, aliased_additional_uv),
            "additional UV sets cannot alias the primary stream");
    auto duplicate_additional_uv = options;
    duplicate_additional_uv.additional_uv_sets = {9U, 9U};
    require(!compile_render_mesh_artifact(source, mesh, duplicate_additional_uv),
            "duplicate additional UV identities are rejected");
    auto over_bound_additional_uv = options;
    over_bound_additional_uv.additional_uv_sets = {10U, 11U, 12U, 13U, 14U,
        15U, 16U};
    require(!compile_render_mesh_artifact(source, mesh, over_bound_additional_uv),
            "additional UV compilation respects the total stream bound");
    auto aliased_uv1 = options;
    aliased_uv1.uv1_set = aliased_uv1.uv_set;
    require(!compile_render_mesh_artifact(source, mesh, aliased_uv1),
            "UV1 cannot silently alias the authored UV0 identity");
    auto invalid_layer = options;
    invalid_layer.material_slot_layer = "uv.render";
    require(!compile_render_mesh_artifact(source, mesh, invalid_layer),
            "wrong-domain material slot layer is rejected");
    auto invalid_color_layer = options;
    invalid_color_layer.vertex_color_layer = "cartographer.material_slot";
    require(!compile_render_mesh_artifact(source, mesh, invalid_color_layer),
            "wrong-domain vertex-color layer is rejected");
    require(!compile_render_mesh_artifact(
                source, render_mesh_fixture(false, true, true), options),
            "out-of-range authored vertex colors are rejected");
    auto tangent_without_uv = RenderMeshCompileOptions{};
    tangent_without_uv.generate_tangents = true;
    require(!compile_render_mesh_artifact(source, mesh, tangent_without_uv),
            "tangent request without UV identity is rejected");
    require(!compile_render_mesh_artifact(
                source, render_mesh_fixture(true), options),
            "degenerate authored UV triangles do not receive fabricated tangents");
    auto invalid_source = source;
    invalid_source.content_digest = {};
    require(!compile_render_mesh_artifact(invalid_source, mesh, options),
            "render artifact rejects a source without a content digest");
}

void compiled_render_mesh_publishes_through_receipt_store() {
    using namespace carto;
    using namespace production;
    const auto root = std::filesystem::temp_directory_path() /
        "cartographer-production-render-mesh-test";
    std::error_code cleanup_error;
    std::filesystem::remove_all(root, cleanup_error);
    project::ProjectDocument document;
    require(static_cast<bool>(document.validate()), "empty source document starts valid");
    journal::Journal journal(root / "authoring.journal");
    auto transaction = project::ProjectTransaction::begin(document, journal, "render-fixture");
    require(static_cast<bool>(transaction), "saved-source fixture transaction begins");
    auto mesh_asset = transaction.value().add_mesh(render_mesh_fixture());
    require(static_cast<bool>(mesh_asset), "saved-source fixture mesh enters the project");
    world::WorldModel world_model;
    require(static_cast<bool>(world_model.insert_area(world::SemanticArea{
                .id = world::AreaId{1U},
                .semantic_type = "production-surface",
                .geometry = {
                    world::AuthoringBindingKind::mesh_asset, mesh_asset.value()},
                .parent = std::nullopt,
                .tags = {"public", "renderable"},
            })),
            "saved-source fixture has provider-neutral semantic authoring");
    require(static_cast<bool>(transaction.value().set_world_model(std::move(world_model))),
            "semantic authoring joins the same project transaction as geometry");
    require(static_cast<bool>(transaction.value().commit("render_mesh.fixture")),
            "fixture source commits through the project journal");
    const auto project_path = root / "source.carto";
    require(static_cast<bool>(document.save_atomic(project_path)),
            "fixture project saves atomically before production");
    auto loaded = project::ProjectDocument::load(project_path);
    require(static_cast<bool>(loaded), "saved fixture project reopens");
    require(loaded.value().world_model().areas().size() == 1U,
            "saved production source reopens its semantic world identity");
    const std::string canonical_source = loaded.value().serialize();
    const AuthoritativeSource source{
        "project/public-fixture",
        loaded.value().revision(),
        digest(canonical_source),
    };
    const RenderMeshCompileOptions options{
        .uv_set = 7U,
        .uv1_set = 8U,
        .generate_tangents = true,
        .material_slot_layer = "cartographer.material_slot",
        .vertex_color_layer = "color.display",
        .normal_layer = std::nullopt,
    };
    const auto artifact = compile_render_mesh_artifact(
        "public-fixture", loaded.value(), mesh_asset.value(), options);
    require(static_cast<bool>(artifact), "receipt fixture compiles its source mesh");
    const auto shared_source = project_render_source("public-fixture", loaded.value());
    require(shared_source && shared_source.value().revision == source.revision &&
                shared_source.value().content_digest == source.content_digest,
            "shared project source retains exact canonical identity");
    require(!project_render_source("../private/path", loaded.value()),
            "shared project source rejects path identities");
    const auto reused = compile_render_mesh_artifact(shared_source.value(),
        loaded.value().meshes().at(mesh_asset.value()), options);
    require(reused && reused.value().serialize().value() == artifact.value().serialize().value(),
            "shared-source compilation exactly matches saved-document compilation");
    require(artifact.value().source_revision == source.revision &&
                artifact.value().source_digest == source.content_digest,
            "project overload binds canonical saved content and project revision");
    require(!compile_render_mesh_artifact("../private/path", loaded.value(), mesh_asset.value(), options),
            "saved-project production identity rejects filesystem paths");
    require(!compile_render_mesh_artifact("public-fixture", loaded.value(), 0U, options) &&
                !compile_render_mesh_artifact("public-fixture", loaded.value(), 999U, options),
            "saved-project production rejects missing mesh identities");
    const auto payload = artifact.value().serialize();
    require(static_cast<bool>(payload), "receipt fixture serializes its derived mesh");

    assets::BlobStore blobs(root / "blobs");
    ProductionArtifactStore store(blobs);
    auto receipt = admitted_receipt();
    receipt.key.source = source;
    receipt.key.algorithm = "cartographer-render-mesh-v1";
    receipt.key.settings_digest = digest("uv=7;tangents=1;material=cartographer.material_slot");
    receipt.key.representation_kind = "render-mesh/native-pbr";
    receipt.key.spatial_scope = "project/public-fixture/mesh/1";
    receipt.key.decision_context = {
        .truth_class = "derived",
        .observer_class = "public-native-consumer",
        .precision_requirement = "authoring-f64/upload-f32",
        .materialization_requirement = "resident-on-publication",
    };
    receipt.output_digest = assets::sha256(payload.value());
    receipt.output_bytes = payload.value().size();
    require(static_cast<bool>(receipt.refresh_digest()),
            "render artifact receipt binds the encoded product");
    const AdmissionPolicy policy{
        .max_measured_error = 0.05,
        .min_confidence = 0.9,
        .max_resident_bytes = 16'384U,
        .max_cook_milliseconds = std::nullopt,
        .max_cpu_milliseconds = std::nullopt,
        .max_gpu_milliseconds = std::nullopt,
        .max_disk_bytes = std::nullopt,
        .max_output_bytes = std::nullopt,
    };
    const auto policy_digest = policy.canonical_digest();
    require(static_cast<bool>(policy_digest),
            "render artifact admission policy has a canonical digest");
    ProductionDecisionReceipt decision;
    decision.basis = {
        .source = source,
        .context = receipt.key.decision_context,
        .policy_identity = "public-render-threshold-v1",
        .admission_policy_digest = policy_digest.value(),
        .hardware_profile = receipt.key.platform_profile,
        .candidate_limit = 1U,
    };
    decision.status = ReceiptStatus::admitted;
    decision.selected_index = 0U;
    decision.candidates.push_back({
        .artifact = receipt,
        .disposition = CandidateDisposition::selected,
        .cost_evidence = {
            .cook = TimingEvidenceSource::host_clock,
            .cpu = TimingEvidenceSource::host_clock,
            .gpu = TimingEvidenceSource::none,
        },
        .reason_code = {},
    });
    require(static_cast<bool>(decision.refresh_digest()) &&
                static_cast<bool>(validate_decision_publication(
                    decision, source, policy)),
            "saved source reaches publication through an exact decision receipt");
    const auto serialized_decision = serialize_production_decision(decision);
    require(static_cast<bool>(serialized_decision) &&
                static_cast<bool>(deserialize_production_decision(
                    serialized_decision.value())),
            "saved-source production decision survives deterministic replay");
    require(static_cast<bool>(store.publish(receipt, payload.value(), source, policy)),
            "admitted render artifact publishes through content-addressed storage");
    const auto restored = store.read(receipt.key, source, policy);
    require(static_cast<bool>(restored), "current source reopens its admitted render artifact");
    const auto decoded = RenderMeshArtifact::deserialize(restored.value());
    require(decoded && decoded.value().source_digest == source.content_digest,
            "receipt-backed bytes reopen as the same source-bound render product");

    auto edited_mesh = loaded.value().meshes().at(mesh_asset.value());
    require(static_cast<bool>(edited_mesh.set_vertex_position(
                geometry::VertexId{1U}, {0.25, 0.0, 0.0})),
            "source edit changes authoritative mesh geometry");
    auto edit_transaction = project::ProjectTransaction::begin(
        loaded.value(), journal, "render-fixture-edit");
    require(static_cast<bool>(edit_transaction), "source-edit transaction begins");
    require(static_cast<bool>(edit_transaction.value().replace_mesh(
                mesh_asset.value(), std::move(edited_mesh))),
            "source edit stages through the project transaction boundary");
    require(static_cast<bool>(edit_transaction.value().commit("render_mesh.source_edit")),
            "source edit commits through the journal");
    require(static_cast<bool>(loaded.value().save_atomic(project_path)),
            "edited source saves atomically");
    const std::string edited_source_text = loaded.value().serialize();
    const AuthoritativeSource edited_source{
        "project/public-fixture",
        loaded.value().revision(),
        digest(edited_source_text),
    };
    const auto edited_artifact = compile_render_mesh_artifact(
        "public-fixture", loaded.value(), mesh_asset.value(), options);
    require(edited_artifact && edited_artifact.value().source_digest != source.content_digest,
            "real project edit changes the render artifact source identity");
    const auto stale_read = store.read(receipt.key, edited_source, policy);
    require(!stale_read && stale_read.error().code == core::ErrorCode::stale_data,
            "saved source edit invalidates the previously published render artifact");
    const auto stale_decision = validate_decision_publication(
        decision, edited_source, policy);
    require(!stale_decision &&
                stale_decision.error().code == core::ErrorCode::stale_data,
            "saved source edit invalidates the prior production decision");
    std::filesystem::remove_all(root, cleanup_error);
}

} // namespace

int main() {
    valid_receipt_round_trips_through_admission();
    stale_source_and_budget_fail_closed();
    cost_budgets_fail_closed_and_allow_exact_limits();
    failed_receipts_cannot_publish_output();
    ledger_never_falls_back_to_stale_evidence();
    ledger_round_trips_and_rejects_malformed_input();
    cloth_simulation_receipt_round_trips();
    legacy_v1_ledger_remains_readable_and_upgrades();
    cook_graph_is_deterministic_and_minimally_invalidating();
    cook_graph_inspection_classifies_inputs_and_explains_invalidation();
    representation_and_spatial_scope_are_cook_identity();
    spatial_cook_invalidation_is_sparse_and_fail_closed();
    artifact_store_binds_bytes_to_admitted_receipts();
    mirrored_uv_tangent_domains_preserve_corner_fidelity();
    pbr_float32_projection_preserves_triangle_and_uv_orientation();
    render_mesh_artifact_is_deterministic_and_fail_closed();
    compiled_render_mesh_publishes_through_receipt_store();
    std::cout << "production closure tests passed\n";
}
