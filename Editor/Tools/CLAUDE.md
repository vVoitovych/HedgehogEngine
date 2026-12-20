# Editor tool windows

Each tool is a window class plus, where it has logic, an ImGui-free model that EditorTest covers. Every tool that edits
a file follows the same pattern: New / Open... / Save (Ctrl+S) / Save As... through `DialogueWindows`, an
unsaved-changes prompt (Save, Discard, Cancel), a file that does not parse leaves the window unchanged with the reason
in its toolbar, and the engine hot-reloads the saved file within a second.

- **RenderGraphEditor/**: draws and edits `.graph` files on imgui-node-editor. Edits are `GraphAsset` operations
  (`GraphEditing`), checked every edit with `Renderer::DiagnoseGraph`, saved through `GraphAssetWriter`; node positions
  in `<name>.graph.layout`. A picked file is named by `MakeGraphReference` (engine graph name, else a virtual path,
  else absolute). `RenderGraphEditorStyle.hpp`'s `ApplyCanvasTheme` is shared with the animator editor.
- **AnimatorControllerEditor/**: `.animctrl` on the same canvas. `ControllerEditing` free functions keep indices
  consistent so an edit of a valid controller stays valid (renames follow into transitions, speed and blend
  parameters; deletes remove dependants; retypes fix operators). Layout in `<name>.animctrl.layout`. During Play the
  selected animator's state is highlighted.
- **ParticleEditor/**: a form over a copy of a `.particle` effect; `ParticleEditing` (emitter list edits remapping
  sub-emitters, refusing cycles) and `CurveEditing` (curve and gradient keys). A valid unsaved edit previews live
  through `ParticleEffectContainer::SetOverride`; cleared on save, discard or open.
- **Terrain/**: `TerrainEditing` (resample, height scale) and `TerrainBrush` (raise, lower, smooth, flatten, paint;
  paint keeps the four splat weights summing to 255). Sculpting is Edit mode only and withholds the pointer from the
  camera and picking.
- **Profiler/**: the Profiler window turns the recorder on while open. ImGui-free analysis: `ProfilerAnalysis`
  (category times, top zones, timeline layout, GPU thread from the renderer's timeline, rendering counters),
  `ProfilerHierarchy` (hierarchy and inverted trees reusing storage), `TimelineView` (zoom and pan), `ChromeTrace`
  (export for Perfetto). GPU and Rendering modules turn per-command GPU timing on only while shown.
- **InputActionsWindow**: edits a copy of the project's input actions; Listen uses `FindNewPress`.
- **ProjectSettingsWindow**, **NewProjectWindow** (`NewProjectCheck` decides when Create is enabled),
  **BuildGameWindow** (calls `Cooker::PackageGame`; `GameBinaries` picks the Release binaries folder or warns; "Pack
  content into Game.hpak", on by default, shows the `<output>.cook` staging folder, and `BuildGameCheck` refuses a drive
  root while it is on),
  **ShaderWindow**, **PipelineWindow**, **VertexDescriptionWindow**.
- **CursorGate**: when a script's cursor request applies in the editor.
