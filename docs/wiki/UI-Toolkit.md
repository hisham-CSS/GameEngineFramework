# UI Toolkit

Verified: 2026-12-21 @ 5a3a55d

The UI toolkit draws the game's own interface: menus, HUDs, forms. It is a retained element tree
described by two kinds of file, `.cxml` for structure and `.cstyle` for appearance, laid out with
flexbox and painted through `Renderer2D`, the engine's batched 2D renderer. It is not the editor's
UI, which is ImGui.

This page explains how the machine works inside. For how to write a menu, read
[the UI manual](../manual/ui.md). For signatures and the full attribute and property lists, read
[API-UI](API-UI.md).

> **OpenGL and Native Vulkan are both supported.** `Renderer2D::Init` draws via OpenGL's `UIPass`,
> and `Renderer2D::InitRHI` (`Exported/Shaders/sprite2d_vk.slang`) composites the same UI documents
> and game modes directly onto the Vulkan output texture in `Player --vulkan` and `Editor --vulkan`.
> See [Where the UI does and does not draw](#where-the-ui-does-and-does-not-draw) for the one mixed
> OpenGL-Editor + Vulkan-RT-Game-View case.

## The whole path

Files on disk become a tree, the tree becomes rectangles, and the rectangles become GL draw calls.
Input runs the other way, from the host into the tree.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    CXML["menu.cxml"] --> MK["UIMarkup<br/>pugixml, validation"]
    CSS["menu.cstyle"] --> SS["UIStyleSheet<br/>rules and cascade"]
    MK --> TREE["UIDocument<br/>tree of UIElement"]
    SS --> TREE
    SRC["UIDataSource<br/>game values, actions"] <--> BIND["UIBinder"]
    BIND <--> TREE
    HOST["Host: pointer, keyboard, nav"] --> WORLD["UIWorld::Update"]
    WORLD --> TREE
    TREE --> YOGA["yoga flexbox solve"]
    YOGA --> RECTS["ComputedLayout rects"]
    RECTS --> R2D["Renderer2D<br/>sorted quad batches"]
    FONT["Font atlas"] --> R2D
    TEX["UITextureCache"] --> R2D
    R2D --> PASS["UIPass<br/>last GL render pass"]
```

## Where the code is

| File | Role |
|---|---|
| `Engine/src/ui/UIWorld.cpp` | Finds `UIDocumentComponent`s, loads documents, routes input, orders the frame |
| `Engine/src/ui/UIAssetDocument.cpp` | One document plus its files: load, hot reload, repeat pools, tabs |
| `Engine/src/ui/UIMarkup.cpp` | `.cxml` parser. Expands `repeat=` and `<TabView>` at load time |
| `Engine/src/ui/UIStyleSheet.cpp` | `.cstyle` parser, the property table `kProps`, selectors, cascade |
| `Engine/src/ui/UIElement.cpp` | `UIElement` and `UIDocument`: layout, scrolling, painting, pointer, keyboard, focus |
| `Engine/src/ui/UIBinding.cpp` | `{hole}` templates and `UIBinder` |
| `Engine/src/ui/UIDataSource.cpp` | Named values, lists, actions, converters |
| `Engine/src/ui/UIInteractionStyler.cpp` | Re-runs the cascade when hover, press, focus or disabled changes |
| `Engine/src/ui/UITextField.cpp` | `UITextEdit`, the text-editing model |
| `Engine/src/ui/UIRepeatPool.cpp`, `Engine/src/ui/UITabView.cpp` | Runtime halves of `repeat=` and tabs |
| `Engine/src/ui/UINavSynth.h` | Input actions to navigation intents |
| `Engine/src/render2d/Renderer2D.cpp`, `Engine/src/render2d/Font.cpp` | Batcher and glyph atlas |
| `Engine/src/render/passes/UIPass.cpp` | The render pass that calls the host's draw callback |
| `Editor/src/Exported/UI/` | Sample documents: `menu.cxml`, `hud.cxml` and their stylesheets |

## The core types

A `UIWorld` owns one `UIAssetDocument` per entity. An asset document owns everything that belongs to
one pair of files. Elements own their children; every other pointer to an element is borrowed.

```mermaid
classDiagram
    class UIWorld {
        +shared() UIDataSource
        +SetPointer(p)
        +SetKeyboard(k)
        +SetNav(n)
        +Update(registry, w, h, dt)
        +Draw(r2d)
    }
    class UIAssetDocument {
        +Load(markup, style, bind)
        +Update(dt)
        +Reload()
    }
    class UIDocument {
        +root() UIElement
        +Layout(w, h, font)
        +UpdatePointer(state)
        +UpdateKeyboard(state)
        +UpdateNav(state)
        +Draw(r2d)
    }
    class UIElement {
        +style() Style
        +layout() ComputedLayout
        +Find(name)
        +AddEventListener(type, fn)
    }
    class UIStyleSheet
    class UIBinder
    class UIBindingContext
    class UIDataSource
    class UIInteractionStyler
    class UIRepeatPool
    class UITabView
    UIWorld "1" *-- "many" UIAssetDocument : by entity
    UIWorld *-- UIDataSource : shared, named scene
    UIAssetDocument *-- UIDocument
    UIAssetDocument *-- UIStyleSheet
    UIAssetDocument *-- UIBinder
    UIAssetDocument *-- UIBindingContext
    UIAssetDocument *-- UIInteractionStyler
    UIAssetDocument *-- UIRepeatPool
    UIAssetDocument *-- UITabView
    UIDocument *-- UIElement : root
    UIElement *-- UIElement : children
    UIBindingContext o-- UIDataSource : borrowed
```

## How a document loads

UI is scene content. An entity carries a `UIDocumentComponent` with two paths, and `UIWorld` loads
the files on the first `Update` that sees it. The host never names a UI file.

`UIMarkup` builds the whole tree before it touches the live document. If anything fails, the old tree
stays. That is why a half-typed file does not blank the screen.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Reload"] --> B["Clear binder and styler"]
    B --> C{"Markup parses?"}
    C -->|no| D["Keep old tree<br/>rebuild binder and<br/>styler on it<br/>record errors"]
    C -->|yes| E{"Stylesheet parses?"}
    E -->|no| F["Keep previous rules<br/>record errors"]
    E -->|yes| G["Replace rules"]
    F --> H["Apply sheet, then<br/>inline styles"]
    G --> H
    H --> I["Build repeat pools<br/>and tab views"]
    I --> J["Rebuild binder<br/>resolve sources,<br/>apply values"]
    J --> K["Rebuild interaction styler"]
    K --> L["Call the bind<br/>callback, if any"]
```

`UIAssetDocument::Update` compares modification time and size of both files every 0.25 seconds and
calls `Reload` when either differs. Polling is on by default in every host, shipped player included.
The running app watches the staged copy beside the executable, not the source tree.

### Markup

Tags are mostly free-form: the tag name becomes the element's type, which selectors can match. The
loader gives meaning to five of them: `Button`, `TextField`, `Slider`, `TabView` and `Tab`. An
unknown attribute is an error, not a warning. The accepted list is in
[API-UI](API-UI.md#markup-reference).

Two constructs are expanded while loading, so the runtime only ever sees ordinary elements:

- `repeat="scene.items" repeat-count="6"` clones the single child element six times. Each clone
  reads from its own small data source.
- `<TabView>` becomes a `TabStrip` of `TabHeader` elements followed by the panels, with a `Display`
  binding on each panel.

### Stylesheet cascade

For one element, matching rules are applied in order of specificity and then source order. Inline
`style=` is applied last. Nothing inherits from parent to child, so text size has to be set by a rule
that reaches the element itself; both sample sheets open with `* { font-scale: 0.375; }`.

There is no undo record. When a class toggles or `:hover` starts matching, the element is reset to
`Style` defaults, the cascade runs again, and bindings are re-applied. Anything C++ wrote directly
into `style()` on that element is lost. If the sheet contains any combinator rule, the reset covers
the whole subtree of the changed element's parent, because `.a:hover + .b` can reach a sibling
(`UIStyleSheet::RecascadeSubtree`).

## One frame

`UIWorld::Update` runs inside the render pass, because the pass is what knows the surface size. This
is the order for a frame with one document.

```mermaid
sequenceDiagram
    participant P as UIPass
    participant H as Host callback
    participant W as UIWorld
    participant D as UIAssetDocument
    participant U as UIDocument
    participant R as Renderer2D
    P->>R: BeginScreen
    P->>H: draw callback (r2d, w, h, dt)
    H->>W: SetPointer, SetKeyboard, SetNav
    H->>W: Update
    W->>W: publish input device, reconcile components, sort
    W->>U: choose the pointer target (Layout, HitTest)
    W->>D: Update (hot-reload poll), UpdateRepeats, UpdateTabs
    W->>D: binder UpdateToTarget
    W->>U: AdvanceTime, Layout
    W->>U: UpdatePointer
    opt this document owns the keyboard
        W->>U: UpdateKeyboard
        W->>D: PageTabs
        W->>U: UpdateNav
    end
    W->>D: PublishToSources, RestyleInteractive
    W->>D: binder UpdateToTarget again
    opt a box may have changed
        W->>U: Layout again
    end
    H->>W: Draw
    W->>U: Draw, one layer band per document
    U->>R: quads, boxes, text, clip rects
    P->>R: End (sort, batch, upload)
```

Three details of the order matter:

- Bindings run before layout, so a changed label is measured at its new width.
- The second binder pass lands a tab switch or class toggle in the same frame as the click.
- The second layout runs only when a restyle, a binding or a scroll could have moved a box.

### Layout and scaling

`UIDocument::Layout` pushes each `Style` into a yoga node, solves, measures scroll ranges and reads
back absolute rectangles in real surface pixels. Yoga is hidden behind an opaque `void*` in
`Engine/src/ui/UIElement.h`, so no other file depends on it.

Authored pixels are multiplied by one scale factor at that point and nowhere else.
`ComputeUIScale` returns 1 in `Constant` mode. In `ScaleWithScreen` mode it interpolates between the
width ratio and the height ratio in log space, by `match`, clamped to 0.05 to 20. Percentages are not
scaled, because their parent already was.

### Bindings

`text="HP {scene.hp:0}"` compiles once into a `UITextTemplate`. `UIBinder` resolves each hole to a
source and a property index, then compares integer versions every frame.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    G["Game code<br/>src.SetInt"] -->|"bumps version"| S["UIDataSource"]
    S -->|"UpdateToTarget"| B["UIBinder entries"]
    B -->|"text, style, if,<br/>classes, value"| E["UIElement"]
    E -->|"UpdateToSource<br/>push-*, bind-value"| S
    E -->|"on-click fires"| A["Named action"]
    A --> G
```

The change test is per source, not per property. One polled property (`Observe` with the default
`Notify::Poll`) makes every binding on that source re-apply every frame.

Documents loaded by `UIWorld` see the world's shared source as `scene`. `UIWorld` passes no bind
callback, so a C++ handler attached to one of its elements disappears on hot reload. Use a named
action (`on-click="scene.play"`) instead.

### Repeat pools and tabs

A repeat is a window, not a list view. The number of elements is fixed at load; the pool slides them
over the data by copying row values into slot sources. It refreshes when the list source, the list
version or the offset changes.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    L["UIList inventory<br/>12 rows"] --> P["UIRepeatPool<br/>offset 3, count 4"]
    P --> S0["slot 0: row 3"]
    P --> S1["slot 1: row 4"]
    P --> S2["slot 2: row 5"]
    P --> S3["slot 3: row 6"]
    S0 --> E0["element clone 0"]
    S1 --> E1["element clone 1"]
    S2 --> E2["element clone 2"]
    S3 --> E3["element clone 3"]
```

Each slot also publishes `$slot`, `$index`, `$count` and `$present`. A slot with no row is hidden by a
generated `$present` binding. `UITabView` works the same way with flags: it publishes the selected
index and one boolean per tab, and generated bindings show the matching panel.

## Input, focus and events

The host supplies three snapshots per frame; the UI never reads a device. `UIWorld` sends them to at
most two documents. The pointer goes to the topmost interactive document with an element under it.
Keyboard and navigation go to the first document that has focus, or to the pointer's document when
none has.

Pointer, wheel, key and text events bubble from the hit or focused element to the root, and
`StopPropagation` stops the walk. Enter, leave and focus events do not bubble. Built-in behaviour is a
default action that runs after dispatch, so a handler can claim the wheel or a key first.

A held button can be captured. While captured, the drag continues outside the element and ordinary
pointer dispatch is skipped.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> None
    None --> ScrollThumb: press on a<br/>scrollbar thumb
    None --> ScrollTrack: press on a scrollbar<br/>track, pages once
    None --> Slider: press on a slider
    ScrollThumb --> None: button up
    ScrollTrack --> None: button up
    Slider --> None: button up
    ScrollThumb --> None: element removed
    ScrollTrack --> None: element removed
    Slider --> None: element removed
```

A key press is offered to each consumer in turn, and the first that wants it ends the search.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    K["Key press"] --> E{"KeyDown handler<br/>stopped it?"}
    E -->|yes| X["Done"]
    E -->|no| C{"Clipboard chord<br/>or text edit?"}
    C -->|yes| X
    C -->|no| S{"Focused slider,<br/>arrow on its axis?"}
    S -->|yes| X
    S -->|no| P{"Page keys and<br/>a scroller?"}
    P -->|yes| X
    P -->|no| N["Enter activates,<br/>Escape is Back,<br/>arrows move focus,<br/>Tab cycles focus"]
```

`focus-scope="true"` marks a panel that traps focus while it is visible and restores the previous
focus when it closes. Directional moves pick the nearest focusable element geometrically
(`UIDocument::FocusMove`).

WASD and the pad arrive through `UINavSynth`, which turns named input actions into `UINavState`. The
arrow keys arrive as ordinary key events. They are deliberately not bound to the nav actions in
`Engine/src/core/InputMap.cpp`; binding them would move focus twice per press.

## Painting

`UIDocument::Draw` walks the tree and emits, per element: fill, image, selection and caret, text,
children, then scrollbars. Children draw one layer higher. Each document starts 64 layers above the
one below it.

`Renderer2D` records everything, then sorts by layer and submission order in `End`, and flushes when
the texture, the clip rectangle or the quad kind changes, or at 4096 plain or 512 rounded quads.
Rounded, bordered and gradient boxes use a second shader. If that shader is missing they fall back to
plain rectangles.

`UIPass` is the last pass the OpenGL `Renderer` adds, after FXAA. The UI is therefore never bloomed,
graded or anti-aliased. The pass does nothing when no callback is set or the sprite shader failed to
load. See [Rendering-OpenGL](Rendering-OpenGL.md).

## Where the UI does and does not draw

`Renderer2D` draws through OpenGL (`UIPass`) in OpenGL hosts and through `Renderer2D::InitRHI`
(`IRHIBackend::Execute2DOverlayPass` + `Exported/Shaders/sprite2d_vk.slang`) in native Vulkan hosts.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A{"Which host?"} -->|Player| B{"Native Vulkan?"}
    A -->|"Editor Game view"| C{"Native Vulkan?"}
    B -->|no| Y1["UI & modes draw via<br/>OpenGL UIPass"]
    B -->|yes| Y3["UI & modes draw via<br/>Vulkan Renderer2D::InitRHI"]
    C -->|yes| Y4["UI & modes draw via<br/>Vulkan Renderer2D::InitRHI"]
    C -->|no| E{"Vulkan RT ticked, and no<br/>mode owns the screen?"}
    E -->|no| Y2["UI & modes draw via<br/>OpenGL UIPass"]
    E -->|yes| N3["3D Vulkan RT only<br/>(untick RT or use Editor --vulkan)"]
```

- **Player, native Vulkan (`Player --vulkan`).** `Player/src/PlayerMain.cpp` loads `Font::LoadFromFileRHI`,
  binds `UITextureCache::SetRHIBackend`, initializes `Renderer2D::InitRHI`, and runs the shared UI &
  game-mode callback directly over `VulkanRayTracingRenderer::OutputTexture()` before presenting.
- **Editor, native Vulkan (`Editor --vulkan`).** `Editor/src/EditorGameView.cpp` composites `UIWorld`
  and active `IGameMode` overlays onto `gameVkRtRenderer_.OutputTexture()` using `Renderer2D::InitRHI`.
- **Editor, OpenGL, with the Game view's "Vulkan RT" box ticked.** The OpenGL host keeps GL font and
  texture handles, so ticking Vulkan RT in the Game panel displays the 3D ray-traced image without
  HUDs (modes that own the screen automatically switch back to OpenGL). Run `Editor --vulkan` or
  untick Vulkan RT to preview HUDs alongside the Game view.

Native Vulkan is chosen by `--vulkan` or by `"renderBackend": "Vulkan"` in the project settings, when
the backend and the Slang compiler are available. Do not confuse `Renderer::SetUIDraw`, which this
page is about, with `Application::SetUIDraw`, which is the editor's ImGui hook.

## Limits and gotchas

- **Loose files first, `.pak` fallback.** Markup, stylesheets, fonts and images check loose files on
  disk first (enabling live hot-reload in the editor) and fall back to `VirtualFileSystem::Global()`
  when `Player` mounts a `game.pak` archive. Path containment (`PathIsContained`) still runs before
  opening markup, stylesheets, or referenced images.
- **ASCII glyphs only.** `Font` bakes codepoints 32 to 126. Other characters are accepted by text
  fields and stored correctly, but draw nothing and take no width. Decoding errors become U+FFFD,
  which is not baked either.
- **`left` and `top` need `position: absolute`.** On a relative element they do nothing. On an
  absolute one all four insets are sent, each defaulting to 0, so a lone `right: 0` does not
  right-align.
- **Resetting to `auto` is incomplete.** `min-*` and `max-*` lengths, and the insets of an element
  that stops being absolute, are not cleared in yoga. A state rule that sets one keeps its effect
  after the state ends. Set the value in the base rule too.
- **Sliders send no pointer events for a mouse press**, and never `ValueChanged`. Observe the bound
  value instead.
- **Clicking in a multi-line field** uses only the horizontal position and measures from the start of
  the text, so the caret lands wrongly below the first line. There is no drag selection.
- **An element with zero width or height hides its subtree**, even children that would overflow it.
- **Set clipboard handlers and converters before the first `Update`.** `UIWorld` copies them into a
  document when it loads. Later additions reach only documents loaded afterwards.
- **`UIWorld::errors()` lasts one `Update`.** Errors are also printed to the console with a `[UI]`
  prefix.
- **`hud.cxml` is not in a scene.** `Editor/src/Exported/menu.json` uses `menu.cxml`. The HUD sample is
  used only by tests; add a UI Document component to see it.
- **Main thread only.** The scale and the measuring font are file-level globals during a pass, and
  drawing needs the GL context.

## Changing this system

| Task | Touch | Tests |
|---|---|---|
| Add a style property | `UIStyle.h`, `UIDeclaration::Prop`, `kProps` and `ApplyTo` in `UIStyleSheet.cpp`, then `pushStyle` or `draw_` in `UIElement.cpp` | `tests/test_ui_stylesheet.cpp`, `tests/test_ui_layout.cpp` |
| Add a markup attribute | `UIMarkup.cpp` | `tests/test_ui_markup.cpp` |
| Add an event type | `UIEvent.h`, the dispatch site in `UIElement.cpp`, the `on-*` map in `UIMarkup.cpp` | `tests/test_ui_input.cpp` |
| Change focus or navigation | `UIElement.cpp`, `UINav.h`, `UINavSynth.h` | `tests/test_ui_focus.cpp`, `tests/test_ui_nav.cpp` |
| Change scrolling | `measureScroll_`, `UpdatePointer` in `UIElement.cpp` | `tests/test_ui_scroll.cpp` |
| Change bindings or repeats | `UIBinding.cpp`, `UIRepeatPool.cpp` | `tests/test_ui_binding.cpp`, `tests/test_ui_twoway.cpp`, `tests/test_ui_repeat.cpp` |
| Change batching | `Renderer2D.cpp` | `tests/test_renderer2d.cpp`, `tests/test_ui_pass.cpp` |

Keep these true:

1. Multiply an authored length by the scale in `pushStyle` or through `sx_`, never anywhere else.
2. Every structural change to a tree must bump `UIElement::structureEpoch`. The binder and the styler
   cache raw element pointers and re-collect when it moves.
3. A failed load must leave the running document usable.
4. Reject what is not supported. A silently ignored attribute or property costs the author an hour.
5. A path from a file goes through `PathIsContained` before it is opened.
6. Hosts convert device units; `UIDocument` owns the behaviour. The Game view and the player must not
   disagree about a notch or a key.

## Related pages

- [API-UI](API-UI.md): every type, attribute and property
- [UI manual](../manual/ui.md): authoring guide with examples
- [Rendering-OpenGL](Rendering-OpenGL.md) and [Vulkan-Ray-Tracing](Vulkan-Ray-Tracing.md): the two render paths
- [Frame-Lifecycle](Frame-Lifecycle.md): where the render pass sits in a frame
- [ECS-and-Scene](ECS-and-Scene.md): components and scene files
- [Editor](Editor.md): the Game view and the Inspector
- [Fighter-Modes-and-Presentation](Fighter-Modes-and-Presentation.md): game modes drawn from the same callback
