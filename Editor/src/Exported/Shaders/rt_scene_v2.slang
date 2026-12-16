// Cat Splat Engine v2 — Real-Time Vulkan 1.3 Hardware Ray-Traced Textured PBR Shader.
// Features:
//  - Real ECS geometry with smooth interpolated vertex normals + UV texture atlas sampling
//  - Per-entity PBR Material (albedo texture * baseColor, metallic, roughness)
//  - Directional sun light + dynamic Point & Spot lights with hardware RayQuery shadows
//  - 2nd-bounce hardware RayQuery Fresnel reflections on glossy/metallic surfaces

struct SceneRayParams
{
    uint   width;
    uint   height;
    uint   lightCount;
    float  fovTan;
    float4 cameraPos;     // xyz = world eye, w = enableReflections (1/0)
    float4 cameraForward; // xyz = normalized forward
    float4 cameraRight;   // xyz = normalized right
    float4 cameraUp;      // xyz = normalized up
    float4 sunDir;        // xyz = normalized direction toward sun, w = sunIntensity
    float4 sunColor;      // xyz = linear sun RGB, w = time
};

struct RTInstanceInfo
{
    uint   vertexOffset;
    float  metallic;
    float  roughness;
    uint   flags;
    float4 baseColor;
    float4 atlasRect;     // xy = tile UV origin, zw = tile UV size
};

struct RTVertexAttr
{
    float4 normalAndU;    // xyz = object normal, w = u
    float4 vAndPad;       // x = v
};

struct RTLight
{
    float4 posAndRange;   // xyz = world pos, w = range
    float4 colorAndInt;   // xyz = linear RGB, w = intensity
    float4 dirAndType;    // xyz = spot aim dir, w = type (0 = point, 1 = spot)
    float4 coneCos;       // x = innerCos, y = outerCos
};

[[vk::binding(0, 0)]] RWTexture2D<float4> gOutput;
[[vk::binding(1, 0)]] RaytracingAccelerationStructure gScene;
[[vk::binding(2, 0)]] ConstantBuffer<SceneRayParams> gParams;
[[vk::binding(3, 0)]] StructuredBuffer<RTInstanceInfo> gInstances;
[[vk::binding(4, 0)]] StructuredBuffer<RTVertexAttr> gVertexAttrs;
[[vk::binding(5, 0)]] StructuredBuffer<RTLight> gLights;
[[vk::binding(6, 0)]] Texture2D<float4> gAtlas;
[[vk::binding(7, 0)]] SamplerState gSampler;

float3 skyColor(float3 dir)
{
    float3 horizon = float3(0.72, 0.78, 0.86);
    float3 zenith  = float3(0.24, 0.42, 0.72);
    float3 ground  = float3(0.26, 0.28, 0.32);
    float3 sky = (dir.y >= 0.0) ? lerp(horizon, zenith, pow(saturate(dir.y), 0.65))
                                : lerp(horizon, ground, saturate(-dir.y * 2.5));
    float sunAmt = pow(saturate(dot(dir, normalize(gParams.sunDir.xyz))), 96.0);
    return sky + gParams.sunColor.xyz * sunAmt * 1.5;
}

void fetchSurfaceAttr(uint instId, uint primIdx, float2 bary, float3x4 o2w, float3 rayDir,
                      out float3 outWorldN, out float2 outUV)
{
    RTInstanceInfo info = gInstances[instId];
    uint base = info.vertexOffset + primIdx * 3u;
    float w0 = 1.0 - bary.x - bary.y;

    RTVertexAttr a0 = gVertexAttrs[base + 0u];
    RTVertexAttr a1 = gVertexAttrs[base + 1u];
    RTVertexAttr a2 = gVertexAttrs[base + 2u];

    float3 nObj = a0.normalAndU.xyz * w0 + a1.normalAndU.xyz * bary.x + a2.normalAndU.xyz * bary.y;
    float len2 = dot(nObj, nObj);
    if (len2 < 1e-6) nObj = float3(0.0, 1.0, 0.0);
    else nObj *= rsqrt(len2);

    float3 nWorld = normalize(float3(
        dot(o2w[0].xyz, nObj),
        dot(o2w[1].xyz, nObj),
        dot(o2w[2].xyz, nObj)));
    if (dot(nWorld, rayDir) > 0.0) nWorld = -nWorld;

    outWorldN = nWorld;
    outUV = float2(
        a0.normalAndU.w * w0 + a1.normalAndU.w * bary.x + a2.normalAndU.w * bary.y,
        a0.vAndPad.x    * w0 + a1.vAndPad.x    * bary.x + a2.vAndPad.x    * bary.y);
}

float3 sampleAlbedo(RTInstanceInfo info, float2 uv)
{
    float2 wrapped = frac(uv);
    float2 atlasUV = info.atlasRect.xy + wrapped * info.atlasRect.zw;
    float3 texSRGB = gAtlas.SampleLevel(gSampler, atlasUV, 0.0).rgb;
    float3 texLin  = pow(max(texSRGB, 0.0001), 2.2);
    return texLin * info.baseColor.xyz;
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

float3 evalDirectPBR(float3 albedo, float metallic, float roughness,
                     float3 N, float3 V, float3 L, float3 radiance)
{
    float ndotl = saturate(dot(N, L));
    if (ndotl <= 0.0) return float3(0.0, 0.0, 0.0);

    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 H = normalize(L + V);
    float ndoth = saturate(dot(N, H));
    float vdoth = saturate(dot(V, H));
    float a = max(roughness * roughness, 0.045);
    float a2 = a * a;
    float denom = (ndoth * ndoth * (a2 - 1.0) + 1.0);
    float D = a2 / max(3.14159265 * denom * denom, 1e-5);
    float3 F = F0 + (1.0 - F0) * pow(1.0 - vdoth, 5.0);
    float3 kD = (1.0 - F) * (1.0 - metallic);
    float3 spec = F * (D * 0.25);
    return (kD * albedo / 3.14159265 + spec) * radiance * ndotl;
}

float3 shadeAmbient(float3 albedo, float metallic, float3 N)
{
    float3 hemiSky = lerp(float3(0.24, 0.26, 0.30), float3(0.46, 0.52, 0.62), saturate(N.y * 0.5 + 0.5));
    return albedo * (1.0 - metallic * 0.65) * hemiSky;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= gParams.width || dtid.y >= gParams.height)
        return;

    float2 uv  = (float2(dtid.xy) + 0.5) / float2(gParams.width, gParams.height);
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float aspect = float(gParams.width) / float(gParams.height);

    float3 rayDir = normalize(
        gParams.cameraForward.xyz +
        gParams.cameraRight.xyz * (ndc.x * aspect * gParams.fovTan) +
        gParams.cameraUp.xyz    * (ndc.y * gParams.fovTan));

    RayDesc primaryRay;
    primaryRay.Origin    = gParams.cameraPos.xyz;
    primaryRay.Direction = rayDir;
    primaryRay.TMin      = 0.01;
    primaryRay.TMax      = 1000.0;

    RayQuery<RAY_FLAG_NONE> pq;
    pq.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, primaryRay);
    while (pq.Proceed()) {}

    float3 finalColor;
    if (pq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        float    tHit    = pq.CommittedRayT();
        float3   hitPos  = primaryRay.Origin + primaryRay.Direction * tHit;
        uint     instId  = pq.CommittedInstanceID();
        uint     primIdx = pq.CommittedPrimitiveIndex();
        float2   bary    = pq.CommittedTriangleBarycentrics();
        float3x4 o2w     = pq.CommittedObjectToWorld3x4();

        RTInstanceInfo info = gInstances[instId];
        float3 N;
        float2 surfUV;
        fetchSurfaceAttr(instId, primIdx, bary, o2w, rayDir, N, surfUV);

        float3 albedo = sampleAlbedo(info, surfUV);
        float3 V = -rayDir;
        float3 sunDir = normalize(gParams.sunDir.xyz);
        float3 sunRad = gParams.sunColor.xyz * max(gParams.sunDir.w, 1.0);

        float3 shadowOrig = hitPos + N * 0.025;
        float3 accum = shadeAmbient(albedo, info.metallic, N);

        // Directional sun with hardware ray-traced shadow
        if (!traceShadowSegment(shadowOrig, sunDir, 500.0))
        {
            accum += evalDirectPBR(albedo, info.metallic, info.roughness, N, V, sunDir, sunRad);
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
            float ndotl = dot(N, L);
            if (ndotl <= 0.0) continue;

            float atten = saturate(1.0 - dist / range);
            atten = (atten * atten) / (1.0 + dist2 * 0.25);

            if (lt.dirAndType.w > 0.5) // Spot light cone
            {
                float theta = dot(-L, normalize(lt.dirAndType.xyz));
                float spot = saturate((theta - lt.coneCos.y) / max(lt.coneCos.x - lt.coneCos.y, 1e-4));
                atten *= spot * spot;
                if (atten <= 1e-4) continue;
            }

            if (!traceShadowSegment(shadowOrig, L, max(dist - 0.03, 0.02)))
            {
                float3 rad = lt.colorAndInt.xyz * lt.colorAndInt.w * atten;
                accum += evalDirectPBR(albedo, info.metallic, info.roughness, N, V, L, rad);
            }
        }

        finalColor = accum;

        // 2nd-bounce hardware reflection for glossy/metallic surfaces
        float reflStrength = saturate((1.0 - info.roughness) * 0.55 + info.metallic * 0.45);
        if (gParams.cameraPos.w > 0.5 && reflStrength > 0.15)
        {
            float3 reflDir = reflect(rayDir, N);
            RayDesc reflRay;
            reflRay.Origin    = shadowOrig;
            reflRay.Direction = reflDir;
            reflRay.TMin      = 0.01;
            reflRay.TMax      = 500.0;

            RayQuery<RAY_FLAG_NONE> rq;
            rq.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, reflRay);
            while (rq.Proceed()) {}

            float3 reflCol;
            if (rq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
            {
                uint rInst = rq.CommittedInstanceID();
                uint rPrim = rq.CommittedPrimitiveIndex();
                float3 rN;
                float2 rUV;
                fetchSurfaceAttr(rInst, rPrim, rq.CommittedTriangleBarycentrics(),
                                 rq.CommittedObjectToWorld3x4(), reflDir, rN, rUV);
                RTInstanceInfo rInfo = gInstances[rInst];
                float3 rAlb = sampleAlbedo(rInfo, rUV);
                reflCol = shadeAmbient(rAlb, rInfo.metallic, rN) +
                          evalDirectPBR(rAlb, rInfo.metallic, rInfo.roughness, rN, -reflDir, sunDir, sunRad);
            }
            else
            {
                reflCol = skyColor(reflDir);
            }
            float fresnel = (0.04 + 0.55 * pow(1.0 - saturate(dot(V, N)), 4.0)) * reflStrength;
            finalColor = lerp(finalColor, reflCol, saturate(fresnel));
        }

        float fog = 1.0 - exp(-tHit * 0.0022);
        finalColor = lerp(finalColor, skyColor(rayDir), saturate(fog * 0.4));
    }
    else
    {
        finalColor = skyColor(rayDir);
    }

    // ACES filmic tone map + sRGB gamma
    finalColor = (finalColor * (2.51 * finalColor + 0.03)) /
                 (finalColor * (2.43 * finalColor + 0.59) + 0.14);
    finalColor = pow(saturate(finalColor), 1.0 / 2.2);
    gOutput[dtid.xy] = float4(finalColor, 1.0);
}
