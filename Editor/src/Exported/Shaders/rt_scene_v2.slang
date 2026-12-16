// Cat Splat Engine v2 — RE9-Grade Vulkan 1.3 Hardware Ray-Traced PBR + HDR IBL Shader.
// Pass 1 (Linear HDR Radiance + Geometric G-Buffer):
//  - Smooth vertex normals + Gram-Schmidt TBN tangent-space normal mapping
//  - Full PBR texture atlases: Albedo (sRGB), Normal (linear), ORM (AO/Roughness/Metallic)
//  - HDR equirectangular IBL skybox + diffuse/specular environment lighting
//  - Soft area-light sun shadows + dynamic Point & Spot lights with hardware RayQuery shadows
//  - Ray-traced ambient occlusion (RTAO) + GGX glossy 2nd-bounce hardware reflections
//  - Outputs linear HDR radiance (gOutHDR, RGBA16F) and normal+depth (gOutGBuf, RGBA16F)
//    for Pass 2 (rt_temporal_denoise.slang).

struct SceneRayParams
{
    uint   width;
    uint   height;
    uint   lightCount;
    uint   frameIndex;
    float4 cameraPos;     // xyz = world eye,     w = fovTan
    float4 cameraForward; // xyz = forward,       w = featureFlags (bit0=refl, bit1=rtao, bit2=softSun, bit3=hasEnvMap)
    float4 cameraRight;   // xyz = right,         w = iblIntensity
    float4 cameraUp;      // xyz = up,            w = skyIntensity
    float4 sunDir;        // xyz = to-sun dir,    w = sunIntensity
    float4 sunColor;      // xyz = linear sun RGB,w = timeSeconds
};

struct RTInstanceInfo
{
    uint   vertexOffset;
    float  metallic;
    float  roughness;
    uint   flags;         // bit0=hasNormalMap, bit1=hasRoughnessMap, bit2=hasMetallicMap, bit3=hasAoMap
    float4 baseColor;     // rgb = linear baseColor, a = scalar AO
    float4 albedoRect;    // xy = tile UV origin, zw = tile UV size
    float4 normalRect;    // xy = tile UV origin, zw = tile UV size
    float4 ormRect;       // xy = tile UV origin, zw = tile UV size
    float4 emissive;      // rgb = linear emissive, a = 0
};

struct RTVertexAttr
{
    float4 normalAndU;    // xyz = object normal,  w = u
    float4 tangentAndV;   // xyz = object tangent, w = v
    float4 bitangentSign; // x = handedness (+1 or -1)
};

struct RTLight
{
    float4 posAndRange;   // xyz = world pos, w = range
    float4 colorAndInt;   // xyz = linear RGB, w = intensity
    float4 dirAndType;    // xyz = spot aim dir, w = type (0 = point, 1 = spot)
    float4 coneCos;       // x = innerCos, y = outerCos
};

[[vk::binding(0, 0)]] RWTexture2D<float4> gOutHDR;
[[vk::binding(1, 0)]] RaytracingAccelerationStructure gScene;
[[vk::binding(2, 0)]] ConstantBuffer<SceneRayParams> gParams;
[[vk::binding(3, 0)]] StructuredBuffer<RTInstanceInfo> gInstances;
[[vk::binding(4, 0)]] StructuredBuffer<RTVertexAttr> gVertexAttrs;
[[vk::binding(5, 0)]] StructuredBuffer<RTLight> gLights;
[[vk::binding(6, 0)]] Texture2D<float4> gAlbedoAtlas;
[[vk::binding(7, 0)]] SamplerState gSampler;
[[vk::binding(8, 0)]] Texture2D<float4> gNormalAtlas;
[[vk::binding(9, 0)]] Texture2D<float4> gOrmAtlas;
[[vk::binding(10, 0)]] Texture2D<float4> gEnvMap;
[[vk::binding(11, 0)]] RWTexture2D<float4> gOutGBuf;

static const float kPi = 3.14159265;

// Fast PCG hash for stratified temporal jitter (soft sun, RTAO, rough reflections)
uint pcgHash(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float rand01(inout uint seed)
{
    seed = pcgHash(seed);
    return float(seed & 0x00FFFFFFu) / 16777216.0;
}

void buildOrthonormalBasis(float3 n, out float3 t, out float3 b)
{
    float3 up = (abs(n.y) < 0.999) ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

float3 sampleCosineHemisphere(float3 n, float u1, float u2)
{
    float r = sqrt(saturate(u1));
    float phi = 2.0 * kPi * u2;
    float x = r * cos(phi);
    float z = r * sin(phi);
    float y = sqrt(max(0.0, 1.0 - u1));
    float3 t, b;
    buildOrthonormalBasis(n, t, b);
    return normalize(t * x + b * z + n * y);
}

float3 sampleCone(float3 dir, float coneRadius, float u1, float u2)
{
    float r = coneRadius * sqrt(saturate(u1));
    float phi = 2.0 * kPi * u2;
    float3 t, b;
    buildOrthonormalBasis(dir, t, b);
    return normalize(dir + t * (r * cos(phi)) + b * (r * sin(phi)));
}

float3 sampleSky(float3 dir, uint featureFlags, float skyScale)
{
    if ((featureFlags & 8u) != 0u)
    {
        float3 d = normalize(dir);
        float u = atan2(d.z, d.x) / (2.0 * kPi) + 0.5;
        float v = acos(clamp(d.y, -1.0, 1.0)) / kPi;
        float3 hdr = gEnvMap.SampleLevel(gSampler, float2(u, v), 0.0).rgb;
        // Clamp extreme HDR sun fireflies for clean temporal stability
        return min(hdr, float3(16.0, 16.0, 16.0)) * max(skyScale, 0.05);
    }
    float3 horizon = float3(0.68, 0.75, 0.86);
    float3 zenith  = float3(0.18, 0.36, 0.68);
    float3 ground  = float3(0.18, 0.19, 0.22);
    float3 sky = (dir.y >= 0.0) ? lerp(horizon, zenith, pow(saturate(dir.y), 0.65))
                                : lerp(horizon, ground, saturate(-dir.y * 2.5));
    float sunAmt = pow(saturate(dot(dir, normalize(gParams.sunDir.xyz))), 96.0);
    return (sky + gParams.sunColor.xyz * sunAmt * 1.8) * max(skyScale, 0.05);
}

void fetchSurfaceAttr(uint instId, uint primIdx, float2 bary, float3x4 o2w, float3 rayDir,
                      out float3 outGeomN, out float3 outWorldT, out float outSign, out float2 outUV)
{
    RTInstanceInfo info = gInstances[instId];
    uint base = info.vertexOffset + primIdx * 3u;
    float w0 = 1.0 - bary.x - bary.y;

    RTVertexAttr a0 = gVertexAttrs[base + 0u];
    RTVertexAttr a1 = gVertexAttrs[base + 1u];
    RTVertexAttr a2 = gVertexAttrs[base + 2u];

    float3 nObj = a0.normalAndU.xyz * w0 + a1.normalAndU.xyz * bary.x + a2.normalAndU.xyz * bary.y;
    float nLen2 = dot(nObj, nObj);
    nObj = (nLen2 < 1e-6) ? float3(0.0, 1.0, 0.0) : (nObj * rsqrt(nLen2));

    float3 tObj = a0.tangentAndV.xyz * w0 + a1.tangentAndV.xyz * bary.x + a2.tangentAndV.xyz * bary.y;
    float tLen2 = dot(tObj, tObj);
    tObj = (tLen2 < 1e-6) ? float3(1.0, 0.0, 0.0) : (tObj * rsqrt(tLen2));

    float3 nWorld = normalize(float3(
        dot(o2w[0].xyz, nObj),
        dot(o2w[1].xyz, nObj),
        dot(o2w[2].xyz, nObj)));
    if (dot(nWorld, rayDir) > 0.0) nWorld = -nWorld;

    float3 tWorld = float3(
        dot(o2w[0].xyz, tObj),
        dot(o2w[1].xyz, tObj),
        dot(o2w[2].xyz, tObj));
    // Gram-Schmidt orthogonalize tangent against world normal
    tWorld = tWorld - nWorld * dot(nWorld, tWorld);
    float tw2 = dot(tWorld, tWorld);
    if (tw2 < 1e-6)
    {
        float3 fallbackB;
        buildOrthonormalBasis(nWorld, tWorld, fallbackB);
    }
    else
    {
        tWorld *= rsqrt(tw2);
    }

    outGeomN  = nWorld;
    outWorldT = tWorld;
    outSign   = (a0.bitangentSign.x < 0.0) ? -1.0 : 1.0;
    outUV = float2(
        a0.normalAndU.w  * w0 + a1.normalAndU.w  * bary.x + a2.normalAndU.w  * bary.y,
        a0.tangentAndV.w * w0 + a1.tangentAndV.w * bary.x + a2.tangentAndV.w * bary.y);
}

float3 sampleAlbedo(RTInstanceInfo info, float2 uv)
{
    float2 wrapped = frac(uv);
    float2 atlasUV = info.albedoRect.xy + wrapped * info.albedoRect.zw;
    float3 texSRGB = gAlbedoAtlas.SampleLevel(gSampler, atlasUV, 0.0).rgb;
    float3 texLin  = pow(max(texSRGB, 0.0001), 2.2);
    return texLin * info.baseColor.xyz;
}

float3 applyNormalMap(RTInstanceInfo info, float2 uv, float3 geomN, float3 worldT, float bitangentSign)
{
    if ((info.flags & 1u) == 0u) return geomN;
    float2 wrapped = frac(uv);
    float2 atlasUV = info.normalRect.xy + wrapped * info.normalRect.zw;
    float3 nTex = gNormalAtlas.SampleLevel(gSampler, atlasUV, 0.0).xyz * 2.0 - 1.0;
    float3 B = cross(geomN, worldT) * bitangentSign;
    float3 mapped = normalize(worldT * nTex.x + B * nTex.y + geomN * max(nTex.z, 0.05));
    return mapped;
}

void sampleMaterialORM(RTInstanceInfo info, float2 uv, out float outAO, out float outRough, out float outMetal)
{
    outAO    = saturate(info.baseColor.w);
    outRough = clamp(info.roughness, 0.045, 1.0);
    outMetal = saturate(info.metallic);

    if ((info.flags & (2u | 4u | 8u)) != 0u)
    {
        float2 wrapped = frac(uv);
        float2 atlasUV = info.ormRect.xy + wrapped * info.ormRect.zw;
        float3 orm = gOrmAtlas.SampleLevel(gSampler, atlasUV, 0.0).rgb;
        if ((info.flags & 8u) != 0u) outAO    *= orm.r;
        if ((info.flags & 2u) != 0u) outRough  = clamp(orm.g * max(info.roughness, 0.045), 0.045, 1.0);
        if ((info.flags & 4u) != 0u) outMetal  = saturate(orm.b * max(info.metallic, 1.0));
    }
}

bool traceShadowSegment(float3 origin, float3 dir, float maxDist)
{
    RayDesc shadowRay;
    shadowRay.Origin    = origin;
    shadowRay.Direction = dir;
    shadowRay.TMin      = 0.015;
    shadowRay.TMax      = maxDist;

    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> sq;
    sq.TraceRayInline(gScene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, shadowRay);
    while (sq.Proceed()) {}
    return (sq.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
}

// Cook-Torrance GGX + Smith-GGX Geometry + Schlick Fresnel
float3 evalDirectPBR(float3 albedo, float metallic, float roughness,
                     float3 N, float3 V, float3 L, float3 radiance)
{
    float ndotl = saturate(dot(N, L));
    float ndotv = max(dot(N, V), 0.001);
    if (ndotl <= 0.0) return float3(0.0, 0.0, 0.0);

    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 H = normalize(L + V);
    float ndoth = saturate(dot(N, H));
    float vdoth = saturate(dot(V, H));

    float a = max(roughness * roughness, 0.002);
    float a2 = a * a;
    float denom = (ndoth * ndoth * (a2 - 1.0) + 1.0);
    float D = a2 / max(kPi * denom * denom, 1e-5);

    float k = (roughness + 1.0);
    k = (k * k) * 0.125;
    float gV = ndotv / (ndotv * (1.0 - k) + k);
    float gL = ndotl / (ndotl * (1.0 - k) + k);
    float G = gV * gL;

    float3 F = F0 + (1.0 - F0) * pow(1.0 - vdoth, 5.0);
    float3 kD = (1.0 - F) * (1.0 - metallic);
    float3 spec = (D * G * F) / max(4.0 * ndotv * ndotl, 0.001);
    return (kD * albedo / kPi + spec) * radiance * ndotl;
}

float3 evalIBLAmbient(float3 albedo, float metallic, float roughness, float ao,
                      float3 N, float3 V, uint featureFlags, float iblIntensity)
{
    float ndotv = saturate(dot(N, V));
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 F = F0 + (max(float3(1.0 - roughness, 1.0 - roughness, 1.0 - roughness), F0) - F0) * pow(1.0 - ndotv, 5.0);
    float3 kD = (1.0 - F) * (1.0 - metallic);

    // Diffuse irradiance approximation from HDR environment map or hemisphere sky
    float3 diffEnv = 0.55 * sampleSky(N, featureFlags, 1.0) +
                     0.30 * sampleSky(normalize(N + float3(0.0, 0.6, 0.0)), featureFlags, 1.0) +
                     0.15 * sampleSky(float3(0.0, 1.0, 0.0), featureFlags, 1.0);

    float3 R = reflect(-V, N);
    float3 specEnv = lerp(sampleSky(R, featureFlags, 1.0), diffEnv, saturate(roughness * roughness));

    return (kD * albedo * diffEnv * 0.42 + F * specEnv * (0.45 * (1.0 - roughness * 0.6))) *
           ao * max(iblIntensity, 0.05);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= gParams.width || dtid.y >= gParams.height)
        return;

    uint featureFlags = uint(gParams.cameraForward.w + 0.5);
    float fovTan       = gParams.cameraPos.w;
    float iblIntensity = gParams.cameraRight.w;
    float skyIntensity = gParams.cameraUp.w;

    // Per-pixel, per-frame deterministic PRNG for soft shadows, RTAO, and glossy scatter
    uint seed = pcgHash(dtid.x * 1973u + dtid.y * 9277u + gParams.frameIndex * 26699u + 17u);

    float2 uv  = (float2(dtid.xy) + 0.5) / float2(gParams.width, gParams.height);
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float aspect = float(gParams.width) / float(gParams.height);

    float3 rayDir = normalize(
        gParams.cameraForward.xyz +
        gParams.cameraRight.xyz * (ndc.x * aspect * fovTan) +
        gParams.cameraUp.xyz    * (ndc.y * fovTan));

    RayDesc primaryRay;
    primaryRay.Origin    = gParams.cameraPos.xyz;
    primaryRay.Direction = rayDir;
    primaryRay.TMin      = 0.01;
    primaryRay.TMax      = 1000.0;

    RayQuery<RAY_FLAG_NONE> pq;
    pq.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, primaryRay);
    while (pq.Proceed()) {}

    float3 finalHDR;
    float4 gbuf = float4(0.0, 0.0, 0.0, 0.0); // w == 0 marks sky

    if (pq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        float    tHit    = pq.CommittedRayT();
        float3   hitPos  = primaryRay.Origin + primaryRay.Direction * tHit;
        uint     instId  = pq.CommittedInstanceID();
        uint     primIdx = pq.CommittedPrimitiveIndex();
        float2   bary    = pq.CommittedTriangleBarycentrics();
        float3x4 o2w     = pq.CommittedObjectToWorld3x4();

        RTInstanceInfo info = gInstances[instId];
        float3 geomN, worldT;
        float  bitangentSign;
        float2 surfUV;
        fetchSurfaceAttr(instId, primIdx, bary, o2w, rayDir, geomN, worldT, bitangentSign, surfUV);

        float3 N = applyNormalMap(info, surfUV, geomN, worldT, bitangentSign);
        float3 albedo = sampleAlbedo(info, surfUV);
        float  matAO, roughness, metallic;
        sampleMaterialORM(info, surfUV, matAO, roughness, metallic);

        float3 V = -rayDir;
        float3 sunDir = normalize(gParams.sunDir.xyz);
        float3 sunRad = gParams.sunColor.xyz * max(gParams.sunDir.w, 1.0);
        float3 shadowOrig = hitPos + geomN * 0.025;

        // Hardware Ray-Traced Ambient Occlusion (1 cosine-weighted hemisphere ray per frame,
        // temporally accumulated by Pass 2 for ultra-clean contact shadows!)
        float rtao = 1.0;
        if ((featureFlags & 2u) != 0u)
        {
            float3 aoDir = sampleCosineHemisphere(N, rand01(seed), rand01(seed));
            if (traceShadowSegment(shadowOrig, aoDir, 2.2))
            {
                rtao = 0.25;
            }
        }

        float3 accum = evalIBLAmbient(albedo, metallic, roughness, matAO * rtao,
                                      N, V, featureFlags, iblIntensity) +
                       info.emissive.xyz;

        // Directional sun with optional soft area-light penumbra jitter
        float3 sunSampleDir = sunDir;
        if ((featureFlags & 4u) != 0u)
        {
            sunSampleDir = sampleCone(sunDir, 0.022, rand01(seed), rand01(seed));
        }
        if (!traceShadowSegment(shadowOrig, sunSampleDir, 500.0))
        {
            accum += evalDirectPBR(albedo, metallic, roughness, N, V, sunDir, sunRad);
        }

        // Dynamic Point & Spot lights with per-light hardware ray-traced shadows
        for (uint li = 0u; li < gParams.lightCount; ++li)
        {
            RTLight lt = gLights[li];
            float3 toL = lt.posAndRange.xyz - hitPos;
            float dist2 = dot(toL, toL);
            float range = max(lt.posAndRange.w, 0.01);
            if (dist2 >= range * range || dist2 < 1e-6) continue;

            float dist = sqrt(dist2);
            float3 L = toL / dist;
            if (dot(N, L) <= 0.0) continue;

            float atten = saturate(1.0 - dist / range);
            atten = (atten * atten) / (1.0 + dist2 * 0.25);

            if (lt.dirAndType.w > 0.5)
            {
                float theta = dot(-L, normalize(lt.dirAndType.xyz));
                float spot = saturate((theta - lt.coneCos.y) / max(lt.coneCos.x - lt.coneCos.y, 1e-4));
                atten *= spot * spot;
                if (atten <= 1e-4) continue;
            }

            if (!traceShadowSegment(shadowOrig, L, max(dist - 0.03, 0.02)))
            {
                float3 rad = lt.colorAndInt.xyz * lt.colorAndInt.w * atten;
                accum += evalDirectPBR(albedo, metallic, roughness, N, V, L, rad);
            }
        }

        finalHDR = accum;

        // 2nd-bounce hardware reflection with roughness-driven cone scatter
        float reflStrength = saturate((1.0 - roughness) * 0.65 + metallic * 0.55);
        if ((featureFlags & 1u) != 0u && reflStrength > 0.12)
        {
            float3 idealRefl = reflect(rayDir, N);
            float3 reflDir = ((featureFlags & 4u) != 0u)
                ? sampleCone(idealRefl, roughness * roughness * 0.22, rand01(seed), rand01(seed))
                : idealRefl;
            if (dot(reflDir, geomN) < 0.02) reflDir = idealRefl;

            RayDesc reflRay;
            reflRay.Origin    = shadowOrig;
            reflRay.Direction = reflDir;
            reflRay.TMin      = 0.015;
            reflRay.TMax      = 500.0;

            RayQuery<RAY_FLAG_NONE> rq;
            rq.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, reflRay);
            while (rq.Proceed()) {}

            float3 reflCol;
            if (rq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
            {
                uint rInst = rq.CommittedInstanceID();
                uint rPrim = rq.CommittedPrimitiveIndex();
                float3 rGeomN, rWorldT;
                float  rSign;
                float2 rUV;
                fetchSurfaceAttr(rInst, rPrim, rq.CommittedTriangleBarycentrics(),
                                 rq.CommittedObjectToWorld3x4(), reflDir, rGeomN, rWorldT, rSign, rUV);
                RTInstanceInfo rInfo = gInstances[rInst];
                float3 rN = applyNormalMap(rInfo, rUV, rGeomN, rWorldT, rSign);
                float3 rAlb = sampleAlbedo(rInfo, rUV);
                float  rAO, rRough, rMetal;
                sampleMaterialORM(rInfo, rUV, rAO, rRough, rMetal);
                reflCol = evalIBLAmbient(rAlb, rMetal, rRough, rAO, rN, -reflDir, featureFlags, iblIntensity) +
                          evalDirectPBR(rAlb, rMetal, rRough, rN, -reflDir, sunDir, sunRad) +
                          rInfo.emissive.xyz;
            }
            else
            {
                reflCol = sampleSky(reflDir, featureFlags, skyIntensity);
            }
            float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
            float3 fresnel = F0 + (1.0 - F0) * pow(1.0 - saturate(dot(V, N)), 5.0);
            float3 blendW = saturate(fresnel * reflStrength);
            finalHDR = lerp(finalHDR, reflCol, blendW);
        }

        // Subtle atmospheric perspective matching the HDR sky
        float fog = 1.0 - exp(-tHit * 0.0018);
        finalHDR = lerp(finalHDR, sampleSky(rayDir, featureFlags, skyIntensity), saturate(fog * 0.35));
        gbuf = float4(N, tHit);
    }
    else
    {
        finalHDR = sampleSky(rayDir, featureFlags, skyIntensity);
        gbuf = float4(0.0, 0.0, 0.0, 0.0);
    }

    gOutHDR[dtid.xy]  = float4(max(finalHDR, 0.0), 1.0);
    gOutGBuf[dtid.xy] = gbuf;
}
