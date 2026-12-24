#include <carto/io/condition_preview_source.hpp>

#include <carto/core/diagnostic.hpp>
#include <carto/project/project.hpp>
#include <algorithm>
#include <charconv>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace carto::io {
namespace {

using Bytes = std::vector<std::uint8_t>;
using Receipt = core::Result<ConditionPreviewSourceReceipt>;
namespace fs = std::filesystem;

constexpr std::size_t mib = 1024U * 1024U;
constexpr std::size_t bundle_limit = 12U * mib;
constexpr std::size_t project_limit = 8U * mib;
constexpr std::size_t bindings_limit = 64U * 1024U;
constexpr std::uint64_t max_browser_revision = (1ULL << 53U) - 1U;

core::Diagnostic rejected(std::string text) {
    return {core::ErrorCode::validation_failed, std::move(text)};
}

core::Result<Bytes> read_file(const fs::path& file, std::size_t limit) {
    const auto size = [&]() -> std::uintmax_t {
        std::error_code ec;
        if (!fs::is_regular_file(fs::symlink_status(file, ec)) || ec) return 0;
        const auto value = fs::file_size(file, ec);
        return ec ? 0 : value;
    }();
    if (size == 0 || size > limit)
        return core::Result<Bytes>::failure(rejected("A required preview source file is missing or too large."));
    Bytes data(static_cast<std::size_t>(size));
    std::ifstream input(file, std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size)) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
        return core::Result<Bytes>::failure(rejected("A preview source file changed while reading."));
    return core::Result<Bytes>::success(std::move(data));
}

template <typename Integer>
bool decimal(std::string_view text, Integer& value, std::size_t digits) {
    if (text.empty() || text.size() > digits || text.front() == '0') return false;
    const auto last = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), last, value);
    return parsed.ec == std::errc{} && parsed.ptr == last && value > 0;
}

bool line(std::istream& input, std::string& text) {
    if (!std::getline(input, text)) return false;
    if (text.ends_with('\r')) text.pop_back();
    return true;
}

core::Result<std::map<std::string, std::size_t>> payload_files(
    const Bytes& bindings, const assets::Sha256Digest& project, std::uint64_t revision) {
    using Files = core::Result<std::map<std::string, std::size_t>>;
    std::istringstream manifest(std::string(bindings.begin(), bindings.end()));
    std::string row;
    if (!line(manifest, row) || row != "condition.surface-bundle.v1" ||
        !line(manifest, row) || row != project.hex() + " " + std::to_string(revision) ||
        !line(manifest, row) || row.size() != 64 ||
        !std::ranges::all_of(row, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); })) {
        return Files::failure(rejected("The CONDITION surface bundle does not match the saved project."));
    }
    std::set<std::uint64_t> objects;
    std::set<std::uint32_t> slots;
    while (line(manifest, row)) {
        const auto split = row.find(' ');
        std::uint64_t object = 0;
        std::uint32_t slot = 0;
        const std::string_view value = row;
        if (split == std::string::npos || !decimal(value.substr(0, split), object, 20) ||
            !decimal(value.substr(split + 1), slot, 9) || !objects.insert(object).second || objects.size() > 256) {
            return Files::failure(rejected("The CONDITION surface bundle has invalid object bindings."));
        }
        slots.insert(slot);
    }
    if (slots.empty() || slots.size() > 5)
        return Files::failure(rejected("The web preview supports up to five authored PNG surfaces."));
    std::map<std::string, std::size_t> files{{"recipes.txt", 128U * 1024U}};
    for (const auto slot : slots) {
        files.emplace(std::to_string(slot) + ".material", 64U * 1024U);
        for (std::uint32_t channel = 0; channel < 3; ++channel) {
            const auto base = std::to_string(slot * 3U + channel);
            files.emplace(base + ".png", 4U * mib);
            files.emplace(base + ".mip", bundle_limit);
        }
    }
    return Files::success(std::move(files));
}

void append_size(Bytes& bytes, std::size_t size) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
        bytes.push_back(static_cast<std::uint8_t>(size >> shift));
    }
}

// Keep the result invisible until all bytes have been written. The destination
// is never replaced, even if another caller creates it after the preflight.
bool write_new(const fs::path& target, const Bytes& bytes) {
    auto staging = target;
    staging += ".partial";
    std::error_code ec;
    if (!fs::create_directory(staging, ec) || ec) return false;
    const auto temporary = staging / "source.cartopreview";
    bool published = false;
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        stream.close();
        if (stream) {
#ifdef _WIN32
            published = ::MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH) != 0;
#else
            fs::create_hard_link(temporary, target, ec);
            published = !ec;
#endif
        }
    }
    fs::remove(temporary, ec);
    fs::remove(staging, ec);
    return published;
}

} // namespace

core::Result<ConditionPreviewSourceReceipt> export_condition_preview_source(
    const fs::path& project_path, const fs::path& output, std::optional<std::uint64_t> expected_revision) {
    if (project_path.extension() != ".carto" || output.extension() != ".cartopreview" || fs::exists(output))
        return Receipt::failure(rejected("Choose a saved .carto and a new .cartopreview output path."));
    auto source = read_file(project_path, project_limit);
    if (!source) return Receipt::failure(source.error());
    // The browser preview reads project text, and the folder is bound to it.
    const auto text = project::ProjectDocument::read_file_text(
        std::string(source.value().begin(), source.value().end()));
    if (!text) return Receipt::failure(text.error());
    const Bytes project_bytes(text.value().begin(), text.value().end());
    const auto digest = assets::sha256(project_bytes);
    const auto doc = project::ProjectDocument::deserialize(
        {reinterpret_cast<const char*>(project_bytes.data()), project_bytes.size()});
    if (!doc) return Receipt::failure(doc.error());
    const auto revision = doc.value().revision().value();
    if (doc.value().schema_version() != 41 || revision == 0 || revision > max_browser_revision ||
        (expected_revision && *expected_revision != revision) || !doc.value().material_catalog().empty()) {
        return Receipt::failure(rejected("Choose the saved schema-41 revision with the original CONDITION surfaces."));
    }
    const auto validated = doc.value().validate();
    if (!validated) return Receipt::failure(validated.error());
    auto folder = project_path;
    folder.replace_extension(".surfaces");
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(folder, ec)) || ec)
        return Receipt::failure(rejected("The matching CONDITION .surfaces folder is unavailable."));
    auto bindings = read_file(folder / "bindings.txt", bindings_limit);
    if (!bindings) return Receipt::failure(bindings.error());
    const auto files = payload_files(bindings.value(), digest, revision);
    if (!files) return Receipt::failure(files.error());

    Bytes bundle{'C', 'T', 'O', 'C', 'O', 'N', 'D', '1'};
    append_size(bundle, project_bytes.size());
    append_size(bundle, bindings.value().size());
    bundle.insert(bundle.end(), project_bytes.begin(), project_bytes.end());
    bundle.insert(bundle.end(), bindings.value().begin(), bindings.value().end());
    for (const auto& [name, cap] : files.value()) {
        if (bundle.size() + 4U >= bundle_limit)
            return Receipt::failure(rejected("The preview bundle exceeds 12 MiB."));
        auto data = read_file(folder / name, std::min(cap, bundle_limit - bundle.size() - 4U));
        if (!data) return Receipt::failure(data.error());
        append_size(bundle, data.value().size());
        bundle.insert(bundle.end(), data.value().begin(), data.value().end());
    }
    if (!write_new(output, bundle))
        return Receipt::failure(rejected("Could not create the preview bundle. Choose a new file in a writable folder."));
    return Receipt::success({revision, digest, assets::sha256(bundle), bundle.size()});
}

} // namespace carto::io
