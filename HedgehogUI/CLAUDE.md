# HedgehogUI (static lib, namespace `HUI`)

Game UI layout, text and hit testing as plain data and free functions; no ECS, no renderer. HedgehogExtract's
`ExtractUi` and the engine's `UiSystem` use it. Uses HedgehogExtract's `UiDrawList` and ContentLoader's `LoadedFont`
header-only, so the renderer reads UI without depending on this module.

- `api/RectTransform.hpp`: anchors as fractions of the parent, (0, 0) its top-left, **y down**; `ResolveRect`
  top-down; `CanvasScaler` (`ConstantPixelSize`, or `ScaleWithTargetSize` from a reference resolution blending width
  and height in log space).
- `api/UiDraw.hpp`: `AppendQuad` batches into the last command when texture and scissor match and the 16-bit vertex
  range has room; drops quads with no area or outside the scissor.
- `api/TextLayout.hpp`: UTF-8 over a baked font (missing codepoint or bad byte draws the fallback glyph), line
  breaking with wrap, alignment, pixel-snapped origins. It walks lines twice rather than storing them, so it allocates
  only as the draw list grows.
- `api/UiHitTest.hpp`: targets in draw order; the last under the pointer wins and a non-interactable one blocks what
  is under it; `FindNavigationTarget` for keyboard/gamepad focus.

Tests: `UiTest`, with a synthetic font with round metrics and a counting `operator new`.
