#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/core/result.hpp>
#include <carto/core/revision.hpp>
#include <carto/navgraph/envelope.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace carto::navgraph {

// Navigation handoff receipt pair (VANTA work-queue row 6).
//
// write_navigation_handoff exports one validated PreparedNavigationEnvelope as
// a relocatable, digest-bound package directory; inspect_navigation_handoff
// re-verifies a received package against the receiver's declared package
// digest and emits a verified admission receipt. Both directions fail closed.
//
// The package carries static authored traversability only. The compile-time
// dynamic-cost fences declared in fence.hpp are evaluated wherever this header
// is included, and no handoff record carries a dynamic cost, knowledge, or
// runtime-handle field. There is no runtime pathfinding admission here.
inline constexpr std::string_view kNavigationHandoffFamily = "navigation";
inline constexpr std::string_view kNavigationHandoffManifestName =
    "manifest.navigation.txt";
inline constexpr std::string_view kNavigationHandoffEnvelopeName =
    "navigation-envelope-v1.txt";
inline constexpr std::uint32_t kNavigationHandoffSchemaVersion = 1U;
inline constexpr std::size_t kMaxNavigationHandoffManifestBytes = 64U * 1024U;

// Donor-side receipt for one exported navigation handoff package. Every digest
// and count is deterministic canonical content: no wall time, no host state.
struct NavigationHandoffReceipt {
    std::string family = std::string(kNavigationHandoffFamily);
    assets::Sha256Digest package_digest;
    std::string source_namespace;
    core::Revision source_revision;
    assets::Sha256Digest source_digest;
    assets::Sha256Digest envelope_digest;
    std::uint64_t envelope_bytes = 0U;
    std::uint64_t region_count = 0U;
    std::uint64_t route_count = 0U;
    std::uint64_t corridor_count = 0U;
    std::uint64_t access_point_count = 0U;
    std::uint64_t anchor_count = 0U;
    std::uint64_t link_count = 0U;
    std::uint64_t medium_transition_count = 0U;
    std::uint64_t agent_profile_count = 0U;
    std::uint64_t area_binding_count = 0U;
    std::uint64_t path_binding_count = 0U;
    std::uint64_t footprint_count = 0U;
    // sha256 of the canonical receipt text (the serialization below without
    // the RECEIPT_DIGEST line). Stored so validate() can detect drift.
    assets::Sha256Digest receipt_digest;

    [[nodiscard]] core::Result<void> validate() const;
    // Deterministic canonical text. Intentionally excludes receipt_digest.
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] core::Result<assets::Sha256Digest> canonical_digest() const;
};

// Receiver-side verified admission receipt. emitted only after the package
// digest, the manifest source binding, and every payload byte re-verify.
struct NavigationAdmissionReceipt {
    std::string family = std::string(kNavigationHandoffFamily);
    assets::Sha256Digest package_digest;
    assets::Sha256Digest receipt_digest;
    bool admitted = true;

    [[nodiscard]] core::Result<void> validate() const;
    // Deterministic canonical text. Intentionally excludes receipt_digest.
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] core::Result<assets::Sha256Digest> canonical_digest() const;
};

// Exports one validated navigation envelope as a create-only package
// directory:
//
//   <output_dir>/navigation-envelope-v1.txt   (canonical envelope text)
//   <output_dir>/manifest.navigation.txt      (family, source binding, payload digest+bytes, END)
//
// package_digest is the sha256 of the manifest canonical bytes. output_dir
// must be absent or an existing empty directory; anything else fails closed.
// An invalid envelope fails closed before any byte is written.
[[nodiscard]] core::Result<NavigationHandoffReceipt> write_navigation_handoff(
    const PreparedNavigationEnvelope& envelope,
    const std::filesystem::path& output_dir);

// Re-verifies a received package against the receiver's declared digest.
// Fails closed on a missing or malformed manifest, a package-digest mismatch
// (the refusal reports the actual digest), tampered or truncated payload
// bytes, source-binding drift, and envelope records that no longer validate.
// On success every returned field has been re-derived from the package bytes.
[[nodiscard]] core::Result<NavigationAdmissionReceipt> inspect_navigation_handoff(
    const std::filesystem::path& package_dir,
    const assets::Sha256Digest& expected_package_digest);

} // namespace carto::navgraph
