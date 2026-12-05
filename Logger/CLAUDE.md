# Logger (DLL, namespace `EngineLogger`)

Colourised console logging with no dependencies. Use `LOGERROR`, `LOGWARNING`, `LOGINFO`, `LOGVERBOSE` from
`Logger/api/Logger.hpp`; log at the point of failure, one call per event, with the data that identifies it.

- `Logger::AddSink(fn(level, message))` / `RemoveSink(id)` hand every line to a callback on the logging thread under
  the logger's lock: a sink must be quick and must never log. The Lua debugger and the editor console use sinks.
- Each run writes `Logs/<exe>_<date>_<time>.txt` beside the executable, flushed per line, created on the first
  message. The file is **deleted on a clean exit** and kept only when the run crashes.
- Crash handlers, installed on creation, write one last line `[CRASH]<reason>` without taking a lock (first reason
  only): an unhandled SEH exception (chained to the previous filter; module+offset, and for an access violation the
  address), `std::terminate` (an uncaught exception's `what()`), and `SIGABRT`.

Tests: `LoggerTest` runs `LoggerCrashApp` (same build file) as a child process: a clean run leaves no file; an access
violation, `abort()` and an uncaught exception each leave one file ending in one `[CRASH]` line.
