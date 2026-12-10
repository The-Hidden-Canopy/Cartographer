#include <carto/web_geometry/package.hpp>

#include <carto/core/filesystem.hpp>

#include <atomic>
#include <cstdint>
#include <fstream>
#include <system_error>
#include <utility>

#ifdef _WIN32
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#endif

namespace carto::web_geometry {
namespace {

struct PackageStagingFile {
    std::filesystem::path directory;
    std::filesystem::path file;

    ~PackageStagingFile() {
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
        std::filesystem::remove(directory, ignored);
    }
};

core::Result<void> io_error(const char* message) {
    return core::Result<void>::failure({core::ErrorCode::io_error, message});
}

} // namespace

core::Result<void> export_package_file(
    const WebGeometryPackage& package, const std::filesystem::path& path) {
    if (path.empty() || !path.has_filename() || path.filename() == "." || path.filename() == ".." ||
        package.source_revision.value() == 0U) {
        return core::Result<void>::failure({core::ErrorCode::invalid_argument,
            "web geometry export requires a new filename and a nonzero mesh revision"});
    }
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    if (error) return io_error("web geometry destination path is unavailable");
    const auto destination = core::native_io_path(absolute, error);
    if (error) return io_error("web geometry destination path is unavailable");
    const auto status = std::filesystem::symlink_status(destination, error);
    if (error && error != std::errc::no_such_file_or_directory)
        return io_error("web geometry destination could not be inspected");
    if (std::filesystem::exists(status))
        return io_error("web geometry package must use a new destination file");

    const auto serialized = serialize_package(package);
    if (!serialized) return core::Result<void>::failure(serialized.error());

    const auto parent = destination.parent_path();
    static std::atomic<std::uint64_t> sequence{0U};
    for (unsigned attempt = 0U; attempt < 64U; ++attempt) {
        auto directory = parent /
            (".carto-web-geometry-stage-" + std::to_string(sequence.fetch_add(1U, std::memory_order_relaxed)));
        auto file = directory / "package";
        if (!std::filesystem::create_directory(directory, error)) {
            if (error && error != std::errc::file_exists)
                return io_error("web geometry staging directory could not be created");
            continue;
        }
        const PackageStagingFile staging{std::move(directory), std::move(file)};
        std::ofstream output(staging.file, std::ios::binary);
        if (!output) return io_error("web geometry staging file could not be opened");
        output.write(serialized.value().data(), static_cast<std::streamsize>(serialized.value().size()));
        output.close();
        if (!output) return io_error("web geometry staging file could not be written");
#ifdef _WIN32
        if (!MoveFileExW(staging.file.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) {
            return io_error("web geometry package could not be placed at the new destination");
        }
#else
        // A same-filesystem link publishes the closed file without replacing
        // an entry that appeared after the initial path inspection.
        std::filesystem::create_hard_link(staging.file, destination, error);
        if (error) return io_error("web geometry package could not be linked to the new destination");
#endif
        return core::Result<void>::success();
    }
    return io_error("web geometry staging names are unavailable");
}

} // namespace carto::web_geometry
