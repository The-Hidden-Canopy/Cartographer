#include <carto/procedural/certificate.hpp>

#include <span>
#include <utility>

namespace carto::procedural {

std::string_view production_verdict_name(ProductionVerdict verdict) noexcept {
    switch (verdict) {
    case ProductionVerdict::pass: return "pass";
    case ProductionVerdict::hold: return "hold";
    case ProductionVerdict::fail: return "fail";
    }
    return {};
}

ProductionVerdict verdict_for(InspectionSummary summary) noexcept {
    switch (summary) {
    case InspectionSummary::conforming: return ProductionVerdict::pass;
    case InspectionSummary::out_of_tolerance: return ProductionVerdict::fail;
    case InspectionSummary::indeterminate:
    case InspectionSummary::incomplete: return ProductionVerdict::hold;
    }
    return ProductionVerdict::hold;
}

std::string ProductionCertificate::serialize() const {
    std::string text("carto.production-certificate.v1");
    text += "\nprovider " + provider_id;
    text += "\ngenerator " + generator;
    text += "\nversion " + std::to_string(version);
    text += "\nrecipe " + recipe_digest.hex();
    text += "\noutput " + output_digest.hex();
    text += "\nrequirements " + requirements_document + ' ' + std::to_string(requirements_revision) +
            ' ' + requirements_digest.hex();
    text += "\ninspection " + report_digest.hex();
    text += "\nsummary ";
    text += inspection_summary_name(summary);
    text += "\nverdict ";
    text += production_verdict_name(verdict);
    text += "\ndisposition pending_review\nend\n";
    return text;
}

assets::Sha256Digest ProductionCertificate::digest() const {
    const auto text = serialize();
    return assets::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

core::Result<CertifiedAsset> certify_generated_asset(
    ProceduralGeneratorProvider& provider,
    const AssetRecipe& recipe,
    const InspectionRequirements& requirements,
    const GenerationLimits& limits) {
    using R = core::Result<CertifiedAsset>;
    if (!is_recipe_token(provider.provider_id())) {
        return R::failure(core::Diagnostic(core::ErrorCode::invalid_argument,
                                           "provider id must be a recipe token to be certified"));
    }
    auto asset = generate_asset(provider, recipe, limits);
    if (!asset) return R::failure(asset.error());
    auto report = inspect_generated_asset(requirements, asset.value(), limits);
    if (!report) return R::failure(report.error());

    CertifiedAsset certified{std::move(asset.value()), std::move(report.value()), {}};
    auto& certificate = certified.certificate;
    const auto& receipt = certified.asset.receipt;
    certificate.provider_id = receipt.provider_id;
    certificate.generator = receipt.generator;
    certificate.version = receipt.version;
    certificate.recipe_digest = receipt.recipe_digest;
    certificate.output_digest = receipt.output_digest;
    certificate.requirements_document = certified.report.document_id;
    certificate.requirements_revision = certified.report.revision;
    certificate.requirements_digest = certified.report.requirements_digest;
    certificate.report_digest = certified.report.digest();
    certificate.summary = certified.report.summary;
    certificate.verdict = verdict_for(certified.report.summary);
    return R::success(std::move(certified));
}

core::Result<void> verify_production_certificate(
    std::string_view certificate_text,
    ProceduralGeneratorProvider& provider,
    const AssetRecipe& recipe,
    const InspectionRequirements& requirements,
    const GenerationLimits& limits) {
    auto certified = certify_generated_asset(provider, recipe, requirements, limits);
    if (!certified) return core::Result<void>::failure(certified.error());
    if (certified.value().certificate.serialize() != certificate_text) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "production certificate does not match a fresh generation and inspection"));
    }
    return core::Result<void>::success();
}

} // namespace carto::procedural
