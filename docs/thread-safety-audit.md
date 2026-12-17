# openbinkw32 — Thread-Safety Audit (Parallel BinkOpen / BinkClose)

Scope: global state touched when two or more `BinkOpen`/`BinkClose` calls run
on different handles at the same time. The codebase is written for a single
audio device per process (matching the original DLL) and for one open handle
at a time. It is **not safe** to open or close two handles in parallel
without external serialization. This document lists the specific races.

Severity: **High** = crash or use-after-free; **Medium** = wrong results or
data races on shared buffers; **Low** = accounting or cosmetic.

## 1. `g_memOwner` (memory accounting) — Medium

- Location: `src/bink_memory.c` (`bink_malloc`, `bink_stage_alloc`),
  `src/bink_lifecycle.c` (`BinkOpen`, `BinkClose`).
- Issue: a plain global pointer. `BinkOpen` sets it to the new handle;
  `BinkClose` clears it only when it still points at that handle; allocators
  add the size to `((u32*)g_memOwner)[142]` when it is non-NULL.
- Races: two parallel opens overwrite each other's owner, so
  `HighestMemAmount` is attributed to the wrong handle; a close of handle A
  that runs while handle B is opening can null the owner mid-open, dropping
  B's accounting.
- Impact: `HighestMemAmount` only (no output effect).
- Fix: serialize open/close with a global mutex, or make ownership per-handle
  (store the owner pointer inside `BINKSTRUCT`).

## 2. Process-global audio device (`g_waveOut`, `g_woDev`, `g_dsDev`, `g_milesDev`, `g_ds*`) — High

- Location: `src/bink_audio_device.c` (`bink_audio_output_init`,
  `bink_devopen_*`, `bink_ds_init`/`uninit`, `bink_audio_output_close`).
- Issue: one device per process. `bink_open_init_audio` closes `g_waveOut`
  before opening a new one. With two handles, both can close/reopen the same
  device concurrently: double `waveOutClose`/`Release`, frees of
  `g_waveData[]` twice, and `g_woDev`/`g_dsDev` left pointing at a freed
  `BINKDEV`.
- `g_dsRefCount` is a plain `int` incremented/decremented without
  synchronization.
- Fix: protect device open/close and refcount with a mutex; or document that
  only one handle may be open at a time.

## 3. `g_waveChannels` — Medium

- Location: `src/bink_audio_device.c`, `src/bink_audio_pending.c`,
  `src/bink_audio_device.c` (DS/Miles devopen).
- Issue: written by device open, read by pending-ring code. Reads in
  `bink_audio_pending_write` and `bink_audio_service_body` happen before
  taking `audio_cs`, so a concurrent open can change the stride mid-frame.
- Also, a second handle with a different channel count changes the global
  stride while the first handle's pending ring still uses the old one.
- Fix: read `g_waveChannels` only under `audio_cs`; snapshot it into the
  pending ring's own channel field at allocation time.

## 4. `g_audioState[]` / `g_audioStateCount` — High

- Location: `src/bink_audio_state.c`.
- Issue: a fixed array indexed by a plain counter. `audio_state_add`
  increments the counter without a lock; `audio_state_remove` swaps the last
  entry into the removed slot. Concurrent open/close corrupt the count and
  the array; `audio_state_ensure_track` writes slots without synchronization.
- Fix: protect all access with a mutex (or an SRWLOCK), including
  `audio_state_find`.

## 5. Pending audio ring (`g_pendingAudio*`) — Medium

- Location: `src/binkw32.c` (get/set accessors), `src/bink_audio_pending.c`.
- Issue: the ring buffer pointer and its read/write indices are protected by
  `audio_cs` for write/flush/close. But `bink_audio_service_body` reads the
  pointer and `g_waveChannels` before entering the lock, and `bink_free` of
  the buffer happens under the lock while an outside reader may still hold
  the old pointer.
- Fix: move all pointer/index reads inside `audio_cs`; take a snapshot of
  the pointer under the lock before use.

## 6. `g_binkAllocs` registry (allocator tracking) — Medium

- Location: `src/bink_memory.c`.
- Issue: `realloc`, count, and capacity are updated without synchronization.
  `bink_malloc`/`bink_free` run on the main thread and on background decode
  threads, and on multiple handles' threads.
- Fix: protect the registry with an SRWLOCK, or use a thread-safe
  allocator and drop the tracking in multi-handle builds.

## 7. `g_gotoAudioSuppress`, `g_soundOnOff`, `g_videoOnOff`, `g_soundOpenCount` — Low

- Plain globals written during open/close and decode. Data races possible
  under parallel handles; values are advisory.
- Fix: document as not thread-safe, or guard with the open/close mutex.

## 8. `g_dsHwnd` (cached window) — Low

- Read-only after first use; the first-writer race only affects which
  window is cached. Benign.

## Summary

| State | Protected by | Safe for parallel open/close? |
|---|---|---|
| pending ring indices/buffer | `audio_cs` (SRWLOCK) | Partial (pointer reads outside lock) |
| `g_waveOut`/device | none | No |
| `g_woDev`/`g_dsDev`/`g_milesDev` | none | No |
| `g_dsRefCount` | none | No |
| `g_waveChannels` | none | No |
| `g_memOwner` | none | No |
| `g_audioState[]`/count | none | No |
| `g_binkAllocs` | none | No |
| `g_audioSvcBusy` | Interlocked | Yes |
| `g_audioCS` | SRWLOCK_INIT | Yes (init once) |

Recommendation: treat `BinkOpen`/`BinkClose` (and `BinkSetSoundSystem`) as
process-wide critical sections. Add one global SRWLOCK (or reuse
`g_audioCS` extended to cover open/close) around the whole open and close
paths. This matches the original DLL, which assumes a single active handle
for audio. Full per-handle device support would require reworking the
audio device globals into `BINKSTRUCT`, which is out of scope.
## Implementation

`BinkOpen`, `BinkClose` (via `bink_close_impl`) and `BinkSetSoundSystem` are
now serialized by a single global SRWLOCK (`g_handleCS`, declared in
`src/bink_cs.c`). `handle_cs_enter`/`handle_cs_leave` are defined there.
The lock is released on all paths, including exceptional exits, via
`__try`/`__finally`. This matches the recommendation above: open/close are
process-wide critical sections, matching the original DLL's single active
handle model. The `audio_cs` (pending ring / waveOut) lock remains separate
and is taken inside the handle lock where needed.
