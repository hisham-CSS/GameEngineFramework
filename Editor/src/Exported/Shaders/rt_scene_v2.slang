// Cat Splat Engine v2 — Real-Time Vulkan 1.3 Hardware Ray-Traced Scene Shader.
// Renders actual ECS Scene geometry (smooth interpolated vertex normals,
// per-entity PBR Material baseColor/metallic/roughness, scene sun light,
// hardware RayQuery crisp shadows, and 2nd-bounce Fresnel reflections).

struct SceneRayParams
{
    uint   width;
    uint   height;
    float  time;
    float  fovTan;
    float4 cameraPos;     // xyz = world eye, w = enableReflections (1/0)
    float4 cameraForward; // xyz = normalized forward
    float4 cameraRight;   // xyz = normalized right
    float4 cameraUp;      // xyz = normalized up
    float4 sunDir;        // xyz = normalized direction toward sun, w = sunIntensity
    float4 sunColor;      // xyz = linear sun RGB
};

struct RTInstanceInfo
{
    uint   normalOffset;
    float  metallic;
    float  roughness;
    uint   flags;
    float4 baseColor;
};

[[vk::binding(0, 0)]] RWTexture2D<float4> gOutput;
[[vk::binding(1, 0)]] RaytracingAccelerationStructure gScene;
[[vk::binding(2, 0)]] ConstantBuffer<SceneRayParams> gParams;
[[vk::binding(3, 0)]] StructuredBuffer<RTInstanceInfo> gInstances;
[[vk::binding(4, 0)]] StructuredBuffer<float4> gNormals;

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

float3 computeWorldNormal(uint instId, uint primIdx, float2 bary, float3x4 o2w, float3 rayDir)
{
    RTInstanceInfo info = gInstances[instId];
    uint base = info.normalOffset + primIdx * 3u;
    float w0 = 1.0 - bary.x - bary.y;
    float3 nObj = gNormals[base + 0u].xyz * w0 +
                  gNormals[base + 1u].xyz * bary.x +
                  gNormals[base + 2u].xyz * bary.y;
    float len2 = dot(nObj, nObj);
    if (len2 < 1e-6) nObj = float3(0.0, 1.0, 0.0);
    else nObj *= rsqrt(len2);

    float3 nWorld = normalize(float3(
        dot(o2w[0].xyz, nObj),
        dot(o2w[1].xyz, nObj),
        dot(o2w[2].xyz, nObj)));
    if (dot(nWorld, rayDir) > 0.0) nWorld = -nWorld;
    return nWorld;
}

bool traceShadow(float3 origin, float3 sunDir)
{
    RayDesc shadowRay;
    shadowRay.Origin    = origin;
    shadowRay.Direction = sunDir;
    shadowRay.TMin      = 0.015;
    shadowRay.TMax      = 500.0;

    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> sq;
    sq.TraceRayInline(gScene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, shadowRay);
    while (sq.Proceed()) {}
    return (sq.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
}

float3 shadeSurface(float3 albedo, float metallic, float roughness,
                    float3 N, float3 V, float3 sunDir, float3 sunRad, bool inShadow)
{
    float ndotl = saturate(dot(N, sunDir));
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);

    float3 direct = float3(0.0, 0.0, 0.0);
    if (!inShadow && ndotl > 0.0)
    {
        float3 H = normalize(sunDir + V);
        float ndoth = saturate(dot(N, H));
        float vdoth = saturate(dot(V, H));
        float a = max(roughness * roughness, 0.045);
        float a2 = a * a;
        float denom = (ndoth * ndoth * (a2 - 1.0) + 1.0);
        float D = a2 / max(3.14159265 * denom * denom, 1e-5);
        float3 F = F0 + (1.0 - F0) * pow(1.0 - vdoth, 5.0);
        float3 kD = (1.0 - F) * (1.0 - metallic);
        float3 spec = F * (D * 0.25);
        direct = (kD * albedo / 3.14159265 + spec) * sunRad * ndotl;
    }

    float3 hemiSky = lerp(float3(0.22, 0.24, 0.28), float3(0.42, 0.48, 0.58), saturate(N.y * 0.5 + 0.5));
    float3 ambient = albedo * (1.0 - metallic * 0.65) * hemiSky;
    return direct + ambient;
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
        float3 N = computeWorldNormal(instId, primIdx, bary, o2w, rayDir);
        float3 V = -rayDir;
        float3 sunDir = normalize(gParams.sunDir.xyz);
        float3 sunRad = gParams.sunColor.xyz * max(gParams.sunDir.w, 1.0);

        bool inShadow = traceShadow(hitPos + N * 0.025, sunDir);
        finalColor = shadeSurface(info.baseColor.xyz, info.metallic, info.roughness,
                                  N, V, sunDir, sunRad, inShadow);

        // 2nd-bounce hardware reflection for glossy/metallic surfaces
        float reflStrength = saturate((1.0 - info.roughness) * 0.65 + info.metallic * 0.35);
        if (gParams.cameraPos.w > 0.5 && reflStrength > 0.15)
        {
            float3 reflDir = reflect(rayDir, N);
            RayDesc reflRay;
            reflRay.Origin    = hitPos + N * 0.025;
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
                float3 rN = computeWorldNormal(rInst, rPrim, rq.CommittedTriangleBarycentrics(),
                                               rq.CommittedObjectToWorld3x4(), reflDir);
                RTInstanceInfo rInfo = gInstances[rInst];
                reflCol = shadeSurface(rInfo.baseColor.xyz, rInfo.metallic, rInfo.roughness,
                                       rN, -reflDir, sunDir, sunRad, false);
            }
            else
            {
                reflCol = skyColor(reflDir);
            }
            float fresnel = (0.04 + 0.55 * pow(1.0 - saturate(dot(V, N)), 4.0)) * reflStrength;
            finalColor = lerp(finalColor, reflCol, saturate(fresnel));
        }

        // Subtle horizon aerial perspective matching the GL viewport
        float fog = 1.0 - exp(-tHit * 0.0025);
        finalColor = lerp(finalColor, skyColor(rayDir), saturate(fog * 0.45));
    }
    else
    {
        finalColor = skyColor(rayDir);
    }

    // ACES-like filmic tone map + sRGB gamma
    finalColor = (finalColor * (2.51 * finalColor + 0.03)) /
                 (finalColor * (2.43 * finalColor + 0.59) + 0.14);
    finalColor = pow(saturate(finalColor), 1.0 / 2.2);
    gOutput[dtid.xy] = float4(finalColor, 1.0);
}
