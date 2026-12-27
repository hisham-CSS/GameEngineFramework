// Cat Splat Engine v2 — Unified Slang 2D / UI Overlay Shader (Vulkan SPIR-V)
//
// Mirrors Editor/src/Exported/Shaders/sprite2d_*.glsl on the Vulkan/RHI path
// (EV2.1): plain sprite/glyph quads (`plainVert`/`plainFrag`) and signed-
// distance rounded/bordered/gradient boxes (`boxVert`/`boxFrag`).
//
// Output is written directly to the final LDR target after tonemapping and
// post-processing, matching OpenGL's UIPass contract.

struct Sprite2DParams {
    // Explicit columns of glm::mat4 viewProj (immune to row/col-major defaults).
    float4 col0;
    float4 col1;
    float4 col2;
    float4 col3;
};

[[vk::binding(0, 0)]] ConstantBuffer<Sprite2DParams> gParams;
[[vk::binding(1, 0)]] Texture2D<float4>              gTex;
[[vk::binding(2, 0)]] SamplerState                   gSampler;

float4 projectToVulkanClip(float2 pos) {
    // NVRHI maps graphics viewports with VKViewportWithDXCoords (negative
    // height), so OpenGL/D3D clip space (+1 = top, -1 = bottom) already lands
    // upright in top-down Vulkan textures for both BeginScreen and BeginWorld.
    return gParams.col0 * pos.x + gParams.col1 * pos.y + gParams.col3;
}

// ---- Plain sprite / glyph stream -------------------------------------------

struct PlainVSInput {
    [[vk::location(0)]] float2 pos   : POSITION;
    [[vk::location(1)]] float2 uv    : TEXCOORD0;
    [[vk::location(2)]] float4 color : COLOR0;
};

struct PlainVSOutput {
    float4 clipPos : SV_Position;
    float2 uv      : TEXCOORD0;
    float4 color   : COLOR0;
};

[shader("vertex")]
PlainVSOutput plainVert(PlainVSInput input) {
    PlainVSOutput o;
    o.clipPos = projectToVulkanClip(input.pos);
    o.uv      = input.uv;
    o.color   = input.color;
    return o;
}

[shader("fragment")]
float4 plainFrag(PlainVSOutput input) : SV_Target {
    float4 c = gTex.Sample(gSampler, input.uv) * input.color;
    if (c.a <= 0.0) discard;
    return c;
}

// ---- Rounded / bordered / gradient box stream ------------------------------

struct BoxVSInput {
    [[vk::location(0)]] float2 pos      : POSITION;
    [[vk::location(1)]] float2 uv       : TEXCOORD0;
    [[vk::location(2)]] float4 color    : COLOR0;
    [[vk::location(3)]] float2 local    : TEXCOORD1;
    [[vk::location(4)]] float2 halfSize : TEXCOORD2;
    [[vk::location(5)]] float4 border   : COLOR1;
    [[vk::location(6)]] float2 shape    : TEXCOORD3;
};

struct BoxVSOutput {
    float4 clipPos : SV_Position;
    float2 uv      : TEXCOORD0;
    float4 color   : COLOR0;
    float2 local   : TEXCOORD1;
    nointerpolation float2 halfSize : TEXCOORD2;
    nointerpolation float4 border   : COLOR1;
    nointerpolation float2 shape    : TEXCOORD3;
};

[shader("vertex")]
BoxVSOutput boxVert(BoxVSInput input) {
    BoxVSOutput o;
    o.clipPos  = projectToVulkanClip(input.pos);
    o.uv       = input.uv;
    o.color    = input.color;
    o.local    = input.local;
    o.halfSize = input.halfSize;
    o.border   = input.border;
    o.shape    = input.shape;
    return o;
}

float sdRoundBox(float2 p, float2 b, float r) {
    float2 q = abs(p) - b + r;
    return min(max(q.x, q.y), 0.0) + length(max(q, float2(0.0, 0.0))) - r;
}

[shader("fragment")]
float4 boxFrag(BoxVSOutput input) : SV_Target {
    float minHalf = min(input.halfSize.x, input.halfSize.y);
    float r  = clamp(input.shape.x, 0.0, minHalf);
    float bw = clamp(input.shape.y, 0.0, minHalf);

    float d  = sdRoundBox(input.local, input.halfSize, r);
    float aa = max(fwidth(d), 1e-5);

    float outer = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, d);
    float inner = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, d + bw);

    float4 fill = gTex.Sample(gSampler, input.uv) * input.color;
    fill.a *= outer;

    float4 bord = input.border;
    bord.a *= max(outer - inner, 0.0);

    float a = bord.a + fill.a * (1.0 - bord.a);
    if (a <= 0.0) discard;
    float3 rgb = (bord.rgb * bord.a + fill.rgb * fill.a * (1.0 - bord.a)) / a;
    return float4(rgb, a);
}
