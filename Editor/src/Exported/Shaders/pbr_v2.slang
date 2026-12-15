// Cat Splat Engine v2 — Unified Slang PBR Shader Module
// Compiles from one source to SPIR-V (Vulkan + RT), DXIL (DX12), WGSL (WebGPU),
// and GLSL (OpenGL fallback).

struct CameraParams {
    float4x4 viewProj;
    float4   cameraPos;
    float4   sunDir;
    float4   sunColorIntensity;
};

struct MaterialParams {
    float4 baseColor;
    float4 metallicRoughnessAo;
};

ConstantBuffer<CameraParams>   gCamera;
ConstantBuffer<MaterialParams> gMaterial;

struct VSInput {
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float2 uv       : TEXCOORD0;
};

struct VSOutput {
    float4 clipPos  : SV_Position;
    float3 worldNrm : NORMAL;
    float2 uv       : TEXCOORD0;
};

[shader("vertex")]
VSOutput vertexMain(VSInput input) {
    VSOutput o;
    o.clipPos  = mul(gCamera.viewProj, float4(input.position, 1.0));
    o.worldNrm = normalize(input.normal);
    o.uv       = input.uv;
    return o;
}

[shader("fragment")]
float4 fragmentMain(VSOutput input) : SV_Target {
    float3 N = normalize(input.worldNrm);
    float3 L = normalize(-gCamera.sunDir.xyz);
    float ndotl = max(dot(N, L), 0.0);
    float3 lit = gMaterial.baseColor.rgb * (0.15 + ndotl * gCamera.sunColorIntensity.rgb * gCamera.sunColorIntensity.w);
    return float4(lit, 1.0);
}
