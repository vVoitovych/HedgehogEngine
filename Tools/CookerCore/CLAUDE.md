# CookerCore (static lib, namespace `Cooker`) and Cooker.exe

Packages a project. `Tools/CookerCore` is the library; `Tools/Cooker` is the console tool over it; the Editor's
File > Build Game links the same library. CookerCore **logs nothing**: it returns every problem as text so both callers
can show it. It links HedgehogEngine, HedgehogSettings, EcsSerialization, FileSystem, ContentLoader and bc7enc (so only
the Cooker and the Editor hold the texture encoder, never the game).

## Cook (`CookPlan.hpp`)

- `BuildCookPlan(projectRoot, extraScenes, binariesDir, engineRoot, compressTextures)`: mounts `engine://` at the engine
  root and `project://`/`assets://` at the project, then collects the closure of the startup scene, each extra scene and
  `GetEngineRuntimeAssets()` through the engine's `AssetDependencyCollector`. A missing reference, a project without a
  startup scene, a path outside `engine://`/`assets://`, and two different files with one package path are **plan
  errors**: nothing is copied.
- Package layout mirrors the runtime mounts: `engine://X` and `project://X` at `<out>/X`, `assets://X` at
  `<out>/Assets/X` (`ToPackagePath`, which refuses `..` leaving a mount).
- `<out>/manifest.yaml` (path, size, FNV-1a 64 hash) makes cooks incremental: only changed or missing files are copied,
  and files no longer referenced are removed. A file that cannot be copied or written stops the removals (the
  manifest keeps listing what stayed, so the next cook removes it): a failed cook removes nothing. A stale file that
  cannot be removed (in use) stays listed too. `CookOptions` (`RemoveStale`, `Unmanaged`) are for packing; see
  below. A path written this time under another ASCII case (an asset renamed only in case) that is the same file on
  disk is renamed to the new spelling instead (its folders keep theirs); in a case-sensitive folder the old file is
  removed. The package holds the closure and nothing else (with `Pack`, the staging folder does; see Package).
- Engine shaders are recompiled first when a `.spv` is missing or older (`CompileEngineShaders`, glslc from
  `ThirdParty/glslc` unless `--glslc`); without sources or glslc they ship as last compiled, with a warning.

## Package (`Package.hpp`)

`PackageGame(PackageDesc)` = shaders + plan + `GAME_RUNTIME_FILES` (Game.exe and the DLLs it loads: **add a new DLL
the game links here**) + `LICENCE_FILES`, then cook, then `FindForbiddenPackageFiles`: an editor, Cooker or test
exe, `.pdb`/`.ilk`/`.lib`, `DialogueWindows.dll`, anything named imgui, or a GLSL source fails the package.
`AllScenes` cooks every scene in `Assets/Scenes`.

`PackageDesc::Pack` (the default; `Cooker --no-pack`, `PackageGame.bat --no-pack` and Build Game's "Pack content
into Game.hpak" checkbox turn it off) puts content into `<out>/Game.hpak`. Content is cooked incrementally into
`PackageStagingDir(out)` (`<out>.cook`, beside the package; it belongs to the Cooker and stays when packaging goes
back to loose).

A packed package is encrypted and signed with **fresh keys every time it is written** (`FS::GeneratePackSecrets`),
and its `Game.exe` is a copy of the binaries' one carrying `PackKeys` (`EmbedKeys.hpp`: `EmbedKeys` writes the
language-neutral RCDATA resource `FS::PACK_KEYS_RESOURCE_NAME` with `UpdateResourceW`, keeping the exe's other
resources; `ReadEmbeddedKeys` reads it back, and the pack checks it does). The secrets are wiped once both are written:
no key is stored, logged, or put anywhere but that `Game.exe` (CookerTest checks the staging folder and every other
package file). `Game.exe` is therefore not cooked into `<out>` with the other runtime files in a packed package; the
binaries' `Game.exe` is never modified, and a loose package copies the plain one back.

Both are made again unless `archive.stamp` in the staging folder says they were made from it and from the binaries'
`Game.exe` as they are now (the hashes of the staging manifest, the archive and both `Game.exe`s: an archive is tied to
one key set, so its size is not enough), so an interrupted pack, a replaced file or a rebuilt `Game.exe` is fixed by
the next one. The order keeps the package playing whatever fails:

1. both are written beside their places as `Game.hpak.new` and `Game.exe.new`;
2. the runtime files and licences are copied into `<out>` (`CookOptions::RemoveStale` off, `Game.exe` `Unmanaged`:
   the cook never writes, lists or removes it), removing nothing;
3. both are swapped in under `swap.pending` in the staging folder, a journal written before anything moves that
   records whether each existed; the previous ones are kept as `.old`, and a failed rename (the game running holds
   `Game.hpak`) puts the previous pair back;
4. only then is the content an earlier loose package's manifest lists removed, and the folders that emptied.

After an interrupted run, the journal has the next run (packed or loose) put the previous pair back whole before
anything else, by what it recorded rather than by what is missing, so running that recovery again changes nothing. A
swap starts only with no `.old` left, so an `.old` under the journal is always its own: one a finished swap cannot
remove (Windows renames a running `Game.exe` but does not delete it) is a warning, allowed in the package, and refused
by the next pack until the game is closed (a loose package keeps it, with the same warning). A journal that cannot
be read beside an `.old` stops the pack: a power cut could have kept the renames and lost the journal.
Limitation: runtime DLLs are copied in place in step 2, so a swap that then fails leaves the previous pair beside
newer DLLs.

A packed package may then hold only those files, `Game.hpak`, `manifest.yaml` and `Logs/` (a crashed run's log); any
other file fails it. A plan error fails a packed package before anything is written. A successful loose package
removes a `Game.hpak` left by a packed one (it would win over the loose files).

**Code signing:** `UpdateResourceW` changes `Game.exe`, so sign the package's `Game.exe` (signtool) after packaging,
never before, and again after every pack: signing changes its hash, so the next pack makes both files again, with new
keys and an unsigned `Game.exe`.

CookerCore logs nothing of its own, but the FileSystem calls it makes for packing (`GeneratePackSecrets`, `PackWriter`,
`ParsePackKeys` through `ReadEmbeddedKeys`) log their failures; its errors then say "see the log".

## Texture compression (`TextureCompression.hpp`)

`CompressTexture(rgba, w, h, encoding)`: full mip chain (box filter; linear light for Color, renormalized for Normal),
BC7 sRGB / BC7 linear / BC4 / BC5. The plan reads every `.material` and `.terrain` and gives each image a sibling per
encoding it is used with (`ContentLoader::MakeCompressedTexturePath`); `CookPackage` encodes changed ones in memory
before copying anything, keyed in the manifest by the image's hash plus `TEXTURE_ENCODER_VERSION`. **Bump that
version when encoder output changes.** Source images still ship (UI, particles and the fallback read them).

Tests: `CookerTest` (`Tools/Cooker/tests/`), a fixture project in `test_cook_fixture.hpp` and a fake binaries folder.
