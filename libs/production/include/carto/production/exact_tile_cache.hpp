#pragma once

#include <carto/production/bake_graph.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace carto::production::exact_tile_cache {

template <typename Artifact>
struct Loaded {
    std::vector<Artifact> artifacts;
    std::size_t skipped_for_memory = 0U;
    std::filesystem::path canonical_root;
};

struct Stored {
    std::size_t entries_written = 0U;
    bool skipped_for_memory = false;
};

namespace detail {

inline core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

inline core::Diagnostic cancelled() {
    return core::Diagnostic(core::ErrorCode::invalid_state,
        "exact bake tile cache operation cancelled");
}

inline bool valid_kind(std::string_view kind) {
    return !kind.empty() && kind.size() <= 64U &&
        std::all_of(kind.begin(), kind.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        });
}

inline std::filesystem::path::string_type fold(const std::filesystem::path& part) {
    auto text = part.native();
#if defined(_WIN32)
    for (auto& value : text) {
        using Character = std::filesystem::path::value_type;
        if (value >= static_cast<Character>('A') && value <= static_cast<Character>('Z'))
            value = static_cast<Character>(value + static_cast<Character>('a' - 'A'));
    }
#endif
    return text;
}

inline bool overlaps(const std::filesystem::path& a, const std::filesystem::path& b) {
    auto left = a.begin();
    auto right = b.begin();
    while (left != a.end() && right != b.end()) {
        if (fold(*left) != fold(*right)) return false;
        ++left;
        ++right;
    }
    return true;
}

inline core::Result<std::vector<std::uint8_t>> read(
    const std::filesystem::path& path, std::uint64_t maximum) {
    using Output = core::Result<std::vector<std::uint8_t>>;
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
        return Output::failure(invalid("exact bake tile cache entry is not a regular non-symlink file"));
    const auto size = std::filesystem::file_size(path, error);
    if (error || size > maximum || size > std::numeric_limits<std::size_t>::max() ||
        size > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()))
        return Output::failure(invalid("exact bake tile cache entry exceeds its size limit"));
    std::ifstream input(path, std::ios::binary);
    if (!input) return Output::failure(invalid("unable to open exact bake tile cache entry"));
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (size != 0U) input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    if (input.gcount() != static_cast<std::streamsize>(size) || input.peek() != std::char_traits<char>::eof() || input.bad())
        return Output::failure(invalid("exact bake tile cache entry changed or failed while being read"));
    return Output::success(std::move(bytes));
}

template <typename Recipe>
Recipe tile_recipe(const Recipe& base, BakeTileCoordinate tile) {
    Recipe recipe = base;
    recipe.binding.tile_u = tile.tile_u;
    recipe.binding.tile_v = tile.tile_v;
    recipe.binding.identity = base.binding.identity + "/tile/" +
        std::to_string(tile.tile_u) + "/" + std::to_string(tile.tile_v);
    return recipe;
}

inline std::filesystem::path entry_path(const std::filesystem::path& root,
    std::string_view kind, const assets::Sha256Digest& digest) {
    return root / (std::string(kind) + "-" + digest.hex() + ".carto-exact-bake-tile");
}

} // namespace detail

// Desktop may create its opt-in cache beside the selected output. Validate
// the resolved paths before creation and never replace an existing entry.
inline core::Result<std::filesystem::path> prepare_directory(
    const std::filesystem::path& root, const std::filesystem::path& project_path,
    const std::filesystem::path& output_root) {
    using Output = core::Result<std::filesystem::path>;
    if (root.empty() || root.filename().empty())
        return Output::failure(detail::invalid("exact bake tile cache must name a directory"));
    std::error_code error;
    const auto cache = std::filesystem::weakly_canonical(root, error);
    if (error) return Output::failure(detail::invalid("cannot resolve exact bake tile cache directory"));
    const auto output = std::filesystem::weakly_canonical(output_root, error);
    if (error) return Output::failure(detail::invalid("cannot resolve exact bake tile output directory"));
    const auto project = std::filesystem::canonical(project_path, error);
    if (error) return Output::failure(detail::invalid("cannot resolve exact bake tile project"));
    if (detail::overlaps(cache, output) || detail::overlaps(cache, project))
        return Output::failure(detail::invalid("exact bake tile cache overlaps the output or project"));
    const auto status = std::filesystem::symlink_status(root, error);
    const bool absent = error == std::errc::no_such_file_or_directory ||
        (!error && status.type() == std::filesystem::file_type::not_found);
    if (absent) {
        error.clear();
        if (!std::filesystem::create_directory(root, error) || error)
            return Output::failure(detail::invalid("cannot create exact bake tile cache directory"));
    } else if (error || std::filesystem::is_symlink(status) || !std::filesystem::is_directory(status)) {
        return Output::failure(detail::invalid("exact bake tile cache must be a non-symlink directory"));
    }
    const auto resolved = std::filesystem::canonical(root, error);
    if (error || !detail::overlaps(resolved, cache) || !detail::overlaps(cache, resolved))
        return Output::failure(detail::invalid("exact bake tile cache path changed during preparation"));
    return Output::success(resolved);
}

// The caller owns and trusts the cache directory. Path checks and digests
// detect common mistakes/corruption, not a hostile concurrent filesystem writer.
template <typename Recipe, typename Artifact>
core::Result<Loaded<Artifact>> load(const std::filesystem::path& root,
    const std::filesystem::path& project_path, const std::filesystem::path& output_root,
    const Recipe& base, const geometry::EditableMesh& target, std::string_view kind,
    std::stop_token stop = {}) {
    using Output = core::Result<Loaded<Artifact>>;
    if (stop.stop_requested()) return Output::failure(detail::cancelled());
    if (!detail::valid_kind(kind)) return Output::failure(detail::invalid("invalid exact bake tile cache kind"));
    if (auto valid = base.validate(); !valid) return Output::failure(valid.error());
    std::error_code error;
    const auto status = std::filesystem::symlink_status(root, error);
    if (error || std::filesystem::is_symlink(status) || !std::filesystem::is_directory(status))
        return Output::failure(detail::invalid("exact bake tile cache must be an existing non-symlink directory"));
    const auto cache = std::filesystem::canonical(root, error);
    if (error) return Output::failure(detail::invalid("cannot resolve exact bake tile cache directory"));
    const auto output = std::filesystem::weakly_canonical(output_root, error);
    if (error) return Output::failure(detail::invalid("cannot resolve exact bake tile output directory"));
    const auto project = std::filesystem::canonical(project_path, error);
    if (error) return Output::failure(detail::invalid("cannot resolve exact bake tile project"));
    if (detail::overlaps(cache, output) || detail::overlaps(cache, project))
        return Output::failure(detail::invalid("exact bake tile cache overlaps the output or project"));
    const auto tiles = enumerate_bake_tiles(target, base.binding.target_uv_set);
    if (!tiles) return Output::failure(tiles.error());
    const std::uint64_t bytes_per_tile = static_cast<std::uint64_t>(base.binding.width) * base.binding.height * 4ULL;
    if (bytes_per_tile == 0U || tiles.value().size() > kMaxBakeTileScheduleRgbaBytes / bytes_per_tile)
        return Output::failure(detail::invalid("exact bake tile schedule exceeds its memory budget"));
    const auto output_bytes = bytes_per_tile * tiles.value().size();
    const auto reserve = bytes_per_tile * 2U + 64U * 1024U;
    const auto available = reserve <= kMaxBakeTileScheduleRgbaBytes &&
            output_bytes <= kMaxBakeTileScheduleRgbaBytes - reserve
        ? kMaxBakeTileScheduleRgbaBytes - output_bytes - reserve : 0U;
    std::uint64_t retained = 0U;
    Loaded<Artifact> loaded;
    loaded.canonical_root = cache;
    for (const auto tile : tiles.value()) {
        if (stop.stop_requested()) return Output::failure(detail::cancelled());
        const auto digest = detail::tile_recipe(base, tile).canonical_digest();
        if (!digest) return Output::failure(digest.error());
        const auto path = detail::entry_path(cache, kind, digest.value());
        const auto entry = std::filesystem::symlink_status(path, error);
        if (error == std::errc::no_such_file_or_directory ||
            (!error && entry.type() == std::filesystem::file_type::not_found)) { error.clear(); continue; }
        if (error || std::filesystem::is_symlink(entry) || !std::filesystem::is_regular_file(entry))
            return Output::failure(detail::invalid("exact bake tile cache entry is not a regular non-symlink file"));
        if (bytes_per_tile > available - retained) { ++loaded.skipped_for_memory; continue; }
        const auto bytes = detail::read(path, bytes_per_tile + 64U * 1024U);
        if (!bytes) return Output::failure(bytes.error());
        auto artifact = Artifact::deserialize(bytes.value());
        if (!artifact) return Output::failure(artifact.error().with_context("decoding exact bake tile cache"));
        const auto actual = artifact.value().recipe.canonical_digest();
        if (!actual || actual.value() != digest.value())
            return Output::failure(detail::invalid("exact bake tile cache entry does not match its recipe path"));
        retained += bytes_per_tile;
        loaded.artifacts.push_back(std::move(artifact.value()));
    }
    return Output::success(std::move(loaded));
}

template <typename Schedule>
core::Result<Stored> store(const std::filesystem::path& root, std::string_view kind,
    const Schedule& schedule, std::stop_token stop = {}) {
    using Output = core::Result<Stored>;
    using Artifact = std::remove_cvref_t<decltype(schedule.entries.front().artifact)>;
    if (stop.stop_requested()) return Output::failure(detail::cancelled());
    if (!detail::valid_kind(kind)) return Output::failure(detail::invalid("invalid exact bake tile cache kind"));
    std::uint64_t retained = 0U;
    std::uint64_t largest = 0U;
    for (const auto& tile : schedule.entries) {
        const auto size = static_cast<std::uint64_t>(tile.artifact.rgba8.size());
        if (size > kMaxBakeTileScheduleRgbaBytes - retained)
            return Output::failure(detail::invalid("exact bake tile cache output exceeds its memory budget"));
        retained += size;
        largest = std::max(largest, size);
    }
    const auto reserve = 2U * largest + 64U * 1024U;
    if (reserve > kMaxBakeTileScheduleRgbaBytes - retained) return Output::success(Stored{0U, true});
    std::error_code error;
    const auto status = std::filesystem::symlink_status(root, error);
    if (error || std::filesystem::is_symlink(status) || !std::filesystem::is_directory(status))
        return Output::failure(detail::invalid("exact bake tile cache directory changed during publication"));
    Stored stored;
    for (const auto& tile : schedule.entries) {
        if (stop.stop_requested()) return Output::failure(detail::cancelled());
        if (tile.reused_from_cache) continue;
        const auto digest = tile.artifact.recipe.canonical_digest();
        if (!digest) return Output::failure(digest.error());
        const auto path = detail::entry_path(root, kind, digest.value());
        const auto entry = std::filesystem::symlink_status(path, error);
        const bool absent = error == std::errc::no_such_file_or_directory ||
            (!error && entry.type() == std::filesystem::file_type::not_found);
        if (absent) {
            error.clear();
            const auto bytes = tile.artifact.serialize();
            if (!bytes) return Output::failure(bytes.error());
            auto staging = path;
            staging += ".pending";
            if (!std::filesystem::create_directory(staging, error) || error)
                return Output::failure(detail::invalid("exact bake tile cache staging path already exists or is unavailable"));
            const auto temporary = staging / "artifact";
            bool complete = false;
            {
                std::ofstream output(temporary, std::ios::binary | std::ios::out);
                if (output) {
                    output.write(reinterpret_cast<const char*>(bytes.value().data()),
                        static_cast<std::streamsize>(bytes.value().size()));
                    output.flush();
                    complete = static_cast<bool>(output);
                    output.close();
                    complete = complete && static_cast<bool>(output);
                }
            }
            std::error_code link_error;
            if (complete && !stop.stop_requested()) std::filesystem::create_hard_link(temporary, path, link_error);
            else if (stop.stop_requested()) complete = false;
            std::error_code cleanup_error;
            std::filesystem::remove(temporary, cleanup_error);
            if (!cleanup_error) std::filesystem::remove(staging, cleanup_error);
            if (stop.stop_requested() && !cleanup_error) return Output::failure(detail::cancelled());
            if (!complete || link_error || cleanup_error)
                return Output::failure(detail::invalid("exact bake tile cache no-replace publication failed"));
            ++stored.entries_written;
        } else if (error || std::filesystem::is_symlink(entry) || !std::filesystem::is_regular_file(entry)) {
            return Output::failure(detail::invalid("exact bake tile cache entry changed or is not a regular file"));
        }
        const auto bytes = detail::read(path, tile.artifact.rgba8.size() + 64U * 1024U);
        if (!bytes) return Output::failure(bytes.error());
        const auto loaded = Artifact::deserialize(bytes.value());
        if (!loaded || loaded.value().artifact_digest != tile.artifact.artifact_digest)
            return Output::failure(detail::invalid("exact bake tile cache readback differs from the compiled artifact"));
    }
    return Output::success(stored);
}

} // namespace carto::production::exact_tile_cache
