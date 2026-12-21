// Bounded linear-HDR atlas. Rect-local filtering prevents mip/LUT row bleed;
// longitude wraps, latitude clamps. Native hardware mips are not substituted
// for directional roughness convolution.
Texture2D<float4> authoring_environment : register(t8);
float2 environment_uv(float3 d) {
    d=normalize(d);
    float longitude=abs(d.x)+abs(d.z)<1e-12 ? 0 : atan2(d.z,d.x);
    return float2(longitude/(2*3.141592653589793)+.5,acos(clamp(d.y,-1,1))/3.141592653589793);
}
float4 environment_rect(float2 uv,int row,int width,int height,bool wrap,int column=0) {
    float2 pixel=uv*float2(width,height)-.5;
    int2 first=int2(floor(pixel));float2 fraction=frac(pixel);float4 result=0;
    [unroll] for(int y=0;y<2;++y) [unroll] for(int x=0;x<2;++x) {
        int sx=wrap?((first.x+x)%width+width)%width:clamp(first.x+x,0,width-1);
        int sy=clamp(first.y+y,0,height-1);
        result+=authoring_environment.Load(int3(column+sx,row+sy,0))*(x?fraction.x:1-fraction.x)*(y?fraction.y:1-fraction.y);
    }
    return result;
}
float3 environment_specular(float3 direction,float roughness) {
    float level=saturate(roughness)*6;int a=int(floor(level)),b=min(a+1,6);
    uint atlas_width,atlas_height;authoring_environment.GetDimensions(atlas_width,atlas_height);
    int size=int(atlas_width),floor_width=size/16;
    int wa=size>>min(a,4),wb=size>>min(b,4);float2 uv=environment_uv(direction);
    int ra=a<5?size-wa:size-floor_width,rb=b<5?size-wb:size-floor_width;
    int ca=a<5?0:(a-4)*floor_width,cb=b<5?0:(b-4)*floor_width;
    return lerp(environment_rect(uv,ra,wa,wa/2,true,ca).rgb,
                environment_rect(uv,rb,wb,wb/2,true,cb).rgb,level-a);
}
// Radiance arriving along a world direction (refraction preview).
float3 environment_direction(float3 direction,float roughness,float4 settings) {
    if(settings.w==0 || settings.z==0) return 0;
    direction=float3(settings.x*direction.x-settings.y*direction.z,direction.y,
        settings.y*direction.x+settings.x*direction.z);
    return environment_specular(direction,roughness)*settings.z;
}
// VANTA photoreal indirect terms, matching mesh_standard.frag and the scene
// shader's CARTO_VANTA_INDIRECT variant. Colored multi-bounce AO (Jimenez et
// al. 2016) returns light that bounces inside bright occluded creases.
float3 environment_multi_bounce_ao(float ao,float3 albedo) {
    ao=saturate(ao);
    float3 a=2.0404*albedo-.3324,b=-4.7951*albedo+.6417,c=2.7552*albedo+.6903;
    return saturate(max(ao.xxx,((ao*a+b)*ao+c)*ao));
}
// Multiple-scattering energy compensation for the split sum (Fdez-Aguera 2019).
float3 environment_multiscatter(float3 f0,float2 brdf) {
    float3 single=f0*brdf.x+brdf.y;
    float ems=1-clamp(brdf.x+brdf.y,1e-4,1.0);
    float3 f_avg=f0+(1-f0)/21.0;
    return single+(ems*f_avg*single)/max(1-f_avg*ems,1e-4);
}
// Drops reflection from below the geometric surface (normal-map rim leaks).
float environment_horizon(float3 reflected,float3 geometric) {
    float h=saturate(1+dot(reflected,geometric));
    return h*h;
}
// Specular occlusion from ambient occlusion (Lagarde and de Rousiers 2014).
float environment_specular_occlusion(float nv,float ao,float roughness) {
    return saturate(pow(nv+ao,exp2(-16*roughness-1))-1+ao);
}
float3 environment_evaluate(float3 n,float3 specular_normal,float3 coat_normal,float3 v,
    float3 base,float3 f0,float roughness,
    float metallic,float coat,float coat_roughness,float ao,float4 settings,
    float3 geometric,bool vanta) {
    float nv=saturate(dot(n,v));
    float specular_nv=saturate(dot(specular_normal,v));
    float coat_nv=saturate(dot(coat_normal,v));
    if(settings.w==0 || settings.z==0 || (nv<=0 && coat_nv<=0 && specular_nv<=0)) return 0;
    float3 reflected=2*specular_nv*specular_normal-v;
    float3 coat_reflected=2*coat_nv*coat_normal-v;
    // World-space terms are taken before the environment rotation below.
    float specular_visibility=vanta
        ? environment_horizon(reflected,geometric)*
          environment_specular_occlusion(specular_nv,ao,roughness) : 1;
    float coat_visibility=vanta ? environment_horizon(coat_reflected,geometric) : 1;
    n=float3(settings.x*n.x-settings.y*n.z,n.y,settings.y*n.x+settings.x*n.z);
    reflected=float3(settings.x*reflected.x-settings.y*reflected.z,reflected.y,
        settings.y*reflected.x+settings.x*reflected.z);
    coat_reflected=float3(settings.x*coat_reflected.x-settings.y*coat_reflected.z,coat_reflected.y,
        settings.y*coat_reflected.x+settings.x*coat_reflected.z);
    uint atlas_width,atlas_height;authoring_environment.GetDimensions(atlas_width,atlas_height);
    float3 diffuse=environment_rect(environment_uv(n),int(atlas_width)-1,32,16,true).rgb;
    float2 brdf=environment_rect(float2(specular_nv,roughness),int(atlas_width)+15,64,64,false).rg;
    float2 coat_brdf=environment_rect(float2(coat_nv,coat_roughness),int(atlas_width)+15,64,64,false).rg;
    float3 response=vanta ? environment_multiscatter(f0,brdf) : f0*brdf.x+brdf.y;
    float3 specular=environment_specular(reflected,roughness)*response*specular_visibility;
    diffuse*=base*(1-f0)*(1-metallic)*(vanta ? environment_multi_bounce_ao(ao,base) : ao.xxx);
    float attenuation=1-coat*(.04+.96*pow(1-coat_nv,5));
    float3 coat_specular=environment_specular(coat_reflected,coat_roughness)*coat*(.04*coat_brdf.x+coat_brdf.y)*
        coat_visibility;
    return (((nv>0 ? diffuse : 0) + (specular_nv>0 ? specular : 0))*attenuation +
            (coat_nv>0 ? coat_specular : 0))*settings.z;
}
