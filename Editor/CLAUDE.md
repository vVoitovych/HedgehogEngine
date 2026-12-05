# Editor (executable, namespace `Editor`)

The development entry point. Owns ImGui (context, GLFW backend, `RHIImGui` renderer); links nearly everything,
including CookerCore (Build Game) and DialogueWindows. Tool windows are in `Tools/CLAUDE.md`.

## Structure

- `main.cpp` + `Application` (`EditorApplication`): `Init` (engine, script system, audio with a device, settings,
  debugger, `user://` mount), `MainLoop`, `StepFrame` (input, game input, `UpdateContext`, script hot reload,
  extraction, render, ImGui platform windows), `Cleanup`. `Run` returns `RunResult { RequestedProject }`: switching
  projects tears the editor down and `main.cpp` builds a new one in the same process (so a debugger stays attached).
- Modes: interactive, `--smoke-test`, `--game-mode` (`GameMode.cpp`, a thin `GameRuntime` caller), `--benchmark`.
  Only the interactive editor reads or records the recent-project list and turns ImGui viewports on, so automated
  runs are reproducible.
- `EditorGui` (+ `EditorGui*.cpp` per area: content, prefabs, scene tools, terrain, particles, navigation): menus,
  hierarchy, inspector, content panel, console, toolbar, Scene and Game views.
- `Docking/`: the editor's own dock system (ImGui's docking is **not** used; its viewports are). All rectangles come
  from the ImGui-free `ComputeDockGeometry`, shared by drawing, drop zones and hit tests.
- `Panels/`, `Widgets/`, `Reflection/` (`RenderComponentGui`, reflected property rows), `Project/` (startup project,
  recent projects), `Platform/` (shell actions), `Resources/Icons` (Lucide icons, see its README).

## Rules

- **The inspector names no component type.** `DrawInspector` walks the registry's `GetInfosInOrder()`; a type gets a
  hand-drawn section only if keyed in `m_InspectorDrawers`, else the generic reflected section (header icon from
  `FindEditorIcon(desc.Icon)`, enabled checkbox from `EnabledProperty`, asset drops from `m_InspectorAssetDrops`). The
  Add Component menu is built from the same registry. A new engine component needs no editor code.
- Edits that change a transform publish `TransformChangedEvent` and mark prefab overrides stale, as inspector edits do.
- Drops and structural edits (delete, create prefab, instantiate) are applied **after** the frame's panels are drawn.
- File New/Open/Save, project switching and scene opening work in Edit mode only.
- Palette colours handed to ImGui outside the style go through `Theme::Resolve` (sRGB-to-linear when the swapchain is
  sRGB).
- Per-user state is `user://editor_settings.yaml` (layout, recent projects, tool settings), written to a `.tmp` and
  renamed; `imgui.ini` holds tool window places. Neither is in the repository.
- Views and input: the Scene and Game images each record the window they are drawn in; `GetSceneInputRegion`/
  `GetGameInputRegion` are in main-window coordinates, and a view floating in an outside window gets input polled from
  that window. `ImGuiIO::ConfigWindowsMoveFromTitleBarOnly` is on, so a drag on a view's image turns the camera
  instead of moving its window. The editor camera only moves while the Scene view has keyboard focus and no text field is edited; the
  game only gets input while the Game view does.
- A script's cursor request applies only while Playing with the Game view focused and not suspended (Escape suspends);
  the decision is the ImGui-free `Tools/CursorGate`.
- Keep logic ImGui-free where possible (`*Check`, `*Math`, `*Editing`, `*Layout` files) so EditorTest can cover it.

## Tests

`EditorTest` (`tests/`) compiles the Editor's ImGui-free sources directly (the executable cannot be linked;
`Build-Editor.lua` removes `tests/**` from the Editor). Add a new ImGui-free source to it when you test it.
