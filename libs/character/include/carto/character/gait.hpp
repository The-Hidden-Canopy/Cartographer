#pragma once

#include <carto/character/anatomy.hpp>
#include <carto/core/result.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace carto::character {

// Locomotion for every body plan, as data. A limbed gait gives each
// ground-contact limb a phase offset in one stride cycle and a duty factor
// (the fraction of the cycle a foot is planted), which fixes the footfall
// order: a horse's lateral-sequence walk, diagonal trot, three-beat canter
// and four-beat gallop differ only in these numbers. An undulation drives a
// limbless body's spine with a travelling wave. Stride length and frequency
// are given at the template's reference size; frequency follows Froude
// scaling (f ~ sqrt(g / leg length)), so a pony and a horse share one gait.

struct GaitLimbPhase {
    std::string limb;          // an AnatomyLimb name with a contact role
    double phase_offset = 0.0; // [0, 1)
};

struct GaitPattern {
    std::string name;
    BodyPlan plan = BodyPlan::biped_human;
    double duty_factor = 0.5;          // (0, 1)
    std::vector<GaitLimbPhase> limbs;
    double stride_length = 1.0;        // reference sizes the body travels per cycle
    double step_height = 0.05;         // reference sizes of foot lift
    double stride_frequency_hz = 1.0;  // strides per second at reference size

    // Checks bounds and that every contact limb of the plan appears once.
    [[nodiscard]] core::Result<void> validate(const AnatomyTemplate& anatomy) const;
};

struct UndulationPattern {
    std::string name;
    BodyPlan plan = BodyPlan::serpentine;
    double waves = 1.0;                // body waves along the spine and tail
    double head_amplitude_rad = 0.1;   // lateral bend at the head end
    double tail_amplitude_rad = 0.4;   // lateral bend at the tail tip
    double frequency_hz = 1.0;         // at reference size

    [[nodiscard]] core::Result<void> validate() const;
};

[[nodiscard]] std::span<const GaitPattern> builtin_gaits(BodyPlan plan);
[[nodiscard]] std::span<const UndulationPattern> builtin_undulations(BodyPlan plan);
[[nodiscard]] const GaitPattern* find_gait(BodyPlan plan, std::string_view name);
[[nodiscard]] const UndulationPattern* find_undulation(BodyPlan plan, std::string_view name);

// Strides per second for a body of size_m, Froude-scaled from the reference.
[[nodiscard]] core::Result<double> gait_frequency_hz(
    double reference_frequency_hz, double reference_size_m, double size_m);

struct GaitLimbState {
    std::string limb;
    bool stance = false;
    double local_phase = 0.0;  // [0, 1): position in this limb's own cycle
    // Foot offset from its rest position in body space, meters: +z forward
    // along the stride, +y lift. Planted feet slide back at body speed; a
    // swinging foot arcs forward and lands where the next stance begins.
    core::Vec3d foot_offset{};
};

struct GaitSample {
    double phase = 0.0;
    std::size_t stance_count = 0U;
    std::vector<GaitLimbState> limbs;  // in pattern order
};

// Samples a gait at a cycle phase (any finite value; wrapped to [0, 1)) for
// a body of size_m (zero for the template reference).
[[nodiscard]] core::Result<GaitSample> evaluate_gait(
    const GaitPattern& pattern, const AnatomyTemplate& anatomy, double phase, double size_m = 0.0);

// Lateral bend, radians, of each segment of a limbless body at a cycle
// phase: index 0 is the head end, the last index the tail tip. Amplitude
// rises linearly from head to tail and the wave travels tailward.
[[nodiscard]] core::Result<std::vector<double>> evaluate_undulation(
    const UndulationPattern& pattern, std::size_t segment_count, double phase);

} // namespace carto::character
