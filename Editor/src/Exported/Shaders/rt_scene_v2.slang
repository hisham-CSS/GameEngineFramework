// Cat Splat Engine v2 — Real-Time Vulkan 1.3 Hardware Ray-Traced Scene Shader.
// Supports arbitrary 3D fly-camera basis, per-instance albedo/grid shading,
// hardware RayQuery directional shadows, and 2nd-bounce RayQuery reflections.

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
    float4 sunDir;        // xyz = normalized direction toward sun, w = shadowBias
};

[[vk::binding(0, 0)]] RWTexture2D<float4> gOutput;
[[vk::binding(1, 0)]] RaytracingAccelerationStructure gScene;
[[vk::binding(2, 0)]] ConstantBuffer<SceneRayParams> gParams;

float3 skyColor(float3 dir)
{
    float t = saturate(dir.y * 0.5 + 0.5);
    float3 horizon = float3(0.62, 0.76, 0.92);
    float3 zenith  = float3(0.10, 0.24, 0.58);
    float3 ground  = float3(0.18, 0.20, 0.24);
    float3 sky = (dir.y >= 0.0) ? lerp(horizon, zenith, pow(saturate(dir.y), 0.6))
                                : lerp(horizon, ground, saturate(-dir.y * 3.0));
    float sunAmt = pow(saturate(dot(dir, normalize(gParams.sunDir.xyz))), 64.0);
    return sky + float3(1.0, 0.92, 0.72) * sunAmt * 1.4;
}

float3 instanceAlbedo(uint instId, float3 hitPos)
{
    if (instId == 0)
    {
        // Procedural studio checkerboard ground plane
        float2 tile = floor(hitPos.xz * 0.5);
        float chk = fmod(abs(tile.x + tile.y), 2.0);
        return lerp(float3(0.28, 0.30, 0.34), float3(0.42, 0.45, 0.50), chk);
    }
    // Deterministic vibrant material palette per ECS entity instance
    uint h = instId * 2654435761u;
    float r = 0.30 + 0.65 * float((h >> 0)  & 0xFFu) / 255.0;
    float g = 0.30 + 0.65 * float((h >> 8)  & 0xFFu) / 255.0;
    float b = 0.30 + 0.65 * float((h >> 16) & 0xFFu) / 255.0;
    return float3(r, g, b);
}

bool traceShadow(float3 origin, float3 sunDir)
{
    RayDesc shadowRay;
    shadowRay.Origin    = origin;
    shadowRay.Direction = sunDir;
    shadowRay.TMin      = 0.01;
    shadowRay.TMax      = 250.0;

    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> sq;
    sq.TraceRayInline(gScene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, shadowRay);
    while (sq.Proceed()) {}
    return (sq.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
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
    primaryRay.TMax      = 500.0;

    RayQuery<RAY_FLAG_NONE> pq;
    pq.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, primaryRay);
    while (pq.Proceed()) {}

    float3 finalColor;
    if (pq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        float  tHit   = pq.CommittedRayT();
        float3 hitPos = primaryRay.Origin + primaryRay.Direction * tHit;
        uint   instId = pq.CommittedInstanceID();
        float2 bary   = pq.CommittedTriangleBarycentrics();
        float3 sunDir = normalize(gParams.sunDir.xyz);

        // Estimate outward-facing normal for ground vs solid meshes
        float3 approxN = (instId == 0)
            ? float3(0.0, 1.0, 0.0)
            : normalize(float3(bary.x - 0.33, 0.75, bary.y - 0.33));
        if (dot(approxN, rayDir) > 0.0) approxN = -approxN;

        float3 albedo = instanceAlbedo(instId, hitPos);
        bool inShadow = traceShadow(hitPos + approxN * 0.03 + sunDir * 0.02, sunDir);

        float ndotl   = saturate(dot(approxN, sunDir));
        float3 direct = inShadow ? float3(0.0, 0.0, 0.0) : (albedo * float3(1.15, 1.08, 0.96) * ndotl);
        float3 ambient = albedo * lerp(float3(0.14, 0.16, 0.22), float3(0.28, 0.34, 0.44), saturate(approxN.y * 0.5 + 0.5));
        finalColor = direct + ambient;

        // Optional 2nd-bounce hardware reflection on the reflective studio floor
        if (gParams.cameraPos.w > 0.5 && instId == 0)
        {
            float3 reflDir = reflect(rayDir, approxN);
            RayDesc reflRay;
            reflRay.Origin    = hitPos + approxN * 0.02;
            reflRay.Direction = reflDir;
            reflRay.TMin      = 0.01;
            reflRay.TMax      = 250.0;

            RayQuery<RAY_FLAG_NONE> rq;
            rq.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, reflRay);
            while (rq.Proceed()) {}

            float3 reflCol;
            if (rq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
            {
                float3 rPos = reflRay.Origin + reflRay.Direction * rq.CommittedRayT();
                reflCol = instanceAlbedo(rq.CommittedInstanceID(), rPos) * 0.85;
            }
            else
            {
                reflCol = skyColor(reflDir);
            }
            float fresnel = 0.08 + 0.32 * pow(1.0 - saturate(dot(-rayDir, approxN)), 3.0);
            finalColor = lerp(finalColor, reflCol, fresnel);
        }

        // Subtle atmospheric distance fog
        float fog = 1.0 - exp(-tHit * 0.004);
        finalColor = lerp(finalColor, skyColor(rayDir), saturate(fog * 0.5));
    }
    else
    {
        finalColor = skyColor(rayDir);
    }

    // Reinhard tone map + sRGB gamma
    finalColor = finalColor / (finalColor + 1.0);
    finalColor = pow(saturate(finalColor), 1.0 / 2.2);
    gOutput[dtid.xy] = float4(finalColor, 1.0);
}
