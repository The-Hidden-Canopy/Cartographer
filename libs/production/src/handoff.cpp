#include <carto/production/handoff.hpp>

#include "prepared_limits.hpp"

#include <carto/core/filesystem.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>

#ifdef _WIN32
#    define NOMINMAX
#    include <windows.h>
#endif

namespace carto::production {
namespace {

constexpr std::string_view kManifestMagic = "CARTOGRAPHER_PREPARED_HANDOFF";
constexpr std::string_view kManifestFileName = "manifest.prepared-scene.txt";
constexpr std::string_view kEnvelopeFileName = "manifest.carto-prepared";
constexpr std::string_view kHandoffReceiptMagic = "CARTOGRAPHER_PREPARED_HANDOFF_RECEIPT";
constexpr std::string_view kAdmissionReceiptMagic = "CARTOGRAPHER_ADMISSION_RECEIPT";
constexpr std::size_t kMaxProfileIdentityBytes = 1024U;

// Resolve only for filesystem calls; callers retain their logical paths.
std::filesystem::path io_path(const std::filesystem::path& path) {
    std::error_code error;
    const auto native = core::native_io_path(path, error);
    return error ? path : native;
}

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic io_error(std::string message) {
    return core::Diagnostic(core::ErrorCode::io_error, std::move(message));
}

core::Diagnostic stale(std::string message) {
    return core::Diagnostic(core::ErrorCode::stale_data, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

assets::Sha256Digest digest_text(std::string_view text) {
    return assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

core::Result<void> reject_symlink(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(io_path(path), error);
    if (error &&
        error.default_error_condition() !=
            std::make_error_condition(std::errc::no_such_file_or_directory)) {
        return core::Result<void>::failure(io_error(
            "unable to inspect prepared handoff path"));
    }
    if (!error && std::filesystem::is_symlink(status)) {
        return core::Result<void>::failure(validation(
            "prepared handoff paths cannot be symbolic links"));
    }
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(io_path(path).wstring().c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD failure = GetLastError();
        if (failure != ERROR_FILE_NOT_FOUND && failure != ERROR_PATH_NOT_FOUND) {
            return core::Result<void>::failure(io_error(
                "unable to inspect prepared handoff path attributes"));
        }
    } else if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U) {
        return core::Result<void>::failure(validation(
            "prepared handoff paths cannot traverse reparse points"));
    }
#endif
    return core::Result<void>::success();
}

core::Result<void> reject_link_chain(const std::filesystem::path& path) {
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error).lexically_normal();
    if (error) {
        return core::Result<void>::failure(io_error(
            "unable to resolve prepared handoff path"));
    }

    auto cursor = absolute.root_path();
    if (!cursor.empty()) {
        if (auto result = reject_symlink(cursor); !result) return result;
    }
    for (const auto& component : absolute.relative_path()) {
        if (component.empty() || component == ".") continue;
        if (component == "..") {
            return core::Result<void>::failure(validation(
                "prepared handoff paths cannot traverse a parent component"));
        }
        cursor /= component;
        if (auto result = reject_symlink(cursor); !result) return result;
    }
    return core::Result<void>::success();
}

core::Result<std::vector<std::uint8_t>> read_bounded_bytes(
    const std::filesystem::path& path,
    std::uintmax_t maximum,
    std::string_view label) {
    if (auto result = reject_link_chain(path); !result) {
        return core::Result<std::vector<std::uint8_t>>::failure(result.error());
    }
    std::error_code error;
    const bool regular_file = std::filesystem::is_regular_file(io_path(path), error);
    if (error) {
        return core::Result<std::vector<std::uint8_t>>::failure(io_error(
            std::string(label) + " status query failed: " + error.message()));
    }
    if (!regular_file) {
        return core::Result<std::vector<std::uint8_t>>::failure(io_error(
            std::string(label) + " is missing or not a regular file"));
    }
    const auto size = std::filesystem::file_size(io_path(path), error);
    if (error || size > maximum || size > std::numeric_limits<std::size_t>::max()) {
        return core::Result<std::vector<std::uint8_t>>::failure(validation(
            std::string(label) + " exceeds its bounded size"));
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    std::ifstream input(io_path(path), std::ios::binary);
    if (!input) {
        return core::Result<std::vector<std::uint8_t>>::failure(io_error(
            "unable to open " + std::string(label)));
    }
    if (!bytes.empty()) {
        input.read(
            reinterpret_cast<char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }
    if (input.gcount() != static_cast<std::streamsize>(bytes.size()) ||
        (!input.good() && !input.eof())) {
        return core::Result<std::vector<std::uint8_t>>::failure(io_error(
            "unable to read complete " + std::string(label)));
    }
    return core::Result<std::vector<std::uint8_t>>::success(std::move(bytes));
}

core::Result<void> write_bytes(
    const std::filesystem::path& path,
    std::span<const std::uint8_t> bytes,
    std::string_view label) {
    if (path.empty() || path.filename().empty()) {
        return core::Result<void>::failure(invalid(
            std::string(label) + " path must name a file"));
    }
    if (auto result = reject_link_chain(path.parent_path()); !result) return result;
    std::error_code error;
    core::create_directories(io_path(path.parent_path()), error);
    if (error) {
        return core::Result<void>::failure(io_error(
            "unable to create " + std::string(label) + " parent"));
    }
    if (auto result = reject_link_chain(path.parent_path()); !result) return result;
    if (auto result = reject_link_chain(path); !result) return result;
    if (std::filesystem::exists(io_path(path), error) || error) {
        return core::Result<void>::failure(validation(
            std::string(label) + " refuses to overwrite an existing path"));
    }
    std::ofstream output(io_path(path), std::ios::binary | std::ios::trunc);
    if (!output) {
        return core::Result<void>::failure(io_error(
            "unable to create " + std::string(label)));
    }
    if (!bytes.empty()) {
        output.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }
    output.flush();
    output.close();
    if (!output) {
        return core::Result<void>::failure(io_error(
            "unable to durably write " + std::string(label)));
    }
    return core::Result<void>::success();
}

core::Result<void> write_text(
    const std::filesystem::path& path,
    std::string_view text,
    std::string_view label) {
    return write_bytes(path, std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, label);
}

bool safe_relative_path(const std::string& relative) {
    if (relative.empty() || relative == std::string{kManifestFileName}) {
        return false;
    }
    const std::filesystem::path path(relative);
    if (path.is_absolute() || path.empty() || path.filename().empty()) {
        return false;
    }
    for (const auto& component : path) {
        if (component == "..") return false;
    }
    return true;
}

struct ParsedPayload {
    std::string path;
    assets::Sha256Digest digest;
    std::uintmax_t bytes = 0U;
};

struct ParsedManifest {
    assets::Sha256Digest prepared_scene_digest;
    assets::Sha256Digest dependency_closure_digest;
    assets::Sha256Digest source_digest;
    std::string profile_identity;
    assets::Sha256Digest profile_digest;
    std::vector<ParsedPayload> payloads;
};

core::Result<assets::Sha256Digest> parse_digest_token(
    std::istringstream& input,
    std::string_view label) {
    std::string encoded;
    if (!(input >> encoded)) {
        return core::Result<assets::Sha256Digest>::failure(validation(
            "prepared handoff manifest is missing its " + std::string(label) +
            " digest"));
    }
    const auto digest = assets::Sha256Digest::from_hex(encoded);
    if (!digest || digest.value().is_zero()) {
        return core::Result<assets::Sha256Digest>::failure(validation(
            "prepared handoff manifest carries an invalid " + std::string(label) +
            " digest"));
    }
    return core::Result<assets::Sha256Digest>::success(digest.value());
}

core::Result<ParsedManifest> parse_manifest(std::string_view text) {
    std::istringstream input{std::string(text)};
    std::string magic;
    std::uint32_t version = 0U;
    if (!(input >> magic >> version) || magic != kManifestMagic ||
        version != kPreparedHandoffManifestVersion) {
        return core::Result<ParsedManifest>::failure(validation(
            "prepared handoff manifest header is missing or unsupported"));
    }

    ParsedManifest manifest;
    bool have_scene = false;
    bool have_closure = false;
    bool have_source = false;
    bool have_profile = false;
    std::uintmax_t total_payload_bytes = 0U;
    std::string previous_path;
    while (true) {
        std::string keyword;
        if (!(input >> keyword)) {
            return core::Result<ParsedManifest>::failure(validation(
                "prepared handoff manifest ends before its END record"));
        }
        if (keyword == "END") {
            break;
        }
        if (keyword == "PREPARED_SCENE") {
            if (have_scene) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff manifest repeats its prepared-scene record"));
            }
            const auto digest = parse_digest_token(input, "prepared-scene");
            if (!digest) return core::Result<ParsedManifest>::failure(digest.error());
            manifest.prepared_scene_digest = digest.value();
            have_scene = true;
        } else if (keyword == "DEPENDENCY_CLOSURE") {
            if (have_closure) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff manifest repeats its dependency-closure record"));
            }
            const auto digest = parse_digest_token(input, "dependency-closure");
            if (!digest) return core::Result<ParsedManifest>::failure(digest.error());
            manifest.dependency_closure_digest = digest.value();
            have_closure = true;
        } else if (keyword == "SOURCE_DIGEST") {
            if (have_source) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff manifest repeats its source record"));
            }
            const auto digest = parse_digest_token(input, "source");
            if (!digest) return core::Result<ParsedManifest>::failure(digest.error());
            manifest.source_digest = digest.value();
            have_source = true;
        } else if (keyword == "PROFILE") {
            if (have_profile) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff manifest repeats its profile record"));
            }
            std::string encoded_digest;
            if (!(input >> std::quoted(manifest.profile_identity) >> encoded_digest) ||
                manifest.profile_identity.empty() ||
                manifest.profile_identity.size() > kMaxProfileIdentityBytes) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff manifest carries an invalid profile identity"));
            }
            const auto digest = assets::Sha256Digest::from_hex(encoded_digest);
            if (!digest || digest.value().is_zero()) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff manifest carries an invalid profile digest"));
            }
            manifest.profile_digest = digest.value();
            have_profile = true;
        } else if (keyword == "PAYLOAD") {
            ParsedPayload payload;
            std::string encoded_digest;
            if (!(input >> std::quoted(payload.path) >> encoded_digest >> payload.bytes)) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff manifest carries a malformed payload record"));
            }
            if (manifest.payloads.size() >= kMaxPreparedHandoffPayloadFiles) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff manifest exceeds its payload file bound"));
            }
            if (!safe_relative_path(payload.path)) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff manifest carries an unsafe payload path"));
            }
            if (payload.path <= previous_path) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff payload records must be sorted and unique"));
            }
            previous_path = payload.path;
            if (payload.bytes > kMaxPreparedProductBytes) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff payload exceeds its bounded size"));
            }
            if (total_payload_bytes > kMaxPreparedRevisionBytes - payload.bytes) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff payloads exceed their aggregate byte bound"));
            }
            total_payload_bytes += payload.bytes;
            const auto digest = assets::Sha256Digest::from_hex(encoded_digest);
            if (!digest || digest.value().is_zero()) {
                return core::Result<ParsedManifest>::failure(validation(
                    "prepared handoff manifest carries an invalid payload digest"));
            }
            payload.digest = digest.value();
            manifest.payloads.push_back(std::move(payload));
        } else {
            return core::Result<ParsedManifest>::failure(validation(
                "prepared handoff manifest contains an unknown record"));
        }
    }
    std::string trailing;
    if (input >> trailing) {
        return core::Result<ParsedManifest>::failure(validation(
            "prepared handoff manifest contains trailing data"));
    }
    if (!have_scene || !have_closure || !have_source || !have_profile ||
        manifest.payloads.empty()) {
        return core::Result<ParsedManifest>::failure(validation(
            "prepared handoff manifest is missing a mandatory record"));
    }
    return core::Result<ParsedManifest>::success(std::move(manifest));
}

std::string build_manifest_text(
    const assets::Sha256Digest& prepared_scene_digest,
    const assets::Sha256Digest& dependency_closure_digest,
    const PreparedSceneEnvelope& envelope,
    const std::map<std::string, std::pair<assets::Sha256Digest, std::uintmax_t>>&
        payloads) {
    std::ostringstream output;
    output << kManifestMagic << ' ' << kPreparedHandoffManifestVersion << '\n';
    output << "PREPARED_SCENE " << prepared_scene_digest.hex() << '\n';
    output << "DEPENDENCY_CLOSURE " << dependency_closure_digest.hex() << '\n';
    output << "SOURCE_DIGEST " << envelope.source_digest.hex() << '\n';
    output << "PROFILE " << std::quoted(envelope.profile_identity) << ' '
           << envelope.profile_digest.hex() << '\n';
    for (const auto& [path, digest_bytes] : payloads) {
        output << "PAYLOAD " << std::quoted(path) << ' ' << digest_bytes.first.hex()
               << ' ' << digest_bytes.second << '\n';
    }
    output << "END\n";
    return output.str();
}

// Verifies one on-disk package against the receiver's declared expectation.
// Shared by inspect and by the writer's post-write self-check.
core::Result<AdmissionReceipt> verify_package(
    const std::filesystem::path& package_dir,
    const assets::Sha256Digest& expected_package_digest) {
    if (package_dir.empty() || package_dir.filename().empty()) {
        return core::Result<AdmissionReceipt>::failure(invalid(
            "prepared handoff package directory must name a directory"));
    }
    if (expected_package_digest.is_zero()) {
        return core::Result<AdmissionReceipt>::failure(invalid(
            "expected prepared handoff package digest must not be zero"));
    }
    if (auto result = reject_link_chain(package_dir); !result) {
        return core::Result<AdmissionReceipt>::failure(result.error());
    }
    std::error_code error;
    if (!std::filesystem::is_directory(io_path(package_dir), error) || error) {
        return core::Result<AdmissionReceipt>::failure(io_error(
            "prepared handoff package directory is unavailable"));
    }

    const auto manifest_path = package_dir / std::string{kManifestFileName};
    const auto manifest_bytes = read_bounded_bytes(
        manifest_path, kMaxPreparedHandoffManifestBytes, "prepared handoff manifest");
    if (!manifest_bytes) {
        return core::Result<AdmissionReceipt>::failure(manifest_bytes.error());
    }
    const std::string manifest_text(
        manifest_bytes.value().begin(), manifest_bytes.value().end());
    const auto actual_package_digest = digest_text(manifest_text);
    if (actual_package_digest != expected_package_digest) {
        return core::Result<AdmissionReceipt>::failure(stale(
            "prepared handoff package digest mismatch: expected " +
            expected_package_digest.hex() + " but actual is " +
            actual_package_digest.hex()));
    }

    const auto parsed = parse_manifest(manifest_text);
    if (!parsed) {
        return core::Result<AdmissionReceipt>::failure(
            parsed.error().with_context("prepared handoff package " +
                actual_package_digest.hex()));
    }
    const auto& manifest = parsed.value();

    // The published envelope manifest is itself a payload entry; re-deriving
    // the basis from its bytes refuses any manifest-level tamper that kept
    // the outer text self-consistent.
    const auto envelope_entry = std::find_if(manifest.payloads.begin(),
        manifest.payloads.end(), [](const ParsedPayload& payload) {
            return payload.path == std::string{kEnvelopeFileName};
        });
    if (envelope_entry == manifest.payloads.end()) {
        return core::Result<AdmissionReceipt>::failure(validation(
            "prepared handoff package does not carry its envelope manifest"));
    }
    const auto envelope_bytes = read_bounded_bytes(
        package_dir / std::string{kEnvelopeFileName}, kMaxPreparedSceneBytes,
        "prepared handoff envelope");
    if (!envelope_bytes) {
        return core::Result<AdmissionReceipt>::failure(envelope_bytes.error());
    }
    const std::string envelope_text(
        envelope_bytes.value().begin(), envelope_bytes.value().end());
    const auto envelope = PreparedSceneEnvelope::deserialize(envelope_text);
    if (!envelope) {
        return core::Result<AdmissionReceipt>::failure(
            envelope.error().with_context("prepared handoff envelope"));
    }
    const auto envelope_digest = envelope.value().canonical_digest();
    if (!envelope_digest || envelope_digest.value() != manifest.prepared_scene_digest) {
        return core::Result<AdmissionReceipt>::failure(validation(
            "prepared handoff envelope digest does not match its manifest record"));
    }
    const auto closure_digest = prepared_dependency_closure_digest(envelope.value());
    if (!closure_digest || closure_digest.value() != manifest.dependency_closure_digest) {
        return core::Result<AdmissionReceipt>::failure(validation(
            "prepared handoff dependency closure does not match its manifest record"));
    }
    if (envelope.value().source_digest != manifest.source_digest ||
        envelope.value().profile_digest != manifest.profile_digest ||
        envelope.value().profile_identity != manifest.profile_identity) {
        return core::Result<AdmissionReceipt>::failure(validation(
            "prepared handoff source basis does not match its manifest records"));
    }
    if (manifest.payloads.size() != envelope.value().products.size() + 1U) {
        return core::Result<AdmissionReceipt>::failure(validation(
            "prepared handoff payload set does not match the envelope products"));
    }
    for (const auto& product : envelope.value().products) {
        const auto entry = std::find_if(manifest.payloads.begin(),
            manifest.payloads.end(), [&product](const ParsedPayload& payload) {
                return payload.path == product.relative_path;
            });
        if (entry == manifest.payloads.end() || entry->digest != product.content_digest) {
            return core::Result<AdmissionReceipt>::failure(validation(
                "prepared handoff payload digests do not bind the envelope products"));
        }
    }

    // Every declared payload exists with its declared size and digest.
    std::set<std::string> expected_files{std::string{kManifestFileName}};
    std::set<std::string> expected_directories;
    for (const auto& payload : manifest.payloads) {
        const auto bytes = read_bounded_bytes(
            package_dir / std::filesystem::path(payload.path),
            kMaxPreparedProductBytes, "prepared handoff payload");
        if (!bytes) {
            return core::Result<AdmissionReceipt>::failure(
                bytes.error().with_context(payload.path));
        }
        if (bytes.value().size() != payload.bytes) {
            return core::Result<AdmissionReceipt>::failure(validation(
                "prepared handoff payload size does not match its manifest record"));
        }
        if (assets::sha256(bytes.value()) != payload.digest) {
            return core::Result<AdmissionReceipt>::failure(validation(
                "prepared handoff payload digest does not match its manifest record"));
        }
        expected_files.insert(payload.path);
        auto parent = std::filesystem::path(payload.path).parent_path();
        while (!parent.empty()) {
            expected_directories.insert(parent.generic_string());
            parent = parent.parent_path();
        }
    }

    // No undeclared files or directories may hide inside the package.
    std::filesystem::recursive_directory_iterator cursor(
        io_path(package_dir), std::filesystem::directory_options::none, error);
    const std::filesystem::recursive_directory_iterator end;
    if (error) {
        return core::Result<AdmissionReceipt>::failure(io_error(
            "unable to enumerate prepared handoff package"));
    }
    auto remaining_files = expected_files;
    while (cursor != end) {
        const auto entry_path = cursor->path();
        if (auto result = reject_symlink(entry_path); !result) {
            return core::Result<AdmissionReceipt>::failure(result.error());
        }
        const auto status = cursor->symlink_status(error);
        if (error) {
            return core::Result<AdmissionReceipt>::failure(io_error(
                "unable to inspect prepared handoff package entry"));
        }
        const auto relative =
            entry_path.lexically_relative(io_path(package_dir)).generic_string();
        if (relative.empty()) {
            return core::Result<AdmissionReceipt>::failure(io_error(
                "unable to resolve prepared handoff package entry"));
        }
        if (std::filesystem::is_directory(status)) {
            if (!expected_directories.contains(relative)) {
                return core::Result<AdmissionReceipt>::failure(validation(
                    "prepared handoff package contains an undeclared directory"));
            }
        } else if (!std::filesystem::is_regular_file(status) ||
                   remaining_files.erase(relative) != 1U) {
            return core::Result<AdmissionReceipt>::failure(validation(
                "prepared handoff package contains an undeclared or invalid file"));
        }
        cursor.increment(error);
        if (error) {
            return core::Result<AdmissionReceipt>::failure(io_error(
                "unable to enumerate complete prepared handoff package"));
        }
    }
    if (!remaining_files.empty()) {
        return core::Result<AdmissionReceipt>::failure(validation(
            "prepared handoff package is missing a declared file"));
    }

    AdmissionReceipt receipt;
    receipt.family = std::string{kPreparedHandoffFamily};
    receipt.package_digest = actual_package_digest;
    receipt.receipt_digest = digest_text(receipt.serialize());
    if (auto result = receipt.validate(); !result) {
        return core::Result<AdmissionReceipt>::failure(result.error());
    }
    return core::Result<AdmissionReceipt>::success(std::move(receipt));
}

} // namespace

core::Result<void> PreparedHandoffReceipt::validate() const {
    if (package_digest.is_zero() || prepared_scene_digest.is_zero() ||
        dependency_closure_digest.is_zero() || source_digest.is_zero() ||
        profile_digest.is_zero()) {
        return core::Result<void>::failure(validation(
            "prepared handoff receipt carries a zero digest"));
    }
    if (profile_identity.empty() || profile_identity.size() > kMaxProfileIdentityBytes) {
        return core::Result<void>::failure(validation(
            "prepared handoff receipt carries an invalid profile identity"));
    }
    if (payload_count == 0U || payload_count > kMaxPreparedHandoffPayloadFiles) {
        return core::Result<void>::failure(validation(
            "prepared handoff receipt payload count exceeds its bound"));
    }
    if (payload_bytes == 0U || payload_bytes > kMaxPreparedRevisionBytes) {
        return core::Result<void>::failure(validation(
            "prepared handoff receipt payload bytes exceed their bound"));
    }
    return core::Result<void>::success();
}

std::string PreparedHandoffReceipt::serialize() const {
    std::ostringstream output;
    output << kHandoffReceiptMagic << " 1\n";
    output << "FAMILY " << kPreparedHandoffFamily << '\n';
    output << "PACKAGE_DIGEST " << package_digest.hex() << '\n';
    output << "PREPARED_SCENE_DIGEST " << prepared_scene_digest.hex() << '\n';
    output << "DEPENDENCY_CLOSURE_DIGEST " << dependency_closure_digest.hex() << '\n';
    output << "SOURCE_DIGEST " << source_digest.hex() << '\n';
    output << "PROFILE_DIGEST " << profile_digest.hex() << '\n';
    output << "PROFILE_IDENTITY " << std::quoted(profile_identity) << '\n';
    output << "PAYLOAD_COUNT " << payload_count << '\n';
    output << "PAYLOAD_BYTES " << payload_bytes << '\n';
    output << "END\n";
    return output.str();
}

core::Result<assets::Sha256Digest> PreparedHandoffReceipt::canonical_digest() const {
    if (auto result = validate(); !result) {
        return core::Result<assets::Sha256Digest>::failure(result.error());
    }
    return core::Result<assets::Sha256Digest>::success(digest_text(serialize()));
}

core::Result<void> AdmissionReceipt::validate() const {
    if (family.empty() || family.size() > 256U) {
        return core::Result<void>::failure(validation(
            "admission receipt carries an invalid family name"));
    }
    if (package_digest.is_zero() || receipt_digest.is_zero()) {
        return core::Result<void>::failure(validation(
            "admission receipt carries a zero digest"));
    }
    if (!admitted) {
        return core::Result<void>::failure(validation(
            "admission receipt cannot record a refusal"));
    }
    return core::Result<void>::success();
}

std::string AdmissionReceipt::serialize() const {
    std::ostringstream output;
    output << kAdmissionReceiptMagic << " 1\n";
    output << "FAMILY " << std::quoted(family) << '\n';
    output << "PACKAGE_DIGEST " << package_digest.hex() << '\n';
    output << "ADMITTED " << (admitted ? 1U : 0U) << '\n';
    output << "END\n";
    return output.str();
}

core::Result<assets::Sha256Digest> AdmissionReceipt::canonical_digest() const {
    if (auto result = validate(); !result) {
        return core::Result<assets::Sha256Digest>::failure(result.error());
    }
    return core::Result<assets::Sha256Digest>::success(digest_text(serialize()));
}

core::Result<PreparedHandoffReceipt> write_prepared_handoff(
    const SelectedPreparedScene& selected,
    const std::filesystem::path& output_dir) {
    const auto& envelope = selected.envelope;
    if (auto result = envelope.validate(); !result) {
        return core::Result<PreparedHandoffReceipt>::failure(result.error());
    }
    const auto scene_digest = envelope.canonical_digest();
    if (!scene_digest || scene_digest.value() != selected.prepared_scene_digest) {
        return core::Result<PreparedHandoffReceipt>::failure(validation(
            "selected prepared scene digest does not match its envelope"));
    }
    const auto closure_digest = prepared_dependency_closure_digest(envelope);
    if (!closure_digest) {
        return core::Result<PreparedHandoffReceipt>::failure(closure_digest.error());
    }
    if (output_dir.empty() || output_dir.filename().empty()) {
        return core::Result<PreparedHandoffReceipt>::failure(invalid(
            "prepared handoff output directory must name a directory"));
    }
    if (auto result = reject_link_chain(output_dir); !result) {
        return core::Result<PreparedHandoffReceipt>::failure(result.error());
    }
    std::error_code error;
    if (std::filesystem::exists(io_path(output_dir), error) || error) {
        if (error) {
            return core::Result<PreparedHandoffReceipt>::failure(io_error(
                "unable to inspect prepared handoff output directory"));
        }
        if (!std::filesystem::is_directory(io_path(output_dir), error) || error) {
            return core::Result<PreparedHandoffReceipt>::failure(validation(
                "prepared handoff output path exists and is not a directory"));
        }
        const std::filesystem::directory_iterator first(io_path(output_dir), error);
        if (error) {
            return core::Result<PreparedHandoffReceipt>::failure(io_error(
                "unable to enumerate prepared handoff output directory"));
        }
        if (first != std::filesystem::directory_iterator{}) {
            return core::Result<PreparedHandoffReceipt>::failure(validation(
                "prepared handoff output is create-only and refuses an existing "
                "non-empty directory"));
        }
    }
    core::create_directories(io_path(output_dir), error);
    if (error) {
        return core::Result<PreparedHandoffReceipt>::failure(io_error(
            "unable to create prepared handoff output directory"));
    }
    if (auto result = reject_link_chain(output_dir); !result) {
        return core::Result<PreparedHandoffReceipt>::failure(result.error());
    }

    // The payload is exactly the published envelope manifest plus every
    // published product, copied only after each byte set re-verifies against
    // the envelope it is bound to.
    std::map<std::string, std::pair<assets::Sha256Digest, std::uintmax_t>> payloads;
    std::uintmax_t total_payload_bytes = 0U;
    const auto stage_payload = [&](const std::string& relative, const auto& bytes,
                                   const assets::Sha256Digest& expected) ->
            core::Result<void> {
        if (!safe_relative_path(relative) ||
            !payloads.emplace(relative,
                std::make_pair(expected, bytes.size())).second) {
            return core::Result<void>::failure(validation(
                "prepared handoff payload paths must be unique and safe"));
        }
        if (total_payload_bytes > kMaxPreparedRevisionBytes - bytes.size()) {
            return core::Result<void>::failure(validation(
                "prepared handoff payloads exceed their aggregate byte bound"));
        }
        total_payload_bytes += bytes.size();
        return write_bytes(
            output_dir / std::filesystem::path(relative), bytes, "prepared handoff payload");
    };

    const auto envelope_bytes = read_bounded_bytes(
        selected.revision_path / std::string{kEnvelopeFileName},
        kMaxPreparedSceneBytes, "published prepared envelope");
    if (!envelope_bytes) {
        return core::Result<PreparedHandoffReceipt>::failure(envelope_bytes.error());
    }
    const std::string envelope_text(
        envelope_bytes.value().begin(), envelope_bytes.value().end());
    if (envelope_text != envelope.serialize()) {
        return core::Result<PreparedHandoffReceipt>::failure(validation(
            "published prepared envelope bytes drifted from the selected manifest"));
    }
    if (auto result = stage_payload(
            std::string{kEnvelopeFileName}, envelope_bytes.value(), scene_digest.value());
        !result) {
        return core::Result<PreparedHandoffReceipt>::failure(result.error());
    }
    for (const auto& product : envelope.products) {
        const auto bytes = read_bounded_bytes(
            selected.revision_path / std::filesystem::path(product.relative_path),
            kMaxPreparedProductBytes, "published prepared product");
        if (!bytes) {
            return core::Result<PreparedHandoffReceipt>::failure(
                bytes.error().with_context(product.identity));
        }
        if (assets::sha256(bytes.value()) != product.content_digest) {
            return core::Result<PreparedHandoffReceipt>::failure(validation(
                "published prepared product drifted from its manifest digest"));
        }
        if (auto result = stage_payload(
                product.relative_path, bytes.value(), product.content_digest);
            !result) {
            return core::Result<PreparedHandoffReceipt>::failure(
                result.error().with_context(product.identity));
        }
    }

    const std::string manifest_text = build_manifest_text(
        scene_digest.value(), closure_digest.value(), envelope, payloads);
    const auto package_digest = digest_text(manifest_text);
    if (auto result = write_text(
            output_dir / std::string{kManifestFileName}, manifest_text,
            "prepared handoff manifest");
        !result) {
        return core::Result<PreparedHandoffReceipt>::failure(result.error());
    }

    // Nothing is reported before the on-disk package independently admits
    // against the digest about to be printed.
    const auto admitted = verify_package(output_dir, package_digest);
    if (!admitted) {
        return core::Result<PreparedHandoffReceipt>::failure(
            admitted.error().with_context("prepared handoff write verification"));
    }

    PreparedHandoffReceipt receipt;
    receipt.package_digest = package_digest;
    receipt.prepared_scene_digest = scene_digest.value();
    receipt.dependency_closure_digest = closure_digest.value();
    receipt.source_digest = envelope.source_digest;
    receipt.profile_digest = envelope.profile_digest;
    receipt.profile_identity = envelope.profile_identity;
    receipt.payload_count = payloads.size();
    receipt.payload_bytes = total_payload_bytes;
    if (auto result = receipt.validate(); !result) {
        return core::Result<PreparedHandoffReceipt>::failure(result.error());
    }
    return core::Result<PreparedHandoffReceipt>::success(std::move(receipt));
}

core::Result<AdmissionReceipt> inspect_prepared_handoff(
    const std::filesystem::path& package_dir,
    const assets::Sha256Digest& expected_package_digest) {
    return verify_package(package_dir, expected_package_digest);
}

} // namespace carto::production
