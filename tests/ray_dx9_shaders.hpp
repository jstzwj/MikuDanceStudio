#pragma once
// DirectX 9 SM3.0 (vs_3_0 / ps_3_0) shader library faithfully implementing
// Ray-MMD's rendering passes for MikuDanceStudio (Wine/DX9) A/B verification.

namespace mds_ray_dx9 {

static const char* kCommonHeader = R"HLSL(
#define PI 3.14159265359f
#define INV_PI 0.31830988618f
#define MIDPOINT_8_BIT (127.0f / 255.0f)
#define MAX_FRACTIONAL_8_BIT (255.0f / 256.0f)

#define SHADINGMODELID_DEFAULT    0
#define SHADINGMODELID_SKIN       1
#define SHADINGMODELID_EMISSIVE   2
#define SHADINGMODELID_ANISOTROPY 3
#define SHADINGMODELID_GLASS      4
#define SHADINGMODELID_CLOTH      5
#define SHADINGMODELID_CLEAR_COAT 6
#define SHADINGMODELID_SUBSURFACE 7
#define SHADINGMODELID_CEL        8
#define SHADINGMODELID_TONEBASED  9
#define SHADINGMODELID_MASK       10

float pow2(float x) { return x * x; }
float3 pow2(float3 x) { return x * x; }
float pow5(float x) { float x2 = x * x; return x2 * x2 * x; }

float3 srgb2linear(float3 rgb) {
    return pow(max(rgb, 1e-5f), 2.2f);
}

float3 linear2srgb(float3 rgb) {
    return pow(saturate(rgb), 1.0f / 2.2f);
}

// Ray-MMD Shader/gbuffer.fxsub exact normal encoding/decoding
float3 EncodeNormal(float3 normal) {
    normal = normalize(normal);
    float p = sqrt(max(-normal.z * 8.0f + 8.0f, 1e-4f));
    float2 enc = normal.xy / p + 0.5f;
    float2 enc255 = saturate(enc) * 255.0f;
    float2 residual = floor(frac(enc255) * 16.0f);
    return float3(floor(enc255), residual.x * 16.0f + residual.y) / 255.0f;
}

float3 DecodeNormal(float3 enc) {
    float nz = floor(enc.z * 255.0f + 0.5f) / 16.0f;
    enc.xy += float2(floor(nz) / 16.0f, frac(nz)) / 255.0f;
    float2 fenc = enc.xy * 4.0f - 2.0f;
    float f = dot(fenc, fenc);
    float g = sqrt(abs(1.0f - f / 4.0f));
    float3 normal;
    normal.xy = fenc * g;
    normal.z = f / 2.0f - 1.0f;
    return normalize(normal);
}

// Ray-MMD Shader/gbuffer.fxsub YCbCr encoding/decoding
float3 EncodeYcbcr(float3 col) {
    col = sqrt(max(col, 0.0f));
    float3 encode;
    encode.x = dot(col.rgb, float3(0.299f, 0.587f, 0.114f));
    encode.y = dot(col.rgb, float3(-0.1687f, -0.3312f, 0.5f) * MIDPOINT_8_BIT) + MIDPOINT_8_BIT;
    encode.z = dot(col.rgb, float3(0.5f, -0.4186f, -0.0813f) * MIDPOINT_8_BIT) + MIDPOINT_8_BIT;
    return encode;
}

float3 DecodeYcbcrColor(float3 YCbCr) {
    YCbCr = float3(YCbCr.x, YCbCr.y / MIDPOINT_8_BIT - 1.0f, YCbCr.z / MIDPOINT_8_BIT - 1.0f);
    float R = YCbCr.x + 1.402f * YCbCr.z;
    float G = dot(float3(1.0f, -0.3441f, -0.7141f), YCbCr.xyz);
    float B = YCbCr.x + 1.772f * YCbCr.y;
    return max(float3(R, G, B), 0.0f) * max(float3(R, G, B), 0.0f);
}

struct MaterialParam {
    float3 normal;
    float3 albedo;
    float3 specular;
    float smoothness;
    float alpha;
    float visibility;
    float customDataA;
    float3 customDataB;
    float linearDepth;
    int lightModel;
};

void DecodeGbuffer(float4 buffer1, float4 buffer2, float4 buffer3, float4 buffer4, out MaterialParam material) {
    material.albedo = srgb2linear(buffer1.xyz);
    material.specular = buffer3.xyz;
    material.normal = DecodeNormal(buffer2.xyz);
    material.smoothness = buffer1.w;
    material.customDataA = buffer2.w;
    material.customDataB = 0.0f;
    material.alpha = saturate(frac(buffer4.w) / MAX_FRACTIONAL_8_BIT);
    material.linearDepth = buffer4.x;
    material.visibility = buffer4.z;
    material.lightModel = (int)floor(buffer4.w + 1e-4f);
    if (material.lightModel >= SHADINGMODELID_MASK || material.lightModel < 0)
        material.lightModel = SHADINGMODELID_DEFAULT;
    if (material.lightModel != SHADINGMODELID_DEFAULT) {
        material.specular = buffer3.xxx;
        material.customDataB = buffer3.yzw;
        if (material.lightModel == SHADINGMODELID_EMISSIVE)
            material.customDataA = buffer4.y;
    }
}

float SmoothnessToRoughness(float smoothness) {
    return max(1.0f - smoothness * smoothness, 0.045f);
}

float3 FresnelSchlick(float3 f0, float vh) {
    return f0 + (1.0f - f0) * pow5(saturate(1.0f - vh));
}

float SpecularOcclusion(float nv, float ao, float smoothness) {
    return saturate(pow(max(nv + ao, 1e-4f), exp2(-16.0f * (1.0f - smoothness) - 1.0f)) - 1.0f + ao);
}

// Ray-MMD BRDF.fxsub multi-model surface energy evaluation
void EvaluateSurfaceBRDF(MaterialParam m, float3 N, float3 L, float3 V, float shadow, out float3 diffOut, out float3 specOut) {
    float3 H = normalize(L + V);
    float nl = saturate(dot(N, L));
    float nv = abs(dot(N, V)) + 1e-5f;
    float nh = saturate(dot(N, H));
    float vh = saturate(dot(V, H));
    float roughness = SmoothnessToRoughness(m.smoothness);
    float a2 = roughness * roughness;
    a2 = max(a2 * a2, 1e-4f);

    // Burley Disney Diffuse
    float fd90 = 0.5f + 2.0f * vh * vh * roughness;
    float burley = (1.0f + (fd90 - 1.0f) * pow5(1.0f - nl)) * (1.0f + (fd90 - 1.0f) * pow5(1.0f - nv)) * INV_PI;
    float atten = min(shadow, saturate(nl * 4.0f));
    diffOut = burley * nl * atten;

    // GGX Trowbridge-Reitz D & Smith-Joint G
    float dDenom = (nh * nh * (a2 - 1.0f) + 1.0f);
    float D = a2 / max(PI * dDenom * dDenom, 1e-6f);
    float gv = nl * sqrt(nv * (nv - nv * a2) + a2);
    float gl = nv * sqrt(nl * (nl - nl * a2) + a2);
    float vis = 0.5f / max(gv + gl, 1e-5f);
    float3 F = FresnelSchlick(m.specular, vh);
    specOut = D * vis * F * nl * atten;

    if (m.lightModel == SHADINGMODELID_SKIN || m.lightModel == SHADINGMODELID_SUBSURFACE) {
        float wrap = saturate((dot(N, L) + 0.45f) / 1.45f);
        float3 sssTint = max(m.customDataB, float3(0.95f, 0.35f, 0.22f));
        diffOut += sssTint * wrap * (1.0f - nl) * m.customDataA * 0.35f * shadow;
    } else if (m.lightModel == SHADINGMODELID_CLOTH) {
        float invR = 1.0f / max(roughness, 0.07f);
        float sin2h = max(1.0f - nh * nh, 1e-4f);
        float dCloth = (2.0f + invR) * pow(sin2h, 0.5f * invR) * (0.5f * INV_PI);
        float visCloth = 1.0f / max(4.0f * (nl + nv - nl * nv), 1e-4f);
        specOut = dCloth * visCloth * max(m.customDataB, m.specular) * nl * atten;
    } else if (m.lightModel == SHADINGMODELID_CLEAR_COAT) {
        float ccRough = lerp(0.1f, 0.01f, m.customDataA);
        float ccA2 = max(ccRough * ccRough * ccRough * ccRough, 1e-4f);
        float ccDenom = nh * nh * (ccA2 - 1.0f) + 1.0f;
        float ccD = ccA2 / max(PI * ccDenom * ccDenom, 1e-6f);
        float ccF = 0.04f + 0.96f * pow5(1.0f - vh);
        specOut += (ccD * 0.25f * ccF * m.customDataA) * nl * atten;
    } else if (m.lightModel == SHADINGMODELID_CEL) {
        float celBand = smoothstep(0.35f, 0.40f, nl * shadow);
        diffOut = celBand * INV_PI;
    }
}
)HLSL";

static const char* kFullscreenQuadVS = R"HLSL(
float4 ViewportParams; // xy = 1/size, zw = size

struct VSIn {
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
};
struct VSOut {
    float4 pos : POSITION;
    float2 uv : TEXCOORD0;
};

VSOut FullscreenVS(VSIn i) {
    VSOut o;
    // DX9 half-texel alignment: shift clip position by (-1/W, +1/H) so pixel centers sample exact UVs
    o.pos = float4(i.pos.x - ViewportParams.x, i.pos.y + ViewportParams.y, 0.0f, 1.0f);
    o.uv = i.uv;
    return o;
}
)HLSL";

static const char* kMeshCommonVS = R"HLSL(
row_major float4x4 matWorld;
row_major float4x4 matView;
row_major float4x4 matProj;

struct MeshVSIn {
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
};
struct MeshVSOut {
    float4 pos : POSITION;
    float3 worldPos : TEXCOORD0;
    float3 viewPos : TEXCOORD1;
    float3 viewNormal : TEXCOORD2;
    float2 uv : TEXCOORD3;
};

MeshVSOut MeshVS(MeshVSIn i) {
    MeshVSOut o;
    float4 wp = mul(float4(i.pos, 1.0f), matWorld);
    float4 vp = mul(wp, matView);
    float4 cp = mul(vp, matProj);
    // Align DX9 rasterizer half-pixel offset with modern API pixel centers
    cp.x -= ViewportParams.x * cp.w;
    cp.y += ViewportParams.y * cp.w;
    o.pos = cp;
    o.worldPos = wp.xyz;
    o.viewPos = vp.xyz;
    float3 wn = mul(float4(i.normal, 0.0f), matWorld).xyz;
    o.viewNormal = normalize(mul(float4(wn, 0.0f), matView).xyz);
    o.uv = i.uv;
    return o;
}
)HLSL";

static const char* kAllPassesHLSL = R"HLSL(
sampler2D Samp0 : register(s0);
sampler2D Samp1 : register(s1);
sampler2D Samp2 : register(s2);
sampler2D Samp3 : register(s3);
sampler2D Samp4 : register(s4);
sampler2D Samp5 : register(s5);
sampler2D Samp6 : register(s6);
sampler2D Samp7 : register(s7);
sampler2D Samp8 : register(s8);
sampler2D Samp9 : register(s9);
sampler2D Samp10 : register(s10);
sampler2D Samp11 : register(s11);

// Shared parameter vectors (mirroring NG RayPassConstants)
float4 Param0;
float4 Param1;
float4 Param2;
float4 Param3;
float4 Param4;
float4 Param5;
row_major float4x4 MatAux0;
row_major float4x4 MatAux1;
row_major float4x4 MatAux2;
row_major float4x4 MatAux3;

// 1a. Forward Sky Background PS
float4 ForwardSkyPS(VSOut i) : COLOR0 {
    float3 zenith = Param0.xyz;
    float3 horizon = Param1.xyz;
    float3 ground = Param2.xyz;
    float y = 1.0f - i.uv.y * 2.0f;
    float3 sky = (y >= 0.0f) ? lerp(horizon, zenith, pow(saturate(y), 0.65f))
                             : lerp(horizon, ground, pow(saturate(-y), 0.75f));
    return float4(sky, 1.0f);
}

// 1b. Forward Base MatCap Mesh PS (Main/main.fx)
float4 ForwardMeshPS(MeshVSOut i) : COLOR0 {
    float4 texSample = tex2D(Samp0, i.uv);
    float alpha = texSample.a * Param0.w;
    clip((alpha - 0.999f).xxxx);
    float3 n = normalize(i.viewNormal);
    float2 mcUv = n.xy * 0.5f + 0.5f;
    mcUv.y = 1.0f - mcUv.y;
    float3 matcap = tex2D(Samp1, mcUv).rgb * Param1.x;
    return float4(matcap, 0.0f);
}

// 2. G-Buffer Dual 4-MRT PS (Materials/material_2.0.fx)
struct GBufferOut {
    float4 mrt0 : COLOR0;
    float4 mrt1 : COLOR1;
    float4 mrt2 : COLOR2;
    float4 mrt3 : COLOR3;
};

GBufferOut GBufferOpaquePS(MeshVSOut i) {
    float4 baseTex = tex2D(Samp0, i.uv);
    float alpha = baseTex.a * Param0.w;
    clip((alpha - 0.999f).xxxx);
    float3 albedoSrgb = saturate(baseTex.rgb * Param0.rgb);
    float3 n = normalize(i.viewNormal);
    float smoothness = saturate(Param1.x);
    float metalness = saturate(Param1.y);
    float customA = saturate(Param1.z);
    int modelId = (int)(Param1.w + 0.5f);
    float3 linearAlbedo = srgb2linear(albedoSrgb);
    float3 f0 = lerp(Param2.rgb, linearAlbedo, metalness);
    float emissiveIntensity = Param2.w;
    float visibility = saturate(Param3.x);
    float3 customB = Param3.yzw;

    GBufferOut o;
    o.mrt0 = float4(albedoSrgb, smoothness);
    o.mrt1 = float4(EncodeNormal(n), customA);
    if (modelId == SHADINGMODELID_DEFAULT)
        o.mrt2 = float4(f0, 0.0f);
    else
        o.mrt2 = float4(f0.x, customB);
    o.mrt3 = float4(max(i.viewPos.z, 0.01f), emissiveIntensity, visibility, (float)modelId + MAX_FRACTIONAL_8_BIT);
    return o;
}

GBufferOut GBufferAlphaPS(MeshVSOut i) {
    float4 baseTex = tex2D(Samp0, i.uv);
    float alpha = baseTex.a * Param0.w;
    clip((alpha - 0.01f).xxxx);
    if (alpha > 0.999f)
        clip(float4(-1.0f, -1.0f, -1.0f, -1.0f));
    float3 albedoSrgb = saturate(baseTex.rgb * Param0.rgb);
    float3 n = normalize(i.viewNormal);
    float smoothness = saturate(Param1.x);
    float metalness = saturate(Param1.y);
    float customA = saturate(Param1.z);
    int modelId = (int)(Param1.w + 0.5f);
    float3 linearAlbedo = srgb2linear(albedoSrgb);
    float3 f0 = lerp(Param2.rgb, linearAlbedo, metalness);
    float emissiveIntensity = Param2.w;
    float visibility = saturate(Param3.x);
    float3 customB = Param3.yzw;

    GBufferOut o;
    o.mrt0 = float4(albedoSrgb, smoothness);
    o.mrt1 = float4(EncodeNormal(n), customA);
    if (modelId == SHADINGMODELID_DEFAULT)
        o.mrt2 = float4(f0, 0.0f);
    else
        o.mrt2 = float4(f0.x, customB);
    o.mrt3 = float4(max(i.viewPos.z, 0.01f), emissiveIntensity, visibility, (float)modelId + saturate(alpha) * MAX_FRACTIONAL_8_BIT);
    return o;
}

// 3. PSSM Cascade Depth PS (Shadow/PSSM1..4.fx)
float4 PSSMCascadePS(MeshVSOut i) : COLOR0 {
    float4 baseTex = tex2D(Samp0, i.uv);
    clip((baseTex.a * Param0.w - 0.01f).xxxx);
    float linearZ = saturate((i.viewPos.z - Param0.x) / max(Param0.y - Param0.x, 1e-3f));
    return float4(linearZ, linearZ, linearZ, 1.0f);
}

// 4. SSAO Visibility Mask PS
float4 SSAOVisibilityPS(MeshVSOut i) : COLOR0 {
    float4 baseTex = tex2D(Samp0, i.uv);
    clip((baseTex.a * Param0.w - 0.01f).xxxx);
    float vis = saturate(Param0.x);
    return float4(vis, vis, vis, vis);
}

// 5. IBL Sky Lighting Probe PS (Shader/ibl.fxsub + skylighting.fxsub)
struct DualEnvOut {
    float4 opaqueEnv : COLOR0;
    float4 alphaEnv : COLOR1;
};

float3 EvalSkyIrradiance(float3 worldN) {
    float up = worldN.y * 0.5f + 0.5f;
    return lerp(Param1.rgb, Param0.rgb, up) * Param0.w;
}

float3 EvalSkyRadiance(float3 worldR, float roughness) {
    float up = saturate(worldR.y * 0.5f + 0.5f);
    float3 sky = lerp(Param1.rgb, Param0.rgb, pow(up, lerp(1.6f, 0.6f, roughness)));
    float sunLobe = pow(saturate(dot(worldR, normalize(Param2.xyz))), lerp(128.0f, 4.0f, roughness));
    return (sky + Param3.rgb * sunLobe * (1.0f - roughness * 0.8f)) * Param0.w;
}

float4 PackIBLYcbcr(float3 diff, float3 spec, float2 pixelPos) {
    float3 yd = EncodeYcbcr(diff);
    float3 ys = EncodeYcbcr(spec);
    bool even = fmod(floor(pixelPos.x) + floor(pixelPos.y), 2.0f) < 0.5f;
    return float4(yd.x, even ? yd.y : yd.z, ys.x, even ? ys.y : ys.z);
}

float4 IBLProbeSinglePS(VSOut i) : COLOR0 {
    float4 gb1 = tex2D(Samp0, i.uv);
    float4 gb2 = tex2D(Samp1, i.uv);
    float4 gb3 = tex2D(Samp2, i.uv);
    float4 gb4 = tex2D(Samp3, i.uv);
    if (gb4.x <= 0.0f)
        return float4(0.0f, MIDPOINT_8_BIT, 0.0f, MIDPOINT_8_BIT);

    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewRay = normalize(float3(ndc.x * Param4.x, ndc.y * Param4.y, 1.0f));
    float2 pix = floor(i.uv * ViewportParams.zw);

    MaterialParam m;
    DecodeGbuffer(gb1, gb2, gb3, gb4, m);
    if (m.alpha <= 1e-4f)
        return float4(0.0f, MIDPOINT_8_BIT, 0.0f, MIDPOINT_8_BIT);
    float3 V = -viewRay;
    float3 worldN = normalize(mul(float4(m.normal, 0.0f), MatAux0).xyz);
    float3 R = reflect(-V, m.normal);
    float3 worldR = normalize(mul(float4(R, 0.0f), MatAux0).xyz);
    float rough = SmoothnessToRoughness(m.smoothness);
    float3 diff = EvalSkyIrradiance(worldN) * INV_PI;
    float3 F = FresnelSchlick(m.specular, saturate(dot(m.normal, V)));
    float3 spec = EvalSkyRadiance(worldR, rough) * F * (1.0f - rough * 0.5f);
    return PackIBLYcbcr(diff, spec, pix);
}

// 6. Multi-Light Analytic & LTC Area Light Pass (Lighting/*)
struct MultiLightOut {
    float4 diffLight : COLOR0;
    float4 specLight : COLOR1;
    float4 alphaLight : COLOR2;
};

void EvalAnalyticLight(MaterialParam m, float3 viewPos, float3 V, out float3 dOut, out float3 sOut) {
    // Param0 = lightViewPos.xyz, lightRange
    // Param1 = lightColor.rgb * intensity, lightType (0=Point, 1=Spot, 2=SphereArea, 3=RectLTC)
    // Param2 = spotViewDir.xyz, cosOuterCone
    // Param3 = areaRadius / rectHalfX, rectHalfY, cosInnerCone, iesProfileStrength
    float3 Lvec = Param0.xyz - viewPos;
    float dist = length(Lvec);
    float3 L = Lvec / max(dist, 1e-4f);
    float rangeFactor = saturate(1.0f - pow(dist / max(Param0.w, 1e-3f), 4.0f));
    float atten = (rangeFactor * rangeFactor) / (dist * dist + 1.0f);

    int ltype = (int)(Param1.w + 0.5f);
    if (ltype == 1) {
        float cd = dot(-L, normalize(Param2.xyz));
        atten *= smoothstep(Param2.w, Param3.z, cd);
    } else if (ltype == 2) {
        // Karis Sphere Area Light representative point
        float3 R = reflect(-V, m.normal);
        float3 centerToRay = dot(Lvec, R) * R - Lvec;
        float3 closest = Lvec + centerToRay * saturate(Param3.x / max(length(centerToRay), 1e-4f));
        L = normalize(closest);
    } else if (ltype == 3) {
        // LTC-inspired finite solid-angle tube/rect broadening
        float3 R = reflect(-V, m.normal);
        L = normalize(lerp(L, R, saturate(Param3.x * 0.15f / max(dist, 0.5f))));
    }
    if (Param3.w > 0.0f) {
        float polar = dot(-L, float3(0.0f, -1.0f, 0.0f));
        atten *= lerp(1.0f, 0.35f + 0.65f * saturate(polar * 0.5f + 0.5f) * (0.8f + 0.2f * cos(polar * 6.0f)), Param3.w);
    }

    float3 brdfD, brdfS;
    EvaluateSurfaceBRDF(m, m.normal, L, V, 1.0f, brdfD, brdfS);
    dOut = brdfD * Param1.rgb * atten;
    sOut = brdfS * Param1.rgb * atten;
}

struct MultiLightOpaqueOut {
    float4 diffLight : COLOR0;
    float4 specLight : COLOR1;
};

MultiLightOpaqueOut MultiLightOpaquePS(VSOut i) {
    MultiLightOpaqueOut o;
    o.diffLight = 0.0f;
    o.specLight = 0.0f;

    float4 gb4 = tex2D(Samp3, i.uv);
    if (gb4.x <= 0.0f)
        return o;
    float4 gb1 = tex2D(Samp0, i.uv);
    float4 gb2 = tex2D(Samp1, i.uv);
    float4 gb3 = tex2D(Samp2, i.uv);

    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewRay = float3(ndc.x * Param4.x, ndc.y * Param4.y, 1.0f);
    float3 V = normalize(-viewRay);

    MaterialParam m;
    DecodeGbuffer(gb1, gb2, gb3, gb4, m);
    float3 viewPos = viewRay * m.linearDepth;
    float3 d, s;
    EvalAnalyticLight(m, viewPos, V, d, s);
    o.diffLight = float4(d, 0.0f);
    o.specLight = float4(s, 0.0f);
    return o;
}

float4 MultiLightAlphaPS(VSOut i) : COLOR0 {
    float4 gb8 = tex2D(Samp3, i.uv);
    if (gb8.x <= 0.0f)
        return 0.0f;
    float4 gb5 = tex2D(Samp0, i.uv);
    float4 gb6 = tex2D(Samp1, i.uv);
    float4 gb7 = tex2D(Samp2, i.uv);

    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewRay = float3(ndc.x * Param4.x, ndc.y * Param4.y, 1.0f);
    float3 V = normalize(-viewRay);

    MaterialParam ma;
    DecodeGbuffer(gb5, gb6, gb7, gb8, ma);
    if (ma.alpha <= 1e-4f)
        return 0.0f;
    float3 viewPos = viewRay * ma.linearDepth;
    float3 d, s;
    EvalAnalyticLight(ma, viewPos, V, d, s);
    return float4(d * ma.albedo + s, 0.0f);
}

// 7. Volumetric & Atmospheric Fog Pass (Fog/* + PhaseFunctions.fxsub)
float HenyeyGreenstein(float cosTheta, float g) {
    float g2 = g * g;
    return (1.0f - g2) / (4.0f * PI * pow(max(1.0f + g2 - 2.0f * g * cosTheta, 1e-4f), 1.5f));
}

float4 VolumetricFogPS(VSOut i) : COLOR0 {
    float4 gb4 = tex2D(Samp0, i.uv);
    float linearDepth = (gb4.x > 0.0f) ? gb4.x : Param0.w;
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewPos = float3(ndc.x * Param3.x, ndc.y * Param3.y, 1.0f) * linearDepth;
    float3 worldPos = mul(float4(viewPos, 1.0f), MatAux0).xyz;
    float3 camWorldPos = MatAux0[3].xyz;
    float3 rayDir = normalize(worldPos - camWorldPos);
    float dist = min(length(worldPos - camWorldPos), Param0.w);

    // Height exponential optical depth + Mie phase inscattering
    float density = Param0.x;
    float heightFalloff = Param0.y;
    float baseHeight = Param0.z;
    float h0 = camWorldPos.y - baseHeight;
    float opticalDepth = density * exp(-h0 * heightFalloff) * dist;
    if (abs(rayDir.y * heightFalloff) > 1e-3f) {
        float k = rayDir.y * heightFalloff;
        opticalDepth = density * exp(-h0 * heightFalloff) * (1.0f - exp(-k * dist)) / k;
    }
    opticalDepth = clamp(opticalDepth, 0.0f, 8.0f);
    float phase = HenyeyGreenstein(dot(rayDir, -normalize(Param2.xyz)), Param2.w);
    float3 fogColor = Param1.rgb * (1.0f + Param1.w * phase);
    float3 inscatter = fogColor * (1.0f - exp(-opticalDepth));
    return float4(inscatter, opticalDepth);
}

// 8. Backface Extruded Outline VS & PS (Outline/Fixed Color/outline.fx)
MeshVSOut OutlineVS(MeshVSIn i) {
    MeshVSOut o;
    float3 extruded = i.pos + normalize(i.normal) * Param0.w;
    float4 wp = mul(float4(extruded, 1.0f), matWorld);
    float4 vp = mul(wp, matView);
    float4 cp = mul(vp, matProj);
    cp.x -= ViewportParams.x * cp.w;
    cp.y += ViewportParams.y * cp.w;
    o.pos = cp;
    o.worldPos = wp.xyz;
    o.viewPos = vp.xyz;
    o.viewNormal = i.normal;
    o.uv = i.uv;
    return o;
}

float4 OutlinePS(MeshVSOut i) : COLOR0 {
    return float4(Param0.rgb, saturate(Param1.x));
}

// 9. Sun Shadow Reconstruction & Bilateral Blur (Shader/ShadowMapCascaded.fxsub + ShadowMap.fxsub)
float PcfTap(sampler2D cascSamp, float2 uv, float receiverDepth, float bias) {
    float caster = tex2D(cascSamp, uv).r;
    float hasCaster = step(0.0001f, caster);
    return lerp(1.0f, step(receiverDepth - bias, caster), hasCaster);
}

float SampleCascadePCF(sampler2D cascSamp, float2 uv, float receiverDepth, float texelSize, float bias) {
    float sum = 0.0f;
    sum += PcfTap(cascSamp, uv + float2(-texelSize, -texelSize), receiverDepth, bias);
    sum += PcfTap(cascSamp, uv + float2(0.0f,       -texelSize), receiverDepth, bias);
    sum += PcfTap(cascSamp, uv + float2( texelSize, -texelSize), receiverDepth, bias);
    sum += PcfTap(cascSamp, uv + float2(-texelSize,  0.0f     ), receiverDepth, bias);
    sum += PcfTap(cascSamp, uv,                                   receiverDepth, bias);
    sum += PcfTap(cascSamp, uv + float2( texelSize,  0.0f     ), receiverDepth, bias);
    sum += PcfTap(cascSamp, uv + float2(-texelSize,  texelSize), receiverDepth, bias);
    sum += PcfTap(cascSamp, uv + float2(0.0f,        texelSize), receiverDepth, bias);
    sum += PcfTap(cascSamp, uv + float2( texelSize,  texelSize), receiverDepth, bias);
    return sum / 9.0f;
}

float4 SunShadowGenPS(VSOut i) : COLOR0 {
    float4 gb2 = tex2D(Samp4, i.uv);
    float4 gb4 = tex2D(Samp5, i.uv);
    if (gb4.x <= 0.0f)
        return 1.0f;

    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewPos = float3(ndc.x * Param2.x, ndc.y * Param2.y, 1.0f) * gb4.x;
    float3 worldPos = mul(float4(viewPos, 1.0f), MatAux0).xyz;
    float3 viewN = DecodeNormal(gb2.xyz);
    float nl = saturate(dot(viewN, normalize(Param3.xyz)));
    float bias = lerp(Param1.z, Param1.y, nl);

    float shadow = 1.0f;
    if (gb4.x < Param0.x) {
        float4 lp = mul(float4(worldPos, 1.0f), MatAux1);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Samp0, suv, saturate(lp.z), Param1.x, bias);
    } else if (gb4.x < Param0.y) {
        float4 lp = mul(float4(worldPos, 1.0f), MatAux2);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Samp1, suv, saturate(lp.z), Param1.x, bias * 1.5f);
    } else {
        float4 lp = mul(float4(worldPos, 1.0f), MatAux3);
        float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f);
        if (all(suv >= 0.01f) && all(suv <= 0.99f))
            shadow = SampleCascadePCF(Samp2, suv, saturate(lp.z), Param1.x, bias * 2.0f);
    }

    // Contact shadow short screen-space raymarch
    if (Param1.w > 0.0f && shadow > 0.05f) {
        float3 stepView = normalize(Param3.xyz) * (gb4.x * 0.015f);
        float3 p = viewPos;
        [unroll]
        for (int s = 1; s <= 4; ++s) {
            p += stepView;
            float2 pNdc = p.xy / (max(p.z, 1e-3f) * Param2.xy);
            float2 pUv = float2(pNdc.x * 0.5f + 0.5f, 0.5f - pNdc.y * 0.5f);
            float inB = step(0.0f, pUv.x) * step(pUv.x, 1.0f) * step(0.0f, pUv.y) * step(pUv.y, 1.0f);
            float sceneZ = tex2D(Samp5, saturate(pUv)).x;
            float hit = inB * step(0.001f, sceneZ) * step(sceneZ + 0.02f, p.z) * step(p.z, sceneZ + 0.25f);
            shadow *= lerp(1.0f, 1.0f - 0.5f * Param1.w, hit);
        }
    }
    return float4(shadow, shadow, shadow, 1.0f);
}

float4 ShadowBilateralBlurPS(VSOut i) : COLOR0 {
    float centerShadow = tex2D(Samp0, i.uv).r;
    float centerDepth = tex2D(Samp1, i.uv).x;
    if (centerDepth <= 0.0f)
        return float4(centerShadow, centerShadow, centerShadow, 1.0f);
    float3 centerN = DecodeNormal(tex2D(Samp2, i.uv).xyz);
    float2 stepUv = Param0.xy;
    float weights[5] = {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};
    float sum = 0.0f, wsum = 0.0f;
    [unroll]
    for (int k = -2; k <= 2; ++k) {
        float2 uv = saturate(i.uv + stepUv * (float)k);
        float s = tex2D(Samp0, uv).r;
        float d = tex2D(Samp1, uv).x;
        float3 n = DecodeNormal(tex2D(Samp2, uv).xyz);
        float wd = exp(-abs(d - centerDepth) * Param0.z);
        float wn = pow(saturate(dot(n, centerN)), 8.0f);
        float w = weights[k + 2] * wd * max(wn, 0.05f);
        sum += s * w;
        wsum += w;
    }
    float res = sum / max(wsum, 1e-5f);
    return float4(res, res, res, 1.0f);
}

// 10. SSDO Horizon Occlusion & Bent Normal + Blur (Shader/PostProcessOcclusion.fxsub)
float4 SSDOPassPS(VSOut i) : COLOR0 {
    float4 gb2 = tex2D(Samp0, i.uv);
    float4 gb4 = tex2D(Samp1, i.uv);
    float visMask = tex2D(Samp2, i.uv).r;
    if (gb4.x <= 0.0f)
        return float4(0.5f, 0.5f, 0.0f, 1.0f);

    float3 N = DecodeNormal(gb2.xyz);
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 P = float3(ndc.x * Param1.x, ndc.y * Param1.y, 1.0f) * gb4.x;

    float radius = Param0.x / max(gb4.x, 1.0f);
    float bias = Param0.y;
    float aoScale = Param0.z;
    float occ = 0.0f;
    float3 bent = N;

    float2 dirs[8] = {
        float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1),
        float2(0.7071f, 0.7071f), float2(-0.7071f, 0.7071f),
        float2(0.7071f, -0.7071f), float2(-0.7071f, -0.7071f)
    };
    [unroll]
    for (int k = 0; k < 8; ++k) {
        float scale = (0.35f + 0.65f * (fmod((float)k, 4.0f) + 1.0f) * 0.25f);
        float2 suv = saturate(i.uv + dirs[k] * radius * scale);
        float sd = tex2D(Samp1, suv).x;
        float valid = step(0.001f, sd);
        float2 sNdc = float2(suv.x * 2.0f - 1.0f, 1.0f - suv.y * 2.0f);
        float3 sP = float3(sNdc.x * Param1.x, sNdc.y * Param1.y, 1.0f) * max(sd, 0.001f);
        float3 diff = sP - P;
        float dist = length(diff);
        float3 dir = diff / max(dist, 1e-4f);
        float falloff = saturate(1.0f - dist / max(Param0.w, 0.1f));
        float contrib = max(0.0f, dot(N, dir) - bias) * falloff * valid;
        occ += contrib;
        bent -= dir * contrib * 0.35f;
    }
    float ao = saturate(1.0f - (occ / 8.0f) * aoScale * visMask);
    bent = normalize(bent);
    return float4(bent * 0.5f + 0.5f, ao);
}

float4 SSDOBilateralBlurPS(VSOut i) : COLOR0 {
    float4 center = tex2D(Samp0, i.uv);
    float centerDepth = tex2D(Samp1, i.uv).x;
    if (centerDepth <= 0.0f)
        return center;
    float2 stepUv = Param0.xy;
    float weights[5] = {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};
    float4 sum = 0.0f;
    float wsum = 0.0f;
    [unroll]
    for (int k = -2; k <= 2; ++k) {
        float2 uv = saturate(i.uv + stepUv * (float)k);
        float4 s = tex2D(Samp0, uv);
        float d = tex2D(Samp1, uv).x;
        float w = weights[k + 2] * exp(-abs(d - centerDepth) * Param0.z);
        sum += s * w;
        wsum += w;
    }
    return sum / max(wsum, 1e-5f);
}

// Helper to decode checkerboard YCbCr IBL (Ray Shader/ibl.fxsub)
void SampleIBLYcbcr(sampler2D envSamp, float2 uv, float2 texelSize, out float3 diff, out float3 spec) {
    float4 c = tex2D(envSamp, uv);
    float4 l = tex2D(envSamp, uv - float2(texelSize.x, 0));
    float4 r = tex2D(envSamp, uv + float2(texelSize.x, 0));
    float4 u = tex2D(envSamp, uv - float2(0, texelSize.y));
    float4 d = tex2D(envSamp, uv + float2(0, texelSize.y));
    float2 chromaAvg = (l.yw + r.yw + u.yw + d.yw) * 0.25f;
    float2 pix = floor(uv * ViewportParams.zw);
    bool even = fmod(pix.x + pix.y, 2.0f) < 0.5f;
    float3 yd = even ? float3(c.x, c.y, chromaAvg.x) : float3(c.x, chromaAvg.x, c.y);
    float3 ys = even ? float3(c.z, c.w, chromaAvg.y) : float3(c.z, chromaAvg.y, c.w);
    diff = DecodeYcbcrColor(yd);
    spec = DecodeYcbcrColor(ys);
}

// 11. Deferred Opaque Shading (Shader/ShadingMaterials.fxsub)
struct DeferredOpaqueOut {
    float4 irradOrLit : COLOR0;
    float4 specOut : COLOR1;
};

DeferredOpaqueOut DeferredOpaquePS(VSOut i) {
    DeferredOpaqueOut o;
    float4 gb1 = tex2D(Samp0, i.uv);
    float4 gb2 = tex2D(Samp1, i.uv);
    float4 gb3 = tex2D(Samp2, i.uv);
    float4 gb4 = tex2D(Samp3, i.uv);

    if (gb4.x <= 0.0f) {
        o.irradOrLit = float4(0.0f, 0.0f, 0.0f, 0.0f);
        o.specOut = 0.0f;
        return o;
    }

    MaterialParam m;
    DecodeGbuffer(gb1, gb2, gb3, gb4, m);
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 V = normalize(-float3(ndc.x * Param2.x, ndc.y * Param2.y, 1.0f));
    float3 L = normalize(Param0.xyz); // View-space direction toward sun

    float shadow = tex2D(Samp4, i.uv).r;
    float4 ssdoSample = tex2D(Samp5, i.uv);
    float3 bentN = normalize(ssdoSample.xyz * 2.0f - 1.0f);
    float ssao = min(ssdoSample.w, m.visibility);
    float ssdoTerm = pow(saturate(1.0f - saturate(dot(bentN, L)) * 0.35f), max(Param2.z, 0.01f));
    float sunShadow = shadow * ssdoTerm;

    float3 sunDiff, sunSpec;
    EvaluateSurfaceBRDF(m, m.normal, L, V, sunShadow, sunDiff, sunSpec);
    float3 sunColor = Param1.rgb * Param0.w;
    float3 diffuse = sunDiff * sunColor + Param3.rgb * (1.0f - sunShadow);
    float3 specular = sunSpec * sunColor;

    // IBL
    float3 iblDiff, iblSpec;
    SampleIBLYcbcr(Samp6, i.uv, ViewportParams.xy, iblDiff, iblSpec);
    float envShadow = lerp(1.0f, min(shadow, saturate(dot(m.normal, L) * 3.0f)), Param1.w);
    diffuse += iblDiff * ssao * envShadow;
    specular += iblSpec * SpecularOcclusion(abs(dot(m.normal, V)) + 1e-5f, ssao, m.smoothness) * (envShadow * envShadow * envShadow);

    // Multi-light
    diffuse += tex2D(Samp7, i.uv).rgb;
    specular += tex2D(Samp8, i.uv).rgb;

    bool splitSSSS = Param2.w > 0.5f;
    if (splitSSSS) {
        float skinDepth = (m.lightModel == SHADINGMODELID_SKIN || m.lightModel == SHADINGMODELID_SUBSURFACE) ? m.linearDepth : 0.0f;
        o.irradOrLit = float4(diffuse, skinDepth);
        o.specOut = float4(specular, 0.0f);
    } else {
        o.irradOrLit = float4(diffuse * m.albedo + specular, m.linearDepth);
        o.specOut = 0.0f;
    }
    return o;
}

// 12. Screen-Space Subsurface Scattering (Shader/PostProcessScattering.fxsub)
float4 SSSSStencilTestPS(VSOut i) : COLOR0 {
    float skinDepth = tex2D(Samp0, i.uv).w;
    clip((skinDepth - 1e-4f).xxxx);
    return 0.0f;
}

float4 SSSSBlurPS(VSOut i) : COLOR0 {
    float4 center = tex2D(Samp0, i.uv);
    if (center.w <= 0.0f)
        return center;
    float2 dir = Param0.xy * (Param0.z / max(center.w, 1.0f));
    // Jimenez 6-tap separable skin profile weights (red wider than green/blue)
    float offsets[5] = {-2.0f, -1.0f, 0.0f, 1.0f, 2.0f};
    float3 profileW[5] = {
        float3(0.11f, 0.04f, 0.02f),
        float3(0.24f, 0.22f, 0.18f),
        float3(0.30f, 0.48f, 0.60f),
        float3(0.24f, 0.22f, 0.18f),
        float3(0.11f, 0.04f, 0.02f)
    };
    float3 sum = 0.0f, wsum = 0.0f;
    [unroll]
    for (int k = 0; k < 5; ++k) {
        float2 uv = saturate(i.uv + dir * offsets[k]);
        float4 s = tex2D(Samp0, uv);
        float hasSkin = step(0.0001f, s.w);
        float depthWeight = hasSkin * exp(-abs(s.w - center.w) * Param0.w);
        float isCenter = step(abs((float)k - 2.0f), 0.5f);
        float3 w = profileW[k] * lerp(depthWeight, 1.0f, isCenter);
        sum += s.rgb * w;
        wsum += w;
    }
    return float4(sum / max(wsum, 1e-5f), center.w);
}

float4 SSSSAlbedoModulatePS(VSOut i) : COLOR0 {
    float4 gb1 = tex2D(Samp0, i.uv);
    float4 gb4 = tex2D(Samp1, i.uv);
    if (gb4.x <= 0.0f)
        return 1.0f;
    return float4(srgb2linear(gb1.rgb), 1.0f);
}

float4 SSSSSpecularAddPS(VSOut i) : COLOR0 {
    return float4(tex2D(Samp0, i.uv).rgb, 0.0f);
}

// 13. Deferred Transparent + Glass Refraction + Fog + Emissive + Outline (Shader/ShadingMaterials.fxsub)
float4 DeferredTransparentPS(VSOut i) : COLOR0 {
    float4 gb5 = tex2D(Samp0, i.uv);
    float4 gb6 = tex2D(Samp1, i.uv);
    float4 gb7 = tex2D(Samp2, i.uv);
    float4 gb8 = tex2D(Samp3, i.uv);
    float4 gb3 = tex2D(Samp4, i.uv);
    float4 gb4 = tex2D(Samp5, i.uv);

    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 V = normalize(-float3(ndc.x * Param2.x, ndc.y * Param2.y, 1.0f));
    float3 L = normalize(Param0.xyz);

    MaterialParam ma;
    DecodeGbuffer(gb5, gb6, gb7, gb8, ma);
    bool hasAlphaGeom = (gb8.x > 0.0f && ma.alpha > 1e-4f);

    float2 iorOffset = (hasAlphaGeom && ma.lightModel == SHADINGMODELID_GLASS)
                           ? ma.normal.xy * ma.customDataA * 0.04f
                           : 0.0f;
    float2 refUv = saturate(i.uv + iorOffset);
    float4 opaqueShaded = tex2D(Samp6, refUv);
    float3 scnBase = tex2D(Samp7, refUv).rgb;
    float4 gb4Ref = tex2D(Samp5, refUv);
    float3 background = (gb4Ref.x > 0.0f) ? (opaqueShaded.rgb + scnBase) : scnBase;

    float3 lighting = background;
    float outDepth = (gb4.x > 0.0f) ? gb4.x : 0.0f;

    if (hasAlphaGeom) {
        float shadow = tex2D(Samp8, i.uv).r;
        float3 sunD, sunS;
        EvaluateSurfaceBRDF(ma, ma.normal, L, V, shadow, sunD, sunS);
        float3 alphaLit = (sunD * ma.albedo + sunS) * (Param1.rgb * Param0.w);
        float3 iblD, iblS;
        SampleIBLYcbcr(Samp9, i.uv, ViewportParams.xy, iblD, iblS);
        alphaLit += iblD * ma.albedo + iblS;
        alphaLit += tex2D(Samp10, i.uv).rgb;

        if (ma.lightModel == SHADINGMODELID_GLASS) {
            float3 dielectric = max(0.02f, ma.albedo);
            float3 fresnel = FresnelSchlick(ma.specular, saturate(dot(ma.normal, V)));
            lighting = lerp(background * dielectric, alphaLit, saturate(fresnel * ma.alpha));
        } else {
            lighting = lerp(background, alphaLit, ma.alpha);
        }
        outDepth = ma.linearDepth;
    }

    // Beer-Lambert Fog composite
    if (Param2.z > 0.5f) {
        float4 fog = tex2D(Samp11, i.uv);
        lighting = lighting * exp(-fog.a) + fog.rgb;
    }

    // Emissive from opaque GBuffer3/4 + transparent GBuffer7/8
    int opModel = (int)floor(gb4.w + 1e-4f);
    float3 emissive0 = (gb4.x > 0.0f && opModel == SHADINGMODELID_EMISSIVE) ? (gb3.yzw * gb4.y) : 0.0f;
    float3 emissive1 = (hasAlphaGeom && ma.lightModel == SHADINGMODELID_EMISSIVE) ? (ma.customDataB * ma.customDataA) : 0.0f;
    lighting += emissive0 * (hasAlphaGeom ? (1.0f - ma.alpha) : 1.0f) + emissive1;

    // Outline blend (Param3 = outline modulation; if enabled, OutlineMap bound via Param2.w)
    return float4(max(lighting, 0.0f), outDepth);
}

float4 OutlineCompositePS(VSOut i) : COLOR0 {
    float4 shaded = tex2D(Samp0, i.uv);
    float4 edge = tex2D(Samp1, i.uv);
    return float4(lerp(shaded.rgb, edge.rgb, edge.a * Param0.x), shaded.a);
}

// 14. Screen-Space Reflections (Shader/PostProcessSSR.fxsub)
float4 SSRConeTracePS(VSOut i) : COLOR0 {
    float4 gb1 = tex2D(Samp1, i.uv);
    float4 gb2 = tex2D(Samp2, i.uv);
    float4 gb3 = tex2D(Samp3, i.uv);
    float4 gb4 = tex2D(Samp4, i.uv);
    if (gb4.x <= 0.0f || gb1.w < Param0.z)
        return 0.0f;

    MaterialParam m;
    DecodeGbuffer(gb1, gb2, gb3, gb4, m);
    float2 ndc = float2(i.uv.x * 2.0f - 1.0f, 1.0f - i.uv.y * 2.0f);
    float3 viewPos = float3(ndc.x * Param1.x, ndc.y * Param1.y, 1.0f) * m.linearDepth;
    float3 V = normalize(-viewPos);
    float3 R = reflect(-V, m.normal);
    if (R.z <= -0.8f)
        return 0.0f;

    float stepLen = Param0.x;
    float thickness = Param0.y;
    float3 F = FresnelSchlick(m.specular, saturate(dot(m.normal, V)));
    float3 p = viewPos + m.normal * 0.03f;
    float4 best = 0.0f;
    [unroll]
    for (int s = 1; s <= 8; ++s) {
        p += R * stepLen * (1.0f + 0.30f * (float)s);
        float4 clipP = mul(float4(p, 1.0f), MatAux0);
        float invW = 1.0f / max(clipP.w, 1e-4f);
        float2 suv = float2(clipP.x * invW * 0.5f + 0.5f, 0.5f - clipP.y * invW * 0.5f);
        float inB = step(0.05f, p.z) * step(0.0f, suv.x) * step(suv.x, 1.0f) * step(0.0f, suv.y) * step(suv.y, 1.0f);
        float2 cUv = saturate(suv);
        float sceneZ = tex2D(Samp4, cUv).x;
        float hit = inB * step(0.001f, sceneZ) * step(sceneZ, p.z) * step(p.z - sceneZ, thickness) * step(best.a, 0.0001f);
        float2 edge = saturate(min(cUv, 1.0f - cUv) * 10.0f);
        float fade = edge.x * edge.y * (1.0f - (float)s * 0.125f);
        float3 hitColor = tex2D(Samp0, cUv).rgb;
        best = lerp(best, float4(hitColor * F, fade * m.smoothness * Param0.w), hit);
    }
    return best;
}

float4 GaussianBlurPS(VSOut i) : COLOR0 {
    float2 stepUv = Param0.xy;
    float weights[5] = {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};
    float4 sum = 0.0f;
    [unroll]
    for (int k = -2; k <= 2; ++k)
        sum += tex2D(Samp0, saturate(i.uv + stepUv * (float)k)) * weights[k + 2];
    return sum;
}

float4 SSRCombinePS(VSOut i) : COLOR0 {
    float4 base = tex2D(Samp0, i.uv);
    float smoothness = tex2D(Samp3, i.uv).w;
    float4 ssrSharp = tex2D(Samp1, i.uv);
    float4 ssrBlur = tex2D(Samp2, i.uv);
    float4 ssr = lerp(ssrBlur, ssrSharp, saturate(smoothness));
    return float4(base.rgb * (1.0f - ssr.a) + ssr.rgb * ssr.a, base.a);
}

// 15. Hexagonal Bokeh Depth of Field (Shader/PostProcessHexDOF.fxsub)
float4 BokehCoCPS(VSOut i) : COLOR0 {
    float4 shaded = tex2D(Samp0, i.uv);
    float depth = tex2D(Samp1, i.uv).x;
    if (depth <= 0.0f)
        depth = Param0.w;
    // Param0: x=focalDist, y=focalRegion, z=apertureScale, w=skyDepth
    float delta = (depth - Param0.x) / max(Param0.y, 0.1f);
    float coc = clamp(delta * Param0.z, -1.0f, 1.0f);
    return float4(shaded.rgb, coc);
}

struct HexBlurOut {
    float4 diag0 : COLOR0;
    float4 diag1 : COLOR1;
};

HexBlurOut BokehHexBlur1PS(VSOut i) {
    HexBlurOut o;
    float4 center = tex2D(Samp0, i.uv);
    float rad = abs(center.a) * Param0.z;
    float2 d0 = float2(0.0f, 1.0f) * ViewportParams.xy * rad;
    float2 d1 = float2(-0.8660254f, -0.5f) * ViewportParams.xy * rad;
    float4 sum0 = center, sum1 = center;
    float w0 = 1.0f, w1 = 1.0f;
    [unroll]
    for (int k = 1; k <= 4; ++k) {
        float t = (float)k / 4.0f;
        float4 s0 = tex2D(Samp0, saturate(i.uv + d0 * t));
        float cw0 = saturate(abs(s0.a) * 4.0f + 0.1f);
        sum0 += s0 * cw0; w0 += cw0;
        float4 s1 = tex2D(Samp0, saturate(i.uv + d1 * t));
        float cw1 = saturate(abs(s1.a) * 4.0f + 0.1f);
        sum1 += s1 * cw1; w1 += cw1;
    }
    o.diag0 = sum0 / w0;
    o.diag1 = sum1 / w1;
    return o;
}

float4 BokehHexGatherPS(VSOut i) : COLOR0 {
    float4 sharp = tex2D(Samp0, i.uv);
    float4 b0 = tex2D(Samp1, i.uv);
    float4 b1 = tex2D(Samp2, i.uv);
    float rad = abs(sharp.a) * Param0.z;
    float2 d2 = float2(0.8660254f, -0.5f) * ViewportParams.xy * rad;
    float3 sum = (b0.rgb + b1.rgb) * 0.5f;
    [unroll]
    for (int k = 1; k <= 4; ++k) {
        float t = (float)k / 4.0f;
        sum += (tex2D(Samp1, saturate(i.uv + d2 * t)).rgb +
                tex2D(Samp2, saturate(i.uv + d2 * t)).rgb) * 0.5f;
    }
    float3 hexColor = sum / 5.0f;
    float blend = smoothstep(0.05f, 0.65f, abs(sharp.a));
    return float4(lerp(sharp.rgb, hexColor, blend), sharp.a);
}

// 16. Eye Adaptation / Auto Exposure (Shader/PostProcessEyeAdaptation.fxsub)
float4 EyeLogLumPS(VSOut i) : COLOR0 {
    float3 c = tex2D(Samp0, i.uv).rgb;
    float lum = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
    float logL = clamp(log2(max(lum, 1e-4f)), -8.0f, 8.0f);
    return float4(logL, logL, logL, 1.0f);
}

float4 EyeAdaptPS(VSOut i) : COLOR0 {
    float sum = 0.0f;
    sum += tex2D(Samp0, float2(0.125f, 0.125f)).r + tex2D(Samp0, float2(0.375f, 0.125f)).r +
           tex2D(Samp0, float2(0.625f, 0.125f)).r + tex2D(Samp0, float2(0.875f, 0.125f)).r;
    sum += tex2D(Samp0, float2(0.125f, 0.375f)).r + tex2D(Samp0, float2(0.375f, 0.375f)).r +
           tex2D(Samp0, float2(0.625f, 0.375f)).r + tex2D(Samp0, float2(0.875f, 0.375f)).r;
    sum += tex2D(Samp0, float2(0.125f, 0.625f)).r + tex2D(Samp0, float2(0.375f, 0.625f)).r +
           tex2D(Samp0, float2(0.625f, 0.625f)).r + tex2D(Samp0, float2(0.875f, 0.625f)).r;
    sum += tex2D(Samp0, float2(0.125f, 0.875f)).r + tex2D(Samp0, float2(0.375f, 0.875f)).r +
           tex2D(Samp0, float2(0.625f, 0.875f)).r + tex2D(Samp0, float2(0.875f, 0.875f)).r;
    float avgLum = exp2(sum / 16.0f);
    float targetExposure = clamp(Param0.x / max(avgLum, 0.02f), Param0.y, Param0.z);
    float prevExposure = tex2D(Samp1, float2(0.5f, 0.5f)).r;
    if (prevExposure <= 0.0f || Param0.w >= 0.999f)
        return float4(targetExposure, targetExposure, targetExposure, 1.0f);
    float adapted = lerp(prevExposure, targetExposure, saturate(Param0.w));
    return float4(adapted, adapted, adapted, 1.0f);
}

// 17. HDR Glare, Multi-Level Bloom, Star Streaks & Ghost (Shader/PostProcessBloom.fxsub)
float4 GlareDetectionPS(VSOut i) : COLOR0 {
    float3 c = max(tex2D(Samp0, i.uv).rgb * Param0.y, 0.0f);
    float lum = max(c.r, max(c.g, c.b));
    float soft = saturate((lum - Param0.x + Param0.z) / max(2.0f * Param0.z, 1e-4f));
    float contrib = max(lum - Param0.x, 0.0f) + soft * soft * Param0.z * 0.5f;
    float3 bright = c * (contrib / max(lum, 1e-4f)) * Param0.w;
    return float4(min(bright, 32.0f), 1.0f);
}

float4 StarStreakPS(VSOut i) : COLOR0 {
    // Kawase streak filter along Param0.xy direction with attenuation Param0.z
    float2 stepUv = Param0.xy;
    float atten = Param0.z;
    float3 sum = 0.0f;
    float w = 1.0f, wsum = 0.0f;
    [unroll]
    for (int s = 0; s < 4; ++s) {
        sum += tex2D(Samp0, saturate(i.uv + stepUv * (float)s)).rgb * w;
        sum += tex2D(Samp0, saturate(i.uv - stepUv * (float)s)).rgb * w;
        wsum += 2.0f * w;
        w *= atten;
    }
    return float4(sum / max(wsum, 1e-4f) * Param1.rgb, 1.0f);
}

float4 GhostGlareCompPS(VSOut i) : COLOR0 {
    float3 b1 = tex2D(Samp0, i.uv).rgb;
    float3 b2 = tex2D(Samp1, i.uv).rgb;
    float3 b3 = tex2D(Samp2, i.uv).rgb;
    float3 streak = tex2D(Samp3, i.uv).rgb;
    // Lens ghost mirrored across screen center with radial falloff
    float2 ghostUv = 1.0f - i.uv;
    float2 centerVec = ghostUv - 0.5f;
    float radial = pow(saturate(1.0f - length(centerVec) * 1.6f), 2.0f);
    float3 ghost;
    ghost.r = tex2D(Samp1, saturate(ghostUv + centerVec * 0.04f)).r;
    ghost.g = tex2D(Samp1, saturate(ghostUv)).g;
    ghost.b = tex2D(Samp1, saturate(ghostUv - centerVec * 0.04f)).b;
    float3 total = b1 * 0.45f + b2 * 0.35f + b3 * 0.20f + streak * Param0.x + ghost * radial * Param0.y;
    return float4(total * Param1.rgb, 1.0f);
}

// 18. Chromatic Dispersion, Color Grading & 7 Filmic Tonemappers (Shader/PostProcessHDR.fxsub + ColorGrading.fxsub)
float3 ColorTemperatureToRGB(float kelvin) {
    float temp = clamp(kelvin, 1000.0f, 40000.0f) / 100.0f;
    float r, g, b;
    if (temp <= 66.0f) {
        r = 1.0f;
        g = saturate((99.4708f * log(max(temp, 1.0f)) - 161.11957f) / 255.0f);
        b = (temp <= 19.0f) ? 0.0f : saturate((138.51773f * log(max(temp - 10.0f, 1.0f)) - 305.0448f) / 255.0f);
    } else {
        r = saturate(329.69873f * pow(temp - 60.0f, -0.13320476f) / 255.0f);
        g = saturate(288.12217f * pow(temp - 60.0f, -0.07551485f) / 255.0f);
        b = 1.0f;
    }
    return float3(r, g, b);
}

float3 TonemapCurve(float3 x, int op) {
    x = max(x, 0.0f);
    if (op == 0) {
        return saturate(x);
    } else if (op == 1) {
        // Reinhard luminance-preserving
        return x / (1.0f + x);
    } else if (op == 2 || op == 3) {
        // Hable / Uncharted2
        float A = 0.15f, B = 0.50f, C = 0.10f, D = 0.20f, E = 0.02f, F = 0.30f;
        float W = (op == 2) ? 4.0f : 8.0f;
        float3 curr = ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
        float whiteScale = 1.0f / (((W * (A * W + C * B) + D * E) / (W * (A * W + B) + D * F)) - E / F);
        return saturate(curr * whiteScale);
    } else if (op == 4) {
        // Hejl 2015 filmic (Ray-MMD default HDR_TONEMAP_OPERATOR = 4)
        float4 vh = float4(x, 4.0f);
        float4 va = 1.425f * vh + 0.05f;
        float4 vf = (vh * va + 0.004f) / (vh * (va + 0.55f) + 0.0491f) - 0.0821f;
        return saturate(vf.rgb / max(vf.www, 1e-4f));
    } else if (op == 5) {
        // ACES Filmic (Knarkowicz)
        return saturate((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
    } else {
        // NaughtyDog
        float A = -2.5f, B = 0.45f;
        return saturate(1.0f - exp(A * pow(x, B)));
    }
}

float4 HDRTonemappingPS(VSOut i) : COLOR0 {
    // Chromatic dispersion
    float2 centered = i.uv - 0.5f;
    float disp = Param0.z * dot(centered, centered);
    float3 hdr;
    hdr.r = tex2D(Samp0, saturate(i.uv + centered * disp)).r;
    hdr.g = tex2D(Samp0, i.uv).g;
    hdr.b = tex2D(Samp0, saturate(i.uv - centered * disp)).b;

    // Bloom add
    float3 bloom = tex2D(Samp1, i.uv).rgb * Param0.y;
    hdr += bloom;

    // Auto exposure multiplier if enabled
    float autoExp = (Param3.w > 0.5f) ? tex2D(Samp2, float2(0.5f, 0.5f)).r : 1.0f;
    hdr *= Param0.x * autoExp;

    // Vignette
    float dist2 = dot(centered, centered) * 4.0f;
    hdr *= saturate(1.0f - Param0.w * dist2 * 0.45f);

    // White balance (Kelvin relative to D66 = 6600K)
    float3 wb = ColorTemperatureToRGB(6600.0f) / max(ColorTemperatureToRGB(Param2.x), 1e-3f);
    hdr *= wb;

    // Color Balance (Param3.xyz = BalanceP - BalanceM)
    hdr = max(hdr * (1.0f + Param3.xyz), 0.0f);

    // Contrast & Saturation in linear space
    float lumaLin = dot(hdr, float3(0.2126f, 0.7152f, 0.0722f));
    hdr = max(lerp(lumaLin.xxx, hdr, Param1.y), 0.0f);
    hdr = pow(max(hdr, 1e-5f), Param1.x);

    // Filmic tonemapping + Gamma/sRGB
    int op = (int)(Param1.w + 0.5f);
    float3 ldr = TonemapCurve(hdr, op);
    ldr = linear2srgb(pow(max(ldr, 1e-5f), Param1.z));

    // Luminance in alpha for FXAA/SMAA
    float lumaSrgb = dot(ldr, float3(0.299f, 0.587f, 0.114f));
    return float4(ldr, lumaSrgb);
}

// 19. Post Anti-Aliasing: FXAA / SMAA-style Edge Blend / TAA (Shader/FXAA3.fxsub + SMAA.fxsub + TAA.fxsub)
float4 AntiAliasingPS(VSOut i) : COLOR0 {
    int mode = (int)(Param0.x + 0.5f);
    float4 cM = tex2D(Samp0, i.uv);
    if (mode == 0)
        return float4(cM.rgb, 1.0f);

    float2 rcpFrame = ViewportParams.xy;
    float lM = cM.a;
    float lN = tex2D(Samp0, i.uv + float2(0.0f, -rcpFrame.y)).a;
    float lS = tex2D(Samp0, i.uv + float2(0.0f,  rcpFrame.y)).a;
    float lW = tex2D(Samp0, i.uv + float2(-rcpFrame.x, 0.0f)).a;
    float lE = tex2D(Samp0, i.uv + float2( rcpFrame.x, 0.0f)).a;

    float lMin = min(lM, min(min(lN, lS), min(lW, lE)));
    float lMax = max(lM, max(max(lN, lS), max(lW, lE)));
    float range = lMax - lMin;

    if (range < max(Param0.z, lMax * Param0.y)) {
        if (mode == 6) {
            float3 hist = tex2D(Samp1, i.uv + Param1.xy).rgb;
            return float4(lerp(cM.rgb, hist, Param0.w), 1.0f);
        }
        return float4(cM.rgb, 1.0f);
    }

    float lNW = tex2D(Samp0, i.uv + float2(-rcpFrame.x, -rcpFrame.y)).a;
    float lNE = tex2D(Samp0, i.uv + float2( rcpFrame.x, -rcpFrame.y)).a;
    float lSW = tex2D(Samp0, i.uv + float2(-rcpFrame.x,  rcpFrame.y)).a;
    float lSE = tex2D(Samp0, i.uv + float2( rcpFrame.x,  rcpFrame.y)).a;

    float2 dir;
    dir.x = -((lNW + lNE) - (lSW + lSE));
    dir.y =  ((lNW + lSW) - (lNE + lSE));
    float dirReduce = max((lNW + lNE + lSW + lSE) * (0.25f * 0.25f), 1.0f / 128.0f);
    float rcpDirMin = 1.0f / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    float spanMax = (mode >= 2 && mode <= 5) ? 12.0f : 8.0f;
    dir = clamp(dir * rcpDirMin, -spanMax, spanMax) * rcpFrame;

    float3 rgbA = 0.5f * (
        tex2D(Samp0, saturate(i.uv + dir * (1.0f / 3.0f - 0.5f))).rgb +
        tex2D(Samp0, saturate(i.uv + dir * (2.0f / 3.0f - 0.5f))).rgb);
    float3 rgbB = rgbA * 0.5f + 0.25f * (
        tex2D(Samp0, saturate(i.uv + dir * -0.5f)).rgb +
        tex2D(Samp0, saturate(i.uv + dir *  0.5f)).rgb);
    float lB = dot(rgbB, float3(0.299f, 0.587f, 0.114f));
    float3 aa = (lB < lMin || lB > lMax) ? rgbA : rgbB;

    if (mode == 6) {
        float3 nMin = min(cM.rgb, min(rgbA, rgbB));
        float3 nMax = max(cM.rgb, max(rgbA, rgbB));
        float3 hist = clamp(tex2D(Samp1, saturate(i.uv + Param1.xy)).rgb, nMin, nMax);
        aa = lerp(aa, hist, Param0.w);
    }
    return float4(aa, 1.0f);
}
)HLSL";

} // namespace mds_ray_dx9
