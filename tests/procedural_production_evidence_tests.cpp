#include <carto/procedural/certificate.hpp>
#include <carto/procedural/journal.hpp>

#include <carto/core/diagnostic.hpp>

#include <array>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace carto;
using namespace carto::procedural;
using core::ErrorCode;
using core::Vec3d;

template <typename Condition>
void require(const Condition& condition, const char* message) {
    if (!static_cast<bool>(condition)) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

template <typename Result>
void require_code(const Result& result, ErrorCode code, const char* message) {
    if (result) {
        std::cerr << "FAIL (unexpected success): " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
    if (result.error().code != code) {
        std::cerr << "FAIL (" << core::error_code_name(result.error().code) << ": "
                  << result.error().message << "): " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

ParameterDeclaration real(std::string name, double minimum, double maximum, double fallback) {
    ParameterDeclaration declaration;
    declaration.name = std::move(name);
    declaration.minimum = minimum;
    declaration.maximum = maximum;
    declaration.default_number = fallback;
    return declaration;
}

ParameterDeclaration choice(std::string name, std::vector<std::string> choices, std::string fallback) {
    ParameterDeclaration declaration;
    declaration.name = std::move(name);
    declaration.kind = ParameterKind::choice;
    declaration.choices = std::move(choices);
    declaration.default_choice = std::move(fallback);
    return declaration;
}

GeneratedMesh box(double w, double h, double d, bool open) {
    GeneratedMesh mesh;
    for (int index = 0; index < 8; ++index) {
        mesh.positions.push_back(Vec3d{(index & 1) ? w : 0.0, (index & 2) ? h : 0.0,
                                       (index & 4) ? d : 0.0});
    }
    const std::array<std::array<std::uint32_t, 4>, 6> quads{{
        {0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}}};
    for (const auto& q : quads) {
        mesh.triangles.push_back({q[0], q[1], q[2]});
        mesh.triangles.push_back({q[0], q[2], q[3]});
    }
    if (open) mesh.triangles.pop_back();
    return mesh;
}

class CrateProvider final : public ProceduralGeneratorProvider {
public:
    double drift = 0.0;  // simulates a provider whose output changed
    std::string id = "test.evidence";

    std::string_view provider_id() const noexcept override { return id; }

    std::vector<GeneratorDescriptor> descriptors() const override {
        GeneratorDescriptor descriptor;
        descriptor.id = "test.crate";
        descriptor.family = "architecture";
        descriptor.parameters = {real("width", 0.1, 5.0, 2.0), real("height", 0.1, 5.0, 1.0),
                                 real("depth", 0.1, 5.0, 0.5),
                                 choice("fault", {"none", "open"}, "none")};
        return {descriptor};
    }

    core::Result<GeneratedMesh> generate(
        const GeneratorDescriptor&, const ResolvedParameters& parameters) override {
        return core::Result<GeneratedMesh>::success(
            box(parameters.number("width") + drift, parameters.number("height"),
                parameters.number("depth"), parameters.choice("fault") == "open"));
    }
};

InspectionRequirements crate_drawing() {
    InspectionRequirements requirements;
    requirements.document_id = "test.crate-drawing";
    requirements.revision = 2U;
    DimensionalCharacteristic width;
    width.id = "width";
    width.measure = InspectionMeasure::extent_x;
    width.lower = 1.5;
    width.upper = 2.5;
    DimensionalCharacteristic volume;
    volume.id = "volume";
    volume.measure = InspectionMeasure::enclosed_volume;
    volume.lower = 0.1;
    requirements.characteristics = {width, volume};
    return requirements;
}

AssetRecipe crate() {
    AssetRecipe recipe;
    recipe.generator = "test.crate";
    return recipe;
}

void test_certificate_verdicts() {
    CrateProvider provider;
    auto certified = certify_generated_asset(provider, crate(), crate_drawing());
    require(certified, "default crate is certified");
    const auto& certificate = certified.value().certificate;
    require(certificate.verdict == ProductionVerdict::pass, "conforming crate passes");
    require(certificate.output_digest == certified.value().asset.receipt.output_digest,
            "certificate names the output digest");
    require(certificate.report_digest == certified.value().report.digest(),
            "certificate names the report digest");
    const auto text = certificate.serialize();
    require(text.rfind("carto.production-certificate.v1\nprovider test.evidence\n"
                       "generator test.crate\nversion 1\n", 0) == 0U,
            "certificate text starts with its identity");
    require(text.find("\nrequirements test.crate-drawing 2 ") != std::string::npos,
            "certificate names the requirements document and revision");
    require(text.find("\nsummary conforming\nverdict pass\ndisposition pending_review\nend\n") !=
                std::string::npos,
            "certificate ends with summary, verdict and pending review");

    auto wide = crate();
    wide.numbers["width"] = 3.0;
    require(certify_generated_asset(provider, wide, crate_drawing()).value().certificate.verdict ==
                ProductionVerdict::fail,
            "out of tolerance fails");

    auto open = crate();
    open.choices["fault"] = "open";
    require(certify_generated_asset(provider, open, crate_drawing()).value().certificate.verdict ==
                ProductionVerdict::hold,
            "an unmeasurable volume holds for a person");

    auto edge = crate_drawing();
    edge.characteristics[0].upper = 2.0;
    require(certify_generated_asset(provider, crate(), edge).value().certificate.verdict ==
                ProductionVerdict::hold,
            "a value on a band edge holds");

    require(verdict_for(InspectionSummary::incomplete) == ProductionVerdict::hold, "incomplete holds");
}

void test_certificate_verification() {
    CrateProvider provider;
    const auto text = certify_generated_asset(provider, crate(), crate_drawing())
                          .value().certificate.serialize();
    require(verify_production_certificate(text, provider, crate(), crate_drawing()),
            "fresh certificate verifies");

    auto forged = text;
    forged.replace(forged.find("verdict pass"), 12U, "verdict hold");
    require_code(verify_production_certificate(forged, provider, crate(), crate_drawing()),
                 ErrorCode::validation_failed, "edited verdict is refused");

    auto revised = crate_drawing();
    revised.revision = 3U;
    require_code(verify_production_certificate(text, provider, crate(), revised),
                 ErrorCode::validation_failed, "another requirements revision is refused");

    provider.drift = 0.001;
    require_code(verify_production_certificate(text, provider, crate(), crate_drawing()),
                 ErrorCode::validation_failed, "a provider whose output changed is refused");
    provider.drift = 0.0;

    auto other = crate();
    other.numbers["depth"] = 0.6;
    require_code(verify_production_certificate(text, provider, other, crate_drawing()),
                 ErrorCode::validation_failed, "another recipe is refused");

    provider.id = "Not A Token";
    require_code(certify_generated_asset(provider, crate(), crate_drawing()),
                 ErrorCode::invalid_argument, "a provider id that is not a token is refused");
    provider.id = "test.evidence";

    auto unknown = crate();
    unknown.numbers["colour"] = 1.0;
    require(!certify_generated_asset(provider, unknown, crate_drawing()),
            "a recipe that does not generate is an error, not a certificate");
}

std::vector<RecipeEdit> agent_edits() {
    return {RecipeEdit::set_number("width", 2.4), RecipeEdit::set_choice("fault", "open"),
            RecipeEdit::reset("fault"), RecipeEdit::set_seed(11U),
            RecipeEdit::set_number("width", 3.0)};
}

void test_journal_record_and_replay() {
    CrateProvider provider;
    const auto drawing = crate_drawing();
    auto journal = record_recipe_journal(provider, "agent.planner", crate(), agent_edits(), &drawing);
    require(journal, "journal records");
    require(journal.value().steps.size() == 5U, "one step per edit");
    require(journal.value().steps[0].summary == InspectionSummary::conforming, "first edit conforms");
    require(journal.value().steps[1].summary == InspectionSummary::incomplete, "open crate is incomplete");
    require(journal.value().steps[4].summary == InspectionSummary::out_of_tolerance,
            "last edit breaks the drawing");
    require(journal.value().steps[0].recipe_digest != journal.value().steps[3].recipe_digest,
            "each step's recipe digest follows its edits");

    const auto text = journal.value().serialize();
    require(text, "journal serializes");
    require(text.value().find("\nstep set_number width 2.4 recipe ") != std::string::npos,
            "number edit line");
    require(text.value().find("\nstep reset fault - recipe ") != std::string::npos, "reset edit line");
    require(text.value().find("\nstep set_seed - 11 recipe ") != std::string::npos, "seed edit line");
    const auto back = RecipeJournal::deserialize(text.value());
    require(back, "journal text reads back");
    require(back.value().serialize().value() == text.value(), "journal text round-trips");

    const auto replay = replay_recipe_journal(provider, back.value(), &drawing);
    require(replay, "journal replays");
    require(replay.value().reproduced(), "the provider reproduces every step");
    require(replay.value().matched_steps == 5U, "all steps match");
    require(replay.value().final_recipe.seed == 11U &&
                replay.value().final_recipe.numbers.at("width") == 3.0,
            "replay ends at the agent's last recipe");

    auto tampered = text.value();
    const auto fourth = tampered.find("\nstep set_seed");
    const auto output = tampered.find(" output ", fourth) + 8U;
    tampered[output] = tampered[output] == '0' ? '1' : '0';
    const auto altered = RecipeJournal::deserialize(tampered);
    require(altered, "altered journal still parses");
    const auto caught = replay_recipe_journal(provider, altered.value(), &drawing);
    require(caught.value().divergence == std::size_t{3U}, "altered output digest is found at its step");
    require(caught.value().matched_steps == 3U, "steps before it still match");
    require(caught.value().divergence_reason == "output differs from the record", "reason is given");

    provider.drift = 0.5;
    const auto drifted = replay_recipe_journal(provider, back.value(), &drawing);
    require(drifted.value().divergence == std::size_t{0U}, "a changed provider diverges at once");

    provider.drift = 0.0;
    auto stricter = drawing;
    stricter.characteristics[0].upper = 2.3;
    const auto rejudged = replay_recipe_journal(provider, back.value(), &stricter);
    require(rejudged.value().divergence == std::size_t{0U} &&
                rejudged.value().divergence_reason == "inspection summary differs from the record",
            "changed requirements show up as a summary divergence");

    require_code(replay_recipe_journal(provider, back.value()), ErrorCode::invalid_argument,
                 "an inspected journal needs requirements to replay");
}

void test_journal_refusals() {
    CrateProvider provider;
    auto bad = agent_edits();
    bad.push_back(RecipeEdit::set_number("width", 9.0));
    require_code(record_recipe_journal(provider, "agent.planner", crate(), bad),
                 ErrorCode::validation_failed, "an edit outside the declared range stops recording");
    require_code(record_recipe_journal(provider, "Agent Planner", crate(), agent_edits()),
                 ErrorCode::invalid_argument, "an actor that is not a token is refused");

    const auto plain = record_recipe_journal(provider, "agent.planner", crate(), agent_edits());
    require(plain, "uninspected journal records");
    require(!plain.value().steps[0].summary, "uninspected steps have no summary");
    require(replay_recipe_journal(provider, plain.value()).value().reproduced(),
            "uninspected journal replays");

    const auto text = plain.value().serialize().value();
    require_code(RecipeJournal::deserialize(text.substr(0U, text.size() - 4U)),
                 ErrorCode::invalid_argument, "truncated journal is refused");
    auto miscount = text;
    miscount.replace(miscount.find("steps 5"), 7U, "steps 4");
    require_code(RecipeJournal::deserialize(miscount), ErrorCode::invalid_argument,
                 "wrong step count is refused");
    auto kind = text;
    kind.replace(kind.find("step reset"), 10U, "step erase");
    require_code(RecipeJournal::deserialize(kind), ErrorCode::invalid_argument,
                 "unknown edit kind is refused");

    const auto empty = record_recipe_journal(provider, "agent.planner", crate(), {});
    require(empty && empty.value().steps.empty(), "an empty journal records");
    const auto empty_back = RecipeJournal::deserialize(empty.value().serialize().value());
    require(empty_back && replay_recipe_journal(provider, empty_back.value()).value().reproduced(),
            "an empty journal round-trips and replays");
}

} // namespace

int main() {
    test_certificate_verdicts();
    test_certificate_verification();
    test_journal_record_and_replay();
    test_journal_refusals();
    std::cout << "procedural production evidence tests passed\n";
    return EXIT_SUCCESS;
}
