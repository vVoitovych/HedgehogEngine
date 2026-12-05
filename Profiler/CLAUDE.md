# Profiler (DLL, namespace `Profiling`)

The engine's CPU zone recorder; depends on nothing. Linked by ECS, HedgehogEngine, HedgehogExtract,
HedgehogScripting, HedgehogRenderer, HedgehogRuntime, the Editor and Game.

- `HH_PROFILE_ZONE("literal")` opens a scoped zone (and a Tracy zone where `TRACY_ENABLE` is defined);
  `HH_PROFILE_FRAME()` calls `MarkFrame()` and Tracy's `FrameMark`.
- **Off by default.** While disabled a zone is one call and records nothing; with the profiler off zones cost nothing
  measurable (`PERFORMANCE.md`). `SetEnabled`, `IsEnabled`, `Clear`, `SetFrameHistory` (default 240).
- Frames go into a ring of `FrameRecord { Index, StartNs, EndNs, Threads }`, each thread a `ThreadRecord` of
  `ZoneRecord { Name, StartNs, DurationNs, Depth }` in the order zones **ended** (child before parent). A zone open
  across a mark lands in the frame it ends in. `GetFrame(age)` (0 newest) is read on the marking thread.
- Each thread writes its own buffer under its own lock; `MarkFrame` swaps buffers into reused records, so recording
  allocates nothing once warm.
- Zone names are pointers. A name built at run time must go through `InternName(text)` (lives for the process), and
  only while `IsEnabled()`. `BeginZone(nullptr)` records nothing.
- `SetCurrentThreadName`; the main thread is `Main`. The editor and `GameRuntime` mark the frame after their `Frame`
  zone. ECS phases, fixed steps and every system hook are zoned by class name.

The editor's Profiler window (`Editor/Tools/Profiler`) and its analysis code are documented in `Editor/Tools/CLAUDE.md`.

Tests: `ProfilerTest` (nesting, threads, ring wrap, disabled recorder, zones across a mark, interning).
