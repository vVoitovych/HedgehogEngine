# CLAUDE.md

HedgehogEngine is a C++20 game engine on Windows x64: Vulkan through its own RHI, an ImGui editor, Lua gameplay,
Jolt physics, Recast navigation, miniaudio. The `Editor` executable is the development entry point; `Game.exe` is
what a packaged game runs. This file holds the rules for the whole repository. Each module folder has its own
`CLAUDE.md` with that module's types, invariants and tests; read it before changing the module.

## Workflow

Every change is a Jira ticket in project `HE` with one layer label (`core`, `api`, `feature`, `tooling`) and lands as
one pull request on `master`. **Read `WORKFLOW.md` before starting work.** The pipeline:

| Command | Does |
|---|---|
| `/plan <idea>` | researches, drafts an epic and layered tickets, waits for approval, creates them in Jira |
| `/work [epic]` | for each unblocked ticket: branch, implement with tests, commit, run `/gates`, open the PR, merge if allowed |
| `/gates` | runs the gates for the current branch's ticket and the `reviewer` agent, fixes Critical/High findings (unless `--no-fix`), prints a PR-ready result; never pushes |
| `/ship` | Claude Code's built-in: commit, push, open the PR, review, watch it. Run `/gates` first and paste its result into the PR |
| `/docs [epic]` | updates Confluence space `HE` (and in-repo docs) once an epic's tickets have merged |

Branch `<epic>/HE-<n>-<slug>`; commit subjects and PR titles `HE-<n>: <imperative summary>` (a hook and the
`Ticket check` CI job enforce it). Before any PR is opened, by whatever means, the gates in WORKFLOW.md for the
ticket's label must pass.

## Commands

Run from the repository root unless noted. Output goes to `Binaries/windows-x86_64/<Debug|Release>/`.

```
Scripts\UpdateSubmodules.bat             init and update every submodule (once, and after submodule changes)
cd Scripts && SetupWindows.bat           generate HedgehogEngine.sln (VS 2022) and install the git hooks;
                                         uses relative paths, so run it from Scripts\
Scripts\SetupWindows2026.bat             the same for VS 2026 (vs2022 action with --msvc-toolset=v145); any folder
Scripts\Build.bat [Debug|Release]        build the solution (default Debug); MSBuild found via vswhere
Scripts\RunTests.bat [Debug|Release]     module-boundary check + its self-test, build, every test exe; nonzero on failure
Scripts\PackageGame.bat [project] [--no-pack]
                                         Release build, Cooker --package --all-scenes into Build\<name>\ (content
                                         in Game.hpak; --no-pack: loose); runs it 120 frames and checks the archive
```

Editor modes (all take `--project <folder or Project.yaml>`; a scene argument may come anywhere after its flag):

```
Editor.exe --smoke-test [frames]             120 frames, nonzero on any Vulkan validation error
Editor.exe --smoke-test [frames] --switch-project <folder>   rebuilds the editor on another project and back
Editor.exe --game-mode [frames] [scene.yaml] renderer as a game runs it, no ImGui (fails if an ImGui context exists)
Editor.exe --benchmark [frames] [scene.yaml] Release only: Play, 120 warm-up + 600 measured frames, per-pass CPU/GPU ms
Editor.exe --no-imgui-viewports              keep ImGui windows inside the main window
Game.exe [--frames N] [--project <folder>]   plays the project's startup scene
Cooker.exe --project <p> --out <o> [--scene assets://...]... [--package [--no-pack]] [--all-scenes] [--no-compress-textures]
           [--binaries <dir>] [--engine <dir>] [--glslc <exe>]
```

Scene names are files under the project's `Assets/Scenes/`. With no `--project`, every tool in the dev tree uses
`Projects/FeatureTest` (its scenes are listed in `Projects/FeatureTest/README.md`); the interactive editor opens the
most recent project instead. After editing any `Build-*.lua`, regenerate with the Setup script you use.

Renderer, RHI or shader change: run `--smoke-test` and `--game-mode` (Debug, needs a Vulkan GPU). CI has no GPU and
no build job: build, tests and GPU checks are local. CI runs `Ticket check` and `Module boundaries` only.

## Architecture

C++20 libraries, mixed static and shared, each `Module/Build-Module.lua` included from the root `Build.lua`; third-party
paths live in `Dependencies.lua`. Dependencies flow strictly upward:

```
Game.exe            HedgehogRuntime and below; never ImGui
Editor.exe          owns ImGui (context, GLFW backend, RHIImGui); links everything below, CookerCore, DialogueWindows
Cooker.exe          CookerCore (static) -> HedgehogEngine, HedgehogSettings, EcsSerialization, FileSystem, bc7enc
HedgehogRuntime     (lib)  the editor-free game loop -> Engine, Extract, Scripting, Renderer, Input, Audio, Settings, Window
HedgehogScripting   (lib)  Lua + sol2 -> HedgehogEngine, ECS, EcsSerialization, Input, Audio, Animation, LuaDebug
HedgehogExtract     (lib)  ECS -> RenderScene -> ECS, HedgehogEngine, HedgehogUI, HedgehogNavigation
HedgehogEngine      (DLL)  context, components, systems, scenes -> Common, Settings, Window, ContentLoader, Animation,
                           Input, Audio, Physics, Navigation, UI, Math, ECS, EcsSerialization, FileSystem, Logger
HedgehogRenderer    (lib)  render graph and passes -> RHI, Math, Settings, Window, ContentLoader, FileSystem
                           (headers only: HedgehogCommon, HedgehogExtract's RenderScene); never ECS, engine or ImGui
HedgehogPhysics     (DLL)  Jolt        HedgehogNavigation (DLL) Recast/Detour     HedgehogAudio (DLL) miniaudio
HedgehogAnimation, HedgehogInput, HedgehogUI, HedgehogLuaDebug (libs)   plain data and free functions
RHI (lib) Vulkan via Volk+VMA     RHIImGui (lib, editor only)     HedgehogWindow (DLL) GLFW
ECS, EcsSerialization, ContentLoader, HedgehogSettings, HedgehogCommon, HedgehogMath, FileSystem, Profiler, Logger (DLLs)
```

Hard rules:

- **Public vs private.** A module's `api/` is its include root for others; `src/` is private. A DLL exports with its
  `*_API` macro (`HEDGEHOG_ENGINE_API`, `ECS_API`, ...) on public methods only. Exceptions never cross a DLL boundary:
  fallible calls return `std::optional`/`bool`, `[[nodiscard]]`, and log at the point of failure.
- **Boundary rules**, enforced by `Scripts\CheckModuleBoundaries.ps1` (and its `-SelfTest`) in `RunTests.bat` and CI,
  on `#include` strings:
  1. no include reaches into another module's `src/`;
  2. nothing under `HedgehogRenderer/` includes `ECS/`, the engine module, `imgui.h` or `imgui_impl_*`;
  3. nothing under `HedgehogEngine/HedgehogEngine/` (tests included) includes Lua, sol2 or `HedgehogScripting/`;
  4. nothing under `HedgehogRuntime/` or `Game/` includes ImGui;
  5. only `HedgehogPhysics/src/` includes Jolt;
  6. only `HedgehogNavigation/src/` includes Recast or Detour;
  7. only `ContentLoader/src/` includes `ufbx.h`.
  A new rule goes into the script and its self-test together.
- **Gameplay is a component plus an `ECS::System`.** No plugin system, no parallel "gameplay interface". Engine
  systems register in `EngineContext` and run in ECS phases; gameplay logic in games is Lua.
- **No game-specific C++ in the engine.** An engine feature is general, has a test and a FeatureTest sample.
- **Files by mount, never by absolute path:** `engine://` (engine root, holding `Engine.yaml`), `shaders://`,
  `project://` (project root, holding `Project.yaml`), `assets://` (project `Assets/`), `player://` and `saves://`
  (per-user LocalAppData), `user://` (editor state). Engine runtime content is `engine://Content/...`. One asset is
  known by `FS::MakeAssetKey`, however its path is spelt.
- **Every executable and DLL** builds into one folder (`BinariesDir`), static libs and objects under
  `Binaries/Intermediates/`. A new project uses `targetdir (BinariesDir)` (exe/DLL) or `(IntermediatesDir)` (lib),
  `objdir (IntermediatesDir)`. A new DLL that `Game.exe` loads goes into `Cooker::GAME_RUNTIME_FILES`.
- **Third-party** code is under `ThirdParty/` as pinned submodules of forks; see `ThirdParty/CLAUDE.md`. Every
  shipped third-party library, font or sample asset needs an entry in `THIRD_PARTY_NOTICES.md`.
- Code follows `CODING_CONVENTIONS.md` (the only style authority) and `.clang-format`.

## Performance

Frame budget: **16.6 ms in Release** at the default window size. Weigh it in anything touching the frame loop,
passes, ECS iteration or per-frame allocation. **No optimisation without a before/after number** from
`Editor.exe --benchmark` in Release, quoted in the PR; the baseline and method are in `PERFORMANCE.md`. Per-pass rows
are CPU record times; GPU time is the `gpu avg ms` column. Tracy (0.13.1, `TRACY_ON_DEMAND`, localhost only) is linked in Release;
zones are `HH_PROFILE_ZONE("name")` from `Profiler/api/Profiler.hpp`.

## Testing

Tests use doctest. Test projects live in `<Module>/tests/` (HedgehogMath's in the root `HedgehogMathTest/`,
CookerTest in `Tools/Cooker/tests/`); each module CLAUDE.md names its test exe. Every test exe is listed in `Scripts\RunTests.bat`, which a new test project must be added to.
A test exe exits nonzero on failure; `--out=<file>` writes doctest's report to a file.

- Tests ship in the same change as the code. Test the public API; one fresh fixture per `TEST_CASE`.
- Shared helpers: FileSystem's `TempDir` (`FileSystem/tests/test_helpers.hpp`), ScriptingTest's `LogCapture`
  (`HedgehogScripting/tests/test_log_capture.hpp`, redirects `std::cout`, so it also swallows doctest failures; use
  `--out=`), ScriptingTest's `EngineWorld` fixture, ContentLoaderTest's `GltfBuilder`, and a counting global
  `operator new` in AnimationTest, UiTest, InputTest and NavigationTest for "allocates nothing" tests.
- GPU code is not unit-tested; it is covered by validation layers plus `--smoke-test`/`--game-mode`. The render graph
  is the exception: RenderGraphTest compiles it against fake RHI doubles, no Vulkan.
- Module CLAUDE.md files say what each test project links and any trick it needs.

## Where to find things

- `WORKFLOW.md` (process, gates), `CODING_CONVENTIONS.md` (style)
- `<Module>/CLAUDE.md` (module rules, invariants, tests); nested ones in large modules' subfolders
- `RENDERING.md` (renderer design), `PERFORMANCE.md` (benchmarks), `Docs/Assets.md` (asset formats),
  `Docs/FreeAssetSources.md`
- `Projects/FeatureTest/README.md` (sample scenes), `Templates/Empty` (new-project template)
- Confluence space `HE`: architecture pages and tutorials (https://viktoravoitovych.atlassian.net/wiki/spaces/HE)
