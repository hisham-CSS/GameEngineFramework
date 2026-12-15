// Cat Splat Engine v2 — Vulkan 1.3 Hardware Ray Tracing (RayQuery) Compute Shader.
// Compiled by EngineShaderSlang to SPIR-V 1.5 (SPV_KHR_ray_query) and executed
// on GPU via NvrhiVulkanBackend::DispatchRayQueryCompute.

struct RayParams
{
    uint   width;
    uint   height;
    float  time;
    float  _pad0;
    float4 cameraPos; // xyz = eye, w = fovTan
    float4 lightDir;  // xyz = unit direction toward sun
};

[[vk::binding(0, 0)]] RWTexture2D<float4> gOutput;
[[vk::binding(1, 0)]] RaytracingAccelerationStructure gScene;
[[vk::binding(2, 0)]] ConstantBuffer<RayParams> gParams;

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= gParams.width || dtid.y >= gParams.height)
        return;

    float2 uv = (float2(dtid.xy) + 0.5) / float2(gParams.width, gParams.height);
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float aspect = float(gParams.width) / float(gParams.height);

    // Camera looking slightly downward along +Z from cameraPos.xyz
    float3 forward = normalize(float3(0.0, -0.35, 1.0));
    float3 right   = normalize(cross(float3(0.0, 1.0, 0.0), forward));
    float3 up      = cross(forward, right);

    float fovTan = gParams.cameraPos.w;
    float3 rayDir = normalize(forward + right * (ndc.x * aspect * fovTan) + up * (ndc.y * fovTan));

    RayDesc primaryRay;
    primaryRay.Origin    = gParams.cameraPos.xyz;
    primaryRay.Direction = rayDir;
    primaryRay.TMin      = 0.001;
    primaryRay.TMax      = 100.0;

    RayQuery<RAY_FLAG_NONE> primaryQuery;
    primaryQuery.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, primaryRay);
    while (primaryQuery.Proceed()) {}

    float3 color;
    if (primaryQuery.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        float tHit = primaryQuery.CommittedRayT();
        float3 hitPos = primaryRay.Origin + primaryRay.Direction * tHit;
        float3 lightDir = normalize(gParams.lightDir.xyz);

        // Secondary hardware shadow ray toward directional light
        RayDesc shadowRay;
        shadowRay.Origin    = hitPos + lightDir * 0.02;
        shadowRay.Direction = lightDir;
        shadowRay.TMin      = 0.001;
        shadowRay.TMax      = 100.0;

        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> shadowQuery;
        shadowQuery.TraceRayInline(gScene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, shadowRay);
        while (shadowQuery.Proceed()) {}

        bool inShadow = (shadowQuery.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
        color = inShadow ? float3(0.14, 0.14, 0.22) : float3(0.95, 0.74, 0.26);
    }
    else
    {
        // Procedural sky gradient
        float skyT = saturate(uv.y);
        color = lerp(float3(0.10, 0.28, 0.72), float3(0.24, 0.48, 0.85), skyT);
    }

    gOutput[dtid.xy] = float4(color, 1.0);
}
