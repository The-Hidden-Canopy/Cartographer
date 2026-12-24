#include <carto/application/application.hpp>
#include <carto/character/anatomy.hpp>

#include <iomanip>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace carto::application {
namespace {

std::string plan_title(character::BodyPlan plan) {
    switch (plan) {
    case character::BodyPlan::biped_human: return "Human";
    case character::BodyPlan::quadruped: return "Quadruped";
    case character::BodyPlan::avian: return "Bird";
    case character::BodyPlan::serpentine: return "Serpent";
    case character::BodyPlan::piscine: return "Fish";
    }
    return "Body";
}

} // namespace

core::Result<DispatchReceipt> ApplicationSession::create_body_skeleton(const CreateBodySkeletonAction& action) {
    if (project_generation_ != action.expected_project_generation ||
        document_.revision() != action.expected_project_revision)
        return failure({core::ErrorCode::stale_data, "body creation snapshot is stale"});
    if (!action.placement.finite())
        return failure({core::ErrorCode::invalid_argument, "body placement must be finite"});
    const auto& anatomy = character::anatomy_template(action.plan);
    auto generated = character::generate_body_rig(anatomy, action.proportions);
    if (!generated) return failure(generated.error().with_context("body skeleton"));
    const auto& rig = generated.value();

    auto candidate = document_;
    const std::string prefix = "body." + std::string(character::body_plan_name(action.plan)) + ".";
    std::uint64_t index = 1U;
    while (candidate.kinematic_graphs().contains(prefix + std::to_string(index))) ++index;
    const std::string identity = prefix + std::to_string(index);
    const std::string title = plan_title(action.plan);

    // One scene object per joint, parent first (generated ids are issued in
    // emission order, so every parent precedes its children).
    std::map<kinematic::JointId, scene::ObjectId> objects;
    AffectedSet affected;
    for (const auto& [joint, node] : rig.graph.nodes()) {
        const auto role = character::anatomy_role_of(node);
        const std::string name = node.parent ? std::string(role.value_or("joint"))
                                             : title + " body " + std::to_string(index);
        auto allocated = candidate.create_object(name, core::Transform::identity());
        if (!allocated) return failure(allocated.error().with_context("body joint allocation"));
        if (auto removed = candidate.remove_object(allocated.value()); !removed)
            return failure(removed.error().with_context("body joint allocation"));
        scene::SceneObject object;
        object.id = allocated.value();
        object.name = name;
        object.local_transform = node.parent ? node.rest : action.placement;
        if (node.parent) object.parent = objects.at(*node.parent);
        if (auto inserted = candidate.insert_object(std::move(object)); !inserted)
            return failure(inserted.error().with_context("body joint staging"));
        objects.emplace(joint, allocated.value());
        affected.objects.push_back(allocated.value());
    }

    // The kinematic graph shares the scene's identities, so joint and object
    // correspondence needs no mapping table.
    kinematic::KinematicGraph graph;
    for (auto [joint, node] : rig.graph.nodes()) {
        node.id = kinematic::JointId{objects.at(joint).value};
        if (node.parent) node.parent = kinematic::JointId{objects.at(*node.parent).value};
        if (auto inserted = graph.insert_node(std::move(node)); !inserted)
            return failure(inserted.error().with_context("body kinematic graph"));
    }
    auto digest = graph.canonical_digest();
    if (!digest) return failure(digest.error().with_context("body kinematic graph"));
    if (auto staged = candidate.set_kinematic_graph(identity, core::Revision{}, graph.serialize(), digest.value());
        !staged)
        return failure(staged.error().with_context("body kinematic graph staging"));
    if (auto valid = candidate.validate(); !valid) return failure(valid.error().with_context("body staging"));

    std::ostringstream label_text;
    label_text << "New " << title << " Body " << index << " (" << rig.receipt.joint_count << " joints, "
               << std::setprecision(3) << rig.receipt.size_m << " m)";
    const std::string label = label_text.str();
    editor::ProjectCommandAdmission admission;
    return execute_command(
        std::make_unique<editor::ReplaceProjectDocumentCommand>(admission, document_, std::move(candidate), label),
        label, std::move(affected));
}

} // namespace carto::application
