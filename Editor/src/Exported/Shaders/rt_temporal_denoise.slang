// Cat Splat Engine v2 — RE9-Grade Temporal Accumulation + Edge-Aware Spatial Denoiser.
// Pass 2 (SVGF-lite Compute):
//  1. Analytic world-space temporal reprojection using previous camera basis
//  2. Disocclusion rejection (normal dot + relative depth delta)
//  3. 3x3 neighborhood variance clamping (prevents ghosting on moving lights/camera)
//  4. 3x3 edge-aware bilateral spatial filter weighted by normal + depth similarity
//  5. ACES Filmic tone mapping + sRGB gamma -> final display texture (zero-copy VRAM!)

struct DenoiseParams
{
    uint   width;
    uint   height;
    uint   frameIndex;
    uint   flags;          // bit0 = enableTemporal, bit1 = enableSpatial, bit2 = historyValid
    float4 cameraPos;      // xyz = curr eye,     w = curr fovTan
    float4 cameraForward;  // xyz = curr forward, w = temporalAlpha (e.g. 0.12)
    float4 cameraRight;    // xyz = curr right,   w = exposure (e.g. 1.0)
    float4 cameraUp;       // xyz = curr up,      w = 0
    float4 prevCamPos;     // xyz = prev eye,     w = prev fovTan
    float4 prevCamForward; // xyz = prev forward, w = 0
    float4 prevCamRight;   // xyz = prev right,   w = 0
    float4 prevCamUp;      // xyz = prev up,      w = 0
};

[[vk::binding(0, 0)]] RWTexture2D<float4> gFinalOutput;
[[vk::binding(1, 0)]] RWTexture2D<float4> gHistoryOut;
[[vk::binding(2, 0)]] ConstantBuffer<DenoiseParams> gParams;
[[vk::binding(3, 0)]] Texture2D<float4> gCurrHDR;
[[vk::binding(4, 0)]] Texture2D<float4> gCurrGBuf;
[[vk::binding(5, 0)]] Texture2D<float4> gPrevHistory;
[[vk::binding(6, 0)]] Texture2D<float4> gPrevGBuf;
[[vk::binding(7, 0)]] SamplerState gSampler;

float3 acesToneMap(float3 c)
{
    c = max(c, 0.0);
    return (c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= gParams.width || dtid.y >= gParams.height)
        return;

    int2 px = int2(dtid.xy);
    int2 maxPx = int2(int(gParams.width) - 1, int(gParams.height) - 1);

    float3 currColor = gCurrHDR.Load(int3(px, 0)).rgb;
    float4 currGB    = gCurrGBuf.Load(int3(px, 0));
    float3 currN     = currGB.xyz;
    float  currDepth = currGB.w;

    bool enableTemporal = (gParams.flags & 1u) != 0u;
    bool enableSpatial  = (gParams.flags & 2u) != 0u;
    bool historyValid   = (gParams.flags & 4u) != 0u;

    // 1. Edge-aware 3x3 bilateral spatial filter + variance statistics
    float3 m1 = float3(0.0, 0.0, 0.0);
    float3 m2 = float3(0.0, 0.0, 0.0);
    float  statCount = 0.0;

    float3 spatialSum = currColor;
    float  spatialW   = 1.0;

    if (currDepth > 0.0 && (enableSpatial || enableTemporal))
    {
        for (int dy = -1; dy <= 1; ++dy)
        {
            for (int dx = -1; dx <= 1; ++dx)
            {
                int2 sp = clamp(px + int2(dx, dy), int2(0, 0), maxPx);
                float3 sc = gCurrHDR.Load(int3(sp, 0)).rgb;
                float4 sg = gCurrGBuf.Load(int3(sp, 0));

                m1 += sc;
                m2 += sc * sc;
                statCount += 1.0;

                if (enableSpatial && (dx != 0 || dy != 0) && sg.w > 0.0)
                {
                    float nDot = saturate(dot(currN, sg.xyz));
                    float wNormal = pow(nDot, 16.0);
                    float relDepth = abs(sg.w - currDepth) / max(currDepth * 0.08, 0.05);
                    float wDepth = exp(-relDepth * relDepth);
                    float wKernel = (dx == 0 || dy == 0) ? 0.55 : 0.30;
                    float w = wKernel * wNormal * wDepth;
                    spatialSum += sc * w;
                    spatialW   += w;
                }
            }
        }
    }

    float3 filteredCurr = (currDepth > 0.0 && enableSpatial) ? (spatialSum / spatialW) : currColor;
    float3 resolvedHDR = filteredCurr;

    // 2. Temporal reprojection + disocclusion rejection + neighborhood variance clamp
    if (enableTemporal && historyValid && currDepth > 0.0)
    {
        float2 uv  = (float2(dtid.xy) + 0.5) / float2(gParams.width, gParams.height);
        float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
        float aspect = float(gParams.width) / float(gParams.height);

        float3 rayDir = normalize(
            gParams.cameraForward.xyz +
            gParams.cameraRight.xyz * (ndc.x * aspect * gParams.cameraPos.w) +
            gParams.cameraUp.xyz    * (ndc.y * gParams.cameraPos.w));
        float3 hitPos = gParams.cameraPos.xyz + rayDir * currDepth;

        float3 dPrev = hitPos - gParams.prevCamPos.xyz;
        float  pz = dot(dPrev, gParams.prevCamForward.xyz);
        if (pz > 0.01)
        {
            float pxNdc = dot(dPrev, gParams.prevCamRight.xyz) / (pz * aspect * gParams.prevCamPos.w);
            float pyNdc = dot(dPrev, gParams.prevCamUp.xyz)    / (pz * gParams.prevCamPos.w);
            float2 prevUV = float2(pxNdc * 0.5 + 0.5, 0.5 - pyNdc * 0.5);

            if (prevUV.x > 0.001 && prevUV.x < 0.999 && prevUV.y > 0.001 && prevUV.y < 0.999)
            {
                int2 prevPx = clamp(int2(prevUV * float2(gParams.width, gParams.height)), int2(0, 0), maxPx);
                float4 prevGB = gPrevGBuf.Load(int3(prevPx, 0));
                if (prevGB.w > 0.0)
                {
                    float nSim = dot(currN, prevGB.xyz);
                    float dRel = abs(prevGB.w - length(dPrev)) / max(currDepth, 0.1);
                    if (nSim > 0.86 && dRel < 0.12)
                    {
                        float3 prevHist = gPrevHistory.SampleLevel(gSampler, prevUV, 0.0).rgb;

                        // Clamp history to current 3x3 neighborhood mean +/- 1.5*sigma to eliminate ghosting
                        if (statCount > 0.5)
                        {
                            float3 mean = m1 / statCount;
                            float3 var  = max(m2 / statCount - mean * mean, float3(0.0, 0.0, 0.0));
                            float3 sig  = sqrt(var);
                            prevHist = clamp(prevHist, max(mean - sig * 1.6, 0.0), mean + sig * 1.6);
                        }

                        float alpha = clamp(gParams.cameraForward.w, 0.04, 1.0);
                        resolvedHDR = lerp(prevHist, filteredCurr, alpha);
                    }
                }
            }
        }
    }

    gHistoryOut[dtid.xy] = float4(max(resolvedHDR, 0.0), 1.0);

    // 3. Exposure + ACES Filmic Tone Mapping + sRGB Gamma
    float exposure = max(gParams.cameraRight.w, 0.05);
    float3 ldr = acesToneMap(resolvedHDR * exposure);
    ldr = pow(saturate(ldr), 1.0 / 2.2);
    gFinalOutput[dtid.xy] = float4(ldr, 1.0);
}
