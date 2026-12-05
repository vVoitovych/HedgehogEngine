# HedgehogInput (static lib, namespace `HInput`)

Named input actions as plain data and free functions; no ECS, engine, GLFW or ImGui. Uses HedgehogWindow's `RawInput`
and key codes header-only. The engine loads and evaluates them.

- `api/InputActionMap.hpp`: `InputBinding` (sources Key, MouseButton, KeyAxis, PointerDeltaX/Y, ScrollX/Y,
  GamepadButton, GamepadAxis; `Scale`, `Deadzone`), `InputAction`, `InputActionMap`, `InputActionSet` (`Game` and
  `Editor` maps).
- `api/ActionState.hpp`: `UpdateActionState(map, raw, state)` takes each action's strongest binding; `Down` at
  `PRESS_THRESHOLD` 0.5 (so a negative value is never down); edges against the previous frame. A state sized for
  another map is reset first (no false edges); a sized state allocates nothing. `ConsumeAction` hides an action for
  the rest of the frame (how the game UI keeps clicks from gameplay).
- Text form `api/InputActionFile.hpp` (`Version: 1`, `Game:`, `Editor:`): strict parser, writer round-trips byte for
  byte. Names are the `HW::Key`/`MouseButton`/`GamepadButton`/`GamepadAxis` enumerators, case-sensitive
  (`api/InputNames.hpp`). The project ships `Assets/Input/actions.yaml` exactly as `WriteInputActions` writes the defaults.
- `MakeDefaultInputActions()`: UI navigation, submit, cancel, pointer press; the editor camera map.
- `api/InputActionAsset.hpp`: load, and poll for hot reload at most once a second; a broken version keeps the old
  actions and logs once.
- `api/GameInputRegion.hpp`: `MakeGameInput(source, region, gate)` gives the game its share of a window's input: cursor
  mapped into the game view's pixels, a button only from a press that began inside (held until release wherever the
  cursor goes), keys only with the keyboard enabled, `PointerLocked` pinning the pointer to the centre. Both the
  editor's views and `GameRuntime` go through it.
- `api/InputOverrides.hpp`: player rebinding over the project's Game map (never the Editor map). `api/InputListening.hpp`:
  `FindNewPress` for "press a key" listening.

Tests: `InputTest`, with FileSystem's `TempDir` and ScriptingTest's `LogCapture`; a counting `operator new`.
