#include "authoring_shader.hpp"
#include <carto/d3d12/device.hpp>
#include <carto/device_ir/command.hpp>

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace carto;
template<class T> T take(core::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return std::move(result.value());
}
void okay(core::Result<void> result) {
    if (!result) throw std::runtime_error(result.error().message);
}
void check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
using Packet = std::array<std::array<float, 4>, 64>;

void execute_packet_boundaries() {
    auto device = take(d3d12::D3D12Device::create({{}, false, true}));
    const std::string shader = std::string(carto_authoring_surface_source) + R"(
        float4 VSMain(uint id : SV_VertexID) : SV_POSITION {
            const float2 p[3] = {float2(-1,-1), float2(-1,3), float2(3,-1)};
            return float4(p[id],0,1);
        }
        float4 PSMain(float4 position : SV_POSITION) : SV_TARGET {
            EvaluatedMaterial m = evaluate_material(float2(.5,.5),float2(0,0),float4(1,1,1,1),
                float3(0,0,0),float4(0,.5,1,1),.04);
            return m.valid ? float4(m.transmission,m.ior,m.thickness,1) : float4(-1,0,0,1);
        }
    )";
    const auto vs = take(device->create_shader(take(d3d12::compile_hlsl(
        {"packet.test.vs", gpu::ShaderStage::vertex, "VSMain", "packet-test.hlsl", shader, true, false}))));
    const auto ps = take(device->create_shader(take(d3d12::compile_hlsl(
        {"packet.test.ps", gpu::ShaderStage::fragment, "PSMain", "packet-test.hlsl", shader, true, false}))));
    gpu::PipelineDesc desc;
    desc.debug_name = "authoring.packet.boundaries";
    desc.shaders = {vs, ps};
    desc.depth_test = desc.depth_write = false;
    desc.cull_mode = gpu::CullMode::none;
    desc.color_format = gpu::Format::rgba32_float;
    desc.sampled_texture_count = 17;
    for (unsigned i = 0; i < desc.sampled_texture_count; ++i) desc.descriptor_bindings.push_back({0, i, gpu::ShaderStage::fragment});
    const auto pipeline = take(device->create_pipeline(desc));
    const auto sampler = take(device->create_sampler({}));
    const auto vertices = take(device->create_buffer({48, gpu::MemoryClass::upload, gpu::BufferUsage::vertex}));
    const std::array<float, 12> dummy{};
    okay(device->write_buffer(vertices, 0, {reinterpret_cast<const std::uint8_t*>(dummy.data()), sizeof(dummy)}));
    device_ir::DeviceCommandStream vertex_transition;
    vertex_transition.append(device_ir::CmdTransitionResource{{vertices}, device_ir::ResourceState::undefined,
                                                              device_ir::ResourceState::vertex_read});
    okay(device->wait(take(device->submit(vertex_transition))));

    const auto render = [&](const Packet &packet) {
        const auto upload = take(device->create_buffer({sizeof(packet), gpu::MemoryClass::upload, gpu::BufferUsage::transfer_source}));
        okay(device->write_buffer(upload, 0, {reinterpret_cast<const std::uint8_t*>(packet.data()), sizeof(packet)}));
        const auto texture = take(device->create_texture({32, 2, 1, 1, 1, gpu::Format::rgba32_float,
            gpu::TextureDimension::texture_2d, gpu::TextureUsage::sampled | gpu::TextureUsage::transfer_destination}));
        const auto target = take(device->create_texture({2, 2, 1, 1, 1, gpu::Format::rgba32_float,
            gpu::TextureDimension::texture_2d, gpu::TextureUsage::color_attachment | gpu::TextureUsage::transfer_source}));
        device_ir::DeviceCommandStream commands;
        commands.append(device_ir::CmdTransitionResource{{upload}, device_ir::ResourceState::undefined, device_ir::ResourceState::copy_source});
        commands.append(device_ir::CmdTransitionResource{{texture}, device_ir::ResourceState::undefined, device_ir::ResourceState::copy_destination});
        commands.append(device_ir::CmdCopyBufferToTexture{upload, texture, 0});
        commands.append(device_ir::CmdTransitionResource{{texture}, device_ir::ResourceState::copy_destination, device_ir::ResourceState::shader_read});
        commands.append(device_ir::CmdTransitionResource{{target}, device_ir::ResourceState::undefined, device_ir::ResourceState::render_target});
        commands.append(device_ir::CmdBeginRendering{target, {}});
        commands.append(device_ir::CmdSetViewport{0, 0, 2, 2, 0, 1});
        commands.append(device_ir::CmdSetScissor{0, 0, 2, 2});
        commands.append(device_ir::CmdBindPipeline{pipeline});
        commands.append(device_ir::CmdBindVertexBuffer{vertices, 0, 16});
        device_ir::CmdBindResources bindings;
        for (unsigned i = 0; i < desc.sampled_texture_count; ++i)
            bindings.bindings.push_back({0, i, {texture}, i == 0 ? std::optional{sampler} : std::nullopt});
        commands.append(std::move(bindings));
        commands.append(device_ir::CmdDraw{3});
        commands.append(device_ir::CmdEndRendering{});
        okay(device->wait(take(device->submit(commands))));
        const auto pixels = take(device->read_texture_rgba32f(target));
        okay(device->destroy_texture(target));
        okay(device->destroy_texture(texture));
        okay(device->destroy_buffer(upload));
        return pixels;
    };
    Packet valid{};
    valid[0] = {9, 0, 0, 0}; valid[3] = {0, .1F, 0, 0};
    valid[27] = {-1, -1, 0, 0};
    valid[24] = {.8F, 1.5F, .1F, .2F}; valid[25] = {1, 1, 1, .3F};
    const auto accepted = render(valid);
    check(accepted.size() == 16 && std::abs(accepted[0] - .8F) < 1e-6F &&
          std::abs(accepted[1] - 1.5F) < 1e-6F && std::abs(accepted[2] - .1F) < 1e-6F,
          "valid v9 optical packet did not execute");
    const auto rejected = [&](Packet bad, const char *message) {
        const auto pixels = render(bad);
        check(pixels.size() == 16 && pixels[0] == -1, message);
    };
    auto bad = valid; bad[0][0] = 1; rejected(bad, "legacy packet must be rejected by the v9 shader");
    bad = valid; bad[0][0] = 4; rejected(bad, "unknown packet version must be rejected");
    bad = valid; bad[0][1] = 13; bad[0][3] = 1; rejected(bad, "truncated instruction stream must be rejected");
    bad = valid; bad[0][1] = 129; rejected(bad, "excess instruction count must be rejected");
    bad = valid; bad[0][3] = 33; rejected(bad, "excess register count must be rejected");
    bad = valid; bad[24][1] = 9; rejected(bad, "invalid IOR must be rejected");
    bad = valid; bad[25][3] = std::numeric_limits<float>::quiet_NaN(); rejected(bad, "nonfinite optics must be rejected");
    bad = valid; bad[27][0] = 1; rejected(bad, "nonzero reserved data must be rejected");
    auto graph = valid;
    graph[0] = {9, 1, 0, 1}; graph[1] = {0, 0, 0, 0}; graph[2] = {-1, -1, -1, -1};
    graph[56] = {0, 0, 2, 0}; graph[57] = {0, 0, 0, 0}; graph[58] = {.5F, 0, 0, 0};
    check(render(graph)[0] > 0, "valid one-instruction graph must execute");
    bad = graph; bad[57][0] = 32; rejected(bad, "out-of-range destination register must be rejected");
    bad = graph; bad[57][1] = 1; rejected(bad, "input outside declared register bound must be rejected");
    bad = graph; bad[1][0] = 32; rejected(bad, "out-of-range output register must be rejected");
    bad = graph; bad[2][0] = -2; rejected(bad, "invalid optional output sentinel must be rejected");
    bad = graph; bad[56][0] = 5; rejected(bad, "unsupported instruction opcode must be rejected");
    bad = graph; bad[56][0] = .5F; rejected(bad, "fractional instruction opcode must be rejected");
    bad = graph; bad[56][0] = 6; rejected(bad, "reading an uninitialized graph register must be rejected");
    bad = graph; bad[0][3] = 2; bad[1][0] = 1; rejected(bad, "uninitialized graph output must be rejected");
    auto optical_graph = graph;
    optical_graph[27] = {0, -1, 0, 0};
    const auto accepted_optical = render(optical_graph);
    check(std::abs(accepted_optical[0] - .5F) < 1e-6F, "v9 graph must route its transmission output");
    auto optical_parameter = optical_graph; optical_parameter[56] = {2, 0, 10, 0};
    check(std::abs(render(optical_parameter)[0] - .8F) < 1e-6F, "v9 graph must read authored transmission parameter");
    bad = optical_graph; bad[0][1] = 2; bad[0][3] = 2; bad[27][0] = 1;
    bad[59] = {0, 0, 0, 0}; bad[60] = {1, 0, 0, 0}; bad[61] = {1.1F, 0, 0, 0};
    rejected(bad, "out-of-range optical output must be rejected independently of other channels");
    bad = optical_graph; bad[27][0] = 1; rejected(bad, "v9 optical output outside register bound must be rejected");
    bad = optical_graph; bad[27][0] = -2; rejected(bad, "v9 invalid optical sentinel must be rejected");
    bad = optical_graph; bad[27][2] = 1; rejected(bad, "v9 reserved lane must remain zero");
    bad = optical_graph; bad[0][3] = 2; bad[27][0] = 1; rejected(bad, "v9 uninitialized optical output must be rejected");
    auto channel = optical_graph;
    channel[0][1] = 2; channel[0][3] = 2; channel[27] = {1, -1, 0, 0};
    channel[56] = {1, 1, 0, 0}; channel[58] = {.1F, .2F, .3F, .4F};
    channel[59] = {10, 0, 0, 0}; channel[60] = {1, 0, 0, 0}; channel[61] = {2, 0, 0, 0};
    check(std::abs(render(channel)[0] - .3F) < 1e-6F, "v9 graph must extract the selected color channel");
    bad = channel; bad[61][0] = 4; rejected(bad, "channel index outside RGBA must be rejected");
    bad = channel; bad[61][0] = .5F; rejected(bad, "fractional channel index must be rejected");
    bad = channel; bad[60][1] = 1; rejected(bad, "uninitialized channel input must be rejected");
    bad = channel; bad[59][1] = 1; rejected(bad, "channel output must be scalar");
    okay(device->destroy_buffer(vertices));
    okay(device->destroy_sampler(sampler));
    okay(device->destroy_pipeline(pipeline));
    okay(device->destroy_shader(vs));
    okay(device->destroy_shader(ps));
    std::cout << "Native D3D12 v9 packet boundaries passed on "
              << device->identity().adapter_name << '\n';
}
}
int main() {
    try { execute_packet_boundaries(); return 0; }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
