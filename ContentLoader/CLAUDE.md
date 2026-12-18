# ContentLoader (DLL, namespace `ContentLoader`)

Turns files into plain data: meshes (OBJ, glTF, GLB, FBX), textures (stb_image), fonts (stb_truetype), animations
(glTF, FBX), materials (glTF, FBX), HDR environments and their bake, DDS compressed textures, mesh LODs. Results are plain
structs (`api/Loaded*.hpp`) so header-only users (HedgehogUI, HedgehogAnimation) need no link. Every loader takes an
`FS::FileSystemManager` and a path under `assets://` unless it names a mount, and logs once and returns nullopt on
failure, naming the virtual path. No loader opens a disk path: every file is read through the file system
(`src/ModelFile`: `IsFile`, then `ReadFile` or `ReadTextFile`, nothing thrown out), so a mount that is not a disk
folder needs nothing here. A missing external image is skipped, an unreadable one fails the load. A glTF's external
buffers and images go through tinygltf's file callbacks in `src/GltfModel`, each URI (percent-decoded, `../`
allowed) resolved next to the model by `ResolveNextTo`; OBJ is parsed from text without its `.mtl`.
Only `src/` includes `ufbx.h` (boundary rule 7), so no `api/` header names a ufbx type.
Loaders dispatch on `GetModelFormat` (`api/ModelFormat.hpp`, header-only), which tells model formats apart by extension
in any case; never compare extensions by hand. Only `src/GltfModel` then tells `.glb` from `.gltf`.

## Meshes

- `LoadMesh`: positions, UVs, normals, **tangents** (`Vector4`, w = handedness; glTF `TANGENT` when every primitive has
  it, else `GenerateTangents`), skinning (`Joints` `Vector4u`, `Weights` summing to 1; all-zero weights bind to joint 0),
  `Skin` (joints ordered parent before child, vertex joints remapped), `MaterialIndex` (first primitive's; -1 for OBJ
  or none), and `LodIndices` (`GenerateMeshLods` through meshoptimizer: each level half the triangles of the one
  before, none under 1024 triangles). An OBJ corner without UV gets (0, 0), without normal a smooth area-weighted one.
- glTF accessors go through one stride-aware reader (`src/GltfModel`: `ReadAccessor`, `FindSkin`, `OrderSkinJoints`,
  the one place joints are ordered). Each primitive's indices are offset by the vertices before it; one mesh is one
  draw, so several materials in one mesh keep the first with a warning.
- FBX goes through ufbx: `src/FbxScene` (`LoadFbxScene`) is the one place a file is read, converted to right-handed,
  Y-up metres with the unit baked into the geometry. `src/FbxMeshLoader` adds each mesh once per node that draws it, by
  its `geometry_to_world`, reversing the winding of a mirrored one.
- FBX skins: `src/FbxSkin` (`FindFbxSkeleton`) is the one place FBX joints are found and ordered. All skins of a file
  share one skeleton: the bound nodes and those between them. Nodes above the topmost joints are folded into those
  joints' transforms. A later skinned mesh is placed to fit the joints it shares, a mesh without a skin by the joint above
  it, else joint 0. ufbx splits a bone whose children ignore its scale (Maya's scale compensation) in two joints, the
  second named `<bone> (scale)`; that depends on its scale curves, so animation is always parsed. The strongest four
  weights count, blended linearly.
- `LoadAnimations`: clips on the same joint indices as `LoadMesh`'s skin; CUBICSPLINE keeps value keys as Linear. An
  FBX stack is baked by ufbx at 30 Hz with keys reduced, then cut to the stack's range and moved to start at 0 here
  (not with ufbx's `trim_start_time`, which misplaces children of split bones). What moves above the topmost joints moves
  them.
- `LoadMaterials`: factors, alpha mode, cutoff, double-sidedness and map paths, without decoding images.
  `LoadEmbeddedImages` gives an FBX's embedded ones and the paths to store them at, where `LoadMaterials` then finds
  them; a glTF's are skipped with a warning. glTF names an image next to the file whether it exists or not; FBX
  (`src/FbxMaterialLoader`) looks for it there and in `textures/` folders, and never opens the absolute paths FBX
  files carry. An FBX texture replaces the value it is connected to, as in the programs that write them. ufbx gives
  Phong no opacity, so it comes from the transparency colour and factor.

## Textures, fonts, environments

- `LoadFont(file, pixelHeight)`: printable ASCII and Latin-1, R8 atlas, kerning pairs, `?` fallback.
- `BakeEnvironment` (`api/EnvironmentBake.hpp`, pure functions over float buffers): Radiance `.hdr` (8-bit images
  refused) to a half-float cube with GGX-prefiltered mips, SH irradiance (9 coefficients) and the split-sum BRDF LUT.
  The equirect is **Z-up**, cube faces are in world space in Vulkan's layer order and addressing.
  `FloatToHalf`/`HalfToFloat` in `api/HalfFloat.hpp`.
- Compressed textures (`api/CompressedTexture.hpp`): `TextureEncoding` (Color, Data, Normal), DX10-header DDS only
  (`ParseDds`/`WriteDds`), and `MakeCompressedTexturePath(path, encoding)`: the one place a source image's packaged
  sibling (`.bc7.dds`, `.bc7lin.dds`, `.bc5.dds`) is named.

## Prefetching (`api/AssetPrefetch.hpp`)

One process-wide, mutex-guarded store of meshes, textures and environments decoded ahead on any thread, keyed by
`FS::MakeAssetKey`. `LoadMesh`, `TextureLoader` and `BakeEnvironment` take a prefetched entry first; an entry is taken
once. `ClearPrefetched` drops the rest. Loads are safe to run concurrently through one file system.

## Tests

`ContentLoaderTest`: hermetic files written into a `TempDir`; glTF built in memory by `tests/test_gltf_builder.hpp`
(`GltfTest::GltfBuilder`, also used by HedgehogEngineTest and ScriptingTest), ASCII FBX by
`tests/test_fbx_builder.hpp`; a Radiance writer in `test_hdr_files.hpp`;
`tests/data/Karla-Regular.ttf` found through `__FILE__`.
