// Independent bounded authoring-material interpreter, packet ABI v9.
// Words 24..26 carry optical factors, word 27 optical output registers,
// words 28..39 the optical map bindings, words 40..51 clearcoat bindings,
// words 52..53 material factors, and instructions start at word 56.
// Older packets need their matching shader.
// Exact sampler intent is evaluated per map. Typed sRGB Load decodes texels
// before manual filtering; RGBA16 UNORM color texels decode in shader.
Texture2D<float4> base_color_texture : register(t0);
Texture2D<float4> metallic_roughness_texture : register(t1);
Texture2D<float4> normal_texture : register(t2);
Texture2D<float4> occlusion_texture : register(t3);
Texture2D<float4> emissive_texture : register(t4);
Texture2D<float4> material_program : register(t5);
Texture2D<float4> transmission_texture : register(t11);
Texture2D<float4> thickness_texture : register(t12);
Texture2D<float4> anisotropy_texture : register(t13);
Texture2D<float4> clearcoat_texture : register(t14);
Texture2D<float4> clearcoat_roughness_texture : register(t15);
Texture2D<float4> clearcoat_normal_texture : register(t16);

float4 program_word(uint word) { return material_program.Load(int3(word % 32, word / 32, 0)); }
int address_texel(int x, int size, uint mode) {
    if (mode == 2) return clamp(x, 0, size - 1);
    int period = mode == 0 ? size : size * 2;
    x = (x % period + period) % period;
    return x < size ? x : period - 1 - x;
}
float4 load_map(uint slot, int2 p, uint mip) {
    if (slot == 0) return base_color_texture.Load(int3(p, mip));
    if (slot == 1) return metallic_roughness_texture.Load(int3(p, mip));
    if (slot == 2) return normal_texture.Load(int3(p, mip));
    if (slot == 3) return occlusion_texture.Load(int3(p, mip));
    if (slot == 4) return emissive_texture.Load(int3(p, mip));
    if (slot == 5) return transmission_texture.Load(int3(p, mip));
    if (slot == 6) return thickness_texture.Load(int3(p, mip));
    if (slot == 7) return anisotropy_texture.Load(int3(p, mip));
    if (slot == 8) return clearcoat_texture.Load(int3(p, mip));
    if (slot == 9) return clearcoat_roughness_texture.Load(int3(p, mip));
    return clearcoat_normal_texture.Load(int3(p, mip));
}
float decode_srgb16(float v) {
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}
float4 mapped_channels(float4 value, uint4 mapping) {
    float4 mapped;
    [unroll] for (uint c = 0; c < 4; ++c) {
        uint channel = mapping[c];
        if (channel < 4) mapped[c] = value[channel];
        else if (channel < 8) mapped[c] = 1 - value[channel - 4];
        else mapped[c] = channel == 8 ? 0 : 1;
    }
    return mapped;
}
float4 addressed_map(uint slot, int2 p, uint mip, uint2 size, uint flags, bool axial, uint4 mapping) {
    float4 value = load_map(slot, int2(address_texel(p.x, size.x, (flags >> 3) & 3),
                                       address_texel(p.y, size.y, (flags >> 5) & 3)), mip);
    if ((flags & 256) != 0)
        value.rgb = float3(decode_srgb16(value.r), decode_srgb16(value.g), decode_srgb16(value.b));
    if (!axial) return value;
    const float4 mapped = mapped_channels(value, mapping);
    const float2 direction = mapped.rg * 2 - 1;
    const float length_squared = dot(direction, direction);
    if (length_squared <= 1.0e-4) return float4(0, 0, 0, mapped.a);
    const float weight = mapped.b / length_squared;
    const float2 moment = weight * float2(direction.x * direction.x - direction.y * direction.y,
                                          2 * direction.x * direction.y);
    return float4(moment, 0, mapped.a);
}
float4 sample_level(uint slot, float2 uv, uint mip, bool minifying, float4 metadata, bool axial, uint4 mapping) {
    uint2 size = max(uint2(1,1), uint2(metadata.xy) >> mip);
    uint flags = uint(metadata.w);
    float2 texel = uv * size - .5;
    if ((flags & (minifying ? 1 : 2)) == 0)
        return addressed_map(slot, int2(floor(texel + .5)), mip, size, flags, axial, mapping);
    const int2 p = int2(floor(texel));
    const float2 t = frac(texel);
    const float4 top_left = addressed_map(slot, p, mip, size, flags, axial, mapping);
    const float4 top_right = addressed_map(slot, p + int2(1, 0), mip, size, flags, axial, mapping);
    const float4 bottom_left = addressed_map(slot, p + int2(0, 1), mip, size, flags, axial, mapping);
    const float4 bottom_right = addressed_map(slot, p + int2(1, 1), mip, size, flags, axial, mapping);
    return lerp(lerp(top_left, top_right, t.x), lerp(bottom_left, bottom_right, t.x), t.y);
}
float2 rotate_uv(float2 value, float2 cs) {
    return float2(value.x*cs.x-value.y*cs.y,value.x*cs.y+value.y*cs.x);
}
// Transform the tangent frame by the inverse texture-coordinate Jacobian.
// The packet stores R*S, with the rotation already reduced to cosine/sine.
bool normal_uv_frame(uint slot, out float2 axis, out float orientation) {
    const uint map_word=slot<5 ? 4+slot*4 : 28+(slot-5)*4;
    const float4 transform=program_word(map_word+1), rotation=program_word(map_word+2);
    const float a=rotation.x*transform.z, b=-rotation.y*transform.w;
    const float c=rotation.y*transform.z, d=rotation.x*transform.w;
    const float largest=max(max(abs(a),abs(b)),max(abs(c),abs(d)));
    axis=float2(1,0); orientation=1;
    if(!isfinite(largest) || largest<=0) return false;
    const float det=(a/largest)*(d/largest)-(b/largest)*(c/largest);
    if(!isfinite(det) || abs(det)<=1e-6) return false;
    orientation=det<0 ? -1 : 1;
    axis=normalize(float2(d,-c)/largest)*orientation;
    return all(isfinite(axis));
}
float4 sample_map(uint slot, float2 uv, float2 dx, float2 dy, bool axial, inout bool valid) {
    uint map_word=slot<5 ? 4+slot*4 : 28+(slot-5)*4;
    float4 metadata=program_word(map_word);
    float4 transform=program_word(map_word+1), rotation=program_word(map_word+2);
    uv=rotate_uv((uv-rotation.zw)*transform.zw,rotation.xy)+rotation.zw+transform.xy;
    dx=rotate_uv(dx*transform.zw,rotation.xy);dy=rotate_uv(dy*transform.zw,rotation.xy);
    const float2 ax=dx*metadata.xy, ay=dy*metadata.xy;
    const float lx=length(ax), ly=length(ay);
    float rho=max(lx,ly);
    // Reserve signed-32-bit headroom for texel conversion and neighbours.
    const float coordinate_limit=min(1e6,1e9/max(metadata.x,metadata.y));
    bool finite=all(isfinite(uv)) && all(isfinite(dx)) && all(isfinite(dy)) && isfinite(rho) && all(abs(uv)<=coordinate_limit);
    valid=valid && finite;
    if(!finite) return 0;
    const float minor=max(min(lx,ly),1e-6);
    // Magnification must use the authored magnification filter without
    // averaging an anisotropic footprint smaller than a texel.
    uint flags=uint(metadata.w);
    const bool no_mip=(flags&512)!=0;
    const uint taps=rho>1.0 && !no_mip ? uint(clamp(ceil(rho/minor),1.0,8.0)) : 1;
    const float2 major_uv=(lx>=ly ? dx : dy);
    float lod=no_mip ? 0.0 : clamp(log2(max(1.0,rho/float(taps))),0.0,metadata.z-1);
    uint lo=uint(floor(lod));
    const uint4 mapping = uint4(program_word(map_word + 3));
    float4 value=0;
    [loop] for(uint k=0;k<taps;++k) {
        const float2 at=uv+major_uv*((float(k)+0.5)/float(taps)-0.5);
        if(!all(isfinite(at)) || any(abs(at)>coordinate_limit)) { valid=false; return 0; }
        if ((flags & 4) == 0)
            value += sample_level(slot, at, uint(floor(lod + .5)), rho > 1, metadata, axial, mapping);
        else
            value += lerp(sample_level(slot, at, lo, rho > 1, metadata, axial, mapping),
                          sample_level(slot, at, min(lo + 1, uint(metadata.z) - 1), rho > 1, metadata, axial, mapping),
                          frac(lod));
    }
    value /= float(taps);
    return axial ? value : mapped_channels(value, mapping);
}
float4 sample_bound_map(uint slot, float2 uv, float2 uv1, float2 ux, float2 uy,
                        float2 ux1, float2 uy1, inout bool valid) {
    uint map_word=slot<5 ? 4+slot*4 : 28+(slot-5)*4;
    bool secondary=(uint(program_word(map_word).w)&1024)!=0;
    const bool axial = slot == 7;
    if (secondary) return sample_map(slot, uv1, ux1, uy1, axial, valid);
    return sample_map(slot, uv, ux, uy, axial, valid);
}
struct EvaluatedMaterial {
    float4 base;
    float3 emission, tangent_normal, clearcoat_tangent_normal;
    float2 normal_axis, clearcoat_normal_axis;
    float normal_orientation, clearcoat_normal_orientation;
    float roughness, metallic, coat, coat_roughness, ao;
    float transmission, ior, thickness, attenuation_distance, anisotropy, anisotropy_rotation;
    float3 attenuation_color;
    bool normal_mapped, clearcoat_normal_mapped, valid;
};
EvaluatedMaterial evaluate_material(float2 uv,float2 uv1,float4 base,float3 emission,float4 factors,float f0) {
    EvaluatedMaterial m;
    m.base=base;m.emission=emission;m.metallic=factors.x;m.roughness=factors.y;
    m.coat=program_word(3).x;m.coat_roughness=program_word(3).y;m.ao=1;
    m.tangent_normal=float3(0,0,1);m.normal_mapped=false;
    m.clearcoat_tangent_normal=float3(0,0,1);m.clearcoat_normal_mapped=false;m.valid=true;
    m.normal_axis=float2(1,0);m.clearcoat_normal_axis=float2(1,0);
    m.normal_orientation=1;m.clearcoat_normal_orientation=1;
    uint packet_width,packet_height;
    material_program.GetDimensions(packet_width,packet_height);
    if(packet_width!=32 || packet_height<2 || packet_height>14) {m.valid=false;return m;}
    float4 header=program_word(0);
    if(!all(isfinite(header)) || header.x!=9 || header.y<0 || header.y>128 ||
       floor(header.y)!=header.y || header.z<0 || header.z>15 || floor(header.z)!=header.z ||
       header.w<0 || header.w>32 || floor(header.w)!=header.w ||
       (header.y>0 && header.w<1) || 56+uint(header.y)*3>packet_width*packet_height) {
        m.valid=false;return m;
    }
    if(header.y==0 && any(program_word(27)!=float4(-1,-1,0,0))) {m.valid=false;return m;}
    {float4 v5a=program_word(24),v5b=program_word(25),v5c=program_word(26);
     if(!all(isfinite(v5a)) || !all(isfinite(v5b)) || !all(isfinite(v5c)) ||
        v5a.x<0 || v5a.x>1 || v5a.y<1 || v5a.y>4 || v5a.z<0 || v5a.w<0 ||
        any(v5b.rgb<0) || any(v5b.rgb>1) || v5b.w<0 || v5b.w>1 ||
        abs(v5c.x)>6.283186 || any(v5c.yzw!=0)) {m.valid=false;return m;}
     m.transmission=saturate(v5a.x);m.ior=clamp(v5a.y,1.0,4.0);m.thickness=max(v5a.z,0.0);
     m.attenuation_distance=max(v5a.w,0.0);m.attenuation_color=saturate(v5b.rgb);
     m.anisotropy=saturate(v5b.w);m.anisotropy_rotation=v5c.x;}
    float2 ux=ddx(uv),uy=ddy(uv),ux1=ddx(uv1),uy1=ddy(uv1);
    float4 r[32],rx[32],ry[32];
    uint initialized=0;
    [loop] for(uint i=0;i<uint(header.y);++i) {
        float4 raw_instruction=program_word(56+i*3),raw_slots=program_word(57+i*3);
        if(!all(isfinite(raw_instruction)) || !all(isfinite(raw_slots)) ||
           any(raw_instruction<0) || any(floor(raw_instruction)!=raw_instruction) ||
           (raw_instruction.x>8 && raw_instruction.x!=10) || raw_instruction.x==5 || raw_instruction.y>2 ||
           raw_instruction.z>18 || raw_instruction.w>10 || any(raw_slots<0) ||
           any(floor(raw_slots)!=raw_slots) || any(raw_slots>=header.w)) {m.valid=false;return m;}
        uint4 instruction=uint4(raw_instruction), slots=uint4(raw_slots);
        float4 value=0,dx=0,dy=0;
        uint op=instruction.x,parameter=instruction.z;
        if(op==10) {
            if((initialized&(1u<<slots.y))==0) {m.valid=false;return m;}
        } else if(op==4 || (op>=6 && op<=8)) {
            uint needed=(1u<<slots.y)|(1u<<slots.z);
            if(op==8) needed|=1u<<slots.w;
            if((initialized&needed)!=needed) {m.valid=false;return m;}
        }
        if(op<2) value=program_word(58+i*3);
        else if(op==2 || op==3) {
            if(parameter==0) value=base;
            else if(parameter==1) value=float4(emission,1);
            else if(parameter==2) value.x=base.a;
            else if(parameter==3) value.x=factors.y;
            else if(parameter==4) value.x=factors.x;
            else if(parameter==5) value.x=f0;
            else if(parameter==6) value.x=m.coat;
            else if(parameter==7) value.x=m.coat_roughness;
            else if(parameter==8) {value.x=uv.x;dx.x=ux.x;dy.x=uy.x;}
            else if(parameter==9) {value.x=uv.y;dx.x=ux.y;dy.x=uy.y;}
            else if(parameter==10) value.x=m.transmission;
            else if(parameter==11) value.x=m.ior;
            else if(parameter==12) value.x=m.thickness;
            else if(parameter==13) value.x=m.attenuation_distance;
            else if(parameter==14) value.x=m.anisotropy;
            else if(parameter==15) value.x=m.anisotropy_rotation;
            else if(parameter==16) value=float4(m.attenuation_color,1);
            else if(parameter==17) {value.x=uv1.x;dx.x=ux1.x;dy.x=uy1.x;}
            else if(parameter==18) {value.x=uv1.y;dx.x=ux1.y;dy.x=uy1.y;}
            else m.valid=false;
        } else if(op==4) {
            float2 coordinate=float2(r[slots.y].x,r[slots.z].x);
            float2 cx=float2(rx[slots.y].x,rx[slots.z].x),cy=float2(ry[slots.y].x,ry[slots.z].x);
            value=sample_map(instruction.w,coordinate,cx,cy,false,m.valid);
            dx=sample_map(instruction.w,coordinate+cx,cx,cy,false,m.valid)-value;
            dy=sample_map(instruction.w,coordinate+cy,cx,cy,false,m.valid)-value;
        } else if(op==10) {
            float4 selector=program_word(58+i*3);
            if(instruction.y!=0 || !all(isfinite(selector)) || selector.x<0 || selector.x>3 ||
               floor(selector.x)!=selector.x || any(selector.yzw!=0)) {m.valid=false;return m;}
            uint channel=uint(selector.x);
            value.x=r[slots.y][channel];dx.x=rx[slots.y][channel];dy.x=ry[slots.y][channel];
        } else {
            float4 a=r[slots.y],b=r[slots.z],ax=rx[slots.y],ay=ry[slots.y],bx=rx[slots.z],by=ry[slots.z];
            if(op==6) {value=a+b;dx=ax+bx;dy=ay+by;}
            else if(op==7) {value=a*b;dx=ax*b+a*bx;dy=ay*b+a*by;}
            else {
                float w=r[slots.w].x;
                value=lerp(a,b,w);dx=lerp(ax,bx,w)+(b-a)*rx[slots.w].x;dy=lerp(ay,by,w)+(b-a)*ry[slots.w].x;
            }
            if(instruction.y==0) {value.yzw=0;dx.yzw=0;dy.yzw=0;}
        }
        m.valid=m.valid && all(isfinite(value)) && all(isfinite(dx)) && all(isfinite(dy)) && all(abs(value)<=1e12);
        r[slots.x]=value;rx[slots.x]=dx;ry[slots.x]=dy;
        initialized|=1u<<slots.x;
    }
    if(header.y>0) {
        float4 raw_outputs=program_word(1),raw_optional=program_word(2);
        if(!all(isfinite(raw_outputs)) || !all(isfinite(raw_optional)) ||
           any(floor(raw_outputs)!=raw_outputs) || any(raw_outputs<0) || any(raw_outputs>=header.w) ||
           any(floor(raw_optional)!=raw_optional) || any(raw_optional< -1) ||
           any(raw_optional>=header.w)) {m.valid=false;return m;}
        int4 outputs=int4(raw_outputs), optional_outputs=int4(raw_optional);
        uint required=(1u<<uint(outputs.x))|(1u<<uint(outputs.y))|(1u<<uint(outputs.z))|(1u<<uint(outputs.w));
        if(optional_outputs.x>=0) required|=1u<<uint(optional_outputs.x);
        if(optional_outputs.y>=0) required|=1u<<uint(optional_outputs.y);
        if(optional_outputs.z>=0) required|=1u<<uint(optional_outputs.z);
        float4 raw_optical=program_word(27);
        if(!all(isfinite(raw_optical)) || any(floor(raw_optical.xy)!=raw_optical.xy) ||
           any(raw_optical.xy< -1) || any(raw_optical.xy>=header.w) || any(raw_optical.zw!=0)) {
            m.valid=false;return m;
        }
        int2 optical_outputs=int2(raw_optical.xy);
        if(optical_outputs.x>=0) required|=1u<<uint(optical_outputs.x);
        if(optical_outputs.y>=0) required|=1u<<uint(optical_outputs.y);
        if((initialized&required)!=required) {m.valid=false;return m;}
        m.base=float4(r[outputs.x].rgb,r[outputs.y].x);m.roughness=r[outputs.z].x;m.metallic=r[outputs.w].x;
        if(optional_outputs.x>=0) m.emission=r[optional_outputs.x].rgb;
        if(optional_outputs.y>=0) m.coat=r[optional_outputs.y].x;
        if(optional_outputs.z>=0) m.coat_roughness=r[optional_outputs.z].x;
        if(optical_outputs.x>=0) m.transmission=r[optical_outputs.x].x;
        if(optical_outputs.y>=0) m.anisotropy=r[optical_outputs.y].x;
    }
    if(program_word(4).x>0) {
        float4 t=sample_bound_map(0,uv,uv1,ux,uy,ux1,uy1,m.valid);
        if((uint(header.z)&1)==0) m.base.rgb*=t.rgb;
        m.base.a*=t.a;
    }
    if(program_word(8).x>0) {float4 t=sample_bound_map(1,uv,uv1,ux,uy,ux1,uy1,m.valid);m.roughness*=t.g;m.metallic*=t.b;}
    if(program_word(12).x>0) {
        float3 n=sample_bound_map(2,uv,uv1,ux,uy,ux1,uy1,m.valid).xyz*2-1;
        n.xy*=factors.z;n.y*=((uint(program_word(12).w)&128)!=0) ? 1 : -1;
        m.valid=normal_uv_frame(2,m.normal_axis,m.normal_orientation) && m.valid;
        m.valid=m.valid && dot(n,n)>1e-12;m.tangent_normal=normalize(n);m.normal_mapped=true;
    }
    // AO modulates diffuse environment only; it is never a GI surrogate or
    // a substitute for spatial directional shadows.
    if(program_word(16).x>0) {
        float occlusion=sample_bound_map(3,uv,uv1,ux,uy,ux1,uy1,m.valid).r;
        m.ao=1+factors.w*(occlusion-1);
        m.valid=m.valid && isfinite(occlusion);
    }
    if(program_word(20).x>0 && (uint(header.z)&2)==0) m.emission*=sample_bound_map(4,uv,uv1,ux,uy,ux1,uy1,m.valid).rgb;
    if(program_word(28).x>0) m.transmission*=sample_bound_map(5,uv,uv1,ux,uy,ux1,uy1,m.valid).r;
    if(program_word(32).x>0) m.thickness*=sample_bound_map(6,uv,uv1,ux,uy,ux1,uy1,m.valid).g;
    if(program_word(36).x>0) {
        const float2 moment = sample_bound_map(7,uv,uv1,ux,uy,ux1,uy1,m.valid).xy;
        const float coherence = length(moment);
        if (coherence > 1.0e-6) {
            m.anisotropy *= saturate(coherence);
            m.anisotropy_rotation += 0.5 * atan2(moment.y, moment.x);
        } else {
            m.anisotropy=0;
        }
    }
    if(program_word(40).x>0 && (uint(header.z)&4)==0)
        m.coat*=sample_bound_map(8,uv,uv1,ux,uy,ux1,uy1,m.valid).r;
    if(program_word(44).x>0 && (uint(header.z)&8)==0)
        m.coat_roughness*=sample_bound_map(9,uv,uv1,ux,uy,ux1,uy1,m.valid).g;
    if(program_word(48).x>0) {
        float3 n=sample_bound_map(10,uv,uv1,ux,uy,ux1,uy1,m.valid).xyz*2-1;
        n.xy*=program_word(53).x;
        n.y*=((uint(program_word(48).w)&128)!=0) ? 1 : -1;
        m.valid=normal_uv_frame(10,m.clearcoat_normal_axis,m.clearcoat_normal_orientation) && m.valid;
        m.valid=m.valid && all(isfinite(n)) && dot(n,n)>1e-12;
        m.clearcoat_tangent_normal=normalize(n);m.clearcoat_normal_mapped=true;
    }
    m.valid=m.valid && all(isfinite(m.base)) && all(m.base>=0) && m.base.a<=1
        && all(isfinite(m.emission)) && all(m.emission>=0)
        && isfinite(m.roughness) && m.roughness>=0 && m.roughness<=1
        && isfinite(m.metallic) && m.metallic>=0 && m.metallic<=1
        && isfinite(m.coat) && m.coat>=0 && m.coat<=1
        && isfinite(m.coat_roughness) && m.coat_roughness>=0 && m.coat_roughness<=1
        && isfinite(m.transmission) && m.transmission>=0 && m.transmission<=1
        && isfinite(m.anisotropy) && m.anisotropy>=0 && m.anisotropy<=1
        && isfinite(m.anisotropy_rotation) && isfinite(m.thickness) && m.thickness>=0;
    return m;
}
