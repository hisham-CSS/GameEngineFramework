// EV2.1: Hardware-accelerated in-game UI and IGameMode rendering on the Vulkan path.
//
// Reads RGBA8 pixels back directly from Vulkan textures (zero OpenGL context
// created anywhere in this binary!) to prove:
//   1. UIDocument / UIWorld (rounded bordered panels, solid buttons, TrueType
//      text glyphs, and nested scissor clipping) composites over a live 3D
//      Vulkan ray-traced scene without corrupting pixels outside the UI.
//   2. IGameMode::Draw (switching BeginScreen -> BeginWorld (+Y up) ->
//      BeginScreen HUD + text, matching UntitledFighterMode::Draw) draws
//      upright into a Vulkan target texture.
//   3. UITextureCache uploads background images onto Vulkan RHI and paints
//      them cleanly via UIDocument::Draw.
#include <gtest/gtest.h>
#include <Engine.h>

#include "../Engine/src/ui/UIAssetPath.h"
#include "../Engine/src/ui/UIElement.h"
#include "../Engine/src/ui/UIStyle.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace MyCoreEngine;

namespace {

    std::unique_ptr<IRHIBackend> createVulkanBackendOrSkip(bool requireRayQuery) {
        RegisterBuiltinRHIBackends();
        if (!ShaderCompiler::IsAvailable()) {
            return nullptr;
        }
        const auto backends = RegisteredRHIBackends();
        if (std::find(backends.begin(), backends.end(), "Vulkan") == backends.end()) {
            return nullptr;
        }
        auto vk = CreateRHIBackend("Vulkan");
        if (!vk || !vk->Initialize()) {
            if (vk) vk->Shutdown();
            return nullptr;
        }
        if (requireRayQuery && !vk->Capabilities().supportsRayQuery) {
            vk->Shutdown();
            return nullptr;
        }
        return vk;
    }

    std::filesystem::path repoShader(const char* name) {
        return std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / name;
    }

    std::filesystem::path repoFont(const char* name) {
        return std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Fonts" / name;
    }

    struct Rgba { uint8_t r, g, b, a; };

    Rgba pixelAt(const std::vector<uint8_t>& buf, uint32_t w, uint32_t x, uint32_t yTop) {
        const size_t idx = (static_cast<size_t>(yTop) * w + x) * 4u;
        return { buf[idx], buf[idx + 1], buf[idx + 2], buf[idx + 3] };
    }

    // Minimal 24-bit uncompressed BMP writer (stb_image reads it cleanly with zero deps).
    bool writeSolidBmp(const std::filesystem::path& path, uint32_t w, uint32_t h,
                       uint8_t r, uint8_t g, uint8_t b) {
        const uint32_t rowStride = ((w * 3u) + 3u) & ~3u;
        const uint32_t imgBytes  = rowStride * h;
        const uint32_t fileBytes = 54u + imgBytes;
        std::vector<uint8_t> data(fileBytes, 0);
        data[0] = 'B'; data[1] = 'M';
        auto put32 = [&](size_t off, uint32_t v) {
            data[off + 0] = uint8_t(v & 0xFFu);
            data[off + 1] = uint8_t((v >> 8) & 0xFFu);
            data[off + 2] = uint8_t((v >> 16) & 0xFFu);
            data[off + 3] = uint8_t((v >> 24) & 0xFFu);
        };
        auto put16 = [&](size_t off, uint16_t v) {
            data[off + 0] = uint8_t(v & 0xFFu);
            data[off + 1] = uint8_t((v >> 8) & 0xFFu);
        };
        put32(2, fileBytes);
        put32(10, 54u);
        put32(14, 40u);
        put32(18, w);
        put32(22, h);
        put16(26, 1u);
        put16(28, 24u);
        put32(34, imgBytes);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const size_t off = 54u + size_t(y) * rowStride + size_t(x) * 3u;
                data[off + 0] = b;
                data[off + 1] = g;
                data[off + 2] = r;
            }
        }
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        return out.good();
    }

    // Minimal IGameMode matching UntitledFighterMode::Draw's exact multi-flush
    // structure: BeginScreen backdrop -> End -> BeginWorld (+Y up) -> End ->
    // BeginScreen HUD + text.
    class ProbeFighterLikeMode final : public IGameMode {
    public:
        const char* DisplayName() const override { return "Vulkan Probe Mode"; }
        bool OwnsScreen() const override { return true; }

        bool Enter(const GameModeContext& ctx, std::string&) override {
            ctx_ = ctx;
            return true;
        }
        void Exit() override { ctx_ = {}; }

        void Draw(Renderer2D& r2d, int w, int h, float) override {
            // 1. Screen-space dark navy backdrop
            r2d.DrawQuad({ 0.f, 0.f }, { float(w), float(h) },
                         { 0.05f, 0.08f, 0.16f, 1.0f }, 0);
            r2d.End();

            // 2. World-space pass (+Y up): green box above origin (y = +20..+60),
            //    blue box below origin (y = -60..-20).
            Camera2D cam{};
            cam.position = { 0.f, 0.f };
            cam.zoom = 1.0f;
            r2d.BeginWorld(cam, w, h);
            r2d.DrawQuad({ -30.f,  20.f }, { 60.f, 40.f }, { 0.1f, 0.9f, 0.2f, 1.0f }, 0);
            r2d.DrawQuad({ -30.f, -60.f }, { 60.f, 40.f }, { 0.1f, 0.2f, 0.95f, 1.0f }, 0);
            r2d.End();

            // 3. Screen-space HUD pass at the TOP of the screen: red bar + white text
            r2d.BeginScreen(w, h);
            r2d.DrawQuad({ 8.f, 8.f }, { 160.f, 36.f }, { 0.85f, 0.10f, 0.10f, 1.0f }, 1);
            if (ctx_.font && ctx_.font->IsValid()) {
                r2d.DrawText(*ctx_.font, "FIGHT", { 16.f, 12.f },
                             { 1.f, 1.f, 1.f, 1.f }, 2, 0.55f);
            }
        }

    private:
        GameModeContext ctx_{};
    };

} // namespace

TEST(VulkanUI, RendersInGameUiDocumentTextRoundedBoxAndClippingToVulkanPixels) {
    auto vk = createVulkanBackendOrSkip(/*requireRayQuery=*/true);
    if (!vk) GTEST_SKIP() << "Vulkan 1.3 RayQuery GPU + Slang required";

    constexpr uint32_t kW = 256;
    constexpr uint32_t kH = 192;

    VulkanRayTracingRenderer rt;
    ASSERT_TRUE(rt.Initialize(vk.get(),
                              repoShader("rt_scene_v2.slang").string(),
                              repoShader("rt_temporal_denoise.slang").string())) << rt.LastError();

    // Render a real 3D Vulkan RT scene first (ground + cube) to capture the bare 3D pixels.
    Scene scene;
    {
        auto& reg = scene.registry;
        const entt::entity g = reg.create();
        Transform gxf; gxf.position = { 0.f, -0.5f, 0.f }; gxf.scale = { 20.f, 1.f, 20.f };
        reg.emplace<Transform>(g, gxf);
        const entt::entity c = reg.create();
        Transform cxf; cxf.position = { 0.f, 0.8f, 0.f }; cxf.scale = { 1.4f, 1.4f, 1.4f };
        reg.emplace<Transform>(c, cxf);
    }
    RTCameraParams cam;
    cam.position = { 0.f, 2.5f, -5.f };
    cam.forward  = glm::normalize(glm::vec3(0.f, -0.25f, 1.f));
    cam.right    = glm::normalize(glm::cross(cam.forward, glm::vec3(0.f, 1.f, 0.f)));
    cam.up       = glm::cross(cam.right, cam.forward);

    std::vector<uint8_t> sceneOnly;
    ASSERT_TRUE(rt.RenderScene(scene, cam, kW, kH, 0.0f, sceneOnly)) << rt.LastError();
    ASSERT_EQ(sceneOnly.size(), size_t(kW) * kH * 4u);

    // Initialize RHI Renderer2D + RHI Font (zero OpenGL!).
    Renderer2D r2d;
    ASSERT_TRUE(r2d.InitRHI(vk.get(), repoShader("sprite2d_vk.slang").string()));
    EXPECT_TRUE(r2d.IsRHIMode());
    EXPECT_TRUE(r2d.supportsRoundedBoxes());

    Font font;
    ASSERT_TRUE(font.LoadFromFileRHI(vk.get(), repoFont("Roboto.ttf").string(), kUIFontAtlasPixels));
    ASSERT_TRUE(font.IsValid());

    // Author a real UIDocument with:
    //  - top-left rounded bordered panel (16..156, 12..88) with red fill, bright green border, white text "PLAY"
    //  - clipped container (16..76, 108..148) with overflow=hidden and an oversized yellow child (width=140)
    //    so pixels at x=40 must be yellow while pixels at x=110 (outside clip) stay 3D scene!
    using namespace MyCoreEngine::ui;
    UIDocument doc;
    doc.root().style().direction = FlexDirection::Column;

    UIElement& panel = *doc.root().AddChild("panel");
    panel.style().position = PositionType::Absolute;
    panel.style().inset.left = 16.f;
    panel.style().inset.top = 12.f;
    panel.style().width = StyleLength::Px(140.f);
    panel.style().height = StyleLength::Px(76.f);
    panel.style().backgroundColor = { 0.85f, 0.08f, 0.08f, 1.0f };
    panel.style().borderWidth = 4.f;
    panel.style().borderColor = { 0.05f, 0.95f, 0.15f, 1.0f };
    panel.style().borderRadius = 10.f;
    panel.style().padding = { 14.f, 12.f, 14.f, 12.f };

    UIElement& label = *panel.AddChild("label");
    label.setText("PLAY");
    label.style().textColor = { 1.0f, 1.0f, 1.0f, 1.0f };
    label.style().fontScale = 0.70f;

    UIElement& clipBox = *doc.root().AddChild("clipBox");
    clipBox.style().position = PositionType::Absolute;
    clipBox.style().inset.left = 16.f;
    clipBox.style().inset.top = 108.f;
    clipBox.style().width = StyleLength::Px(60.f);
    clipBox.style().height = StyleLength::Px(40.f);
    clipBox.style().overflowX = Overflow::Hidden;
    clipBox.style().overflowY = Overflow::Hidden;

    UIElement& wideChild = *clipBox.AddChild("wideChild");
    wideChild.style().width = StyleLength::Px(140.f);
    wideChild.style().height = StyleLength::Px(40.f);
    wideChild.style().backgroundColor = { 0.95f, 0.90f, 0.05f, 1.0f };

    doc.Layout(float(kW), float(kH), &font);

    // Composite UIDocument directly onto VulkanRayTracingRenderer::OutputTexture()!
    r2d.SetRHITarget(rt.OutputTexture(), /*clearOnFirstFlush=*/false);
    r2d.BeginScreen(int(kW), int(kH));
    doc.Draw(r2d, &font, 0, nullptr);
    r2d.End();

    std::vector<uint8_t> composited;
    ASSERT_TRUE(vk->ReadbackTextureRGBA8(rt.OutputTexture(), kW, kH, composited));
    ASSERT_EQ(composited.size(), sceneOnly.size());

    // 1. Inside the rounded panel (near right interior, away from text): red fill
    const Rgba panelInterior = pixelAt(composited, kW, 138, 65);
    EXPECT_GT(panelInterior.r, 180) << "Red UI panel did not reach Vulkan output";
    EXPECT_LT(panelInterior.g, 60);
    EXPECT_LT(panelInterior.b, 60);

    // 2. Along the top border of the panel (x=86, y=13): bright green border
    const Rgba panelBorder = pixelAt(composited, kW, 86, 13);
    EXPECT_GT(panelBorder.g, 180) << "Rounded-box green border did not render on Vulkan";
    EXPECT_LT(panelBorder.r, 80);

    // 3. Inside the text region (x=24..140, y=20..72): white glyph pixels painted over red fill!
    uint32_t brightGlyphPixels = 0;
    for (uint32_t y = 20; y < 72; ++y) {
        for (uint32_t x = 24; x < 140; ++x) {
            const Rgba p = pixelAt(composited, kW, x, y);
            if (p.r > 200 && p.g > 180 && p.b > 180) ++brightGlyphPixels;
        }
    }
    EXPECT_GT(brightGlyphPixels, 40u) << "Font glyphs did not render over panel on Vulkan";

    // 4. Inside clipBox (x=40, y=128): yellow child painted
    const Rgba insideClip = pixelAt(composited, kW, 40, 128);
    EXPECT_GT(insideClip.r, 200);
    EXPECT_GT(insideClip.g, 190);
    EXPECT_LT(insideClip.b, 50);

    // 5. Just outside clipBox (x=110, y=128): scissor prevented yellow bleed; matches 3D RT scene!
    const Rgba outsideClip      = pixelAt(composited, kW, 110, 128);
    const Rgba outsideClipScene = pixelAt(sceneOnly, kW, 110, 128);
    EXPECT_NEAR(int(outsideClip.r), int(outsideClipScene.r), 2) << "Clipped UI bled past scissor rect";
    EXPECT_NEAR(int(outsideClip.g), int(outsideClipScene.g), 2);
    EXPECT_NEAR(int(outsideClip.b), int(outsideClipScene.b), 2);

    // 6. Far bottom-right corner outside all UI: untouched 3D Vulkan RT scene pixel!
    const Rgba cornerComp  = pixelAt(composited, kW, kW - 10, kH - 10);
    const Rgba cornerScene = pixelAt(sceneOnly, kW, kW - 10, kH - 10);
    EXPECT_NEAR(int(cornerComp.r), int(cornerScene.r), 2);
    EXPECT_NEAR(int(cornerComp.g), int(cornerScene.g), 2);
    EXPECT_NEAR(int(cornerComp.b), int(cornerScene.b), 2);

    // Clean teardown -> zero live Vulkan resources leaked!
    font.Release();
    r2d.Shutdown();
    rt.Shutdown();
    EXPECT_EQ(vk->LiveResourceCount(), 0u);
    vk->Shutdown();
}

TEST(VulkanUI, GameModeDrawsWorldAndHudOverVulkanTarget) {
    auto vk = createVulkanBackendOrSkip(/*requireRayQuery=*/false);
    if (!vk) GTEST_SKIP() << "Vulkan 1.3 GPU + Slang required";

    constexpr uint32_t kW = 256;
    constexpr uint32_t kH = 192;

    RHITextureDesc td;
    td.width = kW;
    td.height = kH;
    td.format = TextureFormat::RGBA8_UNORM;
    td.storage = true;
    td.renderTarget = true;
    td.debugName = "TestVulkanGameModeTarget";
    const RHITextureHandle target = vk->CreateTexture(td);
    ASSERT_TRUE(target.IsValid());

    Renderer2D r2d;
    ASSERT_TRUE(r2d.InitRHI(vk.get(), repoShader("sprite2d_vk.slang").string()));

    Font font;
    ASSERT_TRUE(font.LoadFromFileRHI(vk.get(), repoFont("Roboto.ttf").string(), kUIFontAtlasPixels));
    ASSERT_TRUE(font.IsValid());

    GameModeRegistry modes;
    modes.Add(std::make_unique<ProbeFighterLikeMode>());
    GameModeContext ctx;
    ctx.font = &font;
    std::string err;
    ASSERT_TRUE(modes.Enter(0, ctx, err)) << err;
    ASSERT_TRUE(modes.activeOwnsScreen());

    r2d.SetRHITarget(target, /*clearOnFirstFlush=*/true, { 0.f, 0.f, 0.f, 1.f });
    r2d.BeginScreen(int(kW), int(kH));
    modes.active()->Draw(r2d, int(kW), int(kH), 1.0f / 60.0f);
    r2d.End();

    std::vector<uint8_t> pixels;
    ASSERT_TRUE(vk->ReadbackTextureRGBA8(target, kW, kH, pixels));
    ASSERT_EQ(pixels.size(), size_t(kW) * kH * 4u);

    // 1. Backdrop pixel at bottom-right (away from boxes & HUD): dark navy
    const Rgba bg = pixelAt(pixels, kW, kW - 12, kH - 12);
    EXPECT_LT(bg.r, 35);
    EXPECT_LT(bg.g, 40);
    EXPECT_GT(bg.b, 25);

    // 2. BeginWorld (+Y up): green box at y=+20..+60 MUST land in the UPPER half (yTop = 96 - 40 = 56)
    const Rgba upperWorld = pixelAt(pixels, kW, kW / 2, kH / 2 - 40);
    EXPECT_GT(upperWorld.g, 190) << "BeginWorld +Y box did not render in upper half (Y-flip check)";
    EXPECT_LT(upperWorld.r, 60);

    // 3. BeginWorld (-Y down): blue box at y=-60..-20 MUST land in the LOWER half (yTop = 96 + 40 = 136)
    const Rgba lowerWorld = pixelAt(pixels, kW, kW / 2, kH / 2 + 40);
    EXPECT_GT(lowerWorld.b, 190) << "BeginWorld -Y box did not render in lower half (Y-flip check)";
    EXPECT_LT(lowerWorld.g, 80);

    // 4. BeginScreen HUD bar at top-left (x=150, y=24): red bar
    const Rgba hudBar = pixelAt(pixels, kW, 150, 24);
    EXPECT_GT(hudBar.r, 180) << "Screen-space HUD bar did not render at top";
    EXPECT_LT(hudBar.g, 50);

    // 5. Text "FIGHT" inside HUD bar (x=14..140, y=10..42): bright white glyph pixels
    uint32_t hudGlyphPixels = 0;
    for (uint32_t y = 10; y < 42; ++y) {
        for (uint32_t x = 14; x < 140; ++x) {
            const Rgba p = pixelAt(pixels, kW, x, y);
            if (p.r > 200 && p.g > 180 && p.b > 180) ++hudGlyphPixels;
        }
    }
    EXPECT_GT(hudGlyphPixels, 30u) << "Game mode HUD text did not render on Vulkan";

    modes.Leave();
    font.Release();
    r2d.Shutdown();
    vk->DestroyTexture(target);
    EXPECT_EQ(vk->LiveResourceCount(), 0u);
    vk->Shutdown();
}

TEST(VulkanUI, BackgroundImageTextureCacheDrawsOnVulkan) {
    auto vk = createVulkanBackendOrSkip(/*requireRayQuery=*/false);
    if (!vk) GTEST_SKIP() << "Vulkan 1.3 GPU + Slang required";

    constexpr uint32_t kW = 128;
    constexpr uint32_t kH = 128;

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path bmpPath =
        std::filesystem::temp_directory_path() / ("cse_vk_ui_bg_" + std::to_string(stamp) + ".bmp");
    ASSERT_TRUE(writeSolidBmp(bmpPath, 8, 8, 25, 220, 240)); // bright cyan

    RHITextureDesc td;
    td.width = kW;
    td.height = kH;
    td.format = TextureFormat::RGBA8_UNORM;
    td.storage = true;
    td.renderTarget = true;
    td.debugName = "TestVulkanUiBgImageTarget";
    const RHITextureHandle target = vk->CreateTexture(td);
    ASSERT_TRUE(target.IsValid());

    Renderer2D r2d;
    ASSERT_TRUE(r2d.InitRHI(vk.get(), repoShader("sprite2d_vk.slang").string()));

    ui::UITextureCache texCache;
    texCache.SetRHIBackend(vk.get());

    const int pathId = ui::InternAssetPath(bmpPath.string());
    ui::UIDocument doc;
    ui::UIElement& card = *doc.root().AddChild("card");
    card.style().position = ui::PositionType::Absolute;
    card.style().inset.left = 20.f;
    card.style().inset.top = 20.f;
    card.style().width = ui::StyleLength::Px(64.f);
    card.style().height = ui::StyleLength::Px(64.f);
    card.style().backgroundImage = pathId;
    doc.Layout(float(kW), float(kH));

    r2d.SetRHITarget(target, /*clearOnFirstFlush=*/true, { 0.f, 0.f, 0.f, 1.f });
    r2d.BeginScreen(int(kW), int(kH));
    doc.Draw(r2d, nullptr, 0, &texCache);
    r2d.End();

    std::vector<uint8_t> pixels;
    ASSERT_TRUE(vk->ReadbackTextureRGBA8(target, kW, kH, pixels));
    const Rgba inside = pixelAt(pixels, kW, 52, 52);
    EXPECT_LT(inside.r, 50) << "Background image did not paint cyan on Vulkan";
    EXPECT_GT(inside.g, 190);
    EXPECT_GT(inside.b, 210);

    texCache.Clear();
    r2d.Shutdown();
    vk->DestroyTexture(target);
    EXPECT_EQ(vk->LiveResourceCount(), 0u);
    vk->Shutdown();

    std::error_code ec;
    std::filesystem::remove(bmpPath, ec);
}
