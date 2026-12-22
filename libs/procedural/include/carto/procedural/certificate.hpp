#pragma once

#include <carto/procedural/asset.hpp>
#include <carto/procedural/inspection.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace carto::procedural {

// Evidence-certified production for generated assets.
//
// A production certificate records one checked generation and one
// independent inspection of its output: which provider and generator made
// the asset, the canonical recipe digest, the output digest, the
// requirements digest, the inspection report digest and its summary, and a
// verdict derived from that summary alone:
//
//   pass  every characteristic conforms
//   hold  something is indeterminate or not measurable, so a person must look
//   fail  something is out of tolerance
//
// A certificate is evidence, not approval: its disposition is always
// pending_review. It is never built from a mesh or report a caller supplies;
// certify_generated_asset runs the provider and the inspection itself, and
// verify_production_certificate runs them again and accepts the certificate
// only when the recomputed text matches byte for byte. Because the provider
// is part of the evidence, a certificate is reproducible only by someone who
// holds the same provider.

enum class ProductionVerdict : std::uint8_t {
    pass,
    hold,
    fail,
};

[[nodiscard]] std::string_view production_verdict_name(ProductionVerdict verdict) noexcept;
[[nodiscard]] ProductionVerdict verdict_for(InspectionSummary summary) noexcept;

struct ProductionCertificate {
    std::string provider_id;
    std::string generator;
    std::uint32_t version = 1U;
    assets::Sha256Digest recipe_digest;
    assets::Sha256Digest output_digest;
    std::string requirements_document;
    std::uint32_t requirements_revision = 1U;
    assets::Sha256Digest requirements_digest;
    assets::Sha256Digest report_digest;
    InspectionSummary summary = InspectionSummary::incomplete;
    ProductionVerdict verdict = ProductionVerdict::hold;

    // Canonical text; it always ends with "disposition pending_review".
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] assets::Sha256Digest digest() const;
};

struct CertifiedAsset {
    GeneratedAsset asset;
    InspectionReport report;
    ProductionCertificate certificate;
};

// Generates the recipe with checked generation, inspects the output against
// the requirements, and certifies the pair. A generation or inspection
// failure is returned as an error, not as a failing certificate.
[[nodiscard]] core::Result<CertifiedAsset> certify_generated_asset(
    ProceduralGeneratorProvider& provider,
    const AssetRecipe& recipe,
    const InspectionRequirements& requirements,
    const GenerationLimits& limits = {});

// Regenerates and re-inspects, and succeeds only when `certificate_text` is
// byte for byte the certificate for this provider, recipe and requirements.
[[nodiscard]] core::Result<void> verify_production_certificate(
    std::string_view certificate_text,
    ProceduralGeneratorProvider& provider,
    const AssetRecipe& recipe,
    const InspectionRequirements& requirements,
    const GenerationLimits& limits = {});

} // namespace carto::procedural
