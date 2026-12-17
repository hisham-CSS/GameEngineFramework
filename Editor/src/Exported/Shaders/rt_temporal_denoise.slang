// Cat Splat Engine v2 — RE9-Grade Temporal Accumulation, Edge-Aware Spatial
// Denoiser, and Unified Post-Processing Stack (Bloom, Ink Outline, ACES/AgX
// Tone Mapping, Color Grading, Vignette).
//
// Pass 2 (Single-Pass Compute -> Final Display Texture, Zero-Copy VRAM):
//  1. 3x3 edge-aware bilateral spatial filter + variance statistics
//  2. Analytic world-space temporal reprojection + disocclusion + variance clamp
//  3. Linear HDR Emissive/Specular Bloom (13-tap wide Karis-weighted halo)
//  4. Selectable Filmic Tone Mapping: ACES, AgX (highlight-preserving), Neutral
//  5. Depth & Normal Ink Outline (pairs with per-material Toon shading)
//  6. Procedural Color Grading (Temp, Tint, Lift, Gain, Contrast, Saturation)
//  7. Radial Vignette -> sRGB display output

struct DenoiseParams
{
    uint   width;
    uint   height;
    uint   frameIndex;
    uint   flags;          // bit0=temporal, bit1=spatial, bit2=historyValid,
                           // bit3=bloom, bit4=outline, bit5=colorGrade, bit6=vignette
    float4 cameraPos;      // xyz = curr eye,     w = curr fovTan
    float4 cameraForward;  // xyz = curr forward, w = temporalAlpha
    float4 cameraRight;    // xyz = curr right,   w = exposure
    float4 cameraUp;       // xyz = curr up,      w = toneMapper (0=ACES, 1=AgX, 2=Neutral)
    float4 prevCamPos;     // xyz = prev eye,     w = prev fovTan
    float4 prevCamForward; // xyz = prev forward, w = curr orthoHalfHeight (>0 = ortho)
    float4 prevCamRight;   // xyz = prev right,   w = prev orthoHalfHeight (>0 = ortho)
    float4 prevCamUp;      // xyz = prev up,      w = 0
    float4 bloomParams;    // x = threshold, y = intensity
    float4 outlineColor;   // rgb = ink color, w = strength
    float4 outlineParams;  // x = thicknessPx, y = threshold
    float4 gradeParamsA;   // x = contrast, y = saturation, z = temperature, w = tint
    float4 gradeParamsB;   // x = lift, y = gain
    float4 vignetteParams; // x = intensity, y = roundness, z = smoothness
};

[[vk::binding(0, 0)]] RWTexture2D<float4> gFinalOutput;
[[vk::binding(1, 0)]] RWTexture2D<float4> gHistoryOut;
[[vk::binding(2, 0)]] ConstantBuffer<DenoiseParams> gParams;
[[vk::binding(3, 0)]] Texture2D<float4> gCurrHDR;
[[vk::binding(4, 0)]] Texture2D<float4> gCurrGBuf;
[[vk::binding(5, 0)]] Texture2D<float4> gPrevHistory;
[[vk::binding(6, 0)]] Texture2D<float4> gPrevGBuf;
[[vk::binding(7, 0)]] SamplerState gSampler;

float luminance(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 acesToneMap(float3 c)
{
    c = max(c, 0.0);
    return (c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14);
}

// AgX Filmic Tone Mapper (Troy Sobotka / Blender 4.0 approximation):
// preserves highlight saturation & chromaticity without ACES orange/magenta skew.
float3 agxDefaultContrastApprox(float3 x)
{
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return +15.5     * x4 * x2
           -40.14    * x4 * x
           +31.96    * x4
           - 6.868   * x2 * x
           + 0.4298  * x2
           + 0.1191  * x
           - 0.00232;
}

float3 agxToneMap(float3 c)
{
    const float3x3 agxMat = float3x3(
        0.842479062253094, 0.0784335999999992, 0.0792237451477643,
        0.0423282422610123, 0.878468636469772, 0.0791661274605434,
        0.0423756549057051, 0.0784336,          0.879142973793104);
    const float3x3 agxMatInv = float3x3(
         1.19687900512017,  -0.0980208811401368, -0.0990297440797205,
        -0.0528968517574562, 1.15190312990417,   -0.0989611768448433,
        -0.0529716355144438,-0.0980434501171241,  1.15107367264116);

    float3 v = mul(agxMat, max(c, 1e-6));
    const float minEv = -12.47393;
    const float maxEv =   4.026069;
    v = clamp(log2(v), minEv, maxEv);
    v = (v - minEv) / (maxEv - minEv);
    v = agxDefaultContrastApprox(v);
    v = mul(agxMatInv, v);
    return saturate(v);
}

float3 neutralToneMap(float3 c)
{
    c = max(c, 0.0);
    return c / (c + 1.0);
}

float3 sampleBrightHDR(float2 uv, float threshold)
{
    float3 hdr = gCurrHDR.SampleLevel(gSampler, clamp(uv, float2(0.001, 0.001), float2(0.999, 0.999)), 0.0).rgb;
    float lum = luminance(hdr);
    float knee = max(threshold * 0.35, 0.15);
    float soft = clamp(lum - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / max(4.0 * knee, 1e-4);
    float contrib = max(soft, lum - threshold) / max(lum, 1e-4);
    float3 bright = hdr * max(contrib, 0.0);
    // Karis weight suppresses single-pixel specular fireflies in bloom
    return bright / (1.0 + luminance(bright) * 0.25);
}

float3 computeBloomGlow(float2 uv, float2 texelSize, float threshold)
{
    // 13-tap dual-ring wide Gaussian glow (inner + outer radius)
    float3 sum = sampleBrightHDR(uv, threshold) * 0.16;

    const float2 innerOffsets[4] = {
        float2(-2.0, -2.0), float2( 2.0, -2.0),
        float2(-2.0,  2.0), float2( 2.0,  2.0)
    };
    for (int i = 0; i < 4; ++i)
    {
        sum += sampleBrightHDR(uv + innerOffsets[i] * texelSize, threshold) * 0.11;
    }

    const float2 outerOffsets[8] = {
        float2(-5.5,  0.0), float2( 5.5,  0.0),
        float2( 0.0, -5.5), float2( 0.0,  5.5),
        float2(-4.0, -4.0), float2( 4.0, -4.0),
        float2(-4.0,  4.0), float2( 4.0,  4.0)
    };
    for (int j = 0; j < 8; ++j)
    {
        sum += sampleBrightHDR(uv + outerOffsets[j] * texelSize, threshold) * 0.05;
    }
    return sum;
}

float3 applyColorGrade(float3 ldr)
{
    float contrast = gParams.gradeParamsA.x;
    float sat      = gParams.gradeParamsA.y;
    float temp     = gParams.gradeParamsA.z;
    float tint     = gParams.gradeParamsA.w;
    float lift     = gParams.gradeParamsB.x;
    float gain     = gParams.gradeParamsB.y;

    // White balance (temperature & tint)
    float3 wb = float3(1.0 + temp * 0.15 + tint * 0.05,
                       1.0 - tint * 0.10,
                       1.0 - temp * 0.15 + tint * 0.05);
    float3 c = ldr * wb;
    // Lift & Gain
    c = c * gain + float3(lift, lift, lift);
    // Contrast around mid-grey 0.5
    c = (c - 0.5) * contrast + 0.5;
    // Saturation
    float lum = luminance(max(c, 0.0));
    c = lerp(float3(lum, lum, lum), c, sat);
    return saturate(c);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= gParams.width || dtid.y >= gParams.height)
        return;

    int2 px = int2(dtid.xy);
    int2 maxPx = int2(int(gParams.width) - 1, int(gParams.height) - 1);
    float2 invRes = 1.0 / float2(gParams.width, gParams.height);
    float2 uv = (float2(dtid.xy) + 0.5) * invRes;

    float3 currColor = gCurrHDR.Load(int3(px, 0)).rgb;
    float4 currGB    = gCurrGBuf.Load(int3(px, 0));
    float3 currN     = currGB.xyz;
    float  currDepth = currGB.w;

    bool enableTemporal = (gParams.flags &  1u) != 0u;
    bool enableSpatial  = (gParams.flags &  2u) != 0u;
    bool historyValid   = (gParams.flags &  4u) != 0u;
    bool enableBloom    = (gParams.flags &  8u) != 0u;
    bool enableOutline  = (gParams.flags & 16u) != 0u;
    bool enableGrade    = (gParams.flags & 32u) != 0u;
    bool enableVignette = (gParams.flags & 64u) != 0u;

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
        float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
        float aspect = float(gParams.width) / float(gParams.height);

        float currOrtho = gParams.prevCamForward.w;
        float prevOrtho = gParams.prevCamRight.w;
        bool  isOrtho   = (currOrtho > 0.0 && prevOrtho > 0.0);

        float3 hitPos;
        if (currOrtho > 0.0)
        {
            float3 rayOrig = gParams.cameraPos.xyz
                           + gParams.cameraRight.xyz * (ndc.x * aspect * currOrtho)
                           + gParams.cameraUp.xyz    * (ndc.y * currOrtho);
            hitPos = rayOrig + normalize(gParams.cameraForward.xyz) * currDepth;
        }
        else
        {
            float3 rayDir = normalize(
                gParams.cameraForward.xyz +
                gParams.cameraRight.xyz * (ndc.x * aspect * gParams.cameraPos.w) +
                gParams.cameraUp.xyz    * (ndc.y * gParams.cameraPos.w));
            hitPos = gParams.cameraPos.xyz + rayDir * currDepth;
        }

        float3 dPrev = hitPos - gParams.prevCamPos.xyz;
        float  pz = dot(dPrev, gParams.prevCamForward.xyz);
        if (pz > 0.01 && ((currOrtho > 0.0) == (prevOrtho > 0.0)))
        {
            float pxNdc = isOrtho
                ? (dot(dPrev, gParams.prevCamRight.xyz) / (aspect * prevOrtho))
                : (dot(dPrev, gParams.prevCamRight.xyz) / (pz * aspect * gParams.prevCamPos.w));
            float pyNdc = isOrtho
                ? (dot(dPrev, gParams.prevCamUp.xyz) / prevOrtho)
                : (dot(dPrev, gParams.prevCamUp.xyz) / (pz * gParams.prevCamPos.w));
            float2 prevUV = float2(pxNdc * 0.5 + 0.5, 0.5 - pyNdc * 0.5);
            float  expectedPrevDepth = isOrtho ? pz : length(dPrev);

            if (prevUV.x > 0.001 && prevUV.x < 0.999 && prevUV.y > 0.001 && prevUV.y < 0.999)
            {
                int2 prevPx = clamp(int2(prevUV * float2(gParams.width, gParams.height)), int2(0, 0), maxPx);
                float4 prevGB = gPrevGBuf.Load(int3(prevPx, 0));
                if (prevGB.w > 0.0)
                {
                    float nSim = dot(currN, prevGB.xyz);
                    float dRel = abs(prevGB.w - expectedPrevDepth) / max(currDepth, 0.1);
                    if (nSim > 0.86 && dRel < 0.12)
                    {
                        float3 prevHist = gPrevHistory.SampleLevel(gSampler, prevUV, 0.0).rgb;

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

    // 3. Linear HDR Emissive & Specular Bloom
    float3 hdrPost = max(resolvedHDR, 0.0);
    if (enableBloom && gParams.bloomParams.y > 1e-4)
    {
        float3 glow = computeBloomGlow(uv, invRes, gParams.bloomParams.x);
        hdrPost += glow * gParams.bloomParams.y;
    }

    // 4. Exposure + Selectable Tone Mapper (0=ACES, 1=AgX, 2=Neutral)
    float exposure = max(gParams.cameraRight.w, 0.05);
    float3 exposed = hdrPost * exposure;
    int tm = int(gParams.cameraUp.w + 0.5);
    float3 ldr;
    if (tm == 1)      ldr = agxToneMap(exposed);
    else if (tm == 2) ldr = neutralToneMap(exposed);
    else              ldr = acesToneMap(exposed);

    // 5. Depth & Normal Ink Outline
    if (enableOutline && gParams.outlineColor.w > 1e-4)
    {
        int stepPx = max(int(round(gParams.outlineParams.x)), 1);
        float4 gL = gCurrGBuf.Load(int3(clamp(px + int2(-stepPx, 0), int2(0, 0), maxPx), 0));
        float4 gR = gCurrGBuf.Load(int3(clamp(px + int2( stepPx, 0), int2(0, 0), maxPx), 0));
        float4 gU = gCurrGBuf.Load(int3(clamp(px + int2(0, -stepPx), int2(0, 0), maxPx), 0));
        float4 gD = gCurrGBuf.Load(int3(clamp(px + int2(0,  stepPx), int2(0, 0), maxPx), 0));

        float dBase = max(currDepth, 0.1);
        float dEdge = max(max(abs(gL.w - currDepth), abs(gR.w - currDepth)),
                          max(abs(gU.w - currDepth), abs(gD.w - currDepth))) / dBase;
        float nEdge = 0.0;
        if (currDepth > 0.0)
        {
            nEdge = max(max(1.0 - saturate(dot(currN, gL.xyz)), 1.0 - saturate(dot(currN, gR.xyz))),
                        max(1.0 - saturate(dot(currN, gU.xyz)), 1.0 - saturate(dot(currN, gD.xyz))));
        }
        float edge = max(dEdge, nEdge * 0.45);
        float inkMask = smoothstep(gParams.outlineParams.y, gParams.outlineParams.y * 2.2, edge);
        ldr = lerp(ldr, gParams.outlineColor.rgb, saturate(inkMask * gParams.outlineColor.w));
    }

    // 6. sRGB Gamma + Procedural Color Grading + Vignette
    ldr = pow(saturate(ldr), 1.0 / 2.2);

    if (enableGrade)
    {
        ldr = applyColorGrade(ldr);
    }

    if (enableVignette && gParams.vignetteParams.x > 1e-4)
    {
        float2 p = uv * 2.0 - 1.0;
        float aspect = float(gParams.width) / float(gParams.height);
        p.x *= lerp(1.0, aspect, gParams.vignetteParams.y);
        float dist = length(p);
        float smoothW = max(gParams.vignetteParams.z, 0.05);
        float vig = smoothstep(1.05 - smoothW * 0.65, 1.35 + smoothW * 0.35, dist);
        ldr *= (1.0 - vig * gParams.vignetteParams.x);
    }

    gFinalOutput[dtid.xy] = float4(saturate(ldr), 1.0);
}
