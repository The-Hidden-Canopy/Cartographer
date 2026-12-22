#pragma once

// Reads a whole regular file of at most `maximum` bytes, refusing a file that
// is empty, oversized or changes size while it is read.

#include <carto/core/result.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace carto::studio {

[[nodiscard]] inline carto::core::Result<std::vector<std::uint8_t>> read_plugin_capture_file(
    const std::filesystem::path& path, std::size_t maximum) {
    using Result = carto::core::Result<std::vector<std::uint8_t>>;
    const auto failure = [] {
        return Result::failure({carto::core::ErrorCode::io_error,
            "Selected file is unreadable, changed size, or exceeds its limit"});
    };
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error) || error) return failure();
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto length = input ? input.tellg() : std::streampos(-1);
    if (length <= 0 || length > static_cast<std::streamoff>(maximum)) return failure();
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!input || input.peek() != std::char_traits<char>::eof()) return failure();
    return Result::success(std::move(bytes));
}

} // namespace carto::studio
