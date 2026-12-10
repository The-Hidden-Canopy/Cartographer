#include <carto/connection/handoff.hpp>

#include "record_io.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <locale>
#include <sstream>
#include <utility>
#include <vector>

namespace carto::connection {
namespace {

constexpr std::string_view kHandoffReceiptMagic = "CARTO_CONNECTION_PORT_HANDOFF_RECEIPT";
constexpr std::string_view kAdmissionMagic = "CARTO_CONNECTION_PORT_ADMISSION_RECEIPT";
constexpr std::string_view kContractsMagic = "CARTO_CONNECTION_PORT_CAPABILITY_CONTRACTS";
constexpr std::string_view kManifestMagic = "CARTO_CONNECTION_PORT_HANDOFF_MANIFEST";

constexpr std::string_view kPortGraphFile = "port_graph.txt";
constexpr std::string_view kContractsFile = "capability_contracts.txt";
constexpr std::string_view kReceiptFile = "receipt.connection-port.txt";
constexpr std::string_view kManifestFile = "manifest.connection-port.txt";

core::Diagnostic io_failure(std::string message) {
    return core::Diagnostic(core::ErrorCode::io_error, std::move(message));
}

core::Diagnostic manifest_error(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

core::Diagnostic tampered(std::string message) {
    return core::Diagnostic(core::ErrorCode::stale_data, std::move(message));
}

assets::Sha256Digest digest_of_bytes(std::string_view bytes) {
    return assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
}

core::Result<std::string> read_file(const std::filesystem::path& path, std::size_t maximum) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > maximum) {
        return core::Result<std::string>::failure(io_failure(
            "handoff package file is missing or exceeds its byte bound: " + path.string()));
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return core::Result<std::string>::failure(
            io_failure("handoff package file cannot be opened: " + path.string()));
    }
    std::string content(static_cast<std::size_t>(size), '\0');
    if (size > 0U &&
        !input.read(content.data(), static_cast<std::streamsize>(size))) {
        return core::Result<std::string>::failure(
            io_failure("handoff package file cannot be read: " + path.string()));
    }
    return core::Result<std::string>::success(std::move(content));
}

core::Result<void> write_file(const std::filesystem::path& path, std::string_view content) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        return core::Result<void>::failure(
            io_failure("handoff package file cannot be written: " + path.string()));
    }
    output.write(content.data(), static_cast<std::streamsize>(content.size()));
    if (!output) {
        return core::Result<void>::failure(
            io_failure("handoff package file cannot be written: " + path.string()));
    }
    return core::Result<void>::success();
}

// Canonical capability-contracts payload derived purely from the graph. Ports
// are emitted in identity order (the graph stores them sorted); each port's
// capability lists are already canonical per ConnectionPort::validate.
std::string serialize_capability_contracts(const ConnectionPortGraph& graph) {
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << kContractsMagic << ' ' << kConnectionPortHandoffVersion << '\n';
    output << "CONTRACTS " << graph.ports().size() << '\n';
    for (const auto& [identity, port] : graph.ports()) {
        static_cast<void>(identity);
        output << "CONTRACT " << port.id.value;
        detail::write_string_list(output, "REQUIRED", port.capability_contract.required);
        detail::write_string_list(output, "OFFERED", port.capability_contract.offered);
        output << '\n';
    }
    output << "END\n";
    return output.str();
}

struct ManifestEntry {
    std::string file;
    assets::Sha256Digest digest;
    std::uint64_t bytes = 0U;
};

struct HandoffManifest {
    std::vector<ManifestEntry> payloads;
    assets::Sha256Digest graph_digest;
    assets::Sha256Digest capability_contracts_digest;
    std::uint64_t port_count = 0U;
    std::uint64_t edge_count = 0U;
    std::uint64_t capability_contract_count = 0U;
    std::uint64_t package_bytes = 0U;
};

std::string serialize_manifest(const HandoffManifest& manifest) {
    std::vector<ManifestEntry> payloads = manifest.payloads;
    std::sort(payloads.begin(), payloads.end(),
        [](const auto& first, const auto& second) { return first.file < second.file; });
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << kManifestMagic << ' ' << kConnectionPortHandoffVersion << '\n';
    output << "family " << kConnectionPortHandoffFamily << '\n';
    for (const auto& payload : payloads) {
        output << "payload " << payload.file << ' ' << payload.digest.hex() << ' '
               << payload.bytes << '\n';
    }
    output << "source graph_digest " << manifest.graph_digest.hex() << '\n';
    output << "source capability_contracts_digest "
           << manifest.capability_contracts_digest.hex() << '\n';
    output << "counts ports " << manifest.port_count << " edges " << manifest.edge_count
           << " contracts " << manifest.capability_contract_count << " package_bytes "
           << manifest.package_bytes << '\n';
    output << "END\n";
    return output.str();
}

core::Result<assets::Sha256Digest> read_digest_token(std::istringstream& input) {
    std::string encoded;
    if (!(input >> encoded)) {
        return core::Result<assets::Sha256Digest>::failure(
            manifest_error("handoff manifest digest record is malformed"));
    }
    auto parsed = assets::Sha256Digest::from_hex(encoded);
    if (!parsed) {
        return core::Result<assets::Sha256Digest>::failure(
            manifest_error("handoff manifest digest record is malformed"));
    }
    return core::Result<assets::Sha256Digest>::success(parsed.value());
}

core::Result<HandoffManifest> parse_manifest(std::string_view text) {
    if (text.empty() || text.size() > kMaxConnectionPortHandoffManifestBytes) {
        return core::Result<HandoffManifest>::failure(manifest_error(
            "handoff manifest is empty or exceeds its byte bound"));
    }
    std::istringstream input{std::string(text)};
    input.imbue(std::locale::classic());
    std::string magic;
    std::uint32_t version = 0U;
    if (!(input >> magic) || !detail::read_unsigned(input, version)) {
        return core::Result<HandoffManifest>::failure(
            manifest_error("handoff manifest framing is invalid"));
    }
    if (magic != kManifestMagic) {
        return core::Result<HandoffManifest>::failure(
            manifest_error("handoff manifest framing is invalid"));
    }
    if (version != kConnectionPortHandoffVersion) {
        return core::Result<HandoffManifest>::failure(core::Diagnostic(
            core::ErrorCode::version_mismatch,
            "handoff manifest schema version is not supported"));
    }
    if (!detail::require_token(input, "family")) {
        return core::Result<HandoffManifest>::failure(
            manifest_error("handoff manifest family record is missing"));
    }
    std::string family;
    if (!(input >> family) || family != kConnectionPortHandoffFamily) {
        return core::Result<HandoffManifest>::failure(
            manifest_error("handoff manifest family does not match this handoff kind"));
    }

    HandoffManifest manifest;
    bool saw_graph_source = false;
    bool saw_contracts_source = false;
    bool saw_counts = false;
    std::string record;
    while (input >> record) {
        if (record == "payload") {
            ManifestEntry entry;
            std::uint64_t bytes = 0U;
            if (!(input >> entry.file) || !detail::read_unsigned(input, bytes)) {
                return core::Result<HandoffManifest>::failure(
                    manifest_error("handoff manifest payload record is malformed"));
            }
            auto digest = read_digest_token(input);
            if (!digest) return core::Result<HandoffManifest>::failure(digest.error());
            if (bytes == 0U) {
                return core::Result<HandoffManifest>::failure(
                    manifest_error("handoff manifest payload record is empty"));
            }
            entry.digest = digest.value();
            entry.bytes = bytes;
            if (std::any_of(manifest.payloads.begin(), manifest.payloads.end(),
                    [&entry](const auto& existing) { return existing.file == entry.file; })) {
                return core::Result<HandoffManifest>::failure(
                    manifest_error("handoff manifest payload records a file twice"));
            }
            manifest.payloads.push_back(std::move(entry));
        } else if (record == "source") {
            std::string which;
            if (!(input >> which)) {
                return core::Result<HandoffManifest>::failure(
                    manifest_error("handoff manifest source record is malformed"));
            }
            auto digest = read_digest_token(input);
            if (!digest) return core::Result<HandoffManifest>::failure(digest.error());
            if (which == "graph_digest" && !saw_graph_source) {
                manifest.graph_digest = digest.value();
                saw_graph_source = true;
            } else if (
                which == "capability_contracts_digest" && !saw_contracts_source) {
                manifest.capability_contracts_digest = digest.value();
                saw_contracts_source = true;
            } else {
                return core::Result<HandoffManifest>::failure(
                    manifest_error("handoff manifest source record is unknown or duplicated"));
            }
        } else if (record == "counts") {
            if (saw_counts || !detail::require_token(input, "ports") ||
                !detail::read_unsigned(input, manifest.port_count) ||
                !detail::require_token(input, "edges") ||
                !detail::read_unsigned(input, manifest.edge_count) ||
                !detail::require_token(input, "contracts") ||
                !detail::read_unsigned(input, manifest.capability_contract_count) ||
                !detail::require_token(input, "package_bytes") ||
                !detail::read_unsigned(input, manifest.package_bytes)) {
                return core::Result<HandoffManifest>::failure(
                    manifest_error("handoff manifest counts record is malformed"));
            }
            saw_counts = true;
        } else if (record == "END") {
            break;
        } else {
            return core::Result<HandoffManifest>::failure(
                manifest_error("handoff manifest contains an unknown record"));
        }
    }
    std::string trailing;
    if (input >> trailing || record != "END") {
        return core::Result<HandoffManifest>::failure(
            manifest_error("handoff manifest is missing its END record or has trailing data"));
    }
    if (!saw_graph_source || !saw_contracts_source || !saw_counts) {
        return core::Result<HandoffManifest>::failure(
            manifest_error("handoff manifest is missing its source or counts records"));
    }
    if (manifest.payloads.empty()) {
        return core::Result<HandoffManifest>::failure(
            manifest_error("handoff manifest records no payloads"));
    }
    const bool graph_pinned = std::any_of(manifest.payloads.begin(), manifest.payloads.end(),
        [](const auto& entry) { return entry.file == kPortGraphFile; });
    const bool contracts_pinned = std::any_of(manifest.payloads.begin(), manifest.payloads.end(),
        [](const auto& entry) { return entry.file == kContractsFile; });
    const bool receipt_pinned = std::any_of(manifest.payloads.begin(), manifest.payloads.end(),
        [](const auto& entry) { return entry.file == kReceiptFile; });
    if (!graph_pinned || !contracts_pinned || !receipt_pinned) {
        return core::Result<HandoffManifest>::failure(
            manifest_error("handoff manifest does not pin every expected payload"));
    }
    return core::Result<HandoffManifest>::success(std::move(manifest));
}

core::Result<assets::Sha256Digest> parse_serialized_digest(
    std::istringstream& input,
    std::string_view label) {
    auto digest = read_digest_token(input);
    if (!digest) {
        return core::Result<assets::Sha256Digest>::failure(manifest_error(
            "handoff record " + std::string(label) + " digest is malformed"));
    }
    return digest;
}

} // namespace

core::Result<void> ConnectionPortHandoffReceipt::validate() const {
    if (family != kConnectionPortHandoffFamily) {
        return core::Result<void>::failure(
            detail::invalid_field("handoff receipt family does not match connection-port"));
    }
    if (package_digest.is_zero() || graph_digest.is_zero() ||
        capability_contracts_digest.is_zero()) {
        return core::Result<void>::failure(
            detail::invalid_field("handoff receipt digests must be non-zero"));
    }
    if (port_count > kMaxPortsPerGraph || edge_count > kMaxEdgesPerGraph ||
        capability_contract_count > kMaxPortsPerGraph) {
        return core::Result<void>::failure(detail::validation_error(
            "handoff receipt counts exceed the bounded graph limits"));
    }
    return core::Result<void>::success();
}

std::string ConnectionPortHandoffReceipt::serialize() const {
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << kHandoffReceiptMagic << ' ' << kConnectionPortHandoffVersion << '\n';
    output << "FAMILY " << family << '\n';
    output << "PACKAGE " << package_digest.hex() << '\n';
    output << "GRAPH " << graph_digest.hex() << '\n';
    output << "CONTRACTS_DIGEST " << capability_contracts_digest.hex() << '\n';
    output << "COUNTS ports " << port_count << " edges " << edge_count << " contracts "
           << capability_contract_count << " package_bytes " << package_bytes << '\n';
    output << "END\n";
    return output.str();
}

core::Result<assets::Sha256Digest> ConnectionPortHandoffReceipt::canonical_digest() const {
    if (auto result = validate(); !result) {
        return core::Result<assets::Sha256Digest>::failure(result.error());
    }
    return core::Result<assets::Sha256Digest>::success(digest_of_bytes(serialize()));
}

core::Result<ConnectionPortHandoffReceipt> ConnectionPortHandoffReceipt::deserialize(
    std::string_view text) {
    if (text.empty() || text.size() > kMaxPortGraphAcceptanceBytes) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(detail::parse_error(
            "handoff receipt text is empty or exceeds its byte bound"));
    }
    std::istringstream input{std::string(text)};
    input.imbue(std::locale::classic());
    std::string magic;
    std::uint32_t version = 0U;
    if (!(input >> magic) || !detail::read_unsigned(input, version)) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            detail::parse_error("handoff receipt framing is invalid"));
    }
    if (magic != kHandoffReceiptMagic) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            detail::parse_error("handoff receipt framing is invalid"));
    }
    if (version != kConnectionPortHandoffVersion) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(core::Diagnostic(
            core::ErrorCode::version_mismatch,
            "handoff receipt schema version is not supported"));
    }

    ConnectionPortHandoffReceipt receipt;
    std::string token;
    if (!detail::require_token(input, "FAMILY") || !(input >> receipt.family) ||
        !detail::require_token(input, "PACKAGE")) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            detail::parse_error("handoff receipt record is malformed"));
    }
    auto package = parse_serialized_digest(input, "package");
    if (!package) return core::Result<ConnectionPortHandoffReceipt>::failure(package.error());
    receipt.package_digest = package.value();
    if (!detail::require_token(input, "GRAPH")) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            detail::parse_error("handoff receipt record is malformed"));
    }
    auto graph = parse_serialized_digest(input, "graph");
    if (!graph) return core::Result<ConnectionPortHandoffReceipt>::failure(graph.error());
    receipt.graph_digest = graph.value();
    if (!detail::require_token(input, "CONTRACTS_DIGEST")) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            detail::parse_error("handoff receipt record is malformed"));
    }
    auto contracts = parse_serialized_digest(input, "contracts");
    if (!contracts) return core::Result<ConnectionPortHandoffReceipt>::failure(contracts.error());
    receipt.capability_contracts_digest = contracts.value();
    if (!detail::require_token(input, "COUNTS") || !detail::require_token(input, "ports") ||
        !detail::read_unsigned(input, receipt.port_count) ||
        !detail::require_token(input, "edges") ||
        !detail::read_unsigned(input, receipt.edge_count) ||
        !detail::require_token(input, "contracts") ||
        !detail::read_unsigned(input, receipt.capability_contract_count) ||
        !detail::require_token(input, "package_bytes") ||
        !detail::read_unsigned(input, receipt.package_bytes) ||
        !detail::require_token(input, "END")) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            detail::parse_error("handoff receipt record is malformed"));
    }
    if (input >> token) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            detail::parse_error("handoff receipt contains trailing unbound data"));
    }
    if (auto result = receipt.validate(); !result) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(result.error());
    }
    return core::Result<ConnectionPortHandoffReceipt>::success(std::move(receipt));
}

core::Result<void> ConnectionPortAdmissionReceipt::validate() const {
    if (family != kConnectionPortHandoffFamily) {
        return core::Result<void>::failure(
            detail::invalid_field("admission receipt family does not match connection-port"));
    }
    if (package_digest.is_zero() || receipt_digest.is_zero()) {
        return core::Result<void>::failure(
            detail::invalid_field("admission receipt digests must be non-zero"));
    }
    if (!admitted) {
        return core::Result<void>::failure(
            detail::invalid_field("admission receipt must assert admission"));
    }
    if (port_count > kMaxPortsPerGraph || edge_count > kMaxEdgesPerGraph ||
        capability_contract_count > kMaxPortsPerGraph) {
        return core::Result<void>::failure(detail::validation_error(
            "admission receipt counts exceed the bounded graph limits"));
    }
    return core::Result<void>::success();
}

std::string ConnectionPortAdmissionReceipt::serialize() const {
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << kAdmissionMagic << ' ' << kConnectionPortAdmissionVersion << '\n';
    output << "FAMILY " << family << '\n';
    output << "PACKAGE " << package_digest.hex() << '\n';
    output << "RECEIPT " << receipt_digest.hex() << '\n';
    output << "ADMITTED " << (admitted ? "true" : "false") << '\n';
    output << "COUNTS ports " << port_count << " edges " << edge_count << " contracts "
           << capability_contract_count << " package_bytes " << package_bytes << '\n';
    output << "END\n";
    return output.str();
}

core::Result<assets::Sha256Digest> ConnectionPortAdmissionReceipt::canonical_digest() const {
    if (auto result = validate(); !result) {
        return core::Result<assets::Sha256Digest>::failure(result.error());
    }
    return core::Result<assets::Sha256Digest>::success(digest_of_bytes(serialize()));
}

core::Result<ConnectionPortHandoffReceipt> write_connection_handoff(
    const ConnectionPortGraph& graph,
    const std::filesystem::path& output_dir) {
    if (output_dir.empty()) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            detail::invalid_field("handoff output directory is empty"));
    }
    std::error_code ec;
    if (std::filesystem::exists(output_dir, ec)) {
        if (!std::filesystem::is_directory(output_dir, ec) ||
            !std::filesystem::is_empty(output_dir, ec)) {
            return core::Result<ConnectionPortHandoffReceipt>::failure(
                io_failure("handoff output directory already exists and is not empty"));
        }
    } else if (!std::filesystem::create_directories(output_dir, ec) || ec) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            io_failure("handoff output directory cannot be created: " +
                output_dir.string()));
    }

    // Fail closed before writing anything: the graph must satisfy every pure
    // structural/compatibility check, including acyclicity.
    if (auto result = graph.validate(); !result) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(result.error());
    }
    const std::string graph_text = graph.serialize();
    if (graph_text.size() > kMaxConnectionPortGraphBytes) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            detail::validation_error("connection port graph exceeds its byte bound"));
    }
    const std::string contracts_text = serialize_capability_contracts(graph);
    if (contracts_text.size() > kMaxConnectionPortHandoffPayloadBytes) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(
            detail::validation_error("capability contracts payload exceeds its byte bound"));
    }

    const auto graph_digest = digest_of_bytes(graph_text);
    const auto contracts_digest = digest_of_bytes(contracts_text);

    ConnectionPortHandoffReceipt receipt;
    receipt.family = std::string(kConnectionPortHandoffFamily);
    receipt.graph_digest = graph_digest;
    receipt.capability_contracts_digest = contracts_digest;
    receipt.port_count = graph.ports().size();
    receipt.edge_count = graph.edges().size();
    receipt.capability_contract_count = graph.ports().size();
    const std::string receipt_text = receipt.serialize();
    const auto receipt_digest = digest_of_bytes(receipt_text);

    HandoffManifest manifest;
    manifest.payloads = {
        ManifestEntry{std::string(kPortGraphFile), graph_digest, graph_text.size()},
        ManifestEntry{std::string(kContractsFile), contracts_digest, contracts_text.size()},
        ManifestEntry{std::string(kReceiptFile), receipt_digest, receipt_text.size()},
    };
    manifest.graph_digest = graph_digest;
    manifest.capability_contracts_digest = contracts_digest;
    manifest.port_count = receipt.port_count;
    manifest.edge_count = receipt.edge_count;
    manifest.capability_contract_count = receipt.capability_contract_count;
    manifest.package_bytes = graph_text.size() + contracts_text.size() + receipt_text.size();

    const std::string manifest_text = serialize_manifest(manifest);
    receipt.package_bytes = manifest.package_bytes;
    receipt.package_digest = digest_of_bytes(manifest_text);
    if (auto result = receipt.validate(); !result) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(result.error());
    }

    if (auto result = write_file(output_dir / kPortGraphFile, graph_text); !result) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(result.error());
    }
    if (auto result = write_file(output_dir / kContractsFile, contracts_text); !result) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(result.error());
    }
    if (auto result = write_file(output_dir / kReceiptFile, receipt_text); !result) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(result.error());
    }
    if (auto result = write_file(output_dir / kManifestFile, manifest_text); !result) {
        return core::Result<ConnectionPortHandoffReceipt>::failure(result.error());
    }
    return core::Result<ConnectionPortHandoffReceipt>::success(std::move(receipt));
}

core::Result<ConnectionPortAdmissionReceipt> inspect_connection_handoff(
    const std::filesystem::path& package_dir,
    const assets::Sha256Digest& expected_package_digest) {
    std::error_code ec;
    if (!std::filesystem::is_directory(package_dir, ec)) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(
            io_failure("handoff package directory does not exist: " + package_dir.string()));
    }

    const auto manifest_path = package_dir / kManifestFile;
    auto manifest_text = read_file(manifest_path, kMaxConnectionPortHandoffManifestBytes);
    if (!manifest_text) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(manifest_text.error());
    }
    const auto actual_package_digest = digest_of_bytes(manifest_text.value());
    if (actual_package_digest != expected_package_digest) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(tampered(
            "handoff package digest mismatch: expected " + expected_package_digest.hex() +
            " but the actual package digest is " + actual_package_digest.hex()));
    }
    auto manifest = parse_manifest(manifest_text.value());
    if (!manifest) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(manifest.error());
    }

    struct VerifiedPayload {
        ManifestEntry entry;
        std::string content;
    };
    std::vector<VerifiedPayload> verified;
    std::uint64_t package_bytes = 0U;
    verified.reserve(manifest.value().payloads.size());
    for (const auto& entry : manifest.value().payloads) {
        auto content = read_file(package_dir / entry.file, kMaxConnectionPortHandoffPayloadBytes);
        if (!content) {
            return core::Result<ConnectionPortAdmissionReceipt>::failure(content.error());
        }
        if (content.value().size() != entry.bytes) {
            return core::Result<ConnectionPortAdmissionReceipt>::failure(tampered(
                "handoff payload byte count does not match the manifest: " + entry.file));
        }
        if (digest_of_bytes(content.value()) != entry.digest) {
            return core::Result<ConnectionPortAdmissionReceipt>::failure(
                tampered("handoff payload digest does not match the manifest: " + entry.file));
        }
        package_bytes += entry.bytes;
        verified.push_back(VerifiedPayload{entry, std::move(content).value()});
    }
    if (package_bytes != manifest.value().package_bytes) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(
            manifest_error("handoff manifest package byte total does not match its payloads"));
    }

    // Re-run the pure checks on the decoded graph: validate() re-checks every
    // edge's compatibility evidence, endpoint contracts, duplicate endpoints,
    // and acyclicity from the received bytes alone.
    auto graph_text = std::find_if(verified.begin(), verified.end(), [](const auto& payload) {
        return payload.entry.file == kPortGraphFile;
    });
    auto graph = ConnectionPortGraph::deserialize(graph_text->content);
    if (!graph) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(
            graph.error().with_context("handoff port graph payload"));
    }
    if (auto result = graph.value().validate(); !result) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(
            result.error().with_context("handoff port graph payload"));
    }
    const auto decoded_graph_digest = digest_of_bytes(graph_text->content);
    if (decoded_graph_digest != manifest.value().graph_digest) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(
            tampered("handoff graph digest does not match the manifest source record"));
    }

    // The capability contracts payload must be exactly what the received
    // graph canonically derives to; nothing recorded is trusted.
    const auto derived_contracts = serialize_capability_contracts(graph.value());
    const auto derived_contracts_digest = digest_of_bytes(derived_contracts);
    if (derived_contracts_digest != manifest.value().capability_contracts_digest) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(tampered(
            "handoff capability contracts do not match the graph's canonical contracts"));
    }
    if (graph.value().ports().size() != manifest.value().port_count ||
        graph.value().edges().size() != manifest.value().edge_count ||
        graph.value().ports().size() != manifest.value().capability_contract_count) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(
            manifest_error("handoff manifest counts do not match the decoded graph"));
    }

    auto receipt_text = std::find_if(verified.begin(), verified.end(), [](const auto& payload) {
        return payload.entry.file == kReceiptFile;
    });
    auto stored_receipt =
        ConnectionPortHandoffReceipt::deserialize(receipt_text->content);
    if (!stored_receipt) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(
            stored_receipt.error().with_context("handoff receipt payload"));
    }
    const auto recomputed_receipt_digest =
        digest_of_bytes(receipt_text->content);
    if (stored_receipt.value().family != kConnectionPortHandoffFamily ||
        stored_receipt.value().package_digest != actual_package_digest ||
        stored_receipt.value().graph_digest != manifest.value().graph_digest ||
        stored_receipt.value().capability_contracts_digest !=
            manifest.value().capability_contracts_digest ||
        stored_receipt.value().port_count != manifest.value().port_count ||
        stored_receipt.value().edge_count != manifest.value().edge_count ||
        stored_receipt.value().capability_contract_count !=
            manifest.value().capability_contract_count ||
        stored_receipt.value().package_bytes != manifest.value().package_bytes) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(
            tampered("handoff receipt record does not bind the verified package"));
    }

    ConnectionPortAdmissionReceipt admission;
    admission.family = std::string(kConnectionPortHandoffFamily);
    admission.package_digest = actual_package_digest;
    admission.receipt_digest = recomputed_receipt_digest;
    admission.admitted = true;
    admission.port_count = manifest.value().port_count;
    admission.edge_count = manifest.value().edge_count;
    admission.capability_contract_count = manifest.value().capability_contract_count;
    admission.package_bytes = manifest.value().package_bytes;
    if (auto result = admission.validate(); !result) {
        return core::Result<ConnectionPortAdmissionReceipt>::failure(result.error());
    }
    return core::Result<ConnectionPortAdmissionReceipt>::success(std::move(admission));
}

} // namespace carto::connection
