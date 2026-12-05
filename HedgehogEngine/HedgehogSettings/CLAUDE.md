# HedgehogSettings (DLL, namespace `HedgehogSettings`)

YAML configuration that ships with a project. Two files, read through `project://`:

- **`engine_settings.yaml`** (`Settings`, `Settings::PATH`): the game's runtime configuration: render layer names,
  shadow map and its sampling (`ShadowmapSettings`), `physics:` (`PhysicsSettings`: gravity, 16 layer names, collision
  matrix, worker threads; this module does not link HedgehogPhysics, the engine turns these into a world desc),
  `lua_debugger:`.
- **`Project.yaml`** (`ProjectSettings`, `GetProjectSettings()`): the project's identity and packaging: `name`
  (`IsValidName`: one plain folder name, it names the saves and package folders), `startup_scene` (a `.yaml` under
  `assets://`, stored with forward slashes), `window` (title, size clamped 64..16384, fullscreen, vsync, `max_fps`),
  `game_data_version` (what saves migrate to).
- **`player://player_settings.yaml`** (`api/PlayerSettings.hpp`): the player's own window mode, size, vsync, frame
  cap, volumes and quality, per user. `api/QualityLevels.hpp` scales the game's copy of the shadow settings.

Reading rules, shared by every file:
- `Load` starts from defaults. A missing key keeps its default; an unreadable or out-of-range value keeps its default
  (or is clamped) with **one warning naming the key**, and the rest of the file is read.
- A missing file returns false keeping defaults; a malformed file is one error and changes nothing.
- Setters that change a value mark the settings dirty (`IsDirty`/`CleanDirtyState`); shadow sampling setters do not
  (nothing GPU-side is rebuilt).
- `Save` writes every key in a fixed order. The shipped `Projects/FeatureTest` and `Templates/Empty` files are kept
  **exactly** as `Save` writes them; tests check it, so update them when adding a key.

Project templates (`api/ProjectTemplate.hpp`): `CreateProject(templateDir, targetDir, name)` copies
`Templates/Empty` (never packaged; `.gitkeep` placeholders not copied), names it and saves its `Project.yaml`. It
returns an empty string or the reason, removing anything it created on failure.

Tests: `HedgehogSettingsTest`, with FileSystem's `TempDir` and ScriptingTest's `LogCapture`.
