#include <carto/procedural/recipe.hpp>

#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <system_error>
#include <utility>
#include <vector>

namespace carto::procedural {
namespace {

constexpr std::string_view kHeader = "carto.asset-recipe.v1";

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic mismatch(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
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

std::vector<std::string_view> split_words(std::string_view line) {
    std::vector<std::string_view> words;
    std::size_t start = 0U;
    while (start <= line.size()) {
        const auto space = line.find(' ', start);
        const auto end = space == std::string_view::npos ? line.size() : space;
        words.push_back(line.substr(start, end - start));
        if (space == std::string_view::npos) break;
        start = space + 1U;
    }
    return words;
}

} // namespace

core::Result<void> AssetRecipe::validate() const {
    if (!is_recipe_token(generator)) {
        return core::Result<void>::failure(invalid("recipe generator must be a recipe token"));
    }
    if (version == 0U) {
        return core::Result<void>::failure(invalid("recipe generator version must be positive"));
    }
    if (numbers.size() + choices.size() > kMaxValues) {
        return core::Result<void>::failure(invalid("recipe sets too many values"));
    }
    for (const auto& [name, value] : numbers) {
        if (!is_recipe_token(name) || !std::isfinite(value)) {
            return core::Result<void>::failure(
                invalid("recipe number must have a token name and a finite value")
                    .with_context(name));
        }
        if (choices.contains(name)) {
            return core::Result<void>::failure(
                invalid("recipe sets a parameter as both number and choice").with_context(name));
        }
    }
    for (const auto& [name, value] : choices) {
        if (!is_recipe_token(name) || !is_recipe_token(value)) {
            return core::Result<void>::failure(
                invalid("recipe choice must have a token name and value").with_context(name));
        }
    }
    return core::Result<void>::success();
}

core::Result<std::string> AssetRecipe::serialize() const {
    if (auto result = validate(); !result) {
        return core::Result<std::string>::failure(result.error());
    }
    std::string text(kHeader);
    text += "\ngenerator " + generator;
    text += "\nversion " + std::to_string(version);
    text += "\nseed " + std::to_string(seed);
    for (const auto& [name, value] : numbers) {
        text += "\nnumber " + name + ' ' + format_number(value);
    }
    for (const auto& [name, value] : choices) {
        text += "\nchoice " + name + ' ' + value;
    }
    text += "\nend\n";
    return core::Result<std::string>::success(std::move(text));
}

core::Result<AssetRecipe> AssetRecipe::deserialize(std::string_view text) {
    using R = core::Result<AssetRecipe>;
    if (text.size() > kMaxSerializedBytes) return R::failure(invalid("recipe text is too long"));
    if (text.empty() || text.back() != '\n') {
        return R::failure(invalid("recipe text must end with a newline"));
    }
    std::vector<std::string_view> lines;
    std::size_t start = 0U;
    while (start < text.size()) {
        const auto newline = text.find('\n', start);
        lines.push_back(text.substr(start, newline - start));
        start = newline + 1U;
    }
    if (lines.size() < 5U || lines.front() != kHeader || lines.back() != "end") {
        return R::failure(invalid("recipe text is not a carto.asset-recipe.v1 document"));
    }
    AssetRecipe recipe;
    const auto field = [&](std::size_t index, std::string_view key) -> std::string_view {
        const auto words = split_words(lines[index]);
        if (words.size() != 2U || words[0] != key) return {};
        return words[1];
    };
    recipe.generator = std::string(field(1U, "generator"));
    if (!parse_unsigned(field(2U, "version"), recipe.version) ||
        !parse_unsigned(field(3U, "seed"), recipe.seed)) {
        return R::failure(invalid("recipe header lines are malformed"));
    }
    for (std::size_t index = 4U; index + 1U < lines.size(); ++index) {
        const auto words = split_words(lines[index]);
        if (words.size() != 3U) {
            return R::failure(invalid("recipe value line is malformed")
                                  .with_context("line " + std::to_string(index + 1U)));
        }
        const std::string name(words[1]);
        if (recipe.numbers.contains(name) || recipe.choices.contains(name)) {
            return R::failure(invalid("recipe sets a parameter twice").with_context(name));
        }
        if (words[0] == "number") {
            double value = 0.0;
            if (!parse_number(words[2], value)) {
                return R::failure(invalid("recipe number is not a finite value").with_context(name));
            }
            recipe.numbers.emplace(name, value);
        } else if (words[0] == "choice") {
            recipe.choices.emplace(name, std::string(words[2]));
        } else {
            return R::failure(invalid("recipe value line must be number or choice")
                                  .with_context("line " + std::to_string(index + 1U)));
        }
    }
    if (auto result = recipe.validate(); !result) return R::failure(result.error());
    return R::success(std::move(recipe));
}

core::Result<assets::Sha256Digest> AssetRecipe::digest() const {
    auto text = serialize();
    if (!text) return core::Result<assets::Sha256Digest>::failure(text.error());
    const auto& bytes = text.value();
    return core::Result<assets::Sha256Digest>::success(assets::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size())));
}

core::Result<ResolvedParameters> resolve_recipe(
    const GeneratorDescriptor& descriptor,
    const AssetRecipe& recipe) {
    using R = core::Result<ResolvedParameters>;
    if (auto result = descriptor.validate(); !result) return R::failure(result.error());
    if (auto result = recipe.validate(); !result) return R::failure(result.error());
    if (recipe.generator != descriptor.id) {
        return R::failure(mismatch("recipe names another generator").with_context(recipe.generator));
    }
    if (recipe.version != descriptor.version) {
        return R::failure(core::Diagnostic(core::ErrorCode::version_mismatch,
                                           "recipe names another generator version")
                              .with_context(std::to_string(recipe.version)));
    }
    for (const auto& [name, value] : recipe.numbers) {
        const auto* declared = descriptor.find(name);
        if (declared == nullptr || declared->kind == ParameterKind::choice) {
            return R::failure(mismatch("recipe sets a number the generator does not declare")
                                  .with_context(name));
        }
        if (value < declared->minimum || value > declared->maximum) {
            return R::failure(mismatch("recipe value is outside the declared range")
                                  .with_context(name));
        }
        if (declared->kind == ParameterKind::integer && std::floor(value) != value) {
            return R::failure(mismatch("recipe value must be a whole number").with_context(name));
        }
    }
    for (const auto& [name, value] : recipe.choices) {
        const auto* declared = descriptor.find(name);
        if (declared == nullptr || declared->kind != ParameterKind::choice) {
            return R::failure(mismatch("recipe sets a choice the generator does not declare")
                                  .with_context(name));
        }
        bool known = false;
        for (const auto& choice : declared->choices) known = known || choice == value;
        if (!known) {
            return R::failure(mismatch("recipe choice is not one the generator offers")
                                  .with_context(name));
        }
    }
    ResolvedParameters resolved;
    resolved.seed = recipe.seed;
    for (const auto& declared : descriptor.parameters) {
        if (declared.kind == ParameterKind::choice) {
            const auto found = recipe.choices.find(declared.name);
            resolved.choices.emplace(declared.name, found == recipe.choices.end()
                                                        ? declared.default_choice
                                                        : found->second);
        } else {
            const auto found = recipe.numbers.find(declared.name);
            resolved.numbers.emplace(declared.name, found == recipe.numbers.end()
                                                        ? declared.default_number
                                                        : found->second);
        }
    }
    return R::success(std::move(resolved));
}

core::Result<AssetRecipe> canonical_recipe(
    const GeneratorDescriptor& descriptor,
    const AssetRecipe& recipe) {
    auto resolved = resolve_recipe(descriptor, recipe);
    if (!resolved) return core::Result<AssetRecipe>::failure(resolved.error());
    AssetRecipe canonical;
    canonical.generator = recipe.generator;
    canonical.version = recipe.version;
    canonical.seed = recipe.seed;
    canonical.numbers.insert(resolved.value().numbers.begin(), resolved.value().numbers.end());
    canonical.choices.insert(resolved.value().choices.begin(), resolved.value().choices.end());
    return core::Result<AssetRecipe>::success(std::move(canonical));
}

core::Result<std::string> canonical_recipe_text(
    const GeneratorDescriptor& descriptor, const AssetRecipe& recipe) {
    const auto canonical = canonical_recipe(descriptor, recipe);
    if (!canonical) return core::Result<std::string>::failure(canonical.error());
    return canonical.value().serialize();
}

std::string recipe_display_name(const GeneratorDescriptor& descriptor, const AssetRecipe& recipe) {
    std::string name = descriptor.id;
    for (const auto& parameter : descriptor.parameters) {
        if (parameter.kind != ParameterKind::choice || parameter.name == "size") continue;
        const auto found = recipe.choices.find(parameter.name);
        name = found == recipe.choices.end() ? parameter.default_choice : found->second;
        break;
    }
    bool start = true;
    for (char& c : name) {
        if (c == '_') c = ' ';
        if (start && c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        start = c == ' ';
    }
    return name;
}

} // namespace carto::procedural
