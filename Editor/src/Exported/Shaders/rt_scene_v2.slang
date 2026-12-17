// Cat Splat Engine v2 — Unified RE9-Grade Vulkan 1.3 Hardware Ray-Traced Shader.
// Pass 1 (Linear HDR Radiance + Geometric G-Buffer):
//  - True Vulkan Bindless 2K/4K Textures (VK_EXT_descriptor_indexing, set=1 binding=0)
//  - Skinned Mesh BLAS Refit support (real-time animated characters & fighters!)
//  - Per-submesh MaterialOverrides (Base Color, Emissive, Metallic, Roughness, AO)
//  - Smooth vertex normals + Gram-Schmidt TBN tangent-space normal mapping
//  - Per-material ShadingModel: PBR (Cook-Torrance GGX) AND Toon (cel bands/spec/rim)
//  - Per-material AlphaMode: Opaque, Mask (alphaCutoff), Blend (ray-traced translucency)
//  - Per-entity Casts Shadows (NoShadow via TLAS instanceMask 0x01 vs 0xFF)
//  - Scene Environment parity: HDR equirectangular IBL skybox OR Procedural sky colors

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
    float4 envZenith;          // xyz = proc zenith,   w = drawSkybox (1/0)
    float4 envHorizon;         // xyz = proc horizon,  w = envSunIntensity
    float4 envGround;          // xyz = proc ground,   w = orthoHalfHeight (>0 = orthographic camera)
    float4 fogColorAndDensity; // xyz = linear fog RGB,w = density
    float4 fogParams;          // x = heightFalloff, y = maxOpacity, z = scattering, w = enabled (1/0)
};

struct RTInstanceInfo
{
    uint   vertexOffset;
    float  metallic;
    float  roughness;
    uint   flags;         // bit0=normalMap, bit1=roughMap, bit2=metalMap, bit3=aoMap,
                          // bit4=isToon, bit5=alphaMask, bit6=alphaBlend, bit7=emissiveMap
    float4 baseColor;     // rgb = linear baseColor, a = scalar AO
    uint4  texIndices;    // x = albedoIdx, y = normalIdx, z = ormIdx, w = emissiveIdx
    float4 emissive;      // rgb = linear emissive, a = opacity (Blend) or alphaCutoff (Mask)
    float4 toonParams;    // x = bands, y = specStrength, z = specSize, w = rimStrength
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
[[vk::binding(6, 0)]] Texture2D<float4> gEnvMap;
[[vk::binding(7, 0)]] SamplerState gSampler;
[[vk::binding(11, 0)]] RWTexture2D<float4> gOutGBuf;

// Global Vulkan Bindless Texture Table (up to 1024 full-resolution 2K/4K PBR maps!)
[[vk::binding(0, 1)]] Texture2D<float4> gBindlessTextures[];

static const float kPi = 3.14159265;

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
        float v = clamp(acos(clamp(d.y, -1.0, 1.0)) / kPi, 0.001, 0.999);
        float3 hdr = gEnvMap.SampleLevel(gSampler, float2(u, v), 0.0).rgb;
        return min(hdr, float3(16.0, 16.0, 16.0)) * max(skyScale, 0.05);
    }
    float3 horizon = gParams.envHorizon.xyz;
    float3 zenith  = gParams.envZenith.xyz;
    float3 ground  = gParams.envGround.xyz;
    float3 sky = (dir.y >= 0.0) ? lerp(horizon, zenith, pow(saturate(dir.y), 0.65))
                                : lerp(horizon, ground, saturate(-dir.y * 2.5));
    float sunAmt = pow(saturate(dot(dir, normalize(gParams.sunDir.xyz))), 96.0);
    return (sky + gParams.sunColor.xyz * sunAmt * max(gParams.envHorizon.w, 0.5)) * max(skyScale, 0.05);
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

float4 sampleAlbedoRGBA(RTInstanceInfo info, float2 uv)
{
    float4 texRGBA = gBindlessTextures[NonUniformResourceIndex(info.texIndices.x)].SampleLevel(gSampler, uv, 0.0);
    float3 texLin  = pow(max(texRGBA.rgb, 0.0001), 2.2);
    return float4(texLin * info.baseColor.xyz, texRGBA.a);
}

float3 sampleEmissive(RTInstanceInfo info, float2 uv)
{
    float3 em = info.emissive.xyz;
    if ((info.flags & 128u) != 0u)
    {
        float3 emTex = gBindlessTextures[NonUniformResourceIndex(info.texIndices.w)].SampleLevel(gSampler, uv, 0.0).rgb;
        em += pow(max(emTex, 0.0), 2.2);
    }
    return em;
}

float3 applyNormalMap(RTInstanceInfo info, float2 uv, float3 geomN, float3 worldT, float bitangentSign)
{
    if ((info.flags & 1u) == 0u) return geomN;
    float3 nTex = gBindlessTextures[NonUniformResourceIndex(info.texIndices.y)].SampleLevel(gSampler, uv, 0.0).xyz * 2.0 - 1.0;
    float3 B = cross(geomN, worldT) * bitangentSign;
    return normalize(worldT * nTex.x + B * nTex.y + geomN * max(nTex.z, 0.05));
}

void sampleMaterialORM(RTInstanceInfo info, float2 uv, out float outAO, out float outRough, out float outMetal)
{
    outAO    = saturate(info.baseColor.w);
    outRough = clamp(info.roughness, 0.045, 1.0);
    outMetal = saturate(info.metallic);

    if ((info.flags & (2u | 4u | 8u)) != 0u)
    {
        float3 orm = gBindlessTextures[NonUniformResourceIndex(info.texIndices.z)].SampleLevel(gSampler, uv, 0.0).rgb;
        if ((info.flags & 8u) != 0u) outAO    *= orm.r;
        if ((info.flags & 2u) != 0u) outRough  = clamp(orm.g * max(info.roughness, 0.045), 0.045, 1.0);
        if ((info.flags & 4u) != 0u) outMetal  = saturate(orm.b * info.metallic);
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
    sq.TraceRayInline(gScene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0x02, shadowRay);
    while (sq.Proceed()) {}
    return (sq.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
}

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

float3 evalDirectToon(float3 albedo, float4 toonParams,
                      float3 N, float3 V, float3 L, float3 radiance)
{
    float ndotl = saturate(dot(N, L));
    if (ndotl <= 0.0) return float3(0.0, 0.0, 0.0);

    float bands = max(toonParams.x, 2.0);
    float banded = floor(ndotl * bands + 0.5) / bands;

    float3 H = normalize(L + V);
    float ndoth = saturate(dot(N, H));
    float specThresh = lerp(0.985, 0.72, saturate(toonParams.z));
    float specStep = smoothstep(specThresh - 0.015, specThresh + 0.015, ndoth) * saturate(toonParams.y);

    return (albedo * banded / kPi + float3(specStep, specStep, specStep)) * radiance;
}

float3 evalIBLAmbient(float3 albedo, float metallic, float roughness, float ao,
                      float3 N, float3 V, uint featureFlags, float iblIntensity)
{
    float ndotv = saturate(dot(N, V));
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 F = F0 + (max(float3(1.0 - roughness, 1.0 - roughness, 1.0 - roughness), F0) - F0) * pow(1.0 - ndotv, 5.0);
    float3 kD = (1.0 - F) * (1.0 - metallic);

    float3 diffEnv = 0.55 * sampleSky(N, featureFlags, 1.0) +
                     0.30 * sampleSky(normalize(N + float3(0.0, 0.6, 0.0)), featureFlags, 1.0) +
                     0.15 * sampleSky(float3(0.0, 1.0, 0.0), featureFlags, 1.0);

    float3 R = reflect(-V, N);
    float3 specEnv = lerp(sampleSky(R, featureFlags, 1.0), diffEnv, saturate(roughness * roughness));

    return (kD * albedo * diffEnv * 0.42 + F * specEnv * (0.45 * (1.0 - roughness * 0.6))) *
           ao * max(iblIntensity, 0.05);
}

float3 evalPunctualLightsNoShadow(float3 hitPos, float3 albedo, float metallic, float roughness,
                                  bool isToon, float4 toonParams, float3 N, float3 V, uint maxCount)
{
    float3 sum = float3(0.0, 0.0, 0.0);
    uint count = min(gParams.lightCount, maxCount);
    for (uint li = 0u; li < count; ++li)
    {
        RTLight lt = gLights[li];
        float3 toL = lt.posAndRange.xyz - hitPos;
        float dist2 = dot(toL, toL);
        float range = max(lt.posAndRange.w, 0.01);
        if (dist2 >= range * range || dist2 < 1e-6) continue;

        float dist = sqrt(dist2);
        float3 L = toL / dist;
        if (dot(N, L) <= 0.0) continue;

        float rRatio = dist / range;
        float r2 = rRatio * rRatio;
        float window = saturate(1.0 - r2 * r2);
        float atten = (window * window) / (dist2 + 0.15);

        if (lt.dirAndType.w > 0.5)
        {
            float theta = dot(-L, normalize(lt.dirAndType.xyz));
            float spot = saturate((theta - lt.coneCos.y) / max(lt.coneCos.x - lt.coneCos.y, 1e-4));
            atten *= spot * spot;
            if (atten <= 1e-4) continue;
        }

        float3 rad = lt.colorAndInt.xyz * lt.colorAndInt.w * atten;
        sum += isToon
            ? evalDirectToon(albedo, toonParams, N, V, L, rad)
            : evalDirectPBR(albedo, metallic, roughness, N, V, L, rad);
    }
    return sum;
}

// Analytic height-fog + Henyey-Greenstein sun scatter + volumetric point/spot light halos.
float3 applyVolumetricFog(float3 baseColor, float3 rayOrigin, float3 rayDir, float dist,
                          uint featureFlags, float skyIntensity, bool drawSkybox)
{
    if (gParams.fogParams.w < 0.5 || gParams.fogColorAndDensity.w <= 1e-6)
        return baseColor;

    float density       = gParams.fogColorAndDensity.w;
    float heightFalloff = gParams.fogParams.x;
    float maxOpacity    = saturate(gParams.fogParams.y);
    float scatterAmt    = max(gParams.fogParams.z, 0.0);

    // Analytic exponential height-fog integral along ray segment [0, dist]
    float clampedDist = min(dist, 400.0);
    float h0 = max(rayOrigin.y + 3.0, 0.0);
    float opticalDepth = density * clampedDist;
    if (heightFalloff > 1e-4)
    {
        float dy = rayDir.y * clampedDist * heightFalloff;
        float heightFactor = exp(-h0 * heightFalloff);
        if (abs(dy) > 1e-3)
        {
            heightFactor *= (1.0 - exp(-dy)) / dy;
        }
        opticalDepth *= saturate(heightFactor);
    }
    float fogFactor = saturate((1.0 - exp(-opticalDepth)) * maxOpacity);

    float3 skyTint = drawSkybox ? sampleSky(rayDir, featureFlags, skyIntensity) : gParams.fogColorAndDensity.xyz;
    float3 fogCol  = lerp(gParams.fogColorAndDensity.xyz, skyTint, 0.45);

    // Henyey-Greenstein sun forward in-scattering
    if (scatterAmt > 1e-4)
    {
        float3 sunDir = normalize(gParams.sunDir.xyz);
        float cosTheta = dot(rayDir, sunDir);
        float g = 0.65;
        float g2 = g * g;
        float hg = (1.0 - g2) / (4.0 * kPi * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 0.05), 1.5));
        fogCol += gParams.sunColor.xyz * (hg * scatterAmt * 0.45 * max(gParams.sunDir.w, 1.0));
    }

    float3 result = lerp(baseColor, fogCol, fogFactor);

    // Analytic volumetric light scattering halos around active Point / Spot lights
    if (scatterAmt > 1e-4 && gParams.lightCount > 0u)
    {
        uint vCount = min(gParams.lightCount, 16u);
        for (uint li = 0u; li < vCount; ++li)
        {
            RTLight lt = gLights[li];
            float range = max(lt.posAndRange.w, 0.1);
            float3 toLight = lt.posAndRange.xyz - rayOrigin;
            float tClosest = clamp(dot(toLight, rayDir), 0.0, clampedDist);
            float3 closestPt = rayOrigin + rayDir * tClosest;
            float3 delta = closestPt - lt.posAndRange.xyz;
            float d2 = dot(delta, delta);
            if (d2 >= range * range) continue;

            float d = sqrt(d2);
            float falloff = saturate(1.0 - d / range);
            float vol = falloff * falloff / (d2 + 0.35);

            if (lt.dirAndType.w > 0.5)
            {
                float3 lToPt = (d > 1e-4) ? (delta / d) : lt.dirAndType.xyz;
                float theta = dot(lToPt, normalize(lt.dirAndType.xyz));
                float spot = saturate((theta - lt.coneCos.y) / max(lt.coneCos.x - lt.coneCos.y, 1e-4));
                vol *= spot * spot;
            }
            float mediaScale = saturate(density * 18.0 + 0.08) * scatterAmt * 0.12;
            result += lt.colorAndInt.xyz * (lt.colorAndInt.w * vol * mediaScale);
        }
    }

    return result;
}

float3 shadeSurfaceSimple(uint instId, uint primIdx, float2 bary, float3x4 o2w, float3 rayDir,
                          float3 hitPos, float3 sunDir, float3 sunRad, uint featureFlags, float iblIntensity)
{
    RTInstanceInfo info = gInstances[instId];
    float3 geomN, worldT;
    float  sign;
    float2 uv;
    fetchSurfaceAttr(instId, primIdx, bary, o2w, rayDir, geomN, worldT, sign, uv);
    float3 N = applyNormalMap(info, uv, geomN, worldT, sign);
    float3 albedo = sampleAlbedoRGBA(info, uv).rgb;
    float  ao, rough, metal;
    sampleMaterialORM(info, uv, ao, rough, metal);
    float3 V = -rayDir;
    bool isToon = (info.flags & 16u) != 0u;
    float3 direct = isToon
        ? evalDirectToon(albedo, info.toonParams, N, V, sunDir, sunRad)
        : evalDirectPBR(albedo, metal, rough, N, V, sunDir, sunRad);
    direct += evalPunctualLightsNoShadow(hitPos, albedo, metal, rough, isToon, info.toonParams, N, V, 8u);
    return evalIBLAmbient(albedo, metal, rough, ao, N, V, featureFlags, iblIntensity) +
           direct + sampleEmissive(info, uv);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= gParams.width || dtid.y >= gParams.height)
        return;

    uint  featureFlags = uint(gParams.cameraForward.w + 0.5);
    float fovTan       = gParams.cameraPos.w;
    float iblIntensity = gParams.cameraRight.w;
    float skyIntensity = gParams.cameraUp.w;
    bool  drawSkybox   = (gParams.envZenith.w > 0.5);

    uint seed = pcgHash(dtid.x * 1973u + dtid.y * 9277u + gParams.frameIndex * 26699u + 17u);

    float2 uv  = (float2(dtid.xy) + 0.5) / float2(gParams.width, gParams.height);
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float aspect = float(gParams.width) / float(gParams.height);

    float orthoHalfH = gParams.envGround.w;
    float3 rayOrig = gParams.cameraPos.xyz;
    float3 rayDir;
    if (orthoHalfH > 0.0)
    {
        rayOrig = gParams.cameraPos.xyz
                + gParams.cameraRight.xyz * (ndc.x * aspect * orthoHalfH)
                + gParams.cameraUp.xyz    * (ndc.y * orthoHalfH);
        rayDir  = normalize(gParams.cameraForward.xyz);
    }
    else
    {
        rayDir = normalize(
            gParams.cameraForward.xyz +
            gParams.cameraRight.xyz * (ndc.x * aspect * fovTan) +
            gParams.cameraUp.xyz    * (ndc.y * fovTan));
    }

    RayDesc primaryRay;
    primaryRay.Origin    = rayOrig;
    primaryRay.Direction = rayDir;
    primaryRay.TMin      = 0.01;
    primaryRay.TMax      = 4000.0;

    bool   hitFound = false;
    float  tHit     = 0.0;
    uint   instId   = 0u;
    uint   primIdx  = 0u;
    float2 bary     = float2(0.0, 0.0);
    float3x4 o2w;
    float3 geomN = float3(0.0, 1.0, 0.0), worldT = float3(1.0, 0.0, 0.0);
    float  bitangentSign = 1.0;
    float2 surfUV = float2(0.0, 0.0);
    float4 albedoRGBA = float4(1.0, 1.0, 1.0, 1.0);
    RTInstanceInfo info;

    for (uint attempt = 0u; attempt < 3u; ++attempt)
    {
        RayQuery<RAY_FLAG_NONE> pq;
        pq.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, primaryRay);
        while (pq.Proceed()) {}

        if (pq.CommittedStatus() != COMMITTED_TRIANGLE_HIT) break;

        tHit    = pq.CommittedRayT();
        instId  = pq.CommittedInstanceID();
        primIdx = pq.CommittedPrimitiveIndex();
        bary    = pq.CommittedTriangleBarycentrics();
        o2w     = pq.CommittedObjectToWorld3x4();
        info    = gInstances[instId];
        fetchSurfaceAttr(instId, primIdx, bary, o2w, rayDir, geomN, worldT, bitangentSign, surfUV);
        albedoRGBA = sampleAlbedoRGBA(info, surfUV);

        if ((info.flags & 32u) != 0u && albedoRGBA.a < info.emissive.w)
        {
            primaryRay.Origin = primaryRay.Origin + rayDir * (tHit + 0.02);
            primaryRay.TMin   = 0.005;
            continue;
        }
        hitFound = true;
        break;
    }

    float3 finalHDR;
    float4 gbuf = float4(0.0, 0.0, 0.0, 0.0);

    if (hitFound)
    {
        float3 hitPos = primaryRay.Origin + rayDir * tHit;
        float  totalDist = length(hitPos - rayOrig);

        float3 N = applyNormalMap(info, surfUV, geomN, worldT, bitangentSign);
        float3 albedo = albedoRGBA.rgb;
        float  matAO, roughness, metallic;
        sampleMaterialORM(info, surfUV, matAO, roughness, metallic);
        bool   isToon = (info.flags & 16u) != 0u;

        float3 V = -rayDir;
        float3 sunDir = normalize(gParams.sunDir.xyz);
        float3 sunRad = gParams.sunColor.xyz * max(gParams.sunDir.w, 1.0);
        float3 shadowOrig = hitPos + geomN * 0.025;

        float rtao = 1.0;
        if ((featureFlags & 2u) != 0u && !isToon)
        {
            float3 aoDir = sampleCosineHemisphere(N, rand01(seed), rand01(seed));
            if (traceShadowSegment(shadowOrig, aoDir, 2.2))
            {
                rtao = 0.25;
            }
        }

        float3 accum = evalIBLAmbient(albedo, metallic, roughness, matAO * rtao,
                                      N, V, featureFlags, iblIntensity) +
                       sampleEmissive(info, surfUV);

        float3 sunSampleDir = sunDir;
        if ((featureFlags & 4u) != 0u)
        {
            sunSampleDir = sampleCone(sunDir, 0.022, rand01(seed), rand01(seed));
        }
        if (!traceShadowSegment(shadowOrig, sunSampleDir, 500.0))
        {
            accum += isToon
                ? evalDirectToon(albedo, info.toonParams, N, V, sunDir, sunRad)
                : evalDirectPBR(albedo, metallic, roughness, N, V, sunDir, sunRad);
        }

        if (isToon && info.toonParams.w > 0.001)
        {
            float rim = pow(1.0 - saturate(dot(V, N)), 3.0);
            float rimMask = smoothstep(0.45, 0.55, rim);
            accum += gParams.sunColor.xyz * rimMask * info.toonParams.w * 0.85;
        }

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

            // Smooth physically-windowed inverse-square attenuation
            float rRatio = dist / range;
            float r2 = rRatio * rRatio;
            float window = saturate(1.0 - r2 * r2);
            float atten = (window * window) / (dist2 + 0.15);

            if (lt.dirAndType.w > 0.5)
            {
                float theta = dot(-L, normalize(lt.dirAndType.xyz));
                float spot = saturate((theta - lt.coneCos.y) / max(lt.coneCos.x - lt.coneCos.y, 1e-4));
                atten *= spot * spot;
                if (atten <= 1e-4) continue;
            }

            // Soft area shadow cone for punctual lights when soft shadows are enabled
            float3 shadowDir = L;
            if ((featureFlags & 4u) != 0u)
            {
                float lightCone = clamp(0.18 / max(dist, 0.5), 0.005, 0.06);
                shadowDir = sampleCone(L, lightCone, rand01(seed), rand01(seed));
            }
            if (!traceShadowSegment(shadowOrig, shadowDir, max(dist - 0.03, 0.02)))
            {
                float3 rad = lt.colorAndInt.xyz * lt.colorAndInt.w * atten;
                accum += isToon
                    ? evalDirectToon(albedo, info.toonParams, N, V, L, rad)
                    : evalDirectPBR(albedo, metallic, roughness, N, V, L, rad);
            }
        }

        finalHDR = accum;

        float reflStrength = saturate((1.0 - roughness) * 0.65 + metallic * 0.55);
        if (!isToon && (featureFlags & 1u) != 0u && reflStrength > 0.12)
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

            float3 reflHitPos = reflRay.Origin + reflDir * rq.CommittedRayT();
            float3 reflCol = (rq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
                ? shadeSurfaceSimple(rq.CommittedInstanceID(), rq.CommittedPrimitiveIndex(),
                                     rq.CommittedTriangleBarycentrics(), rq.CommittedObjectToWorld3x4(),
                                     reflDir, reflHitPos, sunDir, sunRad, featureFlags, iblIntensity)
                : (drawSkybox ? sampleSky(reflDir, featureFlags, skyIntensity) : float3(0.04, 0.04, 0.05));

            float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
            float3 fresnel = F0 + (1.0 - F0) * pow(1.0 - saturate(dot(V, N)), 5.0);
            finalHDR = lerp(finalHDR, reflCol, saturate(fresnel * reflStrength));
        }

        if ((info.flags & 64u) != 0u)
        {
            float alpha = saturate(info.emissive.w * albedoRGBA.a);
            if (alpha < 0.995)
            {
                RayDesc transRay;
                transRay.Origin    = hitPos + rayDir * 0.025;
                transRay.Direction = rayDir;
                transRay.TMin      = 0.005;
                transRay.TMax      = 1000.0;

                RayQuery<RAY_FLAG_NONE> tq;
                tq.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, transRay);
                while (tq.Proceed()) {}

                float3 behindHitPos = transRay.Origin + rayDir * tq.CommittedRayT();
                float3 behindCol = (tq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
                    ? shadeSurfaceSimple(tq.CommittedInstanceID(), tq.CommittedPrimitiveIndex(),
                                         tq.CommittedTriangleBarycentrics(), tq.CommittedObjectToWorld3x4(),
                                         rayDir, behindHitPos, sunDir, sunRad, featureFlags, iblIntensity)
                    : (drawSkybox ? sampleSky(rayDir, featureFlags, skyIntensity) : float3(0.04, 0.04, 0.05));
                finalHDR = lerp(behindCol, finalHDR, alpha);
            }
        }

        finalHDR = applyVolumetricFog(finalHDR, rayOrig, rayDir, totalDist,
                                      featureFlags, skyIntensity, drawSkybox);
        gbuf = float4(N, totalDist);
    }
    else
    {
        float3 skyCol = drawSkybox ? sampleSky(rayDir, featureFlags, skyIntensity) : float3(0.04, 0.04, 0.05);
        finalHDR = applyVolumetricFog(skyCol, gParams.cameraPos.xyz, rayDir, 250.0,
                                      featureFlags, skyIntensity, drawSkybox);
        gbuf = float4(0.0, 0.0, 0.0, 0.0);
    }

    gOutHDR[dtid.xy]  = float4(max(finalHDR, 0.0), 1.0);
    gOutGBuf[dtid.xy] = gbuf;
}
