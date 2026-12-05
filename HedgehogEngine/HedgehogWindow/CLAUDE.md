# HedgehogWindow (DLL, namespace `HW`)

GLFW window and raw input. Deciding what reaches the game or the editor is the application's job
(HedgehogInput's `MakeGameInput`); this module never filters.

- Input is one plain record, `RawInput` (`api/RawInput.hpp`): every key (`api/InputCodes.hpp`, valued as GLFW's codes,
  checked by `static_assert`s in Window.cpp), mouse buttons, cursor position (window coordinates, y down), cursor and
  scroll deltas summed since the frame began, `CursorInside`, `Focused`, and the first gamepad (triggers stored 0..1).
- It is filled by GLFW-free free functions (`api/RawInputEvents.hpp`): `BeginInputFrame` zeroes deltas; the first
  cursor event (and the first after re-entering) sets the position without a delta; losing focus releases every key
  and button. These are unit-testable without a window.
- `api/WindowPolling.hpp`: input for a GLFW window the app does not own (ImGui viewports): `PollWindowState` +
  `ApplyPolledWindowState`, turning a poll into the same event calls. `SetCursorMode(glfwWindow, mode)` is the one
  place `CursorMode` meets GLFW.
- Cursor modes (`api/CursorMode.hpp`): Normal, Hidden, Locked, Confined; `ResolveCursorMode` gives Normal while
  unfocused. A mode or focus change drops the next cursor delta.
- Display modes (`api/DisplayMode.hpp`): Windowed, Borderless, Fullscreen; `ChooseVideoMode`. F11 toggles Windowed and
  Borderless.
- Custom title bar (Win32, the editor uses it): `UseCustomTitleBar` drops the caption but keeps the resize frame;
  hit testing goes through the platform-free `HitTestTitleBar`, so drag, snap and double-click stay native.
- `PollEvents()` keeps a window alive outside the frame loop (while a script is stopped in the debugger).

Tests: `HedgehogWindowTest` (`tests/`), no window: event functions, title bar hit test, polling, cursor and display modes.
