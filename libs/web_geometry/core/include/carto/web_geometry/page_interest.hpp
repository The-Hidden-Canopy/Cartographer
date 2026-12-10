#pragma once

#include <carto/web_geometry/overlay.hpp>

#include <string>
#include <vector>

namespace carto::web_geometry {

// A deterministic request description for consumers that may later manage
// runtime page residency. It contains identities only; it performs no I/O,
// allocation in a device, admission, or residency mutation.
struct RuntimePageInterestPlan {
    std::string package_digest;
    core::Revision source_revision;
    std::vector<RuntimePageId> pages;
    std::vector<ClusterId> visible_clusters;

    [[nodiscard]] core::Result<void> validate() const;
    // Checks the receiving package and the exact page set required by the
    // projected clusters. The caller supplies its current package.
    [[nodiscard]] core::Result<void> validate_against(const WebGeometryPackage& package) const;
};

// Derives page/cluster interest from a complete overlay projected by the
// caller. Package identity, coverage and diagnostic metadata are checked.
// Visibility remains the caller's CPU projection evidence.
[[nodiscard]] core::Result<RuntimePageInterestPlan> plan_runtime_page_interest(
    const WebGeometryPackage& package,
    const ClusterOverlaySnapshot& overlays);

} // namespace carto::web_geometry
