#include <carto/character/gait.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <set>
#include <utility>
#include <vector>

namespace carto::character {
namespace {

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

double wrap(double phase) {
    const double wrapped = phase - std::floor(phase);
    return wrapped >= 1.0 ? 0.0 : wrapped;
}

std::vector<GaitPattern> make_gaits(BodyPlan plan) {
    using P = GaitPattern;
    switch (plan) {
    case BodyPlan::biped_human:
        return {
            P{"walk", plan, 0.62, {{"leg.left", 0.0}, {"leg.right", 0.5}}, 0.8, 0.03, 0.9},
            P{"run", plan, 0.35, {{"leg.left", 0.0}, {"leg.right", 0.5}}, 1.5, 0.07, 1.4},
        };
    case BodyPlan::quadruped:
        return {
            // Lateral-sequence walk: hind, same-side fore, other hind, other fore.
            P{"walk", plan, 0.75,
              {{"hind.left", 0.0}, {"fore.left", 0.25}, {"hind.right", 0.5}, {"fore.right", 0.75}},
              1.0, 0.06, 0.8},
            // Diagonal pairs land together.
            P{"trot", plan, 0.5,
              {{"hind.left", 0.0}, {"fore.right", 0.0}, {"hind.right", 0.5}, {"fore.left", 0.5}},
              1.6, 0.1, 1.3},
            // Same-side pairs land together (camels, some dogs).
            P{"pace", plan, 0.5,
              {{"hind.left", 0.0}, {"fore.left", 0.0}, {"hind.right", 0.5}, {"fore.right", 0.5}},
              1.6, 0.08, 1.3},
            // Three beats: one hind, the diagonal pair, the leading fore.
            P{"canter", plan, 0.4,
              {{"hind.right", 0.0}, {"hind.left", 0.3}, {"fore.right", 0.3}, {"fore.left", 0.6}},
              2.2, 0.15, 1.6},
            // Transverse gallop: four beats and a suspension.
            P{"gallop", plan, 0.3,
              {{"hind.right", 0.0}, {"hind.left", 0.1}, {"fore.right", 0.5}, {"fore.left", 0.6}},
              3.5, 0.2, 2.0},
        };
    case BodyPlan::avian:
        return {
            P{"walk", plan, 0.6, {{"leg.left", 0.0}, {"leg.right", 0.5}}, 0.5, 0.06, 2.0},
            P{"hop", plan, 0.3, {{"leg.left", 0.0}, {"leg.right", 0.0}}, 0.8, 0.15, 2.5},
        };
    case BodyPlan::serpentine:
    case BodyPlan::piscine:
        return {};
    }
    return {};
}

std::vector<UndulationPattern> make_undulations(BodyPlan plan) {
    using U = UndulationPattern;
    switch (plan) {
    case BodyPlan::serpentine:
        return {
            U{"slither", plan, 1.5, 0.15, 0.5, 0.8},
            U{"swim", plan, 1.0, 0.1, 0.6, 1.2},  // anguilliform: whole-body wave
        };
    case BodyPlan::piscine:
        return {
            U{"cruise", plan, 1.0, 0.02, 0.35, 2.0},  // carangiform: tail does the work
            U{"burst", plan, 1.0, 0.04, 0.6, 5.0},
        };
    default:
        return {};
    }
}

const std::array<std::vector<GaitPattern>, 5U>& all_gaits() {
    static const std::array<std::vector<GaitPattern>, 5U> gaits{
        make_gaits(BodyPlan::biped_human), make_gaits(BodyPlan::quadruped), make_gaits(BodyPlan::avian),
        make_gaits(BodyPlan::serpentine), make_gaits(BodyPlan::piscine)};
    return gaits;
}

const std::array<std::vector<UndulationPattern>, 5U>& all_undulations() {
    static const std::array<std::vector<UndulationPattern>, 5U> patterns{
        make_undulations(BodyPlan::biped_human), make_undulations(BodyPlan::quadruped),
        make_undulations(BodyPlan::avian), make_undulations(BodyPlan::serpentine),
        make_undulations(BodyPlan::piscine)};
    return patterns;
}

bool in_open_unit(double value) { return std::isfinite(value) && value > 0.0 && value < 1.0; }

} // namespace

core::Result<void> GaitPattern::validate(const AnatomyTemplate& anatomy) const {
    using Result = core::Result<void>;
    if (name.empty()) return Result::failure(invalid("gait needs a name"));
    if (plan != anatomy.plan) return Result::failure(invalid("gait '" + name + "' is for another body plan"));
    if (!in_open_unit(duty_factor)) return Result::failure(invalid("gait duty factor must lie in (0, 1)"));
    if (!std::isfinite(stride_length) || stride_length <= 0.0 || !std::isfinite(step_height) ||
        step_height < 0.0 || !std::isfinite(stride_frequency_hz) || stride_frequency_hz <= 0.0)
        return Result::failure(invalid("gait stride, step height and frequency must be finite and positive"));
    std::set<std::string> contact_limbs;
    for (const auto& limb : anatomy.limbs)
        if (!limb.contact.empty()) contact_limbs.insert(limb.name);
    std::set<std::string> seen;
    for (const auto& limb : limbs) {
        if (!contact_limbs.contains(limb.limb))
            return Result::failure(invalid("gait '" + name + "' drives '" + limb.limb + "', not a contact limb"));
        if (!seen.insert(limb.limb).second)
            return Result::failure(invalid("gait '" + name + "' repeats limb '" + limb.limb + "'"));
        if (!std::isfinite(limb.phase_offset) || limb.phase_offset < 0.0 || limb.phase_offset >= 1.0)
            return Result::failure(invalid("gait phase offsets must lie in [0, 1)"));
    }
    if (seen != contact_limbs) return Result::failure(invalid("gait '" + name + "' leaves a contact limb undriven"));
    return Result::success();
}

core::Result<void> UndulationPattern::validate() const {
    using Result = core::Result<void>;
    if (name.empty()) return Result::failure(invalid("undulation needs a name"));
    if (plan != BodyPlan::serpentine && plan != BodyPlan::piscine)
        return Result::failure(invalid("undulation drives serpentine and piscine bodies only"));
    if (!std::isfinite(waves) || waves <= 0.0 || waves > 8.0)
        return Result::failure(invalid("undulation waves must lie in (0, 8]"));
    for (const double amplitude : {head_amplitude_rad, tail_amplitude_rad}) {
        if (!std::isfinite(amplitude) || amplitude < 0.0 || amplitude > std::numbers::pi / 2.0)
            return Result::failure(invalid("undulation amplitudes must lie in [0, pi/2]"));
    }
    if (!std::isfinite(frequency_hz) || frequency_hz <= 0.0)
        return Result::failure(invalid("undulation frequency must be positive"));
    return Result::success();
}

std::span<const GaitPattern> builtin_gaits(BodyPlan plan) {
    return all_gaits()[static_cast<std::size_t>(plan)];
}

std::span<const UndulationPattern> builtin_undulations(BodyPlan plan) {
    return all_undulations()[static_cast<std::size_t>(plan)];
}

const GaitPattern* find_gait(BodyPlan plan, std::string_view name) {
    for (const auto& gait : builtin_gaits(plan))
        if (gait.name == name) return &gait;
    return nullptr;
}

const UndulationPattern* find_undulation(BodyPlan plan, std::string_view name) {
    for (const auto& pattern : builtin_undulations(plan))
        if (pattern.name == name) return &pattern;
    return nullptr;
}

core::Result<double> gait_frequency_hz(double reference_frequency_hz, double reference_size_m, double size_m) {
    if (!std::isfinite(reference_frequency_hz) || reference_frequency_hz <= 0.0 ||
        !std::isfinite(reference_size_m) || reference_size_m <= 0.0 || !std::isfinite(size_m) || size_m <= 0.0)
        return core::Result<double>::failure(invalid("gait frequency inputs must be finite and positive"));
    return core::Result<double>::success(reference_frequency_hz * std::sqrt(reference_size_m / size_m));
}

core::Result<GaitSample> evaluate_gait(const GaitPattern& pattern, const AnatomyTemplate& anatomy, double phase,
                                       double size_m) {
    using Result = core::Result<GaitSample>;
    if (auto valid = pattern.validate(anatomy); !valid) return Result::failure(valid.error());
    if (!std::isfinite(phase) || !std::isfinite(size_m) || size_m < 0.0)
        return Result::failure(invalid("gait phase and size must be finite"));
    const double size = size_m == 0.0 ? anatomy.reference_size_m : size_m;
    // The body travels one stride per cycle; a planted foot slides back by
    // the part of it covered while the foot is down.
    const double excursion = pattern.stride_length * size * pattern.duty_factor;
    const double lift = pattern.step_height * size;
    const double duty = pattern.duty_factor;

    GaitSample sample;
    sample.phase = wrap(phase);
    for (const auto& limb : pattern.limbs) {
        const double u = wrap(sample.phase - limb.phase_offset);
        GaitLimbState state{limb.limb, u < duty, u, {}};
        if (state.stance) {
            state.foot_offset = {0.0, 0.0, excursion * (0.5 - u / duty)};
        } else {
            const double s = (u - duty) / (1.0 - duty);
            state.foot_offset = {0.0, lift * std::sin(std::numbers::pi * s), excursion * (s - 0.5)};
        }
        if (state.stance) ++sample.stance_count;
        sample.limbs.push_back(std::move(state));
    }
    return Result::success(std::move(sample));
}

core::Result<std::vector<double>> evaluate_undulation(const UndulationPattern& pattern, std::size_t segment_count,
                                                      double phase) {
    using Result = core::Result<std::vector<double>>;
    if (auto valid = pattern.validate(); !valid) return Result::failure(valid.error());
    if (segment_count == 0U || segment_count > 4'096U || !std::isfinite(phase))
        return Result::failure(invalid("undulation needs 1 to 4096 segments and a finite phase"));
    std::vector<double> bends(segment_count);
    const double cycle = wrap(phase);
    for (std::size_t i = 0U; i < segment_count; ++i) {
        const double t = segment_count == 1U ? 1.0 : static_cast<double>(i) / static_cast<double>(segment_count - 1U);
        const double amplitude = pattern.head_amplitude_rad + (pattern.tail_amplitude_rad - pattern.head_amplitude_rad) * t;
        bends[i] = amplitude * std::sin(2.0 * std::numbers::pi * (pattern.waves * t - cycle));
    }
    return Result::success(std::move(bends));
}

} // namespace carto::character
