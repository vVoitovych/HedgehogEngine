# DialogueWindows (DLL, namespace `DialogueWindows`)

Native file and folder dialogs for the Editor (open/save for scenes, materials, meshes, textures, prefabs, graphs,
controllers, particle effects, navmeshes, terrains, traces). Editor only: `DialogueWindows.dll` must never ship in a game
package (the Cooker refuses it).

- Folder pickers use Windows' `IFileOpenDialog` with `FOS_PICKFOLDERS` on a thread of their own in a single-threaded
  COM apartment, without an owner window: the main thread's apartment is multithreaded (the audio engine makes it so),
  and tinyfd's `SHBrowseForFolder` froze there.
- tinyfd refuses messages containing quotes; keep confirmation texts quote-free.
- Save dialogues that suggest a path under `Assets/` create the folder; callers refuse a chosen file outside
  `assets://`.
