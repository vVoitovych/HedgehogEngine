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
- A package archive (`SetPackageArchive`, `PACKAGE_ARCHIVE_NAME` = `Game.hpak`), set before the engine is built,
  replaces both searches: while it is set the roots are the exe folder, so a package never needs `Engine.yaml` on
  disk nor finds a repository's above it. An explicit root override still wins, for the root and its mounts alike.
- `MountEngineFiles(fileSystem)` is the one place the engine's four mounts are made (`EngineContext` calls it):
  `engine://` and `project://` at the archive's root, `assets://` at `Assets/` and `shaders://` at
  `SHADERS_DIRECTORY` while a package archive is set, else the same folders under the two roots.
  `MountProjectFiles` mounts `project://` alone the same way (the runtime reads the project before the engine).
- `GetLocalAppDataDirectory()`, `GetSavesDirectory(project, editor)` and `GetPlayerDirectory(project, editor)`
  (`<LocalAppData>/HedgehogEngine/<project>/{Saves,Player}[/Editor]`, mounted `saves://` and `player://` by
  `MountSaves`/`MountPlayer`, which create the folder and refuse a second mount), `GetEditorUserDirectory()`
  (`.../HedgehogEngine/Editor`, mounted `user://` by the editor). A project name must be one plain folder name.

## Mounts and paths

The engine mounts `engine://` and `shaders://` (engine files), `project://` (`PROJECT_ALIAS`) and `assets://`
(`ASSETS_ALIAS`, the project's `Assets/`).

A mount is a folder (`RegisterPath`) or a folder inside a package archive (`RegisterArchive(alias, archive, prefix)`,
read-only). An alias is unique across both kinds, in one `FileSystem` and across a `FileSystemManager`. On an archive
mount every read, `Exists`, `IsFile`, `ListDirectory` and `OpenFile` behaves as on a folder (one test runs the same
checks on both), paths are found as `MakePackKey` finds them, and a path whose `..` leaves the mount is not found;
writes fail with a log, and `ResolvePhysical` and `GetWriteTime` give nullopt. Its folder listings are built once,
when it is registered. `GetMountPoints` and `ToVirtualPath` cover folder mounts only; `GetAliases` lists both.

- `ToVirtualPath` names a file by the mount with the **longest** root holding it (ties: the alias sorting first), so a
  file under `Assets/` is always `assets://...`, never `engine://Assets/...` or `project://Assets/...`.
- `ToAssetVirtualPath(path)`: a path containing `://` is kept, anything else goes under `assets://`.
- `MakeAssetKey(path)`: the key one asset is known by however it is spelt: backslashes to slashes, `.` and repeated
  slashes folded, `assets://` dropped, other mounts kept, case kept, `..` left as written. Every cache keyed by asset
  (meshes, textures, fonts, materials, controllers, effects, terrains, UI sets) uses it.
- `ENGINE_CONTENT_PREFIX` is `engine://Content/`, where the engine's own runtime files live.
- `ListDirectory`: folders first, then files, by name. Never throws: an entry named outside the code page is left
  out, with one warning naming the folder.
- `IsFile(path)` (a regular file, not a folder) and `GetWriteTime(path)` (file or folder; nullopt when missing or the
  mount has no write times) never log, not even for an unknown alias, so they are safe to poll every frame. Hot
  reload (scripts, prefabs, particles, controllers, navmeshes, input actions) polls `GetWriteTime`, and equal
  nullopts are no change, so on a mount without write times nothing reloads. Disk write times are still used for
  graphs the render graph library is given by absolute path, and by the editor's script declaration cache
  (`EditorGui` `FindScriptDeclarations`).
- `OpenFile(path)` returns a `FileReader` (`api/FileReader.hpp`) for reading in pieces with `Read`, `Seek`, `Tell` and
  `GetSize`, for files too large to read whole (streamed audio). Seeking past the end fails; reading at the end gives 0.
  One reader belongs to one thread; separate readers of a file are independent; opening must not race with
  (un)registering mounts. A file that shrinks under a reader gives a read error, never a short read. `src/DiskFileReader`
  is the disk one.

## Cryptography (`src/Crypto.hpp`, private)

`FS::Crypto` over Windows CNG (`bcrypt.lib`), for packed archives: random bytes, SHA-256, HMAC-SHA256, AES-256-GCM
(ciphertext then 16-byte tag; a nonce never reused with a key) and ECDSA P-256 over SHA-256 (keys as raw X, Y[, d]).
No third-party code and none of our own: only CNG primitives. Callable from any thread (CNG pseudo-handles, key
handles per call); nothing throws; unexpected CNG failures log their NTSTATUS, a wrong tag, key or signature does
not. Temporary key buffers are wiped. FileSystemTest compiles it directly.

## Package archives (`api/PackArchive.hpp`)

The `.hpak` format (layout in `Docs/Assets.md`), defined once for both sides; `src/PackFormat` holds the byte layout.

- `PackWriter::Add(path, source)` then `Write(target)`: entries are sorted by `MakePackKey`, so equal input gives
  equal bytes in a plain archive. It writes to `<target>.tmp` and then renames over `target`, so a failure leaves the
  old archive as it was. A bad path, two paths equal ignoring case, a file that is also a folder (`a` and `a/b`), or
  an unreadable source fails with a log, and so does replacing an archive that any process has open. One writer per
  target.
- `PackArchive::Open(path)` returns a `shared_ptr<const PackArchive>`, or null with a log. The file is mapped
  read-only and opened without write sharing. Every method is const and safe from any thread. `Find`, `List`, `Read`
  and `OpenReader` log nothing (but for a chunk that fails to authenticate, below), and a reader keeps its archive
  alive. A disk error under the mapping is a read error (nullopt), not a crash.
- Encrypted archives: `PackWriter::Write(target, key)` and `PackArchive::Open(path, key)` with a `PackKey` (256 bits).
  A random archive ID in the header and HMAC-SHA256 derive the archive's own key, so chunk and table nonces are
  counters that never repeat under one key (a new ID per write: encrypted writes are not byte-equal). Chunks are
  sealed one by one, ciphertext as long as plaintext and tags in the table; the table is sealed with the header as
  associated data. Open with the wrong key, a key for a plain archive or none for an encrypted one, or of a changed
  header or table, fails with a log; a changed or swapped chunk fails only the read reaching it, logged (the one log
  `Read` and a reader make). A reader decrypts one chunk at a time and holds it. The derived key is wiped with the
  archive (`Crypto::Wipe`). The archive and mount tests run plain and encrypted; malformed encrypted tables are
  tested by resealing them with the test key.
- Signed archives: `PackWriter::Write(target, PackSecrets)` and `PackArchive::Open(path, PackKeys)`. `PACK_FLAG_SIGNED`
  (only with encryption) adds a SHA-256 of each sealed chunk to the table and a 64-byte ECDSA P-256 signature after it,
  over the header and the sealed table. `Open` checks the signature before decrypting and refuses an unsigned archive
  and any header or table the signing key did not sign; a chunk is checked against its digest when read (GCM tags
  alone do not bind data for whoever holds the encryption key). `Open(path, key)` and `Open(path)` refuse a signed
  archive, and the writer checks its signature with the public key, so mismatched keys write nothing.
  `PackKeys` (encryption + public key, what a game holds) and `PackSecrets` (plus the signing key, the packager's)
  wipe themselves when destroyed; `GeneratePackSecrets()` makes a fresh set. The archive tests run plain, encrypted
  and signed (one `GeneratePackSecrets()` set per run); `test_pack_forgery.cpp` forges a chunk that keeps its GCM tag
  (GHASH solved with the known key, raw AES through CNG) and shows it read from an encrypted archive, refused signed.
- `PackKeysBlob` (`SerializePackKeys`, `ParsePackKeys`): `PackKeys` as `PACK_KEYS_BLOB_SIZE` bytes (magic `HKEY`, a u32
  little-endian version, the encryption key, the public key), the form a packaged `Game.exe` carries them in
  (a language-neutral RCDATA resource named `PACK_KEYS_RESOURCE_NAME`; `Game/EmbeddedKeys.hpp` reads it, packaging
  writes it). The blob wipes itself; a blob of another size, magic or
  version is refused with a log.
- `MakePackKey`: backslashes become slashes; `.`, `..` and repeated slashes fold; ASCII letters are lowered. An empty
  path, a rooted one, one holding `:`, or one that leaves the root has no key.
- Windows only: the mapping uses Win32.

## Tests

`FileSystemTest`. `tests/test_helpers.hpp`'s `TempDir` (RAII temp folder) is reused by most other test projects.
Root discovery is tested against fake folder layouts (Binaries, packages, nested `Project.yaml`s).
