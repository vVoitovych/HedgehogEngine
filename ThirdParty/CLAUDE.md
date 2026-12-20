# ThirdParty

Every library here is a git submodule pinned to a commit of a fork under `vVoitovych` (most forks have no tags, so a
release is pinned by its commit). Never edit a submodule's working tree: change the fork, then move the pin. Every
library, font and sample asset that ships needs an entry in the root `THIRD_PARTY_NOTICES.md`. Include paths and
library names are in `Dependencies.lua` (`IncludeDir.*`).

| Library | Pin | Notes |
|---|---|---|
| glfw | | window and input, DLL |
| ImGui | `docking` branch, ca49eff39 (1.92.9 line) | the editor uses its viewports, not its docking. 1.92.9 turned `ImGuiItemFlags_LiveEditOnInputScalar` off; `ImGuiLayer::BeginFrame` pushes it on, so typed values apply live |
| imgui-node-editor | | render graph and animator canvases; the fork carries a patch for our ImGui version |
| ImGuizmo | 18cef5e | built as a static lib from `src/ImGuizmo.cpp` only; editor only. Include `imgui.h` before `ImGuizmo.h` |
| yaml-cpp | | static, warnings off |
| tinygltf | | its bundled `json.hpp` is also nlohmann json for HedgehogLuaDebug |
| doctest | | tests |
| Lua | v5.4.9 (312b9efa) | stay on 5.4: sol2 does not handle 5.5's `lua_newstate(seed)`. Compiled as C |
| sol2 | v3.5.0 (9190880c) | header-only; include only through `HedgehogScripting/api/Sol.hpp` |
| Tracy | 0.13.1 | client linked in Release, `TRACY_ON_DEMAND`, `TRACY_ONLY_LOCALHOST` (listens on 127.0.0.1 only) |
| miniaudio | 0.11.25 (9634bedb) | one C static lib from `ThirdParty/miniaudio/MiniaudioImpl.c`; only HedgehogAudio's `src/` includes it |
| Jolt Physics | v5.6.0 (e77f1755) | static lib, compute backends and shaders left out; only HedgehogPhysics' `src/` includes it |
| Recast & Detour | 6dc1667 (1.6.0) | `RecastNavigation` static lib (Recast and Detour sources only); only HedgehogNavigation's `src/` |
| meshoptimizer | v1.3 (9e1f07b1) | static lib from `src/*.cpp`; linked by ContentLoader (mesh LODs) |
| ufbx | v0.25.0 (29903ab5) | FBX reader, one C static lib from `ufbx/ufbx.c`; only ContentLoader's `src/` includes `ufbx.h` |
| bc7enc | f66c2e4 | BC7/BC4/BC5 encoder; CookerCore and CookerTest only, so the game never holds it |
| Vulkan | `ThirdParty/vulkan/` | headers (Volk, VMA under `Include/`) and the import lib vendored; validation layers come from the installed Vulkan SDK |
| TinyObjectLoader | | OBJ loading in ContentLoader |
| tinyfiledialogs | | file dialogs in DialogueWindows (folder pickers use `IFileOpenDialog` instead) |
| glslc | `ThirdParty/glslc/` | `CompileShaders.bat` runs as the Shaders project's pre-build step |
| stb | vendored, not a submodule | `stb_image.hpp`; `stb_truetype.h` 1.26 as ImGui ships it (three marked fixes), compiled once in ContentLoader's `src/FontLoader.cpp` |

## Jolt's defines

Jolt's configuration macros change its class layouts, so they must be identical in `Jolt.lib` and in every project
that includes `Jolt/Jolt.h`. They live in one `JoltDefines` table in `Dependencies.lua` (Common: SSE4.1/4.2, LZCNT,
TZCNT, no AVX so a packaged game runs on any recent x64 CPU, `JPH_OBJECT_LAYER_BITS=16`; Debug: `JPH_ENABLE_ASSERTS`;
Release: `NDEBUG`) and are applied by calling `UseJoltDefines()` in the project's build file. Nothing else defines a
`JPH_` macro.

Third-party static libs build with warnings off; first-party code never uses `#pragma warning` to hide them.
