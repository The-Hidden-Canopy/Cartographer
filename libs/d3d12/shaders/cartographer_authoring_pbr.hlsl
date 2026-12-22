// Cartographer forward PBR shader preparation.
//
// The native authoring-surface path uses t0..t4 for core maps, t11..t13
// for optical maps, and t14..t16 for clearcoat. Its compact b0 plus
// descriptor tables fit within 64 root DWORDs.

cbuffer PushConstants : register(b0)
{
    float4x4 view_projection;
    float4x4 model;
    // xyz is camera position (or authored orthographic view direction).
    // w is reserved for authored view/identity metadata, never exposure.
    float4 camera_position_and_view;
    float4 base_color_factor;
    float4 emissive_radiance_and_f0;
#ifndef CARTO_AUTHORING_SURFACE
    float4 surface_factors;
#endif
#ifdef CARTO_AUTHORING_SURFACE
    // Negative encodes -(1 + alpha cutoff); nonnegative means no mask.
    float surface_mask_state;
#else
    float4 light_direction_intensity;
#endif
#ifndef CARTO_AUTHORING_VIEWPORT
    float4 light_radiance_range;
#endif
    // The compact float2 keeps this descriptor-heavy root signature at the
    // D3D12 64-DWORD limit.
#ifndef CARTO_AUTHORING_SURFACE
    float2 clearcoat_factors;
#endif
};

bool material_alpha_masked() {
#ifdef CARTO_AUTHORING_SURFACE
    return surface_mask_state < 0.0;
#else
    return light_direction_intensity.w < 0.0;
#endif
}
float material_alpha_cutoff() {
#ifdef CARTO_AUTHORING_SURFACE
    return -surface_mask_state - 1.0;
#else
    return -light_direction_intensity.w;
#endif
}

#ifndef CARTO_AUTHORING_SURFACE
Texture2D<float4> base_color_texture : register(t0);
Texture2D<float4> metallic_roughness_texture : register(t1);
Texture2D<float4> normal_texture : register(t2);
Texture2D<float4> occlusion_texture : register(t3);
Texture2D<float4> emissive_texture : register(t4);
#endif
SamplerState linear_clamp_sampler : register(s0);
#ifdef CARTO_AUTHORING_VIEWPORT
// Immutable small lighting packet and spatial depth map. Keeping light-space
// data out of per-draw constants leaves the full surface root signature <=64.
Texture2D<float4> authoring_lighting : register(t6);
Texture2D<float> authoring_shadow : register(t7);
#ifdef CARTO_SCENE_REFRACTION
// Slots 9/10 are reserved for scene copies; material maps occupy 11..16.
Texture2D<float4> refraction_color : register(t9);
Texture2D<float> refraction_depth : register(t10);
#endif
#ifdef CARTO_CONTACT_SHADOW
#ifdef CARTO_SCENE_REFRACTION
#error "contact shadows and scene refraction use separate pipelines"
#endif
// Opaque depth snapshot for VANTA's screen-space contact shadow. It shares the
// reserved scene-copy slot 10; material maps stay in 11..16.
Texture2D<float> contact_depth : register(t10);
#endif
float4 light_word(uint x) { return authoring_lighting.Load(int3(x,0,0)); }
// Word 3 w selects VANTA's photoreal lighting model (AuthoringLightingModel).
bool vanta_lighting() { return light_word(3).w==1; }
// VANTA contact-hardening filter: a 3x3 blocker search at the PCF radius sets
// the filter width from the receiver-to-blocker gap, so contact shadows stay
// sharp and soften with distance. Radius 1 is VANTA's 4x4 tent. Returns -1
// for invalid map depth, as shadow_visibility does.
float vanta_shadow_tap(int2 tap,int2 size,float2 uv,float receiver,float2 gradient,float bias,
    inout bool invalid_depth) {
    tap=clamp(tap,int2(0,0),size-1);
    float depth=authoring_shadow.Load(int3(tap,0));
    if(!isfinite(depth) || depth<0 || depth>1) { invalid_depth=true; return 1; }
    float r=receiver+dot(gradient,(float2(tap)+.5)/float2(size)-uv);
    return (r<0 || r>1 || r-bias<=depth)?1:0;
}
float vanta_shadow_visibility(float2 uv,float receiver,float2 gradient,float bias,int radius,int2 size) {
    bool invalid_depth=false;
    float2 texel=uv*float2(size)-.5,f=frac(texel);
    float lit=0;
    if(radius==1) {
        float wx[4]={1-f.x,1,1,f.x},wy[4]={1-f.y,1,1,f.y};
        [unroll] for(int y=0;y<4;++y) [unroll] for(int x=0;x<4;++x)
            lit+=vanta_shadow_tap(int2(floor(texel))+int2(x-1,y-1),size,uv,receiver,gradient,bias,
                invalid_depth)*wx[x]*wy[y];
        return invalid_depth ? -1 : lit/9;
    }
    float softness=float(radius),blockers=0,count=0;
    [unroll] for(int by=-1;by<=1;++by) [unroll] for(int bx=-1;bx<=1;++bx) {
        int2 tap=clamp(int2(round(texel+float2(bx,by)*softness)),int2(0,0),size-1);
        float depth=authoring_shadow.Load(int3(tap,0));
        if(!isfinite(depth) || depth<0 || depth>1) return -1;
        float r=receiver+dot(gradient,(float2(tap)+.5)/float2(size)-uv)-bias;
        if(depth<r) { blockers+=depth; ++count; }
    }
    if(count==0) return 1;
    float gap=max(receiver-bias-blockers/count,0);
    float width=clamp(softness*clamp(gap*18,.25,1),.45,softness);
    [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x) {
        float2 tap=texel+float2(x,y)*width;int2 base=int2(floor(tap));float2 w=frac(tap);
        lit+=vanta_shadow_tap(base,size,uv,receiver,gradient,bias,invalid_depth)*(1-w.x)*(1-w.y)+
             vanta_shadow_tap(base+int2(1,0),size,uv,receiver,gradient,bias,invalid_depth)*w.x*(1-w.y)+
             vanta_shadow_tap(base+int2(0,1),size,uv,receiver,gradient,bias,invalid_depth)*(1-w.x)*w.y+
             vanta_shadow_tap(base+int2(1,1),size,uv,receiver,gradient,bias,invalid_depth)*w.x*w.y;
    }
    return invalid_depth ? -1 : lit/9;
}
#ifdef CARTO_CONTACT_SHADOW
float4x4 contact_inverse(float4x4 m) {
    const float b00=m[0][0]*m[1][1]-m[0][1]*m[1][0],b01=m[0][0]*m[1][2]-m[0][2]*m[1][0];
    const float b02=m[0][0]*m[1][3]-m[0][3]*m[1][0],b03=m[0][1]*m[1][2]-m[0][2]*m[1][1];
    const float b04=m[0][1]*m[1][3]-m[0][3]*m[1][1],b05=m[0][2]*m[1][3]-m[0][3]*m[1][2];
    const float b06=m[2][0]*m[3][1]-m[2][1]*m[3][0],b07=m[2][0]*m[3][2]-m[2][2]*m[3][0];
    const float b08=m[2][0]*m[3][3]-m[2][3]*m[3][0],b09=m[2][1]*m[3][2]-m[2][2]*m[3][1];
    const float b10=m[2][1]*m[3][3]-m[2][3]*m[3][1],b11=m[2][2]*m[3][3]-m[2][3]*m[3][2];
    const float det=b00*b11-b01*b10+b02*b09+b03*b08-b04*b07+b05*b06;
    float4x4 r;
    r[0]=float4(m[1][1]*b11-m[1][2]*b10+m[1][3]*b09,m[0][2]*b10-m[0][1]*b11-m[0][3]*b09,
                m[3][1]*b05-m[3][2]*b04+m[3][3]*b03,m[2][2]*b04-m[2][1]*b05-m[2][3]*b03);
    r[1]=float4(m[1][2]*b08-m[1][0]*b11-m[1][3]*b07,m[0][0]*b11-m[0][2]*b08+m[0][3]*b07,
                m[3][2]*b02-m[3][0]*b05-m[3][3]*b01,m[2][0]*b05-m[2][2]*b02+m[2][3]*b01);
    r[2]=float4(m[1][0]*b10-m[1][1]*b08+m[1][3]*b06,m[0][1]*b08-m[0][0]*b10-m[0][3]*b06,
                m[3][0]*b04-m[3][1]*b02+m[3][3]*b00,m[2][1]*b02-m[2][0]*b04-m[2][3]*b00);
    r[3]=float4(m[1][1]*b07-m[1][0]*b09-m[1][2]*b06,m[0][0]*b09-m[0][1]*b07+m[0][2]*b06,
                m[3][1]*b01-m[3][0]*b03-m[3][2]*b00,m[2][0]*b03-m[2][1]*b01+m[2][2]*b00);
    return r/det;
}
// VANTA mesh_standard.frag screen_contact_shadow: a 12-step, 0.35-unit march
// toward the light against the opaque depth snapshot. Each hit is rebuilt as
// a world point, coplanar receivers are ignored, and the miss distance to the
// ray softens the occlusion with distance along it.
float screen_contact_shadow(float3 p,float3 n,float3 l) {
    uint width,height;contact_depth.GetDimensions(width,height);
    const float2 extent=float2(width,height);
    const float4x4 inverse_clip=contact_inverse(view_projection);
    const float3 origin=p+n*.025;
    float visibility=1;
    [loop] for(uint i=1u;i<=12u;++i) {
        const float t=.35*float(i)/12.0;
        const float4 clip=mul(view_projection,float4(origin+l*t,1));
        if(!all(isfinite(clip)) || clip.w<=1e-8) break;
        const float3 ndc=clip.xyz/clip.w;
        if(abs(ndc.x)>=1 || abs(ndc.y)>=1 || ndc.z<0 || ndc.z>1) break;
        const int2 location=min(int2((ndc.xy*float2(.5,-.5)+.5)*extent),int2(width,height)-1);
        const float sampled=contact_depth.Load(int3(location,0));
        if(!isfinite(sampled) || sampled<0 || sampled>=.999999 || ndc.z<=sampled) continue;
        const float4 candidate=mul(inverse_clip,float4(ndc.xy,sampled,1));
        if(!all(isfinite(candidate)) || abs(candidate.w)<1e-6) continue;
        const float3 hit=candidate.xyz/candidate.w;
        if(!all(isfinite(hit))) continue;
        if(dot(hit-p,n)<.015) continue;
        const float along=dot(hit-origin,l);
        if(along<.01 || along>t+.03) continue;
        const float miss=length(hit-(origin+l*along));
        const float radius=.02+t*.04;
        visibility=min(visibility,smoothstep(radius*.25,radius,miss));
    }
    return visibility;
}
#endif
float shadow_visibility(float3 world,float3 normal,float3 light) {
    float4 settings=light_word(5);
    if(settings.x==0) return 1;
    float4 p=float4(world,1);
    float3 q=float3(dot(light_word(0),p),dot(light_word(1),p),dot(light_word(2),p));
    float2 uv=float2(q.x*.5+.5,.5-q.y*.5);
    if(any(uv<0) || any(uv>1) || q.z<0 || q.z>1) return 1;
    uint width,height;authoring_shadow.GetDimensions(width,height);
    int2 center=int2(floor(uv*float2(width-1,height-1)));
    if(!all(isfinite(normal)) || dot(normal,normal)<=0) return -1;
    normal=normalize(normal);
    float3 plane=float3(dot(normal,normalize(light_word(0).xyz)),
        dot(normal,normalize(light_word(1).xyz)),dot(normal,-normalize(light_word(2).xyz)));
    float2 gradient=abs(plane.z)>1e-5 ? float2(plane.x,-plane.y)/plane.z*light_word(6).y : 0;
    float bias=settings.z+settings.w*(1-saturate(abs(dot(normal,light))));
    int radius=int(light_word(6).x);float visible=0,taps=0;
    if(radius>0 && vanta_lighting())
        return vanta_shadow_visibility(uv,q.z,gradient,bias,radius,int2(width,height));
    [loop] for(int y=-radius;y<=radius;++y) [loop] for(int x=-radius;x<=radius;++x) {
        int2 tap=clamp(center+int2(x,y),int2(0,0),int2(width-1,height-1));
        float depth=authoring_shadow.Load(int3(tap,0));
        if(!isfinite(depth) || depth<0 || depth>1) return -1;
        float receiver=q.z+dot(gradient,(float2(tap)+.5)/float2(width,height)-uv);
        visible+=(receiver<0 || receiver>1 || receiver-bias<=depth)?1:0;++taps;
    }
    return visible/taps;
}
#endif

#if defined(CARTO_AUTHORING_VIEWPORT) && defined(CARTO_AUTHORING_SURFACE)
float attenuation_channel(float color, float exponent) {
    // A zero wall distance has no absorption, including for a zero color.
    // For a positive path, an exactly zero channel must remain fully blocked.
    if (exponent <= 0) return 1;
    if (color <= 0) return 0;
    return pow(color, exponent);
}
#endif

#ifdef CARTO_SCENE_REFRACTION
// The snapshot contains opaque geometry only. A bounded ray never admits a
// foreground sample; unavailable geometry falls back to the environment.
// Fused identities are positive normal float bit patterns, not numeric IDs.
// Zero is background, and negative or nonfinite alpha indicates a failure.
bool authoring_snapshot_has_identity(float alpha) {
    const uint bits = asuint(alpha);
    return bits > 0x00800000u && bits < 0x7f800000u;
}
uint authoring_snapshot_draw(float alpha) {
    // The fused identity stores draw ordinal and primitive ordinal together.
    // Crossing a primitive edge is fine; crossing into a different draw is
    // not evidence that the same visible surface was intersected.
    return (asuint(alpha) - 0x00800000u - 1u) / 65536u;
}
bool authoring_scene_refraction(float3 origin, float3 direction, float surface_depth,
                                float2 surface_pixel, float roughness, out float3 color) {
    color = 0;
    uint width, height;
    refraction_color.GetDimensions(width,height);
    const float2 extent = float2(width,height);
    const float max_distance = light_word(6).z;
    const uint steps = uint(light_word(6).w);
    const float max_offset = light_word(4).w;
    const float depth_epsilon = 1e-7;
    bool bracket_valid = false;
    uint bracket_draw = 0;
    float bracket_distance = 0;
    [loop] for (uint i=0; i<steps; ++i) {
        const float fraction = float(i+1)/float(steps);
        const float distance = max(1e-4,max_distance*fraction*fraction*fraction);
        const float4 clip = mul(view_projection,float4(origin+direction*distance,1));
        if (!all(isfinite(clip)) || clip.w<=1e-8 || clip.z<0 || clip.z>clip.w) break;
        const float3 ndc = clip.xyz/clip.w;
        const float2 pixel = (ndc.xy*float2(.5,-.5)+.5)*extent;
        if (any(pixel<0) || any(pixel>=extent) ||
            any(abs((pixel-surface_pixel)/extent)>max_offset)) break;
        int2 location = int2(pixel);
        float depth = refraction_depth.Load(int3(location,0));
        float4 hit = refraction_color.Load(int3(location,0));
        if (authoring_snapshot_has_identity(hit.a) && isfinite(depth) && depth<=surface_depth+depth_epsilon)
            return false; // An opaque foreground hides the snapshot's background.
        if (!isfinite(depth) || depth>=1 || !authoring_snapshot_has_identity(hit.a)) {
            bracket_valid = false;
            continue;
        }
        const uint draw = authoring_snapshot_draw(hit.a);
        if (ndc.z+depth_epsilon<depth) {
            bracket_valid = true;
            bracket_draw = draw;
            bracket_distance = distance;
            continue;
        }
        // Entering a silhouette after the ray has passed its depth is not an
        // intersection. Only refine a proven front-to-back depth crossing on
        // the same visible draw; otherwise keep looking or use the fallback.
        if (!bracket_valid || bracket_draw != draw) {
            bracket_valid = false;
            continue;
        }
        float lower = bracket_distance;
        float upper = distance;
        [unroll] for (uint refinement=0;refinement<5;++refinement) {
            const float middle=(lower+upper)*.5;
            const float4 candidate=mul(view_projection,float4(origin+direction*middle,1));
            if (!all(isfinite(candidate)) || candidate.w<=1e-8) { lower=middle; continue; }
            const float3 candidate_ndc=candidate.xyz/candidate.w;
            const float2 candidate_pixel=(candidate_ndc.xy*float2(.5,-.5)+.5)*extent;
            if (any(candidate_pixel<0) || any(candidate_pixel>=extent) || candidate_ndc.z<0 ||
                candidate_ndc.z>1 || any(abs((candidate_pixel-surface_pixel)/extent)>max_offset)) {
                lower=middle; continue;
            }
            const int2 candidate_location=int2(candidate_pixel);
            const float candidate_depth=refraction_depth.Load(int3(candidate_location,0));
            const float4 candidate_hit=refraction_color.Load(int3(candidate_location,0));
            if (authoring_snapshot_has_identity(candidate_hit.a) && isfinite(candidate_depth) &&
                candidate_depth<=surface_depth+depth_epsilon) return false;
            if (!authoring_snapshot_has_identity(candidate_hit.a) || !isfinite(candidate_depth) ||
                candidate_depth>=1 || authoring_snapshot_draw(candidate_hit.a)!=draw) return false;
            if (candidate_ndc.z+depth_epsilon>=candidate_depth) {
                upper=middle; location=candidate_location; depth=candidate_depth; hit=candidate_hit;
            } else lower=middle;
        }
        color = hit.rgb;
        // Five bounded taps blur rough transmission without admitting a
        // foreground texel or crossing a large depth discontinuity.
        const int radius = int(round(saturate(roughness)*saturate(roughness)*6));
        if (radius>0) {
            float3 sum = color;
            float count = 1;
            const int2 offsets[4] = {int2(radius,0),int2(-radius,0),
                                     int2(0,radius),int2(0,-radius)};
            [unroll] for (uint j=0;j<4;++j) {
                const int2 q=location+offsets[j];
                if (any(q<0) || q.x>=int(width) || q.y>=int(height) ||
                    any(abs((float2(q)+.5-surface_pixel)/extent)>max_offset)) continue;
                const float sample_depth=refraction_depth.Load(int3(q,0));
                const float4 sample_color=refraction_color.Load(int3(q,0));
                if (isfinite(sample_depth) && sample_depth>surface_depth+depth_epsilon &&
                    abs(sample_depth-depth)<max(2e-7,.1*(depth-surface_depth)) &&
                    authoring_snapshot_has_identity(sample_color.a)) {
                    sum+=sample_color.rgb; count+=1;
                }
            }
            color=sum/count;
        }
        return all(isfinite(color));
    }
    return false;
}
#endif

struct VertexInput
{
    float4 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    float4 tangent : TANGENT;
#ifdef CARTO_AUTHORING_VIEWPORT
    float4 color : COLOR0;
    float2 uv1 : TEXCOORD1;
#endif
};

struct VertexOutput
{
    float4 position : SV_POSITION;
    float3 world_position : TEXCOORD0;
    float3 world_normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float3 world_tangent : TEXCOORD3;
    float tangent_sign : TEXCOORD4;
    nointerpolation float orientation : TEXCOORD5;
#ifdef CARTO_AUTHORING_VIEWPORT
    float4 color : COLOR0;
    float2 uv1 : TEXCOORD6;
#endif
};

VertexOutput VSMain(VertexInput input)
{
    VertexOutput output;
    const float4 world_position = mul(model, input.position);
    output.position = mul(view_projection, world_position);
    output.world_position = world_position.xyz;
    // Inverse-transpose via cofactors preserves the 64-DWORD root signature.
    // The host rejects singular transforms. HLSL indexes rows, so select the
    // model columns explicitly; mirrored models also reverse tangent parity.
    const float3 c0 = float3(model[0][0], model[1][0], model[2][0]);
    const float3 c1 = float3(model[0][1], model[1][1], model[2][1]);
    const float3 c2 = float3(model[0][2], model[1][2], model[2][2]);
    const float orientation = dot(c0, cross(c1, c2)) < 0.0 ? -1.0 : 1.0;
    output.world_normal = normalize(orientation * (
        cross(c1, c2) * input.normal.x + cross(c2, c0) * input.normal.y +
        cross(c0, c1) * input.normal.z));
    output.uv = input.uv;
    output.world_tangent = normalize(mul((float3x3)model, input.tangent.xyz));
    output.tangent_sign = input.tangent.w * orientation;
    output.orientation = orientation;
#ifdef CARTO_AUTHORING_VIEWPORT
    output.color = input.color;
    output.uv1 = input.uv1;
#endif
    return output;
}

float distribution_ggx(float3 normal, float3 half_vector, float roughness)
{
    const float alpha = max(0.045 * 0.045, roughness * roughness);
    const float alpha_squared = alpha * alpha;
    const float cosine = saturate(dot(normal, half_vector));
    const float cosine_squared = cosine * cosine;
    // Both vectors are normalized. Preserve the small angle at a smooth peak
    // without subtracting a rounded cosine squared from one.
    const float3 sine = cross(normal, half_vector);
    // Preserve the original clamped back-hemisphere value, including -parallel.
    const float sine_squared = cosine > 0.0 ? dot(sine, sine) : 1.0;
    precise float denominator = sine_squared + alpha_squared * cosine_squared;
    return alpha_squared / (3.14159265 * denominator * denominator);
}

float geometry_schlick_ggx(float n_dot_x, float roughness)
{
    const float alpha = max(0.045 * 0.045, roughness * roughness);
    const float k = ((alpha + 1.0) * (alpha + 1.0)) / 8.0;
    return n_dot_x / max(n_dot_x * (1.0 - k) + k, 1e-12);
}

float3 fresnel_schlick(float cos_theta, float3 f0)
{
    return f0 + (1.0 - f0) * pow(1.0 - cos_theta, 5.0);
}

#ifdef CARTO_AUTHORING_SURFACE
// Same shortest-rotation frame transport used by the scene renderer. Directly
// projecting the old tangent can collapse when a normal map points along it.
float3 authoring_transport_tangent(float3 geometric, float3 tangent, float3 shading)
{
    float3 axis = cross(geometric, shading);
    const float sine_squared = dot(axis, axis);
    if (sine_squared > 1e-12) {
        const float sine = sqrt(sine_squared);
        axis /= sine;
        const float cosine = clamp(dot(geometric, shading), -1.0, 1.0);
        tangent = tangent*cosine + cross(axis,tangent)*sine +
                  axis*(dot(axis,tangent)*(1.0-cosine));
    }
    tangent -= shading*dot(shading,tangent);
    const float length_squared = dot(tangent,tangent);
    if (length_squared > 1e-12) return tangent*rsqrt(length_squared);
    const float3 reference = abs(shading.z) < .999 ? float3(0,0,1) : float3(0,1,0);
    return normalize(cross(reference,shading));
}
#endif

#ifdef CARTO_AUTHORING_VIEWPORT
float3 authoring_local_brdf(float3 normal, float3 coat_normal, float3 view, float3 light,
    float3 base_color, float3 f0, float roughness, float metallic, float transmission,
    float clearcoat, float coat_roughness, float3 geometric_normal, float3 world_tangent,
    float tangent_sign, float anisotropy, float anisotropy_rotation) {
    const float nl=max(dot(normal,light),0), nv=max(dot(normal,view),0);
    const float cnl=max(dot(coat_normal,light),0), cnv=max(dot(coat_normal,view),0);
    if ((nl<=0 || nv<=0) && (cnl<=0 || cnv<=0)) return 0;
    const float3 sum=view+light;
    if(dot(sum,sum)<=1e-12) return 0;
    const float3 h=normalize(sum);
    const float vh=saturate(dot(view,h));
    const float3 fresnel=fresnel_schlick(vh,f0);
    const float coat_fresnel=.04+.96*pow(1-vh,5);
    const float attenuation=saturate(1-clearcoat*coat_fresnel);
    float distribution=distribution_ggx(normal,h,roughness);
#ifdef CARTO_AUTHORING_SURFACE
    if (anisotropy>0) {
        const float3 gt=normalize(world_tangent-geometric_normal*dot(geometric_normal,world_tangent));
        const float3 t0=authoring_transport_tangent(geometric_normal,gt,normal);
        const float3 b0=cross(normal,t0)*tangent_sign;
        const float c=cos(anisotropy_rotation),s=sin(anisotropy_rotation);
        const float3 t=normalize(t0*c+b0*s), b=normalize(cross(normal,t))*tangent_sign;
        const float alpha=max(roughness*roughness,0.045*0.045);
        const float at=lerp(alpha,1.0,anisotropy*anisotropy),ab=alpha;
        const float3 hh=float3(dot(h,t),dot(h,b),max(dot(normal,h),0));
        const float d=hh.x*hh.x/(at*at)+hh.y*hh.y/(ab*ab)+hh.z*hh.z;
        distribution=1.0/(3.14159265*at*ab*d*d);
    }
#endif
    float3 result=0;
    if(nl>0 && nv>0) {
        const float geometry=geometry_schlick_ggx(nl,roughness)*geometry_schlick_ggx(nv,roughness);
        const float3 specular=fresnel*distribution*geometry*attenuation/max(4*nl*nv,1e-12);
        const float3 diffuse=(1-fresnel)*(1-metallic)*(1-transmission)*base_color*attenuation/3.14159265;
        result+=(diffuse+specular)*nl;
    }
    if(cnl>0 && cnv>0) {
        const float d=distribution_ggx(coat_normal,h,coat_roughness);
        const float g=geometry_schlick_ggx(cnl,coat_roughness)*geometry_schlick_ggx(cnv,coat_roughness);
        result+=clearcoat*coat_fresnel*d*g/max(4*cnl*cnv,1e-12)*cnl;
    }
    return result;
}
#endif

float4 PSMain(VertexOutput input, uint primitive : SV_PrimitiveID,
              bool front_facing : SV_IsFrontFace) : SV_TARGET
{
    const float3 geometric_normal = normalize(input.world_normal);
#ifdef CARTO_AUTHORING_VIEWPORT
    // Derivatives describe the actual receiver plane even with custom corner
    // normals/normal mapping. Tap correction must not follow shading normals.
    const float3 receiver_plane=cross(ddx(input.world_position),ddy(input.world_position));
#endif
#ifdef CARTO_AUTHORING_SURFACE
    const float4 surface_factors=program_word(52);
    const EvaluatedMaterial material=evaluate_material(input.uv,input.uv1,base_color_factor,
        emissive_radiance_and_f0.rgb,surface_factors,emissive_radiance_and_f0.w);
    if(!material.valid) return float4(0,0,0,-((abs(camera_position_and_view.w)-1)*65536+primitive+1));
    float3 normal=geometric_normal;
    if(material.normal_mapped) {
        const float3 tangent=normalize(input.world_tangent-geometric_normal*dot(geometric_normal,input.world_tangent));
        const float3 bitangent=cross(geometric_normal,tangent)*input.tangent_sign;
        const float3 mapped_tangent=normalize(tangent*material.normal_axis.x+bitangent*material.normal_axis.y);
        const float3 mapped_bitangent=cross(geometric_normal,mapped_tangent)*input.tangent_sign*material.normal_orientation;
        normal=normalize(mapped_tangent*material.tangent_normal.x+mapped_bitangent*material.tangent_normal.y+geometric_normal*material.tangent_normal.z);
    }
    const float3 view=camera_position_and_view.w<0 ? normalize(camera_position_and_view.xyz)
        : normalize(camera_position_and_view.xyz-input.world_position);
    if(!all(isfinite(normal)) || !all(isfinite(view)))
        return float4(0,0,0,-((abs(camera_position_and_view.w)-1)*65536+primitive+1));
#elif defined(CARTO_AUTHORING_VIEWPORT)
    // G1 constant material path: no normal/UV texture is claimed executable.
    float3 normal = geometric_normal;
    // Negative w selects an orthographic view direction in xyz; nonnegative
    // w selects a perspective camera position. Fused draws also pack their
    // ordinal in abs(w). Exposure is exclusively display-owned.
    const float3 view = camera_position_and_view.w < 0.0
        ? normalize(camera_position_and_view.xyz)
        : normalize(camera_position_and_view.xyz - input.world_position);
#else
    const float3 tangent = normalize(
        input.world_tangent - geometric_normal * dot(geometric_normal, input.world_tangent));
    const float3 bitangent = normalize(cross(geometric_normal, tangent)) * input.tangent_sign;
    float3 tangent_normal = normal_texture.Sample(linear_clamp_sampler, input.uv).xyz * 2.0 - 1.0;
    // The bounded first material contract uses the DirectX Y- convention.
    tangent_normal.y = -tangent_normal.y;
    tangent_normal.xy *= surface_factors.z;
    float3 normal = normalize(
        tangent * tangent_normal.x + bitangent * tangent_normal.y +
        geometric_normal * tangent_normal.z);
    const float3 view = normalize(camera_position_and_view.xyz - input.world_position);
#endif
    float3 coat_normal = normal;
#ifdef CARTO_AUTHORING_SURFACE
    if(material.clearcoat_normal_mapped) {
        const float3 tangent=normalize(input.world_tangent-geometric_normal*dot(geometric_normal,input.world_tangent));
        const float3 bitangent=cross(geometric_normal,tangent)*input.tangent_sign;
        const float3 mapped_tangent=normalize(tangent*material.clearcoat_normal_axis.x+bitangent*material.clearcoat_normal_axis.y);
        const float3 mapped_bitangent=cross(geometric_normal,mapped_tangent)*input.tangent_sign*material.clearcoat_normal_orientation;
        coat_normal=normalize(mapped_tangent*material.clearcoat_tangent_normal.x+
            mapped_bitangent*material.clearcoat_tangent_normal.y+geometric_normal*material.clearcoat_tangent_normal.z);
        if(!all(isfinite(coat_normal)))
            return float4(0,0,0,-((abs(camera_position_and_view.w)-1)*65536+primitive+1));
    }
#endif
    // Authoring uses two-sided rasterization. Match glTF by reversing the
    // complete shading normal, including normal maps, on the back side.
    if (front_facing == (input.orientation < 0.0)) { normal = -normal; coat_normal = -coat_normal; }
#ifdef CARTO_AUTHORING_SURFACE
    const float3 light_direction = normalize(light_word(3).xyz);
#else
    const float3 light_direction = normalize(light_direction_intensity.xyz);
#endif
    const float n_dot_l = max(dot(normal, light_direction), 0.0);
    const float n_dot_v = max(dot(normal, view), 0.0);
    const float coat_n_dot_l = max(dot(coat_normal, light_direction), 0.0);
    const float coat_n_dot_v = max(dot(coat_normal, view), 0.0);
#ifdef CARTO_AUTHORING_SURFACE
    const float4 sampled_base=1;
    const float3 base_color=material.base.rgb * input.color.rgb;
    const float metallic=material.metallic,roughness=material.roughness;
#else
#ifdef CARTO_FUSED_IDENTITY
    const float4 sampled_base = 1.0;
#else
    const float4 sampled_base = base_color_texture.Sample(linear_clamp_sampler, input.uv);
#endif
#ifdef CARTO_AUTHORING_VIEWPORT
    const float3 base_color = sampled_base.rgb * base_color_factor.rgb * input.color.rgb;
#else
    const float3 base_color = sampled_base.rgb * base_color_factor.rgb;
#endif
#ifdef CARTO_FUSED_IDENTITY
    const float metallic = saturate(surface_factors.x);
    const float roughness = saturate(surface_factors.y);
#else
    const float metallic = saturate(surface_factors.x * metallic_roughness_texture.Sample(linear_clamp_sampler, input.uv).b);
    const float roughness = saturate(surface_factors.y * metallic_roughness_texture.Sample(linear_clamp_sampler, input.uv).g);
#endif
#endif
    const float dielectric_f0 = saturate(emissive_radiance_and_f0.w);
#ifdef CARTO_AUTHORING_SURFACE
    const float clearcoat=material.coat,clearcoat_roughness=material.coat_roughness;
    const float transmission=material.transmission*(1-metallic);
    const float anisotropy=material.anisotropy;
#else
    const float clearcoat = saturate(clearcoat_factors.x);
    const float clearcoat_roughness = saturate(clearcoat_factors.y);
    const float transmission = 0.0;
    const float anisotropy = 0.0;
#endif
    const float3 f0 = lerp(
        float3(dielectric_f0, dielectric_f0, dielectric_f0), base_color, metallic);
    const float3 sum_direction = view + light_direction;
    const float3 half_vector = dot(sum_direction, sum_direction) > 1e-12
        ? normalize(sum_direction) : normal;
    const float n_dot_h = max(dot(normal, half_vector), 0.0);
    const float v_dot_h = max(dot(view, half_vector), 0.0);
    const float3 fresnel = fresnel_schlick(v_dot_h, f0);
    const float clearcoat_fresnel = 0.04 + 0.96 * pow(1.0 - v_dot_h, 5.0);
    const float base_attenuation = saturate(1.0 - clearcoat * clearcoat_fresnel);
    float distribution = distribution_ggx(normal, half_vector, roughness);
    float3 specular_normal = normal;
#ifdef CARTO_AUTHORING_SURFACE
    if(anisotropy>0) {
        // glTF KHR_materials_anisotropy: alpha_t = mix(alpha, 1, s^2), alpha_b = alpha,
        // along the mesh tangent rotated by the authored angle.
        const float3 geometric_tangent=normalize(input.world_tangent-
            geometric_normal*dot(geometric_normal,input.world_tangent));
        const float3 t0=authoring_transport_tangent(geometric_normal,geometric_tangent,normal);
        float3 b0=cross(normal,t0)*input.tangent_sign;
        const float c=cos(material.anisotropy_rotation),s=sin(material.anisotropy_rotation);
        const float3 t=normalize(t0*c+b0*s),b=normalize(cross(normal,t))*input.tangent_sign;
        if (n_dot_l > 0 && n_dot_v > 0) {
            const float alpha=max(roughness*roughness,0.045*0.045);
            const float at=lerp(alpha,1.0,anisotropy*anisotropy),ab=alpha;
            const float3 h=float3(dot(half_vector,t),dot(half_vector,b),n_dot_h);
            const float d=h.x*h.x/(at*at)+h.y*h.y/(ab*ab)+h.z*h.z;
            distribution=1.0/(3.14159265*at*ab*d*d);
        }
        // Bent reflection normal for the environment (stretched highlight).
        const float3 anisotropic_tangent=cross(b,view);
        const float3 anisotropic_normal=cross(anisotropic_tangent,b);
        const float3 bent=lerp(normal,anisotropic_normal,anisotropy*saturate(1.0-roughness*0.5));
        if(dot(bent,bent)>1e-12) specular_normal=normalize(bent);
    }
#endif
    const float geometry = geometry_schlick_ggx(n_dot_l, roughness) *
        geometry_schlick_ggx(n_dot_v, roughness);
    const float3 specular = fresnel * distribution * geometry * base_attenuation /
        max(4.0 * n_dot_l * n_dot_v, 1e-12);
    const float3 diffuse_weight = (1.0 - fresnel) * (1.0 - metallic) * (1.0 - transmission);
    const float3 diffuse = diffuse_weight * base_color * base_attenuation / 3.14159265;
    const float clearcoat_distribution = distribution_ggx(
        coat_normal, half_vector, clearcoat_roughness);
    const float clearcoat_geometry =
        geometry_schlick_ggx(coat_n_dot_l, clearcoat_roughness) *
        geometry_schlick_ggx(coat_n_dot_v, clearcoat_roughness);
    const float3 clearcoat_specular = clearcoat * clearcoat_fresnel *
        clearcoat_distribution * clearcoat_geometry /
        max(4.0 * coat_n_dot_l * coat_n_dot_v, 1e-12);
#ifdef CARTO_AUTHORING_VIEWPORT
    const float4 light_radiance_range=light_word(4);
    const bool primary_lit=(n_dot_l>0 && n_dot_v>0) || (coat_n_dot_l>0 && coat_n_dot_v>0);
#ifdef CARTO_CONTACT_SHADOW
    float shadow=primary_lit ? shadow_visibility(input.world_position,receiver_plane,light_direction) : 1;
    if(shadow<0) return float4(0,0,0,-((abs(camera_position_and_view.w)-1)*65536+primitive+1));
    if(primary_lit && shadow>0) {
        // March from the surface side the camera sees, as the shading normal does.
        const float3 contact_normal=(front_facing==(input.orientation<0.0)) ? -geometric_normal : geometric_normal;
        shadow*=screen_contact_shadow(input.world_position,contact_normal,light_direction);
    }
#else
    const float shadow=primary_lit
        ? shadow_visibility(input.world_position,receiver_plane,light_direction) : 1;
    if(shadow<0) return float4(0,0,0,-((abs(camera_position_and_view.w)-1)*65536+primitive+1));
#endif
#else
    const float shadow = saturate(light_radiance_range.w);
#endif
    float3 direct = ((n_dot_l > 0.0 && n_dot_v > 0.0) ? (diffuse + specular) * n_dot_l : 0.0) *
        light_radiance_range.rgb * shadow;
    if (coat_n_dot_l > 0.0 && coat_n_dot_v > 0.0)
        direct += clearcoat_specular * coat_n_dot_l * light_radiance_range.rgb * shadow;
#ifdef CARTO_AUTHORING_VIEWPORT
    // The primary source above owns the single shadow map. Additional active
    // directional sources are admitted only when they do not need another map.
    [unroll] for (uint light_index = 0; light_index < 3; ++light_index) {
        const float4 packed_direction = light_word(8 + 2 * light_index);
        if (packed_direction.w == 0) continue;
        const float3 extra_light = normalize(packed_direction.xyz);
        const float extra_n_dot_l = max(dot(normal, extra_light), 0.0);
        const float extra_coat_n_dot_l = max(dot(coat_normal, extra_light), 0.0);
        if ((extra_n_dot_l <= 0 || n_dot_v <= 0) && (extra_coat_n_dot_l <= 0 || coat_n_dot_v <= 0)) continue;
        const float3 extra_sum = view + extra_light;
        const float3 extra_half = dot(extra_sum, extra_sum) > 1e-12 ? normalize(extra_sum) : normal;
        const float extra_n_dot_h = max(dot(normal, extra_half), 0.0);
        const float extra_v_dot_h = max(dot(view, extra_half), 0.0);
        const float3 extra_fresnel = fresnel_schlick(extra_v_dot_h, f0);
        const float extra_coat_fresnel = 0.04 + 0.96 * pow(1.0 - extra_v_dot_h, 5.0);
        const float extra_attenuation = saturate(1.0 - clearcoat * extra_coat_fresnel);
        float extra_distribution = distribution_ggx(normal, extra_half, roughness);
#ifdef CARTO_AUTHORING_SURFACE
        if (anisotropy > 0) {
            const float3 geometric_tangent = normalize(input.world_tangent -
                geometric_normal * dot(geometric_normal, input.world_tangent));
            const float3 t0 = authoring_transport_tangent(geometric_normal, geometric_tangent, normal);
            const float3 b0 = cross(normal, t0) * input.tangent_sign;
            const float c = cos(material.anisotropy_rotation), s = sin(material.anisotropy_rotation);
            const float3 t = normalize(t0 * c + b0 * s), b = normalize(cross(normal, t)) * input.tangent_sign;
            const float alpha = max(roughness * roughness, 0.045 * 0.045);
            const float at = lerp(alpha, 1.0, anisotropy * anisotropy), ab = alpha;
            const float3 h = float3(dot(extra_half, t), dot(extra_half, b), extra_n_dot_h);
            const float d = h.x*h.x/(at*at) + h.y*h.y/(ab*ab) + h.z*h.z;
            extra_distribution = 1.0/(3.14159265*at*ab*d*d);
        }
#endif
        const float extra_geometry = geometry_schlick_ggx(extra_n_dot_l, roughness) *
            geometry_schlick_ggx(n_dot_v, roughness);
        const float3 extra_specular = extra_fresnel * extra_distribution * extra_geometry *
            extra_attenuation / max(4.0 * extra_n_dot_l * n_dot_v, 1e-12);
        const float3 extra_diffuse = (1.0-extra_fresnel) * (1.0-metallic) * (1.0-transmission) *
            base_color * extra_attenuation / 3.14159265;
        const float extra_coat_distribution = distribution_ggx(coat_normal, extra_half, clearcoat_roughness);
        const float extra_coat_geometry = geometry_schlick_ggx(extra_coat_n_dot_l, clearcoat_roughness) *
            geometry_schlick_ggx(coat_n_dot_v, clearcoat_roughness);
        const float3 extra_coat = clearcoat * extra_coat_fresnel * extra_coat_distribution *
            extra_coat_geometry / max(4.0 * extra_coat_n_dot_l * coat_n_dot_v, 1e-12);
        const float3 extra_radiance = light_word(9 + 2 * light_index).rgb;
        if (extra_n_dot_l > 0 && n_dot_v > 0)
            direct += (extra_diffuse + extra_specular) * extra_n_dot_l * extra_radiance;
        if (extra_coat_n_dot_l > 0 && coat_n_dot_v > 0)
            direct += extra_coat * extra_coat_n_dot_l * extra_radiance;
    }
    // Rectangular emitters use configurable midpoint samples; point and spot
    // use one sample. CPU and GPU use the same range and cone attenuation.
    [loop] for (uint local_index=0; local_index<4; ++local_index) {
        const uint first=16+local_index*6;
        const float4 position_kind=light_word(first);
        const uint kind=uint(position_kind.w);
        if(kind==0) continue;
        const float4 color_range=light_word(first+1);
        const float4 right_width=light_word(first+2), up_height=light_word(first+3);
        const float4 forward_outer=light_word(first+4), inner_weight=light_word(first+5);
        const bool area=kind==3;
        const uint side=area ? uint(inner_weight.z) : 1;
#ifdef CARTO_AUTHORING_SURFACE
        const float local_rotation=material.anisotropy_rotation;
#else
        const float local_rotation=0;
#endif
        [loop] for(uint y=0;y<side;++y) [loop] for(uint x=0;x<side;++x) {
            const float u=area ? (float(x)+.5)/float(side)-.5 : 0;
            const float v=area ? (float(y)+.5)/float(side)-.5 : 0;
            const float3 emitter=position_kind.xyz+right_width.xyz*(u*right_width.w)+up_height.xyz*(v*up_height.w);
            const float3 delta=emitter-input.world_position;
            const float distance=length(delta);
            if(!isfinite(distance) || distance<=1e-6) {
#ifdef CARTO_FUSED_IDENTITY
                return float4(0,0,0,-1);
#else
                return float4(asfloat(0x7fc00000u),0,0,1);
#endif
            }
            if(distance>=color_range.w) continue;
            const float3 direction=delta/distance;
            float angular=1;
            if(area) angular=max(dot(forward_outer.xyz,-direction),0);
            if(kind==2) {
                const float cosine=dot(forward_outer.xyz,-direction);
                angular=inner_weight.x>forward_outer.w ? saturate((cosine-forward_outer.w)/(inner_weight.x-forward_outer.w))
                                                      : (cosine>=inner_weight.x ? 1 : 0);
                angular*=angular;
            }
            const float r=distance/color_range.w;
            const float cutoff=1-r*r*r*r;
            const float weight=angular*inner_weight.y*cutoff*cutoff/(distance*distance);
            direct+=authoring_local_brdf(normal,coat_normal,view,direction,base_color,f0,roughness,metallic,
                transmission,clearcoat,clearcoat_roughness,geometric_normal,input.world_tangent,input.tangent_sign,
                anisotropy,local_rotation)*color_range.rgb*weight;
        }
    }
#endif
#ifdef CARTO_AUTHORING_SURFACE
    const float3 emissive=material.emission;
    const float alpha=material.base.a * input.color.a;
#else
#ifdef CARTO_FUSED_IDENTITY
    const float3 emissive = emissive_radiance_and_f0.rgb;
#else
    const float3 emissive = emissive_texture.Sample(linear_clamp_sampler, input.uv).rgb * emissive_radiance_and_f0.rgb;
#endif
#ifdef CARTO_AUTHORING_VIEWPORT
    const float alpha = sampled_base.a * base_color_factor.a * input.color.a;
#else
    const float alpha = sampled_base.a * base_color_factor.a;
#endif
#endif
    // A negative light-direction w encodes masked alpha and its cutoff. The
    // positive path remains opaque/blended-compatible for the current pass.
    if (material_alpha_masked() && alpha < material_alpha_cutoff()) discard;
    // Direct-light material evaluation always produces unexposed linear HDR.
    // Environment light is not replaced by an ambient color/AO surrogate.
    // Camera exposure, tone mapping and encoding belong to the display pass.
    float3 hdr = direct + emissive;
#ifdef CARTO_AUTHORING_VIEWPORT
#ifdef CARTO_AUTHORING_SURFACE
    const float environment_ao=material.ao;
#else
    const float environment_ao=1;
#endif
    hdr+=environment_evaluate(normal,specular_normal,coat_normal,view,base_color*(1.0-transmission),f0,roughness,metallic,clearcoat,
        clearcoat_roughness,environment_ao,light_word(7),geometric_normal,vanta_lighting());
#ifdef CARTO_AUTHORING_SURFACE
    if(transmission>0) {
        // Glass preview: use the refracted environment, or an admitted opaque
        // scene-snapshot hit, with authored Beer-Lambert wall absorption and
        // dielectric Fresnel. Off-screen and layered geometry are not traced.
        const float eta=1.0/material.ior;
        float3 refracted=refract(-view,normal,eta);
        if(dot(refracted,refracted)<1e-8) refracted=reflect(-view,normal);
        const float cos_t=max(abs(dot(refracted,normal)),0.2);
        const float path=material.thickness/cos_t;
        float3 absorption=1;
        if (material.attenuation_distance>0 && path>0) {
            const float exponent=path/material.attenuation_distance;
            absorption=float3(attenuation_channel(material.attenuation_color.x,exponent),
                              attenuation_channel(material.attenuation_color.y,exponent),
                              attenuation_channel(material.attenuation_color.z,exponent));
        }
        // IOR controls the bend; the material's independent dielectric F0
        // controls reflection. Use the same F0 for the complementary
        // transmitted share so reflection and transmission cannot both take
        // the same energy when those authored values differ.
        const float dielectric=dielectric_f0+(1-dielectric_f0)*pow(1-saturate(dot(normal,view)),5.0);
        float3 transmitted=environment_direction(refracted,roughness,light_word(7));
#ifdef CARTO_SCENE_REFRACTION
        float3 scene_color;
        if (authoring_scene_refraction(input.world_position,refracted,input.position.z,
                                       input.position.xy,roughness,scene_color))
            transmitted=scene_color;
#endif
        hdr+=transmitted*base_color*absorption*
            (transmission*(1.0-dielectric)*environment_ao);
    }
#endif
#endif
#ifdef CARTO_AUTHORING_SURFACE
    if(!all(isfinite(hdr))) return float4(0,0,0,-((abs(camera_position_and_view.w)-1)*65536+primitive+1));
#endif
#ifdef CARTO_FUSED_IDENTITY
    // Preserve integer identity bits in a positive normal float, rather than
    // converting a >24-bit ordinal numerically. The bias avoids subnormal FTZ.
    const uint draw_ordinal = (uint)(abs(camera_position_and_view.w)-1.0);
    const uint identity = draw_ordinal*65536u + primitive + 1u;
    const float packed_identity = asfloat(0x00800000u + identity);
    return float4(hdr, packed_identity);
#else
    return float4(hdr, alpha);
#endif
}

#ifdef CARTO_AUTHORING_VIEWPORT
float4 ShadowMain(VertexOutput input) : SV_TARGET {
    if(material_alpha_masked()) {
#ifdef CARTO_AUTHORING_SURFACE
        const float4 surface_factors=program_word(52);
        const EvaluatedMaterial m=evaluate_material(input.uv,input.uv1,base_color_factor,
            emissive_radiance_and_f0.rgb,surface_factors,emissive_radiance_and_f0.w);
        if(!m.valid) return float4(-1,0,0,1);
        const float alpha=m.base.a * input.color.a;
#elif defined(CARTO_FUSED_IDENTITY)
        const float alpha=base_color_factor.a * input.color.a;
#else
        const float alpha=base_color_texture.Sample(linear_clamp_sampler,input.uv).a*base_color_factor.a*input.color.a;
#endif
        if(alpha < material_alpha_cutoff()) discard;
    }
    // SV_POSITION.z is already the interpolated viewport depth. Dividing by
    // SV_POSITION.w again would corrupt perspective shadow maps.
    return float4(input.position.z,0,0,1);
}
float4 IdentityMain(VertexOutput input, uint primitive : SV_PrimitiveID) : SV_TARGET
{
    if (material_alpha_masked() &&
        base_color_factor.a * input.color.a < material_alpha_cutoff()) discard;
    // Bounded draw/primitive ordinals are exactly representable in float32.
    // The host resolves them to full-width authored object and face IDs.
    return float4(camera_position_and_view.w + 1.0, primitive + 1.0, 0.0, 1.0);
}
#endif
