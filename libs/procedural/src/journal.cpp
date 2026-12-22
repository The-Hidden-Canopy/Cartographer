#include <carto/procedural/journal.hpp>

#include <charconv>
#include <cmath>
#include <span>
#include <system_error>
#include <utility>

namespace carto::procedural {
namespace {

constexpr std::string_view kHeader = "carto.recipe-journal.v1";

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

std::string format_number(double value) {
    char buffer[64];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (error != std::errc{}) return {};
    std::string text(buffer, end);
    return text == "-0" ? std::string("0") : text;
}

template <typename Unsigned>
bool parse_unsigned(std::string_view text, Unsigned& value) {
    if (text.empty() || (text.size() > 1U && text.front() == '0')) return false;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}

bool parse_number(std::string_view text, double& value) {
    if (text.empty()) return false;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size() && std::isfinite(value);
}

std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> parts;
    std::size_t start = 0U;
    while (start <= text.size()) {
        const auto found = text.find(separator, start);
        const auto end = found == std::string_view::npos ? text.size() : found;
        parts.push_back(text.substr(start, end - start));
        if (found == std::string_view::npos) break;
        start = found + 1U;
    }
    return parts;
}

std::optional<RecipeEditKind> parse_kind(std::string_view name) {
    for (const auto kind : {RecipeEditKind::set_number, RecipeEditKind::set_choice,
                            RecipeEditKind::reset, RecipeEditKind::set_seed}) {
        if (recipe_edit_kind_name(kind) == name) return kind;
    }
    return std::nullopt;
}

std::optional<InspectionSummary> parse_summary(std::string_view name) {
    for (const auto summary : {InspectionSummary::conforming, InspectionSummary::indeterminate,
                               InspectionSummary::incomplete, InspectionSummary::out_of_tolerance}) {
        if (inspection_summary_name(summary) == name) return summary;
    }
    return std::nullopt;
}

core::Result<void> validate_edit(const RecipeEdit& edit) {
    using R = core::Result<void>;
    if (edit.kind != RecipeEditKind::set_seed && !is_recipe_token(edit.parameter)) {
        return R::failure(invalid("recipe edit must name a parameter token"));
    }
    if (edit.kind == RecipeEditKind::set_number && !std::isfinite(edit.number)) {
        return R::failure(invalid("recipe edit number must be finite").with_context(edit.parameter));
    }
    if (edit.kind == RecipeEditKind::set_choice && !is_recipe_token(edit.choice)) {
        return R::failure(invalid("recipe edit choice must be a token").with_context(edit.parameter));
    }
    if (recipe_edit_kind_name(edit.kind).empty()) return R::failure(invalid("recipe edit kind is unknown"));
    return R::success();
}

struct StepOutcome {
    assets::Sha256Digest recipe_digest;
    assets::Sha256Digest output_digest;
    std::optional<InspectionSummary> summary;
};

core::Result<StepOutcome> run_step(
    ProceduralGeneratorProvider& provider,
    const AssetRecipe& recipe,
    const InspectionRequirements* requirements,
    const GenerationLimits& limits) {
    using R = core::Result<StepOutcome>;
    auto asset = generate_asset(provider, recipe, limits);
    if (!asset) return R::failure(asset.error());
    StepOutcome outcome{asset.value().receipt.recipe_digest, asset.value().receipt.output_digest, {}};
    if (requirements != nullptr) {
        auto report = inspect_generated_asset(*requirements, asset.value(), limits);
        if (!report) return R::failure(report.error());
        outcome.summary = report.value().summary;
    }
    return R::success(std::move(outcome));
}

} // namespace

std::string_view recipe_edit_kind_name(RecipeEditKind kind) noexcept {
    switch (kind) {
    case RecipeEditKind::set_number: return "set_number";
    case RecipeEditKind::set_choice: return "set_choice";
    case RecipeEditKind::reset: return "reset";
    case RecipeEditKind::set_seed: return "set_seed";
    }
    return {};
}

RecipeEdit RecipeEdit::set_number(std::string parameter, double value) {
    RecipeEdit edit;
    edit.kind = RecipeEditKind::set_number;
    edit.parameter = std::move(parameter);
    edit.number = value;
    return edit;
}

RecipeEdit RecipeEdit::set_choice(std::string parameter, std::string value) {
    RecipeEdit edit;
    edit.kind = RecipeEditKind::set_choice;
    edit.parameter = std::move(parameter);
    edit.choice = std::move(value);
    return edit;
}

RecipeEdit RecipeEdit::reset(std::string parameter) {
    RecipeEdit edit;
    edit.kind = RecipeEditKind::reset;
    edit.parameter = std::move(parameter);
    return edit;
}

RecipeEdit RecipeEdit::set_seed(std::uint64_t value) {
    RecipeEdit edit;
    edit.kind = RecipeEditKind::set_seed;
    edit.seed = value;
    return edit;
}

core::Result<void> RecipeEdit::apply(AssetRecipe& recipe) const {
    if (auto result = validate_edit(*this); !result) return result;
    switch (kind) {
    case RecipeEditKind::set_number:
        recipe.choices.erase(parameter);
        recipe.numbers[parameter] = number;
        break;
    case RecipeEditKind::set_choice:
        recipe.numbers.erase(parameter);
        recipe.choices[parameter] = choice;
        break;
    case RecipeEditKind::reset:
        recipe.numbers.erase(parameter);
        recipe.choices.erase(parameter);
        break;
    case RecipeEditKind::set_seed: recipe.seed = seed; break;
    }
    return recipe.validate();
}

core::Result<void> RecipeJournal::validate() const {
    using R = core::Result<void>;
    if (!is_recipe_token(actor)) return R::failure(invalid("journal actor must be a recipe token"));
    if (auto result = start.validate(); !result) return result;
    if (steps.size() > kMaxSteps) return R::failure(invalid("journal has too many steps"));
    for (std::size_t index = 0U; index < steps.size(); ++index) {
        if (auto result = validate_edit(steps[index].edit); !result) {
            return R::failure(result.error().with_context("step " + std::to_string(index + 1U)));
        }
        if (steps[index].summary.has_value() != steps.front().summary.has_value()) {
            return R::failure(invalid("journal steps must all be inspected or none"));
        }
    }
    return R::success();
}

core::Result<std::string> RecipeJournal::serialize() const {
    using R = core::Result<std::string>;
    if (auto result = validate(); !result) return R::failure(result.error());
    auto recipe_text = start.serialize();
    if (!recipe_text) return R::failure(recipe_text.error());
    std::string text(kHeader);
    text += "\nactor " + actor;
    text += "\nstart\n" + recipe_text.value();
    text += "steps " + std::to_string(steps.size());
    for (const auto& step : steps) {
        const auto& edit = step.edit;
        text += "\nstep ";
        text += recipe_edit_kind_name(edit.kind);
        switch (edit.kind) {
        case RecipeEditKind::set_number: text += ' ' + edit.parameter + ' ' + format_number(edit.number); break;
        case RecipeEditKind::set_choice: text += ' ' + edit.parameter + ' ' + edit.choice; break;
        case RecipeEditKind::reset: text += ' ' + edit.parameter + " -"; break;
        case RecipeEditKind::set_seed: text += " - " + std::to_string(edit.seed); break;
        }
        text += " recipe " + step.recipe_digest.hex();
        text += " output " + step.output_digest.hex();
        text += " summary ";
        text += step.summary ? inspection_summary_name(*step.summary) : std::string_view("-");
    }
    text += "\nend\n";
    return R::success(std::move(text));
}

core::Result<RecipeJournal> RecipeJournal::deserialize(std::string_view text) {
    using R = core::Result<RecipeJournal>;
    if (text.size() > kMaxSerializedBytes) return R::failure(invalid("journal text is too long"));
    if (text.empty() || text.back() != '\n') return R::failure(invalid("journal text must end with a newline"));
    const auto lines = split(text.substr(0U, text.size() - 1U), '\n');
    const auto malformed = [](std::size_t line) {
        return R::failure(invalid("journal text is malformed").with_context("line " + std::to_string(line + 1U)));
    };
    if (lines.size() < 6U || lines[0] != kHeader || lines[2] != "start") return malformed(0U);
    RecipeJournal journal;
    const auto actor = split(lines[1], ' ');
    if (actor.size() != 2U || actor[0] != "actor") return malformed(1U);
    journal.actor = std::string(actor[1]);

    std::size_t recipe_end = 3U;
    while (recipe_end < lines.size() && lines[recipe_end] != "end") ++recipe_end;
    if (recipe_end + 2U >= lines.size()) return malformed(recipe_end);
    std::string recipe_text;
    for (std::size_t index = 3U; index <= recipe_end; ++index) {
        recipe_text += std::string(lines[index]) + '\n';
    }
    auto start = AssetRecipe::deserialize(recipe_text);
    if (!start) return R::failure(start.error());
    journal.start = std::move(start.value());

    const auto count_line = split(lines[recipe_end + 1U], ' ');
    std::size_t count = 0U;
    if (count_line.size() != 2U || count_line[0] != "steps" ||
        !(count_line[1] == "0" || parse_unsigned(count_line[1], count)) || count > kMaxSteps ||
        lines.size() != recipe_end + 3U + count || lines.back() != "end") {
        return malformed(recipe_end + 1U);
    }
    for (std::size_t index = 0U; index < count; ++index) {
        const auto line = recipe_end + 2U + index;
        const auto words = split(lines[line], ' ');
        if (words.size() != 10U || words[0] != "step" || words[4] != "recipe" ||
            words[6] != "output" || words[8] != "summary") {
            return malformed(line);
        }
        const auto kind = parse_kind(words[1]);
        if (!kind) return malformed(line);
        RecipeJournalStep step;
        step.edit.kind = *kind;
        bool ok = true;
        switch (*kind) {
        case RecipeEditKind::set_number:
            step.edit.parameter = std::string(words[2]);
            ok = parse_number(words[3], step.edit.number);
            break;
        case RecipeEditKind::set_choice:
            step.edit.parameter = std::string(words[2]);
            step.edit.choice = std::string(words[3]);
            break;
        case RecipeEditKind::reset:
            step.edit.parameter = std::string(words[2]);
            ok = words[3] == "-";
            break;
        case RecipeEditKind::set_seed:
            ok = words[2] == "-" && (words[3] == "0" || parse_unsigned(words[3], step.edit.seed));
            break;
        }
        auto recipe_digest = assets::Sha256Digest::from_hex(words[5]);
        auto output_digest = assets::Sha256Digest::from_hex(words[7]);
        if (!ok || !recipe_digest || !output_digest) return malformed(line);
        step.recipe_digest = recipe_digest.value();
        step.output_digest = output_digest.value();
        if (words[9] != "-") {
            step.summary = parse_summary(words[9]);
            if (!step.summary) return malformed(line);
        }
        journal.steps.push_back(std::move(step));
    }
    if (auto result = journal.validate(); !result) return R::failure(result.error());
    return R::success(std::move(journal));
}

core::Result<assets::Sha256Digest> RecipeJournal::digest() const {
    auto text = serialize();
    if (!text) return core::Result<assets::Sha256Digest>::failure(text.error());
    const auto& bytes = text.value();
    return core::Result<assets::Sha256Digest>::success(assets::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size())));
}

core::Result<RecipeJournal> record_recipe_journal(
    ProceduralGeneratorProvider& provider,
    std::string actor,
    const AssetRecipe& start,
    const std::vector<RecipeEdit>& edits,
    const InspectionRequirements* requirements,
    const GenerationLimits& limits) {
    using R = core::Result<RecipeJournal>;
    RecipeJournal journal;
    journal.actor = std::move(actor);
    journal.start = start;
    if (edits.size() > RecipeJournal::kMaxSteps) return R::failure(invalid("journal has too many steps"));
    if (auto result = journal.validate(); !result) return R::failure(result.error());
    AssetRecipe recipe = start;
    for (std::size_t index = 0U; index < edits.size(); ++index) {
        const auto context = "step " + std::to_string(index + 1U);
        if (auto result = edits[index].apply(recipe); !result) {
            return R::failure(result.error().with_context(context));
        }
        auto outcome = run_step(provider, recipe, requirements, limits);
        if (!outcome) return R::failure(outcome.error().with_context(context));
        journal.steps.push_back({edits[index], outcome.value().recipe_digest,
                                 outcome.value().output_digest, outcome.value().summary});
    }
    return R::success(std::move(journal));
}

core::Result<RecipeReplay> replay_recipe_journal(
    ProceduralGeneratorProvider& provider,
    const RecipeJournal& journal,
    const InspectionRequirements* requirements,
    const GenerationLimits& limits) {
    using R = core::Result<RecipeReplay>;
    if (auto result = journal.validate(); !result) return R::failure(result.error());
    if (!journal.steps.empty() &&
        journal.steps.front().summary.has_value() != (requirements != nullptr)) {
        return R::failure(invalid("replay needs requirements exactly when the journal was inspected"));
    }
    RecipeReplay replay;
    AssetRecipe recipe = journal.start;
    for (std::size_t index = 0U; index < journal.steps.size(); ++index) {
        const auto& step = journal.steps[index];
        auto next = recipe;
        const auto diverge = [&](std::string reason) {
            replay.divergence = index;
            replay.divergence_reason = std::move(reason);
        };
        if (auto result = step.edit.apply(next); !result) {
            diverge("edit cannot be applied: " + result.error().message);
            break;
        }
        auto outcome = run_step(provider, next, requirements, limits);
        if (!outcome) {
            diverge("step no longer generates: " + outcome.error().message);
            break;
        }
        if (outcome.value().recipe_digest != step.recipe_digest) {
            diverge("canonical recipe differs from the record");
            break;
        }
        if (outcome.value().output_digest != step.output_digest) {
            diverge("output differs from the record");
            break;
        }
        if (outcome.value().summary != step.summary) {
            diverge("inspection summary differs from the record");
            break;
        }
        recipe = std::move(next);
        ++replay.matched_steps;
    }
    replay.final_recipe = std::move(recipe);
    return R::success(std::move(replay));
}

} // namespace carto::procedural
