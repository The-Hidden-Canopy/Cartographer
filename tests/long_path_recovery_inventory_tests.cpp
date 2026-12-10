#include "application_access.hpp"

#include <carto/assets/blob_store.hpp>
#include <carto/core/filesystem.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace carto;

template <class T> void require_result(const core::Result<T>& result, const char* step) {
    if (!result) throw std::runtime_error(std::string(step) + ": " + result.error().message);
}

void exercise() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::current_path() / ("longpath-inventory-" + std::to_string(stamp));
    const auto parent = root / std::string(160, 'l') / std::string(80, 'p');
    std::error_code error;
    const auto native_parent = core::native_io_path(parent, error);
    if (error || !core::create_directories(native_parent, error) || error)
        throw std::runtime_error("create fixture directory: " + error.message());
    const auto path = parent / "long-journal.carto";
    application::ApplicationSession session;
    require_result(application::testing::dispatch(session, application::SaveProjectAction{path}), "save");
    require_result(application::testing::dispatch(session, application::CreateBoxAction{"First", {1, 1, 1}}), "first box");
    require_result(application::testing::dispatch(session, application::SaveProjectAction{}), "save first box");
    require_result(application::testing::dispatch(session, application::CreateBoxAction{"Recovered", {1, 1, 1}}), "second box");
    application::ApplicationSession reopened;
    require_result(application::testing::dispatch(reopened,
        application::OpenProjectAction{path, false, application::OpenProjectOptions{true}}), "reopen with recovery");
    assets::BlobStore store(parent / ".carto-assets" / "source-blobs");
    const auto orphan = store.put("unused long-path asset", "application/octet-stream");
    require_result(orphan, "write orphan");
    const auto snapshot = reopened.snapshot();
    const auto inventory = reopened.inspect_source_blob_store(snapshot.project_generation, snapshot.project_revision);
    require_result(inventory, "inspect inventory");
    if (std::find(inventory.value().orphan_candidates.begin(),
            inventory.value().orphan_candidates.end(), orphan.value().digest) ==
        inventory.value().orphan_candidates.end()) throw std::runtime_error("orphan not reported");
}
}

int main() {
    try { exercise(); std::cout << "long path inventory passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
