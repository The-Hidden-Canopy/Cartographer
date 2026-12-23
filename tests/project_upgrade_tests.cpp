// Opening an older .carto upgrades it, keeping the original; a file this
// build cannot upgrade is refused with the work needed, and never changed.
#include <sstream>
#include "application_access.hpp"

#include <carto/project/project.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#ifndef CARTO_FIRST_BLOCK_FIXTURE
#error "CARTO_FIRST_BLOCK_FIXTURE must name examples/first-block/first-block.carto"
#endif

namespace {
using carto::application::OpenProjectAction;
using carto::application::OpenProjectOptions;
using carto::project::ProjectDocument;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

std::string read(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::ostringstream bytes;
    bytes << input.rdbuf();
    return bytes.str();
}

void write(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << bytes;
    check(static_cast<bool>(output), "fixture write");
}

std::uint32_t header_schema(const std::string& text) {
    const auto version = ProjectDocument::read_schema_version(text);
    check(static_cast<bool>(version), "fixture header reads");
    return version.value();
}

struct TempDirectory {
    std::filesystem::path path;
    explicit TempDirectory(const char* name)
        : path(std::filesystem::temp_directory_path() /
               (std::string(name) + "-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        std::filesystem::create_directories(path);
    }
    ~TempDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

const std::string& original_fixture() {
    static const std::string bytes = read(CARTO_FIRST_BLOCK_FIXTURE);
    return bytes;
}

void older_project_is_upgraded_on_open_and_original_kept() {
    TempDirectory directory("carto-upgrade");
    const auto path = directory.path / "first-block.carto";
    write(path, original_fixture());
    const auto from = header_schema(original_fixture());
    check(from < ProjectDocument::kSchemaVersion, "fixture is an older schema");

    carto::application::ApplicationSession session;
    const auto opened = carto::application::testing::dispatch(session, OpenProjectAction{path});
    check(static_cast<bool>(opened), "older project opens");
    check(opened.value().project_upgrade.has_value(), "open reports the upgrade");
    const auto& upgrade = *opened.value().project_upgrade;
    check(upgrade.from_schema == from && upgrade.to_schema == ProjectDocument::kSchemaVersion,
          "upgrade names both schemas");
    check(upgrade.file_rewritten, "a plain project file is rewritten");
    check(header_schema(read(path)) == ProjectDocument::kSchemaVersion, "file now carries the current schema");
    check(upgrade.backup_path.filename() == "first-block.schema-" + std::to_string(from) + ".carto",
          "backup is named after the old schema");
    check(read(upgrade.backup_path) == original_fixture(), "backup holds the exact original bytes");
    check(!session.snapshot().dirty, "an upgraded open is saved, not dirty");
    const auto summary = carto::application::project_upgrade_summary(upgrade);
    check(summary.find("schema " + std::to_string(from)) != std::string::npos &&
              summary.find(upgrade.backup_path.filename().string()) != std::string::npos,
          "summary names the old schema and the backup");

    // The upgraded file reopens without another upgrade and keeps its content.
    carto::application::ApplicationSession reopened_session;
    const auto reopened = carto::application::testing::dispatch(reopened_session, OpenProjectAction{path});
    check(reopened && !reopened.value().project_upgrade.has_value(), "current file opens without an upgrade");
    const auto before = ProjectDocument::deserialize(original_fixture());
    const auto after = ProjectDocument::load(path);
    check(before && after && before.value().serialize() == after.value().serialize(),
          "upgrade changes the schema, not the project");

    // Upgrading another copy of the same original reuses the identical backup.
    write(path, original_fixture());
    carto::application::ApplicationSession again;
    const auto second = carto::application::testing::dispatch(again, OpenProjectAction{path});
    check(second && second.value().project_upgrade &&
              second.value().project_upgrade->backup_path == upgrade.backup_path,
          "identical backup is reused");

    // A different file already holding the backup name is never overwritten.
    write(upgrade.backup_path, "unrelated bytes");
    write(path, original_fixture());
    carto::application::ApplicationSession third;
    const auto numbered = carto::application::testing::dispatch(third, OpenProjectAction{path});
    check(numbered && numbered.value().project_upgrade &&
              numbered.value().project_upgrade->backup_path.filename() ==
                  "first-block.schema-" + std::to_string(from) + "-2.carto",
          "a taken backup name gets a numbered backup");
    check(read(upgrade.backup_path) == "unrelated bytes", "the unrelated file is untouched");
}

void upgrade_can_stay_in_memory() {
    TempDirectory directory("carto-upgrade-memory");
    const auto path = directory.path / "first-block.carto";
    write(path, original_fixture());
    OpenProjectOptions options;
    options.upgrade_older_schema = false;
    carto::application::ApplicationSession session;
    const auto opened = carto::application::testing::dispatch(session, OpenProjectAction{path, false, options});
    check(opened && opened.value().project_upgrade && !opened.value().project_upgrade->file_rewritten,
          "in-memory upgrade is reported");
    check(read(path) == original_fixture(), "file is unchanged when upgrading is off");
    for (const auto& entry : std::filesystem::directory_iterator(directory.path))
        check(entry.path().filename().string().find(".schema-") == std::string::npos,
              "no backup is written when upgrading is off");
    check(carto::application::project_upgrade_summary(*opened.value().project_upgrade).find("until you save") !=
              std::string::npos,
          "summary says the file changes on save");
}

void newer_project_is_explained_and_unchanged() {
    TempDirectory directory("carto-upgrade-newer");
    const auto path = directory.path / "future.carto";
    auto future = original_fixture();
    const auto header_end = future.find('\n');
    future.replace(0U, header_end, "CARTOGRAPHER_PROJECT 99");
    write(path, future);
    carto::application::ApplicationSession session;
    const auto refused = carto::application::testing::dispatch(session, OpenProjectAction{path});
    check(!refused, "newer schema is refused");
    const auto& message = refused.error().message;
    check(refused.error().code == carto::core::ErrorCode::version_mismatch, "newer schema is a version mismatch");
    check(message.find("schema 99") != std::string::npos && message.find("newer") != std::string::npos &&
              message.find("not changed") != std::string::npos,
          "message names the schema, why, and that nothing changed");
    check(read(path) == future, "newer file is unchanged");
}

void unreadable_older_project_names_the_migration_needed() {
    // A schema 8 header over a current body: schema 8 has no SOURCE_NAMESPACE
    // record, so the reader finds data it cannot place.
    TempDirectory directory("carto-upgrade-unreadable");
    const auto path = directory.path / "old.carto";
    const auto current = ProjectDocument::deserialize(original_fixture());
    check(static_cast<bool>(current), "fixture deserializes");
    auto text = current.value().serialize();
    text.replace(0U, text.find('\n'), "CARTOGRAPHER_PROJECT 8");
    write(path, text);
    carto::application::ApplicationSession session;
    const auto refused = carto::application::testing::dispatch(session, OpenProjectAction{path});
    check(!refused, "unreadable older schema is refused");
    const auto& message = refused.error().message;
    check(message.find("schema 8") != std::string::npos && message.find("migration") != std::string::npos &&
              message.find("not changed") != std::string::npos,
          "message names the schema and the migration needed");
    check(read(path) == text, "unreadable file is unchanged");
    check(!std::filesystem::exists(directory.path / "old.schema-8.carto"), "no backup for a refused open");
}

void not_a_project_is_named() {
    const auto version = ProjectDocument::read_schema_version("PLY\nformat ascii 1.0\n");
    check(!version && version.error().message.find("not a Cartographer project") != std::string::npos,
          "a non-project file is named as such");
}

} // namespace

int main() {
    try {
        older_project_is_upgraded_on_open_and_original_kept();
        upgrade_can_stay_in_memory();
        newer_project_is_explained_and_unchanged();
        unreadable_older_project_names_the_migration_needed();
        not_a_project_is_named();
    } catch (const std::exception& error) {
        std::cerr << "project upgrade tests failed: " << error.what() << '\n';
        return 1;
    }
    std::cout << "project upgrade tests passed\n";
    return 0;
}
