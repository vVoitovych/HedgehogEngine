# HedgehogLuaDebug (static lib, namespace `LuaDebug`)

The Lua debugger's Debug Adapter Protocol server. HedgehogScripting's `ScriptDebugger` runs it; VS Code attaches
through `Tools/VSCode/hedgehog-lua-debug`. Enabled by `engine_settings.yaml`'s `lua_debugger: { enabled, port }`
(off by default: no thread, socket or hook exists). A packed game (content from `Game.hpak`) never starts it, whatever
the setting says; a loose package still does. Links Lua, `ws2_32`, and nlohmann json (`src/` only).

- **Threading:** the TCP transport's own thread only accepts, reads and writes framed bytes through mutex-guarded
  queues. Every request is handled on the game thread in `DebugServer::Pump()`, so no Lua state is touched off-thread.
- `TcpTransport` binds **127.0.0.1 only** and refuses any other address; one client at a time.
- `MessageFraming`: `Content-Length` framing, tolerant of any split; oversized headers or bodies stop the reader until
  `Reset`.
- `LuaDebugEngine`: breakpoints (lines moved to the next line with code, found by walking function prototypes through
  Lua's internal headers), stack, scopes, variables, evaluate, set variable, step in/over/out, pause. The line hook is
  installed **only** while a breakpoint, pause or step is pending, so an idle debugger costs nothing. A stop blocks the
  game thread pumping the server every 2 ms; the stop callbacks let the host keep its window alive.
- `Evaluate` accepts names and field paths only, never runs script code. Variable references end when the script resumes.
- A client that disconnects clears the session and the script runs on.

Tests: `LuaDebugTest`, a real `lua_State` and an `InMemoryTransport`; the TCP transport on a free loopback port.
`python Tools/VSCode/hedgehog-lua-debug/dap_check.py <script.lua> <line>` drives a live session without VS Code.
