# API: UI and 2D

Verified: 2026-12-21 @ 5a3a55d

Reference for `Renderer2D`, `Font`, every type in `Engine/src/ui/`, and the markup and stylesheet
languages as the parsers accept them. For how the parts fit together read
[UI-Toolkit](UI-Toolkit.md). For tutorials read [the UI manual](../manual/ui.md).

Types on this page are in namespace `MyCoreEngine::ui` unless the section says otherwise.
Everything here is main-thread only. Entries marked **GL** need a current OpenGL context.

**Contents**

- [Drawing](#renderer2d): [Renderer2D](#renderer2d), [Font](#font), [UIPass](#uipass)
- [Hosting](#uiworld): [UIWorld](#uiworld), [UIDocumentComponent](#uidocumentcomponent),
  [UIAssetDocument](#uiassetdocument)
- [Tree](#uidocument): [UIDocument](#uidocument), [UIElement](#uielement), [Style](#style),
  [Events](#events-and-input-snapshots), [Text editing](#uitextedit), [Sliders](#uisliderstate)
- [Languages](#markup-reference): [Markup](#markup-reference), [Stylesheet](#stylesheet-reference)
- [Data](#uivalue): [UIValue](#uivalue), [UIDataSource](#uidatasource), [Converters](#converters),
  [Binding](#binding-internals)
- [Navigation](#navigation), [Repeats](#repeat-pools), [Tabs](#tabs), [Scaling](#scaling),
  [Textures](#textures-and-asset-paths), [Sample content](#sample-content)

## Renderer2D

Batched 2D quads, sprites, boxes and text. It knows nothing about UI. Namespace `MyCoreEngine`.
Supports both OpenGL (`Init`) and Vulkan/RHI (`InitRHI`).

**Header:** `Engine/src/render2d/Renderer2D.h`

| Member | What it does |
|---|---|
| `bool Init()` | Compiles GL shaders from `Exported/Shaders/` (relative to the working directory) and creates GL buffers. False if the sprite shader fails. A missing box shader is not a failure |
| `bool InitRHI(IRHIBackend* rhi, const std::string& slangPath = "Exported/Shaders/sprite2d_vk.slang")` | Compiles `sprite2d_vk.slang` to SPIR-V and allocates a 1x1 white RHI texture without an OpenGL context. Caller retains ownership of `rhi`, which must outlive `Shutdown()` |
| `void SetRHITarget(RHITextureHandle target, bool clearOnFirstFlush = false, const glm::vec4& clearColor = ...)` | Selects the Vulkan/RHI render-target texture for subsequent `Begin*..End` frames; optional one-shot clear on the first flush preserves multi-pass modes (`BeginScreen -> BeginWorld -> BeginScreen`) |
| `void Shutdown()` | Deletes the GL or RHI objects |
| `bool IsReady() const` | True after a successful `Init` or `InitRHI` |
| `bool IsRHIMode() const` | True when initialized via `InitRHI` |
| `void BeginScreen(int widthPx, int heightPx)` | Starts a frame in pixels: origin top-left, +y down. Saves GL state |
| `void BeginWorld(const Camera2D& cam, int viewportW, int viewportH)` | Starts a frame in world units: camera at the centre, +y up |
| `void End()` | Sorts by layer then submission order, batches, draws, restores the saved state |
| `void DrawQuad(pos, size, color, int layer = 0)` | Solid rectangle |
| `void DrawSprite(pos, size, unsigned texture, region, tint, int layer)` | Textured rectangle |
| `void DrawSpriteRotated(pos, size, float rotationDeg, origin, texture, region, tint, layer)` | Same, rotated about `origin` |
| `void DrawText(const Font& font, const std::string& utf8, pos, color, int layer, float scale)` | Text. `pos` is the top-left of the text box, not the baseline |
| `void DrawBox(pos, size, fill, const BoxStyle& box, texture, region, int layer)` | Rounded, bordered or gradient rectangle. Falls back to a plain quad without the box shader |
| `bool supportsRoundedBoxes() const` | Whether the box shader loaded |
| `void PushClipRect(posPx, sizePx)` | Scissor rectangle. Nested rects intersect |
| `void PopClipRect()` | Ends the innermost clip |
| `const Stats& stats() const` | Counters for the current or last frame |
| `unsigned whiteTexture() const` | A 1x1 white texture |

`End` restores blend enable and function, depth test, depth mask, culling, scissor, and viewport. It
does not restore the bound program, vertex array, textures or active texture unit.

| Type or field | Meaning |
|---|---|
| `Camera2D::position` | World point at the centre of the view |
| `Camera2D::zoom` | Default 1. Greater than 1 magnifies. Must stay above 0 |
| `Camera2D::rotationDeg` | Default 0 |
| `TexRegion::uvMin`, `TexRegion::uvMax` | Sub-rectangle of a texture. Default is all of it |
| `BoxStyle::radiusPx` | Corner radius, default 0 |
| `BoxStyle::borderPx`, `BoxStyle::borderColor` | Border width, default 0, and its colour, drawn over the fill |
| `BoxStyle::fillTo` | Second gradient colour |
| `BoxStyle::gradient` | A `BoxGradient`, default `None` |
| `BoxGradient` | `None`, `Vertical`, `Horizontal` |
| `Stats::drawCalls`, `Stats::quads`, `Stats::flushes` | Per-frame counters. `drawCalls` equals `flushes` |
| `CoverRegion(boxPx, imagePx)` | Free function. The centred crop that fills a box without distortion |

```cpp
renderer().SetUIDraw([&](Renderer2D& r2d, int w, int h, float dt) {
    // UIPass has already called BeginScreen(w, h) and will call End().
    r2d.DrawQuad({ 20.0f, 20.0f }, { 200.0f, 12.0f }, { 0.1f, 0.1f, 0.1f, 1.0f });
    r2d.DrawQuad({ 20.0f, 20.0f }, { 200.0f * hp, 12.0f }, { 0.8f, 0.2f, 0.2f, 1.0f }, 1);
    r2d.DrawText(font, "HP", { 20.0f, 36.0f }, glm::vec4(1.0f), 1, kUIFontBaseScale);
});
```

## Font

A glyph atlas baked from a TTF file with stb_truetype. Namespace `MyCoreEngine`. Loading and release
need either a current **GL** context (`LoadFromFile`) or an initialized **RHI** backend (`LoadFromFileRHI`);
measuring does not.

**Header:** `Engine/src/render2d/Font.h`

| Member | What it does |
|---|---|
| `bool LoadFromFile(const std::string& ttfPath, float pixelHeight)` | Bakes codepoints 32 to 126 into a swizzled R8 GL texture. Tries atlas sizes 512 to 4096. False on failure |
| `bool LoadFromFileRHI(IRHIBackend* rhi, const std::string& ttfPath, float pixelHeight)` | Same TrueType bake, uploaded as an RGBA8 `(1,1,1,coverage)` texture on `rhi` without OpenGL. `rhi` must outlive `Release()` |
| `void Release()` | Deletes the atlas texture |
| `bool IsValid() const` | True once baked |
| `const Glyph* FindGlyph(std::uint32_t codepoint) const` | Null for a codepoint that was not baked. Such characters are skipped when drawing and measuring |
| `glm::vec2 Measure(const std::string& utf8, float scale = 1.0f) const` | Size in pixels, honouring newlines |
| `void WrapLines(utf8, const WrapOptions& opt, std::vector<Line>& out) const` | Breaks at spaces, newlines and optional soft hyphens |
| `glm::vec2 MeasureWrapped(utf8, const WrapOptions& opt) const` | Size after wrapping |
| `ascent()`, `descent()`, `lineHeight()`, `bakedPixelHeight()` | Metrics at scale 1 |
| `atlasTexture()`, `atlasWidth()`, `atlasHeight()` | The atlas |
| `static std::vector<std::uint32_t> DecodeUTF8(const std::string& s)` | Bad bytes become U+FFFD |
| `static void AppendUTF8(std::string& out, std::uint32_t codepoint)` | Encodes one codepoint. Use it in a char callback |

`WrapLines` and `MeasureWrapped` also have overloads taking a width and scale instead of options.

| Type, field or constant | Meaning |
|---|---|
| `kUIFontAtlasPixels` | 48. The bake height both hosts use |
| `kUIFontBodyPixels` | 18 |
| `kUIFontBaseScale` | 18 / 48 = 0.375, ordinary text |
| `Line::begin`, `Line::end` | Byte range of one wrapped line |
| `Line::width`, `Line::hyphen` | Width in pixels; whether a hyphen is drawn at the break |
| `WrapFit` | `Greedy` or `Balanced` |
| `WrapOptions::maxWidthPx` | 0 or less means no limit |
| `WrapOptions::scale`, `WrapOptions::softHyphens`, `WrapOptions::fit` | 1, false, `Greedy` |
| `Glyph::uvMin`, `Glyph::uvMax`, `Glyph::size`, `Glyph::offset`, `Glyph::advance` | One baked glyph |

## UIPass

The render pass that runs the host's draw callback. Always the last pass of the OpenGL renderer.
`UIPass` is in the global namespace. **GL**

**Header:** `Engine/src/render/passes/UIPass.h`

| Symbol | What it does |
|---|---|
| `UIDrawFn` | `std::function<void(Renderer2D&, int widthPx, int heightPx, float dt)>`, in `MyCoreEngine` |
| `UIPass(Renderer2D* r2d, const UIDrawFn* draw)` | Borrows both pointers from `Renderer` |
| `void setup(PassContext&)` | Calls `Renderer2D::Init` once. Logs and stays inactive on failure |
| `bool execute(PassContext&, Scene&, Camera&, const FrameParams&)` | Binds the frame's output framebuffer and wraps the callback in `BeginScreen` and `End`. False when there was nothing to do |

Install the callback with `Renderer::SetUIDraw`, described in [API-Rendering](API-Rendering.md). It
never runs under native Vulkan; see
[Where the UI does and does not draw](UI-Toolkit.md#where-the-ui-does-and-does-not-draw).

## UIWorld

Drives every `UIDocumentComponent` in a registry. Namespace `MyCoreEngine`.

**Header:** `Engine/src/ui/UIWorld.h`

| Member | What it does |
|---|---|
| `void SetFont(const Font* f)` | Borrowed. Null draws boxes without text |
| `void SetTextureCache(ui::UITextureCache* c)` | Borrowed. Null means images do not paint |
| `ui::UIDataSource& shared()` | The source every document sees as `scene` |
| `static const char* sharedSourceName()` | Returns `"scene"` |
| `ui::UIConverterTable& converters()` | Copied into each document when it loads, so register first |
| `void SetPointer(const ui::UIPointerState& p)` | This frame's pointer, in surface pixels |
| `void SetKeyboard(const ui::UIKeyboardState& k)` | This frame's keys and text. Cleared by `Update` |
| `void SetNav(const ui::UINavState& n)` | This frame's navigation intents. Cleared by `Update` |
| `void SetClipboardHandlers(write, read)` | Copied into each document when it loads |
| `void Update(entt::registry& reg, int widthPx, int heightPx, float dt)` | Reconciles documents, routes input, lays out |
| `void Draw(Renderer2D& r2d) const` | Paints in sort order, 64 layers apart. **GL** |
| `void Clear()` | Drops every document. Neither host calls it: `Update` already drops documents whose entity or component is gone |
| `ui::UIAssetDocument* document(entt::entity e)` | Null when the entity has no live document |
| `std::size_t liveCount() const` | Number of tracked entities |
| `bool wantsKeyboard() const` | True when a document has focus. Use it to mute gameplay keys |
| `bool wantsTextInput() const` | True when a text field has focus |
| `bool backWentUnhandled() const` | Back was pressed this frame and nothing consumed it |
| `ui::UINavDevice inputDevice() const` | The device used last |
| `const std::vector<std::string>& errors() const` | Load errors from the last `Update` only |

`Update` also publishes these to `shared()`, for button prompts: `uiPad`, `uiKeyboard`, `uiTyping`,
`uiDevice`, `uiGlyphSelect`, `uiGlyphBack`, `uiGlyphNav`.

```cpp
Font font;            // members of the application, so they outlive the callback
UITextureCache images;
UIWorld ui;

font.LoadFromFile("Exported/Fonts/Roboto.ttf", kUIFontAtlasPixels);
ui.SetFont(&font);
ui.SetTextureCache(&images);
ui.shared().SetInt("score", 0);
ui.shared().AddAction("addScore", [&] {
    ui.shared().SetInt("score", ui.shared().GetInt("score") + 100);
});

renderer().SetUIDraw([&](Renderer2D& r2d, int w, int h, float dt) {
    ui.SetPointer(pointer);
    ui.SetKeyboard(keys);
    keys.clear();
    ui.SetNav(navSynth.Poll(input(), dt, !ui.wantsTextInput()));
    ui.Update(scene.registry, w, h, dt);
    ui.Draw(r2d);
});
```

## UIDocumentComponent

Puts a document on an entity. Serialized as `uiDocument` in scene files. Namespace `MyCoreEngine`.

**Header:** `Engine/src/ui/UIComponent.h`

| Field | Default | Meaning |
|---|---|---|
| `std::string markup` | empty | Project-relative `.cxml` path. Empty means no document |
| `std::string stylesheet` | empty | `.cstyle` path. Optional |
| `int sortOrder` | 0 | Higher draws on top and gets the pointer first |
| `bool enabled` | true | Off hides it and takes no input. The document stays loaded |
| `bool interactive` | true | Off lets input pass through |
| `float regionX`, `float regionY` | 0, 0 | Top-left as a fraction of the surface |
| `float regionW`, `float regionH` | 1, 1 | Size as a fraction |
| `ui::UIScaleSettings scale` | `Constant` | See [Scaling](#scaling) |

## UIAssetDocument

One document loaded from files and kept up to date with them. `UIWorld` makes these; use one directly
for a UI that is not on an entity.

**Header:** `Engine/src/ui/UIAssetDocument.h`

| Member | What it does |
|---|---|
| `bool Load(const std::string& markupPath, const std::string& stylePath, BindFn bind = {})` | False if the markup failed. A bad stylesheet is reported but not fatal |
| `BindFn` | `std::function<void(UIDocument&)>`. Runs after every successful load and reload. Re-attach handlers here |
| `bool Update(float dt)` | Hot-reload poll. True when it reloaded successfully |
| `bool Reload()` | Reloads now. Invalidates every `UIElement*` on success |
| `void SetHotReloadEnabled(bool on)` | On by default |
| `void SetPollInterval(float seconds)` | Default 0.25 |
| `UIDocument& document()` | The tree |
| `UIBindingContext& bindingContext()` | Register sources and converters here, before `Load` |
| `UIBinder& binder()` | Call `UpdateToTarget` once per frame before layout |
| `void UpdateRepeats()` | Slides repeat windows. Every frame, before the binder |
| `void UpdateTabs()` | Publishes tab selections. Every frame, before the binder |
| `void PublishToSources()` | Runs `push-*` and `bind-value`. After input |
| `bool RestyleInteractive()` | Re-cascades elements whose state changed. True means lay out again |
| `void DrainBinderDiagnostics()` | Reports binding errors found after load |
| `void PageTabs(int by)` | Steps every tab view, wrapping |
| `UITabView* tabView(const std::string& name)` | Null when absent. Also by index, with `tabViewCount()` |
| `const UIRepeatPool* repeatPool(std::size_t i) const` | Null when out of range. See also `repeatPoolCount()` |
| `const UIStyleSheet& styleSheet() const`, `UIInteractionStyler& styler()` | The owned parts |
| `const std::vector<std::string>& errors() const` | Diagnostics since the last load attempt, deduplicated |
| `bool ok() const` | No errors |

Driving one by hand, in the order that makes same-frame updates work:

```cpp
ui.Update(dt);
ui.UpdateRepeats();
ui.UpdateTabs();
ui.binder().UpdateToTarget();
doc.AdvanceTime(dt);
doc.Layout(w, h, &font);
doc.UpdatePointer(pointer, &font);
doc.UpdateKeyboard(keys, &font);
doc.UpdateNav(nav);
ui.PublishToSources();
bool dirty = ui.RestyleInteractive();
dirty |= ui.binder().UpdateToTarget().wroteLayout;
dirty |= doc.ConsumeScrollDirty();
if (dirty) doc.Layout(w, h, &font);
doc.Draw(r2d, &font, 0, &images);
```

## UIDocument

The element tree plus layout, painting, input and focus. Not copyable.

**Header:** `Engine/src/ui/UIElement.h`

| Member | What it does |
|---|---|
| `UIElement& root()` | Always exists |
| `void Layout(float viewportW, float viewportH, const Font* font = nullptr)` | Solves flexbox and scroll ranges. No GL needed. Without a font, text measures zero |
| `void Draw(Renderer2D& r2d, const Font* font, int baseLayer, UITextureCache* textures) const` | Between `BeginScreen` and `End`. **GL** |
| `void UpdatePointer(const UIPointerState& pointer, const Font* font = nullptr)` | Hover, press, click, wheel, scrollbars, sliders, click-to-focus |
| `void UpdateKeyboard(const UIKeyboardState& keyboard, const Font* font = nullptr)` | Keys, then text |
| `bool UpdateNav(const UINavState& nav)` | Moves, activate, back, analog slider |
| `void AdvanceTime(float dt)` | Caret blink, smooth scroll, activation flash, slider ramp |
| `UIElement* HitTest(const glm::vec2& pos)` | Topmost pickable element, or null |
| `void SetFocus(UIElement* el)` | Refuses an element that is hidden, disabled, not focusable or not in the tree |
| `void ClearFocus()`, `UIElement* focused() const` | Current focus |
| `UIElement* FocusNext(bool backwards = false)` | Tab order, wrapping, inside the current focus scope |
| `UIElement* FocusMove(UINavDir dir)` | Nearest focusable element in a direction, or null |
| `bool ActivateFocused()` | Synthesizes a click and holds `:active` for `kActivateFlashSeconds` |
| `kActivateFlashSeconds` | 0.08 |
| `bool Back()` | Fires `Back` from the innermost open scope. Also leaves a focused field |
| `bool ConsumeBackUnhandled()` | Reads and clears the unhandled-Back flag |
| `UIElement& focusRoot()` | The innermost visible focus scope, or the root |
| `void SyncFocusScopes()` | Detects scopes that opened or closed. Called by keyboard and nav updates |
| `void SetClipboardHandlers(write, read)` | Without them, Ctrl+C, X and V do nothing |
| `void SetScaleSettings(const UIScaleSettings& s)`, `float scale() const` | See [Scaling](#scaling) |
| `void SetSurfaceSize(const glm::vec2& px)` | The size the scale is computed from. Falls back to the layout size |
| `void SetOrigin(const glm::vec2& px)` | Offsets the document for painting and hit-testing |
| `UIElement* hovered() const`, `UIElement* pressed() const` | Pointer state |
| `bool ConsumeScrollDirty()` | True once after a scroll or slider change. Lay out again |

## UIElement

One node. A parent owns its children; every other pointer is borrowed and dies on reload.

**Header:** `Engine/src/ui/UIElement.h`

| Member | What it does |
|---|---|
| `UIElement(std::string name = {})` | Type is `"Element"` until set |
| `UIElement* AddChild(std::unique_ptr<UIElement> child)` | Takes ownership, returns the raw pointer. Also takes a name |
| `std::unique_ptr<UIElement> RemoveChild(UIElement* child)` | Returns ownership to the caller |
| `void ClearChildren()` | Destroys them |
| `UIElement* Find(const std::string& name)` | Depth-first, includes this element. Null when absent |
| `const std::string& name() const`, `const std::string& type() const` | Matched by `#name` and `Type` |
| `void AddClass(std::string c)`, `void RemoveClass(const std::string& c)`, `bool HasClass(const std::string& c) const` | Does not re-run the cascade. Prefer `classes=` in markup |
| `Style& style()` | Writes here are lost when a state rule or class re-cascades the element |
| `void setText(std::string t)` | Use this rather than `style().text`, or the size goes stale |
| `const ComputedLayout& layout() const` | Real pixels, from the last `Layout` |
| `void AddEventListener(UIEventType type, UIEventHandler handler)` | Handlers run in registration order |
| `void AddOwnedListener(const void* owner, UIEventType type, UIEventHandler handler)` | Removable as a group |
| `void RemoveOwnedListeners(const void* owner)`, `void ClearEventListeners()` | Remove handlers |
| `OnClick`, `OnPointerDown`, `OnPointerUp`, `OnPointerEnter`, `OnPointerLeave`, `OnPointerMove`, `OnWheel` | Shorthands for `AddEventListener` |
| `OnFocusIn`, `OnFocusOut`, `OnKeyDown`, `OnTextInput`, `OnValueChanged` | More shorthands. `Back` has none |
| `void setFocusable(bool f)`, `void setEnabled(bool e)`, `void setFocusScope(bool on)` | Defaults false, true, false |
| `bool isHovered() const`, `bool isPressed() const`, `bool isFocused() const` | Current state |
| `UITextEdit& MakeTextField()`, `UITextEdit* textEdit()` | Turns the element into a field; null when it is not one |
| `UISliderState& MakeSlider()`, `UISliderState* slider()` | Same for a slider |
| `void SyncTextFromEdit()` | Copies the edit model's display text into the element |
| `bool SetScrollOffset(glm::vec2 px)` | Clamped. False if nothing changed or it does not scroll |
| `bool ScrollIntoView(const glm::vec2& posAbs, const glm::vec2& sizePx)` | Scrolls this element so a rectangle is visible |
| `scrollOffset()`, `minScroll()`, `maxScroll()`, `contentSize()` | Zero when not a scroller |
| `void SetContentExtent(const glm::vec2& px)`, `void ClearContentExtent()` | Declares a content size, for a hand-made virtual list |
| `setBindings`, `setBoundActions`, `setDataSourceName`, `setInlineStyle` | What the markup loader calls |
| `static std::uint32_t structureEpoch()` | Process-wide counter, bumped by every structural change |

```cpp
UIDocument doc;
UIElement* row = doc.root().AddChild("row");
row->style().direction = FlexDirection::Row;
row->style().gap = 8.0f;
UIElement* ok = row->AddChild("ok");
ok->setText("OK");
ok->setFocusable(true);
ok->OnClick([](UIEvent& e) { e.StopPropagation(); });
```

Layout results and scroll state:

| Type or field | Meaning |
|---|---|
| `ComputedLayout::position`, `ComputedLayout::size` | Absolute rectangle |
| `ComputedLayout::subtreeMin`, `ComputedLayout::subtreeMax` | Bounds including children, used for culling |
| `UIScrollState::offset`, `UIScrollState::target` | Current offset, and where a smooth scroll is heading |
| `UIScrollState::minOffset`, `UIScrollState::maxOffset` | Scrollable range |
| `UIScrollState::scrollsX`, `UIScrollState::scrollsY` | Whether an axis has a range |
| `ScrollBarRects::trackX`, `ScrollBarRects::thumbX`, `ScrollBarRects::trackY`, `ScrollBarRects::thumbY` | Bar rectangles |
| `ComputeScrollBars(boxPos, boxSize, offset, minOffset, maxOffset, barWidth, minThumb, alwaysVisible, ...)` | Pure function for bar geometry |

## Style

What the cascade writes and layout reads. Lengths are authored pixels.

**Header:** `Engine/src/ui/UIStyle.h`

| Field | Default |
|---|---|
| `FlexDirection direction` | `Column` |
| `Justify justify` | `FlexStart` |
| `Align alignItems`, `Align alignSelf` | `Stretch`, `Auto` |
| `float flexGrow`, `float flexShrink` | 0, 1 |
| `width`, `height`, `minWidth`, `minHeight`, `maxWidth`, `maxHeight` | auto |
| `Edges margin`, `Edges padding`, `float gap` | 0 |
| `PositionType position`, `Edges inset` | `Relative`, 0. `inset` is used only when absolute |
| `backgroundColor`, `borderColor`, `backgroundColorTo` | transparent |
| `float borderRadius`, `float borderWidth` | 0. Borders are paint only and take no layout space |
| `BackgroundGradient backgroundGradient` | `None` |
| `int backgroundImage`, `BackgroundSize backgroundSize` | 0 (none), `Stretch` |
| `std::string text`, `glm::vec4 textColor` | empty, white |
| `float fontScale` | 1, meaning the full 48 px atlas size |
| `WhiteSpace whiteSpace`, `Hyphens hyphens`, `TextWrap textWrap` | `Normal`, `None`, `Greedy` |
| `DisplayMode display` | `Flex` |
| `Overflow overflowX`, `Overflow overflowY` | `Visible` |
| `float scrollbarWidth`, `float scrollbarMinThumb` | 8, 24 |
| `scrollbarColor`, `scrollbarThumbColor` | white at alpha 0.06 and 0.28 |
| `ScrollbarVisibility scrollbarVisibility`, `ScrollBehavior scrollBehavior` | `Auto`, `Instant` |
| `bool pickable` | true. Stylesheet name: `pointer-events` |

| Enum or helper | Values or meaning |
|---|---|
| `FlexDirection` | `Row`, `Column`, `RowReverse`, `ColumnReverse` |
| `Justify` | `FlexStart`, `Center`, `FlexEnd`, `SpaceBetween`, `SpaceAround`, `SpaceEvenly` |
| `Align` | `Auto`, `FlexStart`, `Center`, `FlexEnd`, `Stretch` |
| `PositionType` | `Relative`, `Absolute` |
| `DisplayMode` | `Flex`, `None` |
| `Overflow` | `Visible`, `Hidden`, `Scroll` |
| `ScrollbarVisibility`, `ScrollBehavior` | `Auto` or `Always`; `Instant` or `Smooth` |
| `BackgroundSize`, `BackgroundGradient` | `Stretch` or `Cover`; `None`, `Vertical` or `Horizontal` |
| `WhiteSpace`, `Hyphens`, `TextWrap` | `Normal` or `NoWrap`; `None` or `Manual`; `Greedy` or `Balance` |
| `StyleLength::Auto`, `StyleLength::Px`, `StyleLength::Pct` | Make a length |
| `Edges::All`, `Edges::XY` | Make four edges |
| `ResolvedOverflowX`, `ResolvedOverflowY` | A `Visible` axis becomes `Scroll` when the other axis is not `Visible` |
| `ClipsBox`, `ScrollsOnX`, `ScrollsOnY`, `IsScroller` | Questions about the resolved values |

## Events and input snapshots

**Header:** `Engine/src/ui/UIEvent.h`

| `UIEventType` value | Goes to | Bubbles |
|---|---|---|
| `PointerMove`, `PointerDown`, `PointerUp` | element under the pointer | yes |
| `PointerEnter`, `PointerLeave` | each element entered or left | no |
| `Click` | press and release on the same element, or activation by key or pad | yes |
| `Wheel` | hovered element. The default action scrolls | yes |
| `KeyDown`, `TextInput` | focused element | yes |
| `FocusIn`, `FocusOut` | element gaining or losing focus | no |
| `ValueChanged` | a text field after an edit that changed it. Sliders do not send it | yes |
| `Back` | innermost open focus scope | yes |

| `UIEvent` member | Meaning |
|---|---|
| `UIEventType type` | Which event |
| `glm::vec2 position` | UI pixels |
| `int button` | 0. Only the primary button is supported |
| `UIKey key`, `bool shift`, `bool ctrl`, `bool alt` | For `KeyDown` |
| `std::string text` | Typed text, or the new value for `ValueChanged` |
| `glm::vec2 delta` | Wheel notches |
| `UIElement* target`, `UIElement* currentTarget` | What was hit; whose handler is running |
| `void StopPropagation()` | Stops bubbling and suppresses the default action for keys, text and wheel |

| Snapshot | Fields |
|---|---|
| `UIPointerState` | `position`, `inside`, `buttonDown`, `wheel`, `shift` |
| `UIPointerState::wheel` | Notches this frame. Positive y means the wheel rolled up |
| `UIKeyboardState` | `keys` (one `UIKeyEvent` per press or repeat) and `text` (UTF-8). `clear()` after handing over |
| `UIKeyEvent` | `key`, `shift`, `ctrl`, `alt` |
| `UIKey` | `None`, `Tab`, `Enter`, `Escape`, `Backspace`, `Delete`, `Left`, `Right`, `Up`, `Down`, `Home`, `End`, `PageUp`, `PageDown`, `A`, `C`, `V`, `X`, `Z`, `Y` |
| `UIEventHandler` | `std::function<void(UIEvent&)>` |

## UITextEdit

The editing model behind a `TextField`. Offsets are UTF-8 byte offsets on codepoint boundaries. It
has no GL or font dependency.

**Header:** `Engine/src/ui/UITextField.h`

| Member | What it does |
|---|---|
| `const std::string& value() const`, `void setValue(std::string v)` | The text |
| `bool InsertText(const std::string& utf8)` | Replaces the selection. False if the value did not change |
| `bool Backspace()`, `bool DeleteForward()`, `bool DeleteSelection()` | Delete. True if something changed |
| `MoveLeft`, `MoveRight`, `MoveToStart`, `MoveToEnd`, `MoveUp`, `MoveDown` | Take `bool select` to extend the selection |
| `void SelectAll()`, `void SetCaret(std::size_t byteOffset, bool select = false)` | Selection |
| `caret()`, `anchor()`, `hasSelection()`, `selectionBegin()`, `selectionEnd()`, `selectedText()` | Selection state |
| `bool Undo()`, `bool Redo()`, `bool canUndo() const`, `bool canRedo() const` | Up to 64 steps. Runs of typing merge |
| `void setMaxLength(std::size_t bytes)` | Bytes, not characters. 0 is unlimited |
| `void setMultiline(bool m)` | Lets Enter insert a newline |
| `void setMaskCharacter(std::string utf8)` | Password display. `displayText()` returns the masked text |
| `bool HandleKey(const UIKeyEvent& k, bool& valueChanged)` | True if the key was consumed |
| `FollowCaret`, `SetTextScroll`, `textScroll()`, `maxTextScroll()`, `setMeasured` | Scrolling inside the field |
| `LineStart`, `LineEnd`, `LineIndexOf`, `PrevBoundary`, `NextBoundary`, `ClampToBoundary` | Static UTF-8 helpers |

## UISliderState

The value behind a `Slider`.

**Header:** `Engine/src/ui/UISlider.h`

| Member | Default | Meaning |
|---|---|---|
| `float value` | 0 | Current value |
| `float min`, `float max` | 0, 1 | Range |
| `float step` | 0 | Snap increment. 0 is continuous |
| `float keyStep`, `float keyStepMax` | 0.01, 0.05 | First and fastest key increments |
| `int keyRamp` | 10 | Presses to reach the fastest |
| `float analogSeconds` | 1.5 | Seconds for a full stick to cross the range. Not settable from markup |
| `bool vertical` | false | Axis |
| `bool SetValue(float v)`, `bool SetNormalised(float t)` | | Snap and clamp. False if unchanged |
| `float normalised() const`, `float fromNormalised(float t) const`, `float span() const` | | Conversions |
| `bool Nudge(float dir)` | | One key press, with acceleration |
| `void Tick(float dt)` | | Resets the acceleration after 0.5 idle seconds |
| `int digitalRun() const` | | Presses in the current run |

## Markup reference

`.cxml` is XML read by pugixml. The document element is the tree's container; text between tags is
ignored, so put text in `text=`. An unknown attribute, a bad value or a rejected combination fails the
whole load.

**Header:** `Engine/src/ui/UIMarkup.h`

| Function | What it does |
|---|---|
| `static bool LoadInto(UIDocument& doc, const std::string& xml, std::vector<std::string>& errors, ...)` | Replaces the tree, or leaves it untouched and returns false |
| `static bool LoadFileInto(UIDocument& doc, const std::string& path, std::vector<std::string>& errors, ...)` | Same from a file. The path must stay inside the project |

Both take optional outputs for the `UIRepeatSpec` and `UITabSpec` lists. Without them, repeats and tab
views expand but have no runtime. `UIAssetDocument` does this for you.

### Elements

| Tag | Behaviour |
|---|---|
| Button | Focusable by default. Otherwise an ordinary element |
| TextField | Focusable. Editable text. Uses value=, not text= |
| Slider | Focusable. A track; add children bound to the value to show a fill |
| TabView | Requires a unique name= and 1 to 32 Tab children. Cannot be the root |
| Tab | Only inside a TabView. Requires label= |
| anything else | A plain element whose type is the tag name, for example Label or Panel |

A `TabView` generates elements of type `TabStrip` and `TabHeader`, and the classes `tab-view`,
`tab-strip`, `tab`, `tab-panel` and `selected`.

### Attributes on any element

| Attribute | Value |
|---|---|
| name | Identifier for `#name` and `Find` |
| class | Space-separated classes |
| style | Inline declarations. Beat every stylesheet rule |
| text | Literal text with optional `{holes}`. Not on TextField or Slider |
| data-source | Default source for bare names on this element and below |
| bind | `property: {hole}` pairs separated by `;`. Any stylesheet property except `background-image` |
| if | A bare path, optionally with a leading `!`: `if="lowHealth"`. Converters are allowed. Hides the element when false |
| classes | `name: {path}; other: !{path}`. Toggles classes |
| focusable, disabled, focus-scope | `true` or `false`. An empty value means true |
| on-click, on-pointer-down, on-pointer-up, on-pointer-enter, on-pointer-leave, on-pointer-move, on-wheel, on-back | Name of an action on a data source |
| push-hovered, push-pressed, push-focused | Property that receives the state |
| repeat, repeat-count, repeat-offset | See below |

There is no `on-` form for key, text, focus or value events; use C++ listeners for those.

### Attributes on particular elements

| Attribute | Element | Value |
|---|---|---|
| value | TextField, Slider | Initial value. A Slider value that is not a number becomes 0 without an error |
| bind-value | TextField, Slider | Two-way property |
| maxlength | TextField | Bytes |
| mask | TextField | Character shown instead of the text |
| multiline | TextField | Boolean |
| min, max, step | Slider | Numbers. Equal min and max is an error |
| key-step, key-step-max, key-ramp | Slider | Keyboard acceleration |
| vertical | Slider | Boolean |
| selected | TabView | Initial tab index |
| bind-selected | TabView | Two-way integer property |
| label | Tab | Header text |

### Holes

A hole is `{source.property | converter | converter:N}`. The source may be left out when a
`data-source` ancestor names it. A path has at most one dot. `:N` prints N decimals, up to 9.

Braces belong in `text`, `bind` and `classes`. The attributes `if`, `repeat`, `repeat-offset`,
`bind-value`, `bind-selected`, `push-*` and `on-*` take a bare path without braces.

### Repeats

`repeat` names a list, `repeat-count` is the number of elements to make (1 to 64, required), and
`repeat-offset` names the property holding the first visible row, clamped so the window stays full. The element must have
exactly one child element, which is the template.

Inside the template a bare name is a column of the row. `$slot`, `$index`, `$count` and `$present` are
also available. Actions, `push-*` and `bind-value` need an explicit source, because a row has none.

Rejected: a nested repeat, a repeat on the document element or on a TabView, and a template whose own
root carries `if`, `data-source` or `repeat`.

```xml
<UI data-source="scene">
  <Label name="score" class="hud-text" text="SCORE {score}"/>
  <Element class="track">
    <Element class="fill" bind="width: {health | percent}"/>
  </Element>
  <Element class="list" repeat="inventory" repeat-count="4" repeat-offset="invSelected">
    <Element class="row" classes="selected: {selected}">
      <Label text="{name} x{count}"/>
    </Element>
  </Element>
  <Button text="+100" on-click="addScore"/>
</UI>
```

## Stylesheet reference

`.cstyle` is a strict subset of CSS. Any parse error rejects the whole sheet and keeps the previous
rules.

**Header:** `Engine/src/ui/UIStyleSheet.h`

| Member of `UIStyleSheet` | What it does |
|---|---|
| `bool ParseString(const std::string& text, const std::string& originName = "<string>")` | False with `errors()` filled on any problem |
| `bool LoadFromFile(const std::string& path)` | Same. The path must stay inside the project |
| `void ApplyTo(UIElement& root) const` | Cascades over a subtree. Does not reset first |
| `void ApplyToElement(UIElement& el) const` | One element, then its inline style |
| `void Recascade(UIElement& el) const` | Resets the element to defaults, keeps its text, applies again |
| `void RecascadeSubtree(UIElement& root) const` | Same for a subtree |
| `bool hasContextualRules() const` | The sheet uses a combinator |
| `bool HasStateRuleFor(const UIElement& el) const` | Some pseudo-class rule could reach the element |
| `void DeclaredPropsFor(const UIElement& el, std::vector<UIDeclaration::Prop>& out) const` | Properties the sheet sets on it now |
| `static bool ParseDeclarationList(text, out, errors)` | Parses an inline `style=` value |
| `ParseLengthValue`, `ParseColorValue`, `ParseNumberValue`, `SplitDeclarations` | Static helpers shared with bindings |
| `rules()`, `errors()`, `empty()`, `Clear()` | Contents |

### Selectors

`Type`, `.class`, `#name`, `*`, and compounds such as `Button.primary:hover`. Combinators: space, `>`,
`+`, `~`. Comma-separated lists. Pseudo-classes: `:hover`, `:active`, `:focus`, `:disabled`. Any other
pseudo-class is an error. There are no at-rules, variables, `!important` or inheritance.

`:hover` also matches ancestors of the hovered element. `:disabled` also matches everything inside a
disabled element. Names count above classes and pseudo-classes, which count above types; ties go to
the later rule. Matching a descendant or `~` chain is greedy and does not backtrack.

### Layout properties

| Property | Values |
|---|---|
| flex-direction | `row`, `column`, `row-reverse`, `column-reverse` |
| justify-content | `flex-start`, `center`, `flex-end`, `space-between`, `space-around`, `space-evenly` |
| align-items, align-self | `auto`, `flex-start`, `center`, `flex-end`, `stretch` |
| flex-grow, flex-shrink | Number |
| gap | Number, no unit |
| width, height, min-width, min-height, max-width, max-height | `auto`, `Npx`, `N%`, or a bare number meaning px |
| margin, padding | One to four px values, in CSS order. No percentages |
| position | `relative`, `absolute` |
| left, top, right, bottom | Number, no unit: `left: 0px` is an error. Only with `position: absolute` |
| display | `flex`, `none` |

### Paint properties

| Property | Values |
|---|---|
| background-color, background-color-to | Colour. The second is the end of a gradient |
| background-gradient | `none`, `vertical`, `horizontal` |
| background-image | Quoted project path. Cannot be bound |
| background-size | `stretch`, `cover` |
| border-radius, border-width | Non-negative px |
| border-color | Colour |

### Text properties

| Property | Values |
|---|---|
| color | Colour |
| font-scale | Number. Multiplies the 48 px atlas size |
| white-space | `normal`, `nowrap` |
| hyphens | `none`, `manual` (break at soft hyphens) |
| text-wrap | `greedy`, `balance` |

### Scrolling and input properties

| Property | Values |
|---|---|
| overflow, overflow-x, overflow-y | `visible`, `hidden`, `scroll`. `auto` is an error |
| scrollbar-width, scrollbar-min-thumb | Non-negative px. Width 0 paints no bar |
| scrollbar-color, scrollbar-thumb-color | Colour |
| scrollbar-visibility | `auto`, `always` |
| scroll-behavior | `instant`, `smooth`. `auto` means `instant` |
| pointer-events | `auto`, `none`. `none` covers the whole subtree |

Colours: `#rgb`, `#rrggbb`, `#rrggbbaa`, `rgb(r,g,b)`, `rgba(r,g,b,a)`, and the names `transparent`,
`black`, `white`, `red`, `green`, `blue`, `yellow`, `cyan`, `magenta`, `gray`, `grey`.

### Parsed form

| Type or member | Meaning |
|---|---|
| `UIDeclaration` | One parsed `property: value` |
| `UIDeclaration::Prop` | Enum with one value per property above |
| `static bool PropFromName(const std::string& name, Prop& p, UIPropValueKind& k)` | False for an unknown property |
| `static bool ParseValueFor(Prop p, const std::string& value, UIDeclaration& out, std::string& err)` | Parses a value |
| `static bool PropsOverlap(Prop a, Prop b)` | `overflow` overlaps its two longhands |
| `static const char* NameOf(Prop p)` | Stylesheet name |
| `void ApplyTo(Style& s) const` | Writes the value |
| `UIPropValueKind` | `Length`, `Number`, `Color`, `Enum`, `Edges`, `Boolean`, `AssetPath` |
| `UIPseudo` | Bit flags `None`, `Hover`, `Active`, `Focus`, `Disabled` |
| `UICombinator` | `Descendant`, `Child`, `AdjacentSibling`, `GeneralSibling` |
| `UICompound` | One compound: `type`, `name`, `classes`, `pseudo` |
| `UISelector` | Compounds joined by combinators. `subject()` is the last one |
| `UIRule` | `selectors`, `declarations`, and `order` for ties |
| `Matches`, `MatchesIgnoringState`, `Specificity` | Selector queries |

## UIValue

The one value type that crosses a binding. Conversions refuse rather than guess.

**Header:** `Engine/src/ui/UIValue.h`

| Member | Accepts |
|---|---|
| `UIValue::Kind` | `None`, `Bool`, `Int`, `Number`, `Length`, `Color`, `String` |
| `Bool`, `Int`, `Number`, `Len`, `Color4`, `Str` | Static constructors |
| `bool AsBool(bool& out) const` | Bool, Int, Number. A string is refused |
| `bool AsNumber(float& out) const` | Number, Int, Bool, px length, numeric string |
| `bool AsInt(long long& out) const` | Same, truncating. Refuses non-finite numbers |
| `bool AsLength(StyleLength& out) const` | Length, Number and Int as px, length string |
| `bool AsColor(glm::vec4& out) const` | Colour, colour string |
| `std::string ToDisplayString(int decimals = -1) const` | -1 prints with `%g` |
| `bool IsFinite(std::string& why) const` | False for NaN or infinity |
| `const char* KindName() const` | For error messages |

## UIDataSource

Named properties, lists and actions that markup binds to. Not copyable or movable, because binders
keep pointers to it. It must outlive every document that uses it.

**Header:** `Engine/src/ui/UIDataSource.h`

| Member | What it does |
|---|---|
| `SetBool`, `SetInt`, `SetNumber`, `SetLength`, `SetColor`, `SetString`, `SetValue` | Create or update a property. An equal value changes nothing |
| `GetBool`, `GetInt`, `GetNumber`, `GetString`, `Get` | Read. The typed getters return a default when absent or not convertible |
| `void Observe(std::string name, Getter get, Setter set = {}, Notify notify = Notify::Poll)` | Reads through a function. No setter means read-only |
| `Notify` | `OnWrite`: call `MarkChanged` yourself. `Poll`: read every frame, which makes every binding on this source re-apply |
| `void MarkChanged(const std::string& name)` | Bumps the version |
| `void AddAction(std::string name, ActionFn fn)` | Replaces an action of the same name |
| `void RemoveAction(const std::string& name)` | Shifts later action indices. Live bindings hold indices, so do not call it while a document is loaded |
| `void SetList(const std::string& name, UIList v)` | Copies the list in. An equal list changes nothing |
| `void RemoveList(const std::string& name)`, `bool HasList(const std::string& name) const` | Lists |
| `ListIndexOf`, `ListRowCount`, `ListVersionAt`, `ListValueAt`, `ListColumnNames`, `listNames` | List queries by index |
| `Has`, `IndexOf`, `ActionIndexOf`, `ReadAt`, `WriteAt`, `InvokeAction` | Index-based access used by the binder. -1 or false when absent |
| `VersionAt`, `IsPolledAt`, `IsWritableAt`, `DeclaredKindAt`, `version`, `hasPolled` | Change detection |
| `propertyNames`, `actionNames` | For tools |
| `void SetOnChanged(std::function<void(const std::string&)> fn)` | One observer, called on property changes. Not called for lists |

| Row and list types | What they do |
|---|---|
| `UIRecord` | One row. The same `Set*` family, plus `Has`, `Get`, `ValueAt`, `columnNames` |
| `UIList` | Rows. `Add()` returns a new row to fill; also `at`, `size`, `Clear` |

```cpp
UIList items;
for (const Item& it : inventory) {
    UIRecord& row = items.Add();
    row.SetString("name", it.name);
    row.SetInt("count", it.count);
}
ui.shared().SetList("inventory", std::move(items));
ui.shared().Observe("hp", [&] { return UIValue::Number(player.hp); }, {},
                    UIDataSource::Notify::OnWrite);
// later, when it moves:
ui.shared().MarkChanged("hp");
```

### Converters

**Header:** `Engine/src/ui/UIDataSource.h`

| Symbol | What it does |
|---|---|
| `UIConvertFn` | `std::function<bool(const UIValue& in, UIValue& out, std::string& err)>` |
| `UIConverterTable::Register` | Adds or replaces a converter |
| `Remove`, `Clear`, `Find`, `names`, `empty` | The rest of the table |
| `const UIConverterTable& BuiltinUIConverters()` | The built-in table |

| Built-in name | Result |
|---|---|
| percent | Number to a percentage length: 0.5 becomes 50% |
| ratio | Number times 100, still a number |
| px | Number to a pixel length |
| not | Inverts a boolean |
| round, floor, ceil, abs | Number |
| int | Truncates |
| upper, lower | String |

### UIBindingContext

The names a document can resolve. Owns converters, borrows sources.

**Header:** `Engine/src/ui/UIDataSource.h`

| Member of `UIBindingContext` | What it does |
|---|---|
| `void RegisterSource(std::string name, UIDataSource* src)` | Replaces a source of the same name |
| `void RemoveSource(const std::string& name)` | Bindings to it become pending |
| `UIDataSource* Find(const std::string& name) const` | Null when absent |
| `UIConverterTable& converters()` | This document's converters |
| `void MarkConvertersChanged()` | Call after changing converters on a loaded document |
| `RegisterInternalSource`, `rowLabelFor` | Used by repeat pools |
| `sourceNames`, `revision`, `sourceVersionSum` | Tools and change detection |

## Binding internals

Most code never touches these; markup and `UIAssetDocument` create them.

**Header:** `Engine/src/ui/UIBinding.h`

| Symbol | What it does |
|---|---|
| `UIBinder` | Links elements to sources |
| `void Rebuild(UIDocument& doc, UIBindingContext& ctx, std::string originName, const UIStyleSheet* sheet = nullptr)` | Collects and resolves every binding, then applies them |
| `void Clear()` | Must run before the tree is freed |
| `UIBindTick UpdateToTarget()` | Source to element. Call before layout |
| `UIBindTick UpdateToSource()` | Element to source. Call after input |
| `std::size_t ReapplyFor(const UIElement* el)`, `std::size_t ReapplyForSubtree(UIElement* root)` | After a style reset |
| `void RecascadeAfterClassChange(UIElement* el)` | Re-runs the cascade and re-applies bindings |
| `errors()`, `notes()`, `ok()`, `bindingCount()`, `unresolvedCount()`, `Describe()`, `consumeRecollected()` | Diagnostics |
| `UIBindTick::applied`, `UIBindTick::wroteLayout` | How many bindings wrote, and whether to lay out again |
| `UITextTemplate::Compile` | Parses text with holes. False with a message |
| `UITextTemplate::isConstant`, `UITextTemplate::isSingleHole` | A single hole keeps the value's type |
| `UIHole` | `sourceName`, `propName`, `converters`, `decimals` |
| `UIBinding` | One authored binding: `target`, `tmpl`, `negate`, `pushSource`, `pushProp`, `label` |
| `UIBindTarget::Kind` | `Text`, `Style`, `Display`, `Class`, `State`, `Value` |
| `UIBindTarget::StateProp` | `Hovered`, `Pressed`, `Focused` |
| `UIBoundAction` | An authored `on-*`: `type`, `sourceName`, `actionName`, `label` |

`wroteLayout` is false only for `color` and `background-color` among style bindings. Other paint
properties, such as `border-color`, cause a layout.

## UIInteractionStyler

Re-runs the cascade for elements whose hover, press, focus or disabled state changed.

**Header:** `Engine/src/ui/UIInteractionStyler.h`

| Member | What it does |
|---|---|
| `void Rebuild(UIDocument& doc, const UIStyleSheet& sheet, UIBinder* binder)` | Watches only elements some pseudo-class rule could reach |
| `bool Update()` | Once per frame after input. True means lay out again |
| `void Clear()` | Before the tree is freed |
| `watchedCount()`, `lastRestyled()` | Diagnostics |

## Navigation

Direction, activate, back and page as intents, with no device in them.

**Header:** `Engine/src/ui/UINav.h`

| Symbol | What it does |
|---|---|
| `UINavDir` | `None`, `Up`, `Down`, `Left`, `Right` |
| `UINavDevice` | `None`, `KeyboardMouse`, `Gamepad` |
| `UINavState::moves` | Directional steps this frame |
| `UINavState::activate`, `UINavState::back` | Edges |
| `UINavState::page` | -1, 0 or +1 for tab views |
| `UINavState::axisX`, `UINavState::axisY`, `UINavState::dt` | Analog stick for a focused slider |
| `UINavState::device` | Who produced this frame's intents |
| `UINavRepeater::Tick` | Turns a held direction into steps |
| `UINavRepeater::delay`, `UINavRepeater::interval` | 0.40 and 0.12 seconds |
| `void Reset()` | Call when navigation is suspended |
| `UINavDir NavDirFromAxes(float x, float y, float threshold = 0.5f)` | Stick to direction. +y is up |

`UINavSynth` builds a `UINavState` from an `InputMap`. Namespace `MyCoreEngine`.

**Header:** `Engine/src/ui/UINavSynth.h`

| Member | What it does |
|---|---|
| `UINavSynth::repeat` | The repeater. One `UINavSynth` per player |
| `ui::UINavState Poll(const InputMap& in, float dt, bool allowKeyboard = true)` | Reads `UINavUp`, `UINavDown`, `UINavLeft`, `UINavRight`, `UINavX`, `UINavY`, `UIConfirm`, `UIBack`, `UIPagePrev`, `UIPageNext`. Pass false while a text field has focus |

Default bindings are in `Engine/src/core/InputMap.cpp`: d-pad, left stick and WASD to move, pad A and
B, and the bumpers to page. The arrow keys, Enter and Escape reach the UI through `UIKeyboardState`.

## Repeat pools

The load-time description of a `repeat=`, and its runtime window.

**Header:** `Engine/src/ui/UIRepeat.h`

| Symbol | Meaning |
|---|---|
| `UIRepeatSpec::listSource`, `UIRepeatSpec::listName` | Where the list is |
| `UIRepeatSpec::offsetSource`, `UIRepeatSpec::offsetProp` | First visible row |
| `UIRepeatSpec::count`, `UIRepeatSpec::columns` | Slots, and columns the template reads |
| `UIRepeatSpec::namePrefix`, `UIRepeatSpec::label` | Slot source naming and diagnostics |
| `UIRepeatSpec::readsIndex`, `UIRepeatSpec::readsCount` | Which synthetic values are needed |
| `std::string slotSourceName(int i) const` | Name of one slot's source |
| `kRepeatSlotProp`, `kRepeatIndexProp`, `kRepeatCountProp`, `kRepeatPresentProp` | `$slot`, `$index`, `$count`, `$present` |

**Header:** `Engine/src/ui/UIRepeatPool.h`

| Member | What it does |
|---|---|
| `void Build(const UIRepeatSpec& spec, UIBindingContext& ctx, std::vector<std::string>& errors, const std::string& origin)` | Creates and registers one source per slot |
| `void Refresh(UIBindingContext& ctx)` | Copies rows into slots when the list or offset changed |
| `void Teardown(UIBindingContext& ctx)` | Unregisters the slot sources |
| `size()`, `spec()`, `slotSource(std::size_t i)` | Inspection |

## Tabs

**Header:** `Engine/src/ui/UITabs.h`

| Symbol | Meaning |
|---|---|
| `UITabSpec::name`, `UITabSpec::labels`, `UITabSpec::initialSelected` | From markup |
| `UITabSpec::bindSource`, `UITabSpec::bindProp` | From `bind-selected`. Empty means no link |
| `indexProp()`, `flagProp(int i)` | Property names on the internal source |
| `kTabSourceName`, `kTabSelectedClass`, `kMaxTabs` | `__tabs`, `selected`, 32 |

**Header:** `Engine/src/ui/UITabView.h`

| Member | What it does |
|---|---|
| `void Build(...)` | Finds the generated headers and panels and attaches listeners |
| `void Refresh()` | Follows the bound property and publishes the selection. Every frame |
| `void Select(int i)` | Changes tab from code |
| `int selected() const`, `std::size_t count() const` | State |
| `UIElement* header(std::size_t i) const`, `UIElement* panel(std::size_t i) const` | Null when out of range |

## Scaling

**Header:** `Engine/src/ui/UIScale.h`

| Symbol | Meaning |
|---|---|
| `UIScaleMode` | `Constant` or `ScaleWithScreen` |
| `UIScaleSettings::mode` | Default `Constant` |
| `UIScaleSettings::reference` | Default 1920 x 1080. The size the UI was authored at |
| `UIScaleSettings::match` | 0 follows width, 1 follows height. Default 0 |
| `float ComputeUIScale(const UIScaleSettings& s, const glm::vec2& surfacePx)` | Clamped to 0.05 to 20. Returns 1 for a non-positive size |

## Textures and asset paths

Turns `background-image` paths into textures. One cache per GL context or RHI backend, owned by the host.

**Header:** `Engine/src/ui/UITextureCache.h`

| Member | What it does |
|---|---|
| `void SetRHIBackend(IRHIBackend* rhi)` | Routes lazy uploads through `rhi` instead of OpenGL (`nullptr` returns to GL). Clears existing entries when switching backends |
| `const Entry& Get(int assetPathId)` | Loads synchronously on first use and caches failures (GL or RHI) |
| `Entry::texture`, `Entry::size` | 0 when unavailable; pixel size |
| `void Clear()` | Deletes the textures. Edited images are not reloaded until this is called |
| `std::vector<std::string> TakeErrors()` | Returns and clears load errors |
| `std::size_t size() const` | Cached entries |

**Header:** `Engine/src/ui/UIAssetPath.h`

| Function | What it does |
|---|---|
| `int InternAssetPath(const std::string& normalized)` | Stable id for a path. Ids are never freed |
| `const std::string& AssetPathOf(int id)` | The path. Empty for id 0 or an unknown id |

## Sample content

Values, actions and converters the shipped documents bind to. Both hosts install both.

**Header:** `Engine/src/ui/DemoUIContent.h`

| Function | What it does |
|---|---|
| `void InstallDemoUIContent(UIWorld& world)` | For `hud.cxml`: `health`, `score`, `lowHealth`, `playerName`, `notes`, `inventory`, `invSelected`, `activeTab`; actions `addScore`, `invPrev`, `invNext`; converter `healthTint` |

**Header:** `Engine/src/ui/MenuUIContent.h`

| Symbol | What it does |
|---|---|
| `void InstallMenuUIContent(UIWorld& world, const MenuUIHooks& hooks)` | For `menu.cxml`: scene loading, quit, volume, quality, vsync, panels, swap log, game modes |
| `void MenuUIReportSwap(UIWorld& world, const SceneSwapResult& r)` | Call when a scene swap finishes, to append to `swapLog` |
| `void MenuUIPublishCounters(UIWorld& world, const MenuUIHooks& hooks)` | Every frame before `UIWorld::Update` |
| `kMenuModeSlots` | 4. Game modes the menu can list |
| `MenuUIHooks::app`, `MenuUIHooks::scene`, `MenuUIHooks::renderer`, `MenuUIHooks::audio`, `MenuUIHooks::modes` | Borrowed, may be null. Must outlive the actions |
| `MenuUIHooks::onEnterMode` | `std::string(int modeIndex)`. The host enters the mode. Returns an error message, or empty on success |
| `MenuUIHooks::playScenePath`, `MenuUIHooks::menuScenePath` | `Exported/scene.json`, `Exported/menu.json` |
| `MenuUIHooks::initialVolume`, `MenuUIHooks::volumeStep` | 1.0, 0.1 |
| `MenuUIHooks::allowHostMutation` | Return false to stop the menu changing host settings, as the editor does |
| `MenuUIHooks::onQuit`, `MenuUIHooks::onMasterVolume`, `MenuUIHooks::onQualityChanged` | Host overrides. Without them the menu closes the window and writes `Exported/project.json` itself |

## Related pages

[UI-Toolkit](UI-Toolkit.md), [UI manual](../manual/ui.md), [API-Rendering](API-Rendering.md),
[API-Core](API-Core.md) for `InputMap`, [API-Scene](API-Scene.md) for components.
