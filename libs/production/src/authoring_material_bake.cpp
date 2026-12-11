#include <carto/production/authoring_material_bake.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <vector>
namespace carto::production {
template <class Bake, class Sample>
static core::Result<Bake> bake_material_impl(
    const AuthoringMaterialProgram& program, std::uint32_t resolution,
    AuthoringMaterialBakeDomain domain, std::uint32_t max_resolution,
    std::uint64_t texel_limit, std::uint64_t used_texels, std::uint64_t work_limit) {
    using Result=core::Result<Bake>;
    try {
        if(resolution < kMinAuthoringMaterialBakeResolution || resolution > max_resolution ||
           (resolution & (resolution - 1U)))
            throw std::runtime_error("material bake resolution must be a power of two from "+
                std::to_string(kMinAuthoringMaterialBakeResolution)+" through "+
                std::to_string(max_resolution));
        const auto count = std::uint64_t(resolution) * resolution;
        constexpr bool high_precision = std::is_same_v<Bake, AuthoringMaterialBake16>;
        // Budget all three optical maps even when absent, keeping admission
        // conservative before inspecting or allocating the packet payload.
        const std::uint64_t bytes_per_texel = (high_precision ? 40U : 28U) * sizeof(Sample) + 3U * sizeof(double);
        const std::uint64_t coordinate_bytes = std::uint64_t(resolution) * 2U * sizeof(double);
        if (used_texels > texel_limit || count > texel_limit - used_texels ||
            coordinate_bytes > work_limit || count > (work_limit - coordinate_bytes) / bytes_per_texel)
            throw std::runtime_error("material bake exceeds its texel or working-memory budget");
        if(!program.executable())
            return Result::failure({core::ErrorCode::invalid_argument,
                "material bake requires a compiled material program"});
        const auto coordinates=[&](double origin,double span) {
            const double end=origin+span;
            if(!std::isfinite(origin)||!std::isfinite(span)||span<=0.0||
                !std::isfinite(end)||std::abs(origin)>1e6||std::abs(end)>1e6||end<=origin)
                throw std::runtime_error("material bake domain requires bounded increasing finite UV endpoints");
            const double step=span/resolution;
            if(!std::isfinite(step)||step<=0.0)
                throw std::runtime_error("material bake domain has an unrepresentable UV derivative");
            std::vector<double> centers;
            centers.reserve(resolution);
            double previous=origin;
            for(unsigned i=0;i<resolution;++i) {
                const double center=origin+(i+.5)*step;
                if(!std::isfinite(center)||center<=previous||center>=end)
                    throw std::runtime_error("material bake domain collapses distinct UV pixel centers");
                centers.push_back(center);
                previous=center;
            }
            return centers;
        };
        const auto u=coordinates(domain.origin.x,domain.span.x);
        const auto v=coordinates(domain.origin.y,domain.span.y);
        const auto metadata=program.bake_metadata();
        if(!metadata)return Result::failure(metadata.error());
        const bool graph_transmission = metadata.value().graph_transmission;
        const bool graph_anisotropy = metadata.value().graph_anisotropy;
        auto optical_present = metadata.value().optical_maps;
        optical_present[0] = optical_present[0] || graph_transmission;
        optical_present[2] = optical_present[2] || graph_anisotropy;
        if constexpr (!high_precision) {
            if (optical_present[0] || optical_present[1] || optical_present[2])
                return Result::failure({core::ErrorCode::unsupported,
                    "8-bit material bake cannot preserve optical texture maps; use the 16-bit bake"});
        }
        const double step_u=domain.span.x/resolution;
        const double step_v=domain.span.y/resolution;
        const auto sample=[&](unsigned x,unsigned y){return program.evaluate({{u[x],v[y]},{step_u,0},{0,step_v}});};
        Bake result;
        result.program_digest=metadata.value().digest;
        result.domain=domain;
        result.uv=program.uv_set().value_or(1);
        result.normal_mapping=metadata.value().base_normal_mapping;
        const auto texels=std::size_t(resolution)*resolution;
        for(auto& map:result.maps){map.width=map.height=resolution;map.pixels.resize(texels*4);}
        if (metadata.value().clearcoat_normal_mapping) {
            result.clearcoat_normal_map.emplace();
            result.clearcoat_normal_map->width = result.clearcoat_normal_map->height = resolution;
            result.clearcoat_normal_map->pixels.resize(texels * 4);
        }
        if constexpr (high_precision) {
            for (std::size_t i = 0; i < optical_present.size(); ++i) if (optical_present[i]) {
                result.optical_maps[i].emplace();
                auto& map = *result.optical_maps[i];
                map.width = map.height = resolution;
                map.pixels.resize(texels * 4);
            }
        }
        // Only emission depends on a global scale. Retain its exact linear
        // values instead of reevaluating the entire material program. The
        // scratch cost is 3 doubles per texel (24 MiB at 1024 squared), not
        // an unbounded cache of complete surface samples or graph registers.
        std::vector<std::array<double,3>> emission(texels);
        double emission_scale=1;
        const auto quantize=[](double v,bool color) {
            if(!std::isfinite(v)||v < -1e-7||v > 1.0000001)throw std::runtime_error("material bake channel outside supported range");
            v=std::clamp(v,0.,1.);
            if(color)v=v<=.0031308?12.92*v:1.055*std::pow(v,1./2.4)-.055;
            return static_cast<Sample>(std::lround(v*std::numeric_limits<Sample>::max()));
        };
        for(unsigned y=0;y<resolution;++y)for(unsigned x=0;x<resolution;++x) {
            const auto value=sample(x,y);if(!value)return Result::failure(value.error());
            const auto& s=value.value();const auto& m=s.material;
            const auto& n=s.tangent_normal;
            if(m.base_color_factor.x>1||m.base_color_factor.y>1||m.base_color_factor.z>1)
                throw std::runtime_error("HDR base color cannot be represented by the bounded UNORM material bake");
            const auto texel=std::size_t(y)*resolution+x;
            emission[texel]={m.emissive_factor.x*m.emissive_strength,
                m.emissive_factor.y*m.emissive_strength,m.emissive_factor.z*m.emissive_strength};
            for(const double radiance:emission[texel]) {
                if(!std::isfinite(radiance))throw std::runtime_error("material bake emission overflows");
                emission_scale=std::max(emission_scale,radiance);
            }
            if(x==resolution/2&&y==resolution/2)result.factors=m;
            const std::array<std::array<double,4>,6> channels{{
                {m.base_color_factor.x,m.base_color_factor.y,m.base_color_factor.z,m.base_color_factor.w},
                {1,m.roughness,m.metallic,1}, {(n.x+1)*.5,(n.y+1)*.5,(n.z+1)*.5,1},
                {s.ambient_occlusion,1,1,1},
                {0,0,0,1},
                {metadata.value().graph_clearcoat ? m.clearcoat :
                     (s.clearcoat_texels[0] ? (*s.clearcoat_texels[0])[0] : 1.0),
                 metadata.value().graph_clearcoat_roughness ? m.clearcoat_roughness :
                     (s.clearcoat_texels[1] ? (*s.clearcoat_texels[1])[1] : 1.0),0,1}}};
            for (std::size_t i = 0; i < s.clearcoat_texels.size(); ++i)
                if (metadata.value().clearcoat_maps[i] && !s.clearcoat_texels[i])
                    throw std::runtime_error("material clearcoat sample is missing its authored texture");
            const auto p=(std::size_t(y)*resolution+x)*4;
            for(unsigned map=0;map<6;++map) {
                if(map==4)continue;
                for(unsigned c=0;c<4;++c)
                    result.maps[map].pixels[p+c]=quantize(channels[map][c],map==0&&c<3);
            }
            if (result.clearcoat_normal_map) {
                if (!s.clearcoat_normal_mapped)
                    throw std::runtime_error("clearcoat normal sample missing from baked material");
                const auto coat_n = s.clearcoat_tangent_normal;
                const std::array<double,4> coat_normal{(coat_n.x+1)*.5, (coat_n.y+1)*.5, (coat_n.z+1)*.5, 1};
                for (unsigned c=0; c<4; ++c)
                    result.clearcoat_normal_map->pixels[p+c] = quantize(coat_normal[c], false);
            }
            if constexpr (high_precision) {
                for (std::size_t map = 0; map < optical_present.size(); ++map) {
                    if (!optical_present[map]) continue;
                    const bool generated = (map == 0 && graph_transmission) ||
                                           (map == 2 && graph_anisotropy);
                    if (!s.optical_texels[map] && !generated)
                        throw std::runtime_error("material optical sample is missing its authored texture");
                    auto optical_texel = s.optical_texels[map].value_or(
                        map == 2 ? std::array<double, 4>{1, .5, 1, 1}
                                 : std::array<double, 4>{1, 1, 1, 1});
                    // A graph-driven scalar may vary per pixel, so bake its
                    // final product with the source map and export factor 1.
                    // Preserve an anisotropy map's direction independently.
                    if (map == 0 && graph_transmission) optical_texel[0] = m.transmission;
                    if (map == 2 && graph_anisotropy) optical_texel[2] = m.anisotropy;
                    for (unsigned c = 0; c < 4; ++c)
                        result.optical_maps[map]->pixels[p+c] = quantize(optical_texel[c], false);
                }
            }
        }
        for(std::size_t texel=0;texel<texels;++texel) {
            for(unsigned c=0;c<3;++c)
                result.maps[4].pixels[texel*4+c]=quantize(emission[texel][c]/emission_scale,true);
            result.maps[4].pixels[texel*4+3]=std::numeric_limits<Sample>::max();
        }
        result.factors.base_color_factor={1,1,1,1};
        result.factors.roughness=result.factors.metallic=1;
        result.factors.normal_scale=result.factors.occlusion_strength=1;
        result.factors.emissive_factor={1,1,1};result.factors.emissive_strength=emission_scale;
        result.factors.clearcoat = metadata.value().graph_clearcoat ? 1 : metadata.value().material.clearcoat;
        result.factors.clearcoat_roughness = metadata.value().graph_clearcoat_roughness ? 1 : metadata.value().material.clearcoat_roughness;
        if (result.clearcoat_normal_map) result.factors.clearcoat_normal_scale=1;
        if constexpr (high_precision) {
            // Evaluation applies maps to these factors. Baked optical maps
            // contain pre-factor texels, so restore the authored scalars.
            const auto& authored = metadata.value().material;
            if (optical_present[0]) result.factors.transmission = graph_transmission ? 1 : authored.transmission;
            if (optical_present[1]) result.factors.thickness = authored.thickness;
            if (optical_present[2]) {
                result.factors.anisotropy = graph_anisotropy ? 1 : authored.anisotropy;
                result.factors.anisotropy_rotation = authored.anisotropy_rotation;
            }
        }
        return Result::success(std::move(result));
    } catch(const std::exception& e) {
        return Result::failure({core::ErrorCode::validation_failed,std::string("material bake: ")+e.what()});
    }
}
core::Result<AuthoringMaterialBake> bake_authoring_material(
    const AuthoringMaterialProgram& program, std::uint32_t resolution,
    AuthoringMaterialBakeDomain domain) {
    return bake_material_impl<AuthoringMaterialBake, std::uint8_t>(program, resolution, domain,
        kMaxAuthoringMaterialBakeResolution, kMaxAuthoringMaterialBakeTexels, 0,
        64ULL * 1024ULL * 1024ULL);
}
core::Result<AuthoringMaterialBake> bake_authoring_material(
    const AuthoringMaterialProgram& program, std::uint32_t resolution) {
    return bake_authoring_material(program,resolution,{});
}
core::Result<AuthoringMaterialBake16> bake_authoring_material16(
    const AuthoringMaterialProgram& program, std::uint32_t resolution,
    AuthoringMaterialBakeDomain domain, AuthoringMaterialBake16Budget budget) {
    using Result = core::Result<AuthoringMaterialBake16>;
    if (budget.max_texels == 0 || budget.max_texels > kMaxAuthoringMaterialBake16Texels ||
        budget.max_work_bytes == 0 || budget.max_work_bytes > kMaxAuthoringMaterialBake16WorkBytes)
        return Result::failure({core::ErrorCode::invalid_argument, "16-bit material bake budget is invalid"});
    return bake_material_impl<AuthoringMaterialBake16, std::uint16_t>(program, resolution, domain,
        kMaxAuthoringMaterialBake16Resolution, budget.max_texels, budget.used_texels, budget.max_work_bytes);
}
} // namespace carto::production
