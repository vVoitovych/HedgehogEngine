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
  and files no longer referenced are removed. The package holds the closure and nothing else.
- Engine shaders are recompiled first when a `.spv` is missing or older (`CompileEngineShaders`, glslc from
  `ThirdParty/glslc` unless `--glslc`); without sources or glslc they ship as last compiled, with a warning.

## Package (`Package.hpp`)

`PackageGame(PackageDesc)` = shaders + plan + `GAME_RUNTIME_FILES` (Game.exe and the DLLs it loads: **add a new DLL
the game links here**) + `LICENCE_FILES`, then cook, then `FindForbiddenPackageFiles`: an editor, Cooker or test
exe, `.pdb`/`.ilk`/`.lib`, `DialogueWindows.dll`, anything named imgui, or a GLSL source fails the package.
`AllScenes` cooks every scene in `Assets/Scenes`.

## Texture compression (`TextureCompression.hpp`)

`CompressTexture(rgba, w, h, encoding)`: full mip chain (box filter; linear light for Color, renormalized for Normal),
BC7 sRGB / BC7 linear / BC4 / BC5. The plan reads every `.material` and `.terrain` and gives each image a sibling per
encoding it is used with (`ContentLoader::MakeCompressedTexturePath`); `CookPackage` encodes changed ones in memory
before copying anything, keyed in the manifest by the image's hash plus `TEXTURE_ENCODER_VERSION`. **Bump that
version when encoder output changes.** Source images still ship (UI, particles and the fallback read them).

Tests: `CookerTest` (`Tools/Cooker/tests/`), a fixture project in `test_cook_fixture.hpp` and a fake binaries folder.
