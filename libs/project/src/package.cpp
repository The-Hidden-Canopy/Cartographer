#include <carto/project/package.hpp>
#include <carto/core/json.hpp>
#include <carto/core/filesystem.hpp>
#include <carto/project/file_lock.hpp>
#include <carto/project/project.hpp>
#include <carto/project/sqlite_authoring_database.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <limits>
#include <string_view>
#include <thread>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace carto::project {

namespace {

constexpr std::size_t kMaxManifestBytes = 64U * 1024U;
constexpr std::size_t kMaxProjectIdBytes = 128U;
constexpr std::size_t kMaxNameBytes = 4096U;
#ifndef CARTOGRAPHER_PROJECT_TEXT_LIMIT_BYTES
#define CARTOGRAPHER_PROJECT_TEXT_LIMIT_BYTES 134217728ULL
#endif
constexpr std::uint64_t kMaxFlatProjectBytes = CARTOGRAPHER_PROJECT_TEXT_LIMIT_BYTES;
std::atomic<std::uint64_t> g_package_temp_counter{0U};

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic io_error(std::string message) {
    return core::Diagnostic(core::ErrorCode::io_error, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

core::Diagnostic version_mismatch(std::string message) {
    return core::Diagnostic(core::ErrorCode::version_mismatch, std::move(message));
}

core::Result<std::filesystem::path> native_package_path(const std::filesystem::path& path) {
    std::error_code error;
    auto absolute = core::native_io_path(path, error);
    if (error) return core::Result<std::filesystem::path>::failure(
        io_error("unable to resolve package path"));
    return core::Result<std::filesystem::path>::success(std::move(absolute));
}

bool safe_identifier(std::string_view value) {
    return !value.empty() && value.size() <= kMaxProjectIdBytes &&
        std::all_of(value.begin(), value.end(), [](unsigned char byte) {
            return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
                (byte >= '0' && byte <= '9') || byte == '-' || byte == '_' || byte == '.';
        });
}

bool safe_json_text(std::string_view value, std::size_t max_bytes) {
    return !value.empty() && value.size() <= max_bytes &&
        std::all_of(value.begin(), value.end(), [](unsigned char byte) {
            return byte >= 0x20U && byte != 0x7fU;
        });
}

std::string json_escape(std::string_view value) {
    std::string escaped;
    escaped.reserve(value.size());
    for (const char byte : value) {
        if (byte == '\\' || byte == '"') {
            escaped.push_back('\\');
        }
        escaped.push_back(byte);
    }
    return escaped;
}

class StagingDirectory final {
public:
    explicit StagingDirectory(std::filesystem::path path) noexcept
        : path_(std::move(path)) {}
    ~StagingDirectory() {
        if (!active_) return;
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
        auto lock_path = path_;
        lock_path += ".lock";
        std::filesystem::remove(lock_path, ignored);
    }
    StagingDirectory(const StagingDirectory&) = delete;
    StagingDirectory& operator=(const StagingDirectory&) = delete;
    void release() noexcept { active_ = false; }

private:
    std::filesystem::path path_;
    bool active_ = true;
};

} // namespace

core::Result<void> ProjectPackage::validate_manifest(const PackageManifest& manifest) {
    if (!safe_identifier(manifest.project_id)) {
        return core::Result<void>::failure(invalid("package project_id is not a safe identifier"));
    }
    if (!safe_json_text(manifest.name, kMaxNameBytes) ||
        !safe_json_text(manifest.units, 64U) || !safe_json_text(manifest.up_axis, 16U)) {
        return core::Result<void>::failure(invalid("package manifest contains invalid text"));
    }
    if (manifest.evaluation_graph_blob.has_value() &&
        manifest.evaluation_graph_blob->is_zero()) {
        return core::Result<void>::failure(
            invalid("package evaluation graph blob digest must not be zero"));
    }
    return core::Result<void>::success();
}

core::Result<void> ProjectPackage::create_layout() const {
    static constexpr std::array<std::string_view, 8> directories{
        "blobs/sha256", "assets", "previews", "exports", "autosave", "recovery", "cache", "logs",
    };
    std::error_code error;
    core::create_directories(root_, error);
    if (error) {
        return core::Result<void>::failure(io_error("unable to create package root"));
    }
    for (const auto directory : directories) {
        core::create_directories(root_ / directory, error);
        if (error) {
            return core::Result<void>::failure(io_error("unable to create package directory " +
                std::string(directory) + ": " + error.message()));
        }
    }
    return core::Result<void>::success();
}

core::Result<void> ProjectPackage::write_manifest() const {
    std::string text =
        "{\n"
        "  \"format\": \"cartographer-project\",\n"
        "  \"format_version\": " + std::to_string(PackageManifest::kCurrentFormatVersion) + ",\n"
        "  \"project_id\": \"" + json_escape(manifest_.project_id) + "\",\n"
        "  \"name\": \"" + json_escape(manifest_.name) + "\",\n"
        "  \"units\": \"" + json_escape(manifest_.units) + "\",\n"
        "  \"up_axis\": \"" + json_escape(manifest_.up_axis) + "\",\n"
        "  \"coordinate_system\": {\"type\": \"local\", \"origin\": [0.0, 0.0, 0.0]},\n"
        "  \"document_database\": \"document.db\",\n"
        "  \"blob_root\": \"blobs/sha256\"";
    if (manifest_.evaluation_graph_blob.has_value()) {
        text += ",\n  \"evaluation_graph_blob\": \"" +
            manifest_.evaluation_graph_blob->hex() + "\"";
    }
    text += "\n}\n";
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto thread = std::hash<std::thread::id>{}(std::this_thread::get_id());
    const auto counter = g_package_temp_counter.fetch_add(1U, std::memory_order_relaxed);
    auto temporary = manifest_path();
    temporary += ".tmp-" +
        std::to_string(static_cast<unsigned long long>(stamp)) + "-" +
        std::to_string(static_cast<unsigned long long>(thread)) + "-" +
        std::to_string(static_cast<unsigned long long>(counter));
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return core::Result<void>::failure(io_error("unable to create package manifest"));
    }
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    stream.flush();
    stream.close();
    if (!stream) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return core::Result<void>::failure(io_error("unable to write package manifest"));
    }
    std::error_code error;
    std::filesystem::rename(temporary, manifest_path(), error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return core::Result<void>::failure(io_error("unable to publish package manifest atomically"));
    }
    return core::Result<void>::success();
}

core::Result<ProjectPackage> ProjectPackage::create(
    const std::filesystem::path& root,
    PackageManifest manifest) {
    if (auto result = validate_manifest(manifest); !result) {
        return core::Result<ProjectPackage>::failure(result.error());
    }
    if (root.empty() || root.filename().empty()) {
        return core::Result<ProjectPackage>::failure(
            invalid("package root must name a directory"));
    }
    const auto native_root = native_package_path(root);
    if (!native_root) return core::Result<ProjectPackage>::failure(native_root.error());
    const auto& package_root = native_root.value();
    const auto parent = package_root.parent_path();
    if (!parent.empty()) {
        std::error_code parent_error;
        core::create_directories(parent, parent_error);
        if (parent_error) {
            return core::Result<ProjectPackage>::failure(
                io_error("unable to create package parent directory"));
        }
    }
    FileLock file_lock(package_root);
    if (auto result = file_lock.acquire(); !result) {
        return core::Result<ProjectPackage>::failure(result.error());
    }
    std::error_code error;
    const bool root_exists = std::filesystem::exists(package_root, error);
    if (error) {
        return core::Result<ProjectPackage>::failure(io_error("unable to inspect package root"));
    }
    if (root_exists) {
        if (!std::filesystem::is_directory(package_root, error) || error) {
            return core::Result<ProjectPackage>::failure(io_error("package root is not a directory"));
        }
        const bool root_is_empty = std::filesystem::is_empty(package_root, error);
        if (error) {
            return core::Result<ProjectPackage>::failure(io_error("unable to inspect package root contents"));
        }
        if (!root_is_empty) {
            return core::Result<ProjectPackage>::failure(
                invalid("refusing to create a package in a non-empty directory"));
        }
    }
    ProjectPackage package(package_root, std::move(manifest));
    if (auto result = package.create_layout(); !result) {
        return core::Result<ProjectPackage>::failure(result.error());
    }
    if (auto result = package.write_manifest(); !result) {
        return core::Result<ProjectPackage>::failure(result.error());
    }
    return core::Result<ProjectPackage>::success(std::move(package));
}

core::Result<PackageManifest> ProjectPackage::read_manifest(const std::filesystem::path& path) {
    std::error_code error;
    const bool regular_file = std::filesystem::is_regular_file(path, error);
    if (error) {
        return core::Result<PackageManifest>::failure(
            io_error("unable to inspect package manifest"));
    }
    if (!regular_file) {
        return core::Result<PackageManifest>::failure(
            core::Diagnostic(core::ErrorCode::not_found, "package manifest does not exist"));
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error) {
        return core::Result<PackageManifest>::failure(
            io_error("unable to inspect package manifest size"));
    }
    if (size > kMaxManifestBytes || size > std::numeric_limits<std::size_t>::max()) {
        return core::Result<PackageManifest>::failure(validation("package manifest is too large"));
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return core::Result<PackageManifest>::failure(io_error("unable to open package manifest"));
    }
    stream.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (!stream && !stream.eof()) {
        return core::Result<PackageManifest>::failure(io_error("unable to read package manifest"));
    }
    const auto object = core::json::parse_object(text);
    if (!object) {
        return core::Result<PackageManifest>::failure(
            object.error().with_context("package manifest JSON"));
    }
    const auto string_field = [&object](std::string_view key) {
        const auto* member = core::json::find_member(object.value(), key);
        if (member == nullptr) {
            return core::Result<std::string>::failure(
                validation("package manifest field is missing: " + std::string(key)));
        }
        const auto value = core::json::decode_string(member->raw_value);
        if (!value) {
            return core::Result<std::string>::failure(
                value.error().with_context("package manifest field: " + std::string(key)));
        }
        return value;
    };
    const auto integer_field = [&object](std::string_view key) {
        const auto* member = core::json::find_member(object.value(), key);
        if (member == nullptr) {
            return core::Result<std::uint64_t>::failure(
                validation("package manifest field is missing: " + std::string(key)));
        }
        const auto value = core::json::parse_uint(member->raw_value);
        if (!value) {
            return core::Result<std::uint64_t>::failure(
                value.error().with_context("package manifest field: " + std::string(key)));
        }
        return value;
    };
    const auto format = string_field("format");
    const auto version = integer_field("format_version");
    const auto project_id = string_field("project_id");
    const auto name = string_field("name");
    const auto units = string_field("units");
    const auto up_axis = string_field("up_axis");
    const auto database = string_field("document_database");
    const auto blobs = string_field("blob_root");
    if (!format || !version || !project_id || !name || !units || !up_axis || !database || !blobs) {
        const auto& diagnostic = !format ? format.error() : !version ? version.error() :
            !project_id ? project_id.error() : !name ? name.error() : !units ? units.error() :
            !up_axis ? up_axis.error() : !database ? database.error() : blobs.error();
        return core::Result<PackageManifest>::failure(diagnostic);
    }
    if (format.value() != "cartographer-project") {
        return core::Result<PackageManifest>::failure(validation("package manifest format is unsupported"));
    }
    if (version.value() > PackageManifest::kCurrentFormatVersion) {
        return core::Result<PackageManifest>::failure(version_mismatch("package manifest is from a newer format"));
    }
    if (version.value() != PackageManifest::kCurrentFormatVersion) {
        return core::Result<PackageManifest>::failure(
            version_mismatch("package manifest version has no migration in this build"));
    }
    if (database.value() != "document.db" || blobs.value() != "blobs/sha256") {
        return core::Result<PackageManifest>::failure(validation("package manifest paths are invalid"));
    }
    std::optional<assets::Sha256Digest> evaluation_graph_blob;
    if (const auto* member = core::json::find_member(object.value(), "evaluation_graph_blob");
        member != nullptr) {
        const auto encoded = core::json::decode_string(member->raw_value);
        if (!encoded) {
            return core::Result<PackageManifest>::failure(
                encoded.error().with_context("package evaluation graph blob"));
        }
        const auto digest = assets::Sha256Digest::from_hex(encoded.value());
        if (!digest) {
            return core::Result<PackageManifest>::failure(
                digest.error().with_context("package evaluation graph blob"));
        }
        evaluation_graph_blob = digest.value();
    }
    PackageManifest manifest{
        project_id.value(), name.value(), units.value(), up_axis.value(), evaluation_graph_blob,
    };
    if (auto result = validate_manifest(manifest); !result) {
        return core::Result<PackageManifest>::failure(result.error());
    }
    return core::Result<PackageManifest>::success(std::move(manifest));
}

core::Result<ProjectPackage> ProjectPackage::open(const std::filesystem::path& root) {
    if (root.empty()) return core::Result<ProjectPackage>::failure(invalid("package root is empty"));
    const auto native_root = native_package_path(root);
    if (!native_root) return core::Result<ProjectPackage>::failure(native_root.error());
    const auto& package_root = native_root.value();
    std::error_code error;
    const bool root_is_directory = std::filesystem::is_directory(package_root, error);
    if (error) {
        return core::Result<ProjectPackage>::failure(io_error("unable to inspect package root"));
    }
    if (!root_is_directory) {
        return core::Result<ProjectPackage>::failure(
            core::Diagnostic(core::ErrorCode::not_found, "package root does not exist"));
    }
    const auto manifest = read_manifest(package_root / "manifest.json");
    if (!manifest) {
        return core::Result<ProjectPackage>::failure(manifest.error());
    }
    ProjectPackage package(package_root, manifest.value());
    if (auto result = package.validate(); !result) {
        return core::Result<ProjectPackage>::failure(result.error());
    }
    return core::Result<ProjectPackage>::success(std::move(package));
}

core::Result<ProjectPackage> ProjectPackage::migrate_flat_project(
    const std::filesystem::path& source_document,
    const std::filesystem::path& destination_root) {
    if (source_document.empty() || source_document.filename().empty() ||
        destination_root.empty() || destination_root.filename().empty()) {
        return core::Result<ProjectPackage>::failure(invalid(
            "flat project migration requires named source and destination paths"));
    }
    const auto source_path = native_package_path(source_document);
    if (!source_path) return core::Result<ProjectPackage>::failure(source_path.error());
    std::error_code error;
    if (!std::filesystem::is_regular_file(source_path.value(), error) || error) {
        return core::Result<ProjectPackage>::failure(io_error(
            "flat project migration source is not a regular file"));
    }
    const auto source_size = std::filesystem::file_size(source_path.value(), error);
    if (error) return core::Result<ProjectPackage>::failure(io_error(
        "unable to inspect flat project migration source size"));
    if (source_size > kMaxFlatProjectBytes ||
        source_size > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        return core::Result<ProjectPackage>::failure(validation(
            "flat project migration source exceeds the serialized project size limit"));
    }
    std::string serialized(static_cast<std::size_t>(source_size), '\0');
    {
        std::ifstream input(source_path.value(), std::ios::binary);
        if (!input) return core::Result<ProjectPackage>::failure(io_error(
            "unable to open flat project migration source"));
        input.read(serialized.data(), static_cast<std::streamsize>(serialized.size()));
        if (input.gcount() != static_cast<std::streamsize>(serialized.size())) {
            return core::Result<ProjectPackage>::failure(io_error(
                "unable to read the complete flat project migration source"));
        }
    }
    // Identify the project by its text, however the file stores it.
    auto text = ProjectDocument::read_file_text(std::move(serialized));
    if (!text) return core::Result<ProjectPackage>::failure(
        text.error().with_context("flat project migration source"));
    serialized = std::move(text.value());
    const auto document = ProjectDocument::deserialize(serialized);
    if (!document) return core::Result<ProjectPackage>::failure(
        document.error().with_context("flat project migration source"));
    const auto source_digest = assets::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(serialized.data()), serialized.size()));

    const auto native_destination = native_package_path(destination_root);
    if (!native_destination) return core::Result<ProjectPackage>::failure(native_destination.error());
    auto destination = native_destination.value();
#ifndef _WIN32
    destination = std::filesystem::absolute(destination, error);
    if (error) return core::Result<ProjectPackage>::failure(io_error("unable to resolve package destination"));
#endif
    const auto parent = destination.parent_path();
    core::create_directories(parent, error);
    if (error) return core::Result<ProjectPackage>::failure(io_error(
        "unable to create package destination parent"));
    if (std::filesystem::exists(destination, error) || error) {
        return core::Result<ProjectPackage>::failure(invalid(
            "flat project migration refuses an existing package destination"));
    }

    // BlobStore adds digest directories and temporary suffixes beneath this
    // root, so keep the sibling name short for Windows path limits.
    const std::string staging_prefix = ".cm-" + source_digest.hex().substr(0U, 12U) + "-";
    std::filesystem::path staging;
    bool staging_created = false;
    for (std::size_t attempt = 0U; attempt < 32U; ++attempt) {
        const auto counter = g_package_temp_counter.fetch_add(1U, std::memory_order_relaxed);
        staging = parent / (staging_prefix +
            std::to_string(static_cast<unsigned long long>(counter)));
        if (std::filesystem::create_directory(staging, error)) {
            staging_created = true;
            break;
        }
        if (error && error != std::errc::file_exists) break;
        error.clear();
    }
    if (!staging_created) {
        return core::Result<ProjectPackage>::failure(io_error(
            "unable to reserve a package migration staging directory"));
    }
    StagingDirectory staging_guard(staging);

    PackageManifest manifest{
        "migration-" + source_digest.hex(), document.value().name(),
        std::string(ProjectDocument::kAuthoringUnits), "y",
        document.value().evaluation_graph_digest()};
    auto created = ProjectPackage::create(staging, std::move(manifest));
    if (!created) return core::Result<ProjectPackage>::failure(created.error());
    auto package = std::move(created.value());

    const auto source_parent = source_path.value().parent_path().empty()
        ? std::filesystem::current_path() : source_path.value().parent_path();
    const assets::BlobStore captured_sources(source_parent / ".carto-assets" / "source-blobs");
    assets::BlobStore migrated_sources(staging / ".carto-assets" / "source-blobs");
    const auto copy_captured = [&](const assets::Sha256Digest& digest,
                                   const std::string& context) -> core::Result<void> {
        const auto bytes = captured_sources.read(digest);
        if (!bytes) return core::Result<void>::failure(bytes.error().with_context(context));
        const auto stored = migrated_sources.put(bytes.value(), "application/octet-stream");
        if (!stored || stored.value().digest != digest) {
            return core::Result<void>::failure(stored
                ? validation("migrated source digest changed") : stored.error());
        }
        return core::Result<void>::success();
    };
    for (const auto& [identity, source] : document.value().source_asset_registry().records()) {
        if (source.importer_identity != "carto.import.gltf-scene") continue;
        const auto expected_path = captured_sources.path_for(source.source_digest)
            .lexically_relative(source_parent).generic_string();
        if (source.relative_source_path != expected_path) {
            return core::Result<ProjectPackage>::failure(validation(
                "glTF scene source path is not the captured source location").with_context(identity));
        }
        if (auto copied = copy_captured(source.source_digest, "flat project captured source " + identity); !copied)
            return core::Result<ProjectPackage>::failure(copied.error());
        for (const auto& product : source.document_products) {
            if (product.kind != assets::SourceDocumentProductKind::texture) continue;
            const auto& textures = document.value().material_catalog().textures();
            const auto texture = textures.find(product.product_id);
            if (texture == textures.end() || texture->second.relative_locator !=
                    captured_sources.path_for(texture->second.content_digest)
                        .lexically_relative(source_parent).generic_string()) {
                return core::Result<ProjectPackage>::failure(validation(
                    "glTF scene texture is not in the captured source location").with_context(identity));
            }
        }
    }
    for (const auto& [id, texture] : document.value().material_catalog().textures()) {
        const auto expected_path = captured_sources.path_for(texture.content_digest)
            .lexically_relative(source_parent).generic_string();
        if (texture.relative_locator == expected_path) {
            if (auto copied = copy_captured(texture.content_digest,
                    "flat project captured texture " + std::to_string(id)); !copied)
                return core::Result<ProjectPackage>::failure(copied.error());
            const auto lineage = texture.lineage_digests();
            if (!lineage) return core::Result<ProjectPackage>::failure(lineage.error());
            for (const auto& digest : lineage.value())
                if (auto copied = copy_captured(digest, "generated texture lineage"); !copied)
                    return core::Result<ProjectPackage>::failure(copied.error());
        }
    }

    if (document.value().evaluation_graph_digest().has_value()) {
        const assets::BlobStore source_blobs(source_parent / "blobs");
        const auto graph_bytes = source_blobs.read(
            *document.value().evaluation_graph_digest());
        if (!graph_bytes) return core::Result<ProjectPackage>::failure(
            graph_bytes.error().with_context("flat project package graph migration"));
        const auto stored_graph = package.blob_store().put(
            graph_bytes.value(), std::string{eval::kEvaluationGraphMediaType});
        if (!stored_graph || stored_graph.value().digest !=
                *document.value().evaluation_graph_digest()) {
            return core::Result<ProjectPackage>::failure(stored_graph
                ? validation("migrated evaluation graph digest changed")
                : stored_graph.error());
        }
    }

    auto database = SqliteAuthoringDatabase::open(package.document_database_path());
    if (!database) return core::Result<ProjectPackage>::failure(database.error());
    if (auto imported = database.value().import_project_document(serialized); !imported) {
        return core::Result<ProjectPackage>::failure(imported.error());
    }
    const auto database_export = database.value().export_project_document();
    if (!database_export || database_export.value() != serialized) {
        static_cast<void>(database.value().close());
        return core::Result<ProjectPackage>::failure(database_export
            ? validation("migrated project snapshot did not export byte-for-byte")
            : database_export.error());
    }
    if (auto closed = database.value().close(); !closed) {
        return core::Result<ProjectPackage>::failure(closed.error());
    }
    if (auto valid = package.validate(); !valid) {
        return core::Result<ProjectPackage>::failure(valid.error().with_context("staged package migration"));
    }
    FileLock publication_lock(destination);
    if (auto locked = publication_lock.acquire(); !locked) {
        return core::Result<ProjectPackage>::failure(locked.error());
    }
    if (std::filesystem::exists(destination, error) || error) {
        return core::Result<ProjectPackage>::failure(invalid(
            "flat project migration destination appeared before publication"));
    }
    auto staging_lock = staging;
    staging_lock += ".lock";
    std::filesystem::remove(staging_lock, error);
    if (error) return core::Result<ProjectPackage>::failure(io_error(
        "unable to remove temporary package migration lock"));
#ifdef _WIN32
    if (!MoveFileW(staging.c_str(), destination.c_str())) {
        return core::Result<ProjectPackage>::failure(io_error(
            "unable to publish migrated project package without replacing an existing destination"));
    }
#else
    std::filesystem::rename(staging, destination, error);
    if (error) return core::Result<ProjectPackage>::failure(io_error(
        "unable to publish migrated project package"));
#endif
    staging_guard.release();
    return core::Result<ProjectPackage>::success(ProjectPackage(destination, std::move(package.manifest_)));
}

core::Result<void> ProjectPackage::validate() const {
    if (auto result = validate_manifest(manifest_); !result) {
        return result;
    }
    const auto on_disk = read_manifest(manifest_path());
    if (!on_disk) {
        return core::Result<void>::failure(on_disk.error());
    }
    if (on_disk.value() != manifest_) {
        return core::Result<void>::failure(validation("package manifest changed after open"));
    }
    static constexpr std::array<std::string_view, 7> directories{
        "blobs/sha256", "assets", "previews", "exports", "autosave", "recovery", "logs",
    };
    std::error_code error;
    if (!std::filesystem::is_directory(root_, error) || error) {
        return core::Result<void>::failure(validation("package root is not a directory"));
    }
    for (const auto directory : directories) {
        auto directory_path = root_ / directory;
        directory_path.make_preferred();
        if (!std::filesystem::is_directory(directory_path, error) || error) {
            return core::Result<void>::failure(
                validation("package layout is incomplete: " + std::string(directory)));
        }
    }
    if (manifest_.evaluation_graph_blob.has_value()) {
        if (auto result = blob_store().verify(*manifest_.evaluation_graph_blob); !result) {
            return core::Result<void>::failure(
                result.error().with_context("package evaluation graph blob"));
        }
    }
    const bool database_exists = std::filesystem::exists(document_database_path(), error);
    if (error) {
        return core::Result<void>::failure(io_error("unable to inspect package document database"));
    }
    if (database_exists && !std::filesystem::is_regular_file(document_database_path(), error)) {
        return core::Result<void>::failure(
            validation("package document database path is not a regular file"));
    }
    if (error) {
        return core::Result<void>::failure(io_error("unable to inspect package document database"));
    }
    if (database_exists) {
        const auto integrity = SqliteAuthoringDatabase::scan_integrity(
            document_database_path());
        if (!integrity) return core::Result<void>::failure(
            integrity.error().with_context("package document database"));
        if (!integrity.value().healthy()) {
            return core::Result<void>::failure(validation(
                "package document database failed its read-only integrity scan"));
        }
    }
    return core::Result<void>::success();
}

core::Result<void> ProjectPackage::validate_document_binding(
    const ProjectDocument& document) const {
    if (auto result = validate(); !result) {
        return result;
    }
    if (document.evaluation_graph_digest() != manifest_.evaluation_graph_blob) {
        return core::Result<void>::failure(validation(
            "project document evaluation graph reference does not match package manifest"));
    }
    return core::Result<void>::success();
}

assets::BlobStore ProjectPackage::blob_store() const {
    return assets::BlobStore(root_ / "blobs");
}

core::Result<assets::BlobRef> ProjectPackage::store_evaluation_graph(
    const eval::EvaluationGraph& graph) {
    FileLock file_lock(root_);
    if (auto result = file_lock.acquire(); !result) {
        return core::Result<assets::BlobRef>::failure(result.error());
    }
    if (auto result = validate(); !result) {
        return core::Result<assets::BlobRef>::failure(result.error());
    }
    const auto serialized = graph.serialize();
    if (!serialized) {
        return core::Result<assets::BlobRef>::failure(
            serialized.error().with_context("evaluation graph snapshot"));
    }
    auto blob = blob_store().put(
        serialized.value(), std::string{eval::kEvaluationGraphMediaType});
    if (!blob) return blob;

    const auto previous = manifest_.evaluation_graph_blob;
    manifest_.evaluation_graph_blob = blob.value().digest;
    if (auto result = write_manifest(); !result) {
        manifest_.evaluation_graph_blob = previous;
        return core::Result<assets::BlobRef>::failure(result.error());
    }
    return blob;
}

core::Result<eval::EvaluationGraph> ProjectPackage::load_evaluation_graph() const {
    if (auto result = validate(); !result) {
        return core::Result<eval::EvaluationGraph>::failure(result.error());
    }
    if (!manifest_.evaluation_graph_blob.has_value()) {
        return core::Result<eval::EvaluationGraph>::failure(
            core::Diagnostic(core::ErrorCode::not_found,
                "package does not contain an evaluation graph snapshot"));
    }
    const auto bytes = blob_store().read(*manifest_.evaluation_graph_blob);
    if (!bytes) return core::Result<eval::EvaluationGraph>::failure(bytes.error());
    const std::string serialized(
        reinterpret_cast<const char*>(bytes.value().data()), bytes.value().size());
    return eval::EvaluationGraph::deserialize(serialized);
}

core::Result<bool> ProjectPackage::has_document_database() const {
    std::error_code error;
    const bool exists = std::filesystem::exists(document_database_path(), error);
    if (error) {
        return core::Result<bool>::failure(io_error(
            "unable to inspect package document database"));
    }
    if (exists && !std::filesystem::is_regular_file(document_database_path(), error)) {
        if (error) {
            return core::Result<bool>::failure(io_error(
                "unable to inspect package document database"));
        }
        return core::Result<bool>::failure(validation(
            "package document database path is not a regular file"));
    }
    if (error) {
        return core::Result<bool>::failure(io_error(
            "unable to inspect package document database"));
    }
    return core::Result<bool>::success(exists);
}

core::Result<std::string> ProjectPackage::export_project_document() const {
    if (auto result = validate(); !result) {
        return core::Result<std::string>::failure(result.error());
    }
    const auto database_exists = has_document_database();
    if (!database_exists) return core::Result<std::string>::failure(
        database_exists.error());
    if (!database_exists.value()) return core::Result<std::string>::failure(
        core::Diagnostic(core::ErrorCode::not_found,
            "package does not contain an authoring database"));
    auto database = SqliteAuthoringDatabase::open(document_database_path());
    if (!database) return core::Result<std::string>::failure(database.error());
    auto exported = database.value().export_project_document();
    const auto closed = database.value().close();
    if (!exported) return exported;
    if (!closed) return core::Result<std::string>::failure(closed.error());
    return exported;
}

} // namespace carto::project
