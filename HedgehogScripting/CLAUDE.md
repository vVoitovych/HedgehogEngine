# HedgehogScripting (static lib, namespace `HedgehogScripting`)

Lua 5.4 gameplay, the only module that runs scripts (the engine stores `ScriptComponent` data only). Links
HedgehogEngine, ECS, EcsSerialization, HedgehogInput, HedgehogAudio, HedgehogAnimation, HedgehogLuaDebug, Lua,
yaml-cpp; sol2 header-only. Builds with `/bigobj`. The user-facing API is documented in Confluence (Tutorials:
"Scripting gameplay in Lua") and by `ScriptingTest`.

## Hard rules

- **Include sol2 only through `api/Sol.hpp`**: it sets `SOL_USING_CXX_LUA 0` (Lua compiled as C), full safeties in
  Debug and safe calls/usertypes in Release (a wrong argument is a script error, never a crash), and opts
  `HM::Vector3` out of container detection.
- **No exception leaves the library.** Every Lua failure is logged once and handled.
- **Handles never hold pointers into component storage.** `ScriptEntity { Id, Generation }` is valid while alive with
  that generation; `ScriptComponentRef<T>` looks its component up on every access. A stale handle is a script error
  naming id and generation.
- Asset paths from scripts go through `Bindings::ToAssetPath`: only under `assets://`; another mount, a drive, a rooted
  path or `..` is a script error.
- Side-effecting calls outside Play (audio, saves, physics pushes, prefabs, scene loads, cursor, quit, input
  rebinding, player settings) do nothing and log **one** warning per kind. A script's top level also runs in Edit when
  the editor describes it, so this matters.

## ScriptSystem (`api/ScriptSystem.hpp`)

Built only by `RegisterScriptSystem(EngineContext&, scriptFiles)`; the Editor, `GameRuntime` and tests call it.
Signature `ScriptComponent + TransformComponent`.

- One sandboxed `sol::state` (`src/Sandbox.hpp`: base, math, string, table, coroutine, utf8, `os.clock/time`; no io,
  debug, package, require, dofile, loadfile; text-only `load`; `print` goes to the Logger). Every protected call gets a
  traceback.
- Each file compiles once per Play into a class (the global named by the file stem) over the base
  `engine://Content/Scripts/Base/ActorScript.lua`. Each entity gets its own environment (top-level globals are per
  entity, methods shared) and `self = Class:new()`.
- Lifecycle per entity: OnStart (once, first enable), OnEnable, OnFixedUpdate, OnUpdate, OnDisable, OnDestroy (exactly
  once, through a chained `ScriptComponent` removal callback; a removal during the entity's own call is deferred).
  Entities run in id order. An error in OnStart/OnEnable/OnUpdate/OnFixedUpdate or a load failure **faults** the
  script until the next Play; others carry on.
- Declared properties: a top-level `Properties` table (short or long form) read at compile time; values come from the
  component when name and type match, else the default (one warning). `DescribeScript(path)` compiles a throwaway class
  for the inspector, running no method. `PushProperties` applies live inspector edits.
- Events (`src/ScriptSystemEvents.cpp`): `Events.subscribe/publish/unsubscribe`, queued and dispatched after every
  script's OnUpdate, so no handler runs inside another script's call and a republish waits for the next frame. Engine
  events (UI clicks, physics contacts, animation, scene and save loads, nav arrival) are forwarded through
  subscriptions kept in `m_BusSubscriptions`; physics events also call the entity's own `OnCollisionEnter` etc.
- Coroutines (`startCoroutine`, `wait`, `waitFrames`, `waitUntil`), resumed after OnUpdate; `wait` uses scaled time.
- Hot reload (`ReloadChangedScripts(ecs, now)`, editor only, at most once a second): a changed class recompiles and
  each script swaps `self` with its state deep-copied (functions dropped), then `OnReload`. A file that no longer
  compiles keeps the old class and logs once.
- Saves: registers the `Scripts` and `GameState` sections. Only plain data converts (nil, bool, numbers, strings,
  tables with string/integer keys, `Vector3`, `Quat`, entity handles; depth 32). A non-convertible value drops that
  script (or that `GameState` key) with one error naming where. Loaded scripts get OnMigrate/OnLoad in place of OnStart.
- `OnUnregister` ends scripts as Stop does, drops every bus subscription and the save sections, so nothing reaches the
  system afterwards.

## Bindings (`src/Bindings/`)

One file per area: math (`Vector3`, `Quat`), log, entity and transform, components (light, camera, mesh, animator),
registry components (`getComponent(key)` for any registered type, re-looked-up on every access), audio, UI, physics,
particles, navigation, save, scene, prefab, time, input, application, cursor, player settings. A new engine component
needs no binding to be reachable (registry access); add a hand-written one only for side effects (events, loading,
rebuilds). Writes go straight to the ECS and publish the same events the editor would.

## Timing that scripts can observe

- Physics events and UI clicks reach scripts the **same** frame (published before OnUpdate); `AnimationFinished`,
  `AnimatorStateChanged`, `SceneLoaded` and `GameLoaded` the **next** frame (published after the hooks).
- `Time.timeScale` written by a script applies from the next frame: the frame's steps and scaled dt are fixed before
  scripts run.
- Master and bus volumes set by scripts are engine runtime state: they survive Stop (a muted bus stays muted in the
  editor) and are never saved.
- `Physics.gravity` written by a script lasts until the next Play, which applies the settings again.

## Debugger

`StartScriptDebugger(...)` returns nullptr unless `lua_debugger.enabled`, and always while a package archive is set (a
packed game; one warning), so every host is covered. The host calls `Pump()` once a frame on the game thread, once
more after Stop, and resets it before the engine at teardown (Editor and runtime alike). See
`HedgehogLuaDebug/CLAUDE.md`.

## Tests

`ScriptingTest` (`tests/`): `test_engine_world.hpp`'s `EngineWorld` (an `EngineContext` with the script system over a
temp `assets://` and `engine://`; `Frame(dt, gameInput, viewSize)`, `RewriteScript` moves the write time on) and
`test_log_capture.hpp`'s `LogCapture` (redirects `std::cout`: run `ScriptingTest.exe --out=<file>` to read a failure).
`test_feature_test_scenes.cpp` plays **every** FeatureTest scene for 120 frames, requires no error or warning, and checks
the scenes' expected log lines: a new sample scene is covered automatically, and must be clean.
