#include "application_access.hpp"
#include "gltf_test_payload.hpp"

#include <carto/application/application.hpp>
#include <carto/character/anatomy.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <filesystem>
#include <iostream>

namespace {

project::ProjectDocument source(application::ApplicationSession& s) {
    return take(s.authoring_viewport_source(s.snapshot().project_revision));
}

core::Result<application::DispatchReceipt> create(application::ApplicationSession& s, character::BodyPlan plan,
                                                 character::BodyProportions proportions = {},
                                                 core::Transform placement = core::Transform::identity()) {
    const auto snap = s.snapshot();
    return application::testing::dispatch(
        s, application::CreateBodySkeletonAction{snap.project_generation, snap.project_revision, plan,
                                                 proportions, placement});
}

const scene::SceneObject* named(const project::ProjectDocument& d, const std::string& name) {
    for (const auto& object : d.scene().objects_sorted())
        if (object.name == name) return d.scene().find(object.id);
    return nullptr;
}

} // namespace

int main() {
    try {
        const auto root = std::filesystem::temp_directory_path() /
            ("body-skeleton-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root);
        const auto path = root / "bodies.carto";
        take(take(project::ProjectDocument::create("Bodies")).save_atomic(path));
        application::ApplicationSession s;
        take(application::testing::dispatch(s, application::OpenProjectAction{path}));
        const auto empty = source(s).scene().objects_sorted().size();

        // A person: every role becomes a named scene joint, parented by the plan.
        core::Transform placement;
        placement.translation = {4.0, 0.0, -2.0};
        const auto receipt = take(create(s, character::BodyPlan::biped_human, {}, placement));
        check(receipt.document_changed && receipt.action.find("Human Body 1") != std::string::npos,
              "creating a person is one named operation");
        const auto person = source(s);
        check(person.kinematic_graphs().contains("body.biped_human.1"), "the skeleton is stored under its plan name");
        const auto graph = take(kinematic::KinematicGraph::deserialize(
            person.kinematic_graphs().at("body.biped_human.1").bytes));
        check(person.scene().objects_sorted().size() == empty + graph.nodes().size(),
              "every joint has exactly one scene object");
        check(receipt.affected.objects.size() == graph.nodes().size(), "the receipt names every joint object");
        for (const auto& [joint, node] : graph.nodes()) {
            const auto* object = person.scene().find(scene::ObjectId{joint.value});
            check(object != nullptr, "joint ids are the joint objects' ids");
            if (!object) continue;
            if (node.parent) {
                check(object->parent == scene::ObjectId{node.parent->value}, "scene parents follow the skeleton");
                check(object->name == std::string(character::anatomy_role_of(node).value()),
                      "joint objects are named by role");
            }
        }
        check(take(character::check_body_conformance(graph, character::anatomy_template(character::BodyPlan::biped_human)))
                  .conforms(),
              "the stored skeleton conforms to the human plan");
        const auto* toe = named(person, "toe.left");
        const auto* head = named(person, "head");
        check(toe && head, "toes and head exist");
        const auto toe_world = take(person.scene().world_transform(toe->id));
        const auto head_world = take(person.scene().world_transform(head->id));
        check(std::abs(toe_world.translation.y) < 1e-9 && std::abs(toe_world.translation.x - 4.0 - 0.09 * 1.75) < 0.05,
              "the person stands on the ground at the chosen spot");
        check(head_world.translation.y > 1.3 && head_world.translation.z < -1.9, "the head is at adult height");

        // A second person gets the next name; animals have their own plans.
        take(create(s, character::BodyPlan::biped_human));
        character::BodyProportions manx;
        manx.tail_segments = 0U;
        manx.size_m = 0.3;
        take(create(s, character::BodyPlan::quadruped, manx));
        take(create(s, character::BodyPlan::avian));
        take(create(s, character::BodyPlan::piscine));
        const auto zoo = source(s);
        check(zoo.kinematic_graphs().contains("body.biped_human.2") && zoo.kinematic_graphs().contains("body.quadruped.1") &&
                  zoo.kinematic_graphs().contains("body.avian.1") && zoo.kinematic_graphs().contains("body.piscine.1"),
              "people and animals are created side by side");
        const auto cat = take(kinematic::KinematicGraph::deserialize(zoo.kinematic_graphs().at("body.quadruped.1").bytes));
        const bool tailless = std::none_of(cat.nodes().begin(), cat.nodes().end(), [](const auto& entry) {
            return character::anatomy_role_of(entry.second) == std::optional<std::string_view>{"tail.1"};
        });
        check(named(zoo, "Quadruped body 1") && tailless && named(zoo, "wing.tip.left") && named(zoo, "fin.caudal"),
              "animal bodies follow their plan and proportions");

        // Refusals leave the project untouched.
        const auto before = source(s).serialize();
        character::BodyProportions broken;
        broken.hindlimb = 0.0;
        check(!create(s, character::BodyPlan::biped_human, broken), "invalid proportions are refused");
        auto snap = s.snapshot();
        check(!application::testing::dispatch(
                  s, application::CreateBodySkeletonAction{snap.project_generation, snap.project_revision.next(),
                                                           character::BodyPlan::avian, {}, {}}),
              "a stale snapshot is refused");
        core::Transform bad;
        bad.translation.x = std::nan("");
        check(!create(s, character::BodyPlan::avian, {}, bad), "a non-finite placement is refused");
        check(source(s).serialize() == before, "refused creations change nothing");

        // Undo removes a whole body; redo and reopen bring it back.
        take(application::testing::dispatch(s, application::UndoAction{}));
        check(!source(s).kinematic_graphs().contains("body.piscine.1") && !named(source(s), "fin.caudal"),
              "undo removes the skeleton and its joints together");
        take(application::testing::dispatch(s, application::RedoAction{}));
        take(application::testing::dispatch(s, application::SaveProjectAction{std::nullopt}));
        const auto reopened = take(project::ProjectDocument::load(path));
        check(reopened.kinematic_graphs().size() == 5U && named(reopened, "fin.caudal"),
              "bodies survive save and reopen");

        std::filesystem::remove_all(root);
        std::cout << "PASS human and animal bodies: plan skeletons as scene joints, naming, refusals, undo and reopen\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
