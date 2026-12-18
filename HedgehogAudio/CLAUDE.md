# HedgehogAudio (DLL, namespace `HA`)

Audio output on miniaudio. Only this module's `src/` includes `miniaudio.h`; `ma_*` types stay behind forward
declarations. The engine's `AudioSystem` plays through it.

- `AudioEngine::Init(AudioEngineDesc)`: `NoDevice` for tests and headless runs. A device that cannot open logs once
  and the engine runs silent but valid; `Init` fails only if not even that starts. `Shutdown` is safe twice.
  The engine context owns one but never starts it: the Editor, `GameRuntime` and tests call `Init`.
- Clips: `LoadClip(path, files)` decodes WAV/FLAC/MP3 once into a cache keyed by path (floats at the file's own
  rate); a failure is logged once and remembered. Clips outlive `Shutdown`.
- Sounds: `Play(clip, PlayParams)` returns a `SoundHandle` (index + generation). `Stop` bumps the generation, so a
  stale handle does nothing even after its slot is reused. Slots are heap-allocated so miniaudio's pointers stay put.
  `Update()` reclaims finished sounds. `PlayStream` streams long files (never cached) from any mount: miniaudio's
  resource manager opens them by virtual path through `src/AudioFileSystem` (its `ma_vfs`, set in both `Init` paths),
  which reads through `FS::FileReader`; the path's `FileSystemManager` must outlive the sound, and `Shutdown` closes
  every reader. A looping stream is opened looping so it wraps cleanly.
- Buses (`AudioBus` Music, Sfx (default), Voice, Ui): each sound plays through its bus group; heard volume is sound x
  bus x master. Master and bus volumes clamp to [0, 1], ignore non-finite values and survive `Init`/`Shutdown`.
- Listener: `SetListenerPose`; `MakeAudioPose(worldMatrix)` (position, -Z forward, +Y up, scale ignored).
- `ReadFrames(out, frames)` mixes offline from a device-less engine; it waits for streamed pages so offline mixing
  reads a stream exactly as its decoded clip. This is how every audio test listens.

Tests: `AudioTest`, device-less, writing a small WAV into a `TempDir`.
