#include <carto/web_geometry/page_interest.hpp>

#include <carto/web_geometry/diagnostics.hpp>

#include <algorithm>
#include <set>
#include <utility>

namespace carto::web_geometry {

namespace {

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

core::Result<std::vector<RuntimePageId>> pages_for_clusters(
    const WebGeometryPackage& package, const std::vector<ClusterId>& clusters) {
    using Result = core::Result<std::vector<RuntimePageId>>;
    std::set<RuntimePageId> pages;
    for (const auto id : clusters) {
        if (id >= package.hierarchy.clusters.size()) {
            return Result::failure(validation("web geometry page-interest plan references an unknown cluster"));
        }
        const auto page = package.hierarchy.clusters[id].page;
        if (page != kUnassignedRuntimePage) pages.insert(page);
    }
    return Result::success(std::vector<RuntimePageId>(pages.begin(), pages.end()));
}

} // namespace

core::Result<void> RuntimePageInterestPlan::validate() const {
    if (package_digest.size() != 64U ||
        !assets::Sha256Digest::from_hex(package_digest) || source_revision.exhausted()) {
        return core::Result<void>::failure(validation(
            "web geometry page-interest plan identity is invalid"));
    }
    if (!std::is_sorted(pages.begin(), pages.end()) ||
        std::adjacent_find(pages.begin(), pages.end()) != pages.end() ||
        std::find(pages.begin(), pages.end(), kUnassignedRuntimePage) != pages.end()) {
        return core::Result<void>::failure(validation(
            "web geometry page-interest plan pages are not unique and sorted"));
    }
    if (!std::is_sorted(visible_clusters.begin(), visible_clusters.end()) ||
        std::adjacent_find(visible_clusters.begin(), visible_clusters.end()) !=
            visible_clusters.end()) {
        return core::Result<void>::failure(validation(
            "web geometry page-interest plan clusters are not unique and sorted"));
    }
    return core::Result<void>::success();
}

core::Result<void> RuntimePageInterestPlan::validate_against(const WebGeometryPackage& package) const {
    if (auto result = validate(); !result) return result;
    if (package_digest != package.digest.hex() || source_revision != package.source_revision) {
        return core::Result<void>::failure(validation("web geometry page-interest plan is stale for the package"));
    }
    if (auto result = package.validate(); !result) return result;
    const auto expected = pages_for_clusters(package, visible_clusters);
    if (!expected) return core::Result<void>::failure(expected.error());
    if (pages != expected.value()) {
        return core::Result<void>::failure(validation("web geometry page-interest plan pages do not match its clusters"));
    }
    return core::Result<void>::success();
}

core::Result<RuntimePageInterestPlan> plan_runtime_page_interest(
    const WebGeometryPackage& package,
    const ClusterOverlaySnapshot& overlays) {
    if (auto result = package.validate(); !result) {
        return core::Result<RuntimePageInterestPlan>::failure(result.error());
    }
    if (auto result = overlays.validate(); !result) {
        return core::Result<RuntimePageInterestPlan>::failure(result.error());
    }
    if (overlays.package_digest != package.digest.hex() ||
        overlays.source_revision != package.source_revision) {
        return core::Result<RuntimePageInterestPlan>::failure(validation(
            "web geometry overlay snapshot is stale for page-interest planning"));
    }
    if (overlays.clusters.size() != package.hierarchy.clusters.size()) {
        return core::Result<RuntimePageInterestPlan>::failure(validation(
            "web geometry page-interest planning requires a complete overlay snapshot"));
    }

    const auto diagnostics = inspect_package(package);
    if (!diagnostics) {
        return core::Result<RuntimePageInterestPlan>::failure(diagnostics.error());
    }
    if (auto result = diagnostics.value().validate_against(package); !result) {
        return core::Result<RuntimePageInterestPlan>::failure(result.error());
    }

    RuntimePageInterestPlan result;
    result.package_digest = overlays.package_digest;
    result.source_revision = overlays.source_revision;
    for (const auto& overlay : overlays.clusters) {
        if (overlay.cluster >= package.hierarchy.clusters.size()) {
            return core::Result<RuntimePageInterestPlan>::failure(validation(
                "web geometry overlay references an unknown cluster"));
        }
        const auto& expected = diagnostics.value().clusters.at(overlay.cluster);
        if (overlay.parent != expected.parent || overlay.page != expected.page ||
            overlay.grouping_only != expected.grouping_only ||
            overlay.error_receipt_digest != expected.error_receipt_digest) {
            return core::Result<RuntimePageInterestPlan>::failure(validation(
                "web geometry overlay metadata does not match package diagnostics"));
        }
        if (overlay.visible) result.visible_clusters.push_back(overlay.cluster);
    }

    std::sort(result.visible_clusters.begin(), result.visible_clusters.end());
    auto pages = pages_for_clusters(package, result.visible_clusters);
    if (!pages) return core::Result<RuntimePageInterestPlan>::failure(pages.error());
    result.pages = std::move(pages).value();
    if (auto validation_result = result.validate(); !validation_result) {
        return core::Result<RuntimePageInterestPlan>::failure(validation_result.error());
    }
    return core::Result<RuntimePageInterestPlan>::success(std::move(result));
}

} // namespace carto::web_geometry
