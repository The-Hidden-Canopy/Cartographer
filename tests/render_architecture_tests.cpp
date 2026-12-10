#include <carto/assets/texture.hpp>
#include <carto/gpu/handles.hpp>
#include <carto/gpu/lifetime.hpp>
#include <carto/gpu/rhi.hpp>
#include <carto/render/material.hpp>
#include <carto/render/gpu_plan.hpp>
#include <carto/render/lighting.hpp>
#include <carto/render/render_request.hpp>
#include <carto/render/temporal.hpp>
#include <carto/render/viewport.hpp>
#include <carto/render_graph/graph.hpp>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {

class TestFailure final : public std::runtime_error {
public:
    explicit TestFailure(const std::string& message) : std::runtime_error(message) {}
};

#define REQUIRE(condition)                                                               \
    do {                                                                                 \
        if (!(condition)) {                                                              \
            throw TestFailure(std::string("requirement failed: ") + #condition);         \
        }                                                                                \
    } while (false)

using carto::core::ErrorCode;
using carto::gpu::Format;
using carto::render_graph::Access;
using carto::render_graph::GraphBuilder;
using carto::render_graph::PassDesc;
using carto::render_graph::PipelineStage;
using carto::render_graph::ResourceDesc;
using carto::render_graph::ResourceKind;
using carto::render_graph::ResourceUsage;

static_assert(!std::is_convertible_v<carto::gpu::BufferHandle, carto::gpu::TextureHandle>);
static_assert(sizeof(carto::gpu::BufferHandle) == sizeof(std::uint64_t));

void generational_registries_reject_stale_handles() {
    struct TestBufferTag;
    carto::gpu::Registry<TestBufferTag, int> registry;

    const auto first = registry.insert(7);
    REQUIRE(first);
    REQUIRE(registry.size() == 1U);
    const auto resolved = registry.resolve(first.value());
    REQUIRE(resolved);
    REQUIRE(*resolved.value() == 7);

    REQUIRE(registry.remove(first.value()));
    REQUIRE(registry.size() == 0U);
    const auto stale = registry.resolve(first.value());
    REQUIRE(!stale);
    REQUIRE(stale.error().code == ErrorCode::stale_data);

    const auto second = registry.insert(9);
    REQUIRE(second);
    REQUIRE(second.value().index == first.value().index);
    REQUIRE(second.value().generation != first.value().generation);
    REQUIRE(*registry.resolve(second.value()).value() == 9);
    REQUIRE(registry.remove(second.value()));
}

void deferred_destruction_waits_for_completed_submission() {
    carto::gpu::DeferredDestructionQueue queue;
    auto resource = std::make_shared<int>(42);
    const std::weak_ptr<int> observation = resource;
    REQUIRE(queue.retire(8U, resource));
    resource.reset();
    REQUIRE(queue.pending_count() == 1U);
    REQUIRE(queue.collect(7U) == 0U);
    REQUIRE(queue.pending_count() == 1U);
    REQUIRE(!observation.expired());
    REQUIRE(queue.collect(8U) == 1U);
    REQUIRE(queue.pending_count() == 0U);
    REQUIRE(observation.expired());
    REQUIRE(!queue.retire(9U, std::shared_ptr<int>{}));
}

void exact_rhi_descriptors_reject_ambiguous_intent() {
    const carto::gpu::BufferDesc vertex_buffer{
        4096U,
        carto::gpu::MemoryClass::device_local,
        carto::gpu::BufferUsage::vertex | carto::gpu::BufferUsage::transfer_destination,
    };
    REQUIRE(carto::gpu::validate(vertex_buffer));
    REQUIRE(!carto::gpu::validate(carto::gpu::BufferDesc{}));

    const carto::gpu::TextureDesc hdr_color{
        512U,
        512U,
        1U,
        1U,
        1U,
        Format::rgba16_float,
        carto::gpu::TextureDimension::texture_2d,
        carto::gpu::TextureUsage::sampled |
            carto::gpu::TextureUsage::color_attachment |
            carto::gpu::TextureUsage::transfer_source,
    };
    REQUIRE(carto::gpu::validate(hdr_color));

    auto invalid_depth = hdr_color;
    invalid_depth.format = Format::depth32_float;
    REQUIRE(!carto::gpu::validate(invalid_depth));

    carto::gpu::SamplerDesc sampler;
    sampler.anisotropy = true;
    sampler.max_anisotropy = 16.0F;
    sampler.compare = true;
    REQUIRE(carto::gpu::validate(sampler));
    sampler.anisotropy = false;
    REQUIRE(!carto::gpu::validate(sampler));

    carto::gpu::DeviceCapabilities capabilities;
    capabilities.graphics_queue = true;
    capabilities.timestamp_queries = true;
    capabilities.fp16_color_attachment = true;
    capabilities.max_texture_dimension_2d = 16384U;
    capabilities.max_sampler_anisotropy = 16.0F;
    capabilities.max_color_attachments = 8U;
    REQUIRE(carto::gpu::validate(capabilities));
}

void pipeline_contract_uses_resolved_shader_stages() {
    using namespace carto::gpu;
    ShaderRegistry shaders;
    auto add = [&](ShaderStage stage) {
        const auto handle = shaders.insert(ShaderDesc{"contract.fixture",stage,"main",{1}});
        REQUIRE(handle);return handle.value();
    };
    const auto cs=add(ShaderStage::compute),vs=add(ShaderStage::vertex),fs=add(ShaderStage::fragment);
    const std::array compute_stage{ShaderStage::compute};
    const std::array graphics_stages{ShaderStage::vertex,ShaderStage::fragment};
    PipelineDesc compute;
    compute.debug_name="contract.compute";compute.shaders={cs};
    compute.color_format=compute.depth_format=Format::unknown;
    compute.descriptor_bindings={{0,0,ShaderStage::compute},{0,1,ShaderStage::compute}};
    compute.sampled_texture_count=1;compute.push_constant_bytes=32;
    // Legacy raster defaults are irrelevant to compute. No dummy attachment.
    REQUIRE(validate(compute,compute_stage));
    REQUIRE(!validate(compute)); // unresolved opaque handles cannot claim compute
    auto default_attachments=compute;default_attachments.color_format=Format::rgba16_float;
    default_attachments.depth_format=Format::depth32_float;
    REQUIRE(validate(default_attachments,compute_stage)); // ignored, never fake PSO attachments
    REQUIRE(!validate(default_attachments)); // binding visibility still rejects compute as graphics
    auto invalid=compute;invalid.sample_count=0;REQUIRE(!validate(invalid,compute_stage));
    invalid=compute;invalid.vertex_stride_bytes=16;
    invalid.vertex_attributes={{"POSITION",0,VertexFormat::float4,0,0}};
    REQUIRE(!validate(invalid,compute_stage));
    invalid=compute;invalid.shaders.front()={};REQUIRE(!validate(invalid,compute_stage));
    invalid=compute;invalid.push_constant_bytes=260;REQUIRE(!validate(invalid,compute_stage));
    invalid=compute;invalid.descriptor_bindings.push_back({0,0,ShaderStage::compute});
    REQUIRE(!validate(invalid,compute_stage));
    invalid=compute;invalid.sampled_texture_count=3;REQUIRE(!validate(invalid,compute_stage));
    invalid=compute;invalid.descriptor_bindings[0].stages=ShaderStage::fragment;
    REQUIRE(!validate(invalid,compute_stage));
    REQUIRE(!validate(compute,std::span<const ShaderStage>{}));
    REQUIRE(!validate(compute,graphics_stages));
    const std::array invalid_stage{ShaderStage::vertex|ShaderStage::compute};
    REQUIRE(!validate(compute,invalid_stage));
    PipelineDesc graphics;
    graphics.debug_name="contract.graphics";graphics.shaders={vs,fs};
    graphics.vertex_stride_bytes=16;
    graphics.vertex_attributes={{"POSITION",0,VertexFormat::float4,0,0}};
    REQUIRE(validate(graphics));REQUIRE(validate(graphics,graphics_stages));
    invalid=graphics;invalid.color_format=Format::unknown;
    REQUIRE(!validate(invalid));REQUIRE(!validate(invalid,graphics_stages));
    invalid=graphics;invalid.color_format=Format::depth32_float;
    REQUIRE(!validate(invalid,graphics_stages));
    invalid=graphics;invalid.sample_count=0;REQUIRE(!validate(invalid,graphics_stages));
    invalid=graphics;invalid.depth_format=Format::unknown;REQUIRE(!validate(invalid,graphics_stages));
    invalid.depth_test=false;REQUIRE(!validate(invalid,graphics_stages)); // depth write remains enabled
    invalid=graphics;invalid.vertex_stride_bytes=4;REQUIRE(!validate(invalid,graphics_stages));
    invalid=graphics;invalid.descriptor_bindings={{0,0,ShaderStage::compute}};
    REQUIRE(!validate(invalid,graphics_stages));
    const std::array mixed{ShaderStage::vertex,ShaderStage::compute};
    REQUIRE(!validate(graphics,mixed));
    const std::array duplicate{ShaderStage::vertex,ShaderStage::vertex};
    REQUIRE(!validate(graphics,duplicate));
}

void texture_material_and_render_contracts_preserve_fidelity() {
    carto::assets::TextureAsset base_color{
        1U,
        "brick.base-color",
        1024U,
        1024U,
        carto::assets::TextureDimension::texture_2d,
        carto::assets::TextureSemantic::base_color,
        carto::assets::ColorSpace::srgb,
        carto::assets::PixelFormat::rgba8,
        {{1024U, 1024U, 4096U}, {512U, 512U, 1024U}},
        std::nullopt,
    };
    REQUIRE(base_color.validate());
    base_color.color_space = carto::assets::ColorSpace::linear;
    REQUIRE(!base_color.validate());

    carto::render::StandardMaterial material;
    material.base_color_factor = {1.0, 0.8, 0.6, 1.0};
    material.metallic = 0.15;
    material.roughness = 0.25;
    material.emissive_factor = {0.1, 0.05, 0.0};
    material.emissive_strength = 0.5;
    material.dielectric_f0 = 0.08;
    material.clearcoat = 0.8;
    material.clearcoat_roughness = 0.2;
    REQUIRE(material.validate());

    {
        auto glass = material;
        glass.metallic = 0;
        const carto::render::PbrSurface surface;
        const carto::render::PbrLight light{{0, 0, 1}, {1, 1, 1}};
        const auto opaque = carto::render::evaluate_pbr_reference(glass, surface, light);
        glass.transmission = 1;
        const auto transmissive = carto::render::evaluate_pbr_reference(glass, surface, light);
        REQUIRE(opaque && transmissive && opaque.value().direct_diffuse.x > 0);
        REQUIRE(transmissive.value().direct_diffuse.x == 0);
        REQUIRE(std::abs(transmissive.value().direct_specular.x - opaque.value().direct_specular.x) < 1e-12);
    }
    {
        auto brushed = material;
        brushed.anisotropy = .7;
        carto::render::PbrSurface surface;
        const carto::render::PbrLight angled{{.6, 0, .8}, {1, 1, 1}};
        REQUIRE(carto::render::evaluate_pbr_reference(brushed, surface, angled));
        surface.anisotropy_tangent = carto::core::Vec4d{1, 0, 0, 1};
        const auto first = carto::render::evaluate_pbr_reference(brushed, surface, angled);
        REQUIRE(first);
        brushed.anisotropy_rotation = 1.0;
        const auto rotated = carto::render::evaluate_pbr_reference(brushed, surface, angled);
        REQUIRE(rotated);
        REQUIRE(std::abs(first.value().direct_specular.x - rotated.value().direct_specular.x) > 1e-6);
        surface.anisotropy_tangent->w = 0;
        REQUIRE(!carto::render::evaluate_pbr_reference(brushed, surface, angled));
        surface.anisotropy_tangent = carto::core::Vec4d{
            std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), 0, 1};
        REQUIRE(!carto::render::evaluate_pbr_reference(brushed, surface, angled));
    }

    const auto evaluation = carto::render::evaluate_pbr_reference(
        material,
        carto::render::PbrSurface{
            {0.0, 0.0, 1.0},
            {0.0, 0.0, 1.0},
            {0.2, 0.2, 0.2},
            {0.4, 0.4, 0.4},
            {0.5, 0.1},
        },
        carto::render::PbrLight{{0.0, 0.0, 1.0}, {20.0, 20.0, 20.0}});
    REQUIRE(evaluation);
    REQUIRE(evaluation.value().hdr_color.x > 1.0);
    REQUIRE(evaluation.value().clearcoat_specular.x > 0.0);
    const auto mapped = carto::render::tone_map(
        evaluation.value().hdr_color, carto::render::ToneMapMode::aces_fitted);
    REQUIRE(mapped);
    REQUIRE(mapped.value().x >= 0.0 && mapped.value().x <= 1.0);
    const auto environment_only = carto::render::evaluate_pbr_reference(
        material,
        carto::render::PbrSurface{
            {0.0, 0.0, 1.0},
            {0.0, 0.0, 1.0},
            {0.4, 0.4, 0.4},
            {0.2, 0.2, 0.2},
            {0.5, 0.1},
        },
        carto::render::PbrLight{{0.0, 0.0, -1.0}, {20.0, 20.0, 20.0}});
    REQUIRE(environment_only);
    REQUIRE(environment_only.value().direct_diffuse.x == 0.0);
    REQUIRE(environment_only.value().ibl_diffuse.x > 0.0);

    carto::render::RenderRequest request{
        carto::core::Revision{12U},
        carto::scene::ObjectId{7U},
        {7680U, 4320U},
        carto::render::RenderQualityProfile::final_high,
        32U,
        carto::render::OutputFormat::exr,
        false,
        false,
        {carto::render::CaptureResource::linear_hdr_color},
    };
    REQUIRE(request.validate());
    REQUIRE(request.resolve().value().samples == 32U);
    request.transparent_background = true;
    request.output = carto::render::OutputFormat::png;
    REQUIRE(!request.validate());
}

void shadow_and_temporal_reference_contracts_preserve_boundaries() {
    const std::vector<float> depth = {0.2F, 0.8F, 0.8F, 0.8F};
    const auto shadowed = carto::render::evaluate_shadow_reference(
        depth, 2U, 2U, 0.0F, 0.0F, 0.5F, carto::render::ShadowKernel{0U, 0.0F});
    REQUIRE(shadowed);
    REQUIRE(shadowed.value().visibility == 0.0F);
    REQUIRE(shadowed.value().taps == 1U);

    const auto lit = carto::render::evaluate_shadow_reference(
        depth, 2U, 2U, 1.0F, 1.0F, 0.5F, carto::render::ShadowKernel{0U, 0.0F});
    REQUIRE(lit);
    REQUIRE(lit.value().visibility == 1.0F);

    const auto filtered = carto::render::evaluate_shadow_reference(
        depth, 2U, 2U, 0.0F, 0.0F, 0.5F, carto::render::ShadowKernel{1U, 0.0F});
    REQUIRE(filtered);
    REQUIRE(filtered.value().taps == 9U);
    REQUIRE(std::abs(filtered.value().visibility - (5.0F / 9.0F)) < 0.001F);

    auto invalid_depth = depth;
    invalid_depth.front() = std::numeric_limits<float>::quiet_NaN();
    const auto rejected_shadow = carto::render::evaluate_shadow_reference(
        invalid_depth, 2U, 2U, 0.5F, 0.5F, 0.5F);
    REQUIRE(!rejected_shadow);
    REQUIRE(rejected_shadow.error().code == ErrorCode::validation_failed);

    const std::vector<float> current = {
        1.0F, 1.0F, 1.0F, 1.0F,
        0.2F, 0.2F, 0.2F, 1.0F,
    };
    const std::vector<float> history = {
        0.0F, 0.0F, 0.0F, 1.0F,
        1.0F, 1.0F, 1.0F, 1.0F,
    };
    const std::vector<float> motion = {0.0F, 2.0F};
    const auto temporal = carto::render::resolve_temporal_reference({
        carto::core::Revision{4U},
        carto::core::Revision{4U},
        2U,
        1U,
        current,
        history,
        motion,
        true,
        false,
        0.5F,
        2.0F,
        1.0F,
        {},
        {},
    });
    REQUIRE(temporal);
    REQUIRE(temporal.value().history_used);
    REQUIRE(temporal.value().rejected_pixels == 1U);
    REQUIRE(std::abs(temporal.value().rgba[0] - 0.5F) < 0.001F);
    REQUIRE(std::abs(temporal.value().rgba[4] - current[4]) < 0.001F);

    const auto stale_temporal = carto::render::resolve_temporal_reference({
        carto::core::Revision{5U},
        carto::core::Revision{4U},
        2U,
        1U,
        current,
        history,
        {},
        true,
        false,
        0.9F,
        0.25F,
        1.0F,
        {},
        {},
    });
    REQUIRE(stale_temporal);
    REQUIRE(!stale_temporal.value().history_used);
    REQUIRE(stale_temporal.value().rgba == current);

    const auto invalid_temporal = carto::render::resolve_temporal_reference({
        carto::core::Revision{4U},
        carto::core::Revision{4U},
        2U,
        1U,
        current,
        history,
        motion,
        true,
        false,
        1.5F,
        0.25F,
        1.0F,
        {},
        {},
    });
    REQUIRE(!invalid_temporal);
    REQUIRE(invalid_temporal.error().code == ErrorCode::invalid_argument);

    const std::vector<std::uint64_t> current_identity = {11U, 22U};
    const std::vector<std::uint64_t> history_identity = {11U, 99U};
    const auto identity_temporal = carto::render::resolve_temporal_reference({
        carto::core::Revision{4U},
        carto::core::Revision{4U},
        2U,
        1U,
        current,
        history,
        {},
        true,
        false,
        0.5F,
        2.0F,
        1.0F,
        current_identity,
        history_identity,
    });
    REQUIRE(identity_temporal);
    REQUIRE(identity_temporal.value().history_used);
    REQUIRE(identity_temporal.value().identity_rejected_pixels == 1U);
    REQUIRE(std::abs(identity_temporal.value().rgba[0] - 0.5F) < 0.001F);
    REQUIRE(identity_temporal.value().rgba[4] == current[4]);

    const auto missing_history_identity = carto::render::resolve_temporal_reference({
        carto::core::Revision{4U},
        carto::core::Revision{4U},
        2U,
        1U,
        current,
        history,
        {},
        true,
        false,
        0.5F,
        2.0F,
        1.0F,
        current_identity,
        {},
    });
    REQUIRE(!missing_history_identity);
    REQUIRE(missing_history_identity.error().code == ErrorCode::invalid_argument);
}

void gpu_plan_attaches_explicit_kernel_intents_to_each_pass() {
    const carto::render::RenderRequest request{
        carto::core::Revision{8U},
        carto::scene::ObjectId{3U},
        {1280U, 720U},
        carto::render::RenderQualityProfile::interactive,
        0U,
        carto::render::OutputFormat::png,
        false,
        false,
        {},
    };
    const auto plan = carto::render::prepare_gpu_render_plan(request, true, false);
    REQUIRE(plan);
    REQUIRE(plan.value().kernels.size() == 5U);
    REQUIRE(plan.value().kernels.size() == plan.value().graph.pass_order.size());
    for (const auto& kernel : plan.value().kernels) {
        REQUIRE(kernel.pass);
        REQUIRE(carto::device::validate(kernel.contract));
        REQUIRE(kernel.contract.requested_arithmetic == "fp32");
        REQUIRE(!kernel.contract.fallback_allowed);
    }

    const carto::render::RenderRequest identity_request{
        carto::core::Revision{9U},
        carto::scene::ObjectId{3U},
        {1280U, 720U},
        carto::render::RenderQualityProfile::reference,
        0U,
        carto::render::OutputFormat::png,
        false,
        false,
        {carto::render::CaptureResource::surface_identity},
    };
    const auto identity_plan = carto::render::prepare_gpu_render_plan(
        identity_request, true, true);
    REQUIRE(identity_plan);
    REQUIRE(identity_plan.value().surface_identity.has_value());
    REQUIRE(identity_plan.value().history_surface_identity.has_value());
    REQUIRE(identity_plan.value().graph.pass_order.size() == 5U);
}

ResourceDesc make_buffer(std::string name, std::uint32_t alias_group = 0U) {
    ResourceDesc descriptor;
    descriptor.name = std::move(name);
    descriptor.kind = ResourceKind::buffer;
    descriptor.alias_group = alias_group;
    descriptor.bytes = 1024U;
    return descriptor;
}

ResourceDesc make_texture(std::string name, bool imported, Format format,
                          std::uint32_t alias_group = 0U) {
    ResourceDesc descriptor;
    descriptor.name = std::move(name);
    descriptor.kind = ResourceKind::texture;
    descriptor.imported = imported;
    descriptor.alias_group = alias_group;
    descriptor.width = 640U;
    descriptor.height = 480U;
    descriptor.depth = 1U;
    descriptor.layers = 1U;
    descriptor.mip_levels = 1U;
    descriptor.format = format;
    return descriptor;
}

void valid_graph_compiles_with_write_barriers() {
    GraphBuilder graph;
    const auto color = graph.create_resource(
        make_texture("swapchain", true, Format::rgba8_unorm));
    const auto vertices = graph.create_resource(make_buffer("vertices"));
    REQUIRE(color);
    REQUIRE(vertices);

    REQUIRE(graph.add_pass(PassDesc{
        "upload",
        {ResourceUsage{vertices.value(), Access::write, PipelineStage::copy}},
    }));
    REQUIRE(graph.add_pass(PassDesc{
        "draw",
        {
            ResourceUsage{vertices.value(), Access::read, PipelineStage::vertex},
            ResourceUsage{color.value(), Access::write, PipelineStage::color_output},
        },
    }));
    REQUIRE(graph.add_pass(PassDesc{
        "present",
        {ResourceUsage{color.value(), Access::write, PipelineStage::present}},
    }));

    const auto compiled = graph.compile();
    REQUIRE(compiled);
    REQUIRE(compiled.value().pass_order.size() == 3U);
    REQUIRE(compiled.value().barriers.size() == 2U);
    REQUIRE(compiled.value().lifetimes.size() == 2U);
}

void graph_rejects_invalid_descriptors_and_hazards() {
    GraphBuilder invalid_descriptor_graph;
    auto invalid_buffer = make_buffer("invalid");
    invalid_buffer.format = Format::rgba8_unorm;
    const auto invalid_resource = invalid_descriptor_graph.create_resource(invalid_buffer);
    REQUIRE(!invalid_resource);
    REQUIRE(invalid_resource.error().code == ErrorCode::invalid_argument);

    GraphBuilder read_before_write_graph;
    const auto transient = read_before_write_graph.create_resource(make_buffer("transient"));
    REQUIRE(transient);
    REQUIRE(read_before_write_graph.add_pass(PassDesc{
        "read too early",
        {ResourceUsage{transient.value(), Access::read, PipelineStage::vertex}},
    }));
    const auto read_before_write = read_before_write_graph.compile();
    REQUIRE(!read_before_write);
    REQUIRE(read_before_write.error().code == ErrorCode::validation_failed);

    GraphBuilder duplicate_usage_graph;
    const auto duplicate_resource = duplicate_usage_graph.create_resource(make_buffer("duplicate"));
    REQUIRE(duplicate_resource);
    const auto duplicate_pass = duplicate_usage_graph.add_pass(PassDesc{
        "duplicate usage",
        {
            ResourceUsage{duplicate_resource.value(), Access::write, PipelineStage::copy},
            ResourceUsage{duplicate_resource.value(), Access::read, PipelineStage::vertex},
        },
    });
    REQUIRE(!duplicate_pass);
    REQUIRE(duplicate_pass.error().code == ErrorCode::validation_failed);

    GraphBuilder stage_graph;
    const auto depth = stage_graph.create_resource(
        make_texture("depth", false, Format::depth24_stencil8));
    REQUIRE(depth);
    const auto wrong_stage = stage_graph.add_pass(PassDesc{
        "wrong stage",
        {ResourceUsage{depth.value(), Access::write, PipelineStage::color_output}},
    });
    REQUIRE(!wrong_stage);
    REQUIRE(wrong_stage.error().code == ErrorCode::validation_failed);
}

void graph_rejects_overlapping_alias_lifetimes() {
    GraphBuilder graph;
    const auto first = graph.create_resource(make_buffer("first", 11U));
    const auto second = graph.create_resource(make_buffer("second", 11U));
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(graph.add_pass(PassDesc{
        "write first",
        {ResourceUsage{first.value(), Access::write, PipelineStage::compute}},
    }));
    REQUIRE(graph.add_pass(PassDesc{
        "overlap",
        {
            ResourceUsage{first.value(), Access::read, PipelineStage::compute},
            ResourceUsage{second.value(), Access::write, PipelineStage::compute},
        },
    }));

    const auto compiled = graph.compile();
    REQUIRE(!compiled);
    REQUIRE(compiled.error().code == ErrorCode::validation_failed);
}

void offscreen_viewport_tracks_generation_and_declares_canonical_targets() {
    const auto invalid = carto::render::OffscreenViewport::create({});
    REQUIRE(!invalid);
    REQUIRE(invalid.error().code == ErrorCode::invalid_argument);

    const auto created = carto::render::OffscreenViewport::create({
        .width = 640U,
        .height = 480U,
        .selection_id = true,
        .normal = true,
    });
    REQUIRE(created);
    auto viewport = created.value();
    REQUIRE(viewport.generation().value == 1U);

    const auto unchanged = viewport.resize(viewport.description());
    REQUIRE(unchanged);
    REQUIRE(!unchanged.value().changed);
    REQUIRE(unchanged.value().before == unchanged.value().after);

    const auto resized = viewport.resize({
        .width = 1280U,
        .height = 720U,
        .selection_id = true,
        .normal = false,
    });
    REQUIRE(resized);
    REQUIRE(resized.value().changed);
    REQUIRE(resized.value().before.value == 1U);
    REQUIRE(resized.value().after.value == 2U);
    REQUIRE(viewport.description().width == 1280U);
    REQUIRE(viewport.description().height == 720U);

    GraphBuilder graph;
    const auto resources = viewport.declare_resources(graph);
    REQUIRE(resources);
    REQUIRE(resources.value().color);
    REQUIRE(resources.value().depth);
    REQUIRE(resources.value().selection_id.has_value());
    REQUIRE(!resources.value().normal.has_value());
    REQUIRE(graph.resource_count() == 3U);
}

} // namespace

int main() {
    try {
        generational_registries_reject_stale_handles();
        deferred_destruction_waits_for_completed_submission();
        exact_rhi_descriptors_reject_ambiguous_intent();
        pipeline_contract_uses_resolved_shader_stages();
        texture_material_and_render_contracts_preserve_fidelity();
        shadow_and_temporal_reference_contracts_preserve_boundaries();
        gpu_plan_attaches_explicit_kernel_intents_to_each_pass();
        valid_graph_compiles_with_write_barriers();
        graph_rejects_invalid_descriptors_and_hazards();
        graph_rejects_overlapping_alias_lifetimes();
        offscreen_viewport_tracks_generation_and_declares_canonical_targets();
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
    return 0;
}
