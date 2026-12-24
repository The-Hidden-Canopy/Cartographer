#include <carto/character/gait.hpp>
#include <carto/io/surface_library.hpp>
#include <carto/procedural/surface_asset.hpp>
#include <carto/io/obj.hpp>
#include <carto/io/builtin_provider.hpp>
#include <carto/io/ply.hpp>
#include <carto/io/stl.hpp>
#include <carto/io/gltf_export.hpp>
#include <carto/io/condition_preview_source.hpp>
#include <carto/io/gltf_scene_import.hpp>
#include <carto/application/application.hpp>
#include <carto/ui/ui.hpp>
#if CARTO_CLI_HAS_D3D12_BAKE
#include <carto/d3d12/bake_graph.hpp>
#endif
#include <carto/assets/blob_store.hpp>
#include <carto/geometry/primitives.hpp>
#include <carto/journal/journal.hpp>
#include <carto/production/bake_graph.hpp>
#include <carto/production/garment_asset.hpp>
#include <carto/production/exact_tile_cache.hpp>
#include <carto/production/authoring_material_bake.hpp>
#include <carto/production/preparation_operation.hpp>
#include <carto/production/preparation_scope.hpp>
#include <carto/production/prepared_publication.hpp>
#include <carto/providers/registry.hpp>
#include <carto/plugin_package/install.hpp>
#include <carto/procedural/inspection.hpp>
#include <carto/procedural/journal.hpp>
#include <carto/procedural/recipe.hpp>
#include <carto/project/project.hpp>
#include <carto/project/condition_link_guard.hpp>
#if defined(CARTO_HAS_SURFACE_PROVIDER)
#include <carto/surface_provider_factory.hpp>
#endif
#if defined(CARTO_CLI_HAS_LINKED_SCENE_PROVIDER)
#include <carto/linked_scene_provider_factory.hpp>
#endif
#include <carto/project/transaction.hpp>
#include <carto/web_geometry/compiler.hpp>
#include <carto/web_geometry/package.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <stop_token>
#include <utility>
#include <vector>

namespace {

using carto::core::Result;

constexpr std::uintmax_t kFunctionalGenomeExchangeMaxBytes = 8U * 1024U * 1024U;
constexpr std::uintmax_t kAnatomyProviderCandidateMaxBytes = 8U * 1024U * 1024U;
constexpr std::uintmax_t kSequenceGenomeFastaMaxBytes = 20U * 1024U * 1024U;
constexpr std::uintmax_t kSequenceGenomeVcfMaxBytes = 20U * 1024U * 1024U;
constexpr std::uintmax_t kSequenceGenomeGff3MaxBytes = 20U * 1024U * 1024U;
constexpr std::uintmax_t kSequenceGenomeBed6MaxBytes = 20U * 1024U * 1024U;
constexpr std::uintmax_t kSequenceGenomeGtfMaxBytes = 20U * 1024U * 1024U;
constexpr std::uintmax_t kLineageNewickMaxBytes = 4U * 1024U * 1024U;
constexpr std::uintmax_t kAnatomyOntologyTableMaxBytes = 4U * 1024U * 1024U;
constexpr std::uintmax_t kMorphologyLandmarkSetMaxBytes = 16U * 1024U * 1024U;
constexpr std::uintmax_t kBakeTileCacheMaxBytes =
    carto::production::kMaxBakeTextureTexels * 4U + 64U * 1024U;

void print_error(const carto::core::Diagnostic& diagnostic) {
    std::cerr << "error[" << carto::core::error_code_name(diagnostic.code) << "]: "
              << diagnostic.message << '\n';
    for (const auto& context : diagnostic.context) {
        std::cerr << "  context: " << context << '\n';
    }
}

Result<std::string> read_bounded_text(
    const std::filesystem::path& path,
    std::uintmax_t maximum_bytes,
    std::string_view label) {
    std::error_code status_error;
    const auto bytes = std::filesystem::file_size(path, status_error);
    if (status_error) {
        return Result<std::string>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "unable to inspect " + std::string(label) + " size"));
    }
    if (bytes > maximum_bytes) {
        return Result<std::string>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::validation_failed,
            std::string(label) + " exceeds its safety limit"));
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return Result<std::string>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "unable to open " + std::string(label) + " for reading"));
    }
    std::string contents(static_cast<std::size_t>(bytes), '\0');
    if (bytes != 0U) {
        input.read(contents.data(), static_cast<std::streamsize>(bytes));
    }
    if (input.gcount() != static_cast<std::streamsize>(bytes) ||
        (!input.good() && !input.eof())) {
        return Result<std::string>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "failed while reading " + std::string(label)));
    }
    return Result<std::string>::success(std::move(contents));
}

Result<bool> path_entry_exists_no_follow(
    const std::filesystem::path& path,
    std::string_view label) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory ||
        (!error && status.type() == std::filesystem::file_type::not_found)) {
        return Result<bool>::success(false);
    }
    if (error) {
        return Result<bool>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "unable to inspect " + std::string(label) + " path"));
    }
    return Result<bool>::success(true);
}

Result<void> require_nonsymlink_directory(
    const std::filesystem::path& path,
    std::string_view label) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || status.type() != std::filesystem::file_type::directory ||
        std::filesystem::is_symlink(status)) {
        return Result<void>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::validation_failed,
            std::string(label) + " must be a real directory, not a symlink"));
    }
    return Result<void>::success();
}

Result<void> require_nonsymlink_regular_file(
    const std::filesystem::path& path,
    std::string_view label) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || status.type() != std::filesystem::file_type::regular ||
        std::filesystem::is_symlink(status)) {
        return Result<void>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::validation_failed,
            std::string(label) + " must be a regular file, not a symlink"));
    }
    return Result<void>::success();
}

Result<std::vector<std::uint8_t>> read_bounded_bytes(
    const std::filesystem::path& path,
    std::uintmax_t maximum_bytes,
    std::string_view label) {
    std::error_code status_error;
    const auto file_bytes = std::filesystem::file_size(path, status_error);
    if (status_error) {
        return Result<std::vector<std::uint8_t>>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "unable to inspect " + std::string(label) + " size"));
    }
    if (file_bytes > maximum_bytes || file_bytes >
            std::numeric_limits<std::size_t>::max() || file_bytes >
            static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max())) {
        return Result<std::vector<std::uint8_t>>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::validation_failed,
            std::string(label) + " exceeds its safety limit"));
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return Result<std::vector<std::uint8_t>>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "unable to open " + std::string(label) + " for reading"));
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(file_bytes));
    if (file_bytes != 0U) {
        input.read(reinterpret_cast<char*>(bytes.data()),
            static_cast<std::streamsize>(file_bytes));
    }
    if (input.gcount() != static_cast<std::streamsize>(file_bytes) ||
        (!input.good() && !input.eof())) {
        return Result<std::vector<std::uint8_t>>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "failed while reading " + std::string(label)));
    }
    const int trailing_byte = input.peek();
    if (trailing_byte != std::char_traits<char>::eof()) {
        return Result<std::vector<std::uint8_t>>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::stale_data,
            std::string(label) + " changed size while being read"));
    }
    if (input.bad()) {
        return Result<std::vector<std::uint8_t>>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "failed while checking " + std::string(label) + " size"));
    }
    return Result<std::vector<std::uint8_t>>::success(std::move(bytes));
}

Result<void> write_new_text_atomically(
    const std::filesystem::path& path,
    std::string_view contents,
    std::string_view label) {
    if (path.empty() || path.filename().empty()) {
        return Result<void>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::invalid_argument,
            std::string(label) + " path must name a file"));
    }
    const auto parent = path.parent_path();
    std::error_code parent_error;
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, parent_error) || parent_error ||
         !std::filesystem::is_directory(parent, parent_error) || parent_error)) {
        return Result<void>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            std::string(label) + " parent directory is unavailable"));
    }
    std::error_code exists_error;
    if (std::filesystem::exists(path, exists_error) || exists_error) {
        return Result<void>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::invalid_state,
            std::string(label) + " refuses to overwrite an existing file"));
    }

    auto temporary = path;
    temporary += ".cartographer-tmp";
    std::error_code temporary_error;
    if (std::filesystem::exists(temporary, temporary_error) || temporary_error) {
        return Result<void>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::invalid_state,
            std::string(label) + " temporary output already exists"));
    }
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) {
        return Result<void>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "unable to open " + std::string(label) + " temporary output"));
    }
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    output.flush();
    if (!output) {
        output.close();
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return Result<void>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "failed while writing " + std::string(label) + " temporary output"));
    }
    output.close();
    if (!output) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return Result<void>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "failed while closing " + std::string(label) + " temporary output"));
    }
    std::error_code rename_error;
    std::filesystem::rename(temporary, path, rename_error);
    if (rename_error) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return Result<void>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::io_error,
            "atomic " + std::string(label) + " replacement failed"));
    }
    return Result<void>::success();
}

Result<void> write_new_bytes_atomically(
    const std::filesystem::path& path,
    std::span<const std::uint8_t> bytes,
    std::string_view label) {
    const std::string_view contents = bytes.empty()
        ? std::string_view{}
        : std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return write_new_text_atomically(path, contents, label);
}

Result<std::optional<carto::production::BakeTileArtifactCacheEntry>>
read_bake_tile_cache_entry(
    const std::filesystem::path& path,
    std::uintmax_t maximum_bytes) {
    std::error_code status_error;
    const auto status = std::filesystem::symlink_status(path, status_error);
    if (status_error == std::errc::no_such_file_or_directory ||
        (!status_error && status.type() == std::filesystem::file_type::not_found)) {
        return Result<std::optional<carto::production::BakeTileArtifactCacheEntry>>::success(
            std::nullopt);
    }
    if (status_error) {
        return Result<std::optional<carto::production::BakeTileArtifactCacheEntry>>::failure(
            carto::core::Diagnostic(carto::core::ErrorCode::io_error,
                "unable to inspect bake tile cache entry"));
    }
    if (std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status)) {
        return Result<std::optional<carto::production::BakeTileArtifactCacheEntry>>::failure(
            carto::core::Diagnostic(carto::core::ErrorCode::validation_failed,
                "bake tile cache entry must be a regular, non-symlink file"));
    }
    auto bytes = read_bounded_bytes(path, maximum_bytes,
        "bake tile cache entry");
    if (!bytes) {
        return Result<std::optional<carto::production::BakeTileArtifactCacheEntry>>::failure(
            bytes.error());
    }
    auto entry = carto::production::BakeTileArtifactCacheEntry::deserialize(
        bytes.value());
    if (!entry) {
        return Result<std::optional<carto::production::BakeTileArtifactCacheEntry>>::failure(
            entry.error().with_context("reading bake tile cache entry"));
    }
    std::vector<std::uint8_t>().swap(bytes.value());
    return Result<std::optional<carto::production::BakeTileArtifactCacheEntry>>::success(
        std::optional<carto::production::BakeTileArtifactCacheEntry>(
            std::move(entry.value())));
}

std::filesystem::path::string_type fold_path_component(
    const std::filesystem::path& component) {
    auto folded = component.native();
#if defined(_WIN32)
    using PathCharacter = std::filesystem::path::value_type;
    for (PathCharacter& character : folded) {
        if (character >= static_cast<PathCharacter>('A') &&
            character <= static_cast<PathCharacter>('Z')) {
            character = static_cast<PathCharacter>(character +
                static_cast<PathCharacter>('a' - 'A'));
        }
    }
#endif
    return folded;
}

bool paths_overlap(const std::filesystem::path& left,
    const std::filesystem::path& right) {
    auto left_part = left.begin();
    auto right_part = right.begin();
    const auto left_end = left.end();
    const auto right_end = right.end();
    while (left_part != left_end && right_part != right_end) {
        if (fold_path_component(*left_part) != fold_path_component(*right_part)) {
            return false;
        }
        ++left_part;
        ++right_part;
    }
    return true;
}

Result<carto::scientific::FunctionalGenomeExchange> load_functional_genome_exchange(
    const std::filesystem::path& path) {
    const auto contents = read_bounded_text(
        path, kFunctionalGenomeExchangeMaxBytes, "functional genome exchange");
    if (!contents) {
        return Result<carto::scientific::FunctionalGenomeExchange>::failure(contents.error());
    }
    const auto exchange = carto::scientific::FunctionalGenomeExchange::deserialize(contents.value());
    if (!exchange) {
        return Result<carto::scientific::FunctionalGenomeExchange>::failure(
            exchange.error().with_context("functional genome exchange input"));
    }
    return exchange;
}

Result<carto::scientific::AnatomyProviderCandidate> load_anatomy_provider_candidate(
    const std::filesystem::path& path) {
    const auto contents = read_bounded_text(
        path, kAnatomyProviderCandidateMaxBytes, "anatomy provider candidate");
    if (!contents) {
        return Result<carto::scientific::AnatomyProviderCandidate>::failure(contents.error());
    }
    const auto candidate = carto::scientific::AnatomyProviderCandidate::deserialize(contents.value());
    if (!candidate) {
        return Result<carto::scientific::AnatomyProviderCandidate>::failure(
            candidate.error().with_context("anatomy provider candidate input"));
    }
    return candidate;
}

Result<std::uint64_t> parse_gene_id_argument(std::string_view text) {
    std::uint64_t value = 0U;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value == 0U) {
        return Result<std::uint64_t>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::invalid_argument,
            "functional genome gene id must be a non-zero unsigned integer"));
    }
    return Result<std::uint64_t>::success(value);
}

Result<std::uint64_t> parse_mesh_asset_id_argument(std::string_view text) {
    std::uint64_t value = 0U;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value == 0U) {
        return Result<std::uint64_t>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::invalid_argument,
            "export mesh asset id must be a non-zero unsigned integer"));
    }
    return Result<std::uint64_t>::success(value);
}

Result<double> parse_finite_double_argument(std::string_view text) {
    const std::string token(text);
    char* end = nullptr;
    const double value = std::strtod(token.c_str(), &end);
    if (end != token.c_str() + token.size() || !std::isfinite(value)) {
        return Result<double>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::invalid_argument,
            "functional genome gene value must be a finite number"));
    }
    return Result<double>::success(value);
}

Result<std::uint64_t> parse_bake_u64_argument(
    std::string_view text,
    std::string_view label) {
    std::uint64_t value = 0U;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
        return Result<std::uint64_t>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::invalid_argument,
            std::string(label) + " must be an unsigned integer"));
    }
    return Result<std::uint64_t>::success(value);
}

Result<std::uint32_t> parse_bake_u32_argument(
    std::string_view text,
    std::string_view label) {
    const auto value = parse_bake_u64_argument(text, label);
    if (!value || value.value() > std::numeric_limits<std::uint32_t>::max()) {
        return Result<std::uint32_t>::failure(value
            ? carto::core::Diagnostic(carto::core::ErrorCode::invalid_argument,
                std::string(label) + " exceeds the supported unsigned integer range")
            : value.error());
    }
    return Result<std::uint32_t>::success(static_cast<std::uint32_t>(value.value()));
}

Result<double> parse_bake_positive_double_argument(
    std::string_view text,
    std::string_view label) {
    const std::string token(text);
    char* end = nullptr;
    const double value = std::strtod(token.c_str(), &end);
    if (end != token.c_str() + token.size() || !std::isfinite(value) || value <= 0.0) {
        return Result<double>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::invalid_argument,
            std::string(label) + " must be finite and positive"));
    }
    return Result<double>::success(value);
}

int demo(const std::filesystem::path& path) {
    carto::application::ApplicationSession session;
    auto created_project = carto::application::HumanApplicationAccess::dispatch(
        session, carto::application::NewProjectAction{"Cartographer 0.1 sample"});
    if (!created_project) {
        print_error(created_project.error());
        return EXIT_FAILURE;
    }
    auto baseline = carto::application::HumanApplicationAccess::dispatch(
        session, carto::application::SaveProjectAction{path, {}, {}, {}, false});
    if (!baseline) {
        print_error(baseline.error());
        return EXIT_FAILURE;
    }
    auto created_object = carto::application::HumanApplicationAccess::dispatch(
        session, carto::application::CreateBoxAction{"Cube", {2.0, 2.0, 2.0}});
    if (!created_object) {
        print_error(created_object.error());
        return EXIT_FAILURE;
    }
    auto receipt = carto::application::HumanApplicationAccess::dispatch(
        session, carto::application::SaveProjectAction{});
    if (!receipt) {
        print_error(receipt.error());
        return EXIT_FAILURE;
    }
    const auto snapshot = session.snapshot();
    std::cout << "created " << path << "\n"
              << "objects=" << snapshot.objects.size() << " revision="
              << snapshot.project_revision.value() << " journaled=true"
              << "\n";
    return EXIT_SUCCESS;
}

carto::core::Result<carto::scientific::ScientificModel> build_scientific_demo_model(
    bool include_landmarks = true) {
    using namespace carto::scientific;
    const Provenance provenance{
        "local://cartographer/scientific-demo", "2026-10-03", "CC0-1.0",
        "cartographer-cli", "2026-10-03T00:00:00Z", std::nullopt};
    const std::string fixture_source = "CARTOGRAPHER_SCIENTIFIC_DEMO_INPUT 1\n";
    const auto* fixture_bytes = reinterpret_cast<const std::uint8_t*>(fixture_source.data());
    const auto fixture_source_digest = carto::assets::sha256(
        std::span<const std::uint8_t>{fixture_bytes, fixture_source.size()});

    ScientificModel model;

    if (auto result = model.insert_parameter(Parameter{
            ParameterId{1U}, "growth-rate", "1/s", 0.5, 0.0, 1.0, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.insert_field(Field{
            FieldId{1U}, FieldKind::scalar, Association::continuous, "normalized",
            "paired-local", "stage:1", std::nullopt, std::nullopt,
            "cartographer-local-preview", std::nullopt, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    MorphologyModel morphology;
    morphology.organism_identity = "Cartographer scientific demo organism";
    morphology.body_plan = "bilateral-demo";
    morphology.axes = {"anterior-posterior", "dorsal-ventral"};
    morphology.symmetry = "bilateral";
    if (auto result = morphology.insert_structure(MorphologyStructure{
            StructureId{1U}, "appendage", std::nullopt, "left", "stage:0",
            GeometryBinding{"mesh", "mesh://scientific-demo/left"}, "paired-local",
            include_landmarks ? std::vector<LandmarkId>{LandmarkId{1U}} : std::vector<LandmarkId>{},
            "authored", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = morphology.insert_structure(MorphologyStructure{
            StructureId{2U}, "appendage", std::nullopt, "right", "stage:0",
            GeometryBinding{"mesh", "mesh://scientific-demo/right"}, "paired-local",
            include_landmarks ? std::vector<LandmarkId>{LandmarkId{2U}} : std::vector<LandmarkId>{},
            "authored", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (include_landmarks) {
        if (auto result = morphology.insert_landmark(MorphologyLandmark{
                LandmarkId{1U}, "tip", StructureId{1U}, {0.0, 0.0, 0.0}, "paired-local", provenance});
            !result) {
            return carto::core::Result<ScientificModel>::failure(result.error());
        }
        if (auto result = morphology.insert_landmark(MorphologyLandmark{
                LandmarkId{2U}, "tip", StructureId{2U}, {0.2, 0.0, 0.0}, "paired-local", provenance});
            !result) {
            return carto::core::Result<ScientificModel>::failure(result.error());
        }
    }
    if (auto result = morphology.insert_growth_domain(MorphologyGrowthDomain{
            GrowthDomainId{1U}, StructureId{2U}, FieldId{1U}, {1.0, 0.0, 0.0}, 0.5,
            {1.0, 0.5, 0.25}, 2.0, "stage:1", "stage:2", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_morphology(std::move(morphology)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    FunctionalGenome genome;
    genome.schema = "cartographer.functional-genome.v2";
    genome.developmental_program_reference = "program://scientific-demo";
    genome.lineage_reference = "lineage://scientific-demo";
    if (auto result = genome.insert_gene(FunctionalGene{
            GeneId{1U}, "growth-rate", "developmental", "continuous", 0.5, "1/s", 0.0, 1.0,
            "bounded", "inherited", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = genome.insert_gene(FunctionalGene{
            GeneId{2U}, "chemical-sensitivity", "sensory", "continuous", 0.75, "normalized",
            0.0, 1.0, "bounded", "inherited", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_functional_genome(std::move(genome)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    DevelopmentalProgram program;
    program.schema = "cartographer.developmental-program.v1";
    program.reference = "program://scientific-demo";
    program.description = "deterministic authoring fixture";
    if (auto result = program.insert_stage(DevelopmentStage{
            StageId{1U}, 0U, "formation", "always", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = program.insert_stage(DevelopmentStage{
            StageId{2U}, 1U, "sensory differentiation", "growth-rate > 0", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = program.insert_instruction(DevelopmentInstruction{
            InstructionId{1U}, StageId{1U}, "instantiate", "morphogenesis", "always",
            {ParameterId{1U}},
            {StructureId{1U}}, {}, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = program.insert_instruction(DevelopmentInstruction{
            InstructionId{2U}, StageId{2U}, "differentiate", "morphogenesis", "growth-rate > 0",
            {ParameterId{1U}},
            {}, {StructureId{2U}}, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_developmental_program(std::move(program)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    DevelopmentalTrace trace;
    trace.program_reference = "program://scientific-demo";
    trace.genome_reference = "program://scientific-demo";
    if (auto result = trace.insert_entry(DevelopmentTraceEntry{
            TraceId{1U}, StageId{1U}, InstructionId{1U}, {StructureId{1U}}, {},
            "receipt://scientific-demo/formation", provenance, TissueRegionId{1U}, {0.5},
            std::nullopt, std::nullopt}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = trace.insert_entry(DevelopmentTraceEntry{
            TraceId{2U}, StageId{2U}, InstructionId{2U}, {}, {StructureId{2U}},
            "receipt://scientific-demo/differentiation", provenance, TissueRegionId{1U}, {0.75},
            std::nullopt, std::nullopt}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_developmental_trace(std::move(trace)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    LineageGraph lineage;
    for (std::uint64_t generation = 0U; generation <= 100U; ++generation) {
        const LineageId lineage_id{generation + 1U};
        const std::optional<LineageId> parent = generation == 0U
            ? std::nullopt
            : std::optional<LineageId>{LineageId{generation}};
        if (auto result = lineage.insert_node(LineageNode{
                lineage_id, parent, std::nullopt, generation, std::nullopt, std::nullopt,
                provenance, {}}); !result) {
            return carto::core::Result<ScientificModel>::failure(result.error());
        }
        if (generation > 0U) {
            if (auto result = lineage.insert_mutation(MutationReceipt{
                    MutationId{generation}, LineageId{generation}, lineage_id,
                    std::nullopt, std::nullopt, 42000U + generation,
                    "deterministic-fixture-adjustment", {GeneId{1U}}, {InstructionId{2U}}, {},
                    "authored receipt; not executed", provenance}); !result) {
                return carto::core::Result<ScientificModel>::failure(result.error());
            }
        }
    }
    if (auto result = model.set_lineage_graph(std::move(lineage)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    MorphometricModel morphometrics;
    if (auto result = morphometrics.insert_signature(MorphologySignature{
            SignatureId{1U}, StructureId{1U}, "landmark-length", "paired-local", "unit-norm",
            {1.0}, {"length"}, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = morphometrics.insert_signature(MorphologySignature{
            SignatureId{2U}, StructureId{2U}, "landmark-length", "paired-local", "unit-norm",
            {1.2}, {"length"}, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = morphometrics.insert_comparison(MorphologyComparison{
            ComparisonId{1U}, StructureId{1U}, StructureId{2U}, "provider-euclidean", 0.2,
            1.0 / 1.2, SignatureId{1U}, SignatureId{2U}, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_morphometrics(std::move(morphometrics)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    SequenceGenome sequence;
    sequence.schema = "cartographer.sequence-genome.v3";
    sequence.assembly = "scientific-demo-assembly";
    sequence.sample_reference = "sample://scientific-demo";
    sequence.source_digest = fixture_source_digest;
    if (auto result = sequence.insert_contig(SequenceContig{
            ContigId{1U}, "chr-demo", "ACGT", std::nullopt, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = sequence.insert_variant(SequenceVariant{
            VariantId{1U}, ContigId{1U}, 1U, "C", "T", "SNV", provenance, ""}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (include_landmarks) {
        if (auto result = sequence.insert_feature(SequenceFeature{
                SequenceFeatureId{1U}, ContigId{1U}, 0U, 3U, "gene", "demo", 0.75, "+",
                std::nullopt, "demo-gene", {{"Name", "demo gene"}}, provenance}); !result) {
            return carto::core::Result<ScientificModel>::failure(result.error());
        }
        if (auto result = sequence.insert_feature(SequenceFeature{
                SequenceFeatureId{2U}, ContigId{1U}, 1U, 4U, "CDS", "demo", std::nullopt, "+",
                std::uint8_t{0}, "", {{"Note", "demo annotation"}}, provenance}); !result) {
            return carto::core::Result<ScientificModel>::failure(result.error());
        }
    }
    if (auto result = model.set_sequence_genome(std::move(sequence)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    AnatomyModel anatomy;
    anatomy.schema = "cartographer.anatomy.v1";
    if (auto result = anatomy.insert_term(AnatomyTerm{
            AnatomyTermId{1U}, "demo", "appendage", "Demo appendage", "organ", std::nullopt,
            "authored fixture term", provenance, "cartographer-demo-1", "demo-release-1"}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = anatomy.insert_part(AnatomyPart{
            AnatomyPartId{1U}, StructureId{1U}, AnatomyTermId{1U}, std::nullopt, "body", provenance});
        !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = anatomy.insert_tissue_region(TissueRegion{
            TissueRegionId{1U}, "muscle", StructureId{2U}, std::nullopt,
            "density=1;elasticity=0.5", "stage:1", "stage:1",
            GeometryBinding{"surface", "mesh://scientific-demo/right"}, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_anatomy(std::move(anatomy)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    FieldVisualizationModel field_visualizations;
    field_visualizations.schema = "cartographer.field-visualizations.v1";
    if (auto result = field_visualizations.insert_visualization(FieldVisualization{
            VisualizationId{1U}, FieldId{1U}, std::nullopt, "scalar", "viridis", 0.0, 1.0,
            "stage:1", true, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_field_visualizations(std::move(field_visualizations)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    ScientificImportLedger imports;
    if (auto result = imports.insert_receipt(ScientificImportReceipt{
            ImportId{1U}, "scientific-fixture", "local://cartographer/scientific-demo/input",
            "cartographer-local-preview", fixture_source_digest, 3U, 2U,
            {"fixture input only"}, {"units normalized"}, provenance,
            {{"record:1", "preserved", "field:growth-rate", "direct authored mapping"},
             {"record:2", "converted", "field:chemical-sensitivity", "normalized units"},
             {"record:3", "ignored", "", "fixture metadata only"}}}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_import_ledger(std::move(imports)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    GeneRegulatoryNetwork regulatory;
    regulatory.schema = "cartographer.gene-regulatory.v1";
    regulatory.reference = "local://cartographer/scientific-demo/regulation";
    regulatory.status = "deterministic_preview";
    regulatory.provenance = provenance;
    if (auto result = regulatory.insert_element(RegulatoryElement{
            RegulatoryElementId{1U}, GeneId{1U}, "sensor enhancer", "enhancer",
            "local://cartographer/scientific-demo/enhancer-1", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = regulatory.insert_edge(RegulatoryEdge{
            RegulatoryEdgeId{1U}, GeneId{1U}, GeneId{2U}, RegulatoryElementId{1U},
            "activation", "growth-rate > 0", StageId{1U}, provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = regulatory.insert_expression(SpatialExpression{
            ExpressionId{1U}, GeneId{2U}, std::nullopt, std::nullopt, FieldId{1U}, StageId{1U},
            "continuous_field", 0.5, "", "normalized", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_gene_regulatory_network(std::move(regulatory)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    const auto external_digest = carto::assets::Sha256Digest::from_hex(
        "1111111111111111111111111111111111111111111111111111111111111111");
    const auto expected_digest = carto::assets::Sha256Digest::from_hex(
        "2222222222222222222222222222222222222222222222222222222222222222");
    if (!external_digest || !expected_digest) {
        return carto::core::Result<ScientificModel>::failure(
            carto::core::Diagnostic{carto::core::ErrorCode::validation_failed,
                                    "invalid demo replay digest"});
    }
    ScientificReplayCapsuleModel replay;
    replay.schema = "cartographer.scientific-replay.v1";
    replay.reference = "local://cartographer/scientific-demo/replay";
    replay.status = "authoring_capsule";
    replay.provenance = provenance;
    if (auto result = replay.insert_capsule(ScientificReplayCapsule{
            ReplayId{1U}, carto::core::Revision{1U}, "not-executed-reference", "not-run",
            {42U, 7U}, {ParameterId{1U}}, {external_digest.value()}, {expected_digest.value()},
            provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_replay_capsules(std::move(replay)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    const auto source_manifest_digest = carto::assets::Sha256Digest::from_hex(
        "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc");
    const auto geometry_digest = carto::assets::Sha256Digest::from_hex(
        "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd");
    if (!source_manifest_digest || !geometry_digest) {
        return carto::core::Result<ScientificModel>::failure(
            carto::core::Diagnostic{carto::core::ErrorCode::validation_failed,
                                    "invalid demo anatomy candidate digest"});
    }
    AnatomyProviderManifest provider_manifest;
    provider_manifest.schema = "cartographer.anatomy-provider-manifest.v1";
    provider_manifest.provider = "cartographer-candidate-adapter";
    provider_manifest.publication_reference =
        "candidate://cartographer/scientific-demo/anatomy";
    provider_manifest.status = "candidate";
    provider_manifest.source_model_revision = carto::core::Revision{1U};
    provider_manifest.source_manifest_digest = source_manifest_digest.value();
    provider_manifest.provenance = provenance;
    if (auto result = provider_manifest.insert_binding(AnatomyProviderBinding{
            AnatomyBindingId{1U}, AnatomyPartId{1U}, "demo:appendage", "right",
            GeometryBinding{"mesh", "candidate://cartographer/scientific-demo/right"},
            "fixture-2026.10", "CC0-1.0", geometry_digest.value(), "demo-material",
            "local://cartographer/scientific-demo/edit/1", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_anatomy_provider_manifest(std::move(provider_manifest)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    PhenotypeCapabilityModel phenotype;
    phenotype.schema = "cartographer.phenotype-capabilities.v1";
    phenotype.compilation_reference = "local://cartographer/scientific-demo";
    phenotype.status = "deterministic_preview";
    phenotype.provenance = provenance;
    if (auto result = phenotype.insert_capability(PhenotypeCapability{
            CapabilityId{1U}, "chemical sensing", "sensory", "present", 0.75, "normalized",
            {StructureId{2U}}, {GeneId{2U}}, {InstructionId{2U}}, {TraceId{2U}},
            "deterministic fixture: gene 2 -> instruction 2 -> structure 2", provenance}); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    if (auto result = model.set_phenotype_capabilities(std::move(phenotype)); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }

    if (auto result = model.validate(); !result) {
        return carto::core::Result<ScientificModel>::failure(result.error());
    }
    return carto::core::Result<ScientificModel>::success(std::move(model));
}

int scientific_demo(const std::filesystem::path& path) {
    carto::project::ProjectDocument document;
    std::filesystem::path journal_path = path;
    journal_path += ".journal";
    if (std::filesystem::exists(path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: scientific demo refuses to overwrite an existing project or journal: "
                  << path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "scientific-demo");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    auto model = build_scientific_demo_model(true);
    if (!model) {
        print_error(model.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model.value())); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto committed = transaction.value().commit("scientific.demo.bind");
    if (!committed) {
        print_error(committed.error());
        return EXIT_FAILURE;
    }
    const auto saved = document.save_atomic(path);
    if (!saved) {
        print_error(saved.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(path);
    if (!reopened) {
        print_error(reopened.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = reopened.value().scientific_model();
    const auto bilateral = scientific.morphology()->preview_bilateral_landmarks(
        carto::scientific::StructureId{1U}, carto::scientific::StructureId{2U});
    const auto signature = scientific.morphometrics()->preview_signature_comparison(
        carto::scientific::SignatureId{1U}, carto::scientific::SignatureId{2U});
    const auto impact = scientific.build_developmental_instruction_impact(
        carto::scientific::InstructionId{2U});
    const auto capability = scientific.phenotype_capabilities()->trace(
        carto::scientific::CapabilityId{1U});
    if (!bilateral || !signature || !impact || !capability) {
        if (!bilateral) print_error(bilateral.error());
        if (!signature) print_error(signature.error());
        if (!impact) print_error(impact.error());
        if (!capability) print_error(capability.error());
        return EXIT_FAILURE;
    }
    std::cout << "created " << path << "\n"
              << "scientific_revision=" << reopened.value().revision().value()
              << " structures=" << scientific.morphology()->structures().size()
              << " genes=" << scientific.functional_genome()->genes().size()
              << " variants=" << scientific.sequence_genome()->variants().size()
              << " landmark_rms=" << bilateral.value().rms_distance
              << " signature_distance=" << signature.value().distance
              << " impacted_structures=" << impact.value().observed_modifies.size()
              << " lineage_generations=" << scientific.lineage_graph()->nodes().size()
              << " lineage_mutations=" << scientific.lineage_graph()->mutations().size()
              << " capability=" << capability.value().name
              << " journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int scientific_reference_demo(const std::filesystem::path& path) {
    carto::project::ProjectDocument document;
    std::filesystem::path journal_path = path;
    journal_path += ".journal";
    if (std::filesystem::exists(path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: scientific reference demo refuses to overwrite an existing project or journal: "
                  << path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "scientific-reference-demo");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    auto model = build_scientific_demo_model(false);
    if (!model) {
        print_error(model.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model.value())); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().commit("scientific.reference_demo.bind"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = document.save_atomic(path); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(path);
    if (!reopened || !reopened.value().scientific_model().morphology().has_value() ||
        !reopened.value().scientific_model().morphology()->landmarks().empty()) {
        if (!reopened) print_error(reopened.error());
        else std::cerr << "error: scientific reference demo reopened with landmark records\n";
        return EXIT_FAILURE;
    }
    std::cout << "created " << path
              << " structures=" << reopened.value().scientific_model().morphology()->structures().size()
              << " landmarks=0 journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int validate(const std::filesystem::path& path) {
    auto document = carto::project::ProjectDocument::load(path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    std::cout << "valid " << path << "\n"
              << "schema=" << document.value().schema_version() << " objects="
              << document.value().scene().size() << " meshes=" << document.value().meshes().size()
              << " revision=" << document.value().revision().value() << "\n";
    return EXIT_SUCCESS;
}

// Read-only checks of the procedural contract files: shape, canonical bytes
// and digest. Fitting a recipe to a generator needs that generator's
// provider, which this CLI does not carry; the receipt says so.
int inspect_asset_recipe(const std::filesystem::path& path) {
    const auto text = read_bounded_text(path, carto::procedural::AssetRecipe::kMaxSerializedBytes, "asset recipe");
    if (!text) { print_error(text.error()); return EXIT_FAILURE; }
    const auto recipe = carto::procedural::AssetRecipe::deserialize(text.value());
    if (!recipe) { print_error(recipe.error()); return EXIT_FAILURE; }
    const auto canonical = recipe.value().serialize();
    const auto digest = recipe.value().digest();
    if (!canonical || !digest) { print_error(canonical ? digest.error() : canonical.error()); return EXIT_FAILURE; }
    std::cout << "asset_recipe " << path << '\n'
              << "generator=" << recipe.value().generator << " version=" << recipe.value().version
              << " seed=" << recipe.value().seed << " numbers=" << recipe.value().numbers.size()
              << " choices=" << recipe.value().choices.size() << '\n'
              << "canonical_bytes=" << (canonical.value() == text.value() ? "yes" : "no")
              << " digest=" << digest.value().hex() << '\n'
              << "generator_fit=unchecked (needs the generator's provider)\n";
    return EXIT_SUCCESS;
}

int inspect_recipe_journal(const std::filesystem::path& path) {
    const auto text = read_bounded_text(path, carto::procedural::RecipeJournal::kMaxSerializedBytes, "recipe journal");
    if (!text) { print_error(text.error()); return EXIT_FAILURE; }
    const auto journal = carto::procedural::RecipeJournal::deserialize(text.value());
    if (!journal) { print_error(journal.error()); return EXIT_FAILURE; }
    const auto digest = journal.value().digest();
    if (!digest) { print_error(digest.error()); return EXIT_FAILURE; }
    std::size_t inspected = 0U;
    for (const auto& step : journal.value().steps) if (step.summary) ++inspected;
    std::cout << "recipe_journal " << path << '\n'
              << "actor=" << journal.value().actor << " generator=" << journal.value().start.generator
              << " version=" << journal.value().start.version << " steps=" << journal.value().steps.size()
              << " inspected_steps=" << inspected << " digest=" << digest.value().hex() << '\n';
    for (std::size_t i = 0U; i < journal.value().steps.size(); ++i) {
        const auto& step = journal.value().steps[i];
        std::cout << "step " << i << ' ' << carto::procedural::recipe_edit_kind_name(step.edit.kind);
        if (step.edit.kind != carto::procedural::RecipeEditKind::set_seed) std::cout << ' ' << step.edit.parameter;
        std::cout << " recipe=" << step.recipe_digest.hex() << " output=" << step.output_digest.hex()
                  << " summary=" << (step.summary ? carto::procedural::inspection_summary_name(*step.summary)
                                                  : std::string_view{"none"}) << '\n';
    }
    std::cout << "replay=unchecked (needs the generator's provider)\n";
    return EXIT_SUCCESS;
}

int inspect_inspection_requirements(const std::filesystem::path& path) {
    const auto text = read_bounded_text(path, carto::procedural::InspectionRequirements::kMaxSerializedBytes,
                                        "inspection requirements");
    if (!text) { print_error(text.error()); return EXIT_FAILURE; }
    const auto requirements = carto::procedural::InspectionRequirements::deserialize(text.value());
    if (!requirements) { print_error(requirements.error()); return EXIT_FAILURE; }
    const auto digest = requirements.value().digest();
    if (!digest) { print_error(digest.error()); return EXIT_FAILURE; }
    std::cout << "inspection_requirements " << path << '\n'
              << "document=" << requirements.value().document_id << " revision=" << requirements.value().revision
              << " characteristics=" << requirements.value().characteristics.size()
              << " digest=" << digest.value().hex() << '\n';
    for (const auto& item : requirements.value().characteristics) {
        std::cout << "characteristic " << item.id << ' ' << carto::procedural::inspection_measure_name(item.measure)
                  << " lower=" << (item.lower ? std::to_string(*item.lower) : std::string{"none"})
                  << " upper=" << (item.upper ? std::to_string(*item.upper) : std::string{"none"}) << '\n';
    }
    return EXIT_SUCCESS;
}

// Reports the schema a .carto was written with and what opening it would do,
// without changing the file.
int inspect_project_schema(const std::filesystem::path& path) {
    using carto::project::ProjectDocument;
    auto bytes = read_bounded_text(path, 4096U * 1024U * 1024ULL, "project");
    if (!bytes) { print_error(bytes.error()); return EXIT_FAILURE; }
    const auto file_bytes = bytes.value().size();
    const auto text = ProjectDocument::read_file_text(std::move(bytes.value()));
    if (!text) { print_error(text.error()); return EXIT_FAILURE; }
    const auto version = ProjectDocument::read_schema_version(text.value());
    if (!version) { print_error(version.error()); return EXIT_FAILURE; }
    std::cout << "project_schema " << path << '\n'
              << "file_schema=" << version.value()
              << " readable=" << ProjectDocument::kMinimumReadableSchemaVersion << '-'
              << ProjectDocument::newest_readable_schema_version()
              << " writes=" << ProjectDocument::kSchemaVersion << '\n'
              << "file_bytes=" << file_bytes << " text_bytes=" << text.value().size() << '\n';
    const auto document = ProjectDocument::deserialize(text.value());
    if (!document) {
        std::cout << "open=refused\n";
        print_error(document.error());
        return EXIT_FAILURE;
    }
    std::cout << "open=" << (document.value().loaded_from_older_schema() ? "upgrades" : "current")
              << " saved_schema=" << document.value().schema_version() << '\n';
    return EXIT_SUCCESS;
}

// Writes a plain-text copy for tools that cannot open compressed projects.
int save_uncompressed(const std::filesystem::path& path, const std::filesystem::path& output) {
    std::error_code error;
    if (std::filesystem::exists(output, error) || error) {
        std::cerr << "error: choose a new output path\n";
        return EXIT_FAILURE;
    }
    carto::application::ApplicationSession session;
    using Access = carto::application::HumanApplicationAccess;
    carto::application::OpenProjectAction unchanged{path};
    unchanged.options.upgrade_older_schema = false;
    if (const auto opened = Access::dispatch(session, unchanged); !opened) {
        print_error(opened.error());
        return EXIT_FAILURE;
    }
    carto::application::SaveProjectAction copy{output};
    copy.uncompressed_copy = true;
    if (const auto saved = Access::dispatch(session, copy); !saved) {
        print_error(saved.error());
        return EXIT_FAILURE;
    }
    std::cout << "saved_uncompressed=" << output.string() << " bytes="
              << std::filesystem::file_size(output, error) << '\n';
    return EXIT_SUCCESS;
}

// Opens the project through the same human Open action the desktop uses, so
// an older schema is upgraded with its original kept beside it.
std::optional<carto::character::BodyPlan> parse_body_plan(std::string_view name) {
    for (const auto kind : {carto::character::BodyKind::human, carto::character::BodyKind::animal})
        for (const auto plan : carto::character::body_plans_of(kind))
            if (carto::character::body_plan_name(plan) == name) return plan;
    return std::nullopt;
}

int body_plans() {
    for (const auto kind : {carto::character::BodyKind::human, carto::character::BodyKind::animal}) {
        for (const auto plan : carto::character::body_plans_of(kind)) {
            const auto& anatomy = carto::character::anatomy_template(plan);
            std::cout << "plan=" << carto::character::body_plan_name(plan)
                      << " kind=" << carto::character::body_kind_name(kind)
                      << " reference_size_m=" << anatomy.reference_size_m
                      << " roles=" << anatomy.roles.size() << " chains=" << anatomy.segment_chains.size()
                      << " limbs=" << anatomy.limbs.size() << " locomotion=";
            std::string moves;
            for (const auto& gait : carto::character::builtin_gaits(plan)) moves += (moves.empty() ? "" : ",") + gait.name;
            for (const auto& wave : carto::character::builtin_undulations(plan)) moves += (moves.empty() ? "" : ",") + wave.name;
            std::cout << (moves.empty() ? "none" : moves) << '\n';
        }
    }
    return EXIT_SUCCESS;
}

int inspect_body_plan(std::string_view name) {
    const auto plan = parse_body_plan(name);
    if (!plan) { std::cerr << "unknown body plan: " << name << " (see body-plans)\n"; return EXIT_FAILURE; }
    const auto& anatomy = carto::character::anatomy_template(*plan);
    std::cout << "plan=" << name << " kind=" << carto::character::body_kind_name(anatomy.kind())
              << " reference_size_m=" << anatomy.reference_size_m << '\n';
    for (const auto& chain : anatomy.segment_chains)
        std::cout << "chain=" << chain.name << " parent=" << chain.parent << " default=" << chain.default_count
                  << " min=" << chain.min_count << " max=" << chain.max_count
                  << " region=" << carto::character::body_region_name(chain.region) << '\n';
    for (const auto& role : anatomy.roles)
        std::cout << "role=" << role.name << " parent=" << (role.parent.empty() ? "-" : role.parent)
                  << " region=" << carto::character::body_region_name(role.region)
                  << " required=" << (role.required ? 1 : 0) << '\n';
    for (const auto& limb : anatomy.limbs) {
        std::cout << "limb=" << limb.name << " contact=" << (limb.contact.empty() ? "-" : limb.contact) << " roles=";
        for (std::size_t i = 0U; i < limb.roles.size(); ++i) std::cout << (i ? "," : "") << limb.roles[i];
        std::cout << '\n';
    }
    for (const auto& gait : carto::character::builtin_gaits(*plan)) {
        std::cout << "gait=" << gait.name << " duty=" << gait.duty_factor << " stride=" << gait.stride_length
                  << " hz=" << gait.stride_frequency_hz << " phases=";
        for (std::size_t i = 0U; i < gait.limbs.size(); ++i)
            std::cout << (i ? "," : "") << gait.limbs[i].limb << ':' << gait.limbs[i].phase_offset;
        std::cout << '\n';
    }
    for (const auto& wave : carto::character::builtin_undulations(*plan))
        std::cout << "undulation=" << wave.name << " waves=" << wave.waves << " head_rad=" << wave.head_amplitude_rad
                  << " tail_rad=" << wave.tail_amplitude_rad << " hz=" << wave.frequency_hz << '\n';
    return EXIT_SUCCESS;
}

#if defined(CARTO_HAS_SURFACE_PROVIDER)
int surface_generators() {
    for (const auto& generator : carto::surface_provider::make_provider()->descriptors()) {
        std::cout << "surface=" << generator.id << " version=" << generator.version << '\n';
        for (const auto& parameter : generator.parameters) {
            std::cout << "  " << parameter.name << '=';
            if (parameter.kind == carto::procedural::ParameterKind::choice) {
                std::cout << parameter.default_choice << " of";
                for (const auto& option : parameter.choices) std::cout << ' ' << option;
            } else {
                std::cout << parameter.default_number << " from " << parameter.minimum << " to " << parameter.maximum;
            }
            std::cout << '\n';
        }
    }
    return EXIT_SUCCESS;
}

// Settings are name=value pairs: any generator parameter, seed or repeats.
int add_surface(const std::filesystem::path& path, std::string_view id, std::span<char* const> settings) {
    namespace cp = carto::procedural;
    const auto provider = carto::surface_provider::make_provider();
    const auto generators = provider->descriptors();
    const auto generator = std::ranges::find(generators, id, &cp::GeneratorDescriptor::id);
    if (generator == generators.end()) { std::cerr << "unknown surface: " << id << " (see surfaces)\n"; return EXIT_FAILURE; }
    cp::AssetRecipe recipe;
    recipe.generator = generator->id;
    recipe.version = generator->version;
    double repeats = 1.0;
    for (const std::string_view setting : settings) {
        const auto equals = setting.find('=');
        const std::string name(setting.substr(0U, equals));
        const std::string value(equals == std::string_view::npos ? "" : setting.substr(equals + 1U));
        const auto* parameter = generator->find(name);
        if (parameter && parameter->kind == cp::ParameterKind::choice) { recipe.choices[name] = value; continue; }
        char* end = nullptr;
        const double number = std::strtod(value.c_str(), &end);
        if (value.empty() || *end != '\0' || (!parameter && name != "seed" && name != "repeats") ||
            (name == "seed" && !parameter && !(number >= 0.0 && number <= 4294967295.0))) {
            std::cerr << "invalid surface setting: " << setting << '\n';
            return EXIT_FAILURE;
        }
        if (parameter) recipe.numbers[name] = number;
        else if (name == "seed") recipe.seed = static_cast<std::uint64_t>(number);
        else repeats = number;
    }
    const auto made = cp::generate_surface(*provider, recipe);
    if (!made) { print_error(made.error()); return EXIT_FAILURE; }
    const auto name = cp::recipe_display_name(*generator, recipe);
    auto library = carto::io::encode_surface_glb(made.value().maps, name, repeats);
    if (!library) { print_error(library.error()); return EXIT_FAILURE; }
    auto recipe_text = cp::canonical_recipe_text(*generator, recipe);
    if (!recipe_text) { print_error(recipe_text.error()); return EXIT_FAILURE; }
    carto::application::ApplicationSession session;
    using Access = carto::application::HumanApplicationAccess;
    const auto opened = Access::dispatch(session, carto::application::OpenProjectAction{path});
    if (!opened) { print_error(opened.error()); return EXIT_FAILURE; }
    const auto snapshot = session.snapshot();
    const auto added = Access::dispatch(session, carto::application::ImportGltfMaterialLibraryAction{
        snapshot.project_generation, snapshot.project_revision, std::move(library.value()), true,
        std::move(recipe_text.value())});
    if (!added) { print_error(added.error()); return EXIT_FAILURE; }
    const auto saved = Access::dispatch(session, carto::application::SaveProjectAction{std::nullopt});
    if (!saved) { print_error(saved.error()); return EXIT_FAILURE; }
    std::cout << "added=\"" << name << "\" extent=" << made.value().maps.base_color.width
              << " tile_m=" << made.value().maps.tile_length
              << " revision=" << saved.value().revision_after.value() << '\n';
    return EXIT_SUCCESS;
}
#endif

int create_body(const std::filesystem::path& path, std::string_view name, std::optional<double> size_m) {
    const auto plan = parse_body_plan(name);
    if (!plan) { std::cerr << "unknown body plan: " << name << " (see body-plans)\n"; return EXIT_FAILURE; }
    carto::application::ApplicationSession session;
    using Access = carto::application::HumanApplicationAccess;
    const auto opened = Access::dispatch(session, carto::application::OpenProjectAction{path});
    if (!opened) { print_error(opened.error()); return EXIT_FAILURE; }
    carto::character::BodyProportions proportions;
    if (size_m) proportions.size_m = *size_m;
    const auto snapshot = session.snapshot();
    const auto created = Access::dispatch(session, carto::application::CreateBodySkeletonAction{
        snapshot.project_generation, snapshot.project_revision, *plan, proportions, {}});
    if (!created) { print_error(created.error()); return EXIT_FAILURE; }
    const auto saved = Access::dispatch(session, carto::application::SaveProjectAction{std::nullopt});
    if (!saved) { print_error(saved.error()); return EXIT_FAILURE; }
    std::cout << "created=" << created.value().action << " joints=" << created.value().affected.objects.size()
              << " revision=" << saved.value().revision_after.value() << '\n';
    return EXIT_SUCCESS;
}

int upgrade_project(const std::filesystem::path& path) {
    carto::application::ApplicationSession session;
    const auto opened = carto::application::HumanApplicationAccess::dispatch(
        session, carto::application::OpenProjectAction{path});
    if (!opened) { print_error(opened.error()); return EXIT_FAILURE; }
    if (!opened.value().project_upgrade) {
        std::cout << "upgrade=none reason=current_schema\n";
        return EXIT_SUCCESS;
    }
    const auto& upgrade = *opened.value().project_upgrade;
    std::cout << "upgrade=" << (upgrade.file_rewritten ? "saved" : "in_memory")
              << " from_schema=" << upgrade.from_schema << " to_schema=" << upgrade.to_schema;
    if (upgrade.file_rewritten) std::cout << " backup=" << upgrade.backup_path.string();
    std::cout << '\n' << carto::application::project_upgrade_summary(upgrade) << '\n';
    return EXIT_SUCCESS;
}

int inspect_scientific(const std::filesystem::path& path) {
    auto document = carto::project::ProjectDocument::load(path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }

    const auto& scientific = document.value().scientific_model();
    std::cout << "scientific " << path << '\n'
              << "revision=" << document.value().revision().value()
              << " regions=" << scientific.regions().size()
              << " boundaries=" << scientific.boundaries().size()
              << " interfaces=" << scientific.interfaces().size()
              << " fields=" << scientific.fields().size()
              << " studies=" << scientific.studies().size()
              << " results=" << scientific.result_sets().size() << '\n';

    if (scientific.morphology().has_value()) {
        const auto& morphology = scientific.morphology().value();
        std::cout << "morphology=present organism=" << morphology.organism_identity
                  << " body_plan=" << morphology.body_plan
                  << " symmetry=" << morphology.symmetry
                  << " structures=" << morphology.structures().size()
                  << " attachments=" << morphology.attachments().size()
                  << " landmarks=" << morphology.landmarks().size()
                  << " growth_domains=" << morphology.growth_domains().size() << '\n';
    } else {
        std::cout << "morphology=absent\n";
    }

    if (scientific.functional_genome().has_value()) {
        const auto& genome = scientific.functional_genome().value();
        std::cout << "functional_genome=present schema=" << genome.schema
                  << " genes=" << genome.genes().size()
                  << " developmental_program=" << genome.developmental_program_reference
                  << " lineage=" << (genome.lineage_reference.empty() ? "absent" : "present")
                  << " source_digest=" << (genome.source_digest.has_value() ? "present" : "absent")
                  << '\n';
    } else {
        std::cout << "functional_genome=absent\n";
    }

    if (scientific.sequence_genome().has_value()) {
        const auto& genome = scientific.sequence_genome().value();
        std::cout << "sequence_genome=present assembly=" << genome.assembly
                  << " contigs=" << genome.contigs().size()
                  << " variants=" << genome.variants().size()
                  << " source_digest=" << (genome.source_digest.has_value() ? "present" : "absent")
                  << '\n';
    } else {
        std::cout << "sequence_genome=absent\n";
    }

    if (scientific.developmental_program().has_value()) {
        const auto timeline = scientific.build_developmental_timeline();
        if (timeline) {
            std::cout << "development=present stages="
                      << scientific.developmental_program()->stages().size()
                      << " instructions="
                      << scientific.developmental_program()->instructions().size()
                      << " timeline_steps=" << timeline.value().size() << '\n';
        } else {
            std::cout << "development=present timeline=blocked reason="
                      << timeline.error().message << '\n';
        }
    } else {
        std::cout << "development=absent\n";
    }

    if (scientific.developmental_trace().has_value()) {
        std::cout << "development_trace=present entries="
                  << scientific.developmental_trace()->entries().size() << '\n';
    } else {
        std::cout << "development_trace=absent\n";
    }

    if (scientific.lineage_graph().has_value()) {
        const auto& lineage = scientific.lineage_graph().value();
        std::cout << "lineage=present nodes=" << lineage.nodes().size()
                  << " mutations=" << lineage.mutations().size()
                  << " recombinations=" << lineage.recombinations().size() << '\n';
    } else {
        std::cout << "lineage=absent\n";
    }

    if (scientific.morphometrics().has_value()) {
        const auto& morphometrics = scientific.morphometrics().value();
        std::cout << "morphometrics=present observations=" << morphometrics.observations().size()
                  << " signatures=" << morphometrics.signatures().size()
                  << " comparisons=" << morphometrics.comparisons().size() << '\n';
    } else {
        std::cout << "morphometrics=absent\n";
    }

    if (scientific.anatomy().has_value()) {
        const auto& anatomy = scientific.anatomy().value();
        std::cout << "anatomy=present terms=" << anatomy.terms().size()
                  << " parts=" << anatomy.parts().size()
                  << " tissue_regions=" << anatomy.tissue_regions().size()
                  << " relations=" << anatomy.relations().size();
        if (!anatomy.terms().empty()) {
            const auto& term = anatomy.terms().begin()->second;
            std::cout << " ontology_version="
                      << (term.ontology_version.empty() ? "absent" : term.ontology_version)
                      << " source_release="
                      << (term.source_release.empty() ? "absent" : term.source_release);
        }
        std::cout << '\n';
    } else {
        std::cout << "anatomy=absent\n";
    }

    if (scientific.field_visualizations().has_value()) {
        std::cout << "field_visualizations=present descriptors="
                  << scientific.field_visualizations()->visualizations().size()
                  << " cpu_preview=scalar/vector/slice/contour/isosurface/volume/probe/streamline-gray-grayscale-viridis\n";
    } else {
        std::cout << "field_visualizations=absent\n";
    }

    if (scientific.import_ledger().has_value()) {
        std::size_t preserved = 0U;
        std::size_t converted = 0U;
        std::size_t ignored = 0U;
        std::size_t unsupported = 0U;
        std::size_t ambiguous = 0U;
        std::size_t repaired = 0U;
        for (const auto& [id, receipt] : scientific.import_ledger()->receipts()) {
            static_cast<void>(id);
            for (const auto& disposition : receipt.preservation_report) {
                if (disposition.disposition == "preserved") ++preserved;
                else if (disposition.disposition == "converted") ++converted;
                else if (disposition.disposition == "ignored") ++ignored;
                else if (disposition.disposition == "unsupported") ++unsupported;
                else if (disposition.disposition == "ambiguous") ++ambiguous;
                else if (disposition.disposition == "repaired") ++repaired;
            }
        }
        std::cout << "imports=present receipts=" << scientific.import_ledger()->receipts().size()
                  << " preserved=" << preserved << " converted=" << converted
                  << " ignored=" << ignored << " unsupported=" << unsupported
                  << " ambiguous=" << ambiguous << " repaired=" << repaired << '\n';
    } else {
        std::cout << "imports=absent\n";
    }

    if (scientific.phenotype_capabilities().has_value()) {
        const auto& phenotype = scientific.phenotype_capabilities().value();
        std::cout << "phenotype=present status=" << phenotype.status
                  << " capabilities=" << phenotype.capabilities().size()
                  << " trace_queries=forward-reverse" << '\n';
    } else {
        std::cout << "phenotype=absent\n";
    }

    if (scientific.gene_regulatory_network().has_value()) {
        const auto& network = scientific.gene_regulatory_network().value();
        std::cout << "regulatory_network=present elements=" << network.elements().size()
                  << " edges=" << network.edges().size()
                  << " expressions=" << network.expressions().size() << '\n';
    } else {
        std::cout << "regulatory_network=absent\n";
    }

    if (scientific.replay_capsules().has_value()) {
        const auto& capsules = scientific.replay_capsules().value();
        std::cout << "replay_capsules=present status=" << capsules.status
                  << " capsules=" << capsules.capsules().size() << '\n';
    } else {
        std::cout << "replay_capsules=absent\n";
    }

    if (scientific.anatomy_provider_manifest().has_value()) {
        const auto& manifest = scientific.anatomy_provider_manifest().value();
        const auto candidate = scientific.validate_anatomy_provider_candidate(
            document.value().revision());
        std::cout << "provider_manifest=present provider=" << manifest.provider
                  << " status=" << manifest.status
                  << " bindings=" << manifest.bindings().size()
                  << " source_revision="
                  << (manifest.source_model_revision.has_value() ? "present" : "absent")
                  << " candidate_gate=" << (candidate ? "pass" : "blocked");
        if (!candidate) std::cout << " reason=" << candidate.error().message;
        std::cout << '\n';
    } else {
        std::cout << "provider_manifest=absent\n";
    }

    return EXIT_SUCCESS;
}

int export_sequence_fasta(
    const std::filesystem::path& project_path,
    const std::filesystem::path& fasta_path) {
    const auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = document.value().scientific_model();
    if (!scientific.sequence_genome().has_value()) {
        std::cerr << "error: project has no sequence genome\n";
        return EXIT_FAILURE;
    }
    const auto exported = scientific.sequence_genome()->export_fasta();
    if (!exported) {
        print_error(exported.error().with_context("sequence FASTA export"));
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            fasta_path, exported.value().text, "sequence FASTA"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << fasta_path
              << " contigs=" << scientific.sequence_genome()->contigs().size()
              << " variants_omitted=" << scientific.sequence_genome()->variants().size() << '\n';
    for (const auto& note : exported.value().feature_loss_notes) {
        std::cout << "warning: " << note << '\n';
    }
    return EXIT_SUCCESS;
}

int import_sequence_fasta(
    const std::filesystem::path& fasta_path,
    std::string_view assembly,
    std::string_view sample_reference,
    const std::filesystem::path& project_path) {
    const auto contents = read_bounded_text(
        fasta_path, kSequenceGenomeFastaMaxBytes, "sequence FASTA");
    if (!contents) {
        print_error(contents.error());
        return EXIT_FAILURE;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(contents.value().data());
    const auto source_digest = carto::assets::sha256(
        std::span<const std::uint8_t>{bytes, contents.value().size()});
    const std::string source_name = fasta_path.filename().generic_string();
    const carto::scientific::Provenance provenance{
        "source://cartographer/fasta/" + source_name,
        "external-fasta",
        "unspecified",
        "cartographer-fasta-adapter",
        "",
        source_digest};
    const auto sequence = carto::scientific::SequenceGenome::import_fasta(
        contents.value(), std::string(assembly), std::string(sample_reference), provenance,
        source_digest);
    if (!sequence) {
        print_error(sequence.error().with_context("sequence FASTA import"));
        return EXIT_FAILURE;
    }

    std::filesystem::path journal_path = project_path;
    journal_path += ".journal";
    if (std::filesystem::exists(project_path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: sequence FASTA import refuses to overwrite an existing project or journal: "
                  << project_path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }

    carto::scientific::ScientificModel model;
    if (auto result = model.set_sequence_genome(sequence.value()); !result) {
        print_error(result.error().with_context("sequence FASTA import model"));
        return EXIT_FAILURE;
    }
    carto::scientific::ScientificImportLedger ledger;
    const auto contig_count = static_cast<std::uint64_t>(sequence.value().contigs().size());
    carto::scientific::ScientificImportReceipt receipt{
            carto::scientific::ImportId{1U}, "FASTA", source_name,
            "cartographer-fasta-adapter", source_digest, contig_count, contig_count,
            {"FASTA does not carry Cartographer assembly, sample, source-digest, or per-record provenance metadata"},
            {"FASTA does not carry explicit sequence variants"}, provenance, {}};
    for (const auto& [id, contig] : sequence.value().contigs()) {
        static_cast<void>(contig);
        receipt.preservation_report.push_back({
            "record:" + std::to_string(id.value), "preserved",
            "sequence:contig:" + std::to_string(id.value),
            "uppercase-IUPAC sequence and FASTA header admitted"});
    }
    if (auto result = ledger.insert_receipt(std::move(receipt)); !result) {
        print_error(result.error().with_context("sequence FASTA import receipt"));
        return EXIT_FAILURE;
    }
    if (auto result = model.set_import_ledger(std::move(ledger)); !result) {
        print_error(result.error().with_context("sequence FASTA import ledger"));
        return EXIT_FAILURE;
    }

    carto::project::ProjectDocument document;
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "sequence-fasta-import");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model)); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().commit("scientific.sequence_genome.import"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = document.save_atomic(project_path); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(project_path);
    if (!reopened || !reopened.value().scientific_model().sequence_genome().has_value() ||
        reopened.value().scientific_model().sequence_genome()->serialize() !=
            sequence.value().serialize() ||
        !reopened.value().scientific_model().import_ledger().has_value()) {
        if (!reopened) print_error(reopened.error());
        else std::cerr << "error: imported sequence genome failed save/reopen verification\n";
        return EXIT_FAILURE;
    }
    std::cout << "imported " << fasta_path << " -> " << project_path
              << " contigs=" << sequence.value().contigs().size()
              << " variants=0 source_digest=" << source_digest.hex()
              << " journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int export_sequence_vcf(
    const std::filesystem::path& project_path,
    const std::filesystem::path& vcf_path) {
    const auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = document.value().scientific_model();
    if (!scientific.sequence_genome().has_value()) {
        std::cerr << "error: project has no sequence genome\n";
        return EXIT_FAILURE;
    }
    const auto exported = scientific.sequence_genome()->export_vcf();
    if (!exported) {
        print_error(exported.error().with_context("sequence VCF export"));
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            vcf_path, exported.value().text, "sequence VCF"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << vcf_path
              << " contigs=" << scientific.sequence_genome()->contigs().size()
              << " variants=" << scientific.sequence_genome()->variants().size() << '\n';
    for (const auto& note : exported.value().feature_loss_notes) {
        std::cout << "warning: " << note << '\n';
    }
    return EXIT_SUCCESS;
}

int import_sequence_vcf(
    const std::filesystem::path& vcf_path,
    const std::filesystem::path& reference_project_path,
    const std::filesystem::path& project_path) {
    const auto contents = read_bounded_text(
        vcf_path, kSequenceGenomeVcfMaxBytes, "sequence VCF");
    if (!contents) {
        print_error(contents.error());
        return EXIT_FAILURE;
    }
    const auto reference = carto::project::ProjectDocument::load(reference_project_path);
    if (!reference) {
        print_error(reference.error().with_context("VCF reference project"));
        return EXIT_FAILURE;
    }
    if (!reference.value().scientific_model().sequence_genome().has_value()) {
        std::cerr << "error: reference project has no sequence genome\n";
        return EXIT_FAILURE;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(contents.value().data());
    const auto source_digest = carto::assets::sha256(
        std::span<const std::uint8_t>{bytes, contents.value().size()});
    const std::string source_name = vcf_path.filename().generic_string();
    const carto::scientific::Provenance provenance{
        "source://cartographer/vcf/" + source_name,
        "external-vcf",
        "unspecified",
        "cartographer-vcf-adapter",
        "",
        source_digest};
    const auto sequence = carto::scientific::SequenceGenome::import_vcf(
        contents.value(), *reference.value().scientific_model().sequence_genome(), provenance);
    if (!sequence) {
        print_error(sequence.error().with_context("sequence VCF import"));
        return EXIT_FAILURE;
    }

    std::filesystem::path journal_path = project_path;
    journal_path += ".journal";
    if (std::filesystem::exists(project_path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: sequence VCF import refuses to overwrite an existing project or journal: "
                  << project_path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }

    carto::scientific::ScientificModel model = reference.value().scientific_model();
    if (auto result = model.set_sequence_genome(sequence.value()); !result) {
        print_error(result.error().with_context("sequence VCF import model"));
        return EXIT_FAILURE;
    }
    carto::scientific::ScientificImportLedger ledger =
        model.import_ledger().has_value()
        ? model.import_ledger().value()
        : carto::scientific::ScientificImportLedger{};
    std::uint64_t next_import_id = 1U;
    for (const auto& [id, receipt] : ledger.receipts()) {
        static_cast<void>(receipt);
        if (id.value == std::numeric_limits<std::uint64_t>::max()) {
            std::cerr << "error: reference import ledger has no available receipt id\n";
            return EXIT_FAILURE;
        }
        next_import_id = std::max(next_import_id, id.value + 1U);
    }
    carto::scientific::ScientificImportReceipt receipt{
        carto::scientific::ImportId{next_import_id}, "VCF", source_name,
        "cartographer-vcf-adapter", source_digest,
        static_cast<std::uint64_t>(sequence.value().variants().size()),
        static_cast<std::uint64_t>(sequence.value().variants().size()),
        {"VCF import was validated against the supplied reference digest, assembly, sample, and coordinate system"},
        {"VCF does not carry full reference contig sequence bytes or per-record Cartographer provenance"},
        provenance, {}};
    for (const auto& [id, variant] : sequence.value().variants()) {
        static_cast<void>(variant);
        receipt.preservation_report.push_back({
            "variant:" + std::to_string(id.value), "preserved",
            "sequence:variant:" + std::to_string(id.value),
            "reference-relative allele and coordinate admitted"});
    }
    if (auto result = ledger.insert_receipt(std::move(receipt)); !result) {
        print_error(result.error().with_context("sequence VCF import receipt"));
        return EXIT_FAILURE;
    }
    if (auto result = model.set_import_ledger(std::move(ledger)); !result) {
        print_error(result.error().with_context("sequence VCF import ledger"));
        return EXIT_FAILURE;
    }

    // The reference project is read-only input. The imported variant genome
    // is admitted as a new authoring document so its journal starts at the
    // normal genesis revision rather than inheriting an unrelated journal
    // tail from the reference project.
    carto::project::ProjectDocument document;
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "sequence-vcf-import");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model)); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().commit("scientific.sequence_genome.vcf_import"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = document.save_atomic(project_path); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(project_path);
    if (!reopened || !reopened.value().scientific_model().sequence_genome().has_value() ||
        reopened.value().scientific_model().sequence_genome()->serialize() !=
            sequence.value().serialize() ||
        !reopened.value().scientific_model().import_ledger().has_value()) {
        if (!reopened) print_error(reopened.error());
        else std::cerr << "error: imported sequence VCF failed save/reopen verification\n";
        return EXIT_FAILURE;
    }
    std::cout << "imported " << vcf_path << " against " << reference_project_path
              << " -> " << project_path
              << " variants=" << sequence.value().variants().size()
              << " source_digest=" << source_digest.hex()
              << " journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int export_sequence_gff3(
    const std::filesystem::path& project_path,
    const std::filesystem::path& gff3_path) {
    const auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = document.value().scientific_model();
    if (!scientific.sequence_genome().has_value()) {
        std::cerr << "error: project has no sequence genome\n";
        return EXIT_FAILURE;
    }
    const auto exported = scientific.sequence_genome()->export_gff3();
    if (!exported) {
        print_error(exported.error().with_context("sequence GFF3 export"));
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            gff3_path, exported.value().text, "sequence GFF3"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << gff3_path
              << " contigs=" << scientific.sequence_genome()->contigs().size()
              << " features=" << scientific.sequence_genome()->features().size() << '\n';
    for (const auto& note : exported.value().feature_loss_notes) {
        std::cout << "warning: " << note << '\n';
    }
    return EXIT_SUCCESS;
}

int import_sequence_gff3(
    const std::filesystem::path& gff3_path,
    const std::filesystem::path& reference_project_path,
    const std::filesystem::path& project_path) {
    const auto contents = read_bounded_text(
        gff3_path, kSequenceGenomeGff3MaxBytes, "sequence GFF3");
    if (!contents) {
        print_error(contents.error());
        return EXIT_FAILURE;
    }
    const auto reference = carto::project::ProjectDocument::load(reference_project_path);
    if (!reference) {
        print_error(reference.error().with_context("GFF3 reference project"));
        return EXIT_FAILURE;
    }
    if (!reference.value().scientific_model().sequence_genome().has_value()) {
        std::cerr << "error: reference project has no sequence genome\n";
        return EXIT_FAILURE;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(contents.value().data());
    const auto source_digest = carto::assets::sha256(
        std::span<const std::uint8_t>{bytes, contents.value().size()});
    const std::string source_name = gff3_path.filename().generic_string();
    const carto::scientific::Provenance provenance{
        "source://cartographer/gff3/" + source_name,
        "external-gff3",
        "unspecified",
        "cartographer-gff3-adapter",
        "",
        source_digest};
    const auto sequence = carto::scientific::SequenceGenome::import_gff3(
        contents.value(), *reference.value().scientific_model().sequence_genome(), provenance);
    if (!sequence) {
        print_error(sequence.error().with_context("sequence GFF3 import"));
        return EXIT_FAILURE;
    }

    std::filesystem::path journal_path = project_path;
    journal_path += ".journal";
    if (std::filesystem::exists(project_path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: sequence GFF3 import refuses to overwrite an existing project or journal: "
                  << project_path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }

    carto::scientific::ScientificModel model = reference.value().scientific_model();
    if (auto result = model.set_sequence_genome(sequence.value()); !result) {
        print_error(result.error().with_context("sequence GFF3 import model"));
        return EXIT_FAILURE;
    }
    carto::scientific::ScientificImportLedger ledger =
        model.import_ledger().has_value()
        ? model.import_ledger().value()
        : carto::scientific::ScientificImportLedger{};
    std::uint64_t next_import_id = 1U;
    for (const auto& [id, existing_receipt] : ledger.receipts()) {
        static_cast<void>(existing_receipt);
        if (id.value == std::numeric_limits<std::uint64_t>::max()) {
            std::cerr << "error: reference import ledger has no available receipt id\n";
            return EXIT_FAILURE;
        }
        next_import_id = std::max(next_import_id, id.value + 1U);
    }
    carto::scientific::ScientificImportReceipt receipt{
        carto::scientific::ImportId{next_import_id}, "GFF3", source_name,
        "cartographer-gff3-adapter", source_digest,
        static_cast<std::uint64_t>(sequence.value().features().size()),
        static_cast<std::uint64_t>(sequence.value().features().size()),
        {"GFF3 intervals were admitted only after reference digest, coordinate, and contig validation"},
        {"GFF3 annotations do not imply functional-genome, developmental, phenotype, or runtime semantics",
         "Per-feature Cartographer provenance is replaced by the caller provenance"},
        provenance, {}};
    for (const auto& [id, feature] : sequence.value().features()) {
        static_cast<void>(feature);
        receipt.preservation_report.push_back({
            "feature:" + std::to_string(id.value), "preserved",
            "sequence:feature:" + std::to_string(id.value),
            "GFF3 interval, source/type, bounded attributes, and stable identity admitted"});
    }
    if (auto result = ledger.insert_receipt(std::move(receipt)); !result) {
        print_error(result.error().with_context("sequence GFF3 import receipt"));
        return EXIT_FAILURE;
    }
    if (auto result = model.set_import_ledger(std::move(ledger)); !result) {
        print_error(result.error().with_context("sequence GFF3 import ledger"));
        return EXIT_FAILURE;
    }

    carto::project::ProjectDocument document;
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "sequence-gff3-import");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model)); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().commit("scientific.sequence_genome.gff3_import"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = document.save_atomic(project_path); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(project_path);
    if (!reopened || !reopened.value().scientific_model().sequence_genome().has_value() ||
        reopened.value().scientific_model().sequence_genome()->serialize() !=
            sequence.value().serialize() ||
        !reopened.value().scientific_model().import_ledger().has_value()) {
        if (!reopened) print_error(reopened.error());
        else std::cerr << "error: imported sequence GFF3 failed save/reopen verification\n";
        return EXIT_FAILURE;
    }
    std::cout << "imported " << gff3_path << " against " << reference_project_path
              << " -> " << project_path
              << " features=" << sequence.value().features().size()
              << " source_digest=" << source_digest.hex()
              << " journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int export_sequence_bed6(
    const std::filesystem::path& project_path,
    const std::filesystem::path& bed6_path) {
    const auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = document.value().scientific_model();
    if (!scientific.sequence_genome().has_value()) {
        std::cerr << "error: project has no sequence genome\n";
        return EXIT_FAILURE;
    }
    const auto exported = scientific.sequence_genome()->export_bed6();
    if (!exported) {
        print_error(exported.error().with_context("sequence BED6 export"));
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            bed6_path, exported.value().text, "sequence BED6"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << bed6_path
              << " contigs=" << scientific.sequence_genome()->contigs().size()
              << " features=" << scientific.sequence_genome()->features().size() << '\n';
    for (const auto& note : exported.value().feature_loss_notes) {
        std::cout << "warning: " << note << '\n';
    }
    return EXIT_SUCCESS;
}

int import_sequence_bed6(
    const std::filesystem::path& bed6_path,
    const std::filesystem::path& reference_project_path,
    const std::filesystem::path& project_path) {
    const auto contents = read_bounded_text(
        bed6_path, kSequenceGenomeBed6MaxBytes, "sequence BED6");
    if (!contents) {
        print_error(contents.error());
        return EXIT_FAILURE;
    }
    const auto reference = carto::project::ProjectDocument::load(reference_project_path);
    if (!reference) {
        print_error(reference.error().with_context("BED6 reference project"));
        return EXIT_FAILURE;
    }
    if (!reference.value().scientific_model().sequence_genome().has_value()) {
        std::cerr << "error: reference project has no sequence genome\n";
        return EXIT_FAILURE;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(contents.value().data());
    const auto source_digest = carto::assets::sha256(
        std::span<const std::uint8_t>{bytes, contents.value().size()});
    const std::string source_name = bed6_path.filename().generic_string();
    const carto::scientific::Provenance provenance{
        "source://cartographer/bed6/" + source_name,
        "external-bed6",
        "unspecified",
        "cartographer-bed6-adapter",
        "",
        source_digest};
    const auto sequence = carto::scientific::SequenceGenome::import_bed6(
        contents.value(), *reference.value().scientific_model().sequence_genome(), provenance);
    if (!sequence) {
        print_error(sequence.error().with_context("sequence BED6 import"));
        return EXIT_FAILURE;
    }

    std::filesystem::path journal_path = project_path;
    journal_path += ".journal";
    if (std::filesystem::exists(project_path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: sequence BED6 import refuses to overwrite an existing project or journal: "
                  << project_path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }

    carto::scientific::ScientificModel model = reference.value().scientific_model();
    if (auto result = model.set_sequence_genome(sequence.value()); !result) {
        print_error(result.error().with_context("sequence BED6 import model"));
        return EXIT_FAILURE;
    }
    carto::scientific::ScientificImportLedger ledger =
        model.import_ledger().has_value()
        ? model.import_ledger().value()
        : carto::scientific::ScientificImportLedger{};
    std::uint64_t next_import_id = 1U;
    for (const auto& [id, existing_receipt] : ledger.receipts()) {
        static_cast<void>(existing_receipt);
        if (id.value == std::numeric_limits<std::uint64_t>::max()) {
            std::cerr << "error: reference import ledger has no available receipt id\n";
            return EXIT_FAILURE;
        }
        next_import_id = std::max(next_import_id, id.value + 1U);
    }
    carto::scientific::ScientificImportReceipt receipt{
        carto::scientific::ImportId{next_import_id}, "BED6", source_name,
        "cartographer-bed6-adapter", source_digest,
        static_cast<std::uint64_t>(sequence.value().features().size()),
        static_cast<std::uint64_t>(sequence.value().features().size()),
        {"BED6 intervals were admitted only after reference digest, coordinate, and contig validation"},
        {"BED6 omits feature type, source, phase, and attributes; score is admitted on BED's integer scale",
         "BED6 annotations do not imply functional-genome, developmental, phenotype, or runtime semantics",
         "Per-feature Cartographer provenance is replaced by the caller provenance"},
        provenance, {}};
    for (const auto& [id, feature] : sequence.value().features()) {
        static_cast<void>(feature);
        receipt.preservation_report.push_back({
            "feature:" + std::to_string(id.value), "converted",
            "sequence:feature:" + std::to_string(id.value),
            "BED6 interval, stable name identity, integer score, and strand admitted"});
    }
    if (auto result = ledger.insert_receipt(std::move(receipt)); !result) {
        print_error(result.error().with_context("sequence BED6 import receipt"));
        return EXIT_FAILURE;
    }
    if (auto result = model.set_import_ledger(std::move(ledger)); !result) {
        print_error(result.error().with_context("sequence BED6 import ledger"));
        return EXIT_FAILURE;
    }

    carto::project::ProjectDocument document;
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "sequence-bed6-import");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model)); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().commit("scientific.sequence_genome.bed6_import"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = document.save_atomic(project_path); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(project_path);
    if (!reopened || !reopened.value().scientific_model().sequence_genome().has_value() ||
        reopened.value().scientific_model().sequence_genome()->serialize() !=
            sequence.value().serialize() ||
        !reopened.value().scientific_model().import_ledger().has_value()) {
        if (!reopened) print_error(reopened.error());
        else std::cerr << "error: imported sequence BED6 failed save/reopen verification\n";
        return EXIT_FAILURE;
    }
    std::cout << "imported " << bed6_path << " against " << reference_project_path
              << " -> " << project_path
              << " features=" << sequence.value().features().size()
              << " source_digest=" << source_digest.hex()
              << " journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int export_sequence_gtf(
    const std::filesystem::path& project_path,
    const std::filesystem::path& gtf_path) {
    const auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = document.value().scientific_model();
    if (!scientific.sequence_genome().has_value()) {
        std::cerr << "error: project has no sequence genome\n";
        return EXIT_FAILURE;
    }
    const auto exported = scientific.sequence_genome()->export_gtf();
    if (!exported) {
        print_error(exported.error().with_context("sequence GTF export"));
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            gtf_path, exported.value().text, "sequence GTF"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << gtf_path
              << " contigs=" << scientific.sequence_genome()->contigs().size()
              << " features=" << scientific.sequence_genome()->features().size() << '\n';
    for (const auto& note : exported.value().feature_loss_notes) {
        std::cout << "warning: " << note << '\n';
    }
    return EXIT_SUCCESS;
}

int import_sequence_gtf(
    const std::filesystem::path& gtf_path,
    const std::filesystem::path& reference_project_path,
    const std::filesystem::path& project_path) {
    const auto contents = read_bounded_text(
        gtf_path, kSequenceGenomeGtfMaxBytes, "sequence GTF");
    if (!contents) {
        print_error(contents.error());
        return EXIT_FAILURE;
    }
    const auto reference = carto::project::ProjectDocument::load(reference_project_path);
    if (!reference) {
        print_error(reference.error().with_context("GTF reference project"));
        return EXIT_FAILURE;
    }
    if (!reference.value().scientific_model().sequence_genome().has_value()) {
        std::cerr << "error: reference project has no sequence genome\n";
        return EXIT_FAILURE;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(contents.value().data());
    const auto source_digest = carto::assets::sha256(
        std::span<const std::uint8_t>{bytes, contents.value().size()});
    const std::string source_name = gtf_path.filename().generic_string();
    const carto::scientific::Provenance provenance{
        "source://cartographer/gtf/" + source_name,
        "external-gtf",
        "unspecified",
        "cartographer-gtf-adapter",
        "",
        source_digest};
    const auto sequence = carto::scientific::SequenceGenome::import_gtf(
        contents.value(), *reference.value().scientific_model().sequence_genome(), provenance);
    if (!sequence) {
        print_error(sequence.error().with_context("sequence GTF import"));
        return EXIT_FAILURE;
    }

    std::filesystem::path journal_path = project_path;
    journal_path += ".journal";
    if (std::filesystem::exists(project_path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: sequence GTF import refuses to overwrite an existing project or journal: "
                  << project_path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }

    carto::scientific::ScientificModel model = reference.value().scientific_model();
    if (auto result = model.set_sequence_genome(sequence.value()); !result) {
        print_error(result.error().with_context("sequence GTF import model"));
        return EXIT_FAILURE;
    }
    carto::scientific::ScientificImportLedger ledger =
        model.import_ledger().has_value()
        ? model.import_ledger().value()
        : carto::scientific::ScientificImportLedger{};
    std::uint64_t next_import_id = 1U;
    for (const auto& [id, existing_receipt] : ledger.receipts()) {
        static_cast<void>(existing_receipt);
        if (id.value == std::numeric_limits<std::uint64_t>::max()) {
            std::cerr << "error: reference import ledger has no available receipt id\n";
            return EXIT_FAILURE;
        }
        next_import_id = std::max(next_import_id, id.value + 1U);
    }
    carto::scientific::ScientificImportReceipt receipt{
        carto::scientific::ImportId{next_import_id}, "GTF", source_name,
        "cartographer-gtf-adapter", source_digest,
        static_cast<std::uint64_t>(sequence.value().features().size()),
        static_cast<std::uint64_t>(sequence.value().features().size()),
        {"GTF intervals were admitted only after reference digest, coordinate, contig, and quoted-attribute validation"},
        {"GTF omits per-feature Cartographer provenance; import uses the caller provenance",
         "GTF annotations do not imply functional-genome, developmental, phenotype, or runtime semantics"},
        provenance, {}};
    for (const auto& [id, feature] : sequence.value().features()) {
        static_cast<void>(feature);
        receipt.preservation_report.push_back({
            "feature:" + std::to_string(id.value), "preserved",
            "sequence:feature:" + std::to_string(id.value),
            "GTF interval, supported nine-column fields, quoted attributes, and stable identity admitted"});
    }
    if (auto result = ledger.insert_receipt(std::move(receipt)); !result) {
        print_error(result.error().with_context("sequence GTF import receipt"));
        return EXIT_FAILURE;
    }
    if (auto result = model.set_import_ledger(std::move(ledger)); !result) {
        print_error(result.error().with_context("sequence GTF import ledger"));
        return EXIT_FAILURE;
    }

    carto::project::ProjectDocument document;
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "sequence-gtf-import");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model)); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().commit("scientific.sequence_genome.gtf_import"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = document.save_atomic(project_path); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(project_path);
    if (!reopened || !reopened.value().scientific_model().sequence_genome().has_value() ||
        reopened.value().scientific_model().sequence_genome()->serialize() !=
            sequence.value().serialize() ||
        !reopened.value().scientific_model().import_ledger().has_value()) {
        if (!reopened) print_error(reopened.error());
        else std::cerr << "error: imported sequence GTF failed save/reopen verification\n";
        return EXIT_FAILURE;
    }
    std::cout << "imported " << gtf_path << " against " << reference_project_path
              << " -> " << project_path
              << " features=" << sequence.value().features().size()
              << " source_digest=" << source_digest.hex()
              << " journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int export_lineage_newick(
    const std::filesystem::path& project_path,
    const std::filesystem::path& newick_path) {
    const auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = document.value().scientific_model();
    if (!scientific.lineage_graph().has_value()) {
        std::cerr << "error: project has no lineage graph\n";
        return EXIT_FAILURE;
    }
    const auto exported = scientific.lineage_graph()->export_newick();
    if (!exported) {
        print_error(exported.error().with_context("lineage Newick export"));
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            newick_path, exported.value().text, "lineage Newick"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << newick_path
              << " nodes=" << scientific.lineage_graph()->nodes().size()
              << " mutations=" << scientific.lineage_graph()->mutations().size() << '\n';
    for (const auto& note : exported.value().feature_loss_notes) {
        std::cout << "warning: " << note << '\n';
    }
    return EXIT_SUCCESS;
}

int import_lineage_newick(
    const std::filesystem::path& newick_path,
    const std::filesystem::path& reference_project_path,
    const std::filesystem::path& project_path) {
    const auto contents = read_bounded_text(
        newick_path, kLineageNewickMaxBytes, "lineage Newick");
    if (!contents) {
        print_error(contents.error());
        return EXIT_FAILURE;
    }
    const auto reference = carto::project::ProjectDocument::load(reference_project_path);
    if (!reference) {
        print_error(reference.error().with_context("Newick reference project"));
        return EXIT_FAILURE;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(contents.value().data());
    const auto source_digest = carto::assets::sha256(
        std::span<const std::uint8_t>{bytes, contents.value().size()});
    const std::string source_name = newick_path.filename().generic_string();
    const carto::scientific::Provenance provenance{
        "source://cartographer/newick/" + source_name,
        "external-newick",
        "unspecified",
        "cartographer-newick-adapter",
        "",
        source_digest};
    const auto lineage = carto::scientific::LineageGraph::import_newick(
        contents.value(), provenance);
    if (!lineage) {
        print_error(lineage.error().with_context("lineage Newick import"));
        return EXIT_FAILURE;
    }

    std::filesystem::path journal_path = project_path;
    journal_path += ".journal";
    if (std::filesystem::exists(project_path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: lineage Newick import refuses to overwrite an existing project or journal: "
                  << project_path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }

    carto::scientific::ScientificModel model = reference.value().scientific_model();
    if (auto result = model.set_lineage_graph(lineage.value()); !result) {
        print_error(result.error().with_context("lineage Newick import model"));
        return EXIT_FAILURE;
    }
    carto::scientific::ScientificImportLedger ledger =
        model.import_ledger().has_value()
        ? model.import_ledger().value()
        : carto::scientific::ScientificImportLedger{};
    std::uint64_t next_import_id = 1U;
    for (const auto& [id, existing_receipt] : ledger.receipts()) {
        static_cast<void>(existing_receipt);
        if (id.value == std::numeric_limits<std::uint64_t>::max()) {
            std::cerr << "error: reference import ledger has no available receipt id\n";
            return EXIT_FAILURE;
        }
        next_import_id = std::max(next_import_id, id.value + 1U);
    }
    carto::scientific::ScientificImportReceipt receipt{
        carto::scientific::ImportId{next_import_id}, "Newick", source_name,
        "cartographer-newick-adapter", source_digest,
        static_cast<std::uint64_t>(lineage.value().nodes().size()),
        static_cast<std::uint64_t>(lineage.value().nodes().size()),
        {"rooted single-parent topology and explicit Cartographer labels were admitted after strict parsing"},
        {"Newick omits mutation/recombination receipts, genome/morphology digests, and per-node provenance",
         "generic external labels receive deterministic path-derived local IDs",
         "Newick lineage is authoring/reference data and does not imply phenotype, development, or runtime behavior"},
        provenance, {}};
    for (const auto& [id, node] : lineage.value().nodes()) {
        receipt.preservation_report.push_back({
            "lineage:" + std::to_string(id.value),
            node.source_identifier.empty() ? "converted" : "preserved",
            "lineage:node:" + std::to_string(id.value),
            node.source_identifier.empty()
                ? "Newick node admitted with native identity and path-derived or unlabeled source semantics"
                : "Newick node label admitted with stable identity, generation, and source identifier"});
    }
    if (auto result = ledger.insert_receipt(std::move(receipt)); !result) {
        print_error(result.error().with_context("lineage Newick import receipt"));
        return EXIT_FAILURE;
    }
    if (auto result = model.set_import_ledger(std::move(ledger)); !result) {
        print_error(result.error().with_context("lineage Newick import ledger"));
        return EXIT_FAILURE;
    }

    carto::project::ProjectDocument document;
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "lineage-newick-import");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model)); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().commit("scientific.lineage_graph.newick_import"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = document.save_atomic(project_path); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(project_path);
    if (!reopened || !reopened.value().scientific_model().lineage_graph().has_value() ||
        reopened.value().scientific_model().lineage_graph()->serialize() !=
            lineage.value().serialize() ||
        !reopened.value().scientific_model().import_ledger().has_value()) {
        if (!reopened) print_error(reopened.error());
        else std::cerr << "error: imported lineage Newick failed save/reopen verification\n";
        return EXIT_FAILURE;
    }
    std::cout << "imported " << newick_path << " against " << reference_project_path
              << " -> " << project_path
              << " nodes=" << lineage.value().nodes().size()
              << " source_digest=" << source_digest.hex()
              << " journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int export_anatomy_ontology_table(
    const std::filesystem::path& project_path,
    const std::filesystem::path& ontology_path) {
    const auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = document.value().scientific_model();
    if (!scientific.anatomy().has_value()) {
        std::cerr << "error: project has no anatomy model\n";
        return EXIT_FAILURE;
    }
    const auto exported = scientific.anatomy()->export_ontology_table();
    if (!exported) {
        print_error(exported.error().with_context("anatomy ontology-table export"));
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            ontology_path, exported.value().text, "anatomy ontology table"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << ontology_path
              << " terms=" << scientific.anatomy()->terms().size() << '\n';
    for (const auto& note : exported.value().feature_loss_notes) {
        std::cout << "warning: " << note << '\n';
    }
    return EXIT_SUCCESS;
}

int import_anatomy_ontology_table(
    const std::filesystem::path& ontology_path,
    const std::filesystem::path& reference_project_path,
    const std::filesystem::path& project_path) {
    const auto contents = read_bounded_text(
        ontology_path, kAnatomyOntologyTableMaxBytes, "anatomy ontology table");
    if (!contents) {
        print_error(contents.error());
        return EXIT_FAILURE;
    }
    const auto reference = carto::project::ProjectDocument::load(reference_project_path);
    if (!reference) {
        print_error(reference.error().with_context("ontology-table reference project"));
        return EXIT_FAILURE;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(contents.value().data());
    const auto source_digest = carto::assets::sha256(
        std::span<const std::uint8_t>{bytes, contents.value().size()});
    const std::string source_name = ontology_path.filename().generic_string();
    const carto::scientific::Provenance provenance{
        "source://cartographer/ontology-table/" + source_name,
        "external-ontology-table",
        "unspecified",
        "cartographer-ontology-table-adapter",
        "",
        source_digest};
    carto::scientific::AnatomyModel reference_anatomy;
    if (reference.value().scientific_model().anatomy().has_value()) {
        reference_anatomy = reference.value().scientific_model().anatomy().value();
    }
    const auto anatomy = carto::scientific::AnatomyModel::import_ontology_table(
        contents.value(), std::move(reference_anatomy), provenance);
    if (!anatomy) {
        print_error(anatomy.error().with_context("anatomy ontology-table import"));
        return EXIT_FAILURE;
    }

    std::filesystem::path journal_path = project_path;
    journal_path += ".journal";
    if (std::filesystem::exists(project_path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: anatomy ontology-table import refuses to overwrite an existing project or journal: "
                  << project_path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }

    carto::scientific::ScientificModel model = reference.value().scientific_model();
    if (auto result = model.set_anatomy(anatomy.value()); !result) {
        print_error(result.error().with_context("anatomy ontology-table import model"));
        return EXIT_FAILURE;
    }
    carto::scientific::ScientificImportLedger ledger =
        model.import_ledger().has_value()
        ? model.import_ledger().value()
        : carto::scientific::ScientificImportLedger{};
    std::uint64_t next_import_id = 1U;
    for (const auto& [id, existing_receipt] : ledger.receipts()) {
        static_cast<void>(existing_receipt);
        if (id.value == std::numeric_limits<std::uint64_t>::max()) {
            std::cerr << "error: reference import ledger has no available receipt id\n";
            return EXIT_FAILURE;
        }
        next_import_id = std::max(next_import_id, id.value + 1U);
    }
    carto::scientific::ScientificImportReceipt receipt{
        carto::scientific::ImportId{next_import_id}, "OntologyTable", source_name,
        "cartographer-ontology-table-adapter", source_digest,
        static_cast<std::uint64_t>(anatomy.value().terms().size()),
        static_cast<std::uint64_t>(anatomy.value().terms().size()),
        {"ontology term hierarchy, labels, definitions, categories, and release metadata were admitted after strict validation"},
        {"ontology-table import omits parts, tissue regions, relations, geometry, and per-term provenance",
         "ontology terms remain semantic authoring data and do not imply tissue, phenotype, or runtime behavior"},
        provenance, {}};
    for (const auto& [id, term] : anatomy.value().terms()) {
        receipt.preservation_report.push_back({
            "term:" + std::to_string(id.value), "preserved",
            "anatomy:term:" + std::to_string(id.value),
            "ontology identity, hierarchy, label/category, definition, and release metadata admitted"});
        static_cast<void>(term);
    }
    if (auto result = ledger.insert_receipt(std::move(receipt)); !result) {
        print_error(result.error().with_context("anatomy ontology-table import receipt"));
        return EXIT_FAILURE;
    }
    if (auto result = model.set_import_ledger(std::move(ledger)); !result) {
        print_error(result.error().with_context("anatomy ontology-table import ledger"));
        return EXIT_FAILURE;
    }

    carto::project::ProjectDocument document;
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "anatomy-ontology-table-import");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model)); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().commit("scientific.anatomy.ontology_table_import");
        !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = document.save_atomic(project_path); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(project_path);
    if (!reopened || !reopened.value().scientific_model().anatomy().has_value() ||
        reopened.value().scientific_model().anatomy()->serialize() != anatomy.value().serialize() ||
        !reopened.value().scientific_model().import_ledger().has_value()) {
        if (!reopened) print_error(reopened.error());
        else std::cerr << "error: imported anatomy ontology table failed save/reopen verification\n";
        return EXIT_FAILURE;
    }
    std::cout << "imported " << ontology_path << " against " << reference_project_path
              << " -> " << project_path
              << " terms=" << anatomy.value().terms().size()
              << " source_digest=" << source_digest.hex()
              << " journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int export_landmark_set(
    const std::filesystem::path& project_path,
    const std::filesystem::path& landmark_path) {
    const auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = document.value().scientific_model();
    if (!scientific.morphology().has_value()) {
        std::cerr << "error: project has no morphology model\n";
        return EXIT_FAILURE;
    }
    const auto exported = scientific.morphology()->export_landmark_set();
    if (!exported) {
        print_error(exported.error().with_context("morphology landmark-set export"));
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            landmark_path, exported.value().text, "morphology landmark-set"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << landmark_path
              << " landmarks=" << scientific.morphology()->landmarks().size()
              << " structures=" << scientific.morphology()->structures().size() << '\n';
    for (const auto& note : exported.value().feature_loss_notes) {
        std::cout << "warning: " << note << '\n';
    }
    return EXIT_SUCCESS;
}

int import_landmark_set(
    const std::filesystem::path& landmark_path,
    const std::filesystem::path& reference_project_path,
    const std::filesystem::path& project_path) {
    const auto contents = read_bounded_text(
        landmark_path, kMorphologyLandmarkSetMaxBytes, "morphology landmark-set");
    if (!contents) {
        print_error(contents.error());
        return EXIT_FAILURE;
    }
    const auto reference = carto::project::ProjectDocument::load(reference_project_path);
    if (!reference) {
        print_error(reference.error().with_context("landmark-set reference project"));
        return EXIT_FAILURE;
    }
    if (!reference.value().scientific_model().morphology().has_value()) {
        std::cerr << "error: reference project has no morphology model\n";
        return EXIT_FAILURE;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(contents.value().data());
    const auto source_digest = carto::assets::sha256(
        std::span<const std::uint8_t>{bytes, contents.value().size()});
    const std::string source_name = landmark_path.filename().generic_string();
    const carto::scientific::Provenance provenance{
        "source://cartographer/landmarks/" + source_name,
        "external-landmark-set",
        "unspecified",
        "cartographer-landmark-adapter",
        "",
        source_digest};
    const auto morphology = carto::scientific::MorphologyModel::import_landmark_set(
        contents.value(), *reference.value().scientific_model().morphology(), provenance);
    if (!morphology) {
        print_error(morphology.error().with_context("morphology landmark-set import"));
        return EXIT_FAILURE;
    }

    std::filesystem::path journal_path = project_path;
    journal_path += ".journal";
    if (std::filesystem::exists(project_path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: morphology landmark-set import refuses to overwrite an existing project or journal: "
                  << project_path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }

    carto::scientific::ScientificModel model = reference.value().scientific_model();
    if (auto result = model.set_morphology(morphology.value()); !result) {
        print_error(result.error().with_context("morphology landmark-set import model"));
        return EXIT_FAILURE;
    }
    carto::scientific::ScientificImportLedger ledger =
        model.import_ledger().has_value()
        ? model.import_ledger().value()
        : carto::scientific::ScientificImportLedger{};
    std::uint64_t next_import_id = 1U;
    for (const auto& [id, existing_receipt] : ledger.receipts()) {
        static_cast<void>(existing_receipt);
        if (id.value == std::numeric_limits<std::uint64_t>::max()) {
            std::cerr << "error: reference import ledger has no available receipt id\n";
            return EXIT_FAILURE;
        }
        next_import_id = std::max(next_import_id, id.value + 1U);
    }
    carto::scientific::ScientificImportReceipt receipt{
        carto::scientific::ImportId{next_import_id}, "LANDMARK_TSV", source_name,
        "cartographer-landmark-adapter", source_digest,
        static_cast<std::uint64_t>(morphology.value().landmarks().size()),
        static_cast<std::uint64_t>(morphology.value().landmarks().size()),
        {"Landmarks were admitted only after structure-reference, coordinate-frame, and morphology-digest validation"},
        {"Landmark exchange does not carry per-landmark provenance or provider-specific geometry attachments"},
        provenance, {}};
    for (const auto& [id, landmark] : morphology.value().landmarks()) {
        static_cast<void>(landmark);
        receipt.preservation_report.push_back({
            "landmark:" + std::to_string(id.value), "preserved",
            "morphology:landmark:" + std::to_string(id.value),
            "stable identity, structure ownership, coordinate, and frame admitted"});
    }
    if (auto result = ledger.insert_receipt(std::move(receipt)); !result) {
        print_error(result.error().with_context("morphology landmark-set import receipt"));
        return EXIT_FAILURE;
    }
    if (auto result = model.set_import_ledger(std::move(ledger)); !result) {
        print_error(result.error().with_context("morphology landmark-set import ledger"));
        return EXIT_FAILURE;
    }

    carto::project::ProjectDocument document;
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "morphology-landmark-set-import");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model)); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().commit("scientific.morphology.landmark_set_import");
        !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = document.save_atomic(project_path); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(project_path);
    if (!reopened || !reopened.value().scientific_model().morphology().has_value() ||
        reopened.value().scientific_model().morphology()->serialize() !=
            morphology.value().serialize() ||
        !reopened.value().scientific_model().import_ledger().has_value()) {
        if (!reopened) print_error(reopened.error());
        else std::cerr << "error: imported morphology landmark-set failed save/reopen verification\n";
        return EXIT_FAILURE;
    }
    std::cout << "imported " << landmark_path << " against " << reference_project_path
              << " -> " << project_path
              << " landmarks=" << morphology.value().landmarks().size()
              << " source_digest=" << source_digest.hex()
              << " journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int inspect_functional_genome_exchange(const std::filesystem::path& path) {
    const auto exchange = load_functional_genome_exchange(path);
    if (!exchange) {
        print_error(exchange.error());
        return EXIT_FAILURE;
    }
    const auto& value = exchange.value();
    std::size_t preserved = 0U;
    std::size_t converted = 0U;
    std::size_t ignored = 0U;
    std::size_t unsupported = 0U;
    std::size_t ambiguous = 0U;
    std::size_t repaired = 0U;
    for (const auto& disposition : value.import_receipt.preservation_report) {
        if (disposition.disposition == "preserved") ++preserved;
        else if (disposition.disposition == "converted") ++converted;
        else if (disposition.disposition == "ignored") ++ignored;
        else if (disposition.disposition == "unsupported") ++unsupported;
        else if (disposition.disposition == "ambiguous") ++ambiguous;
        else if (disposition.disposition == "repaired") ++repaired;
    }
    std::cout << "functional_genome_exchange " << path << '\n'
              << "format=" << value.import_receipt.format
              << " provider=" << value.import_receipt.provider
              << " source=" << value.import_receipt.source_reference
              << " genes=" << value.genome.genes().size()
              << " semantic_digest=" << value.semantic_digest.hex()
              << " source_digest=" << value.import_receipt.source_digest->hex() << '\n'
              << "preservation=preserved:" << preserved
              << " converted:" << converted
              << " ignored:" << ignored
              << " unsupported:" << unsupported
              << " ambiguous:" << ambiguous
              << " repaired:" << repaired << '\n';
    return EXIT_SUCCESS;
}

int inspect_anatomy_provider_candidate(const std::filesystem::path& path) {
    const auto candidate = load_anatomy_provider_candidate(path);
    if (!candidate) {
        print_error(candidate.error());
        return EXIT_FAILURE;
    }
    const auto& value = candidate.value();
    std::cout << "anatomy_provider_candidate " << path << '\n'
              << "provider=" << value.manifest.provider
              << " publication=" << value.manifest.publication_reference
              << " status=" << value.manifest.status
              << " source_revision=" << value.source_model_revision.value()
              << " bindings=" << value.manifest.bindings().size()
              << " manifest_digest=" << value.manifest_digest.hex() << '\n';
    for (const auto& [id, binding] : value.manifest.bindings()) {
        std::cout << "binding=" << id.value
                  << " semantic_id=" << binding.semantic_id
                  << " laterality=" << binding.laterality
                  << " geometry_digest="
                  << (binding.geometry_digest.has_value() ? "present" : "absent")
                  << " tissue_material="
                  << (binding.tissue_material.empty() ? "absent" : "present") << '\n';
    }
    return EXIT_SUCCESS;
}

int export_anatomy_provider_candidate(
    const std::filesystem::path& project_path,
    const std::filesystem::path& candidate_path) {
    const auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = document.value().scientific_model();
    if (!scientific.anatomy_provider_manifest().has_value()) {
        std::cerr << "error: project has no anatomy provider manifest\n";
        return EXIT_FAILURE;
    }
    const auto expected_revision = document.value().revision();
    const auto candidate = scientific.build_anatomy_provider_candidate(expected_revision);
    if (!candidate) {
        print_error(candidate.error().with_context("anatomy provider candidate export"));
        return EXIT_FAILURE;
    }
    const std::string encoded = candidate.value().serialize();
    if (encoded.empty()) {
        std::cerr << "error: anatomy provider candidate serialization failed closed\n";
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            candidate_path, encoded, "anatomy provider candidate"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << candidate_path
              << " provider=" << candidate.value().manifest.provider
              << " source_revision=" << expected_revision.value()
              << " bindings=" << candidate.value().manifest.bindings().size()
              << " manifest_digest=" << candidate.value().manifest_digest.hex() << '\n';
    return EXIT_SUCCESS;
}

int edit_functional_genome_exchange(
    const std::filesystem::path& input_path,
    std::string_view gene_id_text,
    std::string_view value_text,
    const std::filesystem::path& output_path) {
    const auto gene_id = parse_gene_id_argument(gene_id_text);
    if (!gene_id) {
        print_error(gene_id.error());
        return EXIT_FAILURE;
    }
    const auto value = parse_finite_double_argument(value_text);
    if (!value) {
        print_error(value.error());
        return EXIT_FAILURE;
    }
    const auto exchange = load_functional_genome_exchange(input_path);
    if (!exchange) {
        print_error(exchange.error());
        return EXIT_FAILURE;
    }
    auto edited = exchange.value().genome;
    const auto iterator = edited.genes().find(carto::scientific::GeneId{gene_id.value()});
    if (iterator == edited.genes().end()) {
        std::cerr << "error: functional genome gene id was not found\n";
        return EXIT_FAILURE;
    }
    auto gene = iterator->second;
    gene.value = value.value();
    gene.provenance.source_reference =
        "local://cartographer/functional-genome-edit/gene/" +
        std::to_string(gene_id.value());
    gene.provenance.release = "cartographer-authoring-edit-v1";
    gene.provenance.provider = "cartographer-cli";
    gene.provenance.imported_at_utc.clear();
    gene.provenance.content_digest.reset();
    if (auto result = edited.replace_gene(std::move(gene)); !result) {
        print_error(result.error().with_context("functional genome edit"));
        return EXIT_FAILURE;
    }
    const auto edited_exchange = carto::scientific::FunctionalGenomeExchange::from_import(
        std::move(edited), exchange.value().import_receipt);
    if (!edited_exchange) {
        print_error(edited_exchange.error().with_context("functional genome edit exchange"));
        return EXIT_FAILURE;
    }
    const std::string encoded = edited_exchange.value().serialize();
    if (encoded.empty()) {
        std::cerr << "error: edited functional genome exchange serialization failed closed\n";
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            output_path, encoded, "edited functional genome exchange"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "edited " << input_path << " -> " << output_path
              << " gene=" << gene_id.value()
              << " value=" << value.value()
              << " semantic_digest=" << edited_exchange.value().semantic_digest.hex() << '\n';
    return EXIT_SUCCESS;
}

int export_functional_genome_exchange(
    const std::filesystem::path& project_path,
    const std::filesystem::path& exchange_path) {
    auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto& scientific = document.value().scientific_model();
    if (!scientific.functional_genome().has_value()) {
        std::cerr << "error: project has no functional genome\n";
        return EXIT_FAILURE;
    }
    if (!scientific.import_ledger().has_value() ||
        scientific.import_ledger()->receipts().size() != 1U) {
        std::cerr << "error: functional genome export requires exactly one source import receipt\n";
        return EXIT_FAILURE;
    }
    const auto& receipt = scientific.import_ledger()->receipts().begin()->second;
    const auto exchange = carto::scientific::FunctionalGenomeExchange::from_import(
        *scientific.functional_genome(), receipt);
    if (!exchange) {
        print_error(exchange.error().with_context("functional genome export"));
        return EXIT_FAILURE;
    }
    const std::string encoded = exchange.value().serialize();
    if (encoded.empty()) {
        std::cerr << "error: functional genome exchange serialization failed closed\n";
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(
            exchange_path, encoded, "functional genome exchange"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << exchange_path
              << " genes=" << exchange.value().genome.genes().size()
              << " semantic_digest=" << exchange.value().semantic_digest.hex() << '\n';
    return EXIT_SUCCESS;
}

int import_functional_genome_exchange(
    const std::filesystem::path& exchange_path,
    const std::filesystem::path& project_path) {
    const auto exchange = load_functional_genome_exchange(exchange_path);
    if (!exchange) {
        print_error(exchange.error());
        return EXIT_FAILURE;
    }
    std::filesystem::path journal_path = project_path;
    journal_path += ".journal";
    if (std::filesystem::exists(project_path) || std::filesystem::exists(journal_path)) {
        std::cerr << "error: functional genome import refuses to overwrite an existing project or journal: "
                  << project_path << " / " << journal_path << '\n';
        return EXIT_FAILURE;
    }

    carto::scientific::ScientificModel model;
    if (auto result = model.set_functional_genome(exchange.value().genome); !result) {
        print_error(result.error().with_context("functional genome import"));
        return EXIT_FAILURE;
    }
    carto::scientific::ScientificImportLedger ledger;
    if (auto result = ledger.insert_receipt(exchange.value().import_receipt); !result) {
        print_error(result.error().with_context("functional genome import receipt"));
        return EXIT_FAILURE;
    }
    if (auto result = model.set_import_ledger(std::move(ledger)); !result) {
        print_error(result.error().with_context("functional genome import ledger"));
        return EXIT_FAILURE;
    }

    carto::project::ProjectDocument document;
    carto::journal::Journal journal(journal_path);
    auto transaction = carto::project::ProjectTransaction::begin(
        document, journal, "functional-genome-import");
    if (!transaction) {
        print_error(transaction.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().set_scientific_model(std::move(model)); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = transaction.value().commit("scientific.functional_genome.import"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto saved = document.save_atomic(project_path);
    if (!saved) {
        print_error(saved.error());
        return EXIT_FAILURE;
    }
    const auto reopened = carto::project::ProjectDocument::load(project_path);
    if (!reopened || !reopened.value().scientific_model().functional_genome().has_value() ||
        reopened.value().scientific_model().functional_genome()->serialize() !=
            exchange.value().genome.serialize()) {
        if (!reopened) print_error(reopened.error());
        else std::cerr << "error: imported functional genome failed save/reopen verification\n";
        return EXIT_FAILURE;
    }
    std::cout << "imported " << exchange_path << " -> " << project_path
              << " genes=" << exchange.value().genome.genes().size()
              << " semantic_digest=" << exchange.value().semantic_digest.hex()
              << " journaled=true reopened=true\n";
    return EXIT_SUCCESS;
}

int export_obj(
    const std::filesystem::path& project_path,
    const std::filesystem::path& obj_path,
    std::optional<std::uint64_t> mesh_asset) {
    carto::providers::Registry providers;
    if (auto result = carto::io::register_builtin_obj_providers(providers); !result) {
        print_error(result.error().with_context("OBJ exporter provider"));
        return EXIT_FAILURE;
    }
    if (auto result = providers.resolve("geometry.export.obj"); !result) {
        print_error(result.error().with_context("OBJ exporter capability"));
        return EXIT_FAILURE;
    }
    auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto resolved_mesh = carto::production::resolve_single_mesh_export(
        document.value(), mesh_asset);
    if (!resolved_mesh) {
        print_error(resolved_mesh.error());
        return EXIT_FAILURE;
    }
    auto report = carto::io::export_obj(
        document.value().meshes().at(resolved_mesh.value()), obj_path);
    if (!report) {
        print_error(report.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << obj_path << " mesh_asset=" << resolved_mesh.value()
              << " vertices=" << report.value().vertices
              << " triangles=" << report.value().triangles << '\n';
    for (const auto& warning : report.value().warnings) {
        std::cout << "warning: " << warning << '\n';
    }
    return EXIT_SUCCESS;
}

int export_ply(
    const std::filesystem::path& project_path,
    const std::filesystem::path& ply_path,
    std::optional<std::uint64_t> mesh_asset) {
    carto::providers::Registry providers;
    if (auto result = carto::io::register_builtin_ply_providers(providers); !result) {
        print_error(result.error().with_context("PLY exporter provider"));
        return EXIT_FAILURE;
    }
    if (auto result = providers.resolve("geometry.export.ply"); !result) {
        print_error(result.error().with_context("PLY exporter capability"));
        return EXIT_FAILURE;
    }
    auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto resolved_mesh = carto::production::resolve_single_mesh_export(
        document.value(), mesh_asset);
    if (!resolved_mesh) {
        print_error(resolved_mesh.error());
        return EXIT_FAILURE;
    }
    auto report = carto::io::export_ply(
        document.value().meshes().at(resolved_mesh.value()), ply_path);
    if (!report) {
        print_error(report.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << ply_path << " mesh_asset=" << resolved_mesh.value()
              << " vertices=" << report.value().vertices
              << " faces=" << report.value().faces << " triangles=" << report.value().triangles << '\n';
    for (const auto& warning : report.value().warnings) std::cout << "warning: " << warning << '\n';
    return EXIT_SUCCESS;
}

int export_stl(
    const std::filesystem::path& project_path,
    const std::filesystem::path& stl_path,
    std::optional<std::uint64_t> mesh_asset) {
    carto::providers::Registry providers;
    if (auto result = carto::io::register_builtin_stl_providers(providers); !result) {
        print_error(result.error().with_context("STL exporter provider"));
        return EXIT_FAILURE;
    }
    if (auto result = providers.resolve("geometry.export.stl"); !result) {
        print_error(result.error().with_context("STL exporter capability"));
        return EXIT_FAILURE;
    }
    auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto resolved_mesh = carto::production::resolve_single_mesh_export(
        document.value(), mesh_asset);
    if (!resolved_mesh) {
        print_error(resolved_mesh.error());
        return EXIT_FAILURE;
    }
    auto report = carto::io::export_stl(
        document.value().meshes().at(resolved_mesh.value()), stl_path);
    if (!report) {
        print_error(report.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << stl_path << " mesh_asset=" << resolved_mesh.value()
              << " vertices=" << report.value().vertices
              << " triangles=" << report.value().triangles << '\n';
    for (const auto& warning : report.value().warnings) std::cout << "warning: " << warning << '\n';
    return EXIT_SUCCESS;
}

int import_mesh_to_project(
    const std::filesystem::path& source_path,
    const std::filesystem::path& project_path,
    carto::geometry::EditableMesh mesh,
    const carto::io::IoReport& report) {
    carto::application::ApplicationSession session;
    auto created_project = carto::application::HumanApplicationAccess::dispatch(
        session, carto::application::NewProjectAction{source_path.stem().string()});
    if (!created_project) {
        print_error(created_project.error());
        return EXIT_FAILURE;
    }
    auto baseline = carto::application::HumanApplicationAccess::dispatch(
        session, carto::application::SaveProjectAction{project_path, {}, {}, {}, true});
    if (!baseline) {
        print_error(baseline.error());
        return EXIT_FAILURE;
    }
    auto created_object = carto::application::HumanApplicationAccess::dispatch(
        session, carto::application::CreateMeshObjectAction{source_path.stem().string(), std::move(mesh)});
    if (!created_object) {
        print_error(created_object.error());
        return EXIT_FAILURE;
    }
    auto receipt = carto::application::HumanApplicationAccess::dispatch(
        session, carto::application::SaveProjectAction{});
    if (!receipt) {
        print_error(receipt.error());
        return EXIT_FAILURE;
    }
    std::cout << "imported " << source_path << " -> " << project_path
              << " vertices=" << report.vertices << " faces=" << report.faces
              << " triangles=" << report.triangles << " journaled=true\n";
    for (const auto& warning : report.warnings) std::cout << "warning: " << warning << '\n';
    return EXIT_SUCCESS;
}

int import_gltf_scene(const std::filesystem::path& path,const std::filesystem::path& output) {
    if(std::filesystem::exists(output)){std::cerr<<"refusing to replace an existing project; import through the desktop to append undoably\n";return EXIT_FAILURE;}
    std::ifstream input(path,std::ios::binary|std::ios::ate);const auto size=input?input.tellg():std::streampos(-1);
    if(size<=0||size>std::streamoff(128U*1024U*1024U)){std::cerr<<"GLTF/GLB must be readable and within 128 MiB\n";return EXIT_FAILURE;}
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));input.seekg(0);input.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));if(!input)return EXIT_FAILURE;
    auto captured=carto::io::capture_gltf_scene_source(path,bytes);if(!captured){print_error(captured.error());return EXIT_FAILURE;}
    auto parsed=carto::io::import_gltf_scene(captured.value(),{.import_skins=true});if(!parsed){print_error(parsed.error());return EXIT_FAILURE;}
    carto::application::ApplicationSession session;
    const auto send=[&](const carto::application::ApplicationAction& action){auto r=carto::application::HumanApplicationAccess::dispatch(session,action);if(!r)print_error(r.error());return bool(r);};
    if(!send(carto::application::NewProjectAction{path.stem().string()})||!send(carto::application::SaveProjectAction{output, {}, {}, {}, true}))return EXIT_FAILURE;
    carto::ui::UiController controller(session);
    const auto snapshot=controller.snapshot();
    auto imported=controller.import_static_gltf_scene(path,snapshot.project_generation,
        snapshot.project_revision,snapshot.source_namespace,true,"CLI confirmed source reuse");
    if(!imported){print_error(imported.error());return EXIT_FAILURE;}
    if(!send(carto::application::SaveProjectAction{}))return EXIT_FAILURE;
    const auto admitted=session.snapshot();
    if(admitted.source_assets.size()!=1U){std::cerr<<"imported source mapping is unavailable\n";return EXIT_FAILURE;}
    const auto& products=admitted.source_assets.front().document_products;
    const auto count_products=[&](carto::assets::SourceDocumentProductKind kind){
        return std::count_if(products.begin(),products.end(),[&](const auto& product){return product.kind==kind;});
    };
    std::size_t clips=0U;
    for(const auto& skin:parsed.value().skins)clips+=skin.clips.size();
    std::cout<<"imported glTF scene: nodes="<<count_products(carto::assets::SourceDocumentProductKind::node)
             <<" meshes="<<count_products(carto::assets::SourceDocumentProductKind::mesh)
             <<" materials="<<count_products(carto::assets::SourceDocumentProductKind::material)
             <<" skins="<<parsed.value().skins.size()<<" clips="<<clips<<" journaled=true\n";
    for(const auto& warning:imported.value().warnings)std::cout<<"warning: "<<warning.message<<'\n';return EXIT_SUCCESS;
}
int import_obj(const std::filesystem::path& obj_path, const std::filesystem::path& project_path) {
    carto::providers::Registry providers;
    if (auto result = carto::io::register_builtin_obj_providers(providers); !result) {
        print_error(result.error().with_context("OBJ importer provider"));
        return EXIT_FAILURE;
    }
    if (auto result = providers.resolve("geometry.import.obj"); !result) {
        print_error(result.error().with_context("OBJ importer capability"));
        return EXIT_FAILURE;
    }
    auto imported = carto::io::import_obj(obj_path);
    if (!imported) {
        print_error(imported.error());
        return EXIT_FAILURE;
    }
    return import_mesh_to_project(obj_path, project_path, std::move(imported.value().mesh),
                                  imported.value().report);
}

int import_ply(const std::filesystem::path& ply_path, const std::filesystem::path& project_path) {
    carto::providers::Registry providers;
    if (auto result = carto::io::register_builtin_ply_providers(providers); !result) {
        print_error(result.error().with_context("PLY importer provider"));
        return EXIT_FAILURE;
    }
    if (auto result = providers.resolve("geometry.import.ply"); !result) {
        print_error(result.error().with_context("PLY importer capability"));
        return EXIT_FAILURE;
    }
    auto imported = carto::io::import_ply(ply_path);
    if (!imported) {
        print_error(imported.error());
        return EXIT_FAILURE;
    }
    return import_mesh_to_project(ply_path, project_path, std::move(imported.value().mesh),
                                  imported.value().report);
}

int import_stl(const std::filesystem::path& stl_path, const std::filesystem::path& project_path) {
    carto::providers::Registry providers;
    if (auto result = carto::io::register_builtin_stl_providers(providers); !result) {
        print_error(result.error().with_context("STL importer provider"));
        return EXIT_FAILURE;
    }
    if (auto result = providers.resolve("geometry.import.stl"); !result) {
        print_error(result.error().with_context("STL importer capability"));
        return EXIT_FAILURE;
    }
    auto imported = carto::io::import_stl(stl_path);
    if (!imported) {
        print_error(imported.error());
        return EXIT_FAILURE;
    }
    return import_mesh_to_project(stl_path, project_path, std::move(imported.value().mesh),
                                  imported.value().report);
}

int export_interchange(
    const std::filesystem::path& project_path,
    const std::filesystem::path& output_path,
    bool binary_container, std::uint32_t graph_bake_resolution = 0,
    bool whole_scene_materials = false, bool source_z_up = false, bool large_bake_budget = false) {
    const auto linked = carto::project::has_condition_link_companions(project_path);
    if (!linked) { print_error(linked.error()); return EXIT_FAILURE; }
    if (linked.value()) {
        std::cerr << "error: linked CONDITION geometry requires validated scene resolution before export\n";
        return EXIT_FAILURE;
    }
    carto::providers::Registry providers;
    if (auto result = carto::io::register_builtin_gltf_providers(providers); !result) {
        print_error(result.error().with_context("glTF exporter provider"));
        return EXIT_FAILURE;
    }
    const std::string_view capability = binary_container
        ? "geometry.export.glb"
        : "geometry.export.gltf";
    if (auto result = providers.resolve(capability); !result) {
        print_error(result.error().with_context("glTF exporter capability"));
        return EXIT_FAILURE;
    }
    auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    if (document.value().meshes().empty()) {
        std::cerr << "error: project has no mesh assets\n";
        return EXIT_FAILURE;
    }
    const std::size_t image_limit = whole_scene_materials ? 256U : 64U;
    const std::uint64_t image_bytes = whole_scene_materials ? 512ULL * 1024ULL * 1024ULL : 64ULL * 1024ULL * 1024ULL;
    carto::io::GltfExportOptions options{project_path,{},graph_bake_resolution,image_limit,image_bytes,source_z_up,{}};
    if (large_bake_budget) {
        options.graph_bake_texel_limit = 8ULL * 4096ULL * 4096ULL;
        options.graph_bake_work_byte_limit = 1792ULL * 1024ULL * 1024ULL;
        options.embedded_image_byte_limit = std::max<std::uint64_t>(options.embedded_image_byte_limit,
                                                                   320ULL * 1024ULL * 1024ULL);
    }
    auto report = binary_container
        ? carto::io::export_glb(document.value(), output_path, options)
        : carto::io::export_gltf(document.value(), output_path, options);
    if (!report) {
        print_error(report.error());
        return EXIT_FAILURE;
    }
    std::cout << "exported " << output_path << " profile=cartographer-gltf-v1"
              << " container=" << (binary_container ? "glb-v2" : "gltf-json")
              << " objects=" << report.value().objects
              << " meshes=" << report.value().meshes
              << " vertices=" << report.value().vertices
              << " triangles=" << report.value().triangles
              << " index_bytes=" << report.value().index_bytes
              << " index_type=" << (report.value().used_uint32_indices ? "uint32" : "uint16")
              << " materials=" << report.value().materials
              << " textures=" << report.value().textures
              << " images=" << report.value().images
              << " embedded_image_bytes=" << report.value().embedded_image_bytes
              << " embedded_image_limit=" << image_limit
              << '\n';
    for (const auto& warning : report.value().warnings) {
        std::cout << "warning: " << warning << '\n';
    }
    return EXIT_SUCCESS;
}

const char* preparation_stage_name(carto::production::PreparationStage stage) {
    using carto::production::PreparationStage;
    switch (stage) {
    case PreparationStage::resolve: return "resolve";
    case PreparationStage::plan: return "plan";
    case PreparationStage::validate: return "validate";
    case PreparationStage::execute: return "execute";
    case PreparationStage::verify: return "verify";
    case PreparationStage::publish: return "publish";
    }
    return "unknown";
}

Result<carto::production::PreparationProfile> load_preparation_profile(
    const std::filesystem::path& path) {
    const auto text = read_bounded_text(
        path, carto::production::kMaxPreparationProfileBytes,
        "preparation profile");
    if (!text) {
        return Result<carto::production::PreparationProfile>::failure(
            text.error());
    }
    const auto profile = carto::production::PreparationProfile::deserialize(
        text.value());
    if (!profile) {
        return Result<carto::production::PreparationProfile>::failure(
            profile.error().with_context("preparation profile " + path.string()));
    }
    return profile;
}

int write_default_preparation_profile(const std::filesystem::path& path) {
    const auto profile = carto::production::portable_preparation_profile();
    const auto digest = profile.canonical_digest();
    if (!digest) {
        print_error(digest.error());
        return EXIT_FAILURE;
    }
    if (const auto written = write_new_text_atomically(
            path, profile.serialize(), "preparation profile"); !written) {
        print_error(written.error());
        return EXIT_FAILURE;
    }
    std::cout << "preparation_profile_written"
              << " identity=" << profile.identity
              << " digest=" << digest.value().hex()
              << " path=" << std::quoted(path.string()) << '\n';
    return EXIT_SUCCESS;
}

int inspect_preparation_profile(const std::filesystem::path& path) {
    const auto profile = load_preparation_profile(path);
    if (!profile) {
        print_error(profile.error());
        return EXIT_FAILURE;
    }
    const auto digest = profile.value().canonical_digest();
    if (!digest) {
        print_error(digest.error());
        return EXIT_FAILURE;
    }
    std::cout << "preparation_profile"
              << " identity=" << profile.value().identity
              << " digest=" << digest.value().hex()
              << " active_render_uv="
              << (profile.value().use_active_render_uv ? "true" : "false")
              << " unique_lightmap_uv="
              << (profile.value().include_unique_lightmap_uv ? "true" : "false")
              << " tangents="
              << (profile.value().generate_tangents_when_uv_present ? "true" : "false")
              << " lookdev="
              << (profile.value().include_lookdev ? "true" : "false")
              << " required_lookdev="
              << (profile.value().require_lookdev_for_material_regions ? "true" : "false")
              << '\n';
    return EXIT_SUCCESS;
}

int print_preparation_report(const carto::production::PreparationOperationReport& report,
                             const std::filesystem::path& output_root);

#if defined(CARTO_CLI_HAS_LINKED_SCENE_PROVIDER)
// Linked CONDITION scenes: the provider verifies the binding, journals, asset
// projects and surface bundles, then every linked part is prepared under its
// own source authority. Only the full scene scope is supported.
int prepare_linked_project(int argc, char** argv) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const std::filesystem::path output_root(argv[3]);
    int scope_index = 4;
    production::PreparationProfile profile = production::portable_preparation_profile();
    if (argc >= 7 && std::string_view(argv[scope_index]) == "--profile") {
        const auto loaded = load_preparation_profile(argv[scope_index + 1]);
        if (!loaded) { print_error(loaded.error()); return EXIT_FAILURE; }
        profile = loaded.value();
        scope_index += 2;
    }
    if (scope_index + 1 != argc || std::string_view(argv[scope_index]) != "scene") {
        std::cerr << "error: linked CONDITION scenes are prepared only with the full 'scene' scope\n";
        return EXIT_FAILURE;
    }
    const auto current = production::read_selected_prepared_scene(output_root);
    if (!current) { print_error(current.error().with_context("prepared output baseline")); return EXIT_FAILURE; }
    std::optional<assets::Sha256Digest> expected;
    if (current.value().has_value()) expected = current.value()->prepared_scene_digest;
    const auto report = carto::linked_scene::prepare_linked_scene(project_path, output_root, profile, expected);
    return print_preparation_report(report, output_root);
}
#endif

int prepare_project(int argc, char** argv) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const std::filesystem::path output_root(argv[3]);
    const auto linked = project::has_condition_link_companions(project_path);
    if (!linked) { print_error(linked.error()); return EXIT_FAILURE; }
    if (linked.value()) {
#if defined(CARTO_CLI_HAS_LINKED_SCENE_PROVIDER)
        return prepare_linked_project(argc, argv);
#else
        std::cerr << "error: linked CONDITION geometry requires validated scene resolution before preparation "
                     "(this build has no CONDITION linked-scene provider)\n";
        return EXIT_FAILURE;
#endif
    }
    int scope_index = 4;
    bool source_z_up = false;
    if (scope_index < argc && std::string_view(argv[scope_index]) == "--source-z-up") {
        source_z_up = true;
        ++scope_index;
    }
    production::PreparationProfile profile =
        production::portable_preparation_profile();
    if (argc >= 7 && std::string_view(argv[scope_index]) == "--profile") {
        const auto loaded = load_preparation_profile(argv[scope_index + 1]);
        if (!loaded) {
            print_error(loaded.error());
            return EXIT_FAILURE;
        }
        profile = loaded.value();
        scope_index += 2;
    }
    if (scope_index >= argc) {
        std::cerr << "error: prepare requires an explicit scope\n";
        return EXIT_FAILURE;
    }
    const std::string_view scope_name(argv[scope_index]);
    const int scope_argument_count = argc - scope_index;
    auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }

    production::PreparationScopeRequest scope;
    scope.expected_source_revision = document.value().revision();
    if (scope_name == "scene" && scope_argument_count == 1) {
        scope.kind = production::PreparationScopeKind::scene;
    } else if (scope_name == "asset" && scope_argument_count == 2) {
        scope.kind = production::PreparationScopeKind::asset;
        const auto identity = parse_mesh_asset_id_argument(argv[scope_index + 1]);
        if (!identity) {
            print_error(identity.error());
            return EXIT_FAILURE;
        }
        scope.asset_ids.push_back(identity.value());
    } else if (scope_name == "assembly" && scope_argument_count == 2) {
        scope.kind = production::PreparationScopeKind::assembly;
        const auto identity = parse_mesh_asset_id_argument(argv[scope_index + 1]);
        if (!identity) {
            print_error(identity.error());
            return EXIT_FAILURE;
        }
        scope.node_ids.push_back(identity.value());
    } else if (scope_name == "selection" && scope_argument_count >= 2) {
        scope.kind = production::PreparationScopeKind::selection;
        for (int index = scope_index + 1; index < argc; ++index) {
            const auto identity = parse_mesh_asset_id_argument(argv[index]);
            if (!identity) {
                print_error(identity.error());
                return EXIT_FAILURE;
            }
            scope.node_ids.push_back(identity.value());
        }
        std::sort(scope.node_ids.begin(), scope.node_ids.end());
    } else {
        std::cerr << "error: prepare scope must be scene, asset <mesh-id>, "
                     "assembly <node-id>, or selection <node-id>...\n";
        return EXIT_FAILURE;
    }

    const auto current = production::read_selected_prepared_scene(output_root);
    if (!current) {
        print_error(current.error().with_context("prepared output baseline"));
        return EXIT_FAILURE;
    }
    std::optional<assets::Sha256Digest> expected;
    if (current.value().has_value()) {
        expected = current.value()->prepared_scene_digest;
    }
    auto source_root = project_path.parent_path();
    if (source_root.empty()) source_root = std::filesystem::current_path();
    production::PreparationOperationRequest request{
        .scope = std::move(scope),
        .profile = std::move(profile),
        .source_root = std::move(source_root),
        .output_root = output_root,
        .expected_selected_digest = expected,
        .stop_token = {},
        .coordinate_override = {},
    };
    if (source_z_up) {
        request.coordinate_override = production::PreparedCoordinateConvention{
            .meters_per_unit = 1.0,
            .handedness = production::PreparedHandedness::right_handed,
            .up = production::PreparedAxis::positive_z,
            .forward = production::PreparedAxis::positive_y,
        };
    }
    const auto report = production::prepare_and_publish(document.value(), request);
    return print_preparation_report(report, output_root);
}

int print_preparation_report(const carto::production::PreparationOperationReport& report,
                             const std::filesystem::path& output_root) {
    using namespace carto;
    for (const auto& diagnostic : report.diagnostics) {
        std::cerr << "diagnostic code=" << diagnostic.code
                  << " stage=" << preparation_stage_name(diagnostic.stage)
                  << " message=" << std::quoted(diagnostic.message);
        if (diagnostic.source_primary.has_value()) {
            std::cerr << " source_primary=" << diagnostic.source_primary.value();
        }
        if (diagnostic.source_secondary.has_value()) {
            std::cerr << " source_secondary=" << diagnostic.source_secondary.value();
        }
        if (!diagnostic.capability.empty()) {
            std::cerr << " capability=" << diagnostic.capability;
        }
        std::cerr << '\n';
    }
    if (!report.succeeded()) return EXIT_FAILURE;
    std::cout << "prepared"
              << " operation=" << report.operation_id.hex()
              << " source_revision=" << report.source_revision.value()
              << " profile=" << report.envelope->profile_identity
              << " profile_digest=" << report.envelope->profile_digest.hex()
              << " assets=" << report.resolved_scope->asset_ids.size()
              << " nodes=" << report.resolved_scope->node_ids.size()
              << " products=" << report.envelope->products.size()
              << " revision=" << report.publication->prepared_scene_digest.hex()
              << " reused="
              << (report.publication->reused_immutable_revision ? "true" : "false")
              << " output=" << std::quoted(output_root.string()) << '\n';
    return EXIT_SUCCESS;
}

int bake_ambient_occlusion(char** argv, bool use_d3d12_backend = false) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto mesh_asset = parse_mesh_asset_id_argument(argv[3]);
    const auto uv_set = parse_bake_u64_argument(argv[4], "UV set id");
    const auto width = parse_bake_u32_argument(argv[5], "texture width");
    const auto height = parse_bake_u32_argument(argv[6], "texture height");
    const auto tile_u = parse_bake_u32_argument(argv[7], "UDIM tile U");
    const auto tile_v = parse_bake_u32_argument(argv[8], "UDIM tile V");
    const auto sample_count = parse_bake_u32_argument(argv[9], "AO sample count");
    const auto max_distance = parse_bake_positive_double_argument(
        argv[10], "AO maximum distance");
    const auto seed = parse_bake_u64_argument(argv[11], "AO seed");
    const std::filesystem::path output_root(argv[12]);
    const auto report_parse_failure = [](const auto& result) {
        if (result) return false;
        print_error(result.error());
        return true;
    };
    if (report_parse_failure(mesh_asset) || report_parse_failure(uv_set) ||
        report_parse_failure(width) || report_parse_failure(height) ||
        report_parse_failure(tile_u) || report_parse_failure(tile_v) ||
        report_parse_failure(sample_count) || report_parse_failure(max_distance) ||
        report_parse_failure(seed)) return EXIT_FAILURE;
    if (output_root.empty() || output_root.filename().empty()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
            "bake output directory must name a new directory"));
        return EXIT_FAILURE;
    }

    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto mesh = document.value().meshes().find(mesh_asset.value());
    if (mesh == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "AO bake mesh asset does not exist in the project"));
        return EXIT_FAILURE;
    }
    const std::string mesh_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(mesh_asset.value());
    const auto source_binding = production::bind_bake_source(mesh_identity, mesh->second);
    const auto target_binding = production::bind_bake_target(
        mesh_identity, mesh->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }

    production::AmbientOcclusionRecipe recipe;
    recipe.binding.identity = "bake/ao/mesh/" + std::to_string(mesh_asset.value()) +
        "/uv/" + std::to_string(uv_set.value()) + "/tile/" +
        std::to_string(tile_u.value()) + "/" + std::to_string(tile_v.value());
    recipe.binding.source = source_binding.value();
    recipe.binding.target = target_binding.value();
    recipe.binding.target_uv_set = uv_set.value();
    recipe.binding.width = width.value();
    recipe.binding.height = height.value();
    recipe.binding.tile_u = tile_u.value();
    recipe.binding.tile_v = tile_v.value();
    recipe.sample_count = sample_count.value();
    recipe.max_distance = max_distance.value();
    recipe.origin_bias = 1e-4;
    recipe.seed = seed.value();
    if (auto result = recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto recipe_digest = recipe.canonical_digest();
    if (!recipe_digest) {
        print_error(recipe_digest.error());
        return EXIT_FAILURE;
    }

    std::optional<production::AmbientOcclusionExecutionReport> cpu_report;
#if CARTO_CLI_HAS_D3D12_BAKE
    std::optional<d3d12::D3D12AmbientOcclusionBakeReport> d3d12_report;
#endif
    const production::AmbientOcclusionMapArtifact* artifact = nullptr;
    std::string platform_profile = "carto.cpu-reference.v1";
    const auto started = std::chrono::steady_clock::now();
    if (use_d3d12_backend) {
#if CARTO_CLI_HAS_D3D12_BAKE
        const auto device_result = d3d12::D3D12Device::create();
        if (!device_result) {
            print_error(device_result.error().with_context("D3D12 AO bake worker"));
            return EXIT_FAILURE;
        }
        d3d12_report.emplace(d3d12::compile_ambient_occlusion_d3d12(
            *device_result.value(), recipe, mesh->second, mesh->second));
        for (const auto& diagnostic : d3d12_report->bake.diagnostics) {
            std::cerr << "diagnostic code=" << diagnostic.code
                      << " message=" << std::quoted(diagnostic.message) << '\n';
        }
        if (!d3d12_report->succeeded()) return EXIT_FAILURE;
        const auto profile = d3d12::d3d12_bake_platform_profile(
            *d3d12_report->projection);
        if (!profile) {
            print_error(profile.error());
            return EXIT_FAILURE;
        }
        platform_profile = profile.value();
        artifact = &*d3d12_report->bake.artifact;
#else
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "D3D12 AO backend is not enabled in this CLI build"));
        return EXIT_FAILURE;
#endif
    } else {
        cpu_report.emplace(production::compile_ambient_occlusion_cpu(
            recipe, mesh->second, mesh->second));
        for (const auto& diagnostic : cpu_report->diagnostics) {
            std::cerr << "diagnostic code=" << diagnostic.code
                      << " message=" << std::quoted(diagnostic.message) << '\n';
        }
        if (!cpu_report->succeeded() || !cpu_report->artifact.has_value()) {
            return EXIT_FAILURE;
        }
        artifact = &*cpu_report->artifact;
    }
    const auto finished = std::chrono::steady_clock::now();

    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document) {
        print_error(current_document.error().with_context(
            "reloading project before AO bake publication"));
        return EXIT_FAILURE;
    }
    if (current_document.value().source_namespace() !=
        document.value().source_namespace()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project source namespace changed while the AO bake was running"));
        return EXIT_FAILURE;
    }
    const auto current_mesh = current_document.value().meshes().find(mesh_asset.value());
    if (current_mesh == current_document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project AO bake mesh disappeared while the bake was running"));
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_bake_sources(
            recipe.binding, current_mesh->second, current_mesh->second); !result) {
        print_error(result.error().with_context(
            "revalidating project mesh before AO bake publication"));
        return EXIT_FAILURE;
    }

    const auto payload = artifact->serialize();
    const auto cook_key = production::bake_ambient_occlusion_cook_key(
        recipe, platform_profile);
    if (!payload || !cook_key) {
        print_error(!payload ? payload.error() : cook_key.error());
        return EXIT_FAILURE;
    }
    production::ProductionArtifactReceipt receipt;
    receipt.key = cook_key.value();
    receipt.status = production::ReceiptStatus::admitted;
    receipt.output_digest = assets::sha256(payload.value());
    receipt.output_bytes = payload.value().size();
    if (use_d3d12_backend) {
        receipt.quality.measured_error = 0.0;
        receipt.quality.importance = 1.0;
        receipt.quality.confidence = 1.0;
    }
    receipt.cost.cook_milliseconds = std::chrono::duration<double, std::milli>(
        finished - started).count();
#if CARTO_CLI_HAS_D3D12_BAKE
    // Publication checks this against the sealed dispatch measurement.
    if (use_d3d12_backend) {
        const auto timing = d3d12::measure_bake_dispatch_time(
            std::span<const d3d12::D3D12ProjectionReport>{&*d3d12_report->projection, 1U});
        if (!timing) {
            print_error(timing.error());
            return EXIT_FAILURE;
        }
        receipt.cost.gpu_milliseconds = static_cast<double>(timing.value()) / 1'000'000.0;
    }
#endif
    receipt.cost.disk_bytes = receipt.output_bytes;
    if (auto result = receipt.refresh_digest(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }

    std::error_code output_error;
    const auto parent = output_root.parent_path();
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, output_error) || output_error ||
         !std::filesystem::is_directory(parent, output_error) || output_error)) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "bake output parent directory is unavailable"));
        return EXIT_FAILURE;
    }
    const auto output_entry = path_entry_exists_no_follow(
        output_root, "AO bake output directory");
    if (!output_entry) {
        print_error(output_entry.error());
        return EXIT_FAILURE;
    }
    if (output_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake output directory refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    std::filesystem::path staging_root = output_root;
    staging_root += ".pending-" + recipe_digest.value().hex().substr(0U, 16U);
    const auto staging_entry = path_entry_exists_no_follow(
        staging_root, "AO bake staging directory");
    if (!staging_entry) {
        print_error(staging_entry.error());
        return EXIT_FAILURE;
    }
    if (staging_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake staging directory already exists and requires inspection"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (!std::filesystem::create_directory(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "unable to create the new bake staging directory"));
        return EXIT_FAILURE;
    }

    try {
        assets::BlobStore blobs(staging_root / "blobs");
        production::ProductionArtifactStore artifact_store(blobs);
        const production::AuthoritativeSource current_source{
            recipe.binding.source.identity,
            recipe.binding.source.revision,
            recipe.binding.source.content_digest};
        const production::AdmissionPolicy policy;
        if (use_d3d12_backend) {
#if CARTO_CLI_HAS_D3D12_BAKE
            if (auto result = d3d12::publish_ambient_occlusion_map_d3d12(
                    artifact_store, receipt, *d3d12_report,
                    current_mesh->second, current_mesh->second, policy,
                    platform_profile); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
#endif
        } else if (auto result = production::publish_ambient_occlusion_map(
                artifact_store, receipt, *artifact, current_mesh->second,
                current_mesh->second, policy, platform_profile); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        const auto reopened = production::read_ambient_occlusion_map(
            artifact_store, recipe, current_mesh->second, current_mesh->second,
            policy, platform_profile);
        if (!reopened) {
            print_error(reopened.error());
            return EXIT_FAILURE;
        }
        const std::string ledger_text = artifact_store.ledger().serialize();
        const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text);
        if (!ledger || ledger.value().size() != 1U) {
            print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "AO bake receipt ledger did not reopen with exactly one record")
                : ledger.error());
            return EXIT_FAILURE;
        }
        const auto manifest_write = write_new_text_atomically(
            staging_root / "receipts.carto-production-receipts", ledger_text,
            "AO bake receipt ledger");
        if (!manifest_write) {
            print_error(manifest_write.error());
            return EXIT_FAILURE;
        }
        const auto reopened_manifest = read_bounded_text(
            staging_root / "receipts.carto-production-receipts",
            production::ProductionReceiptLedger::max_serialized_bytes,
            "AO bake receipt ledger");
        if (!reopened_manifest ||
            !production::ProductionReceiptLedger::deserialize(reopened_manifest.value())) {
            print_error(reopened_manifest
                ? core::Diagnostic(core::ErrorCode::validation_failed,
                    "AO bake receipt manifest failed read-back validation")
                : reopened_manifest.error());
            return EXIT_FAILURE;
        }
        if (reopened.value().artifact_digest != artifact->artifact_digest) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "published AO artifact does not match the compiled artifact"));
            return EXIT_FAILURE;
        }
        output_error.clear();
        std::filesystem::rename(staging_root, output_root, output_error);
        if (output_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "atomic bake output publication failed; inspect the staging directory"));
            return EXIT_FAILURE;
        }
        std::cout << "baked"
                  << " kind=ambient-occlusion"
                  << " evidence=" << (use_d3d12_backend
                      ? "carto.d3d12.cpu-reference-parity" : "carto.cpu-reference")
                  << " platform_profile=" << std::quoted(platform_profile)
                  << " source=" << std::quoted(current_source.identity)
                  << " source_revision=" << current_source.revision.value()
                  << " source_digest=" << current_source.content_digest.hex()
                  << " mesh=" << mesh_asset.value()
                  << " uv_set=" << uv_set.value()
                  << " tile=" << tile_u.value() << ',' << tile_v.value()
                  << " covered_texels=" << artifact->covered_texels
                  << " rays_cast=" << artifact->rays_cast
                  << " sampling_standard_error_upper_bound="
                  << artifact->sampling_standard_error_upper_bound
                  << " artifact_digest=" << artifact->artifact_digest.hex()
                  << " payload_digest=" << receipt.output_digest.hex()
                  << " receipt_digest=" << receipt.receipt_digest.hex();
#if CARTO_CLI_HAS_D3D12_BAKE
        if (d3d12_report.has_value()) {
            const auto& worker = *d3d12_report->projection;
            std::cout << " adapter=" << std::quoted(worker.adapter_name)
                      << " adapter_id=" << std::quoted(worker.stable_adapter_id)
                      << " driver=" << std::quoted(worker.driver)
                      << " request_digest=" << worker.request_digest.hex()
                      << " shader_source_digest=" << worker.shader_source_digest.hex()
                      << " shader_binary_digest=" << worker.shader_binary_digest.hex()
                      << " worker_wall_nanoseconds=" << worker.wall_time_nanoseconds;
        }
#endif
        std::cout << " output=" << std::quoted(output_root.string()) << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("AO bake publication failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}



int inspect_ambient_occlusion_bake(
    const std::filesystem::path& project_path,
    std::string_view mesh_id_text,
    const std::filesystem::path& output_root) {
    using namespace carto;
    const auto mesh_asset = parse_mesh_asset_id_argument(mesh_id_text);
    if (!mesh_asset) {
        print_error(mesh_asset.error());
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto mesh = document.value().meshes().find(mesh_asset.value());
    if (mesh == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "AO bake mesh asset does not exist in the project"));
        return EXIT_FAILURE;
    }
    const auto ledger_text = read_bounded_text(
        output_root / "receipts.carto-production-receipts",
        production::ProductionReceiptLedger::max_serialized_bytes,
        "AO bake receipt ledger");
    if (!ledger_text) {
        print_error(ledger_text.error());
        return EXIT_FAILURE;
    }
    const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text.value());
    if (!ledger || ledger.value().size() != 1U) {
        print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
            "AO bake receipt ledger must contain exactly one record") : ledger.error());
        return EXIT_FAILURE;
    }
    const production::ProductionArtifactReceipt& receipt = ledger.value().records().front();
    const bool d3d12_profile = receipt.key.platform_profile.rfind(
        "carto.d3d12.", 0U) == 0U;
    if (receipt.status != production::ReceiptStatus::admitted ||
        receipt.key.kind != production::ArtifactKind::baked_texture ||
        receipt.key.algorithm != production::kBakeAmbientOcclusionAlgorithm ||
        (!d3d12_profile && receipt.key.platform_profile != "carto.cpu-reference.v1")) {
        print_error(core::Diagnostic(core::ErrorCode::validation_failed,
            "receipt ledger does not contain one admitted CPU or D3D12 AO artifact"));
        return EXIT_FAILURE;
    }

    try {
        assets::BlobStore blobs(output_root / "blobs");
        const auto payload = blobs.read(receipt.output_digest);
        if (!payload || payload.value().size() != receipt.output_bytes ||
            assets::sha256(payload.value()) != receipt.output_digest) {
            print_error(payload ? core::Diagnostic(core::ErrorCode::validation_failed,
                "AO bake payload disagrees with its production receipt") : payload.error());
            return EXIT_FAILURE;
        }
        const auto artifact = production::AmbientOcclusionMapArtifact::deserialize(
            payload.value());
        if (!artifact) {
            print_error(artifact.error());
            return EXIT_FAILURE;
        }
        if (auto result = production::validate_bake_sources(
                artifact.value().recipe.binding, mesh->second, mesh->second); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        const auto expected_key = production::bake_ambient_occlusion_cook_key(
            artifact.value().recipe, receipt.key.platform_profile);
        if (!expected_key || expected_key.value() != receipt.key ||
            artifact.value().recipe.binding.source.identity !=
                document.value().source_namespace() + "/mesh/" +
                    std::to_string(mesh_asset.value())) {
            print_error(expected_key ? core::Diagnostic(core::ErrorCode::stale_data,
                "AO bake recipe or source identity does not match the current project")
                : expected_key.error());
            return EXIT_FAILURE;
        }
        std::cout << "verified"
                  << " kind=ambient-occlusion"
                  << " verification=artifact-source-receipt-readback"
                  << " platform_profile=" << std::quoted(receipt.key.platform_profile)
                  << " source=" << std::quoted(receipt.key.source.identity)
                  << " source_revision=" << receipt.key.source.revision.value()
                  << " source_digest=" << receipt.key.source.content_digest.hex()
                  << " mesh=" << mesh_asset.value()
                  << " uv_set=" << artifact.value().recipe.binding.target_uv_set
                  << " covered_texels=" << artifact.value().covered_texels
                  << " rays_cast=" << artifact.value().rays_cast
                  << " artifact_digest=" << artifact.value().artifact_digest.hex()
                  << " payload_digest=" << receipt.output_digest.hex()
                  << " receipt_digest=" << receipt.receipt_digest.hex()
                  << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("AO bake verification failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

carto::production::AmbientOcclusionRecipe make_ambient_occlusion_tile_base_recipe(
    const carto::production::BakeMeshBinding& source,
    const carto::production::BakeMeshBinding& target,
    std::uint32_t uv_set,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t sample_count,
    double max_distance,
    std::uint64_t seed,
    std::uint64_t mesh_asset) {
    carto::production::AmbientOcclusionRecipe recipe;
    recipe.binding.identity = "bake/ao/mesh/" + std::to_string(mesh_asset) +
        "/uv/" + std::to_string(uv_set);
    recipe.binding.source = source;
    recipe.binding.target = target;
    recipe.binding.target_uv_set = uv_set;
    recipe.binding.width = width;
    recipe.binding.height = height;
    recipe.sample_count = sample_count;
    recipe.max_distance = max_distance;
    recipe.origin_bias = 1e-4;
    recipe.seed = seed;
    return recipe;
}

carto::production::AmbientOcclusionRecipe make_bent_normal_tile_base_recipe(
    const carto::production::BakeMeshBinding& source,
    const carto::production::BakeMeshBinding& target,
    std::uint32_t uv_set,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t sample_count,
    double max_distance,
    std::uint64_t seed,
    std::uint64_t mesh_asset) {
    auto recipe = make_ambient_occlusion_tile_base_recipe(
        source, target, uv_set, width, height, sample_count, max_distance,
        seed, mesh_asset);
    recipe.binding.identity = "bake/bent-normal/mesh/" +
        std::to_string(mesh_asset) + "/uv/" + std::to_string(uv_set);
    return recipe;
}

template <typename Recipe, typename Configure>
Result<Recipe> make_scalar_tile_base_recipe(
    const carto::project::ProjectDocument& document,
    std::uint64_t source_asset,
    std::uint64_t target_asset,
    std::uint32_t uv_set,
    std::uint32_t width,
    std::uint32_t height,
    double projection_half_extent,
    bool reject_projection_misses,
    std::string_view map_name,
    Configure&& configure) {
    const auto source = document.meshes().find(source_asset);
    const auto target = document.meshes().find(target_asset);
    if (source == document.meshes().end() || target == document.meshes().end()) {
        return Result<Recipe>::failure(carto::core::Diagnostic(
            carto::core::ErrorCode::not_found,
            "scalar bake source or target mesh asset does not exist in the project"));
    }
    const std::string source_identity = document.source_namespace() +
        "/mesh/" + std::to_string(source_asset);
    const std::string target_identity = document.source_namespace() +
        "/mesh/" + std::to_string(target_asset);
    const auto source_binding = carto::production::bind_bake_source(
        source_identity, source->second);
    const auto target_binding = carto::production::bind_bake_target(
        target_identity, target->second, uv_set);
    if (!source_binding || !target_binding) {
        return Result<Recipe>::failure(!source_binding
            ? source_binding.error() : target_binding.error());
    }
    Recipe recipe;
    recipe.binding.identity = "bake/" + std::string(map_name) + "/source/" +
        std::to_string(source_asset) + "/target/" + std::to_string(target_asset) +
        "/uv/" + std::to_string(uv_set);
    recipe.binding.source = source_binding.value();
    recipe.binding.target = target_binding.value();
    recipe.binding.target_uv_set = uv_set;
    recipe.binding.width = width;
    recipe.binding.height = height;
    recipe.binding.projection_half_extent = projection_half_extent;
    recipe.binding.reject_projection_misses = reject_projection_misses;
    configure(recipe);
    if (auto result = recipe.validate(); !result) {
        return Result<Recipe>::failure(result.error());
    }
    return Result<Recipe>::success(std::move(recipe));
}

template <typename Recipe>
Recipe scalar_tile_recipe(const Recipe& base, carto::production::BakeTileCoordinate tile) {
    Recipe recipe = base;
    recipe.binding.tile_u = tile.tile_u;
    recipe.binding.tile_v = tile.tile_v;
    recipe.binding.identity = base.binding.identity + "/tile/" +
        std::to_string(tile.tile_u) + "/" + std::to_string(tile.tile_v);
    return recipe;
}

carto::production::AmbientOcclusionRecipe make_ambient_occlusion_tile_recipe(
    const carto::production::AmbientOcclusionRecipe& base,
    carto::production::BakeTileCoordinate tile) {
    auto recipe = base;
    recipe.binding.tile_u = tile.tile_u;
    recipe.binding.tile_v = tile.tile_v;
    recipe.binding.identity = base.binding.identity + "/tile/" +
        std::to_string(tile.tile_u) + "/" + std::to_string(tile.tile_v);
    return recipe;
}

template <typename Schedule>
Result<void> write_exact_tile_provenance(const std::filesystem::path& staging,
    const Schedule& schedule) {
    std::ostringstream output;
    output << "CARTO_BAKE_TILE_PROVENANCE 1\n";
    for (const auto& entry : schedule.entries) {
        const auto digest = entry.artifact.recipe.canonical_digest();
        if (!digest) return Result<void>::failure(digest.error());
        output << entry.tile.tile_u << '\t' << entry.tile.tile_v << '\t'
               << (entry.reused_from_cache ? "cache" : "compiled") << '\t'
               << digest.value().hex() << '\t' << entry.artifact.artifact_digest.hex() << '\n';
    }
    const auto text = output.str();
    const auto path = staging / "bake-tile-provenance.tsv";
    const auto written = write_new_text_atomically(path, text, "bake tile provenance");
    if (!written) return written;
    const auto reopened = read_bounded_text(path, 1024U * 1024U, "bake tile provenance");
    if (!reopened || reopened.value() != text) return Result<void>::failure(reopened
        ? carto::core::Diagnostic(carto::core::ErrorCode::validation_failed,
            "bake tile provenance differs after read-back") : reopened.error());
    return Result<void>::success();
}

template <typename VerifiedTile>
Result<std::vector<std::string>> read_exact_ray_provenance(
    const std::filesystem::path& root,
    const carto::production::AmbientOcclusionRecipe& recipe,
    const std::vector<VerifiedTile>& verified) {
    using Output = Result<std::vector<std::string>>;
    std::vector<std::string> origins(verified.size(), "unrecorded");
    const auto path = root / "bake-tile-provenance.tsv";
    const auto exists = path_entry_exists_no_follow(path, "bake tile provenance");
    if (!exists) return Output::failure(exists.error());
    if (!exists.value()) return Output::success(std::move(origins));
    const auto regular = require_nonsymlink_regular_file(path, "bake tile provenance");
    if (!regular) return Output::failure(regular.error());
    const auto text = read_bounded_text(path, 1024U * 1024U, "bake tile provenance");
    if (!text) return Output::failure(text.error());
    std::istringstream input(text.value());
    std::string line;
    if (!std::getline(input, line) || line != "CARTO_BAKE_TILE_PROVENANCE 1")
        return Output::failure(carto::core::Diagnostic(carto::core::ErrorCode::validation_failed,
            "bake tile provenance header is invalid"));
    for (std::size_t index = 0U; index < verified.size(); ++index) {
        const auto& tile = verified[index];
        const auto digest = make_ambient_occlusion_tile_recipe(recipe, tile.tile).canonical_digest();
        if (!digest) return Output::failure(digest.error());
        const auto prefix = std::to_string(tile.tile.tile_u) + "\t" +
            std::to_string(tile.tile.tile_v) + "\t";
        const auto suffix = "\t" + digest.value().hex() + "\t" + tile.artifact_digest.hex();
        if (!std::getline(input, line) ||
            (line != prefix + "compiled" + suffix && line != prefix + "cache" + suffix))
            return Output::failure(carto::core::Diagnostic(carto::core::ErrorCode::validation_failed,
                "bake tile provenance does not match the verified tile"));
        origins[index] = line == prefix + "cache" + suffix ? "cache" : "compiled";
    }
    if (std::getline(input, line))
        return Output::failure(carto::core::Diagnostic(carto::core::ErrorCode::validation_failed,
            "bake tile provenance has unexpected trailing data"));
    return Output::success(std::move(origins));
}

template <typename Artifact>
Result<std::vector<Artifact>> load_exact_ray_cache(std::optional<std::filesystem::path>& root,
    const std::filesystem::path& project_path, const std::filesystem::path& output,
    const carto::production::AmbientOcclusionRecipe& recipe,
    const carto::geometry::EditableMesh& mesh, std::string_view kind) {
    if (!root) return Result<std::vector<Artifact>>::success({});
    auto loaded = carto::production::exact_tile_cache::load<
        carto::production::AmbientOcclusionRecipe, Artifact>(*root, project_path, output, recipe, mesh, kind);
    if (!loaded) return Result<std::vector<Artifact>>::failure(loaded.error());
    if (loaded.value().skipped_for_memory != 0U)
        std::cerr << "bake tile cache: skipped " << loaded.value().skipped_for_memory
                  << " entries because of memory limits\n";
    *root = loaded.value().canonical_root;
    return Result<std::vector<Artifact>>::success(std::move(loaded.value().artifacts));
}

template <typename Schedule>
void finish_exact_ray_cache(const std::optional<std::filesystem::path>& root,
    const std::filesystem::path& project_path, const carto::project::ProjectDocument& original,
    std::uint64_t mesh_asset, const carto::production::AmbientOcclusionRecipe& recipe,
    std::string_view kind, const Schedule& schedule) {
    if (!root) return;
    const auto current = carto::project::ProjectDocument::load(project_path);
    if (!current || current.value().source_namespace() != original.source_namespace()) {
        std::cerr << "bake output was published; cache publication skipped because the project changed\n";
        return;
    }
    const auto mesh = current.value().meshes().find(mesh_asset);
    if (mesh == current.value().meshes().end() ||
        !carto::production::validate_bake_sources(recipe.binding, mesh->second, mesh->second)) {
        std::cerr << "bake output was published; cache publication skipped because the source changed\n";
        return;
    }
    const auto stored = carto::production::exact_tile_cache::store(*root, kind, schedule);
    if (!stored) {
        std::cerr << "bake output was published, but cache publication failed: ";
        print_error(stored.error());
    } else if (stored.value().skipped_for_memory) {
        std::cerr << "bake output was published; cache publication skipped because of memory limits\n";
    }
}

int bake_ambient_occlusion_tiles_cpu(char** argv) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto mesh_asset = parse_mesh_asset_id_argument(argv[3]);
    const auto uv_set = parse_bake_u32_argument(argv[4], "UV set id");
    const auto width = parse_bake_u32_argument(argv[5], "texture width");
    const auto height = parse_bake_u32_argument(argv[6], "texture height");
    const auto sample_count = parse_bake_u32_argument(argv[7], "AO sample count");
    const auto max_distance = parse_bake_positive_double_argument(
        argv[8], "AO maximum distance");
    const auto seed = parse_bake_u64_argument(argv[9], "AO seed");
    const std::filesystem::path output_root(argv[10]);
    if (!mesh_asset || !uv_set || !width || !height || !sample_count ||
        !max_distance || !seed) {
        const core::Diagnostic error = !mesh_asset ? mesh_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !sample_count ? sample_count.error()
            : !max_distance ? max_distance.error()
            : seed.error();
        print_error(error);
        return EXIT_FAILURE;
    }
    if (output_root.empty() || output_root.filename().empty()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
            "bake output directory must name a new directory"));
        return EXIT_FAILURE;
    }

    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto mesh = document.value().meshes().find(mesh_asset.value());
    if (mesh == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "AO bake mesh asset does not exist in the project"));
        return EXIT_FAILURE;
    }
    const std::string mesh_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(mesh_asset.value());
    const auto source_binding = production::bind_bake_source(mesh_identity, mesh->second);
    const auto target_binding = production::bind_bake_target(
        mesh_identity, mesh->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_ambient_occlusion_tile_base_recipe(
        source_binding.value(), target_binding.value(), uv_set.value(),
        width.value(), height.value(), sample_count.value(), max_distance.value(),
        seed.value(), mesh_asset.value());
    if (auto result = base_recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }

    std::optional<std::filesystem::path> cache_root = argv[11] != nullptr
        ? std::optional<std::filesystem::path>(argv[11]) : std::nullopt;
    auto cached = load_exact_ray_cache<production::AmbientOcclusionMapArtifact>(
        cache_root, project_path, output_root, base_recipe, mesh->second, "ambient-occlusion");
    if (!cached) { print_error(cached.error()); return EXIT_FAILURE; }
    const auto started = std::chrono::steady_clock::now();
    const auto schedule = production::schedule_ambient_occlusion_tiles_cpu(
        base_recipe, mesh->second, mesh->second, {}, cached.value());
    std::vector<production::AmbientOcclusionMapArtifact>().swap(cached.value());
    const auto finished = std::chrono::steady_clock::now();
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document) {
        print_error(current_document.error().with_context(
            "reloading project before AO tile publication"));
        return EXIT_FAILURE;
    }
    if (current_document.value().source_namespace() !=
        document.value().source_namespace()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project source namespace changed while the AO tile schedule was running"));
        return EXIT_FAILURE;
    }
    const auto current_mesh = current_document.value().meshes().find(mesh_asset.value());
    if (current_mesh == current_document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project AO tile mesh disappeared while the schedule was running"));
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_bake_sources(
            base_recipe.binding, current_mesh->second, current_mesh->second); !result) {
        print_error(result.error().with_context(
            "revalidating project mesh before AO tile publication"));
        return EXIT_FAILURE;
    }

    std::error_code output_error;
    const auto parent = output_root.parent_path();
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, output_error) || output_error ||
         !std::filesystem::is_directory(parent, output_error) || output_error)) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "bake output parent directory is unavailable"));
        return EXIT_FAILURE;
    }
    const auto output_entry = path_entry_exists_no_follow(
        output_root, "AO tile output directory");
    if (!output_entry) {
        print_error(output_entry.error());
        return EXIT_FAILURE;
    }
    if (output_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake output directory refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    const auto recipe_digest = base_recipe.canonical_digest();
    if (!recipe_digest) {
        print_error(recipe_digest.error());
        return EXIT_FAILURE;
    }
    std::filesystem::path staging_root = output_root;
    staging_root += ".pending-" + recipe_digest.value().hex().substr(0U, 16U);
    const auto staging_entry = path_entry_exists_no_follow(
        staging_root, "AO tile staging directory");
    if (!staging_entry) {
        print_error(staging_entry.error());
        return EXIT_FAILURE;
    }
    if (staging_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake staging directory already exists and requires inspection"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (!std::filesystem::create_directory(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "unable to create the new bake staging directory"));
        return EXIT_FAILURE;
    }

    try {
        assets::BlobStore blobs(staging_root / "blobs");
        production::ProductionArtifactStore artifact_store(blobs);
        const production::AdmissionPolicy policy;
        for (const auto& entry : schedule.value().entries) {
            const auto payload = entry.artifact.serialize();
            const auto cook_key = production::bake_ambient_occlusion_cook_key(
                entry.artifact.recipe, "carto.cpu-reference.v1");
            if (!payload || !cook_key) {
                print_error(!payload ? payload.error() : cook_key.error());
                return EXIT_FAILURE;
            }
            production::ProductionArtifactReceipt receipt;
            receipt.key = cook_key.value();
            receipt.status = production::ReceiptStatus::admitted;
            receipt.output_digest = assets::sha256(payload.value());
            receipt.output_bytes = payload.value().size();
            receipt.cost.cook_milliseconds = entry.compile_milliseconds;
            receipt.cost.disk_bytes = receipt.output_bytes;
            if (auto result = receipt.refresh_digest(); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = production::publish_ambient_occlusion_map(
                    artifact_store, receipt, entry.artifact, current_mesh->second,
                    current_mesh->second, policy, "carto.cpu-reference.v1"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto reopened = production::read_ambient_occlusion_map(
                artifact_store, entry.artifact.recipe, current_mesh->second,
                current_mesh->second, policy, "carto.cpu-reference.v1");
            if (!reopened || reopened.value().artifact_digest !=
                    entry.artifact.artifact_digest) {
                print_error(reopened ? core::Diagnostic(core::ErrorCode::validation_failed,
                    "published AO tile differs from its compiled artifact")
                    : reopened.error());
                return EXIT_FAILURE;
            }
        }
        const std::string ledger_text = artifact_store.ledger().serialize();
        const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text);
        if (!ledger || ledger.value().size() != schedule.value().entries.size()) {
            print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "AO tile receipt ledger has an unexpected record count") : ledger.error());
            return EXIT_FAILURE;
        }
        const auto manifest_write = write_new_text_atomically(
            staging_root / "receipts.carto-production-receipts", ledger_text,
            "AO tile receipt ledger");
        if (!manifest_write) {
            print_error(manifest_write.error());
            return EXIT_FAILURE;
        }
        const auto reopened_manifest = read_bounded_text(
            staging_root / "receipts.carto-production-receipts",
            production::ProductionReceiptLedger::max_serialized_bytes,
            "AO tile receipt ledger");
        const auto manifest_ledger = reopened_manifest
            ? production::ProductionReceiptLedger::deserialize(reopened_manifest.value())
            : Result<production::ProductionReceiptLedger>::failure(reopened_manifest.error());
        if (!manifest_ledger || manifest_ledger.value().size() != schedule.value().entries.size()) {
            print_error(manifest_ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "AO tile receipt manifest failed read-back validation")
                : manifest_ledger.error());
            return EXIT_FAILURE;
        }
        const auto provenance = write_exact_tile_provenance(staging_root, schedule.value());
        if (!provenance) { print_error(provenance.error()); return EXIT_FAILURE; }
        const auto publication_document = project::ProjectDocument::load(project_path);
        if (!publication_document || publication_document.value().source_namespace() !=
                document.value().source_namespace()) {
            print_error(publication_document ? core::Diagnostic(core::ErrorCode::stale_data,
                "project source namespace changed before AO tile publication")
                : publication_document.error().with_context(
                    "final project check before AO tile publication"));
            return EXIT_FAILURE;
        }
        const auto publication_mesh = publication_document.value().meshes().find(
            mesh_asset.value());
        if (publication_mesh == publication_document.value().meshes().end()) {
            print_error(core::Diagnostic(core::ErrorCode::stale_data,
                "project AO tile mesh disappeared before final publication"));
            return EXIT_FAILURE;
        }
        if (auto result = production::validate_bake_sources(
                base_recipe.binding, publication_mesh->second,
                publication_mesh->second); !result) {
            print_error(result.error().with_context(
                "final source check before AO tile publication"));
            return EXIT_FAILURE;
        }
        output_error.clear();
        std::filesystem::rename(staging_root, output_root, output_error);
        if (output_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "atomic bake output publication failed; inspect the staging directory"));
            return EXIT_FAILURE;
        }
        for (const auto& entry : schedule.value().entries) {
            std::cout << "baked kind=ambient-occlusion"
                      << " evidence=" << (entry.reused_from_cache
                            ? "cached-carto.cpu-reference" : "carto.cpu-reference")
                      << " platform_profile=\"carto.cpu-reference.v1\""
                      << " source=" << std::quoted(mesh_identity)
                      << " source_revision=" << source_binding.value().revision.value()
                      << " tile=" << entry.tile.tile_u << ',' << entry.tile.tile_v
                      << " covered_texels=" << entry.artifact.covered_texels
                      << (entry.reused_from_cache ? " source_rays=" : " rays_cast=")
                      << entry.artifact.rays_cast
                      << " artifact_digest=" << entry.artifact.artifact_digest.hex()
                      << " output=" << std::quoted(output_root.string()) << '\n';
        }
        std::cout << "bake_schedule kind=ambient-occlusion"
                  << " tiles=" << schedule.value().entries.size()
                  << " covered_texels=" << schedule.value().covered_texels
                  << " rays_cast=" << schedule.value().rays_cast
                  << " occluded_rays=" << schedule.value().occluded_rays
                  << " reused_source_rays=" << schedule.value().reused_source_rays
                  << " reused_source_occluded_rays=" << schedule.value().reused_source_occluded_rays
                  << " compiled_tiles=" << schedule.value().compiled_tiles
                  << " reused_tiles=" << schedule.value().reused_tiles
                  << " compile_milliseconds=" << schedule.value().compile_milliseconds
                  << " wall_milliseconds=" << std::chrono::duration<double, std::milli>(
                      finished - started).count()
                  << " output=" << std::quoted(output_root.string()) << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("AO tile bake publication failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    finish_exact_ray_cache(cache_root, project_path, document.value(), mesh_asset.value(),
        base_recipe, "ambient-occlusion", schedule.value());
    return EXIT_SUCCESS;
}

int bake_bent_normal_tiles_cpu(char** argv) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto mesh_asset = parse_mesh_asset_id_argument(argv[3]);
    const auto uv_set = parse_bake_u32_argument(argv[4], "UV set id");
    const auto width = parse_bake_u32_argument(argv[5], "texture width");
    const auto height = parse_bake_u32_argument(argv[6], "texture height");
    const auto sample_count = parse_bake_u32_argument(argv[7], "bent-normal sample count");
    const auto max_distance = parse_bake_positive_double_argument(
        argv[8], "bent-normal maximum distance");
    const auto seed = parse_bake_u64_argument(argv[9], "bent-normal seed");
    const std::filesystem::path output_root(argv[10]);
    if (!mesh_asset || !uv_set || !width || !height || !sample_count ||
        !max_distance || !seed) {
        const core::Diagnostic error = !mesh_asset ? mesh_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !sample_count ? sample_count.error()
            : !max_distance ? max_distance.error()
            : seed.error();
        print_error(error);
        return EXIT_FAILURE;
    }
    if (output_root.empty() || output_root.filename().empty()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
            "bake output directory must name a new directory"));
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto mesh = document.value().meshes().find(mesh_asset.value());
    if (mesh == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "bent-normal bake mesh asset does not exist in the project"));
        return EXIT_FAILURE;
    }
    const std::string mesh_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(mesh_asset.value());
    const auto source_binding = production::bind_bake_source(mesh_identity, mesh->second);
    const auto target_binding = production::bind_bake_target(
        mesh_identity, mesh->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_bent_normal_tile_base_recipe(
        source_binding.value(), target_binding.value(), uv_set.value(),
        width.value(), height.value(), sample_count.value(), max_distance.value(),
        seed.value(), mesh_asset.value());
    if (auto result = base_recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::optional<std::filesystem::path> cache_root = argv[11] != nullptr
        ? std::optional<std::filesystem::path>(argv[11]) : std::nullopt;
    auto cached = load_exact_ray_cache<production::BentNormalMapArtifact>(
        cache_root, project_path, output_root, base_recipe, mesh->second, "bent-normal");
    if (!cached) { print_error(cached.error()); return EXIT_FAILURE; }
    const auto started = std::chrono::steady_clock::now();
    const auto schedule = production::schedule_bent_normal_tiles_cpu(
        base_recipe, mesh->second, mesh->second, {}, cached.value());
    std::vector<production::BentNormalMapArtifact>().swap(cached.value());
    const auto finished = std::chrono::steady_clock::now();
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document) {
        print_error(current_document.error().with_context(
            "reloading project before bent-normal tile publication"));
        return EXIT_FAILURE;
    }
    if (current_document.value().source_namespace() !=
        document.value().source_namespace()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project source namespace changed while the bent-normal schedule was running"));
        return EXIT_FAILURE;
    }
    const auto current_mesh = current_document.value().meshes().find(mesh_asset.value());
    if (current_mesh == current_document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project bent-normal mesh disappeared while the schedule was running"));
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_bake_sources(
            base_recipe.binding, current_mesh->second, current_mesh->second); !result) {
        print_error(result.error().with_context(
            "revalidating project mesh before bent-normal tile publication"));
        return EXIT_FAILURE;
    }

    std::error_code output_error;
    const auto parent = output_root.parent_path();
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, output_error) || output_error ||
         !std::filesystem::is_directory(parent, output_error) || output_error)) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "bake output parent directory is unavailable"));
        return EXIT_FAILURE;
    }
    const auto output_entry = path_entry_exists_no_follow(
        output_root, "bent-normal tile output directory");
    if (!output_entry) {
        print_error(output_entry.error());
        return EXIT_FAILURE;
    }
    if (output_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake output directory refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    const auto recipe_digest = base_recipe.canonical_digest();
    if (!recipe_digest) {
        print_error(recipe_digest.error());
        return EXIT_FAILURE;
    }
    std::filesystem::path staging_root = output_root;
    staging_root += ".pending-" + recipe_digest.value().hex().substr(0U, 16U);
    const auto staging_entry = path_entry_exists_no_follow(
        staging_root, "bent-normal tile staging directory");
    if (!staging_entry) {
        print_error(staging_entry.error());
        return EXIT_FAILURE;
    }
    if (staging_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake staging directory already exists and requires inspection"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (!std::filesystem::create_directory(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "unable to create the new bake staging directory"));
        return EXIT_FAILURE;
    }

    try {
        assets::BlobStore blobs(staging_root / "blobs");
        production::ProductionArtifactStore artifact_store(blobs);
        const production::AdmissionPolicy policy;
        for (const auto& entry : schedule.value().entries) {
            const auto payload = entry.artifact.serialize();
            const auto cook_key = production::bake_bent_normal_cook_key(
                entry.artifact.recipe, "carto.cpu-reference.v1");
            if (!payload || !cook_key) {
                print_error(!payload ? payload.error() : cook_key.error());
                return EXIT_FAILURE;
            }
            production::ProductionArtifactReceipt receipt;
            receipt.key = cook_key.value();
            receipt.status = production::ReceiptStatus::admitted;
            receipt.output_digest = assets::sha256(payload.value());
            receipt.output_bytes = payload.value().size();
            receipt.cost.cook_milliseconds = entry.compile_milliseconds;
            receipt.cost.disk_bytes = receipt.output_bytes;
            if (auto result = receipt.refresh_digest(); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = production::publish_bent_normal_map(
                    artifact_store, receipt, entry.artifact, current_mesh->second,
                    current_mesh->second, policy, "carto.cpu-reference.v1"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto reopened = production::read_bent_normal_map(
                artifact_store, entry.artifact.recipe, current_mesh->second,
                current_mesh->second, policy, "carto.cpu-reference.v1");
            if (!reopened || reopened.value().artifact_digest !=
                    entry.artifact.artifact_digest) {
                print_error(reopened ? core::Diagnostic(core::ErrorCode::validation_failed,
                    "published bent-normal tile differs from its compiled artifact")
                    : reopened.error());
                return EXIT_FAILURE;
            }
        }
        const std::string ledger_text = artifact_store.ledger().serialize();
        const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text);
        if (!ledger || ledger.value().size() != schedule.value().entries.size()) {
            print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "bent-normal tile receipt ledger has an unexpected record count")
                : ledger.error());
            return EXIT_FAILURE;
        }
        const auto manifest_path = staging_root / "receipts.carto-production-receipts";
        const auto manifest_write = write_new_text_atomically(
            manifest_path, ledger_text, "bent-normal tile receipt ledger");
        if (!manifest_write) {
            print_error(manifest_write.error());
            return EXIT_FAILURE;
        }
        const auto reopened_manifest = read_bounded_text(
            manifest_path, production::ProductionReceiptLedger::max_serialized_bytes,
            "bent-normal tile receipt ledger");
        const auto manifest_ledger = reopened_manifest
            ? production::ProductionReceiptLedger::deserialize(reopened_manifest.value())
            : Result<production::ProductionReceiptLedger>::failure(reopened_manifest.error());
        if (!manifest_ledger || manifest_ledger.value().size() != schedule.value().entries.size()) {
            print_error(manifest_ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "bent-normal tile receipt manifest failed read-back validation")
                : manifest_ledger.error());
            return EXIT_FAILURE;
        }
        const auto provenance = write_exact_tile_provenance(staging_root, schedule.value());
        if (!provenance) { print_error(provenance.error()); return EXIT_FAILURE; }
        const auto publication_document = project::ProjectDocument::load(project_path);
        if (!publication_document || publication_document.value().source_namespace() !=
                document.value().source_namespace()) {
            print_error(publication_document ? core::Diagnostic(core::ErrorCode::stale_data,
                "project source namespace changed before bent-normal tile publication")
                : publication_document.error().with_context(
                    "final project check before bent-normal tile publication"));
            return EXIT_FAILURE;
        }
        const auto publication_mesh = publication_document.value().meshes().find(
            mesh_asset.value());
        if (publication_mesh == publication_document.value().meshes().end()) {
            print_error(core::Diagnostic(core::ErrorCode::stale_data,
                "project bent-normal mesh disappeared before final publication"));
            return EXIT_FAILURE;
        }
        if (auto result = production::validate_bake_sources(
                base_recipe.binding, publication_mesh->second,
                publication_mesh->second); !result) {
            print_error(result.error().with_context(
                "final source check before bent-normal tile publication"));
            return EXIT_FAILURE;
        }
        output_error.clear();
        std::filesystem::rename(staging_root, output_root, output_error);
        if (output_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "atomic bake output publication failed; inspect the staging directory"));
            return EXIT_FAILURE;
        }
        for (const auto& entry : schedule.value().entries) {
            std::cout << "baked kind=bent-normal evidence=" << (entry.reused_from_cache
                            ? "cached-carto.cpu-reference" : "carto.cpu-reference")
                      << " platform_profile=\"carto.cpu-reference.v1\""
                      << " source=" << std::quoted(mesh_identity)
                      << " source_revision=" << source_binding.value().revision.value()
                      << " tile=" << entry.tile.tile_u << ',' << entry.tile.tile_v
                      << " covered_texels=" << entry.artifact.covered_texels
                      << (entry.reused_from_cache ? " source_rays=" : " rays_cast=")
                      << entry.artifact.rays_cast
                      << " artifact_digest=" << entry.artifact.artifact_digest.hex()
                      << " output=" << std::quoted(output_root.string()) << '\n';
        }
        std::cout << "bake_schedule kind=bent-normal"
                  << " tiles=" << schedule.value().entries.size()
                  << " covered_texels=" << schedule.value().covered_texels
                  << " rays_cast=" << schedule.value().rays_cast
                  << " occluded_rays=" << schedule.value().occluded_rays
                  << " reused_source_rays=" << schedule.value().reused_source_rays
                  << " reused_source_occluded_rays=" << schedule.value().reused_source_occluded_rays
                  << " compiled_tiles=" << schedule.value().compiled_tiles
                  << " reused_tiles=" << schedule.value().reused_tiles
                  << " compile_milliseconds=" << schedule.value().compile_milliseconds
                  << " wall_milliseconds=" << std::chrono::duration<double, std::milli>(
                      finished - started).count()
                  << " output=" << std::quoted(output_root.string()) << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("bent-normal tile publication failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    finish_exact_ray_cache(cache_root, project_path, document.value(), mesh_asset.value(),
        base_recipe, "bent-normal", schedule.value());
    return EXIT_SUCCESS;
}

int inspect_bent_normal_tiles(
    const std::filesystem::path& project_path,
    std::string_view mesh_id_text,
    std::string_view uv_set_text,
    std::string_view width_text,
    std::string_view height_text,
    std::string_view sample_count_text,
    std::string_view max_distance_text,
    std::string_view seed_text,
    const std::filesystem::path& output_root,
    bool d3d12_backend = false) {
    using namespace carto;
    const auto mesh_asset = parse_mesh_asset_id_argument(mesh_id_text);
    const auto uv_set = parse_bake_u32_argument(uv_set_text, "UV set id");
    const auto width = parse_bake_u32_argument(width_text, "texture width");
    const auto height = parse_bake_u32_argument(height_text, "texture height");
    const auto sample_count = parse_bake_u32_argument(
        sample_count_text, "bent-normal sample count");
    const auto max_distance = parse_bake_positive_double_argument(
        max_distance_text, "bent-normal maximum distance");
    const auto seed = parse_bake_u64_argument(seed_text, "bent-normal seed");
    if (!mesh_asset || !uv_set || !width || !height || !sample_count ||
        !max_distance || !seed) {
        const core::Diagnostic error = !mesh_asset ? mesh_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !sample_count ? sample_count.error()
            : !max_distance ? max_distance.error()
            : seed.error();
        print_error(error);
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto mesh = document.value().meshes().find(mesh_asset.value());
    if (mesh == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "bent-normal bake mesh asset does not exist in the project"));
        return EXIT_FAILURE;
    }
    const std::string mesh_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(mesh_asset.value());
    const auto source_binding = production::bind_bake_source(mesh_identity, mesh->second);
    const auto target_binding = production::bind_bake_target(
        mesh_identity, mesh->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_bent_normal_tile_base_recipe(
        source_binding.value(), target_binding.value(), uv_set.value(),
        width.value(), height.value(), sample_count.value(), max_distance.value(),
        seed.value(), mesh_asset.value());
    if (auto result = base_recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto tiles = production::enumerate_bake_tiles(mesh->second, uv_set.value());
    if (!tiles) {
        print_error(tiles.error());
        return EXIT_FAILURE;
    }
    if (auto result = require_nonsymlink_directory(
            output_root, "bent-normal tile output"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto manifest_path = output_root / "receipts.carto-production-receipts";
    if (auto result = require_nonsymlink_regular_file(
            manifest_path, "bent-normal tile receipt manifest"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto ledger_text = read_bounded_text(
        manifest_path,
        production::ProductionReceiptLedger::max_serialized_bytes,
        "bent-normal tile receipt ledger");
    if (!ledger_text) {
        print_error(ledger_text.error());
        return EXIT_FAILURE;
    }
    const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text.value());
    if (!ledger || ledger.value().size() != tiles.value().size() ||
        ledger.value().size() == 0U ||
        ledger.value().size() > production::kMaxBakeTileScheduleTiles) {
        print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
            "bent-normal tile receipt ledger is empty, oversized, or does not exactly cover the current tile set")
            : ledger.error());
        return EXIT_FAILURE;
    }
    const std::string platform_profile =
        ledger.value().records().front().key.platform_profile;
    const bool profile_is_d3d12 = platform_profile.rfind("carto.d3d12.", 0U) == 0U;
    if ((d3d12_backend && !profile_is_d3d12) ||
        (!d3d12_backend && platform_profile != "carto.cpu-reference.v1")) {
        print_error(core::Diagnostic(core::ErrorCode::validation_failed,
            "bent-normal tile receipt platform does not match the requested backend"));
        return EXIT_FAILURE;
    }

    struct VerifiedTile {
        production::BakeTileCoordinate tile;
        assets::Sha256Digest artifact_digest;
        assets::Sha256Digest payload_digest;
        assets::Sha256Digest receipt_digest;
        std::uint64_t covered_texels = 0U;
        std::uint64_t rays_cast = 0U;
    };
    std::vector<bool> consumed(ledger.value().size(), false);
    std::vector<VerifiedTile> verified_tiles;
    verified_tiles.reserve(tiles.value().size());
    try {
        const auto blob_root = output_root / "blobs";
        if (auto result = require_nonsymlink_directory(
                blob_root, "bent-normal tile blob store"); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        assets::BlobStore blobs(blob_root);
        for (const production::BakeTileCoordinate tile : tiles.value()) {
            const auto recipe = make_ambient_occlusion_tile_recipe(base_recipe, tile);
            const auto expected_key = production::bake_bent_normal_cook_key(
                recipe, platform_profile);
            if (!expected_key) {
                print_error(expected_key.error());
                return EXIT_FAILURE;
            }
            std::optional<std::size_t> matching_receipt;
            for (std::size_t index = 0U; index < ledger.value().records().size(); ++index) {
                if (ledger.value().records()[index].key != expected_key.value()) continue;
                if (matching_receipt.has_value()) {
                    print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                        "bent-normal tile ledger contains duplicate receipts for one tile"));
                    return EXIT_FAILURE;
                }
                matching_receipt = index;
            }
            if (!matching_receipt.has_value() || consumed[*matching_receipt]) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "bent-normal tile receipt is missing or duplicated"));
                return EXIT_FAILURE;
            }
            consumed[*matching_receipt] = true;
            const auto& receipt = ledger.value().records()[*matching_receipt];
            if (receipt.status != production::ReceiptStatus::admitted ||
                receipt.key.algorithm != production::kBakeBentNormalAlgorithm ||
                receipt.key.platform_profile != platform_profile) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "bent-normal tile receipt is not admitted or mixes algorithms/platform profiles"));
                return EXIT_FAILURE;
            }
            const std::string digest_text = receipt.output_digest.hex();
            const auto hash_root = blob_root / "sha256";
            const auto first_prefix = hash_root / digest_text.substr(0U, 2U);
            const auto second_prefix = first_prefix / digest_text.substr(2U, 2U);
            if (auto result = require_nonsymlink_directory(
                    hash_root, "bent-normal tile blob hash root"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = require_nonsymlink_directory(
                    first_prefix, "bent-normal tile blob prefix"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = require_nonsymlink_directory(
                    second_prefix, "bent-normal tile blob prefix"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto blob_path = blobs.path_for(receipt.output_digest);
            if (auto result = require_nonsymlink_regular_file(
                    blob_path, "bent-normal tile payload"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto payload = blobs.read(receipt.output_digest);
            if (!payload || payload.value().size() != receipt.output_bytes ||
                assets::sha256(payload.value()) != receipt.output_digest) {
                print_error(payload ? core::Diagnostic(core::ErrorCode::validation_failed,
                    "bent-normal tile payload disagrees with its production receipt")
                    : payload.error());
                return EXIT_FAILURE;
            }
            const auto artifact = production::BentNormalMapArtifact::deserialize(
                payload.value());
            if (!artifact) {
                print_error(artifact.error());
                return EXIT_FAILURE;
            }
            if (artifact.value().recipe.serialize() != recipe.serialize() ||
                artifact.value().recipe.binding.source.identity != mesh_identity) {
                print_error(core::Diagnostic(core::ErrorCode::stale_data,
                    "bent-normal tile recipe does not match the current project and request"));
                return EXIT_FAILURE;
            }
            if (auto result = production::validate_bake_sources(
                    artifact.value().recipe.binding, mesh->second, mesh->second); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            verified_tiles.push_back(VerifiedTile{
                tile, artifact.value().artifact_digest, receipt.output_digest,
                receipt.receipt_digest, artifact.value().covered_texels,
                artifact.value().rays_cast});
        }
        if (std::find(consumed.begin(), consumed.end(), false) != consumed.end()) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "bent-normal tile ledger contains an unexpected receipt"));
            return EXIT_FAILURE;
        }
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("bent-normal tile inspection failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    const auto origins = read_exact_ray_provenance(output_root, base_recipe, verified_tiles);
    if (!origins) { print_error(origins.error()); return EXIT_FAILURE; }
    for (std::size_t index = 0; index < verified_tiles.size(); ++index) {
        const VerifiedTile& tile = verified_tiles[index];
        std::cout << "verified kind=bent-normal"
                  << " verification=artifact-source-receipt-readback"
                  << " recorded_origin=" << origins.value()[index]
                  << " platform_profile=" << std::quoted(platform_profile)
                  << " mesh=" << mesh_asset.value()
                  << " uv_set=" << uv_set.value()
                  << " tile=" << tile.tile.tile_u << ',' << tile.tile.tile_v
                  << " covered_texels=" << tile.covered_texels
                  << " rays_cast=" << tile.rays_cast << " rays_cast_scope=artifact_metadata"
                  << " artifact_source_rays=" << tile.rays_cast
                  << " artifact_digest=" << tile.artifact_digest.hex()
                  << " payload_digest=" << tile.payload_digest.hex()
                  << " receipt_digest=" << tile.receipt_digest.hex() << '\n';
    }
    std::cout << "verified_schedule kind=bent-normal"
              << " backend=" << (d3d12_backend ? "d3d12" : "cpu")
              << " tiles=" << verified_tiles.size()
              << " source=" << std::quoted(mesh_identity)
              << " source_revision=" << source_binding.value().revision.value()
              << " output=" << std::quoted(output_root.string()) << '\n';
    return EXIT_SUCCESS;
}

int inspect_ambient_occlusion_tiles(
    const std::filesystem::path& project_path,
    std::string_view mesh_id_text,
    std::string_view uv_set_text,
    std::string_view width_text,
    std::string_view height_text,
    std::string_view sample_count_text,
    std::string_view max_distance_text,
    std::string_view seed_text,
    const std::filesystem::path& output_root,
    bool d3d12_backend = false) {
    using namespace carto;
    const auto mesh_asset = parse_mesh_asset_id_argument(mesh_id_text);
    const auto uv_set = parse_bake_u32_argument(uv_set_text, "UV set id");
    const auto width = parse_bake_u32_argument(width_text, "texture width");
    const auto height = parse_bake_u32_argument(height_text, "texture height");
    const auto sample_count = parse_bake_u32_argument(sample_count_text, "AO sample count");
    const auto max_distance = parse_bake_positive_double_argument(
        max_distance_text, "AO maximum distance");
    const auto seed = parse_bake_u64_argument(seed_text, "AO seed");
    if (!mesh_asset || !uv_set || !width || !height || !sample_count ||
        !max_distance || !seed) {
        const core::Diagnostic error = !mesh_asset ? mesh_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !sample_count ? sample_count.error()
            : !max_distance ? max_distance.error()
            : seed.error();
        print_error(error);
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto mesh = document.value().meshes().find(mesh_asset.value());
    if (mesh == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "AO bake mesh asset does not exist in the project"));
        return EXIT_FAILURE;
    }
    const std::string mesh_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(mesh_asset.value());
    const auto source_binding = production::bind_bake_source(mesh_identity, mesh->second);
    const auto target_binding = production::bind_bake_target(
        mesh_identity, mesh->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_ambient_occlusion_tile_base_recipe(
        source_binding.value(), target_binding.value(), uv_set.value(),
        width.value(), height.value(), sample_count.value(), max_distance.value(),
        seed.value(), mesh_asset.value());
    if (auto result = base_recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto tiles = production::enumerate_bake_tiles(mesh->second, uv_set.value());
    if (!tiles) {
        print_error(tiles.error());
        return EXIT_FAILURE;
    }
    if (auto result = require_nonsymlink_directory(
            output_root, "AO tile output"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto manifest_path = output_root / "receipts.carto-production-receipts";
    if (auto result = require_nonsymlink_regular_file(
            manifest_path, "AO tile receipt manifest"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto ledger_text = read_bounded_text(
        manifest_path,
        production::ProductionReceiptLedger::max_serialized_bytes,
        "AO tile receipt ledger");
    if (!ledger_text) {
        print_error(ledger_text.error());
        return EXIT_FAILURE;
    }
    const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text.value());
    if (!ledger || ledger.value().size() != tiles.value().size()) {
        print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
            "AO tile receipt ledger does not exactly cover the current tile set")
            : ledger.error());
        return EXIT_FAILURE;
    }
    const std::string platform_profile = ledger.value().records().front().key.platform_profile;
    const bool profile_is_d3d12 = platform_profile.rfind("carto.d3d12.", 0U) == 0U;
    if ((d3d12_backend && !profile_is_d3d12) ||
        (!d3d12_backend && platform_profile != "carto.cpu-reference.v1")) {
        print_error(core::Diagnostic(core::ErrorCode::validation_failed,
            "AO tile receipt platform does not match the requested backend"));
        return EXIT_FAILURE;
    }

    struct VerifiedTile {
        production::BakeTileCoordinate tile;
        assets::Sha256Digest artifact_digest;
        assets::Sha256Digest payload_digest;
        assets::Sha256Digest receipt_digest;
        std::uint64_t covered_texels = 0U;
        std::uint64_t rays_cast = 0U;
    };
    std::vector<bool> consumed(ledger.value().size(), false);
    std::vector<VerifiedTile> verified_tiles;
    verified_tiles.reserve(tiles.value().size());
    try {
        const auto blob_root = output_root / "blobs";
        if (auto result = require_nonsymlink_directory(
                blob_root, "AO tile blob store"); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        assets::BlobStore blobs(blob_root);
        for (const production::BakeTileCoordinate tile : tiles.value()) {
            const auto recipe = make_ambient_occlusion_tile_recipe(base_recipe, tile);
            const auto expected_key = production::bake_ambient_occlusion_cook_key(
                recipe, platform_profile);
            if (!expected_key) {
                print_error(expected_key.error());
                return EXIT_FAILURE;
            }
            std::optional<std::size_t> matching_receipt;
            for (std::size_t index = 0U; index < ledger.value().records().size(); ++index) {
                if (ledger.value().records()[index].key != expected_key.value()) continue;
                if (matching_receipt.has_value()) {
                    print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                        "AO tile ledger contains duplicate receipts for one tile"));
                    return EXIT_FAILURE;
                }
                matching_receipt = index;
            }
            if (!matching_receipt.has_value() || consumed[*matching_receipt]) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "AO tile receipt is missing or duplicated"));
                return EXIT_FAILURE;
            }
            consumed[*matching_receipt] = true;
            const auto& receipt = ledger.value().records()[*matching_receipt];
            if (receipt.status != production::ReceiptStatus::admitted) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "AO tile receipt is not admitted"));
                return EXIT_FAILURE;
            }
            const auto blob_path = blobs.path_for(receipt.output_digest);
            if (auto result = require_nonsymlink_regular_file(
                    blob_path, "AO tile payload"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto payload = blobs.read(receipt.output_digest);
            if (!payload || payload.value().size() != receipt.output_bytes ||
                assets::sha256(payload.value()) != receipt.output_digest) {
                print_error(payload ? core::Diagnostic(core::ErrorCode::validation_failed,
                    "AO tile payload disagrees with its production receipt")
                    : payload.error());
                return EXIT_FAILURE;
            }
            const auto artifact = production::AmbientOcclusionMapArtifact::deserialize(
                payload.value());
            if (!artifact) {
                print_error(artifact.error());
                return EXIT_FAILURE;
            }
            if (artifact.value().recipe.serialize() != recipe.serialize() ||
                artifact.value().recipe.binding.source.identity != mesh_identity) {
                print_error(core::Diagnostic(core::ErrorCode::stale_data,
                    "AO tile recipe does not match the current project and request"));
                return EXIT_FAILURE;
            }
            if (auto result = production::validate_bake_sources(
                    artifact.value().recipe.binding, mesh->second, mesh->second); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            verified_tiles.push_back(VerifiedTile{
                tile, artifact.value().artifact_digest, receipt.output_digest,
                receipt.receipt_digest, artifact.value().covered_texels,
                artifact.value().rays_cast});
        }
        if (std::find(consumed.begin(), consumed.end(), false) != consumed.end()) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "AO tile ledger contains an unexpected receipt"));
            return EXIT_FAILURE;
        }
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("AO tile inspection failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    const auto origins = read_exact_ray_provenance(output_root, base_recipe, verified_tiles);
    if (!origins) { print_error(origins.error()); return EXIT_FAILURE; }
    for (std::size_t index = 0; index < verified_tiles.size(); ++index) {
        const VerifiedTile& tile = verified_tiles[index];
        std::cout << "verified kind=ambient-occlusion"
                  << " verification=artifact-source-receipt-readback"
                  << " recorded_origin=" << origins.value()[index]
                  << " platform_profile=" << std::quoted(platform_profile)
                  << " mesh=" << mesh_asset.value()
                  << " uv_set=" << uv_set.value()
                  << " tile=" << tile.tile.tile_u << ',' << tile.tile.tile_v
                  << " covered_texels=" << tile.covered_texels
                  << " rays_cast=" << tile.rays_cast << " rays_cast_scope=artifact_metadata"
                  << " artifact_source_rays=" << tile.rays_cast
                  << " artifact_digest=" << tile.artifact_digest.hex()
                  << " payload_digest=" << tile.payload_digest.hex()
                  << " receipt_digest=" << tile.receipt_digest.hex() << '\n';
    }
    std::cout << "verified_schedule kind=ambient-occlusion"
              << " tiles=" << verified_tiles.size()
              << " source=" << std::quoted(mesh_identity)
              << " source_revision=" << source_binding.value().revision.value()
              << " output=" << std::quoted(output_root.string()) << '\n';
    return EXIT_SUCCESS;
}

template <typename Recipe, typename Schedule, typename KeyForRecipe,
    typename PublishArtifact, typename ReadArtifact>
int publish_scalar_tile_schedule(
    const std::filesystem::path& project_path,
    const carto::project::ProjectDocument& original_document,
    std::uint64_t source_asset,
    std::uint64_t target_asset,
    const Recipe& base_recipe,
    const Schedule& schedule,
    const std::filesystem::path& output_root,
    std::string_view map_name,
    KeyForRecipe&& key_for_recipe,
    PublishArtifact&& publish_artifact,
    ReadArtifact&& read_artifact) {
    using namespace carto;
    if (schedule.entries.empty()) {
        print_error(core::Diagnostic(core::ErrorCode::validation_failed,
            std::string(map_name) + " tile schedule is empty"));
        return EXIT_FAILURE;
    }
    if (output_root.empty() || output_root.filename().empty()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
            "bake output directory must name a new directory"));
        return EXIT_FAILURE;
    }
    const auto source = original_document.meshes().find(source_asset);
    const auto target = original_document.meshes().find(target_asset);
    if (source == original_document.meshes().end() ||
        target == original_document.meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "scalar bake source or target disappeared before publication"));
        return EXIT_FAILURE;
    }
    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document || current_document.value().source_namespace() !=
            original_document.source_namespace()) {
        print_error(current_document ? core::Diagnostic(core::ErrorCode::stale_data,
            "project source namespace changed while the scalar bake was running")
            : current_document.error().with_context(
                "reloading project before scalar tile publication"));
        return EXIT_FAILURE;
    }
    const auto current_source = current_document.value().meshes().find(source_asset);
    const auto current_target = current_document.value().meshes().find(target_asset);
    if (current_source == current_document.value().meshes().end() ||
        current_target == current_document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "scalar bake source or target disappeared while the schedule was running"));
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_bake_sources(
            base_recipe.binding, current_source->second, current_target->second); !result) {
        print_error(result.error().with_context(
            "revalidating scalar bake sources before tile publication"));
        return EXIT_FAILURE;
    }
    std::error_code output_error;
    const auto parent = output_root.parent_path();
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, output_error) || output_error ||
         !std::filesystem::is_directory(parent, output_error) || output_error)) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "bake output parent directory is unavailable"));
        return EXIT_FAILURE;
    }
    const auto output_entry = path_entry_exists_no_follow(
        output_root, std::string(map_name) + " tile output directory");
    if (!output_entry) {
        print_error(output_entry.error());
        return EXIT_FAILURE;
    }
    if (output_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake output directory refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    const auto recipe_digest = base_recipe.canonical_digest();
    if (!recipe_digest) {
        print_error(recipe_digest.error());
        return EXIT_FAILURE;
    }
    std::filesystem::path staging_root = output_root;
    staging_root += ".pending-" + recipe_digest.value().hex().substr(0U, 16U);
    const auto staging_entry = path_entry_exists_no_follow(
        staging_root, std::string(map_name) + " tile staging directory");
    if (!staging_entry) {
        print_error(staging_entry.error());
        return EXIT_FAILURE;
    }
    if (staging_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake staging directory already exists and requires inspection"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (!std::filesystem::create_directory(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "unable to create the new scalar bake staging directory"));
        return EXIT_FAILURE;
    }
    try {
        assets::BlobStore blobs(staging_root / "blobs");
        production::ProductionArtifactStore artifact_store(blobs);
        const production::AdmissionPolicy policy;
        for (const auto& entry : schedule.entries) {
            const auto payload = entry.artifact.serialize();
            const auto cook_key = key_for_recipe(entry.artifact.recipe);
            if (!payload || !cook_key) {
                print_error(!payload ? payload.error() : cook_key.error());
                return EXIT_FAILURE;
            }
            production::ProductionArtifactReceipt receipt;
            receipt.key = cook_key.value();
            receipt.status = production::ReceiptStatus::admitted;
            receipt.output_digest = assets::sha256(payload.value());
            receipt.output_bytes = payload.value().size();
            receipt.cost.cook_milliseconds = entry.compile_milliseconds;
            receipt.cost.disk_bytes = receipt.output_bytes;
            if (auto result = receipt.refresh_digest(); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = publish_artifact(
                    artifact_store, receipt, entry.artifact, current_source->second,
                    current_target->second, policy); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto reopened = read_artifact(artifact_store,
                entry.artifact.recipe, current_source->second,
                current_target->second, policy);
            if (!reopened || reopened.value().artifact_digest !=
                    entry.artifact.artifact_digest) {
                print_error(reopened ? core::Diagnostic(core::ErrorCode::validation_failed,
                    std::string(map_name) +
                        " tile differs from its compiled artifact after read-back")
                    : reopened.error());
                return EXIT_FAILURE;
            }
        }
        const std::string ledger_text = artifact_store.ledger().serialize();
        const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text);
        if (!ledger || ledger.value().size() != schedule.entries.size()) {
            print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                std::string(map_name) + " tile receipt ledger has an unexpected record count")
                : ledger.error());
            return EXIT_FAILURE;
        }
        const auto manifest_path = staging_root / "receipts.carto-production-receipts";
        const auto manifest_write = write_new_text_atomically(
            manifest_path, ledger_text, std::string(map_name) + " tile receipt ledger");
        if (!manifest_write) {
            print_error(manifest_write.error());
            return EXIT_FAILURE;
        }
        const auto reopened_manifest = read_bounded_text(
            manifest_path, production::ProductionReceiptLedger::max_serialized_bytes,
            std::string(map_name) + " tile receipt ledger");
        const auto manifest_ledger = reopened_manifest
            ? production::ProductionReceiptLedger::deserialize(reopened_manifest.value())
            : Result<production::ProductionReceiptLedger>::failure(reopened_manifest.error());
        if (!manifest_ledger || manifest_ledger.value().size() != schedule.entries.size()) {
            print_error(manifest_ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                std::string(map_name) + " tile receipt manifest failed read-back validation")
                : manifest_ledger.error());
            return EXIT_FAILURE;
        }
        // The receipt format does not currently encode whether this run
        // compiled or reused a tile. Persist that distinction beside it.
        std::ostringstream provenance;
        provenance << "CARTO_BAKE_TILE_PROVENANCE 1\n";
        for (const auto& entry : schedule.entries) {
            const auto digest = entry.artifact.recipe.canonical_digest();
            if (!digest) { print_error(digest.error()); return EXIT_FAILURE; }
            provenance << entry.tile.tile_u << '\t' << entry.tile.tile_v << '\t'
                       << (entry.reused_from_cache ? "cache" : "compiled") << '\t'
                       << digest.value().hex() << '\t'
                       << entry.artifact.artifact_digest.hex() << '\n';
        }
        const auto provenance_text = provenance.str();
        const auto provenance_path = staging_root / "bake-tile-provenance.tsv";
        const auto provenance_written = write_new_text_atomically(provenance_path,
            provenance_text, "scalar tile provenance");
        if (!provenance_written) { print_error(provenance_written.error()); return EXIT_FAILURE; }
        const auto provenance_read = read_bounded_text(provenance_path,
            1024U * 1024U, "scalar tile provenance");
        if (!provenance_read || provenance_read.value() != provenance_text) {
            print_error(provenance_read ? core::Diagnostic(core::ErrorCode::validation_failed,
                "scalar tile provenance failed read-back validation") : provenance_read.error());
            return EXIT_FAILURE;
        }
        const auto publication_document = project::ProjectDocument::load(project_path);
        if (!publication_document || publication_document.value().source_namespace() !=
                original_document.source_namespace()) {
            print_error(publication_document ? core::Diagnostic(core::ErrorCode::stale_data,
                "project source namespace changed before scalar tile publication")
                : publication_document.error().with_context(
                    "final project check before scalar tile publication"));
            return EXIT_FAILURE;
        }
        const auto publication_source = publication_document.value().meshes().find(source_asset);
        const auto publication_target = publication_document.value().meshes().find(target_asset);
        if (publication_source == publication_document.value().meshes().end() ||
            publication_target == publication_document.value().meshes().end()) {
            print_error(core::Diagnostic(core::ErrorCode::stale_data,
                "scalar bake source or target disappeared before final publication"));
            return EXIT_FAILURE;
        }
        if (auto result = production::validate_bake_sources(
                base_recipe.binding, publication_source->second,
                publication_target->second); !result) {
            print_error(result.error().with_context(
                "final source check before scalar tile publication"));
            return EXIT_FAILURE;
        }
        output_error.clear();
        std::filesystem::rename(staging_root, output_root, output_error);
        if (output_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "atomic scalar bake output publication failed; inspect the staging directory"));
            return EXIT_FAILURE;
        }
        for (const auto& entry : schedule.entries) {
            std::cout << "baked kind=" << map_name
                      << " evidence=" << (entry.reused_from_cache
                            ? "cached-carto.cpu-reference" : "carto.cpu-reference")
                      << " platform_profile=\"carto.cpu-reference.v1\""
                      << " tile=" << entry.tile.tile_u << ',' << entry.tile.tile_v
                      << " covered_texels=" << entry.artifact.covered_texels
                      << " artifact_digest=" << entry.artifact.artifact_digest.hex()
                      << " output=" << std::quoted(output_root.string()) << '\n';
        }
        std::cout << "bake_schedule kind=" << map_name
                  << " tiles=" << schedule.entries.size()
                  << " compiled_tiles=" << schedule.compiled_tiles
                  << " reused_tiles=" << schedule.reused_tiles
                  << " covered_texels=" << schedule.covered_texels
                  << " compile_milliseconds=" << schedule.compile_milliseconds
                  << " output=" << std::quoted(output_root.string()) << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string(map_name) + " tile publication failed: " + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

carto::core::Result<std::string_view> tile_receipt_platform_profile(
    const carto::production::ProductionReceiptLedger& ledger, bool d3d12_backend) {
    using namespace carto;
    using Output = core::Result<std::string_view>;
    if (!d3d12_backend) return Output::success("carto.cpu-reference.v1");
    const auto& records = ledger.records();
    constexpr std::string_view prefix = "carto.d3d12.";
    const auto invalid_profile = [] {
        return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "tile ledger does not declare a D3D12 platform profile"));
    };
    if (records.empty()) return invalid_profile();
    const std::string_view profile = records.front().key.platform_profile;
    if (!profile.starts_with(prefix) || !assets::Sha256Digest::from_hex(profile.substr(prefix.size()))) {
        return invalid_profile();
    }
    if (std::any_of(records.begin(), records.end(), [&](const auto& receipt) {
            return receipt.key.platform_profile != profile;
        })) {
        return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 tile ledger mixes platform profiles"));
    }
    return Output::success(profile);
}

template <typename Recipe, typename Artifact, typename KeyForRecipe,
    typename DeserializeArtifact>
int inspect_scalar_tile_outputs(
    const std::filesystem::path& project_path,
    const carto::project::ProjectDocument& document,
    std::uint64_t source_asset,
    std::uint64_t target_asset,
    const Recipe& base_recipe,
    const std::filesystem::path& output_root,
    std::string_view map_name,
    KeyForRecipe&& key_for_recipe,
    DeserializeArtifact&& deserialize_artifact,
    bool d3d12_backend = false) {
    using namespace carto;
    const auto source = document.meshes().find(source_asset);
    const auto target = document.meshes().find(target_asset);
    if (source == document.meshes().end() || target == document.meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "scalar bake source or target mesh asset does not exist in the project"));
        return EXIT_FAILURE;
    }
    const auto tiles = production::enumerate_bake_tiles(
        target->second, base_recipe.binding.target_uv_set);
    if (!tiles) {
        print_error(tiles.error());
        return EXIT_FAILURE;
    }
    if (auto result = require_nonsymlink_directory(
            output_root, std::string(map_name) + " tile output"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto manifest_path = output_root / "receipts.carto-production-receipts";
    if (auto result = require_nonsymlink_regular_file(
            manifest_path, std::string(map_name) + " tile receipt manifest"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto ledger_text = read_bounded_text(manifest_path,
        production::ProductionReceiptLedger::max_serialized_bytes,
        std::string(map_name) + " tile receipt ledger");
    if (!ledger_text) {
        print_error(ledger_text.error());
        return EXIT_FAILURE;
    }
    const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text.value());
    if (!ledger || ledger.value().size() != tiles.value().size()) {
        print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
            std::string(map_name) +
                " tile receipt ledger does not exactly cover the current tile set")
            : ledger.error());
        return EXIT_FAILURE;
    }
    const auto profile = tile_receipt_platform_profile(ledger.value(), d3d12_backend);
    if (!profile) { print_error(profile.error()); return EXIT_FAILURE; }
    const auto platform_profile = profile.value();
    struct VerifiedScalarTile {
        production::BakeTileCoordinate tile;
        assets::Sha256Digest artifact_digest;
        assets::Sha256Digest payload_digest;
        assets::Sha256Digest receipt_digest;
        std::uint64_t covered_texels = 0U;
    };
    std::vector<bool> consumed(ledger.value().size(), false);
    std::vector<VerifiedScalarTile> verified;
    verified.reserve(tiles.value().size());
    try {
        const auto blob_root = output_root / "blobs";
        if (auto result = require_nonsymlink_directory(
                blob_root, std::string(map_name) + " tile blob store"); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        assets::BlobStore blobs(blob_root);
        for (const production::BakeTileCoordinate tile : tiles.value()) {
            const Recipe recipe = scalar_tile_recipe(base_recipe, tile);
            const auto expected_key = key_for_recipe(recipe, platform_profile);
            if (!expected_key) {
                print_error(expected_key.error());
                return EXIT_FAILURE;
            }
            std::optional<std::size_t> matching_receipt;
            for (std::size_t index = 0U; index < ledger.value().records().size(); ++index) {
                if (ledger.value().records()[index].key != expected_key.value()) continue;
                if (matching_receipt.has_value()) {
                    print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                        std::string(map_name) +
                            " tile ledger contains duplicate receipts for one tile"));
                    return EXIT_FAILURE;
                }
                matching_receipt = index;
            }
            if (!matching_receipt.has_value() || consumed[*matching_receipt]) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    std::string(map_name) + " tile receipt is missing or duplicated"));
                return EXIT_FAILURE;
            }
            consumed[*matching_receipt] = true;
            const auto& receipt = ledger.value().records()[*matching_receipt];
            if (receipt.status != production::ReceiptStatus::admitted) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    std::string(map_name) + " tile receipt is not admitted"));
                return EXIT_FAILURE;
            }
            const std::string digest_text = receipt.output_digest.hex();
            const auto hash_root = blob_root / "sha256";
            const auto first_prefix = hash_root / digest_text.substr(0U, 2U);
            const auto second_prefix = first_prefix / digest_text.substr(2U, 2U);
            if (auto result = require_nonsymlink_directory(
                    hash_root, std::string(map_name) + " tile blob hash root"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = require_nonsymlink_directory(
                    first_prefix, std::string(map_name) + " tile blob prefix"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = require_nonsymlink_directory(
                    second_prefix, std::string(map_name) + " tile blob prefix"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto blob_path = blobs.path_for(receipt.output_digest);
            if (auto result = require_nonsymlink_regular_file(
                    blob_path, std::string(map_name) + " tile payload"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto payload = blobs.read(receipt.output_digest);
            if (!payload || payload.value().size() != receipt.output_bytes ||
                assets::sha256(payload.value()) != receipt.output_digest) {
                print_error(payload ? core::Diagnostic(core::ErrorCode::validation_failed,
                    std::string(map_name) + " tile payload disagrees with its receipt")
                    : payload.error());
                return EXIT_FAILURE;
            }
            const auto artifact = deserialize_artifact(payload.value());
            if (!artifact) {
                print_error(artifact.error());
                return EXIT_FAILURE;
            }
            if (artifact.value().recipe.serialize() != recipe.serialize()) {
                print_error(core::Diagnostic(core::ErrorCode::stale_data,
                    std::string(map_name) +
                        " tile recipe does not match the current project and request"));
                return EXIT_FAILURE;
            }
            if (auto result = production::validate_bake_sources(
                    artifact.value().recipe.binding, source->second, target->second); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            verified.push_back(VerifiedScalarTile{
                tile, artifact.value().artifact_digest, receipt.output_digest,
                receipt.receipt_digest, artifact.value().covered_texels});
        }
        if (std::find(consumed.begin(), consumed.end(), false) != consumed.end()) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                std::string(map_name) + " tile ledger contains an unexpected receipt"));
            return EXIT_FAILURE;
        }
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string(map_name) + " tile inspection failed: " + error.what()));
        return EXIT_FAILURE;
    }
    // Older scalar outputs predate this optional sidecar. If present, require
    // canonical tile order and exact recipe/artifact bindings before reporting it.
    std::vector<std::string> origins(verified.size(), "unrecorded");
    const auto provenance_path = output_root / "bake-tile-provenance.tsv";
    const auto provenance_exists = path_entry_exists_no_follow(provenance_path,
        "scalar tile provenance");
    if (!provenance_exists) { print_error(provenance_exists.error()); return EXIT_FAILURE; }
    if (provenance_exists.value()) {
        const auto regular = require_nonsymlink_regular_file(provenance_path,
            "scalar tile provenance");
        if (!regular) { print_error(regular.error()); return EXIT_FAILURE; }
        const auto text = read_bounded_text(provenance_path, 1024U * 1024U,
            "scalar tile provenance");
        if (!text) { print_error(text.error()); return EXIT_FAILURE; }
        std::istringstream input(text.value());
        std::string line;
        if (!std::getline(input, line) || line != "CARTO_BAKE_TILE_PROVENANCE 1") {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "scalar tile provenance header is invalid"));
            return EXIT_FAILURE;
        }
        for (std::size_t index = 0; index < verified.size(); ++index) {
            const auto& tile = verified[index];
            const auto digest = scalar_tile_recipe(base_recipe, tile.tile).canonical_digest();
            if (!digest) { print_error(digest.error()); return EXIT_FAILURE; }
            const std::string prefix = std::to_string(tile.tile.tile_u) + "\t" +
                std::to_string(tile.tile.tile_v) + "\t";
            const std::string suffix = "\t" + digest.value().hex() + "\t" +
                tile.artifact_digest.hex();
            if (!std::getline(input, line) ||
                (line != prefix + "compiled" + suffix && line != prefix + "cache" + suffix)) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "scalar tile provenance does not match the verified tile"));
                return EXIT_FAILURE;
            }
            origins[index] = line == prefix + "cache" + suffix ? "cache" : "compiled";
        }
        if (std::getline(input, line)) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "scalar tile provenance has unexpected trailing data"));
            return EXIT_FAILURE;
        }
    }
    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document || current_document.value().source_namespace() !=
            document.source_namespace()) {
        print_error(current_document ? core::Diagnostic(core::ErrorCode::stale_data,
            "project source namespace changed during scalar tile inspection")
            : current_document.error().with_context(
                "final project check after scalar tile inspection"));
        return EXIT_FAILURE;
    }
    const auto current_source = current_document.value().meshes().find(source_asset);
    const auto current_target = current_document.value().meshes().find(target_asset);
    if (current_source == current_document.value().meshes().end() ||
        current_target == current_document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "scalar bake source or target disappeared during inspection"));
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_bake_sources(
            base_recipe.binding, current_source->second, current_target->second); !result) {
        print_error(result.error().with_context(
            "final source check after scalar tile inspection"));
        return EXIT_FAILURE;
    }
    for (std::size_t index = 0; index < verified.size(); ++index) {
        const VerifiedScalarTile& tile = verified[index];
        std::cout << "verified kind=" << map_name
                  << " verification=artifact-source-receipt-readback"
                  << " recorded_origin=" << origins[index]
                  << " platform_profile=" << std::quoted(platform_profile)
                  << " tile=" << tile.tile.tile_u << ',' << tile.tile.tile_v
                  << " covered_texels=" << tile.covered_texels
                  << " artifact_digest=" << tile.artifact_digest.hex()
                  << " payload_digest=" << tile.payload_digest.hex()
                  << " receipt_digest=" << tile.receipt_digest.hex() << '\n';
    }
    std::cout << "verified_schedule kind=" << map_name
              << " tiles=" << verified.size()
              << " source=" << std::quoted(base_recipe.binding.source.identity)
              << " target=" << std::quoted(base_recipe.binding.target.identity)
              << " output=" << std::quoted(output_root.string()) << '\n';
    return EXIT_SUCCESS;
}

struct ScalarTileRequest {
    std::filesystem::path project_path;
    std::uint64_t source_asset = 0U;
    std::uint64_t target_asset = 0U;
    std::uint32_t uv_set = 0U;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    double projection_half_extent = 0.0;
    bool reject_projection_misses = false;
};

// Scalar cache files are immutable, recipe-addressed artifacts. The complete
// recipe deliberately binds the source revisions: only an exact snapshot can
// be reused. The directory must already exist and must not overlap either the
// project or the output, so a cache failure cannot replace authored files.
template <typename Recipe, typename Artifact>
Result<carto::production::exact_tile_cache::Loaded<Artifact>> load_scalar_tile_cache(
    const std::filesystem::path& root, const std::filesystem::path& project_path,
    const std::filesystem::path& output_root, const Recipe& base,
    const carto::geometry::EditableMesh& target, std::string_view kind) {
    auto loaded = carto::production::exact_tile_cache::load<Recipe, Artifact>(
        root, project_path, output_root, base, target, kind);
    if (!loaded) return Result<carto::production::exact_tile_cache::Loaded<Artifact>>::failure(loaded.error());
    if (loaded.value().skipped_for_memory != 0U) {
        std::cerr << "scalar bake cache: skipped " << loaded.value().skipped_for_memory
                  << " entries because of memory limits\n";
    }
    return loaded;
}

template <typename Artifact>
Result<void> write_scalar_tile_cache(const std::filesystem::path& root,
    std::string_view kind, const carto::production::BakeMapTileScheduleResult<Artifact>& schedule) {
    const auto stored = carto::production::exact_tile_cache::store(root, kind, schedule);
    if (!stored) return Result<void>::failure(stored.error());
    if (stored.value().skipped_for_memory)
        std::cerr << "scalar bake cache: publication skipped because of memory limits\n";
    return Result<void>::success();
}

template <typename Recipe, typename Artifact>
void finish_scalar_tile_cache(const std::filesystem::path& root,
    std::string_view kind, const ScalarTileRequest& request,
    const carto::project::ProjectDocument& original, const Recipe& recipe,
    const carto::production::BakeMapTileScheduleResult<Artifact>& schedule) {
    using namespace carto;
    const auto current = project::ProjectDocument::load(request.project_path);
    if (!current || current.value().source_namespace() != original.source_namespace()) {
        std::cerr << "scalar bake cache: publication skipped because the project changed\n";
        return;
    }
    const auto source = current.value().meshes().find(request.source_asset);
    const auto target = current.value().meshes().find(request.target_asset);
    if (source == current.value().meshes().end() || target == current.value().meshes().end() ||
        !production::validate_bake_sources(recipe.binding, source->second, target->second)) {
        std::cerr << "scalar bake cache: publication skipped because source bindings changed\n";
        return;
    }
    const auto written = write_scalar_tile_cache(root, kind, schedule);
    if (!written) {
        std::cerr << "scalar bake output was published, but cache publication failed: ";
        print_error(written.error());
    }
}

Result<ScalarTileRequest> parse_scalar_tile_request(char** argv) {
    const auto source_asset = parse_mesh_asset_id_argument(argv[3]);
    const auto target_asset = parse_mesh_asset_id_argument(argv[4]);
    const auto uv_set = parse_bake_u32_argument(argv[5], "UV set id");
    const auto width = parse_bake_u32_argument(argv[6], "texture width");
    const auto height = parse_bake_u32_argument(argv[7], "texture height");
    const auto half_extent = parse_bake_positive_double_argument(
        argv[8], "projection half extent");
    const std::string_view reject_misses(argv[9]);
    if (!source_asset || !target_asset || !uv_set || !width || !height ||
        !half_extent || (reject_misses != "0" && reject_misses != "1")) {
        const carto::core::Diagnostic error = !source_asset ? source_asset.error()
            : !target_asset ? target_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !half_extent ? half_extent.error()
            : carto::core::Diagnostic(carto::core::ErrorCode::invalid_argument,
                "reject-projection-misses must be 0 or 1");
        return Result<ScalarTileRequest>::failure(error);
    }
    return Result<ScalarTileRequest>::success(ScalarTileRequest{
        std::filesystem::path(argv[2]), source_asset.value(), target_asset.value(),
        uv_set.value(), width.value(), height.value(), half_extent.value(),
        reject_misses == "1"});
}

#if CARTO_CLI_HAS_D3D12_BAKE
int bake_curvature_tiles_d3d12(
    const ScalarTileRequest& request, const carto::project::ProjectDocument& document,
    const carto::production::CurvatureRecipe& base_recipe, const std::filesystem::path& output_root);
#endif

int bake_curvature_tiles(char** argv, [[maybe_unused]] bool d3d12_backend = false) {
    using namespace carto;
    const auto request = parse_scalar_tile_request(argv);
    const auto normalization_scale = parse_bake_positive_double_argument(
        argv[10], "curvature normalization scale");
    if (!request || !normalization_scale) {
        print_error(request ? normalization_scale.error() : request.error());
        return EXIT_FAILURE;
    }
    const std::filesystem::path output_root(argv[11]);
    const auto document = project::ProjectDocument::load(request.value().project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_scalar_tile_base_recipe<production::CurvatureRecipe>(
        document.value(), request.value().source_asset, request.value().target_asset,
        request.value().uv_set, request.value().width, request.value().height,
        request.value().projection_half_extent, request.value().reject_projection_misses,
        "curvature", [&normalization_scale](auto& recipe) {
            recipe.normalization_scale = normalization_scale.value();
        });
    if (!base_recipe) {
        print_error(base_recipe.error());
        return EXIT_FAILURE;
    }
#if CARTO_CLI_HAS_D3D12_BAKE
    if (d3d12_backend) return bake_curvature_tiles_d3d12(
        request.value(), document.value(), base_recipe.value(), output_root);
#endif
    const auto source = document.value().meshes().find(request.value().source_asset);
    const auto target = document.value().meshes().find(request.value().target_asset);
    std::vector<production::CurvatureMapArtifact> reusable;
    std::optional<std::filesystem::path> cache = argv[12] != nullptr
        ? std::optional<std::filesystem::path>(argv[12]) : std::nullopt;
    if (cache) {
        auto loaded = load_scalar_tile_cache<production::CurvatureRecipe,
            production::CurvatureMapArtifact>(*cache, request.value().project_path,
                output_root, base_recipe.value(), target->second, "curvature");
        if (!loaded) { print_error(loaded.error()); return EXIT_FAILURE; }
        *cache = loaded.value().canonical_root;
        reusable = std::move(loaded.value().artifacts);
    }
    const auto schedule = production::schedule_curvature_tiles_cpu(
        base_recipe.value(), source->second, target->second, {}, reusable);
    std::vector<production::CurvatureMapArtifact>().swap(reusable);
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    const int published = publish_scalar_tile_schedule(
        request.value().project_path, document.value(), request.value().source_asset,
        request.value().target_asset, base_recipe.value(), schedule.value(),
        output_root, "curvature",
        [](const production::CurvatureRecipe& recipe) {
            return production::bake_curvature_cook_key(
                recipe, "carto.cpu-reference.v1");
        },
        [](production::ProductionArtifactStore& store,
            production::ProductionArtifactReceipt receipt,
            const production::CurvatureMapArtifact& artifact,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy) {
            return production::publish_curvature_map(store, std::move(receipt),
                artifact, current_source, current_target, policy,
                "carto.cpu-reference.v1");
        },
        [](const production::ProductionArtifactStore& store,
            const production::CurvatureRecipe& recipe,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy) {
            return production::read_curvature_map(store, recipe,
                current_source, current_target, policy, "carto.cpu-reference.v1");
        });
    if (published == EXIT_SUCCESS && cache) {
        finish_scalar_tile_cache(*cache, "curvature", request.value(), document.value(),
            base_recipe.value(), schedule.value());
    }
    return published;
}

int inspect_curvature_tiles(char** argv, bool d3d12_backend = false) {
    using namespace carto;
    const auto request = parse_scalar_tile_request(argv);
    const auto normalization_scale = parse_bake_positive_double_argument(
        argv[10], "curvature normalization scale");
    if (!request || !normalization_scale) {
        print_error(request ? normalization_scale.error() : request.error());
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(request.value().project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_scalar_tile_base_recipe<production::CurvatureRecipe>(
        document.value(), request.value().source_asset, request.value().target_asset,
        request.value().uv_set, request.value().width, request.value().height,
        request.value().projection_half_extent, request.value().reject_projection_misses,
        "curvature", [&normalization_scale](auto& recipe) {
            recipe.normalization_scale = normalization_scale.value();
        });
    if (!base_recipe) {
        print_error(base_recipe.error());
        return EXIT_FAILURE;
    }
    return inspect_scalar_tile_outputs<production::CurvatureRecipe,
        production::CurvatureMapArtifact>(
            request.value().project_path, document.value(),
            request.value().source_asset, request.value().target_asset,
            base_recipe.value(), argv[11], "curvature",
            [](const production::CurvatureRecipe& recipe, std::string_view profile) {
                return production::bake_curvature_cook_key(
                    recipe, std::string(profile));
            },
            [](std::span<const std::uint8_t> payload) {
                return production::CurvatureMapArtifact::deserialize(payload);
            }, d3d12_backend);
}

#if CARTO_CLI_HAS_D3D12_BAKE
int bake_thickness_tiles_d3d12(
    const ScalarTileRequest& request, const carto::project::ProjectDocument& document,
    const carto::production::ThicknessRecipe& base_recipe, const std::filesystem::path& output_root);
#endif

int bake_thickness_tiles(char** argv, [[maybe_unused]] bool d3d12_backend = false) {
    using namespace carto;
    const auto request = parse_scalar_tile_request(argv);
    const auto maximum_distance = parse_bake_positive_double_argument(
        argv[10], "thickness maximum distance");
    const auto surface_bias = parse_bake_positive_double_argument(
        argv[11], "thickness surface bias");
    const std::string_view reject_misses(argv[12]);
    if (!request || !maximum_distance || !surface_bias ||
        (reject_misses != "0" && reject_misses != "1")) {
        const core::Diagnostic error = !request ? request.error()
            : !maximum_distance ? maximum_distance.error()
            : !surface_bias ? surface_bias.error()
            : core::Diagnostic(core::ErrorCode::invalid_argument,
                "reject-thickness-misses must be 0 or 1");
        print_error(error);
        return EXIT_FAILURE;
    }
    const std::filesystem::path output_root(argv[13]);
    const auto document = project::ProjectDocument::load(request.value().project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_scalar_tile_base_recipe<production::ThicknessRecipe>(
        document.value(), request.value().source_asset, request.value().target_asset,
        request.value().uv_set, request.value().width, request.value().height,
        request.value().projection_half_extent, request.value().reject_projection_misses,
        "thickness", [&maximum_distance, &surface_bias, reject_misses](auto& recipe) {
            recipe.maximum_distance = maximum_distance.value();
            recipe.surface_bias = surface_bias.value();
            recipe.reject_thickness_misses = reject_misses == "1";
        });
    if (!base_recipe) {
        print_error(base_recipe.error());
        return EXIT_FAILURE;
    }
#if CARTO_CLI_HAS_D3D12_BAKE
    if (d3d12_backend) return bake_thickness_tiles_d3d12(
        request.value(), document.value(), base_recipe.value(), output_root);
#endif
    const auto source = document.value().meshes().find(request.value().source_asset);
    const auto target = document.value().meshes().find(request.value().target_asset);
    std::vector<production::ThicknessMapArtifact> reusable;
    std::optional<std::filesystem::path> cache = argv[14] != nullptr
        ? std::optional<std::filesystem::path>(argv[14]) : std::nullopt;
    if (cache) {
        auto loaded = load_scalar_tile_cache<production::ThicknessRecipe,
            production::ThicknessMapArtifact>(*cache, request.value().project_path,
                output_root, base_recipe.value(), target->second, "thickness");
        if (!loaded) { print_error(loaded.error()); return EXIT_FAILURE; }
        *cache = loaded.value().canonical_root;
        reusable = std::move(loaded.value().artifacts);
    }
    const auto schedule = production::schedule_thickness_tiles_cpu(
        base_recipe.value(), source->second, target->second, {}, reusable);
    std::vector<production::ThicknessMapArtifact>().swap(reusable);
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    const int published = publish_scalar_tile_schedule(
        request.value().project_path, document.value(), request.value().source_asset,
        request.value().target_asset, base_recipe.value(), schedule.value(),
        output_root, "thickness",
        [](const production::ThicknessRecipe& recipe) {
            return production::bake_thickness_cook_key(
                recipe, "carto.cpu-reference.v1");
        },
        [](production::ProductionArtifactStore& store,
            production::ProductionArtifactReceipt receipt,
            const production::ThicknessMapArtifact& artifact,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy) {
            return production::publish_thickness_map(store, std::move(receipt),
                artifact, current_source, current_target, policy,
                "carto.cpu-reference.v1");
        },
        [](const production::ProductionArtifactStore& store,
            const production::ThicknessRecipe& recipe,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy) {
            return production::read_thickness_map(store, recipe,
                current_source, current_target, policy, "carto.cpu-reference.v1");
        });
    if (published == EXIT_SUCCESS && cache) {
        finish_scalar_tile_cache(*cache, "thickness", request.value(), document.value(),
            base_recipe.value(), schedule.value());
    }
    return published;
}

int inspect_thickness_tiles(char** argv, bool d3d12_backend = false) {
    using namespace carto;
    const auto request = parse_scalar_tile_request(argv);
    const auto maximum_distance = parse_bake_positive_double_argument(
        argv[10], "thickness maximum distance");
    const auto surface_bias = parse_bake_positive_double_argument(
        argv[11], "thickness surface bias");
    const std::string_view reject_misses(argv[12]);
    if (!request || !maximum_distance || !surface_bias ||
        (reject_misses != "0" && reject_misses != "1")) {
        const core::Diagnostic error = !request ? request.error()
            : !maximum_distance ? maximum_distance.error()
            : !surface_bias ? surface_bias.error()
            : core::Diagnostic(core::ErrorCode::invalid_argument,
                "reject-thickness-misses must be 0 or 1");
        print_error(error);
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(request.value().project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_scalar_tile_base_recipe<production::ThicknessRecipe>(
        document.value(), request.value().source_asset, request.value().target_asset,
        request.value().uv_set, request.value().width, request.value().height,
        request.value().projection_half_extent, request.value().reject_projection_misses,
        "thickness", [&maximum_distance, &surface_bias, reject_misses](auto& recipe) {
            recipe.maximum_distance = maximum_distance.value();
            recipe.surface_bias = surface_bias.value();
            recipe.reject_thickness_misses = reject_misses == "1";
        });
    if (!base_recipe) {
        print_error(base_recipe.error());
        return EXIT_FAILURE;
    }
    return inspect_scalar_tile_outputs<production::ThicknessRecipe,
        production::ThicknessMapArtifact>(
            request.value().project_path, document.value(),
            request.value().source_asset, request.value().target_asset,
            base_recipe.value(), argv[13], "thickness",
            [](const production::ThicknessRecipe& recipe, std::string_view profile) {
                return production::bake_thickness_cook_key(
                    recipe, std::string(profile));
            },
            [](std::span<const std::uint8_t> payload) {
                return production::ThicknessMapArtifact::deserialize(payload);
            }, d3d12_backend);
}

#if CARTO_CLI_HAS_D3D12_BAKE
int bake_height_displacement_tiles_d3d12(
    const ScalarTileRequest& request,
    const carto::project::ProjectDocument& document,
    const carto::production::HeightDisplacementRecipe& base_recipe,
    const std::filesystem::path& output_root);
#endif

int bake_height_displacement_tiles(char** argv, [[maybe_unused]] bool d3d12_backend = false) {
    using namespace carto;
    const auto request = parse_scalar_tile_request(argv);
    const auto normalization_distance = parse_bake_positive_double_argument(
        argv[10], "height-displacement normalization distance");
    const std::string_view reject_clamps(argv[11]);
    if (!request || !normalization_distance ||
        (reject_clamps != "0" && reject_clamps != "1")) {
        const core::Diagnostic error = !request ? request.error()
            : !normalization_distance ? normalization_distance.error()
            : core::Diagnostic(core::ErrorCode::invalid_argument,
                "reject-clamped-samples must be 0 or 1");
        print_error(error);
        return EXIT_FAILURE;
    }
    const std::filesystem::path output_root(argv[12]);
    const auto document = project::ProjectDocument::load(request.value().project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_scalar_tile_base_recipe<
        production::HeightDisplacementRecipe>(
            document.value(), request.value().source_asset, request.value().target_asset,
            request.value().uv_set, request.value().width, request.value().height,
            request.value().projection_half_extent,
            request.value().reject_projection_misses, "height-displacement",
            [&normalization_distance, reject_clamps](auto& recipe) {
                recipe.normalization_distance = normalization_distance.value();
                recipe.reject_clamped_samples = reject_clamps == "1";
            });
    if (!base_recipe) {
        print_error(base_recipe.error());
        return EXIT_FAILURE;
    }
#if CARTO_CLI_HAS_D3D12_BAKE
    if (d3d12_backend) return bake_height_displacement_tiles_d3d12(
        request.value(), document.value(), base_recipe.value(), output_root);
#endif
    const auto source = document.value().meshes().find(request.value().source_asset);
    const auto target = document.value().meshes().find(request.value().target_asset);
    std::vector<production::HeightDisplacementMapArtifact> reusable;
    std::optional<std::filesystem::path> cache = argv[13] != nullptr
        ? std::optional<std::filesystem::path>(argv[13]) : std::nullopt;
    if (cache) {
        auto loaded = load_scalar_tile_cache<production::HeightDisplacementRecipe,
            production::HeightDisplacementMapArtifact>(*cache, request.value().project_path,
                output_root, base_recipe.value(), target->second, "height-displacement");
        if (!loaded) { print_error(loaded.error()); return EXIT_FAILURE; }
        *cache = loaded.value().canonical_root;
        reusable = std::move(loaded.value().artifacts);
    }
    const auto schedule = production::schedule_height_displacement_tiles_cpu(
        base_recipe.value(), source->second, target->second, {}, reusable);
    std::vector<production::HeightDisplacementMapArtifact>().swap(reusable);
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    const int published = publish_scalar_tile_schedule(
        request.value().project_path, document.value(), request.value().source_asset,
        request.value().target_asset, base_recipe.value(), schedule.value(),
        output_root, "height-displacement",
        [](const production::HeightDisplacementRecipe& recipe) {
            return production::bake_height_displacement_cook_key(
                recipe, "carto.cpu-reference.v1");
        },
        [](production::ProductionArtifactStore& store,
            production::ProductionArtifactReceipt receipt,
            const production::HeightDisplacementMapArtifact& artifact,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy) {
            return production::publish_height_displacement_map(store,
                std::move(receipt), artifact, current_source, current_target,
                policy, "carto.cpu-reference.v1");
        },
        [](const production::ProductionArtifactStore& store,
            const production::HeightDisplacementRecipe& recipe,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy) {
            return production::read_height_displacement_map(store, recipe,
                current_source, current_target, policy, "carto.cpu-reference.v1");
        });
    if (published == EXIT_SUCCESS && cache) {
        finish_scalar_tile_cache(*cache, "height-displacement", request.value(), document.value(),
            base_recipe.value(), schedule.value());
    }
    return published;
}

int inspect_height_displacement_tiles(char** argv, bool d3d12_backend = false) {
    using namespace carto;
    const auto request = parse_scalar_tile_request(argv);
    const auto normalization_distance = parse_bake_positive_double_argument(
        argv[10], "height-displacement normalization distance");
    const std::string_view reject_clamps(argv[11]);
    if (!request || !normalization_distance ||
        (reject_clamps != "0" && reject_clamps != "1")) {
        const core::Diagnostic error = !request ? request.error()
            : !normalization_distance ? normalization_distance.error()
            : core::Diagnostic(core::ErrorCode::invalid_argument,
                "reject-clamped-samples must be 0 or 1");
        print_error(error);
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(request.value().project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_scalar_tile_base_recipe<
        production::HeightDisplacementRecipe>(
            document.value(), request.value().source_asset, request.value().target_asset,
            request.value().uv_set, request.value().width, request.value().height,
            request.value().projection_half_extent,
            request.value().reject_projection_misses, "height-displacement",
            [&normalization_distance, reject_clamps](auto& recipe) {
                recipe.normalization_distance = normalization_distance.value();
                recipe.reject_clamped_samples = reject_clamps == "1";
            });
    if (!base_recipe) {
        print_error(base_recipe.error());
        return EXIT_FAILURE;
    }
    return inspect_scalar_tile_outputs<production::HeightDisplacementRecipe,
        production::HeightDisplacementMapArtifact>(
            request.value().project_path, document.value(),
            request.value().source_asset, request.value().target_asset,
            base_recipe.value(), argv[12], "height-displacement",
            [](const production::HeightDisplacementRecipe& recipe, std::string_view profile) {
                return production::bake_height_displacement_cook_key(
                    recipe, std::string(profile));
            },
            [](std::span<const std::uint8_t> payload) {
                return production::HeightDisplacementMapArtifact::deserialize(payload);
            }, d3d12_backend);
}

#if CARTO_CLI_HAS_D3D12_BAKE
template <typename Recipe, typename ScheduleTiles, typename ValidateSource, typename MakeKey, typename PublishTile>
int bake_document_tiles_d3d12_cli(const std::filesystem::path& project_path,
    const carto::project::ProjectDocument& document, const Recipe& base, const std::filesystem::path& output_root,
    std::string_view map_kind, ScheduleTiles schedule_tiles, ValidateSource validate_source,
    MakeKey make_key, PublishTile publish_tile) {
    using namespace carto;
    const auto report = [](const core::Diagnostic& diagnostic) { print_error(diagnostic); return EXIT_FAILURE; };
    const auto fail = [&](core::ErrorCode code, std::string message) {
        return report(core::Diagnostic(code, std::string(map_kind) + " " + std::move(message)));
    };
    if (output_root.empty() || output_root.filename().empty())
        return fail(core::ErrorCode::invalid_argument, "output must name a new directory");
    const auto parent = output_root.parent_path();
    if (!parent.empty()) {
        if (auto valid = require_nonsymlink_directory(parent, "D3D12 document bake output parent"); !valid)
            return report(valid.error());
    }
    const auto existing = path_entry_exists_no_follow(output_root, "D3D12 document bake output");
    if (!existing) return report(existing.error());
    if (existing.value()) return fail(core::ErrorCode::invalid_state, "output refuses to overwrite an existing path");
    const auto recipe_digest = base.canonical_digest();
    if (!recipe_digest) return report(recipe_digest.error());
    auto staging = output_root;
    staging += ".pending-" + recipe_digest.value().hex().substr(0U, 16U);
    const auto staged = path_entry_exists_no_follow(staging, "D3D12 document bake staging directory");
    if (!staged) return report(staged.error());
    if (staged.value()) return fail(core::ErrorCode::invalid_state, "staging directory already exists and requires inspection");
    try {
        const auto device = d3d12::D3D12Device::create();
        if (!device) return report(device.error());
        const auto schedule = schedule_tiles(*device.value(), base, document, std::stop_token{});
        if (!schedule) return report(schedule.error());
        if (schedule.value().entries.empty()) return fail(core::ErrorCode::validation_failed, "schedule contains no tiles");
        const auto current = project::ProjectDocument::load(project_path);
        if (!current) return report(current.error());
        if (auto valid = validate_source(base, current.value()); !valid) return report(valid.error());
        std::error_code filesystem_error;
        if (!std::filesystem::create_directory(staging, filesystem_error) || filesystem_error)
            return fail(core::ErrorCode::io_error, "could not create the staging directory");
        assets::BlobStore blobs(staging / "blobs");
        production::ProductionArtifactStore store(blobs);
        const production::AdmissionPolicy policy;
        const production::AuthoritativeSource source{base.source_namespace, base.source_revision, base.source_digest};
        std::optional<std::string> schedule_profile;
        for (const auto& entry : schedule.value().entries) {
            if (!entry.bake.succeeded()) return fail(core::ErrorCode::validation_failed, "scheduled tile lost its UV evidence");
            const auto& artifact = *entry.bake.bake.artifact;
            if (entry.tile.tile_u != artifact.recipe.tile_u || entry.tile.tile_v != artifact.recipe.tile_v)
                return fail(core::ErrorCode::validation_failed, "schedule contains a mismatched tile artifact");
            const auto profile = d3d12::d3d12_bake_platform_profile(entry.bake.raster_dispatches());
            if (!profile) return report(profile.error());
            if (schedule_profile && *schedule_profile != profile.value())
                return fail(core::ErrorCode::validation_failed, "schedule uses different D3D12 platform profiles");
            schedule_profile = profile.value();
            const auto timing = d3d12::measure_bake_dispatch_time(entry.bake.raster_dispatches());
            if (!timing) return report(timing.error());
            const auto key = make_key(artifact.recipe, profile.value());
            if (!key) return report(key.error());
            const auto payload = artifact.serialize();
            if (!payload) return report(payload.error());
            production::ProductionArtifactReceipt receipt;
            receipt.key = key.value();
            receipt.status = production::ReceiptStatus::admitted;
            receipt.output_digest = assets::sha256(payload.value());
            receipt.output_bytes = payload.value().size();
            receipt.cost.disk_bytes = receipt.output_bytes;
            receipt.cost.cook_milliseconds = entry.compile_milliseconds;
            receipt.cost.gpu_milliseconds = static_cast<double>(timing.value()) / 1'000'000.0;
            if (auto valid = receipt.refresh_digest(); !valid) return report(valid.error());
            if (auto published = publish_tile(store, std::move(receipt), entry.bake, current.value(), policy, std::stop_token{});
                !published) return report(published.error());
            const auto reopened = store.read(key.value(), source, policy);
            if (!reopened) return report(reopened.error());
            if (reopened.value() != payload.value()) return fail(core::ErrorCode::validation_failed, "tile differs after read-back");
        }
        const auto manifest = staging / "receipts.carto-production-receipts";
        const auto ledger_text = store.ledger().serialize();
        if (auto written = write_new_text_atomically(manifest, ledger_text, "D3D12 document bake receipts"); !written)
            return report(written.error());
        if (auto regular = require_nonsymlink_regular_file(manifest, "D3D12 document bake receipts"); !regular)
            return report(regular.error());
        const auto readback = read_bounded_text(manifest, production::ProductionReceiptLedger::max_serialized_bytes,
            "D3D12 document bake receipts");
        if (!readback) return report(readback.error());
        const auto persisted = production::ProductionReceiptLedger::deserialize(readback.value());
        if (!persisted) return report(persisted.error());
        if (persisted.value().size() != schedule.value().entries.size() || persisted.value().serialize() != ledger_text)
            return fail(core::ErrorCode::validation_failed, "receipt ledger differs after read-back");
        const auto final_document = project::ProjectDocument::load(project_path);
        if (!final_document) return report(final_document.error());
        if (auto valid = validate_source(base, final_document.value()); !valid) return report(valid.error());
        const auto final_output = path_entry_exists_no_follow(output_root, "D3D12 document bake output");
        if (!final_output) return report(final_output.error());
        if (final_output.value()) return fail(core::ErrorCode::invalid_state, "output path appeared before publication");
        std::filesystem::rename(staging, output_root, filesystem_error);
        if (filesystem_error) return fail(core::ErrorCode::io_error, "publication failed; inspect the staging directory");
        std::cout << "bake_schedule kind=" << map_kind << " backend=d3d12"
                  << " tiles=" << schedule.value().entries.size() << " covered_texels=" << schedule.value().covered_texels
                  << " compile_milliseconds=" << schedule.value().compile_milliseconds
                  << " output=" << std::quoted(output_root.string()) << '\n';
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        return fail(core::ErrorCode::io_error, std::string("tile publication failed: ") + error.what());
    }
}
#endif

int bake_world_position_tiles(char** argv, [[maybe_unused]] bool d3d12_backend = false) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto target_node = parse_bake_u64_argument(argv[3], "target scene node ID");
    const auto uv_set = parse_bake_u32_argument(argv[4], "UV set ID");
    const auto width = parse_bake_u32_argument(argv[5], "texture width");
    const auto height = parse_bake_u32_argument(argv[6], "texture height");
    const std::filesystem::path output_root(argv[7]);
    if (!target_node || !uv_set || !width || !height) {
        const core::Diagnostic error = !target_node ? target_node.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error() : height.error();
        print_error(error);
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = production::bind_world_position_recipe(
        "bake/world-position/node/" + std::to_string(target_node.value()) +
            "/uv/" + std::to_string(uv_set.value()),
        document.value(), target_node.value(), uv_set.value(), width.value(),
        height.value());
    if (!base_recipe) {
        print_error(base_recipe.error());
        return EXIT_FAILURE;
    }
#if CARTO_CLI_HAS_D3D12_BAKE
    if (d3d12_backend) return bake_document_tiles_d3d12_cli(project_path, document.value(), base_recipe.value(),
        output_root, "world-position", d3d12::schedule_world_position_tiles_d3d12, production::validate_world_position_source,
        production::world_position_cook_key, d3d12::publish_world_position_map_d3d12);
#endif
    const auto schedule = production::schedule_world_position_tiles_cpu(
        base_recipe.value(), document.value());
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    if (output_root.empty() || output_root.filename().empty()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
            "bake output directory must name a new directory"));
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_world_position_source(
            base_recipe.value(), document.value()); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    std::error_code output_error;
    const auto parent = output_root.parent_path();
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, output_error) || output_error ||
         !std::filesystem::is_directory(parent, output_error) || output_error)) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "bake output parent directory is unavailable"));
        return EXIT_FAILURE;
    }
    const auto output_entry = path_entry_exists_no_follow(
        output_root, "world-position tile output directory");
    if (!output_entry) {
        print_error(output_entry.error());
        return EXIT_FAILURE;
    }
    if (output_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake output directory refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    const auto recipe_digest = base_recipe.value().canonical_digest();
    if (!recipe_digest) {
        print_error(recipe_digest.error());
        return EXIT_FAILURE;
    }
    std::filesystem::path staging_root = output_root;
    staging_root += ".pending-" + recipe_digest.value().hex().substr(0U, 16U);
    const auto staging_entry = path_entry_exists_no_follow(
        staging_root, "world-position tile staging directory");
    if (!staging_entry) {
        print_error(staging_entry.error());
        return EXIT_FAILURE;
    }
    if (staging_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake staging directory already exists and requires inspection"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (!std::filesystem::create_directory(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "unable to create the new world-position staging directory"));
        return EXIT_FAILURE;
    }
    try {
        assets::BlobStore blobs(staging_root / "blobs");
        production::ProductionArtifactStore artifact_store(blobs);
        const production::AdmissionPolicy policy;
        const production::AuthoritativeSource source{
            base_recipe.value().source_namespace,
            base_recipe.value().source_revision,
            base_recipe.value().source_digest};
        for (const auto& entry : schedule.value().entries) {
            if (auto result = entry.artifact.validate(); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = production::validate_world_position_source(
                    entry.artifact.recipe, document.value()); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto payload = entry.artifact.serialize();
            const auto cook_key = production::world_position_cook_key(
                entry.artifact.recipe, "carto.cpu-reference.v1");
            if (!payload || !cook_key) {
                print_error(!payload ? payload.error() : cook_key.error());
                return EXIT_FAILURE;
            }
            production::ProductionArtifactReceipt receipt;
            receipt.key = cook_key.value();
            receipt.status = production::ReceiptStatus::admitted;
            receipt.output_digest = assets::sha256(payload.value());
            receipt.output_bytes = payload.value().size();
            receipt.cost.cook_milliseconds = entry.compile_milliseconds;
            receipt.cost.disk_bytes = receipt.output_bytes;
            if (auto result = receipt.refresh_digest(); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = artifact_store.publish(receipt,
                    std::span<const std::uint8_t>{payload.value()}, source, policy); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto reopened = artifact_store.read(cook_key.value(), source, policy);
            const auto reopened_artifact = reopened
                ? production::WorldPositionMapArtifact::deserialize(reopened.value())
                : Result<production::WorldPositionMapArtifact>::failure(reopened.error());
            if (!reopened_artifact || reopened_artifact.value().artifact_digest !=
                    entry.artifact.artifact_digest) {
                print_error(reopened_artifact ? core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "world-position tile differs after artifact read-back")
                    : reopened_artifact.error());
                return EXIT_FAILURE;
            }
        }
        const std::string ledger_text = artifact_store.ledger().serialize();
        const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text);
        if (!ledger || ledger.value().size() != schedule.value().entries.size()) {
            print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "world-position tile receipt ledger has an unexpected record count")
                : ledger.error());
            return EXIT_FAILURE;
        }
        const auto manifest_path = staging_root / "receipts.carto-production-receipts";
        const auto manifest_write = write_new_text_atomically(
            manifest_path, ledger_text, "world-position tile receipt ledger");
        if (!manifest_write) {
            print_error(manifest_write.error());
            return EXIT_FAILURE;
        }
        const auto reopened_manifest = read_bounded_text(
            manifest_path, production::ProductionReceiptLedger::max_serialized_bytes,
            "world-position tile receipt ledger");
        const auto manifest_ledger = reopened_manifest
            ? production::ProductionReceiptLedger::deserialize(reopened_manifest.value())
            : Result<production::ProductionReceiptLedger>::failure(reopened_manifest.error());
        if (!manifest_ledger || manifest_ledger.value().size() != schedule.value().entries.size()) {
            print_error(manifest_ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "world-position tile receipt manifest failed read-back validation")
                : manifest_ledger.error());
            return EXIT_FAILURE;
        }
        const auto publication_document = project::ProjectDocument::load(project_path);
        if (!publication_document) {
            print_error(publication_document.error().with_context(
                "final project check before world-position tile publication"));
            return EXIT_FAILURE;
        }
        if (auto result = production::validate_world_position_source(
                base_recipe.value(), publication_document.value()); !result) {
            print_error(result.error().with_context(
                "final source check before world-position tile publication"));
            return EXIT_FAILURE;
        }
        output_error.clear();
        std::filesystem::rename(staging_root, output_root, output_error);
        if (output_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "atomic world-position output publication failed; inspect the staging directory"));
            return EXIT_FAILURE;
        }
        std::cout << "bake_schedule kind=world-position"
                  << " tiles=" << schedule.value().entries.size()
                  << " covered_texels=" << schedule.value().covered_texels
                  << " compile_milliseconds=" << schedule.value().compile_milliseconds
                  << " output=" << std::quoted(output_root.string()) << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("world-position tile publication failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int inspect_world_position_tiles(char** argv, bool d3d12_backend = false) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto target_node = parse_bake_u64_argument(argv[3], "target scene node ID");
    const auto uv_set = parse_bake_u32_argument(argv[4], "UV set ID");
    const auto width = parse_bake_u32_argument(argv[5], "texture width");
    const auto height = parse_bake_u32_argument(argv[6], "texture height");
    const std::filesystem::path output_root(argv[7]);
    if (!target_node || !uv_set || !width || !height) {
        const core::Diagnostic error = !target_node ? target_node.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error() : height.error();
        print_error(error);
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = production::bind_world_position_recipe(
        "bake/world-position/node/" + std::to_string(target_node.value()) +
            "/uv/" + std::to_string(uv_set.value()),
        document.value(), target_node.value(), uv_set.value(), width.value(),
        height.value());
    if (!base_recipe) {
        print_error(base_recipe.error());
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_world_position_source(
            base_recipe.value(), document.value()); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto target = document.value().meshes().find(
        base_recipe.value().target_mesh_asset);
    if (target == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "world-position target mesh is missing"));
        return EXIT_FAILURE;
    }
    const auto tiles = production::enumerate_bake_tiles(
        target->second, base_recipe.value().target_uv_set);
    if (!tiles) {
        print_error(tiles.error());
        return EXIT_FAILURE;
    }
    if (auto result = require_nonsymlink_directory(
            output_root, "world-position tile output"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto manifest_path = output_root / "receipts.carto-production-receipts";
    if (auto result = require_nonsymlink_regular_file(
            manifest_path, "world-position tile receipt manifest"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto ledger_text = read_bounded_text(manifest_path,
        production::ProductionReceiptLedger::max_serialized_bytes,
        "world-position tile receipt ledger");
    if (!ledger_text) {
        print_error(ledger_text.error());
        return EXIT_FAILURE;
    }
    const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text.value());
    if (!ledger || ledger.value().size() != tiles.value().size()) {
        print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
            "world-position receipt ledger does not exactly cover current target tiles")
            : ledger.error());
        return EXIT_FAILURE;
    }
    const auto profile = tile_receipt_platform_profile(ledger.value(), d3d12_backend);
    if (!profile) { print_error(profile.error()); return EXIT_FAILURE; }
    const std::string platform_profile(profile.value());
    struct VerifiedWorldPositionTile {
        production::BakeTileCoordinate tile;
        assets::Sha256Digest artifact_digest;
        assets::Sha256Digest payload_digest;
        assets::Sha256Digest receipt_digest;
        std::uint64_t covered_texels = 0U;
    };
    std::vector<bool> consumed(ledger.value().size(), false);
    std::vector<VerifiedWorldPositionTile> verified;
    verified.reserve(tiles.value().size());
    try {
        const auto blob_root = output_root / "blobs";
        if (auto result = require_nonsymlink_directory(
                blob_root, "world-position tile blob store"); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        assets::BlobStore blobs(blob_root);
        for (const production::BakeTileCoordinate tile : tiles.value()) {
            auto recipe = base_recipe.value();
            recipe.tile_u = tile.tile_u;
            recipe.tile_v = tile.tile_v;
            recipe.identity += "/tile/" + std::to_string(tile.tile_u) + "/" +
                std::to_string(tile.tile_v);
            const auto expected_key = production::world_position_cook_key(recipe, platform_profile);
            if (!expected_key) {
                print_error(expected_key.error());
                return EXIT_FAILURE;
            }
            std::optional<std::size_t> matching_receipt;
            for (std::size_t index = 0U; index < ledger.value().records().size(); ++index) {
                if (ledger.value().records()[index].key != expected_key.value()) continue;
                if (matching_receipt.has_value()) {
                    print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                        "world-position ledger contains duplicate tile receipts"));
                    return EXIT_FAILURE;
                }
                matching_receipt = index;
            }
            if (!matching_receipt.has_value() || consumed[*matching_receipt]) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "world-position tile receipt is missing or duplicated"));
                return EXIT_FAILURE;
            }
            consumed[*matching_receipt] = true;
            const auto& receipt = ledger.value().records()[*matching_receipt];
            if (receipt.status != production::ReceiptStatus::admitted) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "world-position tile receipt is not admitted"));
                return EXIT_FAILURE;
            }
            const std::string digest_text = receipt.output_digest.hex();
            const auto hash_root = blob_root / "sha256";
            const auto first_prefix = hash_root / digest_text.substr(0U, 2U);
            const auto second_prefix = first_prefix / digest_text.substr(2U, 2U);
            if (auto result = require_nonsymlink_directory(
                    hash_root, "world-position blob hash root"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = require_nonsymlink_directory(
                    first_prefix, "world-position blob prefix"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = require_nonsymlink_directory(
                    second_prefix, "world-position blob prefix"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto blob_path = blobs.path_for(receipt.output_digest);
            if (auto result = require_nonsymlink_regular_file(
                    blob_path, "world-position tile payload"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto payload = blobs.read(receipt.output_digest);
            if (!payload || payload.value().size() != receipt.output_bytes ||
                assets::sha256(payload.value()) != receipt.output_digest) {
                print_error(payload ? core::Diagnostic(core::ErrorCode::validation_failed,
                    "world-position tile payload disagrees with its receipt")
                    : payload.error());
                return EXIT_FAILURE;
            }
            const auto artifact = production::WorldPositionMapArtifact::deserialize(
                payload.value());
            if (!artifact) {
                print_error(artifact.error());
                return EXIT_FAILURE;
            }
            if (artifact.value().recipe.serialize() != recipe.serialize()) {
                print_error(core::Diagnostic(core::ErrorCode::stale_data,
                    "world-position recipe does not match the current project and tile"));
                return EXIT_FAILURE;
            }
            if (auto result = production::validate_world_position_source(
                    artifact.value().recipe, document.value()); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto expected = production::compile_world_position_cpu(
                recipe, document.value());
            if (!expected.succeeded() || !expected.artifact.has_value()) {
                print_error(core::Diagnostic(core::ErrorCode::stale_data,
                    "world-position reference no longer produces the inspected tile"));
                return EXIT_FAILURE;
            }
            const auto expected_bytes = expected.artifact->serialize();
            if (!expected_bytes || expected_bytes.value() != payload.value()) {
                print_error(expected_bytes ? core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "world-position payload differs from current CPU reference output")
                    : expected_bytes.error());
                return EXIT_FAILURE;
            }
            verified.push_back(VerifiedWorldPositionTile{
                tile, artifact.value().artifact_digest, receipt.output_digest,
                receipt.receipt_digest, artifact.value().covered_texels});
        }
        if (std::find(consumed.begin(), consumed.end(), false) != consumed.end()) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "world-position ledger contains an unexpected tile receipt"));
            return EXIT_FAILURE;
        }
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("world-position tile inspection failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document) {
        print_error(current_document.error().with_context(
            "final project check after world-position inspection"));
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_world_position_source(
            base_recipe.value(), current_document.value()); !result) {
        print_error(result.error().with_context(
            "final source check after world-position inspection"));
        return EXIT_FAILURE;
    }
    for (const VerifiedWorldPositionTile& tile : verified) {
        std::cout << "verified kind=world-position"
                  << " verification=artifact-source-receipt-readback"
                  << " platform_profile=\"" << platform_profile << '"'
                  << " tile=" << tile.tile.tile_u << ',' << tile.tile.tile_v
                  << " covered_texels=" << tile.covered_texels
                  << " artifact_digest=" << tile.artifact_digest.hex()
                  << " payload_digest=" << tile.payload_digest.hex()
                  << " receipt_digest=" << tile.receipt_digest.hex() << '\n';
    }
    std::cout << "verified_schedule kind=world-position"
              << " tiles=" << verified.size()
              << " output=" << std::quoted(output_root.string()) << '\n';
    return EXIT_SUCCESS;
}

int bind_material_surface_id_recipe(char** argv) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto target_mesh_asset = parse_bake_u64_argument(
        argv[3], "target mesh asset ID");
    const auto uv_set = parse_bake_u32_argument(argv[4], "UV set ID");
    const auto width = parse_bake_u32_argument(argv[5], "texture width");
    const auto height = parse_bake_u32_argument(argv[6], "texture height");
    const std::string material_region_layer(argv[7]);
    const std::filesystem::path assignments_path(argv[8]);
    const std::filesystem::path recipe_path(argv[9]);
    if (!target_mesh_asset || target_mesh_asset.value() == 0U || !uv_set ||
        uv_set.value() == 0U || !width || !height ||
        material_region_layer.empty()) {
        const core::Diagnostic error = !target_mesh_asset
            ? target_mesh_asset.error()
            : target_mesh_asset.value() == 0U
                ? core::Diagnostic(core::ErrorCode::invalid_argument,
                    "target mesh asset ID must be non-zero")
            : !uv_set ? uv_set.error()
            : uv_set.value() == 0U
                ? core::Diagnostic(core::ErrorCode::invalid_argument,
                    "UV set ID must be non-zero")
            : !width ? width.error()
            : !height ? height.error()
            : core::Diagnostic(core::ErrorCode::invalid_argument,
                "material region layer must not be empty");
        print_error(error);
        return EXIT_FAILURE;
    }
    if (auto result = require_nonsymlink_regular_file(
            assignments_path, "surface-domain assignment file"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto assignments = read_bounded_text(assignments_path,
        production::kMaxMaterialSurfaceIdRecipeBytes,
        "surface-domain assignment file");
    if (!assignments) {
        print_error(assignments.error());
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto recipe = production::bind_material_surface_id_assignments(
        assignments.value(), document.value(), target_mesh_asset.value(), uv_set.value(),
        material_region_layer, width.value(), height.value());
    if (!recipe) {
        print_error(recipe.error());
        return EXIT_FAILURE;
    }
    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document) {
        print_error(current_document.error().with_context(
            "final project check before material/surface ID recipe publication"));
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_material_surface_id_source(
            recipe.value(), current_document.value()); !result) {
        print_error(result.error().with_context(
            "final source check before material/surface ID recipe publication"));
        return EXIT_FAILURE;
    }
    const auto output_entry = path_entry_exists_no_follow(
        recipe_path, "material/surface ID recipe output");
    if (!output_entry) {
        print_error(output_entry.error());
        return EXIT_FAILURE;
    }
    if (output_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "material/surface ID recipe output refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    auto temporary_path = recipe_path;
    temporary_path += ".cartographer-tmp";
    const auto temporary_entry = path_entry_exists_no_follow(
        temporary_path, "material/surface ID recipe temporary output");
    if (!temporary_entry) {
        print_error(temporary_entry.error());
        return EXIT_FAILURE;
    }
    if (temporary_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "material/surface ID recipe temporary output already exists"));
        return EXIT_FAILURE;
    }
    const std::string serialized_recipe = recipe.value().serialize();
    if (serialized_recipe.empty()) {
        print_error(core::Diagnostic(core::ErrorCode::validation_failed,
            "material/surface ID recipe is invalid or exceeds its serialization limit"));
        return EXIT_FAILURE;
    }
    if (auto result = write_new_text_atomically(recipe_path, serialized_recipe,
            "material/surface ID recipe"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    if (auto result = require_nonsymlink_regular_file(
            recipe_path, "material/surface ID recipe read-back"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto readback_text = read_bounded_text(recipe_path,
        production::kMaxMaterialSurfaceIdRecipeBytes,
        "material/surface ID recipe read-back");
    const auto readback = readback_text
        ? production::MaterialSurfaceIdRecipe::deserialize(readback_text.value())
        : Result<production::MaterialSurfaceIdRecipe>::failure(readback_text.error());
    if (!readback || readback.value().serialize() != serialized_recipe) {
        print_error(readback ? core::Diagnostic(core::ErrorCode::validation_failed,
            "material/surface ID recipe differs after publication read-back")
            : readback.error());
        return EXIT_FAILURE;
    }
    const auto recipe_digest = recipe.value().canonical_digest();
    if (!recipe_digest) {
        print_error(recipe_digest.error());
        return EXIT_FAILURE;
    }
    std::size_t total_faces = 0;
    for (const auto& domain : recipe.value().surface_domains)
        total_faces += domain.source_faces.size();
    std::cout << "bound_recipe kind=material-surface-id"
              << " domains=" << recipe.value().surface_domains.size()
              << " assigned_faces=" << total_faces
              << " recipe_digest=" << recipe_digest.value().hex()
              << " output=" << std::quoted(recipe_path.string()) << '\n';
    return EXIT_SUCCESS;
}

int bake_material_surface_id_tiles(char** argv, [[maybe_unused]] bool d3d12_backend = false) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const std::filesystem::path recipe_path(argv[3]);
    const std::filesystem::path output_root(argv[4]);
    if (auto result = require_nonsymlink_regular_file(
            recipe_path, "material/surface ID recipe"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto recipe_text = read_bounded_text(
        recipe_path, production::kMaxMaterialSurfaceIdRecipeBytes,
        "material/surface ID recipe");
    if (!recipe_text) {
        print_error(recipe_text.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = production::MaterialSurfaceIdRecipe::deserialize(
        recipe_text.value());
    if (!base_recipe) {
        print_error(base_recipe.error());
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_material_surface_id_source(
            base_recipe.value(), document.value()); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
#if CARTO_CLI_HAS_D3D12_BAKE
    if (d3d12_backend) return bake_document_tiles_d3d12_cli(project_path, document.value(), base_recipe.value(),
        output_root, "material-surface-id", d3d12::schedule_material_surface_id_tiles_d3d12,
        production::validate_material_surface_id_source, production::material_surface_id_cook_key,
        d3d12::publish_material_surface_id_map_d3d12);
#endif
    const auto schedule = production::schedule_material_surface_id_tiles_cpu(
        base_recipe.value(), document.value());
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    if (output_root.empty() || output_root.filename().empty()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
            "bake output directory must name a new directory"));
        return EXIT_FAILURE;
    }
    std::error_code output_error;
    const auto parent = output_root.parent_path();
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, output_error) || output_error ||
         !std::filesystem::is_directory(parent, output_error) || output_error)) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "bake output parent directory is unavailable"));
        return EXIT_FAILURE;
    }
    const auto output_entry = path_entry_exists_no_follow(
        output_root, "material/surface ID tile output directory");
    if (!output_entry) {
        print_error(output_entry.error());
        return EXIT_FAILURE;
    }
    if (output_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake output directory refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    const auto recipe_digest = base_recipe.value().canonical_digest();
    if (!recipe_digest) {
        print_error(recipe_digest.error());
        return EXIT_FAILURE;
    }
    std::filesystem::path staging_root = output_root;
    staging_root += ".pending-" + recipe_digest.value().hex().substr(0U, 16U);
    const auto staging_entry = path_entry_exists_no_follow(
        staging_root, "material/surface ID tile staging directory");
    if (!staging_entry) {
        print_error(staging_entry.error());
        return EXIT_FAILURE;
    }
    if (staging_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake staging directory already exists and requires inspection"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (!std::filesystem::create_directory(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "unable to create the new material/surface ID staging directory"));
        return EXIT_FAILURE;
    }
    try {
        assets::BlobStore blobs(staging_root / "blobs");
        production::ProductionArtifactStore artifact_store(blobs);
        const production::AdmissionPolicy policy;
        const production::AuthoritativeSource source{
            base_recipe.value().source_namespace,
            base_recipe.value().source_revision,
            base_recipe.value().source_digest};
        for (const auto& entry : schedule.value().entries) {
            if (auto result = production::validate_material_surface_id_artifact_source(
                    entry.artifact, document.value()); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto payload = entry.artifact.serialize();
            const auto cook_key = production::material_surface_id_cook_key(
                entry.artifact.recipe, "carto.cpu-reference.v1");
            if (!payload || !cook_key) {
                print_error(!payload ? payload.error() : cook_key.error());
                return EXIT_FAILURE;
            }
            production::ProductionArtifactReceipt receipt;
            receipt.key = cook_key.value();
            receipt.status = production::ReceiptStatus::admitted;
            receipt.output_digest = assets::sha256(payload.value());
            receipt.output_bytes = payload.value().size();
            receipt.cost.cook_milliseconds = entry.compile_milliseconds;
            receipt.cost.disk_bytes = receipt.output_bytes;
            if (auto result = receipt.refresh_digest(); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = artifact_store.publish(receipt,
                    std::span<const std::uint8_t>{payload.value()}, source, policy); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto reopened = artifact_store.read(cook_key.value(), source, policy);
            const auto reopened_artifact = reopened
                ? production::MaterialSurfaceIdMapArtifact::deserialize(reopened.value())
                : Result<production::MaterialSurfaceIdMapArtifact>::failure(reopened.error());
            if (!reopened_artifact || reopened_artifact.value().artifact_digest !=
                    entry.artifact.artifact_digest) {
                print_error(reopened_artifact ? core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "material/surface ID tile differs after artifact read-back")
                    : reopened_artifact.error());
                return EXIT_FAILURE;
            }
        }
        const std::string ledger_text = artifact_store.ledger().serialize();
        const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text);
        if (!ledger || ledger.value().size() != schedule.value().entries.size()) {
            print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "material/surface ID receipt ledger has an unexpected record count")
                : ledger.error());
            return EXIT_FAILURE;
        }
        const auto manifest_path = staging_root / "receipts.carto-production-receipts";
        const auto manifest_write = write_new_text_atomically(
            manifest_path, ledger_text, "material/surface ID tile receipt ledger");
        if (!manifest_write) {
            print_error(manifest_write.error());
            return EXIT_FAILURE;
        }
        const auto reopened_manifest = read_bounded_text(
            manifest_path, production::ProductionReceiptLedger::max_serialized_bytes,
            "material/surface ID tile receipt ledger");
        const auto manifest_ledger = reopened_manifest
            ? production::ProductionReceiptLedger::deserialize(reopened_manifest.value())
            : Result<production::ProductionReceiptLedger>::failure(reopened_manifest.error());
        if (!manifest_ledger || manifest_ledger.value().size() != schedule.value().entries.size()) {
            print_error(manifest_ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "material/surface ID receipt manifest failed read-back validation")
                : manifest_ledger.error());
            return EXIT_FAILURE;
        }
        const auto publication_document = project::ProjectDocument::load(project_path);
        if (!publication_document) {
            print_error(publication_document.error().with_context(
                "final project check before material/surface ID publication"));
            return EXIT_FAILURE;
        }
        if (auto result = production::validate_material_surface_id_source(
                base_recipe.value(), publication_document.value()); !result) {
            print_error(result.error().with_context(
                "final source check before material/surface ID publication"));
            return EXIT_FAILURE;
        }
        output_error.clear();
        std::filesystem::rename(staging_root, output_root, output_error);
        if (output_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "atomic material/surface ID output publication failed; inspect the staging directory"));
            return EXIT_FAILURE;
        }
        std::cout << "bake_schedule kind=material-surface-id"
                  << " tiles=" << schedule.value().entries.size()
                  << " covered_texels=" << schedule.value().covered_texels
                  << " compile_milliseconds=" << schedule.value().compile_milliseconds
                  << " output=" << std::quoted(output_root.string()) << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("material/surface ID tile publication failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int inspect_material_surface_id_tiles(char** argv, bool d3d12_backend = false) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const std::filesystem::path recipe_path(argv[3]);
    const std::filesystem::path output_root(argv[4]);
    if (auto result = require_nonsymlink_regular_file(
            recipe_path, "material/surface ID recipe"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto recipe_text = read_bounded_text(
        recipe_path, production::kMaxMaterialSurfaceIdRecipeBytes,
        "material/surface ID recipe");
    if (!recipe_text) {
        print_error(recipe_text.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = production::MaterialSurfaceIdRecipe::deserialize(
        recipe_text.value());
    if (!base_recipe) {
        print_error(base_recipe.error());
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_material_surface_id_source(
            base_recipe.value(), document.value()); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto target = document.value().meshes().find(
        base_recipe.value().target_mesh_asset);
    if (target == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "material/surface ID target mesh is missing"));
        return EXIT_FAILURE;
    }
    const auto tiles = production::enumerate_bake_tiles(
        target->second, base_recipe.value().target_uv_set);
    if (!tiles) {
        print_error(tiles.error());
        return EXIT_FAILURE;
    }
    if (auto result = require_nonsymlink_directory(
            output_root, "material/surface ID tile output"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto manifest_path = output_root / "receipts.carto-production-receipts";
    if (auto result = require_nonsymlink_regular_file(
            manifest_path, "material/surface ID tile receipt manifest"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto ledger_text = read_bounded_text(manifest_path,
        production::ProductionReceiptLedger::max_serialized_bytes,
        "material/surface ID tile receipt ledger");
    if (!ledger_text) {
        print_error(ledger_text.error());
        return EXIT_FAILURE;
    }
    const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text.value());
    if (!ledger || ledger.value().size() != tiles.value().size()) {
        print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
            "material/surface ID receipt ledger does not exactly cover current target tiles")
            : ledger.error());
        return EXIT_FAILURE;
    }
    const auto profile = tile_receipt_platform_profile(ledger.value(), d3d12_backend);
    if (!profile) { print_error(profile.error()); return EXIT_FAILURE; }
    const std::string platform_profile(profile.value());
    struct VerifiedMaterialSurfaceTile {
        production::BakeTileCoordinate tile;
        assets::Sha256Digest artifact_digest;
        assets::Sha256Digest payload_digest;
        assets::Sha256Digest receipt_digest;
        std::uint64_t covered_texels = 0U;
    };
    std::vector<bool> consumed(ledger.value().size(), false);
    std::vector<VerifiedMaterialSurfaceTile> verified;
    verified.reserve(tiles.value().size());
    try {
        const auto blob_root = output_root / "blobs";
        if (auto result = require_nonsymlink_directory(
                blob_root, "material/surface ID tile blob store"); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        assets::BlobStore blobs(blob_root);
        for (const production::BakeTileCoordinate tile : tiles.value()) {
            auto recipe = base_recipe.value();
            recipe.tile_u = tile.tile_u;
            recipe.tile_v = tile.tile_v;
            recipe.identity += "/tile/" + std::to_string(tile.tile_u) + "/" +
                std::to_string(tile.tile_v);
            const auto expected_key = production::material_surface_id_cook_key(recipe, platform_profile);
            if (!expected_key) {
                print_error(expected_key.error());
                return EXIT_FAILURE;
            }
            std::optional<std::size_t> matching_receipt;
            for (std::size_t index = 0U; index < ledger.value().records().size(); ++index) {
                if (ledger.value().records()[index].key != expected_key.value()) continue;
                if (matching_receipt.has_value()) {
                    print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                        "material/surface ID ledger contains duplicate tile receipts"));
                    return EXIT_FAILURE;
                }
                matching_receipt = index;
            }
            if (!matching_receipt.has_value() || consumed[*matching_receipt]) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "material/surface ID tile receipt is missing or duplicated"));
                return EXIT_FAILURE;
            }
            consumed[*matching_receipt] = true;
            const auto& receipt = ledger.value().records()[*matching_receipt];
            if (receipt.status != production::ReceiptStatus::admitted) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "material/surface ID tile receipt is not admitted"));
                return EXIT_FAILURE;
            }
            const std::string digest_text = receipt.output_digest.hex();
            const auto hash_root = blob_root / "sha256";
            const auto first_prefix = hash_root / digest_text.substr(0U, 2U);
            const auto second_prefix = first_prefix / digest_text.substr(2U, 2U);
            if (auto result = require_nonsymlink_directory(
                    hash_root, "material/surface ID blob hash root"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = require_nonsymlink_directory(
                    first_prefix, "material/surface ID blob prefix"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = require_nonsymlink_directory(
                    second_prefix, "material/surface ID blob prefix"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto blob_path = blobs.path_for(receipt.output_digest);
            if (auto result = require_nonsymlink_regular_file(
                    blob_path, "material/surface ID tile payload"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto payload = blobs.read(receipt.output_digest);
            if (!payload || payload.value().size() != receipt.output_bytes ||
                assets::sha256(payload.value()) != receipt.output_digest) {
                print_error(payload ? core::Diagnostic(core::ErrorCode::validation_failed,
                    "material/surface ID payload disagrees with its receipt")
                    : payload.error());
                return EXIT_FAILURE;
            }
            const auto artifact = production::MaterialSurfaceIdMapArtifact::deserialize(
                payload.value());
            if (!artifact) {
                print_error(artifact.error());
                return EXIT_FAILURE;
            }
            if (artifact.value().recipe.serialize() != recipe.serialize()) {
                print_error(core::Diagnostic(core::ErrorCode::stale_data,
                    "material/surface ID recipe does not match the current project and tile"));
                return EXIT_FAILURE;
            }
            if (auto result = production::validate_material_surface_id_artifact_source(
                    artifact.value(), document.value()); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            verified.push_back(VerifiedMaterialSurfaceTile{
                tile, artifact.value().artifact_digest, receipt.output_digest,
                receipt.receipt_digest, artifact.value().covered_texels});
        }
        if (std::find(consumed.begin(), consumed.end(), false) != consumed.end()) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "material/surface ID ledger contains an unexpected tile receipt"));
            return EXIT_FAILURE;
        }
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("material/surface ID tile inspection failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document || !production::validate_material_surface_id_source(
            base_recipe.value(), current_document.value())) {
        print_error(current_document ? core::Diagnostic(core::ErrorCode::stale_data,
            "material/surface ID project changed during inspection")
            : current_document.error().with_context(
                "final project check after material/surface ID inspection"));
        return EXIT_FAILURE;
    }
    for (const VerifiedMaterialSurfaceTile& tile : verified) {
        std::cout << "verified kind=material-surface-id"
                  << " verification=artifact-source-receipt-readback"
                  << " platform_profile=\"" << platform_profile << '"'
                  << " tile=" << tile.tile.tile_u << ',' << tile.tile.tile_v
                  << " covered_texels=" << tile.covered_texels
                  << " artifact_digest=" << tile.artifact_digest.hex()
                  << " payload_digest=" << tile.payload_digest.hex()
                  << " receipt_digest=" << tile.receipt_digest.hex() << '\n';
    }
    std::cout << "verified_schedule kind=material-surface-id"
              << " tiles=" << verified.size()
              << " output=" << std::quoted(output_root.string()) << '\n';
    return EXIT_SUCCESS;
}

int bake_tangent_normal_map_tiles_cpu(char** argv) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto source_asset = parse_mesh_asset_id_argument(argv[3]);
    const auto target_asset = parse_mesh_asset_id_argument(argv[4]);
    const auto uv_set = parse_bake_u32_argument(argv[5], "UV set id");
    const auto width = parse_bake_u32_argument(argv[6], "texture width");
    const auto height = parse_bake_u32_argument(argv[7], "texture height");
    const auto half_extent = parse_bake_positive_double_argument(
        argv[8], "projection half extent");
    const std::string_view reject_misses_text(argv[9]);
    const std::filesystem::path output_root(argv[10]);
    std::optional<std::filesystem::path> cache_root;
    if (argv[11] != nullptr) cache_root.emplace(argv[11]);
    if (!source_asset || !target_asset || !uv_set || !width || !height ||
        !half_extent || (reject_misses_text != "0" && reject_misses_text != "1")) {
        const core::Diagnostic error = !source_asset ? source_asset.error()
            : !target_asset ? target_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !half_extent ? half_extent.error()
            : core::Diagnostic(core::ErrorCode::invalid_argument,
                "reject-misses must be 0 or 1");
        print_error(error);
        return EXIT_FAILURE;
    }
    if (output_root.empty() || output_root.filename().empty()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
            "bake output directory must name a new directory"));
        return EXIT_FAILURE;
    }
    bool cache_root_exists = false;
    if (cache_root) {
        if (cache_root->empty() || cache_root->filename().empty()) {
            print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
                "bake cache directory must name a directory"));
            return EXIT_FAILURE;
        }
        std::error_code absolute_error;
        const auto absolute_output = std::filesystem::absolute(
            output_root, absolute_error).lexically_normal();
        if (absolute_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "unable to resolve bake output directory"));
            return EXIT_FAILURE;
        }
        const auto absolute_cache = std::filesystem::absolute(
            *cache_root, absolute_error).lexically_normal();
        if (absolute_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "unable to resolve bake cache directory"));
            return EXIT_FAILURE;
        }
        if (paths_overlap(absolute_output, absolute_cache)) {
            print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
                "bake cache and output directories must not overlap"));
            return EXIT_FAILURE;
        }

        std::error_code parent_error;
        auto cache_parent = cache_root->parent_path();
        if (cache_parent.empty()) {
            cache_parent = std::filesystem::current_path(parent_error);
        }
        if (parent_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "unable to resolve bake cache parent directory"));
            return EXIT_FAILURE;
        }
        if (!std::filesystem::exists(cache_parent, parent_error) || parent_error ||
            !std::filesystem::is_directory(cache_parent, parent_error) || parent_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "bake cache parent directory is unavailable"));
            return EXIT_FAILURE;
        }
        std::error_code cache_status_error;
        const auto cache_status = std::filesystem::symlink_status(
            *cache_root, cache_status_error);
        if (cache_status_error != std::errc::no_such_file_or_directory &&
            cache_status_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "unable to inspect bake cache directory"));
            return EXIT_FAILURE;
        }
        cache_root_exists = !cache_status_error &&
            cache_status.type() != std::filesystem::file_type::not_found;
        if (cache_root_exists &&
            (std::filesystem::is_symlink(cache_status) ||
             !std::filesystem::is_directory(cache_status))) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "bake cache path must be a directory, not a symlink or file"));
            return EXIT_FAILURE;
        }
    }

    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto source = document.value().meshes().find(source_asset.value());
    const auto target = document.value().meshes().find(target_asset.value());
    if (source == document.value().meshes().end() ||
        target == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "normal bake source or target mesh does not exist in the project"));
        return EXIT_FAILURE;
    }

    const std::string source_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(source_asset.value());
    const std::string target_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(target_asset.value());
    const auto source_binding = production::bind_bake_source(source_identity, source->second);
    const auto target_binding = production::bind_bake_target(
        target_identity, target->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }

    production::BakeRecipe base_recipe;
    base_recipe.identity = "bake/tangent-normal/source/" +
        std::to_string(source_asset.value()) + "/target/" +
        std::to_string(target_asset.value()) + "/uv/" + std::to_string(uv_set.value());
    base_recipe.source = source_binding.value();
    base_recipe.target = target_binding.value();
    base_recipe.target_uv_set = uv_set.value();
    base_recipe.width = width.value();
    base_recipe.height = height.value();
    base_recipe.projection_half_extent = half_extent.value();
    base_recipe.reject_projection_misses = reject_misses_text == "1";
    if (auto result = base_recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe_digest = base_recipe.canonical_digest();
    if (!base_recipe_digest) {
        print_error(base_recipe_digest.error());
        return EXIT_FAILURE;
    }

    struct TileCacheTarget {
        production::BakeTileCoordinate tile;
        production::BakeTileDependencyKey dependencies;
        std::filesystem::path path;
        std::uintmax_t maximum_bytes = 0U;
    };
    std::vector<TileCacheTarget> cache_targets;
    std::vector<production::BakeTileArtifactCacheEntry> reusable_tiles;
    std::size_t cache_entries_skipped_for_memory = 0U;
    if (cache_root) {
        const auto target_tiles = production::enumerate_bake_tiles(
            target->second, uv_set.value());
        if (!target_tiles) {
            print_error(target_tiles.error());
            return EXIT_FAILURE;
        }
        const std::uint64_t tile_pixels =
            static_cast<std::uint64_t>(base_recipe.width) * base_recipe.height;
        if (tile_pixels == 0U || tile_pixels >
                production::kMaxBakeTileScheduleRgbaBytes / 4U) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "bake tile cache lookup exceeds the aggregate RGBA8 memory budget"));
            return EXIT_FAILURE;
        }
        const std::uint64_t tile_bytes = tile_pixels * 4U;
        if (target_tiles.value().size() >
                production::kMaxBakeTileScheduleRgbaBytes / tile_bytes) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "bake tile cache lookup exceeds the aggregate RGBA8 memory budget"));
            return EXIT_FAILURE;
        }
        const std::uint64_t schedule_rgba_bytes =
            static_cast<std::uint64_t>(target_tiles.value().size()) * tile_bytes;
        const std::uint64_t cache_parse_reserve_bytes =
            tile_bytes * 2U + 64U * 1024U;
        const std::uint64_t cache_reuse_budget =
            schedule_rgba_bytes <= production::kMaxBakeTileScheduleRgbaBytes -
                    cache_parse_reserve_bytes
                ? production::kMaxBakeTileScheduleRgbaBytes -
                    schedule_rgba_bytes - cache_parse_reserve_bytes
                : 0U;
        std::uint64_t reusable_cache_bytes = 0U;

        cache_targets.reserve(target_tiles.value().size());
        reusable_tiles.reserve(target_tiles.value().size());
        for (const production::BakeTileCoordinate tile : target_tiles.value()) {
            production::BakeRecipe tile_recipe = base_recipe;
            tile_recipe.tile_u = tile.tile_u;
            tile_recipe.tile_v = tile.tile_v;
            tile_recipe.identity = base_recipe.identity + "/tile/" +
                std::to_string(tile.tile_u) + "/" + std::to_string(tile.tile_v);
            const auto dependencies = production::make_bake_tile_dependency_key(
                tile_recipe, source->second, target->second,
                production::BakeNormalSpace::tangent);
            if (!dependencies) {
                print_error(dependencies.error().with_context(
                    "building cache key for UDIM tile " +
                    std::to_string(tile.tile_u) + "," + std::to_string(tile.tile_v)));
                return EXIT_FAILURE;
            }
            const auto cache_path = *cache_root /
                (dependencies.value().dependency_digest.hex() +
                    ".carto-bake-tile-cache");
            const auto maximum_cache_entry_bytes = std::min<std::uint64_t>(
                tile_bytes + 64U * 1024U, kBakeTileCacheMaxBytes);
            cache_targets.push_back(TileCacheTarget{
                tile, dependencies.value(), cache_path,
                static_cast<std::uintmax_t>(maximum_cache_entry_bytes)});
            if (!cache_root_exists) continue;

            auto cached = read_bake_tile_cache_entry(
                cache_path, cache_targets.back().maximum_bytes);
            if (!cached) {
                print_error(cached.error().with_context(
                    "loading cache for UDIM tile " +
                    std::to_string(tile.tile_u) + "," + std::to_string(tile.tile_v)));
                return EXIT_FAILURE;
            }
            if (!cached.value()) continue;
            if (!cached.value()->dependencies.same_dependencies(dependencies.value())) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "bake tile cache key does not match its content-addressed path"));
                return EXIT_FAILURE;
            }
            if (tile_bytes > cache_reuse_budget - reusable_cache_bytes) {
                ++cache_entries_skipped_for_memory;
                continue;
            }
            reusable_cache_bytes += tile_bytes;
            reusable_tiles.push_back(std::move(*cached.value()));
        }
    }

    const auto started = std::chrono::steady_clock::now();
    const auto schedule = production::schedule_normal_map_tiles_cpu(
        base_recipe, production::BakeNormalSpace::tangent,
        source->second, target->second, reusable_tiles);
    reusable_tiles.clear();
    const auto finished = std::chrono::steady_clock::now();
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    if (schedule.value().entries.empty() ||
        schedule.value().entries.size() > production::kMaxBakeTileScheduleTiles) {
        print_error(core::Diagnostic(core::ErrorCode::validation_failed,
            "normal bake scheduler returned an empty or over-budget tile set"));
        return EXIT_FAILURE;
    }

    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document) {
        print_error(current_document.error().with_context(
            "reloading project before normal bake publication"));
        return EXIT_FAILURE;
    }
    if (current_document.value().source_namespace() !=
        document.value().source_namespace()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project source namespace changed while the normal bake was running"));
        return EXIT_FAILURE;
    }
    const auto current_source = current_document.value().meshes().find(source_asset.value());
    const auto current_target = current_document.value().meshes().find(target_asset.value());
    if (current_source == current_document.value().meshes().end() ||
        current_target == current_document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project source or target mesh disappeared while the normal bake was running"));
        return EXIT_FAILURE;
    }
    for (const auto& entry : schedule.value().entries) {
        if (entry.artifact.normal_space != production::BakeNormalSpace::tangent ||
            entry.tile.tile_u != entry.artifact.recipe.tile_u ||
            entry.tile.tile_v != entry.artifact.recipe.tile_v) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "normal bake schedule contains a mismatched tile artifact"));
            return EXIT_FAILURE;
        }
        if (auto result = production::validate_bake_sources(
                entry.artifact.recipe, current_source->second, current_target->second); !result) {
            print_error(result.error().with_context(
                "revalidating project meshes before normal bake publication"));
            return EXIT_FAILURE;
        }
    }

    std::error_code output_error;
    const auto parent = output_root.parent_path();
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, output_error) || output_error ||
         !std::filesystem::is_directory(parent, output_error) || output_error)) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "bake output parent directory is unavailable"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (std::filesystem::exists(output_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake output directory refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    std::filesystem::path staging_root = output_root;
    staging_root += ".pending-" + base_recipe_digest.value().hex().substr(0U, 16U);
    output_error.clear();
    if (std::filesystem::exists(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake staging directory already exists and requires inspection"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (!std::filesystem::create_directory(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "unable to create the new bake staging directory"));
        return EXIT_FAILURE;
    }

    const std::string platform_profile = "carto.cpu-reference.v1";
    try {
        assets::BlobStore blobs(staging_root / "blobs");
        production::ProductionArtifactStore artifact_store(blobs);
        const production::AdmissionPolicy policy;
        std::vector<assets::Sha256Digest> receipt_digests;
        receipt_digests.reserve(schedule.value().entries.size());
        std::string tile_list;
        for (const auto& entry : schedule.value().entries) {
            const auto payload = entry.artifact.serialize();
            const auto cook_key = production::bake_production_cook_key(
                entry.artifact.recipe, production::BakeNormalSpace::tangent,
                platform_profile);
            if (!payload || !cook_key) {
                print_error(!payload ? payload.error() : cook_key.error());
                return EXIT_FAILURE;
            }
            production::ProductionArtifactReceipt receipt;
            receipt.key = cook_key.value();
            receipt.status = production::ReceiptStatus::admitted;
            receipt.output_digest = assets::sha256(payload.value());
            receipt.output_bytes = payload.value().size();
            receipt.cost.cook_milliseconds = entry.compile_milliseconds;
            receipt.cost.disk_bytes = receipt.output_bytes;
            if (auto result = receipt.refresh_digest(); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = production::publish_normal_map(
                    artifact_store, receipt, entry.artifact,
                    current_source->second, current_target->second,
                    policy, platform_profile); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto reopened = production::read_normal_map(
                artifact_store, entry.artifact.recipe,
                production::BakeNormalSpace::tangent,
                current_source->second, current_target->second,
                policy, platform_profile);
            if (!reopened || reopened.value().artifact_digest !=
                    entry.artifact.artifact_digest) {
                print_error(reopened ? core::Diagnostic(core::ErrorCode::validation_failed,
                    "published normal tile differs from its compiled artifact")
                    : reopened.error());
                return EXIT_FAILURE;
            }
            receipt_digests.push_back(receipt.receipt_digest);
            if (!tile_list.empty()) tile_list += ';';
            tile_list += std::to_string(entry.tile.tile_u) + ',' +
                std::to_string(entry.tile.tile_v);
        }

        const std::string ledger_text = artifact_store.ledger().serialize();
        const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text);
        if (!ledger || ledger.value().size() != receipt_digests.size()) {
            print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "normal tile receipt ledger did not reopen with every scheduled tile")
                : ledger.error());
            return EXIT_FAILURE;
        }
        for (std::size_t index = 0U; index < receipt_digests.size(); ++index) {
            if (ledger.value().records()[index].receipt_digest != receipt_digests[index]) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "normal tile receipt ledger order or identity changed on reopen"));
                return EXIT_FAILURE;
            }
        }
        const auto manifest_write = write_new_text_atomically(
            staging_root / "receipts.carto-production-receipts", ledger_text,
            "normal tile receipt ledger");
        if (!manifest_write) {
            print_error(manifest_write.error());
            return EXIT_FAILURE;
        }
        const auto reopened_manifest = read_bounded_text(
            staging_root / "receipts.carto-production-receipts",
            production::ProductionReceiptLedger::max_serialized_bytes,
            "normal tile receipt ledger");
        if (!reopened_manifest) {
            print_error(reopened_manifest.error());
            return EXIT_FAILURE;
        }
        const auto verified_manifest = production::ProductionReceiptLedger::deserialize(
            reopened_manifest.value());
        if (!verified_manifest || verified_manifest.value().size() != receipt_digests.size()) {
            print_error(verified_manifest ? core::Diagnostic(core::ErrorCode::validation_failed,
                "normal tile receipt manifest did not retain every tile")
                : verified_manifest.error());
            return EXIT_FAILURE;
        }
        for (std::size_t index = 0U; index < receipt_digests.size(); ++index) {
            if (verified_manifest.value().records()[index].receipt_digest !=
                    receipt_digests[index]) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "normal tile receipt manifest failed read-back validation"));
                return EXIT_FAILURE;
            }
        }
        const auto publication_document = project::ProjectDocument::load(project_path);
        if (!publication_document || publication_document.value().source_namespace() !=
                document.value().source_namespace()) {
            print_error(publication_document ? core::Diagnostic(core::ErrorCode::stale_data,
                "project source namespace changed before multi-tile publication")
                : publication_document.error().with_context(
                    "reloading project before multi-tile publication"));
            return EXIT_FAILURE;
        }
        const auto publication_source = publication_document.value().meshes().find(
            source_asset.value());
        const auto publication_target = publication_document.value().meshes().find(
            target_asset.value());
        if (publication_source == publication_document.value().meshes().end() ||
            publication_target == publication_document.value().meshes().end()) {
            print_error(core::Diagnostic(core::ErrorCode::stale_data,
                "project source or target mesh disappeared before multi-tile publication"));
            return EXIT_FAILURE;
        }
        for (const auto& entry : schedule.value().entries) {
            if (auto result = production::validate_bake_sources(
                    entry.artifact.recipe, publication_source->second,
                    publication_target->second); !result) {
                print_error(result.error().with_context(
                    "final source check before multi-tile publication"));
                return EXIT_FAILURE;
            }
        }
        if (cache_root) {
            std::error_code cache_status_error;
            auto cache_status = std::filesystem::symlink_status(
                *cache_root, cache_status_error);
            const bool cache_missing =
                cache_status_error == std::errc::no_such_file_or_directory ||
                (!cache_status_error && cache_status.type() ==
                    std::filesystem::file_type::not_found);
            if (cache_status_error && !cache_missing) {
                print_error(core::Diagnostic(core::ErrorCode::io_error,
                    "unable to inspect bake cache directory before publication"));
                return EXIT_FAILURE;
            }
            if (cache_missing) {
                cache_status_error.clear();
                std::filesystem::create_directory(*cache_root, cache_status_error);
                if (cache_status_error) {
                    print_error(core::Diagnostic(core::ErrorCode::io_error,
                        "unable to create bake cache directory"));
                    return EXIT_FAILURE;
                }
                cache_status_error.clear();
                cache_status = std::filesystem::symlink_status(
                    *cache_root, cache_status_error);
            }
            if (cache_status_error || std::filesystem::is_symlink(cache_status) ||
                !std::filesystem::is_directory(cache_status)) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "bake cache path changed and is not a regular directory"));
                return EXIT_FAILURE;
            }

            const auto validate_cache_candidate = [&](
                const production::BakeTileArtifactCacheEntry& cached,
                const TileCacheTarget& cache_target,
                const production::NormalMapArtifact& expected_artifact) -> Result<void> {
                if (!cached.dependencies.same_dependencies(cache_target.dependencies)) {
                    return Result<void>::failure(core::Diagnostic(
                        core::ErrorCode::validation_failed,
                        "bake tile cache entry does not match its dependency key"));
                }
                const auto rebound = production::reuse_bake_tile_artifact(
                    cached, expected_artifact.recipe,
                    publication_source->second, publication_target->second);
                if (!rebound) return Result<void>::failure(rebound.error());
                if (rebound.value().artifact_digest != expected_artifact.artifact_digest) {
                    return Result<void>::failure(core::Diagnostic(
                        core::ErrorCode::validation_failed,
                        "bake tile cache entry differs from deterministic output"));
                }
                return Result<void>::success();
            };

            for (const auto& entry : schedule.value().entries) {
                if (entry.reused_from_cache) continue;
                const auto cache_target = std::find_if(
                    cache_targets.begin(), cache_targets.end(),
                    [&](const TileCacheTarget& candidate) {
                        return candidate.tile == entry.tile;
                    });
                if (cache_target == cache_targets.end()) {
                    print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                        "compiled normal tile has no cache dependency record"));
                    return EXIT_FAILURE;
                }
                const auto cache_entry = production::make_bake_tile_cache_entry(
                    entry.artifact, publication_source->second,
                    publication_target->second);
                if (!cache_entry) {
                    print_error(cache_entry.error().with_context(
                        "creating cache entry for UDIM tile " +
                        std::to_string(entry.tile.tile_u) + "," +
                        std::to_string(entry.tile.tile_v)));
                    return EXIT_FAILURE;
                }
                if (!cache_entry.value().dependencies.same_dependencies(
                        cache_target->dependencies)) {
                    print_error(core::Diagnostic(core::ErrorCode::stale_data,
                        "bake source bindings changed while creating a cache entry"));
                    return EXIT_FAILURE;
                }
                const auto serialized = cache_entry.value().serialize();
                if (!serialized) {
                    print_error(serialized.error());
                    return EXIT_FAILURE;
                }

                const auto existing = read_bake_tile_cache_entry(
                    cache_target->path, cache_target->maximum_bytes);
                if (!existing) {
                    print_error(existing.error());
                    return EXIT_FAILURE;
                }
                if (existing.value()) {
                    if (auto result = validate_cache_candidate(
                            *existing.value(), *cache_target, entry.artifact); !result) {
                        print_error(result.error());
                        return EXIT_FAILURE;
                    }
                    continue;
                }

                const auto written = write_new_bytes_atomically(
                    cache_target->path, serialized.value(),
                    "bake tile cache entry");
                const auto reopened = read_bake_tile_cache_entry(
                    cache_target->path, cache_target->maximum_bytes);
                if (!reopened || !reopened.value()) {
                    print_error(!reopened ? reopened.error() :
                        written ? core::Diagnostic(core::ErrorCode::io_error,
                            "bake tile cache entry disappeared after writing")
                        : written.error());
                    return EXIT_FAILURE;
                }
                if (auto result = validate_cache_candidate(
                        *reopened.value(), *cache_target, entry.artifact); !result) {
                    print_error(result.error());
                    return EXIT_FAILURE;
                }
            }
        }
        output_error.clear();
        std::filesystem::rename(staging_root, output_root, output_error);
        if (output_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "atomic bake output publication failed; inspect the staging directory"));
            return EXIT_FAILURE;
        }
        const double schedule_milliseconds =
            std::chrono::duration<double, std::milli>(finished - started).count();
        std::cout << "baked"
                  << " kind=tangent-normal-tiles"
                  << " evidence=carto.cpu-reference"
                  << " platform_profile=" << std::quoted(platform_profile)
                  << " source=" << std::quoted(source_identity)
                  << " target=" << std::quoted(target_identity)
                  << " uv_set=" << uv_set.value()
                  << " tile_count=" << schedule.value().entries.size()
                  << " compiled_tiles=" << schedule.value().compiled_tiles
                  << " reused_tiles=" << schedule.value().reused_tiles
                  << " cache_skipped_memory_tiles=" << cache_entries_skipped_for_memory
                  << " tiles=" << std::quoted(tile_list)
                  << " schedule_milliseconds=" << schedule_milliseconds
                  << " output=" << std::quoted(output_root.string()) << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("multi-tile normal bake publication failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int bake_tangent_normal_map_cpu(char** argv) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto source_asset = parse_mesh_asset_id_argument(argv[3]);
    const auto target_asset = parse_mesh_asset_id_argument(argv[4]);
    const auto uv_set = parse_bake_u32_argument(argv[5], "UV set id");
    const auto width = parse_bake_u32_argument(argv[6], "texture width");
    const auto height = parse_bake_u32_argument(argv[7], "texture height");
    const auto tile_u = parse_bake_u32_argument(argv[8], "tile U");
    const auto tile_v = parse_bake_u32_argument(argv[9], "tile V");
    const auto half_extent = parse_bake_positive_double_argument(
        argv[10], "projection half extent");
    const std::string_view reject_misses_text(argv[11]);
    const std::filesystem::path output_root(argv[12]);
    if (!source_asset || !target_asset || !uv_set || !width || !height ||
        !tile_u || !tile_v || !half_extent ||
        (reject_misses_text != "0" && reject_misses_text != "1")) {
        const core::Diagnostic error = !source_asset ? source_asset.error()
            : !target_asset ? target_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !tile_u ? tile_u.error()
            : !tile_v ? tile_v.error()
            : !half_extent ? half_extent.error()
            : core::Diagnostic(core::ErrorCode::invalid_argument,
                "reject-misses must be 0 or 1");
        print_error(error);
        return EXIT_FAILURE;
    }
    if (output_root.empty() || output_root.filename().empty()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
            "bake output directory must name a new directory"));
        return EXIT_FAILURE;
    }

    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto source = document.value().meshes().find(source_asset.value());
    const auto target = document.value().meshes().find(target_asset.value());
    if (source == document.value().meshes().end() ||
        target == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "normal bake source or target mesh does not exist in the project"));
        return EXIT_FAILURE;
    }

    const std::string source_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(source_asset.value());
    const std::string target_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(target_asset.value());
    const auto source_binding = production::bind_bake_source(source_identity, source->second);
    const auto target_binding = production::bind_bake_target(
        target_identity, target->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }

    production::BakeRecipe recipe;
    recipe.identity = "bake/tangent-normal/source/" +
        std::to_string(source_asset.value()) + "/target/" +
        std::to_string(target_asset.value()) + "/uv/" + std::to_string(uv_set.value()) +
        "/tile/" + std::to_string(tile_u.value()) + "/" + std::to_string(tile_v.value());
    recipe.source = source_binding.value();
    recipe.target = target_binding.value();
    recipe.target_uv_set = uv_set.value();
    recipe.width = width.value();
    recipe.height = height.value();
    recipe.tile_u = tile_u.value();
    recipe.tile_v = tile_v.value();
    recipe.projection_half_extent = half_extent.value();
    recipe.reject_projection_misses = reject_misses_text == "1";
    if (auto result = recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto recipe_digest = recipe.canonical_digest();
    if (!recipe_digest) {
        print_error(recipe_digest.error());
        return EXIT_FAILURE;
    }

    const std::string platform_profile = "carto.cpu-reference.v1";
    const auto started = std::chrono::steady_clock::now();
    const auto report = production::compile_tangent_normal_map_cpu(
        recipe, source->second, target->second);
    const auto finished = std::chrono::steady_clock::now();
    for (const auto& diagnostic : report.diagnostics) {
        std::cerr << "diagnostic code=" << diagnostic.code
                  << " message=" << std::quoted(diagnostic.message) << '\n';
    }
    if (!report.succeeded() || !report.artifact.has_value()) return EXIT_FAILURE;

    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document) {
        print_error(current_document.error().with_context(
            "reloading project before normal bake publication"));
        return EXIT_FAILURE;
    }
    if (current_document.value().source_namespace() !=
        document.value().source_namespace()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project source namespace changed while the normal bake was running"));
        return EXIT_FAILURE;
    }
    const auto current_source = current_document.value().meshes().find(source_asset.value());
    const auto current_target = current_document.value().meshes().find(target_asset.value());
    if (current_source == current_document.value().meshes().end() ||
        current_target == current_document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project source or target mesh disappeared while the normal bake was running"));
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_bake_sources(
            recipe, current_source->second, current_target->second); !result) {
        print_error(result.error().with_context(
            "revalidating project meshes before normal bake publication"));
        return EXIT_FAILURE;
    }

    const auto payload = report.artifact->serialize();
    const auto cook_key = production::bake_production_cook_key(
        recipe, production::BakeNormalSpace::tangent, platform_profile);
    if (!payload || !cook_key) {
        print_error(!payload ? payload.error() : cook_key.error());
        return EXIT_FAILURE;
    }
    production::ProductionArtifactReceipt receipt;
    receipt.key = cook_key.value();
    receipt.status = production::ReceiptStatus::admitted;
    receipt.output_digest = assets::sha256(payload.value());
    receipt.output_bytes = payload.value().size();
    receipt.cost.cook_milliseconds = std::chrono::duration<double, std::milli>(
        finished - started).count();
    receipt.cost.disk_bytes = receipt.output_bytes;
    if (auto result = receipt.refresh_digest(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }

    std::error_code output_error;
    const auto parent = output_root.parent_path();
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, output_error) || output_error ||
         !std::filesystem::is_directory(parent, output_error) || output_error)) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "bake output parent directory is unavailable"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (std::filesystem::exists(output_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake output directory refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    std::filesystem::path staging_root = output_root;
    staging_root += ".pending-" + recipe_digest.value().hex().substr(0U, 16U);
    output_error.clear();
    if (std::filesystem::exists(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake staging directory already exists and requires inspection"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (!std::filesystem::create_directory(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "unable to create the new bake staging directory"));
        return EXIT_FAILURE;
    }

    try {
        assets::BlobStore blobs(staging_root / "blobs");
        production::ProductionArtifactStore artifact_store(blobs);
        const production::AdmissionPolicy policy;
        if (auto result = production::publish_normal_map(
                artifact_store, receipt, *report.artifact, current_source->second,
                current_target->second, policy, platform_profile); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        const auto reopened = production::read_normal_map(
            artifact_store, recipe, production::BakeNormalSpace::tangent,
            current_source->second, current_target->second, policy, platform_profile);
        if (!reopened) {
            print_error(reopened.error());
            return EXIT_FAILURE;
        }
        if (reopened.value().artifact_digest != report.artifact->artifact_digest) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "published normal artifact does not match the compiled artifact"));
            return EXIT_FAILURE;
        }
        const std::string ledger_text = artifact_store.ledger().serialize();
        const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text);
        if (!ledger || ledger.value().size() != 1U) {
            print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "normal bake receipt ledger did not reopen with exactly one record")
                : ledger.error());
            return EXIT_FAILURE;
        }
        const auto manifest_write = write_new_text_atomically(
            staging_root / "receipts.carto-production-receipts", ledger_text,
            "normal bake receipt ledger");
        if (!manifest_write) {
            print_error(manifest_write.error());
            return EXIT_FAILURE;
        }
        const auto reopened_manifest = read_bounded_text(
            staging_root / "receipts.carto-production-receipts",
            production::ProductionReceiptLedger::max_serialized_bytes,
            "normal bake receipt ledger");
        if (!reopened_manifest) {
            print_error(reopened_manifest.error());
            return EXIT_FAILURE;
        }
        const auto verified_manifest = production::ProductionReceiptLedger::deserialize(
            reopened_manifest.value());
        if (!verified_manifest || verified_manifest.value().size() != 1U ||
            verified_manifest.value().records().front().receipt_digest !=
                receipt.receipt_digest) {
            print_error(verified_manifest ? core::Diagnostic(
                core::ErrorCode::validation_failed,
                "normal bake receipt manifest failed read-back validation")
                : verified_manifest.error());
            return EXIT_FAILURE;
        }
        output_error.clear();
        std::filesystem::rename(staging_root, output_root, output_error);
        if (output_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "atomic bake output publication failed; inspect the staging directory"));
            return EXIT_FAILURE;
        }
        std::cout << "baked"
                  << " kind=tangent-normal"
                  << " evidence=carto.cpu-reference"
                  << " source=" << std::quoted(recipe.source.identity)
                  << " source_revision=" << recipe.source.revision.value()
                  << " source_digest=" << recipe.source.content_digest.hex()
                  << " target=" << std::quoted(recipe.target.identity)
                  << " target_revision=" << recipe.target.revision.value()
                  << " target_digest=" << recipe.target.content_digest.hex()
                  << " uv_set=" << recipe.target_uv_set
                  << " tile=" << recipe.tile_u << ',' << recipe.tile_v
                  << " covered_texels=" << report.artifact->covered_texels
                  << " projected_texels=" << report.artifact->projected_texels
                  << " projection_misses=" << report.artifact->projection_misses
                  << " platform_profile=" << std::quoted(platform_profile)
                  << " artifact_digest=" << report.artifact->artifact_digest.hex()
                  << " payload_digest=" << receipt.output_digest.hex()
                  << " receipt_digest=" << receipt.receipt_digest.hex()
                  << " output=" << std::quoted(output_root.string()) << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("normal bake publication failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int inspect_tangent_normal_map(
    const std::filesystem::path& project_path,
    std::string_view source_id_text,
    std::string_view target_id_text,
    const std::filesystem::path& output_root) {
    using namespace carto;
    const auto source_asset = parse_mesh_asset_id_argument(source_id_text);
    if (!source_asset) {
        print_error(source_asset.error());
        return EXIT_FAILURE;
    }
    const auto target_asset = parse_mesh_asset_id_argument(target_id_text);
    if (!target_asset) {
        print_error(target_asset.error());
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto source = document.value().meshes().find(source_asset.value());
    const auto target = document.value().meshes().find(target_asset.value());
    if (source == document.value().meshes().end() ||
        target == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "normal bake source or target mesh does not exist in the project"));
        return EXIT_FAILURE;
    }
    const auto ledger_text = read_bounded_text(
        output_root / "receipts.carto-production-receipts",
        production::ProductionReceiptLedger::max_serialized_bytes,
        "normal bake receipt ledger");
    if (!ledger_text) {
        print_error(ledger_text.error());
        return EXIT_FAILURE;
    }
    const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text.value());
    if (!ledger || ledger.value().size() != 1U) {
        print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
            "normal bake receipt ledger must contain exactly one record") : ledger.error());
        return EXIT_FAILURE;
    }
    const production::ProductionArtifactReceipt& receipt = ledger.value().records().front();
    const bool d3d12_profile = receipt.key.platform_profile.rfind(
        "carto.d3d12.", 0U) == 0U;
    if (receipt.status != production::ReceiptStatus::admitted ||
        receipt.key.kind != production::ArtifactKind::baked_texture ||
        receipt.key.algorithm != production::kBakeNormalAlgorithm ||
        (!d3d12_profile && receipt.key.platform_profile != "carto.cpu-reference.v1")) {
        print_error(core::Diagnostic(core::ErrorCode::validation_failed,
            "receipt ledger does not contain one admitted CPU or D3D12 tangent-normal artifact"));
        return EXIT_FAILURE;
    }

    try {
        assets::BlobStore blobs(output_root / "blobs");
        const auto payload = blobs.read(receipt.output_digest);
        if (!payload || payload.value().size() != receipt.output_bytes ||
            assets::sha256(payload.value()) != receipt.output_digest) {
            print_error(payload ? core::Diagnostic(core::ErrorCode::validation_failed,
                "normal bake payload disagrees with its production receipt")
                : payload.error());
            return EXIT_FAILURE;
        }
        const auto artifact = production::NormalMapArtifact::deserialize(payload.value());
        if (!artifact) {
            print_error(artifact.error());
            return EXIT_FAILURE;
        }
        const std::string expected_source = document.value().source_namespace() +
            "/mesh/" + std::to_string(source_asset.value());
        const std::string expected_target = document.value().source_namespace() +
            "/mesh/" + std::to_string(target_asset.value());
        if (artifact.value().normal_space != production::BakeNormalSpace::tangent ||
            artifact.value().recipe.source.identity != expected_source ||
            artifact.value().recipe.target.identity != expected_target) {
            print_error(core::Diagnostic(core::ErrorCode::stale_data,
                "normal bake source or target identity differs from the current project"));
            return EXIT_FAILURE;
        }
        if (auto result = production::validate_bake_sources(
                artifact.value().recipe, source->second, target->second); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        const auto expected_key = production::bake_production_cook_key(
            artifact.value().recipe, production::BakeNormalSpace::tangent,
            receipt.key.platform_profile);
        if (!expected_key || expected_key.value() != receipt.key) {
            print_error(expected_key ? core::Diagnostic(core::ErrorCode::stale_data,
                "normal bake receipt key differs from its current source or recipe")
                : expected_key.error());
            return EXIT_FAILURE;
        }
        std::cout << "verified"
                  << " kind=tangent-normal"
                  << " verification=artifact-source-receipt-readback"
                  << " platform_profile=" << std::quoted(receipt.key.platform_profile)
                  << " source=" << std::quoted(receipt.key.source.identity)
                  << " source_revision=" << receipt.key.source.revision.value()
                  << " source_digest=" << receipt.key.source.content_digest.hex()
                  << " target=" << std::quoted(artifact.value().recipe.target.identity)
                  << " target_revision=" << artifact.value().recipe.target.revision.value()
                  << " target_digest=" << artifact.value().recipe.target.content_digest.hex()
                  << " uv_set=" << artifact.value().recipe.target_uv_set
                  << " covered_texels=" << artifact.value().covered_texels
                  << " projected_texels=" << artifact.value().projected_texels
                  << " artifact_digest=" << artifact.value().artifact_digest.hex()
                  << " payload_digest=" << receipt.output_digest.hex()
                  << " receipt_digest=" << receipt.receipt_digest.hex() << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("normal bake verification failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int inspect_normal_map_tiles(
    const std::filesystem::path& project_path,
    std::string_view source_id_text,
    std::string_view target_id_text,
    const std::filesystem::path& output_root,
    bool d3d12_backend = false,
    carto::production::BakeNormalSpace normal_space = carto::production::BakeNormalSpace::tangent) {
    using namespace carto;
    const bool object_space = normal_space == production::BakeNormalSpace::object;
    const std::string_view map_kind = object_space ? "object-normal" : "tangent-normal";
    const std::string_view algorithm = object_space
        ? production::kBakeObjectNormalAlgorithm : production::kBakeNormalAlgorithm;
    const auto source_asset = parse_mesh_asset_id_argument(source_id_text);
    const auto target_asset = parse_mesh_asset_id_argument(target_id_text);
    if (!source_asset || !target_asset) {
        print_error(!source_asset ? source_asset.error() : target_asset.error());
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto source = document.value().meshes().find(source_asset.value());
    const auto target = document.value().meshes().find(target_asset.value());
    if (source == document.value().meshes().end() ||
        target == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "normal bake source or target mesh does not exist in the project"));
        return EXIT_FAILURE;
    }
    if (auto result = require_nonsymlink_directory(
            output_root, "normal tile output"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto manifest_path = output_root / "receipts.carto-production-receipts";
    if (auto result = require_nonsymlink_regular_file(
            manifest_path, "normal tile receipt manifest"); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto ledger_text = read_bounded_text(
        manifest_path,
        production::ProductionReceiptLedger::max_serialized_bytes,
        "normal tile receipt ledger");
    if (!ledger_text) {
        print_error(ledger_text.error());
        return EXIT_FAILURE;
    }
    const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text.value());
    if (!ledger || ledger.value().size() == 0U ||
        ledger.value().size() > production::kMaxBakeTileScheduleTiles) {
        print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
            "normal tile receipt ledger is empty or exceeds the supported tile count")
            : ledger.error());
        return EXIT_FAILURE;
    }

    const std::string expected_source = document.value().source_namespace() +
        "/mesh/" + std::to_string(source_asset.value());
    const std::string expected_target = document.value().source_namespace() +
        "/mesh/" + std::to_string(target_asset.value());
    std::string tile_list;
    std::optional<std::string> schedule_platform_profile;
    std::uint64_t covered_texels = 0U;
    std::uint64_t projected_texels = 0U;
    try {
        const auto blob_root = output_root / "blobs";
        if (auto result = require_nonsymlink_directory(
                blob_root, "normal tile blob store"); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        assets::BlobStore blobs(blob_root);
        std::optional<production::BakeRecipe> baseline_recipe;
        std::vector<production::BakeTileCoordinate> expected_tiles;
        for (std::size_t index = 0U; index < ledger.value().records().size(); ++index) {
            const production::ProductionArtifactReceipt& receipt =
                ledger.value().records()[index];
            const bool expected_platform = d3d12_backend
                ? receipt.key.platform_profile.rfind("carto.d3d12.", 0U) == 0U
                : receipt.key.platform_profile == "carto.cpu-reference.v1";
            if (receipt.status != production::ReceiptStatus::admitted ||
                receipt.key.kind != production::ArtifactKind::baked_texture ||
                receipt.key.algorithm != algorithm ||
                !expected_platform) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "normal tile ledger contains a receipt for the wrong backend or map"));
                return EXIT_FAILURE;
            }
            if (!schedule_platform_profile.has_value()) {
                schedule_platform_profile = receipt.key.platform_profile;
            } else if (*schedule_platform_profile != receipt.key.platform_profile) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "normal tile ledger mixes platform profiles"));
                return EXIT_FAILURE;
            }
            const auto blob_path = blobs.path_for(receipt.output_digest);
            if (auto result = require_nonsymlink_regular_file(
                    blob_path, "normal tile payload"); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto payload = blobs.read(receipt.output_digest);
            if (!payload || payload.value().size() != receipt.output_bytes ||
                assets::sha256(payload.value()) != receipt.output_digest) {
                print_error(payload ? core::Diagnostic(core::ErrorCode::validation_failed,
                    "normal tile payload disagrees with its production receipt")
                    : payload.error());
                return EXIT_FAILURE;
            }
            const auto artifact = production::NormalMapArtifact::deserialize(payload.value());
            if (!artifact) {
                print_error(artifact.error());
                return EXIT_FAILURE;
            }
            const auto& recipe = artifact.value().recipe;
            if (artifact.value().normal_space != normal_space ||
                recipe.source.identity != expected_source ||
                recipe.target.identity != expected_target) {
                print_error(core::Diagnostic(core::ErrorCode::stale_data,
                    "normal tile artifact source identity differs from the current project"));
                return EXIT_FAILURE;
            }
            if (auto result = production::validate_bake_sources(
                    recipe, source->second, target->second); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto expected_key = production::bake_production_cook_key(
                recipe, normal_space,
                receipt.key.platform_profile);
            if (!expected_key || expected_key.value() != receipt.key) {
                print_error(expected_key ? core::Diagnostic(core::ErrorCode::stale_data,
                    "normal tile receipt key differs from its current source or recipe")
                    : expected_key.error());
                return EXIT_FAILURE;
            }

            if (!baseline_recipe.has_value()) {
                baseline_recipe = recipe;
                const auto tiles = production::enumerate_bake_tiles(
                    target->second, recipe.target_uv_set);
                if (!tiles) {
                    print_error(tiles.error());
                    return EXIT_FAILURE;
                }
                expected_tiles = tiles.value();
                if (expected_tiles.size() != ledger.value().size()) {
                    print_error(core::Diagnostic(core::ErrorCode::stale_data,
                        "normal tile receipt count differs from the current target UV tiles"));
                    return EXIT_FAILURE;
                }
            }
            const auto& baseline = *baseline_recipe;
            if (recipe.source != baseline.source || recipe.target != baseline.target ||
                recipe.target_uv_set != baseline.target_uv_set ||
                recipe.width != baseline.width || recipe.height != baseline.height ||
                recipe.normal_convention != baseline.normal_convention ||
                recipe.backface_policy != baseline.backface_policy ||
                recipe.projection_half_extent != baseline.projection_half_extent ||
                recipe.reject_projection_misses != baseline.reject_projection_misses ||
                index >= expected_tiles.size() ||
                recipe.tile_u != expected_tiles[index].tile_u ||
                recipe.tile_v != expected_tiles[index].tile_v) {
                print_error(core::Diagnostic(core::ErrorCode::stale_data,
                    "normal tile ledger is incomplete, out of order, or mixes recipes"));
                return EXIT_FAILURE;
            }
            const std::string expected_identity =
                "bake/" + std::string(map_kind) + "/source/" + std::to_string(source_asset.value()) +
                "/target/" + std::to_string(target_asset.value()) + "/uv/" +
                std::to_string(recipe.target_uv_set) + "/tile/" +
                std::to_string(expected_tiles[index].tile_u) + "/" +
                std::to_string(expected_tiles[index].tile_v);
            if (recipe.identity != expected_identity) {
                print_error(core::Diagnostic(core::ErrorCode::stale_data,
                    "normal tile recipe identity is not canonical for its target tile"));
                return EXIT_FAILURE;
            }
            if (!tile_list.empty()) tile_list += ';';
            tile_list += std::to_string(recipe.tile_u) + ',' +
                std::to_string(recipe.tile_v);
            covered_texels += artifact.value().covered_texels;
            projected_texels += artifact.value().projected_texels;
        }
        std::cout << "verified"
                  << " kind=" << map_kind << "-tiles"
                  << " verification=artifact-source-receipt-readback"
                  << " source=" << std::quoted(expected_source)
                  << " target=" << std::quoted(expected_target)
                  << " uv_set=" << baseline_recipe->target_uv_set
                  << " tile_count=" << ledger.value().size()
                  << " tiles=" << std::quoted(tile_list)
                  << " platform_profile=" << std::quoted(*schedule_platform_profile)
                  << " covered_texels=" << covered_texels
                  << " projected_texels=" << projected_texels
                  << " receipt_count=" << ledger.value().size() << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("normal tile verification failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

#if CARTO_CLI_HAS_D3D12_BAKE
template <typename Schedule, typename BaseRecipe, typename ArtifactFor,
    typename ReportFor, typename ProfileFor, typename KeyForRecipe,
    typename PublishArtifact, typename ReadArtifact, typename ValidateArtifact>
int publish_d3d12_tile_schedule(
    const std::filesystem::path& project_path,
    const carto::project::ProjectDocument& original_document,
    std::uint64_t source_asset,
    std::uint64_t target_asset,
    const BaseRecipe& base_recipe,
    const Schedule& schedule,
    const std::filesystem::path& output_root,
    std::string_view map_name,
    ArtifactFor&& artifact_for,
    ReportFor&& report_for,
    ProfileFor&& profile_for,
    KeyForRecipe&& key_for_recipe,
    PublishArtifact&& publish_artifact,
    ReadArtifact&& read_artifact,
    ValidateArtifact&& validate_artifact) {
    using namespace carto;
    if (schedule.entries.empty()) {
        print_error(core::Diagnostic(core::ErrorCode::validation_failed,
            std::string(map_name) + " D3D12 tile schedule is empty"));
        return EXIT_FAILURE;
    }
    for (const auto& entry : schedule.entries) {
        const auto& tile_report = report_for(entry);
        const auto timing = d3d12::measure_bake_dispatch_time(d3d12::bake_projection_reports(tile_report));
        if (!timing) {
            print_error(timing.error());
            return EXIT_FAILURE;
        }
    }
    if (output_root.empty() || output_root.filename().empty()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
            "bake output directory must name a new directory"));
        return EXIT_FAILURE;
    }
    const auto initial_source = original_document.meshes().find(source_asset);
    const auto initial_target = original_document.meshes().find(target_asset);
    if (initial_source == original_document.meshes().end() ||
        initial_target == original_document.meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "D3D12 bake source or target disappeared before publication"));
        return EXIT_FAILURE;
    }
    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document || current_document.value().source_namespace() !=
            original_document.source_namespace()) {
        print_error(current_document ? core::Diagnostic(core::ErrorCode::stale_data,
            "project source namespace changed while the D3D12 tile schedule was running")
            : current_document.error().with_context(
                "reloading project before D3D12 tile publication"));
        return EXIT_FAILURE;
    }
    const auto current_source = current_document.value().meshes().find(source_asset);
    const auto current_target = current_document.value().meshes().find(target_asset);
    if (current_source == current_document.value().meshes().end() ||
        current_target == current_document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "D3D12 bake source or target disappeared while the schedule was running"));
        return EXIT_FAILURE;
    }
    if (auto result = validate_artifact(
            base_recipe, current_source->second, current_target->second); !result) {
        print_error(result.error().with_context(
            "revalidating project meshes before D3D12 tile publication"));
        return EXIT_FAILURE;
    }

    std::error_code output_error;
    const auto parent = output_root.parent_path();
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, output_error) || output_error ||
         !std::filesystem::is_directory(parent, output_error) || output_error)) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "bake output parent directory is unavailable"));
        return EXIT_FAILURE;
    }
    const auto output_entry = path_entry_exists_no_follow(
        output_root, std::string(map_name) + " D3D12 tile output");
    if (!output_entry) {
        print_error(output_entry.error());
        return EXIT_FAILURE;
    }
    if (output_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake output directory refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    const auto recipe_digest = base_recipe.canonical_digest();
    if (!recipe_digest) {
        print_error(recipe_digest.error());
        return EXIT_FAILURE;
    }
    std::filesystem::path staging_root = output_root;
    staging_root += ".pending-" + recipe_digest.value().hex().substr(0U, 16U);
    const auto staging_entry = path_entry_exists_no_follow(
        staging_root, std::string(map_name) + " D3D12 tile staging directory");
    if (!staging_entry) {
        print_error(staging_entry.error());
        return EXIT_FAILURE;
    }
    if (staging_entry.value()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "D3D12 bake staging directory already exists and requires inspection"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (!std::filesystem::create_directory(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "unable to create the new D3D12 bake staging directory"));
        return EXIT_FAILURE;
    }

    try {
        assets::BlobStore blobs(staging_root / "blobs");
        production::ProductionArtifactStore artifact_store(blobs);
        const production::AdmissionPolicy policy;
        std::vector<assets::Sha256Digest> receipt_digests;
        receipt_digests.reserve(schedule.entries.size());
        std::optional<std::string> platform_profile;
        for (const auto& entry : schedule.entries) {
            const auto& artifact = artifact_for(entry);
            const auto& tile_report = report_for(entry);
            const auto profile = profile_for(tile_report);
            if (!profile) {
                print_error(profile.error());
                return EXIT_FAILURE;
            }
            if (!platform_profile.has_value()) {
                platform_profile = profile.value();
            } else if (*platform_profile != profile.value()) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "D3D12 tile schedule contains mixed worker platform profiles"));
                return EXIT_FAILURE;
            }
            const auto payload = artifact.serialize();
            const auto cook_key = key_for_recipe(artifact.recipe, profile.value());
            if (!payload || !cook_key) {
                print_error(!payload ? payload.error() : cook_key.error());
                return EXIT_FAILURE;
            }
            production::ProductionArtifactReceipt receipt;
            receipt.key = cook_key.value();
            receipt.status = production::ReceiptStatus::admitted;
            receipt.output_digest = assets::sha256(payload.value());
            receipt.output_bytes = payload.value().size();
            receipt.quality.measured_error = 0.0;
            receipt.quality.importance = 1.0;
            receipt.quality.confidence = 1.0;
            receipt.cost.cook_milliseconds = entry.compile_milliseconds;
            const auto timing = d3d12::measure_bake_dispatch_time(d3d12::bake_projection_reports(tile_report));
            if (!timing) {
                print_error(timing.error());
                return EXIT_FAILURE;
            }
            receipt.cost.gpu_milliseconds = static_cast<double>(timing.value()) / 1'000'000.0;
            receipt.cost.disk_bytes = receipt.output_bytes;
            if (auto result = receipt.refresh_digest(); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            if (auto result = publish_artifact(
                    artifact_store, receipt, tile_report,
                    current_source->second, current_target->second,
                    policy, profile.value()); !result) {
                print_error(result.error());
                return EXIT_FAILURE;
            }
            const auto reopened = read_artifact(
                artifact_store, artifact.recipe, current_source->second,
                current_target->second, policy, profile.value());
            if (!reopened || reopened.value().artifact_digest != artifact.artifact_digest) {
                print_error(reopened ? core::Diagnostic(core::ErrorCode::validation_failed,
                    std::string(map_name) +
                        " D3D12 tile differs from its compiled artifact after read-back")
                    : reopened.error());
                return EXIT_FAILURE;
            }
            receipt_digests.push_back(receipt.receipt_digest);
        }

        const std::string ledger_text = artifact_store.ledger().serialize();
        const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text);
        if (!ledger || ledger.value().size() != receipt_digests.size()) {
            print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                std::string(map_name) + " D3D12 tile ledger lost a scheduled receipt")
                : ledger.error());
            return EXIT_FAILURE;
        }
        for (std::size_t index = 0U; index < receipt_digests.size(); ++index) {
            if (ledger.value().records()[index].receipt_digest != receipt_digests[index]) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "D3D12 tile ledger order or receipt identity changed on reopen"));
                return EXIT_FAILURE;
            }
        }
        const auto manifest_path = staging_root / "receipts.carto-production-receipts";
        const auto manifest_write = write_new_text_atomically(
            manifest_path, ledger_text, std::string(map_name) + " D3D12 tile ledger");
        if (!manifest_write) {
            print_error(manifest_write.error());
            return EXIT_FAILURE;
        }
        const auto reopened_manifest = read_bounded_text(
            manifest_path, production::ProductionReceiptLedger::max_serialized_bytes,
            std::string(map_name) + " D3D12 tile ledger");
        const auto manifest_ledger = reopened_manifest
            ? production::ProductionReceiptLedger::deserialize(reopened_manifest.value())
            : Result<production::ProductionReceiptLedger>::failure(reopened_manifest.error());
        if (!manifest_ledger || manifest_ledger.value().size() != receipt_digests.size()) {
            print_error(manifest_ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "D3D12 tile manifest failed exact-count read-back validation")
                : manifest_ledger.error());
            return EXIT_FAILURE;
        }
        for (std::size_t index = 0U; index < receipt_digests.size(); ++index) {
            if (manifest_ledger.value().records()[index].receipt_digest !=
                    receipt_digests[index]) {
                print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                    "D3D12 tile manifest failed receipt-order read-back validation"));
                return EXIT_FAILURE;
            }
        }

        const auto publication_document = project::ProjectDocument::load(project_path);
        if (!publication_document || publication_document.value().source_namespace() !=
                original_document.source_namespace()) {
            print_error(publication_document ? core::Diagnostic(core::ErrorCode::stale_data,
                "project source namespace changed before D3D12 tile publication")
                : publication_document.error().with_context(
                    "final project check before D3D12 tile publication"));
            return EXIT_FAILURE;
        }
        const auto publication_source = publication_document.value().meshes().find(source_asset);
        const auto publication_target = publication_document.value().meshes().find(target_asset);
        if (publication_source == publication_document.value().meshes().end() ||
            publication_target == publication_document.value().meshes().end()) {
            print_error(core::Diagnostic(core::ErrorCode::stale_data,
                "D3D12 bake source or target disappeared before final publication"));
            return EXIT_FAILURE;
        }
        for (const auto& entry : schedule.entries) {
            if (auto result = validate_artifact(
                    artifact_for(entry).recipe, publication_source->second,
                    publication_target->second); !result) {
                print_error(result.error().with_context(
                    "final source check before D3D12 tile publication"));
                return EXIT_FAILURE;
            }
        }
        output_error.clear();
        std::filesystem::rename(staging_root, output_root, output_error);
        if (output_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "atomic D3D12 bake publication failed; inspect the staging directory"));
            return EXIT_FAILURE;
        }
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string(map_name) + " D3D12 tile publication failed: " + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

template <typename Recipe, typename ScheduleTiles, typename CookKeyFor, typename PublishArtifact, typename ReadArtifact>
int bake_scalar_tiles_d3d12(
    const ScalarTileRequest& request,
    const carto::project::ProjectDocument& document,
    const Recipe& base_recipe,
    const std::filesystem::path& output_root, std::string_view map_kind,
    ScheduleTiles schedule_tiles, CookKeyFor cook_key_for, PublishArtifact publish_artifact, ReadArtifact read_artifact) {
    using namespace carto;
    const auto device = d3d12::D3D12Device::create();
    if (!device) {
        print_error(device.error().with_context(std::string(map_kind) + " D3D12 tile worker"));
        return EXIT_FAILURE;
    }
    const auto schedule = schedule_tiles(*device.value(), base_recipe,
        document.meshes().at(request.source_asset), document.meshes().at(request.target_asset), std::stop_token{});
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    const int published = publish_d3d12_tile_schedule(request.project_path, document,
        request.source_asset, request.target_asset, base_recipe, schedule.value(), output_root, map_kind,
        [](const auto& entry) -> const auto& { return *entry.bake.bake.artifact; },
        [](const auto& entry) -> const auto& { return entry.bake; },
        [](const auto& report) {
            return d3d12::d3d12_bake_platform_profile(d3d12::bake_projection_reports(report));
        },
        [cook_key_for](const auto& recipe, std::string_view profile) {
            return cook_key_for(recipe, std::string(profile));
        },
        [publish_artifact](auto& store, auto receipt, const auto& report, const auto& source, const auto& target,
            const auto& policy, std::string profile) {
            return publish_artifact(store, std::move(receipt), report,
                source, target, policy, std::move(profile), std::stop_token{});
        },
        [read_artifact](const auto& store, const auto& recipe, const auto& source, const auto& target,
            const auto& policy, std::string_view profile) {
            return read_artifact(store, recipe, source, target, policy, std::string(profile));
        },
        [](const auto& recipe, const auto& source, const auto& target) {
            return production::validate_bake_sources(recipe.binding, source, target);
        });
    if (published != EXIT_SUCCESS) return published;
    for (const auto& entry : schedule.value().entries) {
        std::cout << "baked kind=" << map_kind << " evidence=carto.d3d12.cpu-reference-parity"
                  << " tile=" << entry.tile.tile_u << ',' << entry.tile.tile_v
                  << " artifact_digest=" << entry.bake.bake.artifact->artifact_digest.hex() << '\n';
    }
    std::cout << "bake_schedule kind=" << map_kind << " backend=d3d12"
              << " tiles=" << schedule.value().entries.size()
              << " compile_milliseconds=" << schedule.value().compile_milliseconds
              << " output=" << std::quoted(output_root.string()) << '\n';
    return EXIT_SUCCESS;
}

int bake_height_displacement_tiles_d3d12(
    const ScalarTileRequest& request, const carto::project::ProjectDocument& document,
    const carto::production::HeightDisplacementRecipe& base_recipe, const std::filesystem::path& output_root) {
    using namespace carto;
    return bake_scalar_tiles_d3d12(request, document, base_recipe, output_root, "height-displacement",
        d3d12::schedule_height_displacement_tiles_d3d12, production::bake_height_displacement_cook_key,
        d3d12::publish_height_displacement_map_d3d12, production::read_height_displacement_map);
}

int bake_thickness_tiles_d3d12(
    const ScalarTileRequest& request, const carto::project::ProjectDocument& document,
    const carto::production::ThicknessRecipe& base_recipe, const std::filesystem::path& output_root) {
    using namespace carto;
    return bake_scalar_tiles_d3d12(request, document, base_recipe, output_root, "thickness",
        d3d12::schedule_thickness_tiles_d3d12, production::bake_thickness_cook_key,
        d3d12::publish_thickness_map_d3d12, production::read_thickness_map);
}

int bake_curvature_tiles_d3d12(
    const ScalarTileRequest& request, const carto::project::ProjectDocument& document,
    const carto::production::CurvatureRecipe& base_recipe, const std::filesystem::path& output_root) {
    using namespace carto;
    return bake_scalar_tiles_d3d12(request, document, base_recipe, output_root, "curvature",
        d3d12::schedule_curvature_tiles_d3d12, production::bake_curvature_cook_key,
        d3d12::publish_curvature_map_d3d12, production::read_curvature_map);
}

int bake_tangent_normal_map_d3d12(char** argv) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto source_asset = parse_mesh_asset_id_argument(argv[3]);
    const auto target_asset = parse_mesh_asset_id_argument(argv[4]);
    const auto uv_set = parse_bake_u32_argument(argv[5], "UV set id");
    const auto width = parse_bake_u32_argument(argv[6], "texture width");
    const auto height = parse_bake_u32_argument(argv[7], "texture height");
    const auto tile_u = parse_bake_u32_argument(argv[8], "tile U");
    const auto tile_v = parse_bake_u32_argument(argv[9], "tile V");
    const auto half_extent = parse_bake_positive_double_argument(
        argv[10], "projection half extent");
    const std::string_view reject_misses_text(argv[11]);
    const std::filesystem::path output_root(argv[12]);
    if (!source_asset || !target_asset || !uv_set || !width || !height ||
        !tile_u || !tile_v || !half_extent ||
        (reject_misses_text != "0" && reject_misses_text != "1")) {
        const core::Diagnostic error = !source_asset ? source_asset.error()
            : !target_asset ? target_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !tile_u ? tile_u.error()
            : !tile_v ? tile_v.error()
            : !half_extent ? half_extent.error()
            : core::Diagnostic(core::ErrorCode::invalid_argument,
                "reject-misses must be 0 or 1");
        print_error(error);
        return EXIT_FAILURE;
    }
    if (output_root.empty() || output_root.filename().empty()) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_argument,
            "bake output directory must name a new directory"));
        return EXIT_FAILURE;
    }

    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto source = document.value().meshes().find(source_asset.value());
    const auto target = document.value().meshes().find(target_asset.value());
    if (source == document.value().meshes().end() ||
        target == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "normal bake source or target mesh does not exist in the project"));
        return EXIT_FAILURE;
    }

    const std::string source_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(source_asset.value());
    const std::string target_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(target_asset.value());
    const auto source_binding = production::bind_bake_source(source_identity, source->second);
    const auto target_binding = production::bind_bake_target(
        target_identity, target->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }

    production::BakeRecipe recipe;
    recipe.identity = "bake/tangent-normal/source/" +
        std::to_string(source_asset.value()) + "/target/" +
        std::to_string(target_asset.value()) + "/uv/" + std::to_string(uv_set.value()) +
        "/tile/" + std::to_string(tile_u.value()) + "/" + std::to_string(tile_v.value());
    recipe.source = source_binding.value();
    recipe.target = target_binding.value();
    recipe.target_uv_set = uv_set.value();
    recipe.width = width.value();
    recipe.height = height.value();
    recipe.tile_u = tile_u.value();
    recipe.tile_v = tile_v.value();
    recipe.projection_half_extent = half_extent.value();
    recipe.reject_projection_misses = reject_misses_text == "1";
    if (auto result = recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto recipe_digest = recipe.canonical_digest();
    if (!recipe_digest) {
        print_error(recipe_digest.error());
        return EXIT_FAILURE;
    }

    const auto device_result = d3d12::D3D12Device::create();
    if (!device_result) {
        print_error(device_result.error().with_context("D3D12 bake worker"));
        return EXIT_FAILURE;
    }
    const auto started = std::chrono::steady_clock::now();
    const auto report = d3d12::compile_tangent_normal_map_d3d12(
        *device_result.value(), recipe, source->second, target->second);
    const auto finished = std::chrono::steady_clock::now();
    for (const auto& diagnostic : report.bake.diagnostics) {
        std::cerr << "diagnostic code=" << diagnostic.code
                  << " message=" << std::quoted(diagnostic.message) << '\n';
    }
    if (!report.succeeded() || !report.projection.has_value() ||
        !report.cpu_reference_artifact_digest.has_value()) return EXIT_FAILURE;

    const auto current_document = project::ProjectDocument::load(project_path);
    if (!current_document) {
        print_error(current_document.error().with_context(
            "reloading project before D3D12 bake publication"));
        return EXIT_FAILURE;
    }
    if (current_document.value().source_namespace() !=
        document.value().source_namespace()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project source namespace changed while the D3D12 bake was running"));
        return EXIT_FAILURE;
    }
    const auto current_source = current_document.value().meshes().find(source_asset.value());
    const auto current_target = current_document.value().meshes().find(target_asset.value());
    if (current_source == current_document.value().meshes().end() ||
        current_target == current_document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::stale_data,
            "project source or target mesh disappeared while the D3D12 bake was running"));
        return EXIT_FAILURE;
    }
    if (auto result = production::validate_bake_sources(
            recipe, current_source->second, current_target->second); !result) {
        print_error(result.error().with_context(
            "revalidating project meshes before D3D12 bake publication"));
        return EXIT_FAILURE;
    }

    const auto platform_profile_result = d3d12::d3d12_bake_platform_profile(
        *report.projection);
    if (!platform_profile_result) {
        print_error(platform_profile_result.error());
        return EXIT_FAILURE;
    }
    const std::string platform_profile = platform_profile_result.value();
    const auto payload = report.bake.artifact->serialize();
    const auto cook_key = production::bake_production_cook_key(
        recipe, production::BakeNormalSpace::tangent, platform_profile);
    if (!payload || !cook_key) {
        print_error(!payload ? payload.error() : cook_key.error());
        return EXIT_FAILURE;
    }
    production::ProductionArtifactReceipt receipt;
    receipt.key = cook_key.value();
    receipt.status = production::ReceiptStatus::admitted;
    receipt.output_digest = assets::sha256(payload.value());
    receipt.output_bytes = payload.value().size();
    receipt.quality.measured_error = 0.0;
    receipt.quality.importance = 1.0;
    receipt.quality.confidence = 1.0;
    receipt.cost.cook_milliseconds = std::chrono::duration<double, std::milli>(
        finished - started).count();
    if (!report.projection->gpu_dispatch_nanoseconds) {
        print_error(core::Diagnostic(core::ErrorCode::unsupported,
            "D3D12 receipt requires a measured compute-queue dispatch time"));
        return EXIT_FAILURE;
    }
    receipt.cost.gpu_milliseconds = static_cast<double>(
        *report.projection->gpu_dispatch_nanoseconds) / 1'000'000.0;
    receipt.cost.disk_bytes = receipt.output_bytes;
    if (auto result = receipt.refresh_digest(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }

    std::error_code output_error;
    const auto parent = output_root.parent_path();
    if (!parent.empty() &&
        (!std::filesystem::exists(parent, output_error) || output_error ||
         !std::filesystem::is_directory(parent, output_error) || output_error)) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "bake output parent directory is unavailable"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (std::filesystem::exists(output_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake output directory refuses to overwrite an existing path"));
        return EXIT_FAILURE;
    }
    std::filesystem::path staging_root = output_root;
    staging_root += ".pending-" + recipe_digest.value().hex().substr(0U, 16U);
    output_error.clear();
    if (std::filesystem::exists(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::invalid_state,
            "bake staging directory already exists and requires inspection"));
        return EXIT_FAILURE;
    }
    output_error.clear();
    if (!std::filesystem::create_directory(staging_root, output_error) || output_error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            "unable to create the new bake staging directory"));
        return EXIT_FAILURE;
    }

    try {
        assets::BlobStore blobs(staging_root / "blobs");
        production::ProductionArtifactStore artifact_store(blobs);
        const production::AdmissionPolicy policy;
        if (auto result = d3d12::publish_tangent_normal_map_d3d12(
                artifact_store, receipt, report, current_source->second,
                current_target->second,
                policy, platform_profile); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        const auto reopened = production::read_normal_map(
            artifact_store, recipe, production::BakeNormalSpace::tangent,
            current_source->second, current_target->second, policy, platform_profile);
        if (!reopened) {
            print_error(reopened.error());
            return EXIT_FAILURE;
        }
        if (reopened.value().artifact_digest != report.bake.artifact->artifact_digest) {
            print_error(core::Diagnostic(core::ErrorCode::validation_failed,
                "published D3D12 normal artifact does not match the compiled artifact"));
            return EXIT_FAILURE;
        }
        const std::string ledger_text = artifact_store.ledger().serialize();
        const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text);
        if (!ledger || ledger.value().size() != 1U) {
            print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
                "D3D12 bake receipt ledger did not reopen with exactly one record")
                : ledger.error());
            return EXIT_FAILURE;
        }
        const auto manifest_write = write_new_text_atomically(
            staging_root / "receipts.carto-production-receipts", ledger_text,
            "D3D12 bake receipt ledger");
        if (!manifest_write) {
            print_error(manifest_write.error());
            return EXIT_FAILURE;
        }
        const auto reopened_manifest = read_bounded_text(
            staging_root / "receipts.carto-production-receipts",
            production::ProductionReceiptLedger::max_serialized_bytes,
            "D3D12 bake receipt ledger");
        if (!reopened_manifest) {
            print_error(reopened_manifest.error());
            return EXIT_FAILURE;
        }
        const auto verified_manifest = production::ProductionReceiptLedger::deserialize(
            reopened_manifest.value());
        if (!verified_manifest || verified_manifest.value().size() != 1U ||
            verified_manifest.value().records().front().receipt_digest !=
                receipt.receipt_digest) {
            print_error(verified_manifest ? core::Diagnostic(
                core::ErrorCode::validation_failed,
                "D3D12 bake receipt manifest failed read-back validation")
                : verified_manifest.error());
            return EXIT_FAILURE;
        }
        output_error.clear();
        std::filesystem::rename(staging_root, output_root, output_error);
        if (output_error) {
            print_error(core::Diagnostic(core::ErrorCode::io_error,
                "atomic bake output publication failed; inspect the staging directory"));
            return EXIT_FAILURE;
        }
        std::cout << "baked"
                  << " kind=tangent-normal"
                  << " evidence=carto.d3d12.cpu-reference-parity"
                  << " source=" << std::quoted(recipe.source.identity)
                  << " source_revision=" << recipe.source.revision.value()
                  << " source_digest=" << recipe.source.content_digest.hex()
                  << " target=" << std::quoted(recipe.target.identity)
                  << " target_revision=" << recipe.target.revision.value()
                  << " target_digest=" << recipe.target.content_digest.hex()
                  << " uv_set=" << recipe.target_uv_set
                  << " tile=" << recipe.tile_u << ',' << recipe.tile_v
                  << " covered_texels=" << report.bake.artifact->covered_texels
                  << " projected_texels=" << report.bake.artifact->projected_texels
                  << " projection_misses=" << report.bake.artifact->projection_misses
                  << " cpu_reference_digest=" <<
                        report.cpu_reference_artifact_digest->hex()
                  << " gpu_adapter=" << std::quoted(report.projection->adapter_name)
                  << " gpu_adapter_id=" << std::quoted(report.projection->stable_adapter_id)
                  << " gpu_driver=" << std::quoted(report.projection->driver)
                  << " worker_wall_nanoseconds=" <<
                        report.projection->wall_time_nanoseconds
                  << " gpu_dispatch_nanoseconds=" <<
                        *report.projection->gpu_dispatch_nanoseconds
                  << " platform_profile=" << std::quoted(platform_profile)
                  << " artifact_digest=" << report.bake.artifact->artifact_digest.hex()
                  << " payload_digest=" << receipt.output_digest.hex()
                  << " receipt_digest=" << receipt.receipt_digest.hex()
                  << " output=" << std::quoted(output_root.string()) << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("D3D12 bake publication failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int inspect_tangent_normal_map_d3d12(
    const std::filesystem::path& project_path,
    std::string_view source_id_text,
    std::string_view target_id_text,
    const std::filesystem::path& output_root) {
    using namespace carto;
    const auto source_asset = parse_mesh_asset_id_argument(source_id_text);
    const auto target_asset = parse_mesh_asset_id_argument(target_id_text);
    if (!source_asset || !target_asset) {
        print_error(!source_asset ? source_asset.error() : target_asset.error());
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto source = document.value().meshes().find(source_asset.value());
    const auto target = document.value().meshes().find(target_asset.value());
    if (source == document.value().meshes().end() ||
        target == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "normal bake source or target mesh does not exist in the project"));
        return EXIT_FAILURE;
    }
    const auto ledger_text = read_bounded_text(
        output_root / "receipts.carto-production-receipts",
        production::ProductionReceiptLedger::max_serialized_bytes,
        "D3D12 bake receipt ledger");
    if (!ledger_text) {
        print_error(ledger_text.error());
        return EXIT_FAILURE;
    }
    const auto ledger = production::ProductionReceiptLedger::deserialize(ledger_text.value());
    if (!ledger || ledger.value().size() != 1U) {
        print_error(ledger ? core::Diagnostic(core::ErrorCode::validation_failed,
            "D3D12 bake receipt ledger must contain exactly one record") : ledger.error());
        return EXIT_FAILURE;
    }
    const production::ProductionArtifactReceipt& receipt = ledger.value().records().front();
    if (receipt.status != production::ReceiptStatus::admitted ||
        receipt.key.kind != production::ArtifactKind::baked_texture ||
        receipt.key.algorithm != production::kBakeNormalAlgorithm ||
        receipt.key.platform_profile.rfind("carto.d3d12.", 0U) != 0U) {
        print_error(core::Diagnostic(core::ErrorCode::validation_failed,
            "receipt ledger does not contain one admitted D3D12 tangent-normal artifact"));
        return EXIT_FAILURE;
    }

    try {
        assets::BlobStore blobs(output_root / "blobs");
        const auto payload = blobs.read(receipt.output_digest);
        if (!payload || payload.value().size() != receipt.output_bytes ||
            assets::sha256(payload.value()) != receipt.output_digest) {
            print_error(payload ? core::Diagnostic(core::ErrorCode::validation_failed,
                "D3D12 bake payload disagrees with its production receipt")
                : payload.error());
            return EXIT_FAILURE;
        }
        const auto artifact = production::NormalMapArtifact::deserialize(payload.value());
        if (!artifact) {
            print_error(artifact.error());
            return EXIT_FAILURE;
        }
        const std::string expected_source = document.value().source_namespace() +
            "/mesh/" + std::to_string(source_asset.value());
        const std::string expected_target = document.value().source_namespace() +
            "/mesh/" + std::to_string(target_asset.value());
        if (artifact.value().normal_space != production::BakeNormalSpace::tangent ||
            artifact.value().recipe.source.identity != expected_source ||
            artifact.value().recipe.target.identity != expected_target) {
            print_error(core::Diagnostic(core::ErrorCode::stale_data,
                "D3D12 bake source or target identity differs from the current project"));
            return EXIT_FAILURE;
        }
        if (auto result = production::validate_bake_sources(
                artifact.value().recipe, source->second, target->second); !result) {
            print_error(result.error());
            return EXIT_FAILURE;
        }
        const auto expected_key = production::bake_production_cook_key(
            artifact.value().recipe, production::BakeNormalSpace::tangent,
            receipt.key.platform_profile);
        if (!expected_key || expected_key.value() != receipt.key) {
            print_error(expected_key ? core::Diagnostic(core::ErrorCode::stale_data,
                "D3D12 bake receipt key differs from its current source or recipe")
                : expected_key.error());
            return EXIT_FAILURE;
        }
        std::cout << "verified"
                  << " kind=tangent-normal"
                  << " verification=artifact-source-receipt-readback"
                  << " source=" << std::quoted(receipt.key.source.identity)
                  << " source_revision=" << receipt.key.source.revision.value()
                  << " source_digest=" << receipt.key.source.content_digest.hex()
                  << " target=" << std::quoted(artifact.value().recipe.target.identity)
                  << " target_revision=" << artifact.value().recipe.target.revision.value()
                  << " target_digest=" << artifact.value().recipe.target.content_digest.hex()
                  << " uv_set=" << artifact.value().recipe.target_uv_set
                  << " covered_texels=" << artifact.value().covered_texels
                  << " projected_texels=" << artifact.value().projected_texels
                  << " artifact_digest=" << artifact.value().artifact_digest.hex()
                  << " platform_profile=" << std::quoted(receipt.key.platform_profile)
                  << " payload_digest=" << receipt.output_digest.hex()
                  << " receipt_digest=" << receipt.receipt_digest.hex() << '\n';
    } catch (const std::exception& error) {
        print_error(core::Diagnostic(core::ErrorCode::io_error,
            std::string("D3D12 bake verification failed: ") + error.what()));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int bake_normal_map_tiles_d3d12(char** argv, carto::production::BakeNormalSpace normal_space) {
    using namespace carto;
    const std::string_view map_kind = normal_space == production::BakeNormalSpace::object
        ? "object-normal" : "tangent-normal";
    const std::filesystem::path project_path(argv[2]);
    const auto source_asset = parse_mesh_asset_id_argument(argv[3]);
    const auto target_asset = parse_mesh_asset_id_argument(argv[4]);
    const auto uv_set = parse_bake_u32_argument(argv[5], "UV set id");
    const auto width = parse_bake_u32_argument(argv[6], "texture width");
    const auto height = parse_bake_u32_argument(argv[7], "texture height");
    const auto half_extent = parse_bake_positive_double_argument(
        argv[8], "projection half extent");
    const std::string_view reject_misses_text(argv[9]);
    const std::filesystem::path output_root(argv[10]);
    if (!source_asset || !target_asset || !uv_set || !width || !height ||
        !half_extent || (reject_misses_text != "0" && reject_misses_text != "1")) {
        const core::Diagnostic error = !source_asset ? source_asset.error()
            : !target_asset ? target_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !half_extent ? half_extent.error()
            : core::Diagnostic(core::ErrorCode::invalid_argument,
                "reject-misses must be 0 or 1");
        print_error(error);
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto source = document.value().meshes().find(source_asset.value());
    const auto target = document.value().meshes().find(target_asset.value());
    if (source == document.value().meshes().end() ||
        target == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "normal bake source or target mesh does not exist in the project"));
        return EXIT_FAILURE;
    }
    const std::string source_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(source_asset.value());
    const std::string target_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(target_asset.value());
    const auto source_binding = production::bind_bake_source(source_identity, source->second);
    const auto target_binding = production::bind_bake_target(
        target_identity, target->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }
    production::BakeRecipe base_recipe;
    base_recipe.identity = "bake/" + std::string(map_kind) + "/source/" +
        std::to_string(source_asset.value()) + "/target/" +
        std::to_string(target_asset.value()) + "/uv/" +
        std::to_string(uv_set.value());
    base_recipe.source = source_binding.value();
    base_recipe.target = target_binding.value();
    base_recipe.target_uv_set = uv_set.value();
    base_recipe.width = width.value();
    base_recipe.height = height.value();
    base_recipe.projection_half_extent = half_extent.value();
    base_recipe.reject_projection_misses = reject_misses_text == "1";
    if (auto result = base_recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto device = d3d12::D3D12Device::create();
    if (!device) {
        print_error(device.error().with_context("D3D12 normal-map tile worker"));
        return EXIT_FAILURE;
    }
    const auto started = std::chrono::steady_clock::now();
    const auto schedule = d3d12::schedule_normal_map_tiles_d3d12(
        *device.value(), base_recipe, source->second, target->second, normal_space);
    const auto finished = std::chrono::steady_clock::now();
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    const int publication = publish_d3d12_tile_schedule(
        project_path, document.value(), source_asset.value(), target_asset.value(),
        base_recipe, schedule.value(), output_root, map_kind,
        [](const d3d12::D3D12NormalMapTileScheduleEntry& entry)
            -> const production::NormalMapArtifact& {
            return *entry.bake.bake.artifact;
        },
        [](const d3d12::D3D12NormalMapTileScheduleEntry& entry)
            -> const d3d12::D3D12NormalMapBakeReport& { return entry.bake; },
        [](const d3d12::D3D12NormalMapBakeReport& report) -> Result<std::string> {
            if (!report.projection.has_value()) {
                return Result<std::string>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "D3D12 normal-map tile lacks projection worker provenance"));
            }
            return d3d12::d3d12_bake_platform_profile(*report.projection);
        },
        [normal_space](const production::BakeRecipe& recipe, std::string_view profile) {
            return production::bake_production_cook_key(
                recipe, normal_space, std::string(profile));
        },
        [normal_space](production::ProductionArtifactStore& store,
            production::ProductionArtifactReceipt receipt,
            const d3d12::D3D12NormalMapBakeReport& report,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy,
            std::string profile) {
            return d3d12::publish_normal_map_d3d12(
                store, std::move(receipt), report, current_source,
                current_target, policy, normal_space, std::move(profile));
        },
        [normal_space](production::ProductionArtifactStore& store,
            const production::BakeRecipe& recipe,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy,
            std::string_view profile) {
            return production::read_normal_map(
                store, recipe, normal_space,
                current_source, current_target, policy, std::string(profile));
        },
        [](const production::BakeRecipe& recipe,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target) {
            return production::validate_bake_sources(
                recipe, current_source, current_target);
        });
    if (publication != EXIT_SUCCESS) return publication;

    for (const auto& entry : schedule.value().entries) {
        const auto& artifact = *entry.bake.bake.artifact;
        const auto& worker = *entry.bake.projection;
        std::cout << "baked kind=" << map_kind
                  << " evidence=carto.d3d12.cpu-reference-parity"
                  << " source=" << std::quoted(source_identity)
                  << " target=" << std::quoted(target_identity)
                  << " uv_set=" << uv_set.value()
                  << " tile=" << entry.tile.tile_u << ',' << entry.tile.tile_v
                  << " artifact_digest=" << artifact.artifact_digest.hex()
                  << " adapter_id=" << std::quoted(worker.stable_adapter_id)
                  << " output=" << std::quoted(output_root.string()) << '\n';
    }
    std::cout << "bake_schedule kind=" << map_kind
              << " backend=d3d12"
              << " tiles=" << schedule.value().entries.size()
              << " compile_milliseconds=" << schedule.value().compile_milliseconds
              << " wall_milliseconds=" << std::chrono::duration<double, std::milli>(
                    finished - started).count()
              << " output=" << std::quoted(output_root.string()) << '\n';
    return EXIT_SUCCESS;
}

int bake_ambient_occlusion_tiles_d3d12(char** argv) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto mesh_asset = parse_mesh_asset_id_argument(argv[3]);
    const auto uv_set = parse_bake_u32_argument(argv[4], "UV set id");
    const auto width = parse_bake_u32_argument(argv[5], "texture width");
    const auto height = parse_bake_u32_argument(argv[6], "texture height");
    const auto sample_count = parse_bake_u32_argument(argv[7], "AO sample count");
    const auto max_distance = parse_bake_positive_double_argument(
        argv[8], "AO maximum distance");
    const auto seed = parse_bake_u64_argument(argv[9], "AO seed");
    const std::filesystem::path output_root(argv[10]);
    if (!mesh_asset || !uv_set || !width || !height || !sample_count ||
        !max_distance || !seed) {
        const core::Diagnostic error = !mesh_asset ? mesh_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !sample_count ? sample_count.error()
            : !max_distance ? max_distance.error()
            : seed.error();
        print_error(error);
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto mesh = document.value().meshes().find(mesh_asset.value());
    if (mesh == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "AO bake mesh asset does not exist in the project"));
        return EXIT_FAILURE;
    }
    const std::string mesh_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(mesh_asset.value());
    const auto source_binding = production::bind_bake_source(mesh_identity, mesh->second);
    const auto target_binding = production::bind_bake_target(
        mesh_identity, mesh->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }
    const production::AmbientOcclusionRecipe base_recipe =
        make_ambient_occlusion_tile_base_recipe(
            source_binding.value(), target_binding.value(), uv_set.value(),
            width.value(), height.value(), sample_count.value(),
            max_distance.value(), seed.value(), mesh_asset.value());
    if (auto result = base_recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto device = d3d12::D3D12Device::create();
    if (!device) {
        print_error(device.error().with_context("D3D12 AO tile worker"));
        return EXIT_FAILURE;
    }
    const auto started = std::chrono::steady_clock::now();
    const auto schedule = d3d12::schedule_ambient_occlusion_tiles_d3d12(
        *device.value(), base_recipe, mesh->second, mesh->second);
    const auto finished = std::chrono::steady_clock::now();
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    const int publication = publish_d3d12_tile_schedule(
        project_path, document.value(), mesh_asset.value(), mesh_asset.value(),
        base_recipe, schedule.value(), output_root, "ambient-occlusion",
        [](const d3d12::D3D12AmbientOcclusionTileScheduleEntry& entry)
            -> const production::AmbientOcclusionMapArtifact& {
            return *entry.bake.bake.artifact;
        },
        [](const d3d12::D3D12AmbientOcclusionTileScheduleEntry& entry)
            -> const d3d12::D3D12AmbientOcclusionBakeReport& { return entry.bake; },
        [](const d3d12::D3D12AmbientOcclusionBakeReport& report)
            -> Result<std::string> {
            if (!report.projection.has_value()) {
                return Result<std::string>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "D3D12 AO tile lacks projection worker provenance"));
            }
            return d3d12::d3d12_bake_platform_profile(*report.projection);
        },
        [](const production::AmbientOcclusionRecipe& recipe,
            std::string_view profile) {
            return production::bake_ambient_occlusion_cook_key(recipe, std::string(profile));
        },
        [](production::ProductionArtifactStore& store,
            production::ProductionArtifactReceipt receipt,
            const d3d12::D3D12AmbientOcclusionBakeReport& report,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy,
            std::string profile) {
            return d3d12::publish_ambient_occlusion_map_d3d12(
                store, std::move(receipt), report, current_source,
                current_target, policy, std::move(profile));
        },
        [](production::ProductionArtifactStore& store,
            const production::AmbientOcclusionRecipe& recipe,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy,
            std::string_view profile) {
            return production::read_ambient_occlusion_map(
                store, recipe, current_source, current_target, policy, std::string(profile));
        },
        [](const production::AmbientOcclusionRecipe& recipe,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target) {
            return production::validate_bake_sources(
                recipe.binding, current_source, current_target);
        });
    if (publication != EXIT_SUCCESS) return publication;

    for (const auto& entry : schedule.value().entries) {
        const auto& artifact = *entry.bake.bake.artifact;
        const auto& worker = *entry.bake.projection;
        std::cout << "baked kind=ambient-occlusion"
                  << " evidence=carto.d3d12.cpu-reference-parity"
                  << " source=" << std::quoted(mesh_identity)
                  << " uv_set=" << uv_set.value()
                  << " tile=" << entry.tile.tile_u << ',' << entry.tile.tile_v
                  << " covered_texels=" << artifact.covered_texels
                  << " rays_cast=" << artifact.rays_cast
                  << " artifact_digest=" << artifact.artifact_digest.hex()
                  << " adapter_id=" << std::quoted(worker.stable_adapter_id)
                  << " output=" << std::quoted(output_root.string()) << '\n';
    }
    std::cout << "bake_schedule kind=ambient-occlusion"
              << " backend=d3d12"
              << " tiles=" << schedule.value().entries.size()
              << " covered_texels=" << schedule.value().covered_texels
              << " rays_cast=" << schedule.value().rays_cast
              << " compile_milliseconds=" << schedule.value().compile_milliseconds
              << " wall_milliseconds=" << std::chrono::duration<double, std::milli>(
                    finished - started).count()
              << " output=" << std::quoted(output_root.string()) << '\n';
    return EXIT_SUCCESS;
}

int bake_bent_normal_tiles_d3d12(char** argv) {
    using namespace carto;
    const std::filesystem::path project_path(argv[2]);
    const auto mesh_asset = parse_mesh_asset_id_argument(argv[3]);
    const auto uv_set = parse_bake_u32_argument(argv[4], "UV set id");
    const auto width = parse_bake_u32_argument(argv[5], "texture width");
    const auto height = parse_bake_u32_argument(argv[6], "texture height");
    const auto sample_count = parse_bake_u32_argument(argv[7], "bent-normal sample count");
    const auto max_distance = parse_bake_positive_double_argument(
        argv[8], "bent-normal maximum distance");
    const auto seed = parse_bake_u64_argument(argv[9], "bent-normal seed");
    const std::filesystem::path output_root(argv[10]);
    if (!mesh_asset || !uv_set || !width || !height || !sample_count ||
        !max_distance || !seed) {
        const core::Diagnostic error = !mesh_asset ? mesh_asset.error()
            : !uv_set ? uv_set.error()
            : !width ? width.error()
            : !height ? height.error()
            : !sample_count ? sample_count.error()
            : !max_distance ? max_distance.error()
            : seed.error();
        print_error(error);
        return EXIT_FAILURE;
    }
    const auto document = project::ProjectDocument::load(project_path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto mesh = document.value().meshes().find(mesh_asset.value());
    if (mesh == document.value().meshes().end()) {
        print_error(core::Diagnostic(core::ErrorCode::not_found,
            "bent-normal bake mesh asset does not exist in the project"));
        return EXIT_FAILURE;
    }
    const std::string mesh_identity = document.value().source_namespace() +
        "/mesh/" + std::to_string(mesh_asset.value());
    const auto source_binding = production::bind_bake_source(mesh_identity, mesh->second);
    const auto target_binding = production::bind_bake_target(
        mesh_identity, mesh->second, uv_set.value());
    if (!source_binding || !target_binding) {
        print_error(!source_binding ? source_binding.error() : target_binding.error());
        return EXIT_FAILURE;
    }
    const auto base_recipe = make_bent_normal_tile_base_recipe(
        source_binding.value(), target_binding.value(), uv_set.value(),
        width.value(), height.value(), sample_count.value(), max_distance.value(),
        seed.value(), mesh_asset.value());
    if (auto result = base_recipe.validate(); !result) {
        print_error(result.error());
        return EXIT_FAILURE;
    }
    const auto device = d3d12::D3D12Device::create();
    if (!device) {
        print_error(device.error().with_context("D3D12 bent-normal tile worker"));
        return EXIT_FAILURE;
    }
    const auto started = std::chrono::steady_clock::now();
    const auto schedule = d3d12::schedule_bent_normal_tiles_d3d12(
        *device.value(), base_recipe, mesh->second, mesh->second);
    const auto finished = std::chrono::steady_clock::now();
    if (!schedule) {
        print_error(schedule.error());
        return EXIT_FAILURE;
    }
    const int publication = publish_d3d12_tile_schedule(
        project_path, document.value(), mesh_asset.value(), mesh_asset.value(),
        base_recipe, schedule.value(), output_root, "bent-normal",
        [](const d3d12::D3D12BentNormalTileScheduleEntry& entry)
            -> const production::BentNormalMapArtifact& {
            return *entry.bake.bake.artifact;
        },
        [](const d3d12::D3D12BentNormalTileScheduleEntry& entry)
            -> const d3d12::D3D12BentNormalBakeReport& { return entry.bake; },
        [](const d3d12::D3D12BentNormalBakeReport& report)
            -> Result<std::string> {
            if (!report.projection.has_value()) {
                return Result<std::string>::failure(core::Diagnostic(
                    core::ErrorCode::validation_failed,
                    "D3D12 bent-normal tile lacks projection worker provenance"));
            }
            return d3d12::d3d12_bake_platform_profile(*report.projection);
        },
        [](const production::AmbientOcclusionRecipe& recipe,
            std::string_view profile) {
            return production::bake_bent_normal_cook_key(recipe, std::string(profile));
        },
        [](production::ProductionArtifactStore& store,
            production::ProductionArtifactReceipt receipt,
            const d3d12::D3D12BentNormalBakeReport& report,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy,
            std::string profile) {
            return d3d12::publish_bent_normal_map_d3d12(
                store, std::move(receipt), report, current_source,
                current_target, policy, std::move(profile));
        },
        [](production::ProductionArtifactStore& store,
            const production::AmbientOcclusionRecipe& recipe,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target,
            const production::AdmissionPolicy& policy,
            std::string_view profile) {
            return production::read_bent_normal_map(
                store, recipe, current_source, current_target, policy, std::string(profile));
        },
        [](const production::AmbientOcclusionRecipe& recipe,
            const geometry::EditableMesh& current_source,
            const geometry::EditableMesh& current_target) {
            return production::validate_bake_sources(
                recipe.binding, current_source, current_target);
        });
    if (publication != EXIT_SUCCESS) return publication;

    for (const auto& entry : schedule.value().entries) {
        const auto& artifact = *entry.bake.bake.artifact;
        const auto& worker = *entry.bake.projection;
        std::cout << "baked kind=bent-normal"
                  << " evidence=carto.d3d12.cpu-reference-parity"
                  << " source=" << std::quoted(mesh_identity)
                  << " uv_set=" << uv_set.value()
                  << " tile=" << entry.tile.tile_u << ',' << entry.tile.tile_v
                  << " covered_texels=" << artifact.covered_texels
                  << " rays_cast=" << artifact.rays_cast
                  << " occluded_rays=" << artifact.occluded_rays
                  << " artifact_digest=" << artifact.artifact_digest.hex()
                  << " adapter_id=" << std::quoted(worker.stable_adapter_id)
                  << " output=" << std::quoted(output_root.string()) << '\n';
    }
    std::cout << "bake_schedule kind=bent-normal"
              << " backend=d3d12"
              << " tiles=" << schedule.value().entries.size()
              << " covered_texels=" << schedule.value().covered_texels
              << " rays_cast=" << schedule.value().rays_cast
              << " occluded_rays=" << schedule.value().occluded_rays
              << " compile_milliseconds=" << schedule.value().compile_milliseconds
              << " wall_milliseconds=" << std::chrono::duration<double, std::milli>(
                    finished - started).count()
              << " output=" << std::quoted(output_root.string()) << '\n';
    return EXIT_SUCCESS;
}
#endif

int inspect_prepared(const std::filesystem::path& output_root,
                     const std::optional<std::filesystem::path>& source_project = std::nullopt) {
    std::optional<carto::project::ProjectDocument> source;
    if (source_project.has_value()) {
        auto loaded = carto::project::ProjectDocument::load(*source_project);
        if (!loaded) {
            print_error(loaded.error().with_context("prepared source project"));
            return EXIT_FAILURE;
        }
        source.emplace(std::move(loaded.value()));
    }
    const auto selected = carto::production::read_selected_prepared_scene(output_root);
    if (!selected) {
        print_error(selected.error());
        return EXIT_FAILURE;
    }
    if (!selected.value().has_value()) {
        std::cerr << "error: no prepared revision is selected\n";
        return EXIT_FAILURE;
    }
    const auto& revision = selected.value().value();
    std::optional<carto::production::PreparedPublicationFreshness> freshness;
    if (source.has_value()) {
        freshness = carto::production::prepared_publication_freshness(
            revision.envelope, *source);
    }
    std::cout << "prepared revision=" << revision.prepared_scene_digest.hex()
              << " source=" << revision.envelope.source_namespace
              << " source_revision=" << revision.envelope.source_revision.value()
              << " profile=" << revision.envelope.profile_identity
              << " assets=" << revision.envelope.assets.size()
              << " nodes=" << revision.envelope.nodes.size()
              << " products=" << revision.envelope.products.size()
              << " bindings=" << revision.envelope.material_bindings.size() << '\n';
    for (const auto& capability : revision.envelope.capabilities) {
        std::cout << "capability feature=" << capability.feature
                  << " evidence=" << static_cast<unsigned>(capability.evidence)
                  << " required=" << (capability.required ? "true" : "false")
                  << " detail=" << std::quoted(capability.detail) << '\n';
    }
    for (const auto& product : revision.envelope.products) {
        std::cout << "product identity=" << product.identity
                  << " kind=" << static_cast<unsigned>(product.kind)
                  << " version=" << product.format_version
                  << " digest=" << product.content_digest.hex()
                  << " path=" << std::quoted(product.relative_path) << '\n';
    }
    std::istringstream pins(carto::production::prepared_publication_admission_pins(revision));
    for (std::string line; std::getline(pins, line);) std::cout << "pin " << line << '\n';
    if (freshness.has_value()) {
        std::cout << "freshness="
                  << carto::production::prepared_publication_freshness_name(*freshness) << '\n';
        if (*freshness != carto::production::PreparedPublicationFreshness::current) {
            std::cerr << "error: the selected prepared revision does not describe the saved "
                         "source project; prepare it again before handing it off\n";
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}

std::string inspection_text_hex(std::string_view value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(value.size() * 2U);
    for (const char character : value) {
        const auto byte = static_cast<unsigned char>(character);
        result.push_back(digits[byte >> 4U]);
        result.push_back(digits[byte & 0x0fU]);
    }
    return result;
}

int inspect_garment(const std::filesystem::path& path, std::string_view mesh_text,
                    std::optional<std::string_view> expected_digest_hex) {
    const auto mesh = parse_mesh_asset_id_argument(mesh_text);
    if (!mesh) {
        print_error(mesh.error());
        return EXIT_FAILURE;
    }
    std::optional<carto::assets::Sha256Digest> expected_digest;
    if (expected_digest_hex) {
        const auto parsed = carto::assets::Sha256Digest::from_hex(*expected_digest_hex);
        if (!parsed || parsed.value().is_zero()) {
            std::cerr << "error: expected garment digest must be a nonzero SHA-256 value\n";
            return EXIT_FAILURE;
        }
        expected_digest = parsed.value();
    }
    const auto document = carto::project::ProjectDocument::load(path);
    if (!document) {
        print_error(document.error());
        return EXIT_FAILURE;
    }
    const auto reviewed = carto::production::read_garment_source(document.value(), mesh.value(), expected_digest);
    if (!reviewed) {
        print_error(reviewed.error());
        return EXIT_FAILURE;
    }
    const auto& snapshot = reviewed.value();
    const auto& garment = snapshot.asset;
    std::cout << "source_kind=authored_garment\n"
              << "project_namespace_hex=" << inspection_text_hex(garment.project_namespace) << '\n'
              << "project_revision=" << snapshot.project_revision.value() << '\n'
              << "garment_identity_hex=" << inspection_text_hex(garment.identity) << '\n'
              << "garment_format=" << garment.format_version << '\n'
              << "garment_sha256=" << snapshot.garment_digest.hex() << '\n'
              << "mesh_asset=" << garment.mesh_asset << '\n'
              << "mesh_revision=" << garment.source.revision.value() << '\n'
              << "mesh_content_sha256=" << garment.source.content_digest.hex() << '\n'
              << "panels=" << garment.panels.size() << '\n'
              << "seams=" << garment.seams.size() << '\n'
              << "pins=" << garment.pins.size() << '\n'
              << "attachments=" << garment.attachments.size() << '\n'
              << "collision_capsules=" << garment.collision_capsules.size() << '\n'
              << "retained_cloth_receipt_sha256="
              << (snapshot.retained_cloth_receipt_digest ? snapshot.retained_cloth_receipt_digest->hex() : "none") << '\n';
    return EXIT_SUCCESS;
}

int inspect_plugin_publication_candidate(
    const std::filesystem::path& archive_path, std::string_view plugin_id, std::string_view version,
    std::string_view publisher, std::string_view key_id, std::string_view public_key_hex,
    std::string_view archive_digest_hex, std::string_view platform, std::string_view target_version) {
    const auto key = carto::assets::Sha256Digest::from_hex(public_key_hex);
    const auto digest = carto::assets::Sha256Digest::from_hex(archive_digest_hex);
    if (!key || !digest) {
        std::cerr << "error: public key and archive digest must each be 64 hexadecimal characters\n";
        return EXIT_FAILURE;
    }
    std::ifstream input(archive_path, std::ios::binary | std::ios::ate);
    if (!input) {
        std::cerr << "error: unable to open plugin archive\n";
        return EXIT_FAILURE;
    }
    const auto end = input.tellg();
    if (end < 0 || static_cast<std::uintmax_t>(end) > carto::plugin_package::PackageLimits{}.max_archive_bytes) {
        std::cerr << "error: plugin archive size is unavailable or exceeds its limit\n";
        return EXIT_FAILURE;
    }
    std::string bytes(static_cast<std::size_t>(end), '\0');
    input.seekg(0, std::ios::beg);
    if (!input || (!bytes.empty() && !input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) ||
        input.peek() != std::char_traits<char>::eof() || !input.eof()) {
        std::cerr << "error: plugin archive changed or could not be read completely\n";
        return EXIT_FAILURE;
    }
    carto::plugin_package::KeyRing keys;
    keys.keys.emplace_back(std::string(key_id), key.value().bytes);
    const carto::plugin_package::PublicationBasis basis{
        std::string(plugin_id), std::string(version), std::string(publisher), std::string(key_id),
        digest.value(), std::string(platform), std::string(target_version)};
    const auto archive = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
    const auto inspected = carto::plugin_package::inspect_package_for_publication(archive, basis, keys);
    if (!inspected) {
        print_error(inspected.error());
        return EXIT_FAILURE;
    }
    std::cout << "Captured archive inspection passed with the caller-supplied public key.\n"
              << "plugin_id_utf8_hex=" << inspection_text_hex(plugin_id) << '\n'
              << "version_utf8_hex=" << inspection_text_hex(version) << '\n'
              << "publisher_utf8_hex=" << inspection_text_hex(publisher) << '\n'
              << "key_id_utf8_hex=" << inspection_text_hex(key_id) << '\n'
              << "public_key_hex=" << key.value().hex() << '\n'
              << "platform_utf8_hex=" << inspection_text_hex(platform) << '\n'
              << "cartographer_version_utf8_hex=" << inspection_text_hex(target_version) << '\n'
              << "archive_sha256=" << inspected.value().verification.archive_digest.hex() << '\n'
              << "manifest_sha256=" << inspected.value().verification.manifest_digest.hex() << '\n';
    if (inspected.value().target_entrypoint_digest) {
        std::cout << "entrypoint_sha256=" << inspected.value().target_entrypoint_digest->hex() << '\n';
    } else {
        std::cout << "entrypoint=not_required_for_data_only\n";
    }
    std::cout << "No publisher authorization, rights approval, installation, or publication is implied.\n";
    return EXIT_SUCCESS;
}

int export_web_geometry(const std::filesystem::path& project_path, std::string_view mesh_argument,
                        const std::filesystem::path& package_path) {
    const auto mesh_asset = parse_mesh_asset_id_argument(mesh_argument);
    if (!mesh_asset) { print_error(mesh_asset.error()); return EXIT_FAILURE; }
    const auto document = carto::project::ProjectDocument::load(project_path);
    if (!document) { print_error(document.error()); return EXIT_FAILURE; }
    const auto id = carto::production::resolve_single_mesh_export(document.value(), mesh_asset.value());
    if (!id) { print_error(id.error()); return EXIT_FAILURE; }
    const auto& mesh = document.value().meshes().at(id.value());
    const auto compiled = mesh.compile();
    if (!compiled) { print_error(compiled.error()); return EXIT_FAILURE; }
    const auto provenance = carto::web_geometry::ProvenanceContext::from_compiled_mesh(compiled.value());
    if (!provenance) { print_error(provenance.error()); return EXIT_FAILURE; }
    const auto package = carto::web_geometry::compile_web_geometry(
        compiled.value(), mesh.attributes(), {}, provenance.value());
    if (!package) { print_error(package.error()); return EXIT_FAILURE; }
    if (package.value().source_revision.value() == 0U) {
        std::cerr << "error: web geometry export requires a nonzero mesh revision\n";
        return EXIT_FAILURE;
    }
    if (const auto written = carto::web_geometry::export_package_file(package.value(), package_path);
        !written) { print_error(written.error()); return EXIT_FAILURE; }
    std::cout << "mesh_asset=" << id.value() << '\n'
              << "source_revision=" << package.value().source_revision.value() << '\n'
              << "package_digest=" << package.value().digest.hex() << '\n';
    return EXIT_SUCCESS;
}

int inspect_web_geometry(const std::filesystem::path& package_path, std::string_view revision_text,
                         std::string_view digest_text) {
    const auto revision = parse_bake_u64_argument(revision_text, "web geometry source revision");
    if (!revision) { print_error(revision.error()); return EXIT_FAILURE; }
    const auto digest = carto::assets::Sha256Digest::from_hex(digest_text);
    if (!digest) { print_error(digest.error()); return EXIT_FAILURE; }
    carto::web_geometry::WebGeometryImportBudget budget;
    budget.expected_source_revision = carto::core::Revision{revision.value()};
    budget.expected_package_digest = digest.value();
    if (auto valid = budget.validate(); !valid) { print_error(valid.error()); return EXIT_FAILURE; }
    const auto input = read_bounded_bytes(package_path, budget.max_serialized_bytes, "web geometry package");
    if (!input) { print_error(input.error()); return EXIT_FAILURE; }
    const auto& bytes = input.value();
    const auto text = bytes.empty() ? std::string_view{} : std::string_view{
        reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    const auto admitted = carto::web_geometry::admit_package_for_consumer(text, budget);
    if (!admitted) { print_error(admitted.error()); return EXIT_FAILURE; }
    const auto& receipt = admitted.value().receipt;
    std::cout << "source_revision=" << receipt.source_revision.value() << '\n'
              << "package_digest=" << receipt.package_digest.hex() << '\n'
              << "options_digest=" << receipt.options_digest.hex() << '\n'
              << "clusters=" << receipt.cluster_count << '\n'
              << "triangle_references=" << receipt.triangle_count << '\n'
              << "pages=" << receipt.page_count << '\n'
              << "payload_bytes=" << receipt.payload_bytes << '\n'
              << "serialized_bytes=" << receipt.serialized_bytes << '\n'
              << "consumer_admission_digest=" << receipt.admission_digest.hex() << '\n';
    return EXIT_SUCCESS;
}

void usage(std::ostream& output) {
    output << "Cartographer " << CARTOGRAPHER_VERSION << "\n"
           << "Usage:\n"
           << "  cartographer_cli inspect-plugin-publication-candidate <package.cartoplug> <plugin-id> <version> <publisher> <key-id> <public-key-hex> <archive-sha256> <platform> <cartographer-version>\n"
           << "  cartographer_cli export-web-geometry <project.carto> <mesh-id> <new-package>\n"
           << "  cartographer_cli inspect-web-geometry <package> <source-revision> <package-digest>\n"
           << "  cartographer_cli demo <project.carto>\n"
           << "  cartographer_cli scientific-demo <project.carto>\n"
           << "  cartographer_cli scientific-reference-demo <project.carto>\n"
           << "  cartographer_cli validate <project.carto>\n"
           << "  cartographer_cli inspect-scientific <project.carto>\n"
           << "  cartographer_cli inspect-project-schema <project.carto>\n"
           << "  cartographer_cli upgrade-project <project.carto>\n"
           << "  cartographer_cli save-uncompressed <project.carto> <new.carto>\n"
           << "  cartographer_cli surfaces\n"
           << "  cartographer_cli add-surface <project.carto> <surface> [name=value...]\n"
           << "  cartographer_cli body-plans\n"
           << "  cartographer_cli inspect-body-plan <plan>\n"
           << "  cartographer_cli create-body <project.carto> <plan> [size_m]\n"
           << "  cartographer_cli inspect-asset-recipe <recipe.txt>\n"
           << "  cartographer_cli inspect-recipe-journal <journal.txt>\n"
           << "  cartographer_cli inspect-inspection-requirements <requirements.txt>\n"
           << "  cartographer_cli inspect-garment <project.carto> <mesh-id> [--expect-sha256 <garment-digest>]\n"
           << "  cartographer_cli export-sequence-fasta <project.carto> <sequence.fasta>\n"
           << "  cartographer_cli import-sequence-fasta <sequence.fasta> <assembly> <sample-reference> <project.carto>\n"
           << "  cartographer_cli export-sequence-vcf <project.carto> <variants.vcf>\n"
           << "  cartographer_cli import-sequence-vcf <variants.vcf> <reference.carto> <project.carto>\n"
           << "  cartographer_cli export-sequence-gff3 <project.carto> <annotations.gff3>\n"
           << "  cartographer_cli import-sequence-gff3 <annotations.gff3> <reference.carto> <project.carto>\n"
           << "  cartographer_cli export-sequence-bed6 <project.carto> <annotations.bed>\n"
           << "  cartographer_cli import-sequence-bed6 <annotations.bed> <reference.carto> <project.carto>\n"
           << "  cartographer_cli export-sequence-gtf <project.carto> <annotations.gtf>\n"
           << "  cartographer_cli import-sequence-gtf <annotations.gtf> <reference.carto> <project.carto>\n"
           << "  cartographer_cli export-lineage-newick <project.carto> <lineage.newick>\n"
           << "  cartographer_cli import-lineage-newick <lineage.newick> <reference.carto> <project.carto>\n"
           << "  cartographer_cli export-anatomy-ontology-table <project.carto> <ontology.tsv>\n"
           << "  cartographer_cli import-anatomy-ontology-table <ontology.tsv> <reference.carto> <project.carto>\n"
           << "  cartographer_cli export-landmark-set <project.carto> <landmarks.carto-landmarks>\n"
           << "  cartographer_cli import-landmark-set <landmarks.carto-landmarks> <reference.carto> <project.carto>\n"
           << "  cartographer_cli inspect-functional-genome-exchange <exchange.carto-genome>\n"
           << "  cartographer_cli edit-functional-genome-exchange <exchange.carto-genome> <gene-id> <value> <edited.carto-genome>\n"
           << "  cartographer_cli export-functional-genome-exchange <project.carto> <exchange.carto-genome>\n"
           << "  cartographer_cli import-functional-genome-exchange <exchange.carto-genome> <project.carto>\n"
           << "  cartographer_cli inspect-anatomy-provider-candidate <candidate.carto-anatomy>\n"
           << "  cartographer_cli export-anatomy-provider-candidate <project.carto> <candidate.carto-anatomy>\n"
           << "  cartographer_cli export-obj <project.carto> [mesh-asset-id] <mesh.obj>\n"
           << "  cartographer_cli export-ply <project.carto> [mesh-asset-id] <mesh.ply>\n"
           << "  cartographer_cli export-stl <project.carto> [mesh-asset-id] <mesh.stl>\n"
           << "  cartographer_cli export-gltf <project.carto> <scene.gltf> [explicit-graph-bake-resolution|whole-scene-materials] [--large-graph-bake] [--source-z-up]\n"
           << "  cartographer_cli export-glb <project.carto> <scene.glb> [explicit-graph-bake-resolution|whole-scene-materials] [--large-graph-bake] [--source-z-up]\n"
           << "  cartographer_cli export-condition-preview-source <project.carto> <new.cartopreview>\n"
           << "    Explicit bake resolution also bakes normal bindings needing a tangent-frame conversion.\n"
           << "  cartographer_cli write-default-preparation-profile <profile.carto-prep>\n"
           << "  cartographer_cli inspect-preparation-profile <profile.carto-prep>\n"
           << "  cartographer_cli prepare <project.carto> <output-directory> [--source-z-up] scene\n"
           << "  cartographer_cli prepare <project.carto> <output-directory> --profile <profile.carto-prep> scene\n"
           << "  cartographer_cli prepare <project.carto> <output-directory> asset <mesh-asset-id>\n"
           << "  cartographer_cli prepare <project.carto> <output-directory> assembly <node-id>\n"
           << "  cartographer_cli prepare <project.carto> <output-directory> selection <node-id>...\n"
           << "  cartographer_cli inspect-prepared <output-directory> [--source <project.carto>] (prints admission pins; --source refuses a stale revision)\n"
           << "  cartographer_cli bake-ao <project.carto> <mesh-id> <uv-set-id> <width> <height> <tile-u> <tile-v> <samples> <max-distance> <seed> <output-directory> (mesh is both source and UV target; origin bias is 1e-4)\n"
           << "  cartographer_cli inspect-bake-ao <project.carto> <mesh-id> <output-directory>\n"
           << "  cartographer_cli bake-ao-tiles <project.carto> <mesh-id> <uv-set-id> <width> <height> <samples> <max-distance> <seed> <output-directory> [existing-cache-directory] (CPU; mesh is both source and UV target)\n"
           << "  cartographer_cli inspect-bake-ao-tiles <project.carto> <mesh-id> <uv-set-id> <width> <height> <samples> <max-distance> <seed> <output-directory>\n"
           << "  cartographer_cli bake-bent-normal-tiles <project.carto> <mesh-id> <uv-set-id> <width> <height> <samples> <max-distance> <seed> <output-directory> [existing-cache-directory] (CPU; mesh is both source and UV target)\n"
           << "  cartographer_cli inspect-bake-bent-normal-tiles <project.carto> <mesh-id> <uv-set-id> <width> <height> <samples> <max-distance> <seed> <output-directory>\n"
           << "  cartographer_cli bake-curvature-tiles <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <normalization-scale> <output-directory> [existing-cache-directory]\n"
           << "  cartographer_cli inspect-bake-curvature-tiles <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <normalization-scale> <output-directory>\n"
           << "  cartographer_cli bake-thickness-tiles <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <maximum-distance> <surface-bias> <reject-thickness-misses:0|1> <output-directory> [existing-cache-directory]\n"
           << "  cartographer_cli inspect-bake-thickness-tiles <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <maximum-distance> <surface-bias> <reject-thickness-misses:0|1> <output-directory>\n"
           << "  cartographer_cli bake-height-displacement-tiles <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <normalization-distance> <reject-clamped-samples:0|1> <output-directory> [existing-cache-directory]\n"
           << "  cartographer_cli inspect-bake-height-displacement-tiles <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <normalization-distance> <reject-clamped-samples:0|1> <output-directory>\n"
           << "  cartographer_cli bake-world-position-tiles <project.carto> <target-scene-node-id> <uv-set-id> <width> <height> <output-directory>\n"
           << "  cartographer_cli inspect-bake-world-position-tiles <project.carto> <target-scene-node-id> <uv-set-id> <width> <height> <output-directory>\n"
           << "  cartographer_cli inspect-bake-world-position-tiles-d3d12 <project.carto> <target-scene-node-id> <uv-set-id> <width> <height> <output-directory>\n"
           << "  cartographer_cli bind-material-surface-id-recipe <project.carto> <target-mesh-asset-id> <uv-set-id> <width> <height> <material-region-layer> <surface-domains.tsv> <output.recipe>\n"
           << "  cartographer_cli bake-material-surface-id-tiles <project.carto> <material-surface-id.recipe> <output-directory>\n"
           << "  cartographer_cli inspect-bake-material-surface-id-tiles <project.carto> <material-surface-id.recipe> <output-directory>\n"
           << "  cartographer_cli inspect-bake-material-surface-id-tiles-d3d12 <project.carto> <material-surface-id.recipe> <output-directory>\n"
           << "  surface-domains.tsv: carto-surface-domain-assignments-v1, then domain_id<TAB>semantic_class<TAB>material_class<TAB>face_id[,face_id...] rows\n"
           << "  cartographer_cli bake-normal <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <tile-u> <tile-v> <projection-half-extent> <reject-misses:0|1> <output-directory>\n"
           << "  cartographer_cli inspect-bake-normal <project.carto> <source-mesh-id> <target-mesh-id> <output-directory>\n"
           << "  cartographer_cli bake-normal-tiles <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-misses:0|1> <output-directory> [cache-directory]\n"
           << "  cartographer_cli inspect-bake-normal-tiles <project.carto> <source-mesh-id> <target-mesh-id> <output-directory>\n";
#if CARTO_CLI_HAS_D3D12_BAKE
    output << "  cartographer_cli bake-world-position-tiles-d3d12 <project.carto> <target-scene-node-id> <uv-set-id> <width> <height> <output-directory>\n"
           << "  cartographer_cli bake-material-surface-id-tiles-d3d12 <project.carto> <material-surface-id.recipe> <output-directory>\n"
           << "  cartographer_cli bake-ao-d3d12 <project.carto> <mesh-id> <uv-set-id> <width> <height> <tile-u> <tile-v> <samples> <max-distance> <seed> <output-directory> (mesh is both source and UV target; origin bias is 1e-4)\n"
           << "  cartographer_cli bake-ao-tiles-d3d12 <project.carto> <mesh-id> <uv-set-id> <width> <height> <samples> <max-distance> <seed> <output-directory> (mesh is both source and UV target)\n"
           << "  cartographer_cli inspect-bake-ao-tiles-d3d12 <project.carto> <mesh-id> <uv-set-id> <width> <height> <samples> <max-distance> <seed> <output-directory>\n"
           << "  cartographer_cli bake-bent-normal-tiles-d3d12 <project.carto> <mesh-id> <uv-set-id> <width> <height> <samples> <max-distance> <seed> <output-directory> (mesh is both source and UV target)\n"
           << "  cartographer_cli inspect-bake-bent-normal-tiles-d3d12 <project.carto> <mesh-id> <uv-set-id> <width> <height> <samples> <max-distance> <seed> <output-directory>\n"
           << "  cartographer_cli bake-normal-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <tile-u> <tile-v> <projection-half-extent> <reject-misses:0|1> <output-directory>\n"
           << "  cartographer_cli inspect-bake-normal-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <output-directory>\n"
           << "  cartographer_cli bake-normal-tiles-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-misses:0|1> <output-directory>\n"
           << "  cartographer_cli inspect-bake-normal-tiles-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <output-directory>\n"
           << "  cartographer_cli bake-object-normal-tiles-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-misses:0|1> <output-directory>\n"
           << "  cartographer_cli inspect-bake-object-normal-tiles-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <output-directory>\n"
           << "  cartographer_cli bake-height-displacement-tiles-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <normalization-distance> <reject-clamped-samples:0|1> <output-directory>\n"
           << "  cartographer_cli inspect-bake-height-displacement-tiles-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <normalization-distance> <reject-clamped-samples:0|1> <output-directory>\n"
           << "  cartographer_cli bake-thickness-tiles-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <maximum-distance> <surface-bias> <reject-thickness-misses:0|1> <output-directory>\n"
           << "  cartographer_cli inspect-bake-thickness-tiles-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <maximum-distance> <surface-bias> <reject-thickness-misses:0|1> <output-directory>\n"
           << "  cartographer_cli bake-curvature-tiles-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <normalization-scale> <output-directory>\n"
           << "  cartographer_cli inspect-bake-curvature-tiles-d3d12 <project.carto> <source-mesh-id> <target-mesh-id> <uv-set-id> <width> <height> <projection-half-extent> <reject-projection-misses:0|1> <normalization-scale> <output-directory>\n";
#endif
    output << "  cartographer_cli import-gltf <scene.gltf|scene.glb> <new-project.carto> --confirm-reuse-rights\n"
           << "  cartographer_cli import-obj <mesh.obj> <project.carto>\n"
           << "  cartographer_cli import-ply <mesh.ply> <project.carto>\n"
           << "  cartographer_cli import-stl <mesh.stl> <project.carto>\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        usage(std::cerr);
        return EXIT_FAILURE;
    }
    const std::string_view command(argv[1]);
    if (command == "--help" || command == "help") {
        usage(std::cout);
        return EXIT_SUCCESS;
    }
    if (command == "--version") {
        std::cout << CARTOGRAPHER_VERSION << '\n';
        return EXIT_SUCCESS;
    }
    if (command == "inspect-plugin-publication-candidate" && argc == 11) {
        return inspect_plugin_publication_candidate(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7],
                                                    argv[8], argv[9], argv[10]);
    }
    if (command == "export-web-geometry" && argc == 5) {
        return export_web_geometry(argv[2], argv[3], argv[4]);
    }
    if (command == "inspect-web-geometry" && argc == 5) {
        return inspect_web_geometry(argv[2], argv[3], argv[4]);
    }
    if (command == "demo" && argc == 3) {
        return demo(argv[2]);
    }
    if (command == "scientific-demo" && argc == 3) {
        return scientific_demo(argv[2]);
    }
    if (command == "scientific-reference-demo" && argc == 3) {
        return scientific_reference_demo(argv[2]);
    }
    if (command == "validate" && argc == 3) {
        return validate(argv[2]);
    }
    if (command == "inspect-scientific" && argc == 3) {
        return inspect_scientific(argv[2]);
    }
    if (command == "inspect-asset-recipe" && argc == 3) {
        return inspect_asset_recipe(argv[2]);
    }
    if (command == "inspect-recipe-journal" && argc == 3) {
        return inspect_recipe_journal(argv[2]);
    }
    if (command == "inspect-inspection-requirements" && argc == 3) {
        return inspect_inspection_requirements(argv[2]);
    }
    if (command == "inspect-project-schema" && argc == 3) {
        return inspect_project_schema(argv[2]);
    }
    if ((command == "surfaces" && argc == 2) || (command == "add-surface" && argc >= 4)) {
#if defined(CARTO_HAS_SURFACE_PROVIDER)
        return command == "surfaces" ? surface_generators()
            : add_surface(argv[2], argv[3], std::span<char* const>(argv + 4, static_cast<std::size_t>(argc - 4)));
#else
        std::cerr << "this build has no surface generators (CARTO_SURFACE_PROVIDER_ROOT)\n";
        return EXIT_FAILURE;
#endif
    }
    if (command == "body-plans" && argc == 2) return body_plans();
    if (command == "inspect-body-plan" && argc == 3) return inspect_body_plan(argv[2]);
    if (command == "create-body" && (argc == 4 || argc == 5)) {
        std::optional<double> size;
        if (argc == 5) {
            char* end = nullptr;
            const double value = std::strtod(argv[4], &end);
            if (end == argv[4] || *end != '\0') { std::cerr << "size_m must be a number\n"; return EXIT_FAILURE; }
            size = value;
        }
        return create_body(argv[2], argv[3], size);
    }
    if (command == "save-uncompressed" && argc == 4) {
        return save_uncompressed(argv[2], argv[3]);
    }
    if (command == "upgrade-project" && argc == 3) {
        return upgrade_project(argv[2]);
    }
    if (command == "inspect-garment") {
        if (argc == 4) return inspect_garment(argv[2], argv[3], std::nullopt);
        if (argc == 6 && std::string_view(argv[4]) == "--expect-sha256")
            return inspect_garment(argv[2], argv[3], std::string_view(argv[5]));
    }
    if (command == "export-sequence-fasta" && argc == 4) {
        return export_sequence_fasta(argv[2], argv[3]);
    }
    if (command == "import-sequence-fasta" && argc == 6) {
        return import_sequence_fasta(argv[2], argv[3], argv[4], argv[5]);
    }
    if (command == "export-sequence-vcf" && argc == 4) {
        return export_sequence_vcf(argv[2], argv[3]);
    }
    if (command == "import-sequence-vcf" && argc == 5) {
        return import_sequence_vcf(argv[2], argv[3], argv[4]);
    }
    if (command == "export-sequence-gff3" && argc == 4) {
        return export_sequence_gff3(argv[2], argv[3]);
    }
    if (command == "import-sequence-gff3" && argc == 5) {
        return import_sequence_gff3(argv[2], argv[3], argv[4]);
    }
    if (command == "export-sequence-bed6" && argc == 4) {
        return export_sequence_bed6(argv[2], argv[3]);
    }
    if (command == "import-sequence-bed6" && argc == 5) {
        return import_sequence_bed6(argv[2], argv[3], argv[4]);
    }
    if (command == "export-sequence-gtf" && argc == 4) {
        return export_sequence_gtf(argv[2], argv[3]);
    }
    if (command == "import-sequence-gtf" && argc == 5) {
        return import_sequence_gtf(argv[2], argv[3], argv[4]);
    }
    if (command == "export-lineage-newick" && argc == 4) {
        return export_lineage_newick(argv[2], argv[3]);
    }
    if (command == "import-lineage-newick" && argc == 5) {
        return import_lineage_newick(argv[2], argv[3], argv[4]);
    }
    if (command == "export-anatomy-ontology-table" && argc == 4) {
        return export_anatomy_ontology_table(argv[2], argv[3]);
    }
    if (command == "import-anatomy-ontology-table" && argc == 5) {
        return import_anatomy_ontology_table(argv[2], argv[3], argv[4]);
    }
    if (command == "export-landmark-set" && argc == 4) {
        return export_landmark_set(argv[2], argv[3]);
    }
    if (command == "import-landmark-set" && argc == 5) {
        return import_landmark_set(argv[2], argv[3], argv[4]);
    }
    if (command == "inspect-functional-genome-exchange" && argc == 3) {
        return inspect_functional_genome_exchange(argv[2]);
    }
    if (command == "edit-functional-genome-exchange" && argc == 6) {
        return edit_functional_genome_exchange(argv[2], argv[3], argv[4], argv[5]);
    }
    if (command == "export-functional-genome-exchange" && argc == 4) {
        return export_functional_genome_exchange(argv[2], argv[3]);
    }
    if (command == "import-functional-genome-exchange" && argc == 4) {
        return import_functional_genome_exchange(argv[2], argv[3]);
    }
    if (command == "inspect-anatomy-provider-candidate" && argc == 3) {
        return inspect_anatomy_provider_candidate(argv[2]);
    }
    if (command == "export-anatomy-provider-candidate" && argc == 4) {
        return export_anatomy_provider_candidate(argv[2], argv[3]);
    }
    if (command == "export-obj" && (argc == 4 || argc == 5)) {
        if (argc == 4) return export_obj(argv[2], argv[3], std::nullopt);
        const auto mesh_asset = parse_mesh_asset_id_argument(argv[3]);
        if (!mesh_asset) {
            print_error(mesh_asset.error());
            return EXIT_FAILURE;
        }
        return export_obj(argv[2], argv[4], mesh_asset.value());
    }
    if (command == "export-ply" && (argc == 4 || argc == 5)) {
        if (argc == 4) return export_ply(argv[2], argv[3], std::nullopt);
        const auto mesh_asset = parse_mesh_asset_id_argument(argv[3]);
        if (!mesh_asset) {
            print_error(mesh_asset.error());
            return EXIT_FAILURE;
        }
        return export_ply(argv[2], argv[4], mesh_asset.value());
    }
    if (command == "export-stl" && (argc == 4 || argc == 5)) {
        if (argc == 4) return export_stl(argv[2], argv[3], std::nullopt);
        const auto mesh_asset = parse_mesh_asset_id_argument(argv[3]);
        if (!mesh_asset) {
            print_error(mesh_asset.error());
            return EXIT_FAILURE;
        }
        return export_stl(argv[2], argv[4], mesh_asset.value());
    }
    if (command == "export-condition-preview-source" && argc == 4) {
        const auto receipt = carto::io::export_condition_preview_source(argv[2], argv[3]);
        if (!receipt) {
            print_error(receipt.error());
            return EXIT_FAILURE;
        }
        const auto& info = receipt.value();
        std::cout << "revision=" << info.project_revision
                  << " project_sha256=" << info.project_sha256.hex()
                  << " bundle_sha256=" << info.bundle_sha256.hex()
                  << " bundle_bytes=" << info.bundle_bytes << '\n';
        return EXIT_SUCCESS;
    }
    if ((command == "export-gltf" || command == "export-glb") && argc >= 4 && argc <= 7) {
        std::uint32_t bake=0;
        bool whole_scene_materials=false, source_z_up=false, large_bake_budget=false;
        for (int i=4; i<argc; ++i) {
            const std::string_view arg=argv[i];
            if (arg == "--source-z-up" && !source_z_up) { source_z_up=true; continue; }
            if (arg == "--large-graph-bake" && !large_bake_budget) { large_bake_budget=true; continue; }
            if (arg == "whole-scene-materials" && !whole_scene_materials) { whole_scene_materials=true; continue; }
            if (bake != 0) { std::cerr<<"duplicate or unrecognized export argument\n"; return EXIT_FAILURE; }
            auto parsed=parse_bake_u32_argument(argv[i],"explicit graph bake resolution");
            if(!parsed){print_error(parsed.error());return EXIT_FAILURE;}
            bake=parsed.value();
            if (!bake) { std::cerr<<"graph bake resolution must be nonzero\n"; return EXIT_FAILURE; }
        }
        if ((large_bake_budget && !bake) || (whole_scene_materials && bake)) {
            std::cerr<<"large graph-bake budget requires a bake resolution; whole-scene-materials is a separate mode\n";
            return EXIT_FAILURE;
        }
        const auto max_bake = large_bake_budget ? carto::production::kMaxAuthoringMaterialBake16Resolution
                                               : carto::production::kMaxAuthoringMaterialBakeResolution;
        if (bake && (bake < carto::production::kMinAuthoringMaterialBakeResolution || bake > max_bake ||
                     (bake & (bake-1U)))) {
            std::cerr<<"graph bake resolution requires a power of two from "
                <<carto::production::kMinAuthoringMaterialBakeResolution<<" through "<<max_bake
                <<"; use --large-graph-bake for up to 4096\n";
            return EXIT_FAILURE;
        }
        return export_interchange(argv[2], argv[3], command=="export-glb",bake,whole_scene_materials,source_z_up,large_bake_budget);
    }
    if (command == "write-default-preparation-profile" && argc == 3) {
        return write_default_preparation_profile(argv[2]);
    }
    if (command == "inspect-preparation-profile" && argc == 3) {
        return inspect_preparation_profile(argv[2]);
    }
    if (command == "prepare" && argc >= 5) {
        return prepare_project(argc, argv);
    }
    if (command == "inspect-prepared" && argc == 3) {
        return inspect_prepared(argv[2]);
    }
    if (command == "inspect-prepared" && argc == 5 && std::string_view(argv[3]) == "--source") {
        return inspect_prepared(argv[2], std::filesystem::path(argv[4]));
    }
    if (command == "bake-ao" && argc == 13) {
        return bake_ambient_occlusion(argv);
    }
    if (command == "inspect-bake-ao" && argc == 5) {
        return inspect_ambient_occlusion_bake(argv[2], argv[3], argv[4]);
    }
    if (command == "bake-ao-tiles" && (argc == 11 || argc == 12)) {
        return bake_ambient_occlusion_tiles_cpu(argv);
    }
    if (command == "inspect-bake-ao-tiles" && argc == 11) {
        return inspect_ambient_occlusion_tiles(
            argv[2], argv[3], argv[4], argv[5], argv[6], argv[7], argv[8],
            argv[9], argv[10]);
    }
    if (command == "bake-bent-normal-tiles" && (argc == 11 || argc == 12)) {
        return bake_bent_normal_tiles_cpu(argv);
    }
    if (command == "inspect-bake-bent-normal-tiles" && argc == 11) {
        return inspect_bent_normal_tiles(
            argv[2], argv[3], argv[4], argv[5], argv[6], argv[7], argv[8],
            argv[9], argv[10]);
    }
    if (command == "bake-curvature-tiles" && (argc == 12 || argc == 13)) {
        return bake_curvature_tiles(argv);
    }
    if (command == "inspect-bake-curvature-tiles" && argc == 12) {
        return inspect_curvature_tiles(argv);
    }
    if (command == "bake-thickness-tiles" && (argc == 14 || argc == 15)) {
        return bake_thickness_tiles(argv);
    }
    if (command == "inspect-bake-thickness-tiles" && argc == 14) {
        return inspect_thickness_tiles(argv);
    }
    if (command == "bake-height-displacement-tiles" && (argc == 13 || argc == 14)) {
        return bake_height_displacement_tiles(argv);
    }
    if (command == "inspect-bake-height-displacement-tiles" && argc == 13) {
        return inspect_height_displacement_tiles(argv);
    }
    if (command == "bake-world-position-tiles" && argc == 8) {
        return bake_world_position_tiles(argv);
    }
    if (command == "inspect-bake-world-position-tiles" && argc == 8) {
        return inspect_world_position_tiles(argv);
    }
    if (command == "inspect-bake-world-position-tiles-d3d12" && argc == 8) {
        return inspect_world_position_tiles(argv, true);
    }
    if (command == "bind-material-surface-id-recipe" && argc == 10) {
        return bind_material_surface_id_recipe(argv);
    }
    if (command == "bake-material-surface-id-tiles" && argc == 5) {
        return bake_material_surface_id_tiles(argv);
    }
    if (command == "inspect-bake-material-surface-id-tiles" && argc == 5) {
        return inspect_material_surface_id_tiles(argv);
    }
    if (command == "inspect-bake-material-surface-id-tiles-d3d12" && argc == 5) {
        return inspect_material_surface_id_tiles(argv, true);
    }
    if (command == "bake-normal" && argc == 13) {
        return bake_tangent_normal_map_cpu(argv);
    }
    if (command == "inspect-bake-normal" && argc == 6) {
        return inspect_tangent_normal_map(argv[2], argv[3], argv[4], argv[5]);
    }
    if (command == "bake-normal-tiles" && (argc == 11 || argc == 12)) {
        return bake_tangent_normal_map_tiles_cpu(argv);
    }
    if (command == "inspect-bake-normal-tiles" && argc == 6) {
        return inspect_normal_map_tiles(argv[2], argv[3], argv[4], argv[5]);
    }
#if CARTO_CLI_HAS_D3D12_BAKE
    if (command == "bake-world-position-tiles-d3d12" && argc == 8) {
        return bake_world_position_tiles(argv, true);
    }
    if (command == "bake-material-surface-id-tiles-d3d12" && argc == 5) {
        return bake_material_surface_id_tiles(argv, true);
    }
    if (command == "bake-curvature-tiles-d3d12" && argc == 12) {
        return bake_curvature_tiles(argv, true);
    }
    if (command == "inspect-bake-curvature-tiles-d3d12" && argc == 12) {
        return inspect_curvature_tiles(argv, true);
    }
    if (command == "bake-thickness-tiles-d3d12" && argc == 14) {
        return bake_thickness_tiles(argv, true);
    }
    if (command == "inspect-bake-thickness-tiles-d3d12" && argc == 14) {
        return inspect_thickness_tiles(argv, true);
    }
    if (command == "bake-height-displacement-tiles-d3d12" && argc == 13) {
        return bake_height_displacement_tiles(argv, true);
    }
    if (command == "inspect-bake-height-displacement-tiles-d3d12" && argc == 13) {
        return inspect_height_displacement_tiles(argv, true);
    }
    if (command == "bake-ao-d3d12" && argc == 13) {
        return bake_ambient_occlusion(argv, true);
    }
    if (command == "bake-ao-tiles-d3d12" && argc == 11) {
        return bake_ambient_occlusion_tiles_d3d12(argv);
    }
    if (command == "inspect-bake-ao-tiles-d3d12" && argc == 11) {
        return inspect_ambient_occlusion_tiles(
            argv[2], argv[3], argv[4], argv[5], argv[6], argv[7], argv[8],
            argv[9], argv[10], true);
    }
    if (command == "bake-bent-normal-tiles-d3d12" && argc == 11) {
        return bake_bent_normal_tiles_d3d12(argv);
    }
    if (command == "inspect-bake-bent-normal-tiles-d3d12" && argc == 11) {
        return inspect_bent_normal_tiles(argv[2], argv[3], argv[4], argv[5],
            argv[6], argv[7], argv[8], argv[9], argv[10], true);
    }
    if (command == "bake-normal-d3d12" && argc == 13) {
        return bake_tangent_normal_map_d3d12(argv);
    }
    if (command == "inspect-bake-normal-d3d12" && argc == 6) {
        return inspect_tangent_normal_map_d3d12(argv[2], argv[3], argv[4], argv[5]);
    }
    if (command == "bake-normal-tiles-d3d12" && argc == 11) {
        return bake_normal_map_tiles_d3d12(argv, carto::production::BakeNormalSpace::tangent);
    }
    if (command == "inspect-bake-normal-tiles-d3d12" && argc == 6) {
        return inspect_normal_map_tiles(
            argv[2], argv[3], argv[4], argv[5], true);
    }
    if (command == "bake-object-normal-tiles-d3d12" && argc == 11) {
        return bake_normal_map_tiles_d3d12(argv, carto::production::BakeNormalSpace::object);
    }
    if (command == "inspect-bake-object-normal-tiles-d3d12" && argc == 6) {
        return inspect_normal_map_tiles(argv[2], argv[3], argv[4], argv[5], true,
            carto::production::BakeNormalSpace::object);
    }
#endif
    if (command == "import-obj" && argc == 4) {
        return import_obj(argv[2], argv[3]);
    }
    if(command=="import-gltf"&&argc==5&&std::string_view(argv[4])=="--confirm-reuse-rights")return import_gltf_scene(argv[2],argv[3]);
    if (command == "import-ply" && argc == 4) {
        return import_ply(argv[2], argv[3]);
    }
    if (command == "import-stl" && argc == 4) {
        return import_stl(argv[2], argv[3]);
    }
    usage(std::cerr);
    return EXIT_FAILURE;
}
