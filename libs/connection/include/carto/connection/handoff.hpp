#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/connection/graph.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace carto::connection {

// Relocatable handoff of the acyclic typed port graph plus its capability
// contracts. The package is digest-bound end to end: the manifest pins every
// payload byte and both source-record digests, and inspect re-runs the pure
// structural/compatibility checks before printing an admission receipt.
// Runtime attachment state (PortAttachmentState) is deliberately absent from
// the package; it stays fenced out of authoring truth and this handoff makes
// no runtime, native, or full-game acceptance claim.

inline constexpr std::string_view kConnectionPortHandoffFamily = "connection-port";
inline constexpr std::uint32_t kConnectionPortHandoffVersion = 1U;
inline constexpr std::uint32_t kConnectionPortAdmissionVersion = 1U;
inline constexpr std::size_t kMaxConnectionPortHandoffManifestBytes = 1U * 1024U * 1024U;
inline constexpr std::size_t kMaxConnectionPortHandoffPayloadBytes =
    kMaxConnectionPortGraphBytes + 1U * 1024U * 1024U;

// Receipt emitted at export time. Every digest binds the exact package bytes;
// counts are bounded by the graph limits.
struct ConnectionPortHandoffReceipt {
    std::string family{std::string(kConnectionPortHandoffFamily)};
    assets::Sha256Digest package_digest;
    assets::Sha256Digest graph_digest;
    assets::Sha256Digest capability_contracts_digest;
    std::uint64_t port_count = 0U;
    std::uint64_t edge_count = 0U;
    std::uint64_t capability_contract_count = 0U;
    std::uint64_t package_bytes = 0U;

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] core::Result<assets::Sha256Digest> canonical_digest() const;
    [[nodiscard]] static core::Result<ConnectionPortHandoffReceipt> deserialize(
        std::string_view text);
};

// Fail-closed admission of a previously exported package. `receipt_digest`
// is the digest of the export-time handoff receipt stored in the package;
// inspect recomputes it from the verified bytes rather than trusting any
// recorded value.
struct ConnectionPortAdmissionReceipt {
    std::string family{std::string(kConnectionPortHandoffFamily)};
    assets::Sha256Digest package_digest;
    assets::Sha256Digest receipt_digest;
    bool admitted = true;
    std::uint64_t port_count = 0U;
    std::uint64_t edge_count = 0U;
    std::uint64_t capability_contract_count = 0U;
    std::uint64_t package_bytes = 0U;

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] core::Result<assets::Sha256Digest> canonical_digest() const;
};

// Exports the graph's canonical port-graph bytes and a canonical capability
// contracts payload plus the receipt record and manifest. `output_dir` must
// not exist yet or must be empty (create-only; refuses existing content).
// The returned receipt's package_digest is the sha256 of the manifest's
// canonical bytes.
[[nodiscard]] core::Result<ConnectionPortHandoffReceipt> write_connection_handoff(
    const ConnectionPortGraph& graph,
    const std::filesystem::path& output_dir);

// Re-verifies a package against the receiver's expected digest: manifest
// digest, payload byte digests, source-record digests, bounded counts, and a
// full re-run of the pure structural/compatibility checks on the decoded
// graph. Hostile, truncated, or tampered input and a wrong expected digest
// all fail closed (the refusal names the actual package digest).
[[nodiscard]] core::Result<ConnectionPortAdmissionReceipt> inspect_connection_handoff(
    const std::filesystem::path& package_dir,
    const assets::Sha256Digest& expected_package_digest);

} // namespace carto::connection
