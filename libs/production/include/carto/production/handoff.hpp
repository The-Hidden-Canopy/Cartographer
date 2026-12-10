#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/core/result.hpp>
#include <carto/production/prepared_publication.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace carto::production {

// Receipt family for the relocatable prepared-scene handoff envelope. The
// manifest file inside every package is manifest.<family>.txt.
inline constexpr std::string_view kPreparedHandoffFamily = "prepared-scene";
inline constexpr std::uint32_t kPreparedHandoffManifestVersion = 1U;
inline constexpr std::uintmax_t kMaxPreparedHandoffManifestBytes = 4U * 1024U * 1024U;
inline constexpr std::size_t kMaxPreparedHandoffPayloadFiles = 4'096U;

// Digest-bound record of one written prepared-scene handoff package. The
// package binds the already-published prepared products (and the published
// envelope manifest) of one selected immutable revision; it grants no
// destination authority and carries no wall time.
struct PreparedHandoffReceipt {
    assets::Sha256Digest package_digest;
    assets::Sha256Digest prepared_scene_digest;
    assets::Sha256Digest dependency_closure_digest;
    assets::Sha256Digest source_digest;
    assets::Sha256Digest profile_digest;
    std::string profile_identity;
    std::uint64_t payload_count = 0U;
    std::uint64_t payload_bytes = 0U;

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] core::Result<assets::Sha256Digest> canonical_digest() const;
};

// Receiver-side admission record. A successful inspect always admits;
// every refusal fails closed with a Diagnostic instead of a receipt.
struct AdmissionReceipt {
    std::string family;
    assets::Sha256Digest package_digest;
    assets::Sha256Digest receipt_digest;
    bool admitted = true;

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] core::Result<assets::Sha256Digest> canonical_digest() const;
};

// Writes a relocatable prepared-scene handoff package from an
// already-published selected revision. The payload is exactly the published
// envelope manifest plus every published product at its declared relative
// path, each digest-verified against the envelope while copying. Output is
// create-only: an existing non-empty output directory is refused.
[[nodiscard]] core::Result<PreparedHandoffReceipt> write_prepared_handoff(
    const SelectedPreparedScene& selected,
    const std::filesystem::path& output_dir);

// Fail-closed receiver verification. Recomputes the package digest from the
// manifest canonical bytes and compares it with the receiver's declared
// expectation, re-derives the envelope and dependency-closure basis, and
// verifies every payload entry's size and sha256. A wrong expected digest,
// a stale or tampered package, a truncated manifest, or an undeclared file
// refuses with the actual package digest reported in the diagnostic.
[[nodiscard]] core::Result<AdmissionReceipt> inspect_prepared_handoff(
    const std::filesystem::path& package_dir,
    const assets::Sha256Digest& expected_package_digest);

} // namespace carto::production
