// tests/test_render_passes.cpp
#include <gtest/gtest.h>
#include <glad/glad.h>
#include <GLFW/glfw3.h>

#define UNIT_TEST 1
#include "../src/render/passes/ShadowCSMPass.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include "../src/render/passes/ForwardOpaquePass.h"
#include "../src/render/passes/TonemapPass.h"
#include "Engine.h"

using namespace MyCoreEngine;

namespace {
    // ---------- small helpers ----------
    static uint32_t fnv1a_32(const uint8_t * data, size_t n) {
        uint32_t h = 2166136261u;
        for (size_t i = 0; i < n; ++i) { h ^= data[i]; h *= 16777619u; }
        return h;
    }
    // Read a GL_DEPTH_COMPONENT texture into a buffer and return a quantized hash.
    // We quantize float depth to 16-bit to reduce tiny driver/precision jitters.
    static uint32_t hashDepthTexture(GLuint tex, int w, int h) {
        std::vector<float> buf(w * h, 0.0f);
        glBindTexture(GL_TEXTURE_2D, tex);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, buf.data());
        std::vector<uint8_t> q(2 * w * h); // 16-bit per sample
        for (int i = 0; i < w * h; ++i) {
            float f = buf[i];
            if (!(f == f)) f = 1.0f;                 // NaN → 1.0
            f = std::min(std::max(f, 0.0f), 1.0f);   // clamp
            uint16_t v = (uint16_t)std::lround(f * 65535.0f);
            q[2 * i + 0] = (uint8_t)(v & 0xFF);
            q[2 * i + 1] = (uint8_t)(v >> 8);
        }
        return fnv1a_32(q.data(), q.size());
    }
    // Minimal scene that draws a 2-tri quad with position attribute @ location 0.
    // It sets uLightVP and uModel for the provided depth shader.
    struct MiniDepthScene : public Scene {
        GLuint vao = 0, vbo = 0;
        glm::mat4 model = glm::mat4(1.0f);
        bool ready = false;
    
        void ensureGeo_() {
            if (ready) return;
            // Quad in XZ plane (CCW), centered at origin.
            const float verts[] = {
                -0.5f, 0.0f, -0.5f,
                0.5f, 0.0f, -0.5f,
                0.5f, 0.0f,  0.5f,
                -0.5f, 0.0f, -0.5f,
                0.5f, 0.0f,  0.5f,
                -0.5f, 0.0f,  0.5f,
            };
            glGenVertexArrays(1, &vao);
            glGenBuffers(1, &vbo);
            glBindVertexArray(vao);
            glBindBuffer(GL_ARRAY_BUFFER, vbo);
            glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
            glBindVertexArray(0);
            ready = true;
        }

        void RenderDepthCascade(Shader & depthProg, const glm::mat4 & lightVP, float /*sliceNear*/, float /*sliceFar*/, const glm::mat4& /*camView*/) override
        {
            ensureGeo_();
            depthProg.use();
            depthProg.setMat4("uLightVP", lightVP);
            depthProg.setMat4("model", model);
			depthProg.setInt("uUseInstancing", 0);
            glBindVertexArray(vao);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            glBindVertexArray(0);
        }
        // Override the batched path too, so new ShadowCSMPass works
        void RenderShadowsCombined(Shader& shadowShader, const std::vector<CascadeParam>& cascades, std::function<void(int)> preDrawCallback) override
        {
            ensureGeo_();
            shadowShader.use();
            shadowShader.setInt("uUseInstancing", 0);
            glBindVertexArray(vao);

            for (size_t i = 0; i < cascades.size(); ++i) {
                // IMPORTANT: The pass calls us with logic that expects us to invoke the callback for target binding
                if (preDrawCallback) preDrawCallback((int)i);

                shadowShader.setMat4("uLightVP", cascades[i].lightVP);
                shadowShader.setMat4("model", model);
                glDrawArrays(GL_TRIANGLES, 0, 6);
            }
            glBindVertexArray(0);
        }
        void RenderScene(const Frustum&, Shader&, Camera&, int) override {}
    };

    struct GLFixture : ::testing::Test {
        static GLFWwindow* win;
        static void SetUpTestSuite() {
            ASSERT_TRUE(glfwInit());
            glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
            // keep it modest to maximize compatibility; glCreateShader is GL 2.0 anyway
            glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
            glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
            glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
            win = glfwCreateWindow(64, 64, "headless", nullptr, nullptr);
            ASSERT_NE(nullptr, win);
            glfwMakeContextCurrent(win);
            // 1) Initialize GLAD **inside Engine.dll** (used by Shader & passes)
            ASSERT_TRUE(MyCoreEngine::EnsureGLADLoaded()) << "Engine GLAD init failed";
            
            // 2) Initialize GLAD **in this test EXE** as well (we call raw GL for FBO/VAO setup)
            ASSERT_EQ(gladLoadGLLoader((GLADloadproc)glfwGetProcAddress), 1) << "Test GLAD init failed";
            
            // sanity: verify function pointers are non-null in THIS module
            ASSERT_NE(glad_glCreateShader, nullptr) << "Test GLAD not initialized (glCreateShader null)";
            
            ASSERT_NE(glGetString, nullptr);
            ASSERT_NE(glGetString(GL_VERSION), nullptr) << "no current GL context";
            // optional: disable vsync to keep tests deterministic
            glfwSwapInterval(0);
        }

        // Make sure every test runs with the context current on THIS thread.
        void SetUp() override {
            glfwMakeContextCurrent(win);
            // (Defensive) If another thread changed contexts, re-ensure both loaders:
            ASSERT_TRUE(MyCoreEngine::EnsureGLADLoaded());
            ASSERT_EQ(gladLoadGLLoader((GLADloadproc)glfwGetProcAddress), 1);
            ASSERT_NE(glad_glCreateShader, nullptr);
        }

        static void TearDownTestSuite() {
            glfwMakeContextCurrent(nullptr);
            glfwDestroyWindow(win);
            glfwTerminate();
        }
        // small HDR FBO suitable for passes
        static void makeHDR(PassContext& ctx, int w = 64, int h = 64) {
            glGenFramebuffers(1, &ctx.hdrFBO);
            glBindFramebuffer(GL_FRAMEBUFFER, ctx.hdrFBO);

            glGenTextures(1, &ctx.hdrColorTex);
            glBindTexture(GL_TEXTURE_2D, ctx.hdrColorTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

            // Depth is now a sampleable texture (matches Renderer): a plain
            // DEPTH_COMPONENT24 texture at GL_DEPTH_ATTACHMENT.
            glGenTextures(1, &ctx.hdrDepthTex);
            glBindTexture(GL_TEXTURE_2D, ctx.hdrDepthTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0,
                         GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ctx.hdrColorTex, 0);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, ctx.hdrDepthTex, 0);
            ASSERT_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);

            // fullscreen quad
            float quad[6 * 4] = {
                -1,-1, 0,0,  1,-1, 1,0,  1, 1, 1,1,
                -1,-1, 0,0,  1, 1, 1,1, -1, 1, 0,1
            };
            glGenVertexArrays(1, &ctx.fsQuadVAO);
            GLuint vbo; glGenBuffers(1, &vbo);
            glBindVertexArray(ctx.fsQuadVAO);
            glBindBuffer(GL_ARRAY_BUFFER, vbo);
            glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
            glBindVertexArray(0);

            ctx.defaultFBO = 0;
        }
    };
    GLFWwindow* GLFixture::win = nullptr;

    // Minimal no-op scene; we only need it for interface compatibility
    struct NullScene : public Scene {
        void RenderDepthCascade(Shader&, const glm::mat4&, float, float, const glm::mat4&) override {
            // draw nothing
        }
        void RenderScene(const Frustum&, Shader&, Camera&, int) override {
            // draw nothing
        }
    };

} // namespace

TEST_F(GLFixture, ShadowSplits_Monotonic_And_Resizes) {
    PassContext ctx{};
    GLFixture::makeHDR(ctx);

    // Depth shader for the pass (compile a trivial position-only shader you already ship)
    // Reuse your asset path or inline tiny depth shader if you prefer.
    Shader depthProg("Exported/Shaders/shadow_depth_vert.glsl", "Exported/Shaders/shadow_depth_frag.glsl");

    ShadowCSMPass pass;
    pass.setup(ctx); // creates depth shader internally if your setup does that; ok if redundant
    pass.setNumCascades(4);
    pass.setBaseResolution(1024);
    pass.setCascadeUpdateBudget(0); // update all
    pass.setMaxShadowDistance(200.f);

    Camera cam;
    cam.Position = { 0,2,5 };
    cam.Front = { 0,-0.3f,-1 }; cam.Front = glm::normalize(cam.Front);
    cam.Zoom = 60.f;

    FrameParams fp{};
    fp.view = cam.GetViewMatrix();
    fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, 0.1f, 1000.0f);
    fp.viewportW = 64; fp.viewportH = 64;

    ctx.sunDir = glm::normalize(glm::vec3(-0.3f, -1.0f, -0.2f));

    NullScene scene;

    ASSERT_TRUE(pass.execute(ctx, scene, cam, fp));
    auto s1 = pass.getDebugSnapshot();

    // Splits strictly increasing and within (near, far]
    for (int i = 0; i < s1.cascades - 1; ++i) {
        EXPECT_LT(s1.splitFar[i], s1.splitFar[i + 1]);
        EXPECT_GT(s1.splitFar[i], 0.1f);
        EXPECT_LE(s1.splitFar[i + 1], 200.f + 1e-3f);
    }

    // Now change base resolution -> ensureTargets_ reallocates and we redraw all
    pass.setBaseResolution(2048);
    ASSERT_TRUE(pass.execute(ctx, scene, cam, fp));
    auto s2 = pass.getDebugSnapshot();

    for (int i = 0; i < s2.cascades; ++i) {
        // GL reports actual texture size
        GLint w = 0, h = 0;
        glBindTexture(GL_TEXTURE_2D, s2.depthTex[i]);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
        EXPECT_EQ(w, 2048);
        EXPECT_EQ(h, 2048);
        EXPECT_EQ(s2.resPer[i], 2048);
    }
}

static void orthoBoundsFromMatrix(const glm::mat4& M, float& l, float& r, float& b, float& t) {
    // Invert OpenGL ortho:
    // M[0][0] = 2/(r-l); M[1][1] = 2/(t-b); M[3][0]=-(r+l)/(r-l); M[3][1]=-(t+b)/(t-b)
    float sx = M[0][0], sy = M[1][1];
    float tx = M[3][0], ty = M[3][1];
    float rl = 2.0f / sx;
    float tb = 2.0f / sy;
    l = -(tx + 1.0f) * rl * 0.5f;
    r = rl + l;
    b = -(ty + 1.0f) * tb * 0.5f;
    t = tb + b;
}

TEST_F(GLFixture, ShadowCenterSnap_StableAcrossResChange) {
    PassContext ctx{}; GLFixture::makeHDR(ctx);
    ShadowCSMPass pass;
	pass.setup(ctx);
    pass.setNumCascades(4);
    pass.setCascadeUpdateBudget(0);
    pass.setBaseResolution(1024);
    pass.setMaxShadowDistance(150.f);

    Camera cam; cam.Position = { 0,1,4 }; cam.Front = glm::normalize(glm::vec3(0, -0.2f, -1)); cam.Zoom = 60.f;
    FrameParams fp{}; fp.view = cam.GetViewMatrix();
    fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, 0.1f, 1000.0f);
    fp.viewportW = 64; fp.viewportH = 64;
    NullScene scene;
    ctx.sunDir = glm::normalize(glm::vec3(-0.2f, -1.0f, -0.1f));

    pass.execute(ctx, scene, cam, fp);
    auto a = pass.getDebugSnapshot();
    pass.setBaseResolution(2048);
    pass.execute(ctx, scene, cam, fp);
    auto b = pass.getDebugSnapshot();

    // For cascade 0, center should be ~unchanged (center-snap)
    float l0, r0, b0, t0; orthoBoundsFromMatrix(a.lightVP[0], l0, r0, b0, t0);
    float l1, r1, b1, t1; orthoBoundsFromMatrix(b.lightVP[0], l1, r1, b1, t1);
    const float cx0 = 0.5f * (l0 + r0), cy0 = 0.5f * (b0 + t0);
    const float cx1 = 0.5f * (l1 + r1), cy1 = 0.5f * (b1 + t1);
    // width/height can be signed depending on handedness; use absolute size
    const float width0 = std::abs(r0 - l0);
    const float height0 = std::abs(t0 - b0);
    const int   res0 = (a.resPer[0] > 0) ? a.resPer[0] : 1;
    const int   res1 = (b.resPer[0] > 0) ? b.resPer[0] : 1;
    const float width1 = std::abs(r1 - l1);
    const float height1 = std::abs(t1 - b1);
    const float texX0 = width0 / float(res0);
    const float texY0 = height0 / float(res0);
    const float texX1 = width1 / float(res1);
    const float texY1 = height1 / float(res1);
    // Allow up to ~1 texel (with a small safety factor for rounding)
    const float tolX = 1.1f * std::max(texX0, texX1) + 1e-5f;
    const float tolY = 1.1f * std::max(texY0, texY1) + 1e-5f;
    EXPECT_NEAR(cx0, cx1, tolX);
    EXPECT_NEAR(cy0, cy1, tolY);
    // Optional: width/height should remain effectively constant
    EXPECT_NEAR(width0, width1, std::max(texX0, texX1) * 2.0f);
    EXPECT_NEAR(height0, height1, std::max(texY0, texY1) * 2.0f);
}

// Cascade ortho extents must not change when the camera merely rotates: the
// slice's bounding sphere is rigid geometry. A box fit to the corners resizes
// with orientation, which resizes the texel grid every update and defeats
// snapping (visible shimmer while the camera moves).
TEST_F(GLFixture, ShadowExtents_StableUnderCameraRotation) {
    PassContext ctx{}; GLFixture::makeHDR(ctx);
    ShadowCSMPass pass;
    pass.setup(ctx);
    pass.setNumCascades(4);
    pass.setCascadeUpdateBudget(0);
    pass.setBaseResolution(1024);
    pass.setMaxShadowDistance(150.f);
    pass.setUpdatePolicy(ShadowCSMPass::UpdatePolicy::Always);

    Camera cam; cam.Position = { 0,1,4 }; cam.Front = glm::normalize(glm::vec3(0, -0.2f, -1)); cam.Zoom = 60.f;
    FrameParams fp{}; fp.view = cam.GetViewMatrix();
    fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, 0.1f, 1000.0f);
    fp.viewportW = 64; fp.viewportH = 64;
    NullScene scene;
    ctx.sunDir = glm::normalize(glm::vec3(-0.2f, -1.0f, -0.1f));

    pass.execute(ctx, scene, cam, fp);
    auto a = pass.getDebugSnapshot();

    // rotate the camera ~40 degrees around Y (position unchanged)
    cam.Front = glm::normalize(glm::vec3(0.6f, -0.2f, -0.8f));
    fp.view = cam.GetViewMatrix();
    pass.execute(ctx, scene, cam, fp);
    auto b = pass.getDebugSnapshot();

    // Extract the ortho scales from the VP: its upper-left 3x3 is S * R with
    // R orthonormal (the light view rotation), so row lengths give S.
    auto rowLen = [](const glm::mat4& M, int r) {
        return glm::length(glm::vec3(M[0][r], M[1][r], M[2][r]));
    };
    for (int i = 0; i < a.cascades; ++i) {
        const float sxA = rowLen(a.lightVP[i], 0), sxB = rowLen(b.lightVP[i], 0);
        const float syA = rowLen(a.lightVP[i], 1), syB = rowLen(b.lightVP[i], 1);
        EXPECT_NEAR(sxA, sxB, sxA * 1e-3f) << "cascade " << i << " X extent changed on rotation";
        EXPECT_NEAR(syA, syB, syA * 1e-3f) << "cascade " << i << " Y extent changed on rotation";
    }
}

TEST_F(GLFixture, ForwardBinds_DepthTextures_ToUnits) {
    PassContext ctx{}; GLFixture::makeHDR(ctx);
    // stub tonemap shader so Forward pass can set other uniforms; not used here
    Shader dummy("Exported/Shaders/tonemap_vert.glsl", "Exported/Shaders/tonemap_frag.glsl");
    // Create a dummy main shader too (your regular PBR shader path)
    Shader mainShader("Exported/Shaders/vertex.glsl", "Exported/Shaders/frag.glsl");

    ShadowCSMPass csm; 
	csm.setup(ctx);
    csm.setNumCascades(3); 
    csm.setBaseResolution(512); 
    csm.setCascadeUpdateBudget(0);
    Camera cam; cam.Position = { 0,1,3 }; cam.Front = glm::normalize(glm::vec3(0, -0.2f, -1)); cam.Zoom = 60.f;
    FrameParams fp{}; fp.view = cam.GetViewMatrix();
    fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, 0.1f, 1000.0f);
    fp.viewportW = 64; fp.viewportH = 64;
    NullScene scene;
    ctx.sunDir = glm::normalize(glm::vec3(-0.3f, -1.0f, -0.2f));
    csm.execute(ctx, scene, cam, fp);
    auto snap = csm.getDebugSnapshot();

    // Configure PassContext as Renderer would
    ctx.csm.enabled = true;
    ctx.csm.cascades = snap.cascades;
    for (int i = 0; i < snap.cascades; ++i) {
        ctx.csm.lightVP[i] = snap.lightVP[i];
        ctx.csm.splitFar[i] = snap.splitFar[i];
        ctx.csm.depthTex[i] = snap.depthTex[i];
        ctx.csm.resPer[i] = snap.resPer[i];
    }
    ctx.splitBlend = 0.0f; ctx.csmDebug = 0;
	ctx.tonemapShader = &dummy;

    ForwardOpaquePass fwd(mainShader);
    fwd.setup(ctx);
    fwd.execute(ctx, scene, cam, fp);

    // Verify GL binding state for units 8..(8+cascades-1)
    for (int i = 0; i < snap.cascades; ++i) {
        const int unit = 8 + i;
        glActiveTexture(GL_TEXTURE0 + unit);
        GLint bound = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
        EXPECT_EQ((GLuint)bound, ctx.csm.depthTex[i]) << "Unit " << unit << " not bound to cascade " << i;
    }
}

// ---------- NEW: deterministic depth hash ----------
TEST_F(GLFixture, ShadowDepth_DeterministicHashAndSensitivity) {
    PassContext ctx{}; GLFixture::makeHDR(ctx, 64, 64);
    
    // One cascade for simplicity; tiny map for determinism/speed.
    ShadowCSMPass csm;
	csm.setup(ctx);
    csm.setUpdatePolicy(ShadowCSMPass::UpdatePolicy::Always); // don't rely on motion detection
    csm.setNumCascades(1);
    csm.setCascadeUpdateBudget(0);
    csm.setBaseResolution(128);
    csm.setMaxShadowDistance(6.0f);
    csm.setCascadePaddingMeters(0.0f);
    csm.setDepthMarginMeters(2.0f);
    csm.setConstantDepthBias(0.0f);
    csm.setSlopeDepthBias(0.0f); // avoid offset-related variability if available
    csm.setCullFrontFaces(true);
    
    Camera cam;
    cam.Position = { 0, 1.2f, 3.0f };
    cam.Front = glm::normalize(glm::vec3(0.0f, -0.2f, -1.0f));
    cam.Zoom = 45.0f; // narrower FOV -> tighter slice -> smaller texels
    
    FrameParams fp{};
    fp.view = cam.GetViewMatrix();
    fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, 0.1f, 100.0f);
    fp.viewportW = 64; fp.viewportH = 64;
    
    ctx.sunDir = glm::normalize(glm::vec3(-0.3f, -1.0f, -0.2f));
    
    MiniDepthScene scene;
    scene.model = glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 0)); // centered quad
    
    ASSERT_TRUE(csm.execute(ctx, scene, cam, fp));
    auto snap1 = csm.getDebugSnapshot();
    ASSERT_EQ(snap1.cascades, 1);
    uint32_t h1 = hashDepthTexture(snap1.depthTex[0], 128, 128);
    // Ensure at least one depth sample is < 1.0 (something rendered)
    {
        std::vector<float> buf(128 * 128, 1.0f);
        glBindTexture(GL_TEXTURE_2D, snap1.depthTex[0]);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, buf.data());
        bool anyHit = false;
        for (float v : buf) { if (v < 0.9999f) { anyHit = true; break; } }
        ASSERT_TRUE(anyHit) << "Nothing rendered into the depth map – check shader uniform names";
    }
    // Re-run with identical inputs → hash must match
    ASSERT_TRUE(csm.execute(ctx, scene, cam, fp));
    auto snap2 = csm.getDebugSnapshot();
    uint32_t h2 = hashDepthTexture(snap2.depthTex[0], 128, 128);
    EXPECT_EQ(h1, h2) << "Depth should be deterministic for identical inputs";
    
    // Move geometry a lot so it definitely crosses texels
    scene.model = glm::translate(glm::mat4(1.0f), glm::vec3(4.0f, 0.0f, 0.0f));
    ASSERT_TRUE(csm.execute(ctx, scene, cam, fp));
    auto snap3 = csm.getDebugSnapshot();
    uint32_t h3 = hashDepthTexture(snap3.depthTex[0], 128, 128);
    EXPECT_NE(h1, h3) << "Depth should react to model movement";
}

// ---------- degenerate camera clip ranges (2026-07-18) ----------
// With clip planes camera-driven, a near plane beyond the shadow distance
// (or a near/far pair whose separation rounds below float ULP) used to
// invert the Fixed-mode split clamp bounds or collapse splits to
// zNear == zFar — NaN cascade matrices, NaN shadow sampling, black scene.
TEST_F(GLFixture, CSM_DegenerateClipRangesKeepSplitsStrictlyIncreasing) {
    PassContext ctx{}; GLFixture::makeHDR(ctx);
    ShadowCSMPass pass;
    pass.setup(ctx);
    pass.setNumCascades(4);
    pass.setBaseResolution(256);
    pass.setMaxShadowDistance(200.f);
    ctx.sunDir = glm::normalize(glm::vec3(-0.3f, -1.0f, -0.2f));

    Scene scene;
    FrameParams fp{};
    fp.viewportW = 64; fp.viewportH = 64;

    auto runWith = [&](float nearClip, float farClip) {
        SCOPED_TRACE(testing::Message() << "near=" << nearClip << " far=" << farClip);
        Camera cam;
        cam.Position = { 0, 2, 0 };
        cam.Front = glm::normalize(glm::vec3(0, -0.05f, -1));
        cam.NearClip = nearClip;
        cam.FarClip = farClip;
        fp.view = cam.GetViewMatrix();
        fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, nearClip, farClip);
        ASSERT_TRUE(pass.execute(ctx, scene, cam, fp));
        auto snap = pass.getDebugSnapshot();
        float prev = nearClip;
        for (int i = 0; i < snap.cascades; ++i) {
            ASSERT_TRUE(std::isfinite(snap.splitFar[i])) << "cascade " << i;
            EXPECT_GT(snap.splitFar[i], prev) << "cascade " << i
                << ": splits must stay strictly increasing";
            prev = snap.splitFar[i];
            const glm::mat4& m = snap.lightVP[i];
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    ASSERT_TRUE(std::isfinite(m[c][r]))
                        << "NaN lightVP in cascade " << i;
        }
    };
    runWith(300.f, 5000.f);    // near beyond maxShadowDistance: range collapses
    runWith(0.001f, 0.004f);   // minimum legal lens: range thinner than the old eps
    runWith(50000.f, 50005.f); // ULP(50000) > 1e-3: additive bumps round away
}

// ---------- dynamic-caster re-render throttling (2026-07-13) ----------
// A caster spinning in place far from the camera must NOT force the huge
// far cascade to re-render every frame: dynamic invalidations amortize
// (cascade i at most every min(2^(i-1), cap) frames), a pending flag
// guarantees the final refresh after the caster stops, and casters below
// the per-cascade texel floor don't invalidate at all.
namespace {
    // real Scene + a component-complete but meshless caster: update
    // decisions run exactly as in production, nothing is actually drawn.
    // The casts predicate requires a NON-NULL model (empty ModelComponent
    // renders nothing), so use a missing-file Model: the Assimp import fails
    // before any GL call, leaving a non-null model with zero meshes.
    static entt::entity addCaster(Scene& scene, glm::vec3 pos, float halfSize) {
        static auto stubModel = std::make_shared<Model>("__caster_stub__.obj");
        Entity e = scene.createEntity();
        Transform t{};
        t.position = pos;
        e.addComponent<Transform>(t);
        e.addComponent<ModelComponent>(ModelComponent{ stubModel });
        e.addComponent<AABB>(AABB{ glm::vec3(-halfSize), glm::vec3(halfSize) });
        return e;
    }

    static void spinCaster(Scene& scene, entt::entity e) {
        auto& t = scene.registry.get<Transform>(e);
        t.rotation.y += 10.f;
        t.dirty = true;
    }
}

TEST_F(GLFixture, DynamicCaster_FarCascadeThrottled) {
    PassContext ctx{}; GLFixture::makeHDR(ctx);
    ShadowCSMPass pass;
    pass.setup(ctx);
    pass.setNumCascades(4);
    pass.setCascadeUpdateBudget(0);
    pass.setBaseResolution(512);
    pass.setMaxShadowDistance(200.f);
    pass.setDynamicIntervalCap(4); // default, explicit for the test
    // policy stays CameraOrSunMoved (the production default)

    Camera cam; cam.Position = { 0, 2, 0 };
    cam.Front = glm::normalize(glm::vec3(0, -0.05f, -1)); cam.Zoom = 60.f;
    FrameParams fp{};
    fp.view = cam.GetViewMatrix();
    fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, 0.1f, 1000.0f);
    fp.viewportW = 64; fp.viewportH = 64;
    ctx.sunDir = glm::normalize(glm::vec3(-0.3f, -1.0f, -0.2f));

    Scene scene;
    // depth ~150: inside cascade 3's slice (80..200), nowhere else
    // (splits for 4 cascades / 200m: 10 / 30 / 80 / 200)
    auto far = addCaster(scene, { 0, 0, -150 }, 2.f);

    scene.UpdateTransforms();
    pass.execute(ctx, scene, cam, fp); // first frame renders everything
    {
        const auto s = pass.getDebugSnapshot();
        ASSERT_EQ(s.lastUpdatedCount, 4);
        // the far cascade must be a real slice, not the degenerate sliver
        // the pre-2026-07-13 off-by-one produced (splits {15,40,100,100}%)
        EXPECT_GT(s.splitFar[3] - s.splitFar[2], 50.f);
    }

    // spin every frame with the camera perfectly still. Frame indices 2..7;
    // cascade 3's throttle interval is min(2^(3-1), cap=4) = 4, and the
    // full render above stamped frame 1 — so exactly one re-render (frame 5)
    int updates = 0;
    for (int i = 0; i < 6; ++i) {
        spinCaster(scene, far);
        scene.UpdateTransforms();
        pass.execute(ctx, scene, cam, fp);
        const auto s = pass.getDebugSnapshot();
        updates += s.lastUpdatedCount;
        if (s.lastUpdatedCount > 0) {
            EXPECT_EQ(s.lastUpdatedIdx[0], 3) << "wrong cascade re-rendered";
        }
    }
    EXPECT_EQ(updates, 1) << "far-cascade dynamic re-renders are not amortized "
                             "(unthrottled this was 6 — one per frame)";

    // the caster stopped while its last pose was still deferred: the pending
    // flag must produce exactly one final refresh once the interval elapses
    int tailUpdates = 0;
    for (int i = 0; i < 6; ++i) {
        scene.UpdateTransforms(); // no dirty flags
        pass.execute(ctx, scene, cam, fp);
        tailUpdates += pass.getDebugSnapshot().lastUpdatedCount;
    }
    EXPECT_EQ(tailUpdates, 1) << "pending dynamic refresh lost or repeated after caster stopped";
}

TEST_F(GLFixture, DynamicCaster_NearCascadeStaysLive) {
    PassContext ctx{}; GLFixture::makeHDR(ctx);
    ShadowCSMPass pass;
    pass.setup(ctx);
    pass.setNumCascades(4);
    pass.setCascadeUpdateBudget(0);
    pass.setBaseResolution(512);
    pass.setMaxShadowDistance(200.f);
    pass.setDynamicIntervalCap(4);

    Camera cam; cam.Position = { 0, 2, 0 };
    cam.Front = glm::normalize(glm::vec3(0, -0.05f, -1)); cam.Zoom = 60.f;
    FrameParams fp{};
    fp.view = cam.GetViewMatrix();
    fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, 0.1f, 1000.0f);
    fp.viewportW = 64; fp.viewportH = 64;
    ctx.sunDir = glm::normalize(glm::vec3(-0.3f, -1.0f, -0.2f));

    Scene scene;
    auto near = addCaster(scene, { 0, 0, -5 }, 2.f); // cascade 0/1 range

    scene.UpdateTransforms();
    pass.execute(ctx, scene, cam, fp);

    // near shadows must keep updating EVERY frame — that's where detail is.
    // The caster's swept footprint overlaps BOTH cascade 0 and cascade 1;
    // assert both indices specifically so a regression that throttles
    // cascade 1 (e.g. interval 2^i instead of 2^(i-1)) cannot hide behind
    // cascade 0's every-frame updates.
    for (int i = 0; i < 4; ++i) {
        spinCaster(scene, near);
        scene.UpdateTransforms();
        pass.execute(ctx, scene, cam, fp);
        const auto s = pass.getDebugSnapshot();
        bool has0 = false, has1 = false;
        for (int k = 0; k < s.lastUpdatedCount && k < 4; ++k) {
            if (s.lastUpdatedIdx[k] == 0) has0 = true;
            if (s.lastUpdatedIdx[k] == 1) has1 = true;
        }
        EXPECT_TRUE(has0) << "cascade 0 dynamic update throttled (frame " << i << ")";
        EXPECT_TRUE(has1) << "cascade 1 dynamic update throttled (frame " << i << ")";
    }
}

// (A "significance floor" that ignored sub-texel casters entirely was tried
// here and removed: dropping the invalidation — instead of deferring it like
// the throttle does — left translating casters' shadows baked forever, and
// it contributed nothing measurable to the wide+spin win.)

// ---------- NEW: tonemap smoke test ----------
TEST_F(GLFixture, Tonemap_WritesToDefaultFBO) {
    PassContext ctx{}; GLFixture::makeHDR(ctx, 64, 64);
    
    // Compile tonemap shader (same paths the engine uses)
    Shader tonemap("Exported/Shaders/tonemap_vert.glsl", "Exported/Shaders/tonemap_frag.glsl");
    ctx.tonemapShader = &tonemap;
    ctx.exposure = 1.0f;
    
    // Prefill HDR color attachment with a bright solid so tonemap has input.
    glBindFramebuffer(GL_FRAMEBUFFER, ctx.hdrFBO);
    glViewport(0, 0, 64, 64);
    glDisable(GL_DEPTH_TEST);
    glClearColor(2.0f, 1.5f, 0.5f, 1.0f); // >1 in HDR
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, 64, 64);
    
    // Fullscreen quad VAO was created by makeHDR; defaultFBO=0
    TonemapPass pass;
    pass.setup(ctx);
    
    // Execute and then read back a pixel from default FBO
    NullScene scene;
    Camera cam;
    FrameParams fp{}; fp.viewportW = 64; fp.viewportH = 64;
    
    ASSERT_TRUE(pass.execute(ctx, scene, cam, fp));
    
    std::array<uint8_t, 4> px{ 0,0,0,0 };
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    // Expect non-black output (tonemap should write something)
    int sum = int(px[0]) + int(px[1]) + int(px[2]);
    EXPECT_GT(sum, 0) << "TonemapPass failed to write to default framebuffer";
}

// A PARTIAL cascade update submits only the STALE cascades, COMPACTED -- so
// cascade 3 alone arrives at index 0 of the vector. The pass remaps that back
// for the depth attachment, and the remap was assumed to cover everything; it
// does not. Anything the callee derives from its own loop counter is then
// wrong about which cascade it is drawing, and the shadow LOD rule did exactly
// that: a lone FAR cascade was given the NEAR cascade's full-detail geometry.
// CascadeParam::cascadeIndex is what makes the real index reachable.
namespace {

// Records what the pass actually submitted, in order.
struct RecordingScene : NullScene {
    std::vector<int> cascadeIndexAt;   // CascadeParam::cascadeIndex, per bucket
    void RenderShadowsCombined(Shader&, const std::vector<CascadeParam>& cascades,
                               std::function<void(int)> preDrawCallback) override {
        for (size_t i = 0; i < cascades.size(); ++i) {
            if (preDrawCallback) preDrawCallback((int)i);
            cascadeIndexAt.push_back(cascades[i].cascadeIndex);
        }
    }
};

} // namespace

TEST_F(GLFixture, ShadowCascadeParamCarriesItsRealIndexNotItsBucket) {
    PassContext ctx{};
    GLFixture::makeHDR(ctx);
    ctx.sunDir = glm::normalize(glm::vec3(-0.2f, -1.0f, -0.1f));

    ShadowCSMPass pass;
    pass.setup(ctx);
    pass.setNumCascades(4);
    pass.setBaseResolution(256);
    pass.setMaxShadowDistance(200.f);
    pass.setCascadeUpdateBudget(0);   // no cap: submit exactly what is stale
    pass.setUpdatePolicy(ShadowCSMPass::UpdatePolicy::CameraOrSunMoved);

    Camera cam;
    cam.Position = { 0, 2, 5 };
    cam.Zoom = 60.f;
    auto aim = [&cam](float yawDeg) {
        const float y = glm::radians(yawDeg);
        cam.Front = glm::normalize(glm::vec3(std::sin(y), -0.2f, -std::cos(y)));
    };
    auto frame = [&](RecordingScene& scene) {
        FrameParams fp{};
        fp.view = cam.GetViewMatrix();
        fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, 0.1f, 1000.0f);
        fp.viewportW = 64; fp.viewportH = 64;
        pass.execute(ctx, scene, cam, fp);
    };

    aim(0.f);
    { RecordingScene warm; frame(warm); }   // first frame renders all four

    // Rotating in place stales the FAR cascades first: a cascade's slice centre
    // swings by roughly its distance times the angle, while its movement margin
    // only grows with its radius. So a few degrees leaves cascades 0-1 valid and
    // sends 2-3 alone into a compacted batch -- exactly the shape that made the
    // bucket and the cascade disagree.
    bool sawDivergence = false;
    for (int step = 1; step <= 12 && !sawDivergence; ++step) {
        aim(step * 2.0f);
        RecordingScene scene;
        frame(scene);

        const auto snap = pass.getDebugSnapshot();
        ASSERT_EQ((int)scene.cascadeIndexAt.size(), snap.lastUpdatedCount)
            << "submitted " << scene.cascadeIndexAt.size() << " cascade(s) but the "
               "pass says it updated " << snap.lastUpdatedCount;

        for (size_t b = 0; b < scene.cascadeIndexAt.size(); ++b) {
            // lastUpdatedIdx[b] is the pass's own record of which cascade sits
            // in bucket b. The parameter has to agree with it, not with b.
            EXPECT_EQ(scene.cascadeIndexAt[b], snap.lastUpdatedIdx[b])
                << "bucket " << b << " on step " << step
                << " carries cascadeIndex " << scene.cascadeIndexAt[b]
                << " but the pass rendered cascade " << snap.lastUpdatedIdx[b]
                << " there -- a callee keying LOD off its loop counter would give "
                   "this cascade the wrong geometry";
            if (scene.cascadeIndexAt[b] != (int)b) sawDivergence = true;
        }
    }

    EXPECT_TRUE(sawDivergence)
        << "no compacted batch ever occurred, so this test could not tell a "
           "bucket-keyed rule from a cascade-keyed one; the update cadence must "
           "have changed";
}

// snapshot() -- and Renderer::getCSMSnapshot() behind it -- returned a
// default-constructed struct forever: snap_ was declared, returned, and never
// written, while the real cascade state went straight into ctx.csm through
// three copies of the same block. A caller reading the accessor saw
// enabled=false, cascades=0 and would reasonably conclude shadows were off.
TEST_F(GLFixture, CSMSnapshotAccessorReportsWhatThePassPublished) {
    PassContext ctx{};
    GLFixture::makeHDR(ctx);
    ctx.sunDir = glm::normalize(glm::vec3(-0.2f, -1.0f, -0.1f));

    ShadowCSMPass pass;
    pass.setup(ctx);
    pass.setNumCascades(3);
    pass.setBaseResolution(256);
    pass.setMaxShadowDistance(120.f);

    EXPECT_FALSE(pass.snapshot().enabled) << "nothing has executed yet";

    Camera cam; cam.Position = { 0, 2, 5 }; cam.Zoom = 60.f;
    cam.Front = glm::normalize(glm::vec3(0, -0.2f, -1));
    FrameParams fp{};
    fp.view = cam.GetViewMatrix();
    fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, 0.1f, 1000.0f);
    fp.viewportW = 64; fp.viewportH = 64;

    NullScene scene;
    pass.execute(ctx, scene, cam, fp);

    const CSMSnapshot& s = pass.snapshot();
    EXPECT_TRUE(s.enabled) << "the pass rendered cascades but reports CSM off";
    EXPECT_EQ(s.cascades, 3);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(s.depthTex[i], ctx.csm.depthTex[i]) << "cascade " << i;
        EXPECT_EQ(s.splitFar[i], ctx.csm.splitFar[i]) << "cascade " << i;
        EXPECT_EQ(s.resPer[i], ctx.csm.resPer[i]) << "cascade " << i;
        EXPECT_NE(s.depthTex[i], 0u) << "cascade " << i << " has no depth texture";
    }

    // Disabling must be published too, or a stale snapshot outlives the feature.
    pass.setEnabled(false);
    pass.execute(ctx, scene, cam, fp);
    EXPECT_FALSE(pass.snapshot().enabled) << "CSM was switched off; the accessor still says on";
}

// forceUpdate() is what a host calls when the WORLD changed in a way the
// dirty-caster flow cannot express -- above all a scene swap, which replaces
// the entire caster set: the departed casters have no Transform left to mark
// dirty, and the arrivals\' dirty flags are consumed by SceneLoader\'s own
// UpdateTransforms before the renderer ever sees them. Application::Run calls
// it on the swap frame, and if this primitive stops rebuilding every cascade
// the new scene silently renders against the old scene\'s depth maps.
TEST_F(GLFixture, ForceUpdateRebuildsEveryCascadeEvenWithNothingMoving) {
    PassContext ctx{};
    GLFixture::makeHDR(ctx);
    ctx.sunDir = glm::normalize(glm::vec3(-0.2f, -1.0f, -0.1f));

    ShadowCSMPass pass;
    pass.setup(ctx);
    pass.setNumCascades(4);
    pass.setBaseResolution(256);
    pass.setMaxShadowDistance(200.f);
    pass.setCascadeUpdateBudget(0);
    pass.setUpdatePolicy(ShadowCSMPass::UpdatePolicy::CameraOrSunMoved);

    Camera cam; cam.Position = { 0, 2, 5 }; cam.Zoom = 60.f;
    cam.Front = glm::normalize(glm::vec3(0, -0.2f, -1));
    FrameParams fp{};
    fp.view = cam.GetViewMatrix();
    fp.proj = glm::perspective(glm::radians(cam.Zoom), 1.0f, 0.1f, 1000.0f);
    fp.viewportW = 64; fp.viewportH = 64;

    NullScene scene;
    pass.execute(ctx, scene, cam, fp);                       // first frame: all four
    ASSERT_EQ(pass.getDebugSnapshot().lastUpdatedCount, 4);

    pass.execute(ctx, scene, cam, fp);                       // nothing moved
    ASSERT_EQ(pass.getDebugSnapshot().lastUpdatedCount, 0)
        << "the cascades did not settle, so this test cannot show a forced rebuild";

    pass.forceUpdate();                                      // <- the swap frame
    pass.execute(ctx, scene, cam, fp);
    EXPECT_EQ(pass.getDebugSnapshot().lastUpdatedCount, 4)
        << "forceUpdate rebuilt only " << pass.getDebugSnapshot().lastUpdatedCount
        << " of 4 cascades with the camera still -- a scene swap would keep "
           "rendering the departed scene\'s shadows";
}


// ============================================================================
// M3.2g: the orthographic camera through the real forward pass
// ============================================================================
//
// The renderer, the culling frustum and the pass share one projection. Under
// an orthographic camera a unit quad must cover exactly the pixels the ortho
// matrix predicts, and the SAME pixels when it is moved twenty units away --
// the signature a perspective projection cannot fake.

namespace {

std::string orthoModelFixturesDir() {
    namespace fs = std::filesystem;
    fs::path here = fs::current_path();
    for (int i = 0; i < 8; ++i) {
        const fs::path candidate = here / "tests" / "fixtures" / "models";
        if (fs::exists(candidate / "uv_quad.gltf")) return candidate.string();
        if (!here.has_parent_path() || here.parent_path() == here) break;
        here = here.parent_path();
    }
    return "tests/fixtures/models";
}

// Lit pixels (RGB sum above a floor) of the 64x64 HDR target, as a bitmap.
std::vector<bool> litMask(const PassContext& ctx) {
    std::vector<float> buf(64u * 64u * 4u);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ctx.hdrFBO);
    glReadPixels(0, 0, 64, 64, GL_RGBA, GL_FLOAT, buf.data());
    std::vector<bool> lit(64u * 64u);
    for (std::size_t i = 0; i < lit.size(); ++i)
        lit[i] = (buf[i * 4] + buf[i * 4 + 1] + buf[i * 4 + 2]) > 0.005f;
    return lit;
}

} // namespace

struct OrthoCamera : GLFixture {};

TEST_F(OrthoCamera, AUnitQuadCoversThePredictedPixels) {
    // uv_quad.gltf is a unit quad in the XZ plane facing +Y; a 90 degree turn
    // about X stands it up facing +Z, toward a camera on the +Z axis.
    auto quad = std::make_shared<Model>(orthoModelFixturesDir() + "/uv_quad.gltf");
    ASSERT_EQ(quad->Meshes().size(), 1u);
    Scene scene;
    Entity e = scene.createEntity();
    Transform t{};
    t.position = { 1.0f, 0.5f, 0.0f };
    t.rotation = { 90.f, 0.f, 0.f };
    t.dirty = true;
    e.addComponent<Transform>(t);
    e.addComponent<ModelComponent>(ModelComponent{ quad });
    e.addComponent<AABB>(generateAABB(*quad));
    scene.UpdateTransforms();

    Shader forward("Exported/Shaders/vertex.glsl", "Exported/Shaders/frag.glsl");
    ASSERT_TRUE(forward.isValid());
    PassContext ctx{};
    GLFixture::makeHDR(ctx);
    ctx.csm.enabled = false;
    ctx.csm.cascades = 0;
    ctx.sunDir = glm::normalize(glm::vec3(0.f, -0.3f, -1.f));

    // 8 px per unit: half-height 4 over 64 rows. The quad's edges land on
    // pixel boundaries, so there is no half-covered pixel to argue about.
    Camera cam;
    cam.Position = { 0.f, 0.f, 5.f };
    cam.Front = { 0.f, 0.f, -1.f };
    cam.Projection = CameraProjection::Orthographic;
    cam.OrthoHalfHeight = 4.0f;
    cam.NearClip = 0.1f;
    cam.FarClip = 100.f;
    FrameParams fp{};
    fp.view = cam.GetViewMatrix();
    fp.proj = cam.GetProjectionMatrix(1.0f);
    fp.viewportW = 64;
    fp.viewportH = 64;

    ForwardOpaquePass fwd(forward);
    fwd.setup(ctx);
    ASSERT_TRUE(fwd.execute(ctx, scene, cam, fp));
    EXPECT_EQ(scene.GetRenderStats().culled, 0u) << "the ortho frustum culled a quad in the middle of the view";

    // Predict the covered pixel rectangle from the ortho matrix itself.
    const glm::vec4 vp(0, 0, 64, 64);
    const glm::vec3 lo = glm::project(glm::vec3(0.5f, 0.0f, 0.0f), fp.view, fp.proj, vp);
    const glm::vec3 hi = glm::project(glm::vec3(1.5f, 1.0f, 0.0f), fp.view, fp.proj, vp);
    const int x0 = (int)std::lround(lo.x), x1 = (int)std::lround(hi.x);
    const int y0 = (int)std::lround(lo.y), y1 = (int)std::lround(hi.y);
    ASSERT_EQ(x1 - x0, 8) << "8 px per unit was the premise";
    ASSERT_EQ(y1 - y0, 8);

    const std::vector<bool> near = litMask(ctx);
    int inside = 0, outside = 0;
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const bool in = (x >= x0 && x < x1 && y >= y0 && y < y1);
            if (near[(std::size_t)y * 64 + x]) (in ? inside : outside)++;
        }
    EXPECT_EQ(inside, 64) << "the quad does not fill its predicted 8x8 rectangle";
    EXPECT_EQ(outside, 0) << "lit pixels outside the predicted rectangle: the drawn projection is not the predicted one";

    // Twenty units further away it covers exactly the same pixels.
    scene.registry.get<Transform>((entt::entity)e).position.z = -20.f;
    scene.registry.get<Transform>((entt::entity)e).dirty = true;
    scene.UpdateTransforms();
    ASSERT_TRUE(fwd.execute(ctx, scene, cam, fp));
    EXPECT_EQ(scene.GetRenderStats().culled, 0u);
    const std::vector<bool> far = litMask(ctx);
    EXPECT_EQ(near, far) << "an orthographic image must not shrink with distance";
}

TEST_F(OrthoCamera, PrefabInstantiatedModelHasBoundsAndDrawsInOpenGL) {
    // EV2.5: PrefabSystem::Instantiate must generate AABB bounds for every
    // loaded ModelComponent so the OpenGL ForwardOpaquePass actually draws it
    // without callers manually emplacing AABB afterwards.
    const std::string prefabPath =
        (std::filesystem::temp_directory_path() / "cse_test_gl_quad_ev25.prefab").string();

    AssetManager assets;
    const std::string quadPath = orthoModelFixturesDir() + "/uv_quad.gltf";
    auto quad = assets.GetModel(quadPath);
    ASSERT_TRUE(quad && quad->Meshes().size() == 1u);
    const AABB expectedBounds = generateAABB(*quad);

    {
        Scene author;
        Entity e = author.createEntity();
        e.addComponent<Name>().value = "QuadPrefab";
        Transform t{};
        t.rotation = { 90.f, 0.f, 0.f };
        t.dirty = true;
        e.addComponent<Transform>(t);
        e.addComponent<ModelComponent>(ModelComponent{ quad });
        ASSERT_TRUE(PrefabSystem::Save(
            PrefabSystem::CaptureFromEntity(author.registry, e), prefabPath));
    }

    Scene runtime;
    const glm::vec3 spawnPos{ 1.0f, 0.5f, 0.0f };
    const entt::entity inst = PrefabSystem::Instantiate(runtime, &assets, prefabPath, &spawnPos);
    ASSERT_TRUE(inst != entt::null);
    ASSERT_TRUE(runtime.registry.all_of<ModelComponent>(inst));
    ASSERT_TRUE(runtime.registry.get<ModelComponent>(inst).model != nullptr);
    ASSERT_TRUE(runtime.registry.all_of<AABB>(inst))
        << "PrefabSystem::Instantiate did not generate AABB bounds for instantiated model";
    const AABB& gotBounds = runtime.registry.get<AABB>(inst);
    EXPECT_NEAR(gotBounds.center.x, expectedBounds.center.x, 1e-4f);
    EXPECT_NEAR(gotBounds.center.y, expectedBounds.center.y, 1e-4f);
    EXPECT_NEAR(gotBounds.center.z, expectedBounds.center.z, 1e-4f);
    EXPECT_NEAR(gotBounds.extents.x, expectedBounds.extents.x, 1e-4f);
    EXPECT_NEAR(gotBounds.extents.y, expectedBounds.extents.y, 1e-4f);
    EXPECT_NEAR(gotBounds.extents.z, expectedBounds.extents.z, 1e-4f);

    Shader forward("Exported/Shaders/vertex.glsl", "Exported/Shaders/frag.glsl");
    ASSERT_TRUE(forward.isValid());
    PassContext ctx{};
    GLFixture::makeHDR(ctx);
    ctx.csm.enabled = false;
    ctx.csm.cascades = 0;
    ctx.sunDir = glm::normalize(glm::vec3(0.f, -0.3f, -1.f));

    Camera cam;
    cam.Position = { 0.f, 0.f, 5.f };
    cam.Front = { 0.f, 0.f, -1.f };
    cam.Projection = CameraProjection::Orthographic;
    cam.OrthoHalfHeight = 4.0f;
    cam.NearClip = 0.1f;
    cam.FarClip = 100.f;
    FrameParams fp{};
    fp.view = cam.GetViewMatrix();
    fp.proj = cam.GetProjectionMatrix(1.0f);
    fp.viewportW = 64;
    fp.viewportH = 64;

    ForwardOpaquePass fwd(forward);
    fwd.setup(ctx);
    ASSERT_TRUE(fwd.execute(ctx, runtime, cam, fp));
    EXPECT_EQ(runtime.GetRenderStats().culled, 0u);

    const std::vector<bool> mask = litMask(ctx);
    const int litCount = static_cast<int>(std::count(mask.begin(), mask.end(), true));
    EXPECT_EQ(litCount, 64)
        << "Instantiated prefab model failed to draw its 8x8 quad in OpenGL ForwardOpaquePass";

    // RevertNode must also keep AABB intact on the reverted model entity.
    runtime.registry.remove<AABB>(inst);
    PrefabAsset loaded;
    ASSERT_TRUE(PrefabSystem::Load(prefabPath, loaded));
    ASSERT_TRUE(PrefabSystem::RevertNode(runtime.registry, &assets, inst, loaded, /*preserveRootPosition=*/true));
    EXPECT_TRUE(runtime.registry.all_of<AABB>(inst))
        << "PrefabSystem::RevertNode did not regenerate AABB bounds for model";

    std::error_code ec;
    std::filesystem::remove(prefabPath, ec);
}
