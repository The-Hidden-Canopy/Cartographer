#pragma once
#include <carto/assets/blob_store.hpp>
#include <carto/core/result.hpp>
#include <cstdint>
#include <istream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace carto::assets {
inline constexpr std::uint32_t kNativeBlockBytes = 1024 * 1024;
inline constexpr std::uint32_t kNativeMaxEntries = 65536;
inline constexpr std::uint32_t kNativeMaxIndex = 32 * 1024 * 1024;
inline constexpr std::uint64_t kNativeMaxBytes = 1024ULL * 1024 * 1024;
struct NativeInput {
    std::string name;
    std::span<const std::uint8_t> bytes;
};
struct NativeBlock {
    std::uint64_t offset{};
    std::uint32_t stored{}, raw{}, codec{};
    Sha256Digest digest;
};
struct NativeEntry {
    std::string name;
    std::uint64_t bytes{};
    Sha256Digest digest;
    std::vector<NativeBlock> blocks;
};
struct NativeIndex {
    std::uint64_t payload_offset{};
    std::vector<NativeEntry> entries;
};
// Container codec only; prepared-scene freshness and closure must be checked
// by the caller. The canonical authoring and runtime bytes are never modified.
core::Result<std::vector<std::uint8_t>> encode_native_package(
    std::span<const NativeInput> inputs);
core::Result<NativeIndex> read_native_index(std::istream& input);
core::Result<std::vector<std::uint8_t>> read_native_entry(
    std::istream& input, std::string_view name);
}
