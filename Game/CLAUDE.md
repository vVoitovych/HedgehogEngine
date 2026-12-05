# Game

`Game.exe`, the player's executable: a thin caller of HedgehogRuntime's `GameRuntime`. Never include ImGui here
(boundary rule 4). Everything about it is in `HedgehogRuntime/CLAUDE.md`. A DLL it loads must be listed in
`Cooker::GAME_RUNTIME_FILES` (`Tools/CookerCore/Package.hpp`).
