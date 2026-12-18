# FileSystem (DLL, namespace `FS`)

Virtual file system: mounts (`alias://`) over physical folders, plus the engine's notion of roots and per-user folders.

## Roots (`api/PathUtils.hpp`)

- `GetEngineRootDirectory()`: the `SetEngineRootDirectory` override, else `FindEngineRoot(exe folder)`, the nearest
  ancestor holding `ENGINE_ROOT_MARKER` (`Engine.yaml`), else the exe folder. A package copies `Engine.yaml`, so a
  package is its own engine root even inside the repository (`Build/<name>`).
- `GetProjectRootDirectory()`: the `SetProjectRootDirectory` override, else `FindDefaultProjectRoot`: the nearest
  ancestor of the exe holding `Project.yaml` (a package is both roots), else `<engine>/Projects/FeatureTest`
  (`DEFAULT_PROJECT_DIRECTORY`) when it has one, else the engine root. Set the override **before** the engine is built.
- `FindAncestorHolding(start, relativeFile)` is the one search under both.
- `GetLocalAppDataDirectory()`, `GetSavesDirectory(project, editor)` and `GetPlayerDirectory(project, editor)`
  (`<LocalAppData>/HedgehogEngine/<project>/{Saves,Player}[/Editor]`, mounted `saves://` and `player://` by
  `MountSaves`/`MountPlayer`, which create the folder and refuse a second mount), `GetEditorUserDirectory()`
  (`.../HedgehogEngine/Editor`, mounted `user://` by the editor). A project name must be one plain folder name.

## Mounts and paths

The engine mounts `engine://` and `shaders://` (engine files), `project://` (`PROJECT_ALIAS`) and `assets://`
(`ASSETS_ALIAS`, the project's `Assets/`).

- `ToVirtualPath` names a file by the mount with the **longest** root holding it (ties: the alias sorting first), so a
  file under `Assets/` is always `assets://...`, never `engine://Assets/...` or `project://Assets/...`.
- `ToAssetVirtualPath(path)`: a path containing `://` is kept, anything else goes under `assets://`.
- `MakeAssetKey(path)`: the key one asset is known by however it is spelt: backslashes to slashes, `.` and repeated
  slashes folded, `assets://` dropped, other mounts kept, case kept, `..` left as written. Every cache keyed by asset
  (meshes, textures, fonts, materials, controllers, effects, terrains, UI sets) uses it.
- `ENGINE_CONTENT_PREFIX` is `engine://Content/`, where the engine's own runtime files live.
- `ListDirectory`: folders first, then files, by name. There is no write-time query: callers that hot-reload use
  `ResolvePhysical` plus `std::filesystem::last_write_time`.

## Cryptography (`src/Crypto.hpp`, private)

`FS::Crypto` over Windows CNG (`bcrypt.lib`), for packed archives: random bytes, SHA-256, HMAC-SHA256, AES-256-GCM
(ciphertext then 16-byte tag; a nonce never reused with a key) and ECDSA P-256 over SHA-256 (keys as raw X, Y[, d]).
No third-party code and none of our own: only CNG primitives. Callable from any thread (CNG pseudo-handles, key
handles per call); nothing throws; unexpected CNG failures log their NTSTATUS, a wrong tag, key or signature does
not. Temporary key buffers are wiped. FileSystemTest compiles it directly.

## Tests

`FileSystemTest`. `tests/test_helpers.hpp`'s `TempDir` (RAII temp folder) is reused by most other test projects.
Root discovery is tested against fake folder layouts (Binaries, packages, nested `Project.yaml`s).
