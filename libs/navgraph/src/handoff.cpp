#include <carto/navgraph/handoff.hpp>

#include "detail.hpp"

#include <carto/core/filesystem.hpp>

#include <charconv>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string_view>
#include <system_error>

namespace carto::navgraph {
namespace {

constexpr std::string_view kManifestMagic = "CARTOGRAPHER_NAVIGATION_HANDOFF";
constexpr std::string_view kReceiptMagic = "CARTOGRAPHER_NAVIGATION_HANDOFF_RECEIPT";

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic io_error(std::string message) {
    return core::Diagnostic(core::ErrorCode::io_error, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

core::Diagnostic not_found(std::string message) {
    return core::Diagnostic(core::ErrorCode::not_found, std::move(message));
}

core::Diagnostic stale(std::string message) {
    return core::Diagnostic(core::ErrorCode::stale_data, std::move(message));
}

std::filesystem::path io_path(const std::filesystem::path& path) {
    std::error_code error;
    const auto native = core::native_io_path(path, error);
    return error ? path : native;
}

assets::Sha256Digest digest_bytes(std::string_view bytes) {
    return assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
}

// Fails closed on symlinks, missing files, oversize payloads, and read errors.
core::Result<std::string> read_bounded_file(
    const std::filesystem::path& path,
    std::uintmax_t maximum,
    std::string_view description) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(io_path(path), error);
    if (error) {
        return core::Result<std::string>::failure(io_error(
            std::string(description) + " cannot be inspected"));
    }
    if (!std::filesystem::is_regular_file(status)) {
        return core::Result<std::string>::failure(not_found(
            std::string(description) + " is missing or is not a regular file"));
    }
    const auto size = std::filesystem::file_size(io_path(path), error);
    if (error) {
        return core::Result<std::string>::failure(io_error(
            std::string(description) + " size cannot be read"));
    }
    if (size > maximum) {
        return core::Result<std::string>::failure(validation(
            std::string(description) + " exceeds its bounded size"));
    }
    std::ifstream input(io_path(path), std::ios::binary);
    if (!input) {
        return core::Result<std::string>::failure(io_error(
            std::string(description) + " cannot be opened"));
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (size > 0U &&
        !input.read(bytes.data(), static_cast<std::streamsize>(size))) {
        return core::Result<std::string>::failure(io_error(
            std::string(description) + " cannot be read completely"));
    }
    return core::Result<std::string>::success(std::move(bytes));
}

core::Result<void> write_file_bytes(
    const std::filesystem::path& path,
    std::string_view bytes,
    std::string_view description) {
    std::ofstream output(io_path(path), std::ios::binary | std::ios::trunc);
    if (!output) {
        return core::Result<void>::failure(io_error(
            std::string(description) + " cannot be created"));
    }
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.flush();
    if (!output) {
        return core::Result<void>::failure(io_error(
            std::string(description) + " cannot be written completely"));
    }
    return core::Result<void>::success();
}

bool parse_uint64_token(std::string_view token, std::uint64_t& value) {
    if (token.empty()) return false;
    const auto result = std::from_chars(token.data(), token.data() + token.size(), value);
    return result.ec == std::errc{} && result.ptr == token.data() + token.size();
}

struct ParsedManifest {
    std::uint32_t version = 0U;
    std::string family;
    std::string source_namespace;
    core::Revision source_revision;
    assets::Sha256Digest source_digest;
    std::string payload_name;
    assets::Sha256Digest payload_digest;
    std::uint64_t payload_bytes = 0U;
};

// Strict canonical-text parse: exact line structure, no trailing bytes. Any
// deviation fails closed instead of guessing.
core::Result<ParsedManifest> parse_manifest(std::string_view text) {
    std::istringstream input{std::string(text)};
    std::string version_line;
    if (!std::getline(input, version_line)) {
        return core::Result<ParsedManifest>::failure(validation(
            "navigation handoff manifest is empty"));
    }
    {
        std::istringstream header{version_line};
        std::string magic;
        std::uint64_t version = 0U;
        std::string extra;
        if (!(header >> magic >> version) || magic != kManifestMagic ||
            (header >> extra)) {
            return core::Result<ParsedManifest>::failure(validation(
                "navigation handoff manifest header is malformed"));
        }
        if (version != kNavigationHandoffSchemaVersion) {
            return core::Result<ParsedManifest>::failure(
                core::Diagnostic(core::ErrorCode::version_mismatch,
                    "navigation handoff manifest schema version is not supported"));
        }
    }

    ParsedManifest parsed;
    std::string line;

    const auto next_line = [&]() -> bool {
        return static_cast<bool>(std::getline(input, line));
    };
    const auto line_is = [&](std::string_view expected) {
        return line == expected;
    };

    if (!next_line() || !line_is("FAMILY " + std::string(kNavigationHandoffFamily))) {
        return core::Result<ParsedManifest>::failure(validation(
            "navigation handoff manifest family line is malformed"));
    }
    parsed.family = std::string(kNavigationHandoffFamily);

    if (!next_line() || line.rfind("SOURCE ", 0U) != 0U) {
        return core::Result<ParsedManifest>::failure(validation(
            "navigation handoff manifest source record is missing"));
    }
    {
        std::istringstream record{line};
        std::string token;
        std::string namespace_text;
        std::uint64_t revision = 0U;
        std::string digest_hex;
        std::string extra;
        if (!(record >> token >> std::quoted(namespace_text) >> revision >> digest_hex) ||
            token != "SOURCE" || (record >> extra) ||
            !detail::safe_text(namespace_text, 256U)) {
            return core::Result<ParsedManifest>::failure(validation(
                "navigation handoff manifest source record is malformed"));
        }
        const auto parsed_digest = assets::Sha256Digest::from_hex(digest_hex);
        if (!parsed_digest) {
            return core::Result<ParsedManifest>::failure(validation(
                "navigation handoff manifest source digest is malformed"));
        }
        parsed.source_namespace = std::move(namespace_text);
        parsed.source_revision = core::Revision{revision};
        parsed.source_digest = parsed_digest.value();
    }

    if (!next_line() || line.rfind("PAYLOAD ", 0U) != 0U) {
        return core::Result<ParsedManifest>::failure(validation(
            "navigation handoff manifest payload entry is missing"));
    }
    {
        std::istringstream record{line};
        std::string token;
        std::string payload_name;
        std::string digest_hex;
        std::uint64_t payload_bytes = 0U;
        std::string extra;
        if (!(record >> token >> payload_name >> digest_hex >> payload_bytes) ||
            token != "PAYLOAD" || (record >> extra) || payload_name.empty() ||
            payload_name.find('/') != std::string::npos ||
            payload_name.find('\\') != std::string::npos ||
            payload_name == "." || payload_name == "..") {
            return core::Result<ParsedManifest>::failure(validation(
                "navigation handoff manifest payload entry is malformed"));
        }
        const auto parsed_digest = assets::Sha256Digest::from_hex(digest_hex);
        if (!parsed_digest) {
            return core::Result<ParsedManifest>::failure(validation(
                "navigation handoff manifest payload digest is malformed"));
        }
        parsed.payload_name = std::move(payload_name);
        parsed.payload_digest = parsed_digest.value();
        parsed.payload_bytes = payload_bytes;
    }

    if (!next_line() || !line_is("END")) {
        return core::Result<ParsedManifest>::failure(validation(
            "navigation handoff manifest is missing its END record"));
    }
    if (next_line()) {
        return core::Result<ParsedManifest>::failure(validation(
            "navigation handoff manifest contains trailing unbound data"));
    }
    return core::Result<ParsedManifest>::success(std::move(parsed));
}

std::string manifest_text(
    const PreparedNavigationEnvelope& envelope,
    const assets::Sha256Digest& payload_digest,
    std::uint64_t payload_bytes) {
    std::ostringstream output;
    output << kManifestMagic << ' ' << kNavigationHandoffSchemaVersion << '\n';
    output << "FAMILY " << kNavigationHandoffFamily << '\n';
    output << "SOURCE " << std::quoted(envelope.source_namespace) << ' '
           << envelope.source_revision.value() << ' ' << envelope.source_digest.hex()
           << '\n';
    output << "PAYLOAD " << kNavigationHandoffEnvelopeName << ' ' << payload_digest.hex()
           << ' ' << payload_bytes << '\n';
    output << "END\n";
    return output.str();
}

bool counts_within_bounds(const NavigationHandoffReceipt& receipt) {
    const auto bounded = [](std::uint64_t count) {
        return count <= PreparedNavigationEnvelope::kMaxRecordsPerKind;
    };
    return bounded(receipt.region_count) && bounded(receipt.route_count) &&
        bounded(receipt.corridor_count) && bounded(receipt.access_point_count) &&
        bounded(receipt.anchor_count) && bounded(receipt.link_count) &&
        bounded(receipt.medium_transition_count) && bounded(receipt.agent_profile_count) &&
        bounded(receipt.area_binding_count) && bounded(receipt.path_binding_count) &&
        bounded(receipt.footprint_count);
}

void fill_counts(NavigationHandoffReceipt& receipt, const PreparedNavigationEnvelope& envelope) {
    receipt.region_count = envelope.regions.size();
    receipt.route_count = envelope.routes.size();
    receipt.corridor_count = envelope.corridors.size();
    receipt.access_point_count = envelope.access_points.size();
    receipt.anchor_count = envelope.anchors.size();
    receipt.link_count = envelope.links.size();
    receipt.medium_transition_count = envelope.medium_transitions.size();
    receipt.agent_profile_count = envelope.agent_profiles.size();
    receipt.area_binding_count = envelope.area_bindings.size();
    receipt.path_binding_count = envelope.path_bindings.size();
    receipt.footprint_count = envelope.footprints.size();
}

// Create-only package root: absent (create it) or an existing empty plain
// directory. Symlinks and non-empty directories fail closed.
core::Result<void> prepare_output_dir(const std::filesystem::path& output_dir) {
    if (output_dir.empty()) {
        return core::Result<void>::failure(invalid(
            "navigation handoff output directory is empty"));
    }
    std::error_code error;
    const auto status = std::filesystem::symlink_status(io_path(output_dir), error);
    if (!error) {
        if (!std::filesystem::is_directory(status)) {
            return core::Result<void>::failure(invalid(
                "navigation handoff output path exists and is not a directory"));
        }
        if (std::filesystem::is_symlink(status)) {
            return core::Result<void>::failure(invalid(
                "navigation handoff output path must not be a symlink"));
        }
        const auto begin = std::filesystem::directory_iterator(io_path(output_dir), error);
        if (error) {
            return core::Result<void>::failure(io_error(
                "navigation handoff output directory cannot be inspected"));
        }
        if (begin != std::filesystem::directory_iterator{}) {
            return core::Result<void>::failure(invalid(
                "navigation handoff output directory already exists and is not empty"));
        }
        return core::Result<void>::success();
    }
    if (error != std::errc::no_such_file_or_directory) {
        return core::Result<void>::failure(io_error(
            "navigation handoff output path cannot be inspected"));
    }
    if (!core::create_directories(io_path(output_dir), error) && error) {
        return core::Result<void>::failure(io_error(
            "navigation handoff output directory cannot be created"));
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<void> NavigationHandoffReceipt::validate() const {
    if (family != kNavigationHandoffFamily) {
        return core::Result<void>::failure(validation(
            "navigation handoff receipt family is invalid"));
    }
    if (package_digest.is_zero() || source_digest.is_zero() || envelope_digest.is_zero()) {
        return core::Result<void>::failure(validation(
            "navigation handoff receipt carries an unbound digest"));
    }
    if (!detail::safe_text(source_namespace, 256U)) {
        return core::Result<void>::failure(validation(
            "navigation handoff receipt source namespace is invalid"));
    }
    if (envelope_bytes == 0U ||
        envelope_bytes > PreparedNavigationEnvelope::kMaxSerializedBytes) {
        return core::Result<void>::failure(validation(
            "navigation handoff receipt envelope byte count is out of bounds"));
    }
    if (!counts_within_bounds(*this)) {
        return core::Result<void>::failure(validation(
            "navigation handoff receipt exceeds its bounded record capacity"));
    }
    const auto digest = canonical_digest();
    if (!digest) {
        return core::Result<void>::failure(digest.error());
    }
    if (digest.value() != receipt_digest) {
        return core::Result<void>::failure(validation(
            "navigation handoff receipt digest does not match its canonical text"));
    }
    return core::Result<void>::success();
}

std::string NavigationHandoffReceipt::serialize() const {
    std::ostringstream output;
    output << kReceiptMagic << ' ' << kNavigationHandoffSchemaVersion << '\n';
    output << "FAMILY " << family << '\n';
    output << "PACKAGE " << package_digest.hex() << '\n';
    output << "SOURCE " << std::quoted(source_namespace) << ' ' << source_revision.value()
           << ' ' << source_digest.hex() << '\n';
    output << "ENVELOPE " << envelope_digest.hex() << ' ' << envelope_bytes << '\n';
    output << "COUNTS " << region_count << ' ' << route_count << ' ' << corridor_count
           << ' ' << access_point_count << ' ' << anchor_count << ' ' << link_count << ' '
           << medium_transition_count << ' ' << agent_profile_count << ' '
           << area_binding_count << ' ' << path_binding_count << ' ' << footprint_count
           << '\n';
    output << "END\n";
    return output.str();
}

core::Result<assets::Sha256Digest> NavigationHandoffReceipt::canonical_digest() const {
    const std::string canonical = serialize();
    return core::Result<assets::Sha256Digest>::success(
        digest_bytes(canonical));
}

core::Result<void> NavigationAdmissionReceipt::validate() const {
    if (family != kNavigationHandoffFamily) {
        return core::Result<void>::failure(validation(
            "navigation admission receipt family is invalid"));
    }
    if (package_digest.is_zero()) {
        return core::Result<void>::failure(validation(
            "navigation admission receipt carries an unbound package digest"));
    }
    if (!admitted) {
        return core::Result<void>::failure(validation(
            "navigation admission receipt is not admitted"));
    }
    const auto digest = canonical_digest();
    if (!digest) {
        return core::Result<void>::failure(digest.error());
    }
    if (digest.value() != receipt_digest) {
        return core::Result<void>::failure(validation(
            "navigation admission receipt digest does not match its canonical text"));
    }
    return core::Result<void>::success();
}

std::string NavigationAdmissionReceipt::serialize() const {
    std::ostringstream output;
    output << kReceiptMagic << ' ' << kNavigationHandoffSchemaVersion << '\n';
    output << "FAMILY " << family << '\n';
    output << "PACKAGE " << package_digest.hex() << '\n';
    output << "ADMITTED 1\n";
    output << "END\n";
    return output.str();
}

core::Result<assets::Sha256Digest> NavigationAdmissionReceipt::canonical_digest() const {
    const std::string canonical = serialize();
    return core::Result<assets::Sha256Digest>::success(
        digest_bytes(canonical));
}

core::Result<NavigationHandoffReceipt> write_navigation_handoff(
    const PreparedNavigationEnvelope& envelope,
    const std::filesystem::path& output_dir) {
    if (auto result = envelope.validate(); !result) {
        return core::Result<NavigationHandoffReceipt>::failure(
            result.error().with_context("navigation handoff source envelope"));
    }
    const std::string envelope_text = envelope.serialize();
    if (envelope_text.empty() ||
        envelope_text.size() > PreparedNavigationEnvelope::kMaxSerializedBytes) {
        return core::Result<NavigationHandoffReceipt>::failure(validation(
            "navigation envelope serialization exceeds its bounded size"));
    }
    const auto envelope_digest = envelope.canonical_digest();
    if (!envelope_digest) {
        return core::Result<NavigationHandoffReceipt>::failure(envelope_digest.error());
    }

    if (auto prepared = prepare_output_dir(output_dir); !prepared) {
        return core::Result<NavigationHandoffReceipt>::failure(prepared.error());
    }

    const auto payload_path = output_dir / std::string(kNavigationHandoffEnvelopeName);
    if (auto written = write_file_bytes(payload_path, envelope_text, "navigation envelope");
        !written) {
        return core::Result<NavigationHandoffReceipt>::failure(written.error());
    }
    const std::string manifest =
        manifest_text(envelope, envelope_digest.value(),
            static_cast<std::uint64_t>(envelope_text.size()));
    const auto package_digest = digest_bytes(manifest);
    if (auto written = write_file_bytes(
                output_dir / std::string(kNavigationHandoffManifestName), manifest,
                "navigation handoff manifest");
        !written) {
        return core::Result<NavigationHandoffReceipt>::failure(written.error());
    }

    NavigationHandoffReceipt receipt;
    receipt.package_digest = package_digest;
    receipt.source_namespace = envelope.source_namespace;
    receipt.source_revision = envelope.source_revision;
    receipt.source_digest = envelope.source_digest;
    receipt.envelope_digest = envelope_digest.value();
    receipt.envelope_bytes = static_cast<std::uint64_t>(envelope_text.size());
    fill_counts(receipt, envelope);
    const auto receipt_digest = receipt.canonical_digest();
    if (!receipt_digest) {
        return core::Result<NavigationHandoffReceipt>::failure(receipt_digest.error());
    }
    receipt.receipt_digest = receipt_digest.value();
    if (auto result = receipt.validate(); !result) {
        return core::Result<NavigationHandoffReceipt>::failure(result.error());
    }
    return core::Result<NavigationHandoffReceipt>::success(std::move(receipt));
}

core::Result<NavigationAdmissionReceipt> inspect_navigation_handoff(
    const std::filesystem::path& package_dir,
    const assets::Sha256Digest& expected_package_digest) {
    if (expected_package_digest.is_zero()) {
        return core::Result<NavigationAdmissionReceipt>::failure(invalid(
            "navigation handoff inspection requires a non-zero expected package digest"));
    }
    if (package_dir.empty()) {
        return core::Result<NavigationAdmissionReceipt>::failure(invalid(
            "navigation handoff package directory is empty"));
    }
    std::error_code error;
    const auto dir_status = std::filesystem::symlink_status(io_path(package_dir), error);
    if (error || !std::filesystem::is_directory(dir_status)) {
        return core::Result<NavigationAdmissionReceipt>::failure(not_found(
            "navigation handoff package directory is missing"));
    }
    if (std::filesystem::is_symlink(dir_status)) {
        return core::Result<NavigationAdmissionReceipt>::failure(invalid(
            "navigation handoff package directory must not be a symlink"));
    }

    const auto manifest_path = package_dir / std::string(kNavigationHandoffManifestName);
    const auto manifest_bytes = read_bounded_file(
        manifest_path, kMaxNavigationHandoffManifestBytes, "navigation handoff manifest");
    if (!manifest_bytes) {
        return core::Result<NavigationAdmissionReceipt>::failure(manifest_bytes.error());
    }
    const auto actual_package_digest = digest_bytes(manifest_bytes.value());
    if (actual_package_digest != expected_package_digest) {
        return core::Result<NavigationAdmissionReceipt>::failure(
            stale("navigation handoff package digest does not match the receiver basis")
                .with_context("expected package digest " + expected_package_digest.hex())
                .with_context("actual package digest " + actual_package_digest.hex()));
    }
    const auto parsed = parse_manifest(manifest_bytes.value());
    if (!parsed) {
        return core::Result<NavigationAdmissionReceipt>::failure(parsed.error());
    }

    const auto payload_path = package_dir / parsed.value().payload_name;
    const auto payload_bytes = read_bounded_file(
        payload_path, PreparedNavigationEnvelope::kMaxSerializedBytes,
        "navigation handoff envelope payload");
    if (!payload_bytes) {
        return core::Result<NavigationAdmissionReceipt>::failure(payload_bytes.error());
    }
    if (payload_bytes.value().size() != parsed.value().payload_bytes) {
        return core::Result<NavigationAdmissionReceipt>::failure(stale(
            "navigation handoff envelope payload byte count does not match the manifest"));
    }
    if (digest_bytes(payload_bytes.value()) != parsed.value().payload_digest) {
        return core::Result<NavigationAdmissionReceipt>::failure(stale(
            "navigation handoff envelope payload digest does not match the manifest"));
    }

    auto envelope = PreparedNavigationEnvelope::deserialize(payload_bytes.value());
    if (!envelope) {
        return core::Result<NavigationAdmissionReceipt>::failure(
            envelope.error().with_context("navigation handoff envelope payload"));
    }
    // Canonicalization drift fails closed: the package binds the exact bytes.
    if (envelope.value().serialize() != payload_bytes.value()) {
        return core::Result<NavigationAdmissionReceipt>::failure(stale(
            "navigation handoff envelope payload is not in canonical form"));
    }
    if (envelope.value().source_namespace != parsed.value().source_namespace ||
        envelope.value().source_revision != parsed.value().source_revision ||
        envelope.value().source_digest != parsed.value().source_digest) {
        return core::Result<NavigationAdmissionReceipt>::failure(stale(
            "navigation handoff manifest source binding disagrees with the envelope"));
    }
    const auto envelope_digest = envelope.value().canonical_digest();
    if (!envelope_digest || envelope_digest.value() != parsed.value().payload_digest) {
        return core::Result<NavigationAdmissionReceipt>::failure(stale(
            "navigation handoff envelope digest does not match the manifest payload entry"));
    }

    NavigationAdmissionReceipt receipt;
    receipt.package_digest = actual_package_digest;
    const auto receipt_digest = receipt.canonical_digest();
    if (!receipt_digest) {
        return core::Result<NavigationAdmissionReceipt>::failure(receipt_digest.error());
    }
    receipt.receipt_digest = receipt_digest.value();
    if (auto result = receipt.validate(); !result) {
        return core::Result<NavigationAdmissionReceipt>::failure(result.error());
    }
    return core::Result<NavigationAdmissionReceipt>::success(std::move(receipt));
}

} // namespace carto::navgraph
