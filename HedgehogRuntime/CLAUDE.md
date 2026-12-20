# HedgehogRuntime (static lib, namespace `Runtime`) and Game

The editor-free game loop. `Game/` (`Game.exe`: a console in Debug, a window in Release) and the Editor's
`--game-mode` (`Editor/GameMode.cpp`) are thin callers of `GameRuntime`. **Never ImGui** here or in `Game/`
(boundary rule 4); `--game-mode` fails if an ImGui context ever exists.

## GameRuntime (`api/GameRuntime.hpp`)

- `RuntimeDesc`: `ScenePath` (empty: the project's `startup_scene`, else `FallbackScenePath`), `MaxFrames` (0 = until
  the window closes), `FixedFrameTime` (nullopt = real time clamped to `MAX_FRAME_TIME` 0.25 s), `SettingsPath`,
  `ProjectPath` (read, never written), `EditorSaves`, `UseProjectWindow`, `Mounts`.
- `Init` order matters: read the project through `project://` alone (it may describe the window), build the engine and
  window, mount, register the script system, start audio with a device, set the saves folder, load settings
  **before** the renderer is built, load the scene, `Play`, build the `Renderer`.
- `RunFrame`: input (whole window as the game view), `UpdateGameInput`, `UpdateContext`, extraction, `SyncResources`,
  `RenderFrame`. Returns false once `MaxFrames` ran, the window closes, or a script called `Application.quit()` (that
  frame completes). Applies the script's cursor request when it changes.
- `Shutdown` (and the destructor, safe twice): stop Play, restore the cursor, clean up renderer then engine.
- With `UseProjectWindow` (Game.exe only): project window title/size/fullscreen, vsync as the present mode,
  `window.max_fps` through `FrameLimiter` (timer then spin for the last millisecond), player settings from
  `player://player_settings.yaml` applied before the window and re-applied when their version moves.

## Game.exe

`Game.exe [--frames N] [--project <folder>]`. A `Game.hpak` (`FS::PACKAGE_ARCHIVE_NAME`) beside the exe is the
whole game: `main` opens it and calls `FS::SetPackageArchive` before `GameRuntime::Init`, so every mount reads from
it and no content file is needed on disk. A present but unreadable archive exits nonzero and never falls back to loose
files, and `--project` beside one is refused. Without one, the project is the nearest `Project.yaml` above the exe (a
package), else the dev tree's `Projects/FeatureTest`, or `--project` (set through `FS::SetProjectRootDirectory`, so
engine files still come from the engine root). Exits nonzero if the game does not start or on any Vulkan validation
error. Logs average FPS on shutdown.
A packaged `Game.exe` carries its game's `FS::PackKeys` as a language-neutral `RCDATA` resource
(`Game/EmbeddedKeys.hpp`, written by packaging). With keys, `Game.hpak` opens only with
`PackArchive::Open(path, PackKeys)` (signed for this game; never the encryption-only or plain overloads, which would
take an archive re-sealed without its signature), and a missing, plain, encrypted-only, foreign or changed archive,
malformed keys, or `--project` exit nonzero. Without keys (the exe the engine builds) the rules above apply: a plain
archive or loose files. `ChooseGameContent` (`Game/GameContent.hpp`) decides; GameTest (`Game/tests/`) tests it,
and reads a key resource from its own exe (`test_keys.rc`).
A packed game starts no Lua debugger even when `lua_debugger.enabled` is set (`StartScriptDebugger` refuses, with one
warning); loose packages and the dev tree keep it.

`--game-mode` passes a fixed 1/60 s `FixedFrameTime`, so its runs are reproducible.

Tests: `FrameLimiter` is tested in HedgehogEngineTest (`test_frame_limiter.cpp`, which compiles the source
directly) and the content choice in GameTest; the rest is covered by `--game-mode` and `PackageGame.bat`'s 120-frame
run.
