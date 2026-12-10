#include <carto/character/coordinate.hpp>

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace carto;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void canonical_policy_binding() {
    character::CoordinatePolicy original;
    const auto digest = character::coordinate_policy_digest(original);
    check(digest && digest.value().hex() == "9761a78c475340a81a168189fa763c04148d502dcb7fe8ce127a50496b240552",
        "default policy matches independent SHA-256 reference");
    check(character::coordinate_policy_digest(original).value() == digest.value(), "digest is deterministic");
    auto changed = original;
    const auto differs = [&] { const auto result = character::coordinate_policy_digest(changed);
        return result && result.value() != digest.value(); };
    changed.handedness = character::Handedness::left; check(differs(), "handedness is bound");
    changed = original; changed.up = character::Axis::negative_y; check(differs(), "up is bound");
    changed = original; changed.forward = character::Axis::negative_z; check(differs(), "forward is bound");
    changed = original; changed.meters_per_unit = 0.01; check(differs(), "units are bound");
    changed = original; changed.winding = character::WindingOrder::clockwise; check(differs(), "winding is bound");
    changed = original; changed.inverse_bind = character::InverseBindSpace::joint_local; check(differs(), "bind space is bound");
    changed = original; changed.winding = static_cast<character::WindingOrder>(255); check(!character::coordinate_policy_digest(changed), "invalid winding refuses");
    changed = original; changed.handedness = static_cast<character::Handedness>(255); check(!character::coordinate_policy_digest(changed), "invalid handedness refuses");
    changed = original; changed.inverse_bind = static_cast<character::InverseBindSpace>(255); check(!character::coordinate_policy_digest(changed), "invalid bind space refuses");
    changed = original; changed.rotation = static_cast<character::RotationRepresentation>(255); check(!character::coordinate_policy_digest(changed), "invalid rotation refuses");
    changed = original; changed.meters_per_unit = std::numeric_limits<double>::quiet_NaN(); check(!character::coordinate_policy_digest(changed), "non-finite units refuse");
    changed = original; changed.meters_per_unit = 0.0; check(!character::coordinate_policy_digest(changed), "zero units refuse");
    changed = original; changed.up = changed.forward; check(!character::coordinate_policy_digest(changed), "coincident axes refuse");
}
}
int main() {
    try { canonical_policy_binding(); std::cout << "coordinate policy digest tests passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
