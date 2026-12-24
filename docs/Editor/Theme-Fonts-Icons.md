# Theme, Fonts & Icons

The visual language of the editor: the colour theme, the font stack, the two kinds of icons
(FontAwesome glyphs and PNG textures), and the `ImGuiEx` helpers panels use to draw with them.

---

## The theme: Lux Studio

All editor colours come from one table: `Colors::Theme` in `Core/Source/Lux/ImGui/Colors.h`. They
are `constexpr` `IM_COL32` values, built on the brand sheet's tokens in `Colors::Brand`, so the
palette is a single edit away.

The design: **neutral near-black surfaces separated by hairlines, with a single amber accent**. The
accent marks selection, focus and the primary action (Play). Teal (`signal`) means running, live or
succeeded. There are no gradients or shadows on panels, and controls have 3 px corners (4 px on popups) while docked surfaces stay square.

It is **dense**: a control is 20 px tall on a 23 px row, a toolbar is one row, and the title bar is
40 px (`EditorLayer::k_TitlebarHeight`), the Scene View toolbar 34 px, the icon rail 42 px wide and the status bar 22 px
(all in `EditorChrome.h`). A fill marks a control, never an outline, and rows carry no
dividers. The metrics live in `ImGuiLayer::SetDarkThemeV2Colors`; panels should not push their own.
The dock tab strip is 16 px taller than the font because the ImGui fork hard-codes that padding.

### The palette

| Token | Value | Role |
|---|---|---|
| `accent` / `highlight` | `#FFB224` / `#FFC861` | Selection, focus, primary action / its hover |
| `signal` | `#52D6C8` | Playing, live, succeeded |
| `titlebar`, `backgroundDark`, `propertyField` | `#0C0D0F` | Title bar and tab strips, wells (plots, canvases, code), input fields |
| `background`, `backgroundFooter` | `#15171A` | Panel surface |
| `backgroundPopup` | `#1B1E22` | Popups and menus |
| `groupHeader` | `#1C1F23` | Section headers, table headers |
| `button` / `backgroundHover` | `#22262B` / `#2B2F35` | Buttons / any hovered row or button |
| `borderSubtle` / `muted` | `#2B2F35` / `#4A4F57` | Hairline / stronger line. `muted` is too dark for text |
| `textBrighter`, `text`, `textCaption`, `textDarker` | `#EDEAE3`, `#D6D3CC`, `#9C9EA2`, `#7D8087` | Emphasis, body, labels, disabled and hints |
| `textWarning` / `textError` | `#F0A35A` / `#FF7A6B` | Warnings / errors |
| `barOverBudget` | `#96342E` | Timing bars over budget, behind light text |
| `selection` / `selectionMuted` | accent / accent α46 | Selected outline / selected row fill |
| `accentTabActive` / `accentSeparatorHovered` | accent at varying α | Pressed / hovered-separator tints |
| `axisX` / `axisY` / `axisZ` | coral / green / blue | Vector fields and the view gizmo |
| `chartCPU` / `chartGPU` | `#C98A10` / `#1FA394` | Timing series |
| `validPrefab` / `invalidPrefab` / `missingMesh` / `meshNotSet` | | Asset-status semantic colours |

### How the theme is applied

`ImGuiLayer::SetDarkThemeV2Colors()` (`Core/Source/Lux/ImGui/ImGuiLayer.cpp:438`) maps these tokens
onto ImGui's `ImGuiCol_*` style slots. It's called once in `ImGuiLayer::OnAttach` right after
`ImGui::StyleColorsDark()` (`ImGuiLayer.cpp:184`).

### How to modify the theme

- **Change the accent:** edit `accent` (and optionally `highlight`) in `Colors.h`. Because
  `selection`, `selectionMuted`, and the `accentTab*` tints all derive from the same amber, keep them
  in step (they are literal copies of the accent at different alphas — update them together).
- **Change a surface / text colour:** edit the token in `Colors.h`; every panel that references it
  updates automatically.
- **Remap a colour onto a different ImGui slot:** edit `SetDarkThemeV2Colors()`.
- **Live-tweak:** the header suggests turning the `constexpr`s into static members of a `Theme` class
  and adding a small ImGui window to adjust them at runtime — a known extension point, not yet built.

---

## Fonts

The editor uses a small, deliberate font stack. Fonts are registered **once**, in
`ImGuiLayer::OnAttach` (`ImGuiLayer.cpp:108`–`180`), through the `ImGuiEx::Fonts` API.

### The API

`Core/Source/Lux/ImGui/ImGuiFonts.h`:

```cpp
struct FontConfiguration {
    std::string FontName;        // the name you PushFont() by
    std::string_view FilePath;   // ttf path, relative to the working dir
    float Size = 16.0f;          // logical size (multiplied by the HiDPI scale at bake time)
    const ImWchar* GlyphRanges = nullptr;
    bool MergeWithLast = false;  // merge this face into the previous one (used for icons)
};

class Fonts {
    static void SetScale(float scale);            // HiDPI multiplier — before any Add()
    static void Add(const FontConfiguration&, bool isDefault = false);
    static void PushFont(const std::string& name);
    static void PopFont();
    static ImFont* Get(const std::string& name);
};
```

### The registered fonts

| Name | File | Size | Purpose |
|---|---|---|---|
| `Bold` | IBMPlexSans-Bold | 17 | `io.Fonts->Fonts[0]` — bold UI text |
| `Large` | IBMPlexSans-Regular | 22 | `Fonts[1]` — large headings |
| `Default` | IBMPlexSans-Regular | 16 | The default UI face (`isDefault = true`) |
| `FontAwesome` | fontawesome-webfont | 16 | **Merged into `Default`** (`MergeWithLast`) so icon glyphs render inline in normal text |
| `Medium` | IBMPlexSans-Medium | 17 | |
| `Small` | IBMPlexSans-Regular | 14 | |
| `ExtraSmall` | IBMPlexSans-Regular | 12 | |
| `BoldTitle` | IBMPlexSans-SemiBold | 16 | |
| `Mono` | JetBrainsMono-Medium | 14 | **Numeric readouts** — perf HUD, stats, console, ImPlot |
| `Display` | BricolageGrotesque-Bold | 18 | Wordmarks / large headers (LUX, BEAM) |

Sizes are ImGui line heights (ascent + descent), not em sizes: IBM Plex Sans at 16 is a 12 px em.

> **Order is load-bearing.** Several call sites index `io.Fonts->Fonts[0]` (= `Bold`) and `Fonts[1]`
> (= `Large`), and named lookups depend on the keys — so `Add` order must not change. `Mono` and
> `Display` are appended **after** the UI fonts specifically so the existing `Fonts[]` indices stay
> put (`ImGuiLayer.cpp:110`, `:165`).

> **Two registration sites, kept in lockstep.** Fonts are registered in `ImGuiLayer.cpp` (the live
> path) and also in the platform `VulkanImGuiLayer.cpp` (currently dormant but kept identical). If you
> change one, change the other.

### Using a font in a panel

```cpp
ImGuiEx::Fonts::PushFont("Mono");
ImGui::Text("%.2f ms", frameTime);
ImGuiEx::Fonts::PopFont();
```

Always pair `PushFont`/`PopFont` (the frame-end sanity asserts catch an imbalance). `ImGuiEx` also
has convenience wrappers `PushFontBold()` / `PushFontLarge()` (`ImGuiEx.h:67`, `:72`).

### HiDPI

`Fonts::SetScale(contentScale)` is called before any `Add`, so every glyph is baked at its physical
pixel size on HiDPI displays. The atlas is static, so this must happen before the first `Add` and
sizes cannot change afterwards (`ImGuiFonts.h:19`).

### How to add / change a font

See [Extending → Add a font](Extending.md#recipe-add-a-font). In short: drop the `.ttf` under
`Editor/Resources/Fonts/…`, add an `Add(FontConfiguration{…})` block **at the end** of the font block
in *both* `ImGuiLayer.cpp` and `VulkanImGuiLayer.cpp`, and `PushFont("YourName")` where you want it.

---

## Icons, kind 1: FontAwesome glyphs

FontAwesome is merged into the default font, so any string can contain an icon glyph. The glyphs are
`#define`d as `LUX_ICON_*` macros in `Core/Source/Lux/Editor/FontAwesome.h` (711 macros; codepoint
range `LUX_ICON_MIN` = `0xf000` .. `LUX_ICON_MAX` = `0xf307`).

```cpp
ImGui::Button(LUX_ICON_SEARCH "  Find");   // an icon then text, in one label
```

Commonly used across the editor: `LIST`, `TH_LARGE`, `SORT`, `STAR`, `STAR_O`, `PLUS`, `EYE`,
`EYE_SLASH`, `CUBE`, `FILE_O`, `FLOPPY_O`, `SEARCH`, `TIMES`, `COG`, `SUN_O`, `FILM`, `MAGIC`,
`TACHOMETER`, `PAINT_BRUSH`, `SLIDERS`, `VIDEO_CAMERA`, `MUSIC`, `CODE`.

**Use these for UI chrome** (toolbar buttons, chips, breadcrumbs) — they scale with the font, tint
with the text colour, and cost nothing to add. To find a glyph, search `FontAwesome.h` for a name.

---

## Icons, kind 2: `EditorResources` textures

Larger, full-colour icons (asset-type thumbnails, entity-type icons, window controls) are **PNG
textures** loaded into `EditorResources` (`Core/Source/Lux/Editor/EditorResources.h`).

- Every icon is an `inline static Ref<Texture2D>` field on the `EditorResources` class.
- `EditorResources::Init()` loads them all via `LoadTexture(relativePath, name, spec)`, which resolves
  paths under **`Resources/Editor/`** (e.g. `LoadTexture("Icons/Camera.png", …)` →
  `Resources/Editor/Icons/Camera.png`) and fatally errors if a file is missing
  (`EditorResources.h:336`).
- Categories: **Generic** (gear, plus, pencil, search…), **Icons** (entity/component types —
  Camera, DirectionalLight, RigidBody, MeshCollider…), **Viewport** (play/pause/stop/simulate/move/
  rotate/scale), **Window** (minimize/maximize/restore/close), **Content Browser** (folder + per-file
  -type icons: FBX, OBJ, GLTF, WAV, MP3, CS, PNG, Material, Scene, Prefab…), **Node Graph**, and a
  few **Textures** (checkerboard, shadow).

Use these when you need a colourful, recognisable icon that a font glyph can't convey — chiefly asset
and entity thumbnails.

### How to add a texture icon

See [Extending → Add an icon](Extending.md#recipe-add-a-texture-icon). In short: put the PNG under
`Editor/Resources/Editor/<Category>/`, declare the `Ref<Texture2D>` field, load it in `Init()`, and
`.Reset()` it in `Shutdown()`.

---

## The `ImGuiEx` drawing helpers

Panels rarely call raw ImGui for styling — they use `ImGuiEx` (`Core/Source/Lux/ImGui/ImGuiEx.h`,
`ImGuiUtilities.h`, `ImGuiWidgets.h`). The ones you'll use most:

### RAII scoping (never leave the stack unbalanced)

```cpp
ImGuiEx::ScopedColour  c(ImGuiCol_Text, Colors::Theme::accent);   // pushes; pops on scope exit
ImGuiEx::ScopedStyle   s(ImGuiStyleVar_FrameRounding, 4.0f);
ImGuiEx::ScopedColourStack cs(ImGuiCol_HeaderHovered, a, ImGuiCol_HeaderActive, b);
```

These push on construction and pop on destruction, so an early `return` can't leak a colour/var onto
the stack — which the frame-end sanity asserts would otherwise trip on. Prefer them over manual
`PushStyleColor`/`PopStyleColor`.

Utility: `ImGuiEx::ColourWithMultipliedValue(colour, multiplier)` derives a lighter/darker shade of a
theme colour (`ImGuiUtilities.h:215`) — used to build hover/active variants without new hardcoded
colours.

### The property grid

The standard "label on the left, editable value on the right" rows:

```cpp
ImGuiEx::BeginPropertyGrid();
ImGuiEx::Property("Speed", speed, 0.0f, 100.0f);         // float/int/bool/string overloads
ImGuiEx::PropertyDropdown("Mode", count, &selected, getName);
ImGuiEx::PropertyColor("Tint", color);
ImGuiEx::EndPropertyGrid();

if (ImGuiEx::PropertyGridHeader("Section"))  { /* collapsible section */ }
```

`Property` has overloads for `bool`, all int widths, `float`, `std::string`, `char*`, etc.
(`ImGuiEx.h:281`+). Most take a `doPushUndo` flag (default true) so edits register in the undo stack.

> **Watch out (the transform-panel bug):** `Property(const char* label, …)` draws the label as visible
> `ImGui::Text`. Passing a hidden `"##X"` label to it prints `##X` literally and it manages its own
> item width. For a bare drag field with a hidden label, call `ImGui::DragFloat("##X", …)` directly —
> see [Panels → Scene Hierarchy](Panels.md#scene-hierarchy--inspector).

### Search widget

`ImGuiEx::Widgets::SearchWidget<N>(buffer, hint, &focus)` (`ImGuiWidgets.h:83`) — the themed search box
used by the Content Browser and available for any panel that needs a filter.
