<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Traverso status

Where each foundation stands, what was verified how, and the open tasks by
priority. The agent updates this file at the end of every session; Remon
checks it when reviewing. It replaces the draft outside the repository
(`../status.md`, 2026-10-22) and the task list in the agent's notes.

First version 2026-10-27, made from git (branches, worktrees, log), the old
draft and the agent's notes. Lines marked **(check)** could not be verified
from the repository: Remon confirms or corrects them.

Rule: at most three areas "in progress" at the same time. A fourth one waits,
or another one is finished or parked first.

## Release planning

Set by Remon, 2026-10-30. Existing tasks keep their place in the list
below; this section only says which of them the release needs.

Timebox
- Until the end of November 2026: points 1 to 4 below.
- December 2026: finishing, tests and bugs. This month does not shrink
  when November runs late.
- Goal: a release around the turn of the year.

Release scope (must have)
1. Decouple the domains (among others the audio clip and the track from
   the song), only as far as the controllers and the audio runtime need it.
2. Controllers: an unambiguous cursor, zoom, scroll and selection on the
   canvas (branch 3, `input-controllers`; T39). The other commands may move to
   the new model later, as long as the old route works.
3. Audio runtime: only what freewheeling and the export need (T34, T41;
   T58 is in progress on `device-ownership`). The room for more outputs
   (live playhead, `multi-transport.md`; "Decisions taken": a second
   output device) stays open, but is not built.
4. 64-bit file offsets (T71 step 2a, built on `audio-byte-source`): a
   precondition, because Debian builds on 32-bit ARM. Reviewed and merged
   together with step 1 and 2b (below).

Small finishing touches before the release
- The byte source, T71 steps 1, 2a and 2b (`audio-byte-source`, all
  built): review and merge together. Step 2b (seek generations) is seek
  correctness already built; leaving it while the branch ages is waste.
- A platform header (`TPlatform.h`): find hidden wrong code branches. New;
  the header does not exist yet (T71 step 2c names it).

After the release, pulled by a use case
- Byte source steps 2c (a read pool per medium, a decode pool,
  ioscheduler free of Qt) and 2d (the window in time). Trigger: the live
  playhead, libraries on a NAS or HDD, or a measured seek problem. (T71;
  T61.)
- A long file's peaks built in parallel, chunk by chunk (T19;
  `peak-records.md` section 7). Waits for the kept seek index (T71 step 4),
  the read pool per medium and the windows of byteio (T71 step 2c).
- The byte source as a library of its own, and the write direction.
- Waveform performance through shaders (`gpu-waveform-poc`,
  `curve-gpu-bench`; Foundations: organic interface).
- TTimeRef free of Qt (T12).
- The live playhead as a feature (`multi-transport.md`; T60).
- Clean-up: `interleaved_scratch()` in one place (T75).

## Legend

- **done**: tests green, design doc current, merged into master
- **in progress**: being worked on now
- **awaiting review**: built, Remon reviews before the merge
- **parked**: started, stopped on purpose; the note says where it stands
- **planned**: designed or decided, not started

## Repository

- `master`: pushed to `origin` 2026-11-02.
- Worktrees: `traverso` (master), `traverso-input-controllers`,
  `traverso-gpu-waveform-poc`, `traverso-video-poc`. The branch `curve-gpu-bench`
  is kept without a worktree. `gpu-waveform-poc` and `video-poc` stay local, a hook
  refuses to push them.

## Foundations

| Area | Status | Branch | Design doc | Next step |
|---|---|---|---|---|
| Library split (support, dsp, audioruntime, audiofileio, waveform, ioscheduler) | done | master | — | T15: each lib and a headless test on its own |
| RT state (TRealTimeList, TRealTimeValue, TRealTimeTransaction, curves, fades, owners) | done | master (2026-10-14…17) | `rt-transaction-design` (agent notes; not in the repo) **(check)** | processing-node graph design (not now); JACK port lists with the JACK revision |
| DSP: buffer operations (portable and AVX2), `TGain`, `TFaderLaw`, `TDenormals`, `TCpuFeatures` | done | master (T52, T51 `28216d8e`; T20 `9ab838d7`) | `t20-buffer-operations-measurement.md` | denormals on ARM (FPCR.FZ, later); T15 |
| Audio runtime: `TAudioDevice` races, ownership, the singletons | T58 step 2 done | master (`73dad650`, `02b39fcc`) | — | T59–T61; for the release T34, T41 |
| Session log (TLog) | done | master (2026-10-17) | — | — |
| GUI frame clock | done | master (2026-10-17) | — | — |
| Audio file I/O: `TAudioReader` / `TAudioWriter`, decoders sample exact, resampler choice; MP3 on libmpg123, AAC and MP4 on FFmpeg | done | master (2026-11-02) | `mp3-decoder.md` | T8, T10, T12, T21, T22, T26, T27, T86, T88, T89, T91; FAAD waits for Ben |
| Byte source, 64-bit offsets (T71 steps 1, 2a, 2b) | done | master (`d916d50b`) | | steps 2c and 2d after the release |
| Waveform library, peak format v4, waveform grid | done | master (review stack, 2026-10-25) | `peak-records.md`, `waveform-grid.md` | post-merge items (below); Remon's in-app grid check **(check)** |
| IO scheduler (lib, thread, app-wide schedulers, dispatcher) | done | master (review stack, 2026-10-25) | `diskio-app-wide.md`, `diskio-rounds.md` | T4 (stream-window race); requirements R1–R18 of `diskio-app-wide.md` §0 still marked concept **(check)** |
| Recording latency compensation | done, not runtime-tested with a loopback | master (review stack) | `recording-latency.md` | loopback test |
| Recording session (`TRecordingSession`) | done | master (review stack) | `recording-session.md` | writer ownership by the session (`ioscheduler-taak.md` "Later") **(check)** |
| Real-time path (markers, `TRealTimeClosure` / `TAfterAppliedClosure` (was `TGuiClosure`), RTSan, mlock) | done (reviewed 2026-10-25; the commits after that review, incl. f7a782d6 and 654144c6 of 2026-10-27, not yet seen by Remon; and `run_cycle()` changed again on 2026-10-28: T51 denormals, T53 races, T54 storm flag, not yet checked against the note) | master (2026-10-27, `654144c6`) | `doc/design/realtime-audio-path.md` | Clang: 7 `-Wfunction-effects` reports left (split `transport_control()`: 3; JACK port lists: 4), then step 5 (`-Werror=function-effects`) and 6 of the note |
| Headless core tests: scenario decoder | steps 1–4 done (reviewed by Remon 2026-10-27, merged `184eca11`); also peak builds through the reader tested | master | `Work order fake decoder for headless core tests (revised).md` (outside the repo; status note and "Step 3 check" inside) | step 5 waits for O1 (wanted behaviour per fault); steps 6–8 wait for T6, `TTestProject`, a scheduler seam |
| Controllers / input layer (branch 3) | awaiting answers | `input-controllers` (design only, 2026-10-18) | `input-controllers.md` (on the branch), `actions-and-controllers.md` (outside) | Remon answers §10 (11 questions; 1, 2, 3, 5, 6, 8 block the fader reference port); the fader port takes `TFaderLaw` (the position mapping, dsp since T52) along to the controllers, headless tested there (2026-10-28) |
| Shortcut system | first part done (action registry, 2026-10-14) | master | — | the rest after branch 3 (explicit items, marker classes, hold-tool factories, QML) |
| Test fixture (`TTestProject`) | planned | — | `actions-and-controllers.md` §6 | own task, after T6 |
| TimeRef enforcement and timebase | planned; interim fix done (`aaa94dbc`) | — | `design-principles.md` §5 (outside) | T12 first; universal rate 112,896,000 and the upgrade path for old projects before a release |
| Organic interface (Qt Quick timeline) | planned | `curve-gpu-bench` (reference only) | `curve-gpu-benchmark.md` (on that branch) | after controllers and the fixture |

Two areas are in progress: the scenario decoder and branch 3, both waiting for
answers.

## Review of 2026-10-25, per branch

How each branch of the review stack and `realtime-path` was verified (from the
retrospective of 2026-10-26).

| # | Branch (commits) | Time | How verified | Found | Result |
|---|---|---|---|---|---|
| 1 | realtime-path (11) | 15 min | runtime test (Minidisk: play, stop, seek, move, split, fade), the markers in Qt Creator, §7 of the note | marker placement (rejected after explanation), the closure fault, TLB/kernel fences | §5 extended; that evening the renames and all §7 decisions |
| 2 | the agent's fix commits on the stack (±35) | 50 min | line by line | double `to_nframes()`, `write()` vs `planar_write`, libsndfile types in core, `multiply()` used once, `write_buffer` double work, `friend` and a private `m_size` | 5 commits (2f218074, 0581685a, 06cb3110, d31e5049, 26a780f8), a task, "buffers on the path" |
| 3 | resampler-choice (4) | 45 min, kdiff3 | dependencies for headless tests | settings read in the stream reader, `config()` below the app | `TResamplerSettings` (48d48c84, d0e0a1fa); T6 part |
| 4 | app-scheduler (23) | 12 min | read | no issues; two wake-ups per process cycle | note |
| 5 | recording-latency (15) | 12 min | read | member names `m_readSource` / `m_writer` | rename in T6 |
| 6 | recording-session (9) | 7 min | read, judged on risk | `TRecordingCommand` looks like a copy of `TCommand` | task with the controller refactor; accepted: removable on its own without effect on the pipeline |
| 7 | peak-format-v4 (8) | 16 min | runtime test by ear | nothing; an exact headless test would tell more | fast-forward |

Open from this review: the largest and most concurrent branch (app-scheduler)
got the least time; it is reviewed against the thread contract
(`diskio-rounds.md` §2) when the scheduler is touched next.

## Tasks, by priority

Every task has a fixed ID (T and a number) that never changes: code
comments, documents and commits refer to it. The order of the list is the
rank, with a priority label (high … very low); a new task gets the next free
number and goes where its rank is, nothing is renumbered. Code problems found
in a review come here, with facts and a proposal, and are not decided or
built during the review; Remon ranks them.

T1–T3 are done (2026-10-24: reader layering and names, writer finish, lossy
decoders sample exact). Until 2026-10-27 the tasks had R numbers that were
the rank and shifted on every insertion; on 2026-10-27 evening every Rn
became Tn with the same number (T4–T28), and older notes, commits and
documents keep their R numbers of the day. The unranked tasks below got
T29 onwards. (Not to confuse with the requirement numbers R1–R28 of
`diskio-app-wide.md`, which are that document's own.)

- **T178 (high, before step 10's code): the death tests fail under RTSan** (Remon,
  2026-11-19; ranked 2026-11-29: step 10 adds the first new real-time code
  since then, `rt_write()` and the playback read, and a real RTSan finding
  there must not get lost among three red tests. The fix is known:
  `halt_on_error=false` only in the death tests' child). The test "a write after the input's
  end aborts (debug build)" (`tests/recording/test_audio_recorder.cpp`,
  since 5522a4c3) starts a child that writes after the input's end and
  expects it to die on the assert in `ringbuffer_write()` with a crash
  exit. Under RTSan (`ENABLE_RTSAN=ON`) the assert fires on the audio
  thread; `qt_assert_x()` -> `QMessageLogger::fatal()` allocates, and RTSan
  stops the child for that `malloc` with its own error exit: a normal exit
  with a code, not a crash, so the check fails. The assert itself fires
  (frame #6 of RTSan's report).
  - Seen: the night of 2026-11-19 on `poc/atomic-add` (7c8fe037), in the
    full ctest and again when rerun alone; the test and the code under it
    are as on `audio-recorder` at 6c38fb24. Output:
    `~/Development/Traverso/builds/poc-atomic-add-rtsan.night-2026-11-19.ctest.FAILED-keep.log`.
  - Seen again on `phase-b/rab-cross-thread` (2026-11-29, step 9g): the
    same mechanism in `random_access_buffer` and `cross_thread_value`, for
    every death test of a real-time-safe call (the RAB's debug checks, the
    role and permit asserts). Every RTSan report there is an assert's
    allocation (`__assert_fail` -> `__dcigettext` -> `malloc`); at 891071a0,
    before the conversion, the same tests fail the same way (13 checks;
    the 10 more after it are 9g's new death tests). GCC Release, Clang
    Debug and TSan pass them. Output:
    `~/Development/Traverso/dev-lab/test-results/9g-rtsan-ctest-FAILED-2026-11-29.log`,
    `9g-before-rtsan-891071a0-FAILED.log` beside it.
  - **The fix (2026-11-29, Remon: "halt_on_error=false only in the death
    tests' child"):** the abort ends the child, not RTSan, and only in the
    child.
    - A death test that starts a new process (`test_audio_recorder.cpp`,
      a `QProcess` of the test binary) sets `RTSAN_OPTIONS=halt_on_error=false`
      in that process's environment: RTSan prints its report and goes on,
      so the assert's abort ends the child.
    - A forked child (`test_random_access_buffer.cpp`,
      `test_cross_thread_value.cpp`) cannot take that option: RTSan reads
      its options when the process starts. It calls
      `death_test_child_begins()` (`tests/common/test_death.h`), which turns
      RTSan off for the child's thread (`__rtsan_disable()`); nothing in a
      build without RTSan.
    - The parent and every other test keep RTSan; the children of
      `exits_cleanly()` keep it too, so a real finding there still fails.
- **T171 (high): a second producer on the messenger's one-producer
  queue** (Remon, 2026-11-15: a bug; found in the research on the queue's
  numbers). `m_postedFromRTThreadQueue` is a
  `moodycamel::BlockingReaderWriterCircularBuffer`: one producer, one
  consumer. Its producer is the audio thread (`post_from_audio_thread()`, was `post_to_gui_thread()`).
  JACK calls `_xrun_callback()` (`TJackDriver.cpp:348`) from its
  notification thread, not the process thread, and that calls
  `TAudioDevice::xrun()` (`TAudioDevice.cpp:966`), which posts
  `bufferUnderRun` into the same queue (`:970`): two threads enqueue at
  once, which can corrupt the queue (lost or doubled events, a broken
  slot count). The comment in `xrun()` knows it ("a second producer on
  the queue") and only keeps the storm flag out of the queue. Also to
  check, the same way: `TCoreAudioDriver.cpp:715` (the input unit's render
  callback, on its own thread when input and output are separate units),
  `TPortAudioDriver.cpp:425` (PortAudio's `_xrun_callback()`), and JACK's
  buffer-size callback (`emit driverParamsChanged()` from JACK's thread,
  `TJackDriver.cpp:372-379`). Direction: an xrun from another thread only
  counts (the atomic `m_xrunCount` already does) and sets a flag; the
  audio thread or the GUI's watchdog turns it into the signal. No queue
  call from any thread but the audio thread.
- **T4 (high): race in the stream windows.** The GUI writes `m_streamStart`,
  `m_streamEnd` and `m_sourceStartLocation` of a reader in place
  (`TAudioClip.cpp:805`, split/trim at `:263,344,356,414,761`) while the
  scheduler thread (`transport_in_window()`) and a seek step
  (`TBufferedAudioStreamReader.cpp:318-339,405`) read them. Only while editing
  during playback. Proposal (awaiting Remon): a `Window{start, end,
  sourceStart}` behind a mutex, set in one call, copied once per step; a TSan
  test. Describe first what happens to audio already in the ring. Checked in the
  code 2026-11-02: still so, `set_stream_location_window()` writes two plain
  `TTimeRef`s, `TAudioClip.cpp:807`.
- **T5 (high): imports and merges resampled at the device rate**
  (`TBufferedAudioStreamWriter.cpp:60`; Fable review 2026-10-25): with the
  device rate ≠ the source rate a converted import comes out at the wrong
  length and pitch. Runtime test first (New Project dialog converting a file,
  device rate ≠ source rate). Read in the code 2026-11-02, not run: the writer now
  gets the device rate, but `TAudioFileCopyConvert.cpp` reads `nframes` at the device
  rate and adds them to the location at the file's rate, so the location runs away
  from what was read when the two differ. `TAudioFileMerger.cpp:95` goes the same way.
- **T6 (medium-high): split `TBufferedAudioStreamReader` into the source
  record and the live stream.** Record always present per clip; `open(record)`
  gives a stream or nullptr; `m_error`, `init()`, `m_isReadSourceValid` go;
  relinking a missing file becomes possible; fixes the unchecked dereference
  in `AudioClipEditDialog.cpp:125`. The direction for the GUI (Remon,
  2026-11-23): a view gets the source's id and asks the file's information
  (name, rate, channels) of the source by that id (the pool's `find()`,
  object-ids.md), not through the clip. Also: no `config()` below the app (the
  recording settings first; removes the link cycle that blocks core tests);
  renames `m_readSource` → `m_playbackStream`, `m_writer` →
  `m_recordingStream`, `m_readSourceId` → `m_sourceId`; with it the
  `TAudioWriter` close result and `TAudioFileMerger`'s missing
  `finish_file()` (review finding #18).
- **T7 (medium-high): a recording's written-frame count is in input
  frames.** `TBufferedAudioStreamWriter::m_writtenFrames` counts frames at
  the device rate (`TBufferedAudioStreamWriter.cpp:169`), while
  `TWaveform.cpp:99` and `TPeakBuildService.cpp:104` read it as the file's
  frames at the file's rate: a wrong live-waveform length and peak build
  when the rates differ (Fable, review of the audiofileio API work order,
  2026-10-27). Corrected 2026-11-02: those two read `TPeakStream::written_frames()`,
  not the writer's count, whose only user is the empty-take check, and the live
  length is right: frames and rate are both the device's. What is left to check: a
  recording at another project rate gets its peaks at the device rate.
- **T8 (medium): NaN to the output.** Prevent at the reader boundary on the
  decoder's output (before the resampler); a safety net in
  `TAudioDevice::run_one_cycle()` before `m_driver->write()` (NaN also comes
  from plugins: a named exception to "prevent, do not detect"). Export is not
  covered by the net: a third place, or out of scope.
- **T9 (done 2026-10-27: reviewed by Remon, merged `aade2a79`): audiofileio errors** (`doc/design/audiofileio-errors.md`):
  one error type, `std::expected` for open, close and the rate, a result
  with the count and the error for every block call, decoders and encoders
  included, `close()` required (with it the merger's missing close,
  `TAudioFileMerger.cpp:121-124`), `TAudioResampler::valid()`. With it:
  `MadAudioReader` checks its `seek(0)` at open (`:587`), FAAD's dead
  `if (!d)` and its size narrowing (`:600`, `:256`). Before T10, which needs
  its error.
- **T10 (medium): read errors are hidden in core.** The reader reports them
  now (a short count on both paths, done in `scenario-decoder`); the stream
  logs or ignores the count and sets IN_SYNC
  (`TBufferedAudioStreamReader.cpp:381-384,465-469,501`), and the peak build
  stops at a damaged part (`TAudioFileBuildSource::read()` returning -1 on
  an error, as its contract says, is decided here, not in T9). The error
  reaches the stream through T9. Wanted behaviour first (open question O1,
  parked 2026-10-27): silence and one log line per stream, or a read-error
  state and a signal to the clip.
  Note (Remon's review of W1–W4, 2026-10-28): the same error comes back.
  The resampled path reads ahead, so a read gives all its frames plus the
  error met beyond them; the next read sees the decoder's error state,
  repositions, the seek succeeds (the damaged part lies further on), the
  error is cleared, and the read-ahead hits the same part again: at least
  two reports of one fault, each costing a seek (MP3: with pre-roll). Not
  wrong, but "one log line per stream" needs de-duplication by position,
  not by count.
- **T11 (dropped 2026-10-31 with T73): MP3 without libmad goes to libsndfile,
  whose seeks are not exact.** MP3 no longer goes through MAD or libsndfile
  (`doc/design/mp3-decoder.md`).
- **T12 (medium): TTimeRef frame-conversion cleanup.** One symmetric style
  (`from_frames` ↔ `frame_at_or_before/after`), one call for rate-to-rate
  counts, one call for `to_nframes(frame_*(...))` (8 sites). The text/QTime
  family moves to core in the Qt-free step below.
  Order (Remon, 2026-10-30): first the frame-conversion cleanup above, then
  Qt-free (the revision goal below), with the higher universal rate in the
  same opening, so TTimeRef is not broken open twice.
  Revision goal (Remon, 2026-10-30): TTimeRef becomes fully independent of
  Qt, a bare arithmetic type in support, plain C++. Everything that needs
  Qt moves to core.
  - In support (plain C++):
    - `qint64` to `int64_t`. Careful: `qint64` is always `long long`;
      `int64_t` is `long` on Linux x86-64 but `long long` on macOS and
      Windows, the same type as `qint64` there. Overloads on `qint64`,
      `int` and `uint64_t` that compile on Linux collide on macOS and
      Windows (and the reverse). The rule that solves it: one integer type
      in the API, no overloads on several integer types, the meaning in
      the name (the private raw constructor and named factories, e.g. one
      for universal units and one for frames at a rate). Not as a rename
      on its own.
    - `Q_ASSERT` out (9 `Q_ASSERT` + 3 `Q_ASSERT_X` in `TTimeRef.h`/`.cpp`,
      partly in `T_REALTIME_SAFE` functions), replaced by an assert macro
      of support's own.
    - No `QString`, `QLocale` or `QRegularExpression` in TTimeRef any more.
  - To core (the Qt side):
    - Text and parsing: `TTimeRef.cpp` from line 143 to the end
      (`timeref_to_*`, `*_to_timeref`) becomes a formatting helper of its
      own; outside TTimeRef 57 lines in 20 files use it (counted
      2026-10-30).
    - `Q_DECLARE_METATYPE(TTimeRef)`: now `TTimeRef.h:304`, used in
      `PCommand.cpp`, `TFadeRangeCommand.cpp` and `Traverso.cpp`.
    - Open: whether QML needs a value type for TTimeRef (`Q_GADGET`)
      depends on how much QML the timeline gets. Not designed now.
  - Gain: `TTimeRef.h` now pulls Qt headers into every library that uses
    it (among others through `TIOStream.h`); a Qt-free TTimeRef removes
    that.
  - With it, the timebase: the universal rate from 28,224,000 to
    112,896,000 for rates above 192 kHz, and the upgrade of old projects
    (by the project file converter, T42; no load code for old files). It
    touches the same raw constructor and factories (Foundations: "TimeRef
    enforcement and timebase"; T27; "Decisions waiting": the upgrade path
    before a release).
  Added (Remon, 2026-11-13, from `timeline-index`, where the first named
  factories came: `zero()`, `invalid()`, `is_valid()`, `from_frames()`,
  aa8d9ccd):
  - It starts with an inventory of the callers outside TTimeRef:
    `universal_frame()`, the raw constructors, `INVALID`, the frame
    functions, and the casts between `qint64`, `long long`, `int64_t` and
    `nframes_t` around them (e.g. `TAudioClip::process()`). Per caller: a
    boundary or logic. Code outside TTimeRef is part of the refactor, not
    left behind.
  - One internal type, `std::int64_t`, also for `INVALID`, hidden behind
    `invalid()` and `is_valid()`; `TTimeRef::UniversalFrame` as its alias
    for the boundaries that need the raw number (project file, peak file,
    hash).
  - The frame functions (`frame_nearest()`, `frame_at_or_before()`,
    `frame_at_or_after()`, `frames_covering()`) return `std::int64_t`:
    signed (a position relative to a cycle can be negative) and 64-bit
    (2^32 frames at 48 kHz is about 25 hours).
  - The constructors with a raw number private; callers use named
    factories. No casts to hide an ambiguity.
  - `frames_in_cycle(start, end, cycleStart, cycleFrames, rate)` ->
    `{offset, count}`: the one place where a signed 64-bit frame position
    meets a cycle's `nframes_t`, tested on its own.
  Where it meets what is above: the int64_t point and "the raw constructor
  private, named factories" are the same goal as the revision goal's first
  point. `frames_in_cycle()` takes the place of "one call for
  `to_nframes(frame_*(...))` (8 sites)". Two conflicts:
  `from_frames()` has two overloads today (`nframes_t` and `uint64_t`),
  against "no overloads on several integer types"; and the
  `Q_ASSERT_X` count is outdated, since `timeline-index` added one to every
  arithmetic operator (now 18 more), and they move to support's own assert
  macro with the rest.
- **T13 (medium): clocks.** One function per domain: monotonic for intervals
  (driver cycles, scheduler, rings, autorepeat, profiling), wall time only
  where stored; stored times in UTC (backup file name, session log header).
  Also: `TTimeRef::get_*seconds_since_epoch()` use `high_resolution_clock`
  (the wall clock in libstdc++) for intervals, and return `long`, which is
  32 bits on Windows: nanoseconds since 1970 overflow there (`qint64` or
  `trav_time_t`).
  With it (Remon, 2026-10-28): the thread's own CPU time next to the
  monotonic clock, to see whether the CPU goes where it should: to
  Traverso's code, or to the system.
  - The DSP load stays elapsed time against the period (the deadline,
    what decides a dropout). The thread's CPU time is what Traverso's code
    costs; the difference is the system's share (preemption, interrupts,
    drivers, power management).
  - Linux and macOS: `CLOCK_THREAD_CPUTIME_ID`, per cycle, nanoseconds (a
    system call on Linux, not the vDSO: `T_REALTIME_SAFE_BY_CONTRACT`).
    This is the precise measurement, for development.
  - Windows: no per-cycle time (`GetThreadTimes` counts in scheduler ticks
    of about 15.6 ms; `QueryThreadCycleTime` gives CPU cycles, not time):
    only a share over the meter's interval, the thread's cycles against
    the cycles that passed. Enough to tell Traverso's share from the
    system's. What Traverso's code costs is about the same as on Linux
    (same code and, with MinGW, the same compiler and the AVX2 path); the
    system's share is not, and on Windows it is where the trouble usually
    is (drivers that hold a DPC too long, MMCSS priorities). A user with
    dropouts and a low Traverso share: point to LatencyMon.
- **T14 (medium): strength of the unique IDs.** `create_id()` = seconds × 10⁹
  + `rand()` seeded by seconds; collisions possible across seconds and between
  two instances. Investigate where uniqueness is assumed, then a stronger
  scheme (format change through the project converter).
  2026-11-04: branch `object-ids` (`doc/design/object-ids.md`) gives tracks,
  clips and songs new ids, saved as `objectid` next to the old `id`. Left of
  T14: references between objects on the new ids, the project UUID, the
  conversion of old projects (T42), then the old ids go.
- **T15 (medium): each lib and a headless test on its own.** File format
  enums out of `support/defines.h` into audiofileio; the encode settings
  without dsp headers; the app without ALSA and lilv headers.
  With it (API review I2, 2026-10-27): `TAudioEncodeSettings` gets one format
  field: `M4A` in `FileFormat`, `create_audio_encoder()` chooses by
  `fileFormat`, `writerType` and the dead `blockSize` leave the settings
  (`writerType`/`fileFormat` must agree today without a check).
  With it, `support/defines.h` goes once the enums are out. Done before
  (2026-10-28, `a9091f38`, `e47c4deb`): the basic types in `TTypes.h`
  (`trav_time_t` as `std::int64_t`, no Qt), the rest of `defines.h`
  removed (relaytool, the Windows shim, `PortFlags`, profiling), every
  other include switched; four files still include `defines.h` for the
  enums: `TExportSpecification.h`, `TAudioEncodeSettings.h`,
  `TAudioFileCopyConvert.cpp`, `TAudioFileMerger.cpp`.
- **T16 (medium): `transport_position` test failed 3 times under ctest load**
  (2026-10-27, Clang and GCC; not reproduced in 72 parallel runs). First find
  out which check: a torn read is a real race in the frame clock's seqlock, a
  starved reader only a test too tight for a loaded machine. Seen again on
  2026-10-31: "the reader is not starved by the writer", under `ctest -j4` and
  once alone; 30 runs alone after that all passed. Was T74 for a moment.
- **T17 (medium-low): a WavPack file of unknown length** reports 2^32-1
  frames (`WavpackGetNumSamples()` -1, `WPAudioReader.cpp:45`): a clip of
  27 hours, and an error state at its real end.
- **T18 (done 2026-10-27 with T9): `WPAudioWriter::write_block()`** closes the file and
  nulls `m_wp` on a failed write without a log line, and
  `WavpackCloseFile()` is never called afterwards (`WPAudioWriter.cpp:137-141`,
  `close()` returns at `:240-242`): a leak and a silent failure.
- **T19 (medium-low): parallel readers for a long compressed file's peak
  build**; then `TIOIdleTask::weight()` goes. Design note:
  `peak-records.md` section 7 (Remon, 2026-10-31), after the release.
- **T20 (done 2026-10-28: merged `9ab838d7`; built otherwise than planned, see Built): `TChannelBuffer` operations auto-vectorised, hand SIMD
  retired.** Measure first. Three variants on Linux: the portable loops,
  the SSE assembly, and AVX2 through `target_clones("avx2", "default")` on
  the portable loops (Remon + review, 2026-10-28). Then decide which stay.
  - The test needs its own reference: a plain scalar loop in the test,
    never cloned. With `target_clones` on `portable_*`, "the portable
    version" is the AVX2 clone on an AVX2 machine, and the test would
    compare AVX2 with AVX2.
  - FMA: with an "avx2,fma" target, or contraction allowed (GCC's default
    in GNU mode is `-ffp-contract=fast`), `dst += src * gain` skips a
    rounding and differs from SSE in the last bit. Compare with a
    tolerance (the test has 1e-6 for gain and mix, peaks exact), or
    `-ffp-contract=off` for that file.
  - `target_clones` needs ifunc: Linux with glibc only. macOS has
    Accelerate (and Apple Silicon is ARM); Windows would need a separate
    TU with `/arch:AVX2` and a choice through `TCpuFeatures` (CPUID leaf 7
    plus the OS check with `xgetbv`): only if the Linux measurement shows
    it is worth it.
  - **Built** (measured first: `doc/design/t20-buffer-operations-measurement.md`):
    the SSE assembly is gone (`sse_functions*.S`, `WANT_SSE`,
    `SSE_OPTIMIZATIONS`). No `target_clones`: the same loops
    (`TBufferOperationsLoops.h`) in their own translation unit with
    `-mavx2` (x86-64 with GCC or Clang, MinGW too; not macOS, which keeps
    Accelerate), chosen at run time through `TCpuFeatures::avx2` (CPUID
    leaf 7, XGETBV); the compiler's target decides whether the file is
    built. The peak in the GCC/Clang vector extension (no compiler
    vectorises a maximum in one chain), `maxps` on x86, 4 lanes portable
    and 8 in the AVX2 file; the mixes with `__restrict` (GCC's -O2, as
    Debian builds, refuses the overlap check otherwise; safe since T64).
    No -O3 needed. The test compares every implementation the machine
    runs with its own scalar loops, exact on x86 (no FMA there).
    Freewheel throughput of Minidisk opname: master 814×, portable 902×,
    AVX2 1189×. 32-bit x86 dropped with it (`456432df`).
- **T21 (low, Ben): Traverso's AAC writer** drops the first 2048 frames and
  writes raw ADTS into `.m4a`.
- **T22 (low): the export dialog's MP3 and Ogg options** do nothing (fixed
  VBR quality); map them to libsndfile or drop them.
- **T23 (low): the waveform library's error style** (`TPeakFile::Status` +
  `QString*` + sticky `error()`, `TPeakStream.h:55-70`) follows T9, so one
  style remains.
- **T24 (low): an MP3 whose last frame is cut** is now an error at its tail,
  and every read there costs a seek with preframes (the tag says more than
  the scan found, the read fails where the audio ends).
- **T25 (low): FAAD's seek pre-roll assumes AAC-LC**: HE-AAC may decode
  wrongly after a seek; needs a test file, or document the limit.
- **T26 (low): `sf_strerror(nullptr)`** reads libsndfile's global last-open
  error (`SFAudioReader.cpp:46`): with readers opened at the same time on
  worker threads the message can belong to another file. Verify, with T9.
- **T27 (low): `TAudioReader::output_frame_count()`** at another rate can be
  one frame high for file rates that do not divide the universal rate (37.8,
  50 kHz): the length is rounded up by less than one unit. With the timebase
  task.
- **T28 (very low): recovering a damaged file** (what to do when the decoder
  keeps returning errors).

### Not ranked yet (Remon places them)

From the audiofileio API review (`doc/design/audiofileio-api-review.md`,
2026-10-27):
- **T44 (done 2026-10-28: merged `660ab5ea`, failures as KNOWN entries T46–T48) A round-trip test of every writer and reader** (high; Remon,
  2026-10-27): every writer × data format × 1, 2, 6 channels through
  `TAudioWriter` and back through `TAudioReader`; float exact, integer
  within the dither, lossy by level, placement and channel order. W0 of the
  API work order, built first so it checks W1–W4.
- **T29 (done 2026-10-28: W0–W4 reviewed by Remon and Fable, merged `660ab5ea`) The API review's work order** (no rank: approved by Remon once Fable
  approves the document, built after midnight): W1 buffers (the scratch
  into the library, `TAudioBuffer` → `TChannelBuffer`, `TFileIOBuffer` →
  `TAudioBuffer`, the threading sentence), W2 the writer stops after a
  failed write, W3 the buffers' hygiene and small header cleanups, W4 the
  resampler choice as one typed value in `support`. I2 joined T15.

From the Fable review of the `audiofileio-errors` branch (2026-10-27, existing
code):
- **T30 A recording on a full disk** keeps calling `rb_file_write()` per slot
  after a write error (`TBufferedAudioStreamWriter.cpp:158-162`): one log
  line per slot, and the stream does not stop (with T10).
- **T31 `FaacAudioWriter::write()`** returns 0 after a failure mid-loop although
  earlier chunks were written (`:218-246`).
- **T32 `WPAudioWriter::write_block()`**: a short `fwrite` without `ferror`
  leaves a stale `errno` in the detail (`:145-149`).

- **T33 Discuss first:** `TAudioReader`'s resume after `read_file_frames()` (KISS:
  keep or plain reposition) and `set_output_rate_and_resampler()` repositioning
  with an index at the old rate.

Other open tasks:
- **T34 Freewheel as its own task**: the export runs on it;
  bounded waits; close while freewheeling hangs (reader waits up to 1 s per
  stream per cycle, then a modal dialog in `TProject::disconnect_from_audio_device()`).
  With it (Remon, 2026-10-28, a mixdown in freewheel on PipeWire): the
  watchdog reports "the PipeWire audio thread stopped processing" and
  switches to the Dummy driver (`TAudioDevice.cpp:1016`); freewheel on
  PipeWire does not work (not yet analysed).
  - **Remon's design (2026-11-28):**
    - **Freewheel is not real time:** in freewheel the audio thread may
      block when io cannot keep up. Waiting is accepted behaviour there, not
      a failure.
    - **On the Dummy driver:** the process callback is taken out of the
      real driver for the export. A Dummy driver is started and runs the
      export range in freewheel, then the callback goes back to the real
      driver. A driver's own freewheel (JACK, PipeWire) is supported as well (Remon, 2026-11-30: the design input below).
    - **The export goes through the call graph:** the mix is routed into an
      audio recorder, with a start and stop over a range.
  - **From the RAB PoC (`poc/rab`):** a freewheeling read waits on its
    stream's wake, with a one-second watchdog. That can last until the
    watchdog when no one asks io for the next refill, because io refills
    once a tick and the waiting read blocks the cycle. The export's cycle
    must tick io before it reads (or the stream must reach io).
  - **Design input: io is the pulse (research and Remon, 2026-11-30).**
    Freewheel is for the export: a client blocks the graph's callback
    until its cycle is done, also when that needs io. No frame may be late
    in an export (a late frame is a corrupt file).
    - **Where the wait is:** one place for every driver, at the start of
      `TAudioDevice::run_cycle()`, after the messenger is applied (so it sees
      this cycle's position) and before the call graph, only when not real
      time: a small named function with `T_BLOCKING_BY_DESIGN(...)`, the
      "bounded wait" of `realtime-audio-path.md` §5. Not in the stream's read
      or write, and not in the track: both would block inside the real-time
      path, mid-cycle, one stream at a time.
    - **io gives the beat, the song decides:** io signals one wake after each
      finished transfer while freewheel runs (a new route, 10b's); the song
      answers a readiness callback, registered as the process callbacks are,
      by asking its streams for the cycle's range (`rt_has_frames()`,
      `rt_can_fill()`); the audio thread runs the cycle only on a yes. io
      knows no cycles; the streams answer and do not wait. Throughput is
      io's: refills follow the fill level, so io works ahead and the cycle
      waits only when io really falls behind. A look-ahead of K periods
      lowers the number of wakes (a tuning, K = 1 first).
    - **Every driver the same:** the null driver's thread, JACK's and
      PipeWire's are threads that knock as fast as they can; the wait behind
      `run_cycle()` decides when the cycle goes. The null driver's thread
      stays (io's thread would run the call graph on an io worker and learn
      cycles; an export thread of its own would be a second loop).
      Native freewheel is supported: JACK's today, PipeWire's needs its
      driver (`supports_free_wheeling()` is false there).
    - **The watchdog:** in freewheel a long wait for io is normal, so
      Traverso's watchdog (today it switches to the Dummy driver,
      `TAudioDevice.cpp:1016`) takes the wait's own timeout as its deadline,
      not the cycle period. When io gives no beat in time, the export stops
      with an error and writes no zeros.
    - **A check for free:** in an export no stream counts a late frame; one
      that does is a bug in the pulse, reported as a failed export.
    - **Rejected:** a cycle that runs held (transport still, nothing
      written) while io is not ready: it polls through cycles and every
      client must honour "held"; rerunning a late cycle: plugins, transport
      and recorders cannot roll back; io running the transfers on the
      export's thread: no parallel workers, a second way to run transfers.
    - **Not checked:** how long jackd and PipeWire let a client block in
      freewheel; the export's timeout must stay below it.
  - **New code must not stand in the way of this:** freewheel and the
    export stay this task.
- **T35 Split `TSheet::transport_control()`** into an audio-thread callback and a
  GUI function (removes 3 of the 7 Clang `-Wfunction-effects` reports).
  With it (TAudioDevice review, 2026-10-28): `transport_start/stop/locate`
  call the client's real-time callback on the GUI thread and share
  `m_transportControl` with the JACK slave path on the audio thread.
- **T36 Clip fader offset in the start cycle**: the gain curve is shifted by
  `offset` frames in a clip's first cycle (FIXME in `TAudioClip.cpp`).
- **T37 Readahead and sample-exact clip edges** (reads more frames than processed
  at a clip edge; stream windows that do not hold the clip's window).
- **T38 Recording data safety**: header length 0 until close; risk analysis and
  ROI first (`recording-data-safety.md`).
- **T39 Zoom state into a controller** (branch 3); **PlayHeadMove as preview →
  commit**; **feedback for targeted items**; **waveform presentation logic to
  the model** (with the Qt Quick canvas); **waveform display modes**.
- **T148 An action scope in the edit domain; no `TRt` type outside core
  and audioruntime** (Remon, 2026-11-12; milestone: the controller
  migration, `TCommand` to controllers, branch 3). `principles.md`: a
  user action that changes something the audio thread reads is one
  transaction, which a controller opens through an action scope named in
  the edit domain, a thin wrapper around `TRealTimeTransaction`. Not before:
  - the action scope comes with the first controller that changes
    something the audio thread reads;
  - the places that use `TRealTimeTransaction` directly move onto it as their
    commands become controllers, not as a separate pass: in
    `src/commands` `CommandGroup.cpp`, `Fade.cpp`, `MoveCurveNode.cpp`,
    `TAddRemoveCommand.h/.cpp`, `TFadeRangeCommand.cpp`;
  - `src/sheetcanvas/dialogs/AudioClipEditDialog.cpp` (six edits, each
    in its own transaction) and `src/traverso/TMainWindow.cpp` (the
    marker move of an import, through `TAddRemoveCommand`'s
    `TRealTimeTransaction&`): they move when their actions go through
    controllers.
  Done when no file outside core and audioruntime includes a `TRt` type.
- **T149 `TAudioTrack::get_end_location()`: the end of the clip that ends
  last** (Fable 2026-11-12, finding 14; low). **Done on `timeline-index`
  (2026-11-13, Remon's work order step 2): `TTimeLineEntityIndex::latest_end()`,
  tested.** It returns the end of the last-starting clip
  (`sorted_clips().back()->get_location_end()`), wrong when an earlier,
  longer clip ends later. Pre-existing, ported as is in step 5. Rank set by
  the agent: Remon to place it. Done when it returns the latest end of
  the track's clips.
- **T150 One audio thread watchdog, as a thread, not a GUI timer**
  (Remon, 2026-11-13; rank: Remon to place). Today there are two:
  `WatchDogThread` in `TAudioDeviceThread.cpp` (SCHED_FIFO 90, every 5 s,
  `SIGABRT`; only for the drivers that run in `TAudioDeviceThread`: ALSA,
  Dummy, PortAudio) and the `QTimer` of `TAudioDevice` (2c23ef7a,
  2026-10-15: no cycle for 2 s, switch to Dummy). The timer runs on the GUI
  thread: a busy GUI checks late and then judges the whole blocked time.
  In the perf runs of 2026-11-13 a 4.7 s project load at 64 frames tripped
  it every time (PipeWire's stream could not start meanwhile, T151); its
  commit message's "a busy GUI no longer counts" is wrong. One watchdog
  thread for every driver, started by `TAudioDevice`, reading
  `m_cycleCount`:
  - it judges only while the driver should deliver cycles: after the
    first cycle, and not while the stream is paused by the server (a rate
    or device switch, Bluetooth, suspend; a state the driver sets);
  - a start-up time-out of its own for a stream that never runs;
  - the reaction (Remon, 2026-11-13): a driver that stalls is replaced
    by the Dummy driver, through the GUI thread (`set_parameters()`);
    when the Dummy driver stalls too, the application exits at once,
    without saving the project: at that point it is most likely a memory
    bug, and the application must let go of everything;
  - a priority it cannot get is reported (today `pthread_setschedparam()`
    fails silently).
  Done when the GUI timer and `WatchDogThread` are gone, one thread
  watches every driver, and a GUI blocked for seconds trips nothing.
  `tsmp().stop()` at the application's end does not ask the watchdog
  (Remon, 2026-11-18): its worker waits with a deadline (50 ms) and ends
  also without an audio thread (test `messenger_stop_dead`).
- **T151 PipeWire: the main loop in a thread of its own
  (`pw_thread_loop`)** (Remon, 2026-11-13; rank: Remon to place). Today
  `pw_loop_new()` with its fd on a `QSocketNotifier` iterates the main
  loop on the GUI thread (`TPipeWireDriver.cpp` 94, 222–226), so a busy
  GUI keeps a stream from connecting or starting and delays every state
  change. With `pw_thread_loop` the GUI takes the loop's lock only around
  its calls (`setup()`, `start()`/`stop()`, the destructor); the loop's
  events go to the GUI thread as queued signals (the state callback's
  `driverSetupMessage` already is one). In the same task: a core listener
  (error, disconnect), so a PipeWire server that goes away is noticed
  (`pipewireShutDown` is connected in `TAudioDevice.cpp` but never
  emitted). Not in it: `param_changed` (a rate change by the server is
  not handled; a task of its own when needed). Done when a project load
  of seconds does not delay the stream's start.
- **T152 A memory pool for locked audio memory, in support, owned by the
  application**
  (Remon, 2026-11-13; rank: Remon to place). Today every slot of every
  stream allocates and `mlock()`s its own `TLockedChannelBuffer` per
  channel (`TBufferedAudioStream::prepare_ring_buffers()`,
  `TQueueBufferSlot`): 1 s per stream, `rate / bufferSize` slots. With
  2000 clips at 48 kHz / 64 frames that is about 3 million `new` +
  `mlock()` calls on about 750 MB, 4.7 s of GUI thread at project load
  (Release; profile 2026-11-13: half of the GUI thread's samples under
  the slot constructor, most of them in the kernel), and again at a
  buffer size change and at the close. Remon's design: a pool in the
  ioscheduler that allocates and locks memory in chunks of huge pages;
  every locked buffer of the stream readers and writers asks the pool
  instead of allocating itself. An interim solution for the number of
  allocations, so for the load time; not for the amount of memory in
  use, which stays as it is. Done when a stream's buffers come from the
  pool and the load at 64 frames no longer scales with the slot count.
  - Turned around (Remon, 2026-11-25): the pool is not the ioscheduler's.
    Locked memory has users outside io: the buses' channels
    (`AudioChannel.h:70`), PortAudio's buffers (`TPortAudioDriver.h:66-67`),
    the session's curve buffer (`TSession.h:160`), `RingBufferNPT`
    (`RingBufferNPT.h:43`; the SpectralMeter, CoreAudio's input ring). The
    pool lives in support: one budget for every user, owned by the
    application (`Traverso`), lent to its users, no singleton, never called
    on the audio thread. The rings grow it inside an io job; the small users
    grow it at their setup, on the thread they use today, under the same
    mutex; no user makes a thread of its own. The pool outlives its users
    (the first member of `Traverso`).
  - Sizes (Remon, 2026-11-25):
    - It grows by huge pages. Here that means 2 MiB chunks, aligned, with
      `madvise(MADV_HUGEPAGE)`: transparent huge pages run in madvise mode,
      and no explicit huge pages are reserved (`HugePages_Total: 0`), so
      `MAP_HUGETLB` would fail without the administrator. Where the system
      has no huge pages, the chunks are the same size with normal pages.
    - *Overruled 2026-11-28 (decision log, growing ahead): the start sizes
      below give way to a need the GUI sends as an io job (step 9d, used in step 11).*
    - One huge page at the start for the small users. That is 64 channels
      at 8192 frames, more at smaller buffers; they grow it at their setup
      if they need more.
    - The large users (the rings) start with what a user may lock without
      extra privileges: the `RLIMIT_MEMLOCK` soft limit, which is the
      kernel's `MLOCK_LIMIT` of 8 MiB on kernels since 5.16 (64 KiB before),
      or 8 MiB when the limit is unlimited (the audio group, as on this
      machine). 8 MiB is about 21 stereo 48 kHz streams of today's 1 s
      ring. They grow from there inside io jobs.
    - Past the lock limit, the pool still grows but the chunk stays
      unlocked, and it is reported once, as a failed lock is today
      (`TChannelBuffer.h:58-69`, `TInformUser.cpp:49-54`).
    - To measure: at which project sizes the rings use the start size, with
      one ring per clip today and with streams assigned by the cursor (the
      PoC): the pool's peak, the number of huge pages, and the load time
      (4.7 s above).
    - To know: on a kernel without PREEMPT_RT, compaction may move locked
      pages (`vm.compact_unevictable_allowed` is 1 here). That is a minor
      fault on the audio thread that `mlock()` does not prevent.
  - Remon's design (2026-11-28, after the RAB PoC):
    - **A sub-pool per size:** every request of one size comes from the same
      class of fixed-size blocks. No fragmentation, and the indexing is a
      free list per class (hand out and take back in O(1)). The pool has
      few users, and most ask one size.
    - **One mutex for all requests:** they come from io's workers or the
      GUI, never from the audio thread.
    - **A class grows by chunks of 2 MiB** (huge pages, `madvise`), locked
      once per chunk and cut into blocks of its size.
    - **The RAB's block is one channel:** a mono stream asks one, a stereo
      stream two, from the same class.
    - **The RAB's size divides 2 MiB exactly**, and grows with the rate:
      - 44.1/48 kHz: 32 × 2048 frames, 256 KiB per channel, 8 per chunk;
      - 88.2/96 kHz: 512 KiB, 4 per chunk;
      - 176.4/192 kHz: 1 MiB, 2 per chunk.
      20 blocks ahead and 12 behind (0.85 s and 0.51 s; Remon, to be
      adjusted after measuring).
      The time in the buffer stays the same at every rate.
    - **A rate change:** a stop and start of the audio thread. io gives every
      RAB back and the new rate's class is used from then on. A class that
      is empty can give its chunks back.
  - Later, not in the PoC of 2026-11-25: moving today's `mlock()` users to
    the pool. Today there are two implementations of the lock,
    `TChannelBuffer` (dsp) and `RingBufferNPT` (support). Without a singleton
    the pool is passed down, so the constructors of the small users (via
    `AudioBus`, `TSession`, the plugins) get it as a parameter.
  - Replaces an interim of rebuild phase A (Remon, 2026-11-21): a stream's rings are made in its first seek on a pool thread (`TBufferedAudioStream::step()`; the contract of `TIOStream::prepare_ring_buffers()` says so); with the pool that place is designed again.
  - Step 8 of the revised phase B (2026-11-28, branch `phase-b/memory-pool`):
    `TLockedMemoryPool` in support, with its test (`locked_memory_pool`). Not
    yet owned by `Traverso` and without a user: the RAB (step 9) is the
    first, and the pool goes into `Traverso` with it. Making 200 buffers of
    256 KiB (100 stereo RABs at 48 kHz): from the pool after its first use
    about 4 µs, against 14–16 ms for `new` + `mlock()` (27 ms with the zero
    fill); the pool's first growth (25 regions) 8–24 ms.
  - Growing ahead (Remon, 2026-11-28): the GUI computes the need from its
    schedule (the most clips inside the window at once, times their
    channels) and sends it as an io job; io's worker calls the pool's
    `reserve(needs)`. The growth at `take()` stays as a safety net.
    Built in step 9d (`reserve(needs)`); the GUI's computation of the need comes with step 11 (the switch). Reason: the
    first growth costs 26–229 ms at 100 MB (huge pages found by compaction),
    and would otherwise land on the first large seek.
  - Per region (Remon, 2026-11-28, built in step 8): a region whose last
    buffer comes back goes to the pool's free regions, still mapped and
    locked, for any class; `take()` fills the fullest region of its class
    first. So regions go where they are needed, and a rate or buffer size
    change gives the new size classes the same regions.
  - **Designed and built in step 9d (2026-11-28): giving memory back** (`reserve(needs)` both ways, one region of margin). Was open: the pool never gave memory back to the system. Its locked
    memory stays at the highest need until the application ends (a large
    project followed by a small one keeps the large one's). The free regions
    are the ones to give back; when, and up to which need (the GUI's
    `reserve()` of step 9d) was to be designed.
  - Words: the code says region for the design's chunk (2 MiB) and buffer
    for its block (one channel), because block is the RAB's word for 2048
    frames. `take()` passes over the class's regions to find the fullest
    with room (option C); `give_back()` is O(1).
  - **Designed and built in step 9d (2026-11-28): telling the user** (the owner's function, given to the pool's constructor). Was open: telling the user about a failed lock. The pool logs the first
    unlocked region (`TLOG_W`) and counts them (`unlocked_regions()`), but
    has no route to the user, as `TChannelBuffer`'s handler has through
    `TInformUser`. Reading the count to find the event would be polling; the
    route is a question for Remon when the pool goes into `Traverso`.
  - **Not done: the Windows and macOS parts** of `TLockedMemoryPlatform` are
    written, never compiled. On Windows `VirtualLock()` is limited by the
    minimum working set (a few dozen pages), so every region would stay
    unlocked without `SetProcessWorkingSetSize()`; and `VirtualAlloc()`
    aligns to 64 KiB, not to the region.
  - Solved in step 9d (2026-11-28, Remon: map outside the mutex): a region was mapped and locked under the pool's mutex, so a
    `reserve()` of many regions in one lock holds every other `take()` and
    `give_back()` for the whole growth (26–229 ms at 100 MB). Grow one
    region per lock.
- **T153 `-ffp-contract=off` project-wide** (Remon, 2026-11-14; rank: Remon
  to place). Same bits on every platform; needed once reference renders are
  compared across platforms. Costs a little speed on ARM, nothing on x86-64
  today (GCC builds `-std=gnu++23`, default `-ffp-contract=fast`; there is no
  FMA to contract into without `-mfma`; on ARM64 FMA is always there).
- **T154 The `audio_recorder` test fails rarely under parallel ctest**
  (Remon, 2026-11-14; rank: Remon to place). Assert "TSMP: event from other
  than GUI thread" (`TRealTimeMessenger::post_from_gui_thread()`), seen once
  on `pan-law` (GCC Debug, full `ctest -j6`), 20 runs alone green. Treat it
  as a possible real bug:
  1. reproduce in a loop and count;
  2. log the sending thread and a stack in the assert (test build only);
  3. only if the test never created the queue on its main thread, add
     `tsmp()` at the start of its `main()` and show the loop no longer
     fails over the same number of runs. If the event comes from recorder
     code on another thread, it is a recorder bug.
  Related: the TSan data race in the same test
  (`TBufferedAudioStreamWriter::set_recording()` written on the GUI thread,
  read by the I/O thread; `reports/night-2026-11-14.md`).
- **T155 `TAudioTrack::process()`: a stale comment and the pre-fader
  plugins' result** (Remon, 2026-11-14; rank: Remon to place). The comment
  "Get the render bus from sheet, a bit hackish" describes code that is
  gone; and the pre-fader plugins don't count in `processResult`, so a
  plugin tail without clips skips the meters and the post sends. Is that
  intended?
- **T156 Sends rebuild: pre-fader sends tap after the pre-fader plugins**
  (Remon, 2026-11-14; rank: Remon to place). Today they tap before them.
  Sends were never released, so free to change.
- **T158 A mono bus track pans into a stereo bus with the pan law**
  (Remon, 2026-11-14; with the routing and sends work, T40 and T156; rank:
  Remon to place). In a DAW a mono bus is panned where it is mixed into a
  stereo output: one channel becomes two, with the pan law (equal power),
  as an audio track is. Here a mono bus track's process bus has one channel
  and the pan works inside it, with the balance: panned right, its only
  channel gets softer, and nothing places it between two speakers. Bus
  tracks keep the balance until then (`doc/decisions.md`, 2026-11-14). A
  stereo bus keeps the balance.
- **T159 A clip's edge set in one call** (done 2026-11-15 on
  `recording-session`: clip placement step 2, `TAudioClip::set_placement()`;
  Remon, 2026-11-14; rank: Remon to place). `TAudioClip::set_left_edge()` changes the clip with two calls,
  `set_source_start_location()` and `move_to_location()`; each ends in
  `location_set()`, which builds and publishes the clip's process view.
  The transaction around them makes it one event for the audio thread, but
  the view is built twice and the clip is half changed between the calls.
  One function that sets the start, the source start and the length
  together and publishes once; `set_left_edge()`, `set_right_edge()` and
  `move_shared_edge()` use it.
- **T160 The minor findings of the stack review** (Fable, 2026-11-14,
  merged stack `audio-recorder` against master; Remon: one task; rank:
  Remon to place). Where an existing task covers a point, the point goes
  with it.
  - The decision row "TRealTimeSnapshot got a two-argument constructor with an
    initial snapshot" is wrong: master had that constructor already; the
    branch reused it. A text fix in `doc/decisions.md`.
  - A group drag opens one transaction per clip at the start and at the
    drop (`TAudioClipGroup::set_as_moving()` calls each clip's, which
    commits its own): one `TRealTimeTransaction` at its top. Overlap: T92
    reimplements moving clips; do it there if T92 comes first.
  - Project files that are damaged or made by hand reach asserts or
    unbounded values: `length`/`sourcestart`/`trackstart` read unchecked
    and added (`LLONG_MIN` trips `TTimeRef::operator+`'s assert); a clip id
    listed twice in a track asserts in `TTimeLineEntityIndex::insert()`
    and in a release build plays the clip twice; `channelcount` accepted
    for any value from 1 (7 makes seven Jack ports). No existing task.
  - `doc/ahead-of-use.md`: no row for `TGainSmoother::current()`,
    `target()`, `frames_remaining()` (test accessors; `TGainRamp`'s have
    one); `TTimeRef::from_frames()`/`invalid()` have no row, their planned
    user is T12 (the constructors private); the sends row has no ticket:
    the sends rebuild (T156), and it is a to-do, not code without a
    caller, so it leaves that table.
  - `tests/audioruntime/test_realtime_transaction.cpp`, the nested case: the
    comment says `dies` is destroyed after the inner transaction closes;
    it is declared after it, so it is destroyed first. A comment fix.
  - Lambdas that capture by reference and change what they capture
    (`TAudioTrack::process_clips()`'s `result |=`,
    `TTimeLineEntityIndex.h`'s `[&found, &t]`): `window()` could return
    the OR of the callbacks, or a small named visitor. Readability.
  - (Done 2026-11-15, clip placement step 4: the connect and
    `sync_location_to_stream()` are gone; `set_placement()` writes the
    reader's window.) A take's clip connected `locationChanged` to
    `sync_location_to_stream()` twice.
  - `TProjectManager.h:117` declares `static QUndoGroup m_undogroup`, never
    defined or used: `pm().get_undogroup()` is `TContextItem`'s. It goes
    (found 2026-11-15, T136 step 4).
- **T161 TSan races in the tests** (Remon, 2026-11-14; seen on
  `pan-law` and `timeline-index`, so from before those branches; rank:
  Remon to place). Not investigated yet.
  - At shutdown, intermittent: `log`, `io_scheduler`, `audio_device`. In
    the destructor of `TRealTimeMessenger` and its ring buffer
    (`readerwritercircularbuffer.h:71`), in `pthread_mutex_destroy` (the
    io_scheduler test) and in a `delete` (the audio_device test). Run 5
    times each, alone, they failed 2 to 5 times. They look like the queue
    destroyed after `main()` returns while a worker thread still runs.
  - `audio_recorder`: `TBufferedAudioStreamWriter::set_recording()` is
    written on the GUI thread and read by the I/O thread without
    synchronisation (see also T154).
  - Denormals: one failure under `ctest -j4`, seen once (traverso-17's
    report, not reproduced).
  First step: the night run of 2026-11-15 (TSan on the merged stack) tells
  which still fail; then the cause of each, one by one.
- **T169 Qt built with TSan** (done 2026-11-20 on `audio-recorder`: TSan
  runs only against the Qt built with TSan, and `tests/tsan.supp` keeps
  only its glib and glibc lines; Remon, 2026-11-15).
  The Qt the tests use is not built with ThreadSanitizer, so TSan does not
  see Qt's own locks: two threads that post events to the GUI thread (a
  queued signal from a DiskIO thread, a signal emitted by the message
  queue worker) are reported as a race on Qt's posted-event list, which
  Qt guards with its mutex. `tests/tsan.supp` suppresses the variant whose
  stack names a function of that list (`QPostEventList::addEvent`; the
  `QObject::deleteLater` one went with `after_applied()`, 2026-11-15). One variant cannot be suppressed without hiding
  races in our own code: when the list grows, TSan shows only Qt's general
  array functions (`QArrayData::reallocateUnaligned`, `QArrayData::allocate`)
  above our own frames, because it sees an uninstrumented Qt only at the
  call into the allocator. It stays visible (seen in the session test,
  T136 review point 1); Remon 2026-11-15: accepted as known until T169,
  counted per run in the reports, apart from T166 and T161. Do (a night
  run): build Qt 6.12 once with `-sanitize thread` in its own prefix (the
  Qt in `~/Qt` stays), point a TSan build of Traverso at it, run the
  session's TSan test 10 times. If it reports nothing but T166, the
  suppressions marked for T169 and their comments go.
  State 2026-11-19:
  - The Qt with TSan is built: `/home/remon/Development/Traverso/qt-6.12.0-tsan`,
    Traverso's build dir for it `audio-recorder-tsanqt`.
  - Night run 2026-11-19 with it: io_scheduler 20/20, audio_recorder 10/10,
    recording_session 10/10 (with `tests/tsan.supp`); io_scheduler and
    audio_recorder also 10/10 without the file, and no line of the file
    matched. message_order stays red: a race in the test itself (T179).
  - Remon 2026-11-19 (choice C): TSan in the night run only against this
    Qt; the TSan run against `~/Qt` goes. Reason: against `~/Qt` TSan
    reports Qt's own hand-overs as races, every night, and a real race
    hides between them.
  State 2026-11-20:
  - Night run of all tests under this Qt, with and without
    `tests/tsan.supp` (`audio-recorder` b7b1b6bd): only
    `race:g_rw_lock_reader_lock` (glib) matched. The 6 Qt lines and the
    two `race_top:TIOScheduler::start_*_step` lines matched nothing.
  - Remon 2026-11-20 (choice 1 A): those 8 lines go. The glib and glibc
    lines stay, each with its reason: those libraries are not built with
    TSan. Checked first: the io tests and the recording tests, 132 runs
    with only those two lines, 130 clean. The 2 red runs (audio_take,
    audio_recorder) show one report at the end of the audio thread's
    watchdog thread, which no line of the old file hid either: T187.
- **T162 Per-clip channel mode as a user setting** (Remon, 2026-11-14;
  after Foundations; rank: Remon to place). `TClipChannelMode` (`Normal`,
  `Downmix`, `Left`, `Right`; `src/dsp/TClipChannelMix.h`) as a choice per
  clip: an attribute per clip in the project file, a choice in the GUI; a
  missing attribute is the computed mode (`Downmix` for a clip with more
  channels than a mono track, `Normal` otherwise), which is how every
  project up to then sounds.
- **T163 A track removed while it records** (high, a likely crash that
  exists now; found 2026-11-14 during the review of `audio-recorder`;
  plausible, not run). Nothing stops removing a track while it records:
  neither the remove command (`TraversoCommands`, remove track) nor
  `TSession::remove_track()` checks it. With the Jack driver,
  `private_remove_track()` calls `disconnect_from_jack()`, which removes
  the track's input bus from the driver; after the audio thread let go of
  the port, `TJackDriver::cleanup_removed_port_channel_pair()` deletes its
  `AudioChannel`s on the GUI thread. The take's `TAudioRecorder` holds that
  `AudioBus*` (`m_inputBus`) and reads its channels in the audio thread.
  Not checked: whether the track's removal from the session (same
  transaction) always reaches the audio thread before the channels are
  deleted, and what happens to the take without Jack (no channel deleted,
  the recorder no longer called). Proposal: removing an armed track, or
  any track while recording, is refused with a message; the controllers
  branch keeps that rule.
- **T164 Change a track's channel count after it is made** (Remon,
  2026-11-14; after the controllers branch, as a controller action).
  Includes recreating the Jack ports (mono `_in`/`_out`, stereo
  `_in_1`/`_in_2`, `_out_1`/`_out_2`; external connections are lost: warn),
  and not allowed while the track is armed or recording
  (`disconnect_from_jack()` removes the input bus the recorder holds, see
  T163). Today the Track Manager dialog and the track panel (a circle with
  M or S) show the count, read only.
- **T165 Disarm during a take = punch out on that track** (Remon,
  2026-11-14; later, after T136). Today a disarm during a take is refused
  (T136, never silently); a punch-out ends that track's take at once and
  lets the other takes run on.
- **T166 The writer's `m_isRecording` is a race between the GUI and the
  DiskIO thread** (high: a race; Fable, recording session research
  2026-11-14). `TBufferedAudioStreamWriter::m_isRecording` (`.h:79`) is a
  plain bool, written on the GUI thread (`set_recording()`, from
  `TAudioRecorder::create()` and `finish_file()`), read on the DiskIO
  thread (`TBufferedAudioStreamWriter.cpp:243`, `:251`, `:286`). TSan reports
  it in the `audio_recorder` test (T161). Proposal: an atomic with
  release/acquire, or the finish as a message the DiskIO thread takes.
  **Remon, 2026-11-15:** the finish as a request through the io-scheduler,
  given by the return of the batch that detached the take; the GUI no longer
  writes the flag.
- **T167 The writer's channel-count check also in a release build**
  (Remon, 2026-11-14; Fable, same research). `ringbuffer_write()`
  (`TBufferedAudioStreamWriter.cpp:187`) asserts that the input bus has
  the writer's channel count, and in a release build reads the writer's
  count of buffers from the bus. A device restart during a take can change
  the bus's channels (`AudioBus::audiodevice_params_changed()`). As a check
  that works in every build: refuse the cycle (write nothing) and log,
  real-time safe.
- **T40 Internal routing and routing via JACK/PipeWire** (incl. JACK transport
  slave); **PipeWire as a graph client**; **JACK revision** (port lists as
  `TRealTimeList`).
- **T41 Export through a `TAudioRecorder` on the master** (own branch;
  Remon, 2026-11-12 and 2026-11-14). The export records the song's master
  output with a `TAudioRecorder`. Points for it: the recorder runs in every
  cycle of the export, also when no track gives sound (`TSheet::process()`
  returns early then, before the master); the file names of exports must
  not meet those of earlier ones after a reload.
  - **Failures during an export** (Remon, 2026-11-30; noted, not built):
    a disk fault aborts the export and tells the user why, as far as the
    error says it (a stalled device's timeout, the writer's own message). A
    source that is missing (a removed file, a device not connected) and
    falls inside the export's range must be communicated to the user; how
    (a check before the export starts, the user choosing) is decided with
    this task.
- **T42 Project file converter**: upgrade when the version is bumped; removes the
  default fades of older versions.
- **T157 One glide core for `TGainRamp` and `TGainSmoother`** (Remon,
  2026-11-14). After the night run of 2026-11-15 and before T43's fader
  work, so the fader builds on the shared core instead of becoming a third
  copy.
  - The shared core, `TLinearGlide`, a small class in dsp: a value in a straight line over
    blocks, exactly on the target at the end, no drift (current, target,
    step, frames to go; per block start, step, frames, whether it ends).
  - What stays per class:
    - `TGainRamp`: the frames by distance, the smoothstep, the silence
      path (0 silences the block), the gap through `TAudioCycle`;
    - `TGainSmoother`: 20 ms for a jump and the drag rule (the longer of
      20 ms and the block), linear, `reset()` by the caller.
  - Inline accessors on the core for the per-frame loops of both classes.
  - One test for the core; the tests of both classes keep their own rules.
  - The check: the settled path (no glide) bit-identical, because that is
    what old projects hear and this change does not touch it. The glides
    within a small margin: neither the pan glide nor the mute ramp was ever
    released, so no project depends on their samples during a glide. The
    glide measurements stay the same: the modulation at the block rate
    while dragging, and a jump from the centre to hard left reaching its
    target in 20 ms at every buffer size.
- **T43 Gain ramp: click-free mute, solo and fader.**
  - Mute and solo: done (`TGainRamp` in `TAudioProcessingNode`, 20 ms;
    T142, `night/mute-ramp`). Start, stop and seek are T143.
  - Fader, still to do (Remon, 2026-11-14):
    1. `GainEnvelope::m_gain` becomes a `TRealTimeAtomic<float>`, read once per
       cycle. Today it is a plain float written by the GUI (`set_gain()`)
       and read in the audio thread (`process_gain()`, and the gain-zero
       check in `TAudioClip::process()`): the same race pan had (T145).
    2. The fader is the second user of `TGainSmoother`, with the same
       glide rule as pan. In `process_gain()`:

           Situation                    Fader
           settled, with curve          curve->process(..., gain), as now
           settled, without curve       apply_gain_to_buffers(gain), as now
           gliding, with curve          curve->process(..., 1.0f), then
                                        smoother.apply() on the buffer
           gliding, without curve       smoother.apply() only

       While gliding the curve gets gain 1.0f, otherwise the gain is
       applied twice. The smoother smooths only the manual gain, never the
       curve: automation must play exactly as drawn. Settled paths are the
       code of today, so old projects stay bit-identical.
    3. Remove `set_gain_animated()` and its `QPropertyAnimation` (and the
       `gain` `Q_PROPERTY`, which has no other user) from
       `TAudioProcessingNode`; its callers (`TFaderCommand::do_action()`,
       `undo_action()`) use `set_gain()`. The smoother makes a gain jump
       click-free; a view that wants a visible slide animates itself.
       Investigation: `reports/pan-2026-11-13/gain-animation-report.md`
       (main repo).
  - Tests: a gain jump with automation (the level after the glide equals
    the settled path's); a jump without automation; old project render
    byte-identical; a glide towards 1 still multiplies until it ends.
  - Still open, seen before: the clip cuts hard at gain 0
    (`TAudioClip::process()`, the gain-zero check, `is_nearly_zero()` on a
    plain read of the GUI-written gain), a click when the fader crosses 0;
    T142 removed the same cut from the bus track (Fable 2026-11-11,
    finding 11).
- **T45 Encode settings come with sane defaults** (proposed low; Remon
  2026-10-28): whoever makes a `TAudioEncodeSettings` is forced to start from
  sane defaults, never undefined; what the user then chooses is the user's.
  Today it nearly works that way: `TExportSpecification` is the only maker in
  the app and its constructor sets soxr at its default quality; the export
  dialog takes the configured backend (`Conversion/Resampler`), but a
  recording keeps the constructor's soxr whatever the config says. Choosing
  the backend in the GUI is planned (settings page).
- **T137 Split `TExportSpecification`: the file apart from the project
  export** (Remon, 2026-11-11; proposed low). One class holds two things:
  what a written file is (format, rate, channels, block size, the extra
  formats, `get_encode_settings()`), all a writer needs for a recording,
  an import or a merge; and the export of a project (sheets and ranges,
  `prepare_export()`, the CD's table of contents, `is_valid()`'s warnings
  through `tInformUser()`), which needs `TProject`, `TSession` and
  `TTimeLineRuler`. Because of the second part every writer depends on the
  project: the headless `TAudioRecorder` test
  (`tests/recording/test_audio_recorder.cpp`) defines those functions as
  stubs that abort. After the split the writer takes only the file part and
  the stubs go. Overlap: T41 (export through a `TAudioRecorder`, which
  reworks the project export), T45 (the encoder's defaults, made by
  `TExportSpecification` today). Advice: with or after T41.
- **T46 FLAC 8 bit reports 2^32 - 1 frames** (proposed medium): a FLAC file
  written by `TAudioWriter` at 8 bit reads back with a frame count of
  4294967295 (writer or reader, libsndfile; 16 and 24 bit are right). Found
  by the round-trip test (T44); this made the first run take 13 GB
  (2026-10-28). KNOWN entry in `test_audio_round_trip.cpp`.
- **T47 AIFF 8 bit** (proposed medium-low): samples come back off by up to
  1.0 (a sign or offset error) and mono has one frame more (the pad byte of
  an odd-sized chunk?). Round-trip test, KNOWN entry.
- **T48 AAC channels** (proposed medium-low, with T21): mono written by FAAC
  reads back as 2 channels with FAAD (its upmix: FFmpeg reads 1 channel); with 2
  and 6 channels the levels, the placement and the channel order are wrong.
  Round-trip test, KNOWN entries.
  - **Found 2026-11-01**: `FaacAudioWriter` never looks at `dataFormat`. It tells
    the encoder 16 bit and reads the buffer as `int16_t`, while `TAudioWriter`
    packs it in the format asked for, so 8, 24, 32 bit and float encode the wrong
    bytes. The export dialog forces 16 bit for M4A, so only the API reaches this.
    The writer must take 16 bit only, or convert.
  - **With FFmpeg's reader** the mono round trip goes on to levels and placement:
    9 lines fail, 16 bit only on placement, lag -2048, which is T21.
  - **To check**: whether these two causes explain all of the 2 and 6 channel
    entries. Mono's KNOWN entry goes when FAAD does.
- **T49 What the writer refuses** (proposed low, with T22): libsndfile
  refuses WAV and W64 at 8 bit (they take unsigned 8 bit: map PCM_S8 to
  PCM_U8?), FLAC float and 32 bit (not in FLAC: should the dialog offer
  them?), and every Ogg Vorbis and MP3 combination through `TAudioWriter`
  (the sub-format mapping). The round-trip test lists the refusals.
- **T50 `TAudioFileMerger` with an empty source** (proposed low): the first
  pass of its do-while runs with 0 frames and indexes an empty channel list
  (`TAudioFileMerger.cpp:108-116`; before W3 it failed one line later, at
  `TQueueBufferSlot(0, …)`). Guard the merge on a zero-length source.
  (Fable's review of the API branch, 2026-10-28.)
- **T52 (done 2026-10-28: merged `28216d8e`; names: `TBufferOperations`, `TFaderLaw`, `TGain`, `TCpuFeatures`) The mix functions work without the application** (proposed
  medium; before T51; Remon 2026-10-28). `Mixer::compute_peak`,
  `apply_gain_to_buffer`, `mix_buffers_with_gain`, `mix_buffers_no_gain`
  are nullptr until `Traverso::init_sse()`: a headless dsp or core test
  crashes at the first mix or peak. Change: the pointers `constinit` to the
  `default_*` functions; one dynamic static initializer in `Mixer.cpp`
  picks SSE or Accelerate before `main()` (no threads yet, no race; not on
  first use, which can be the audio thread); no log there (TLog may not
  exist yet): the choice is logged later through a name getter.
  `Traverso::init_sse()` goes. Test in `tests/dsp`: mix, gain and peak
  without the application, and the chosen functions against the defaults
  on random buffers of several lengths and unaligned pointers (the SSE
  assembly under test at last; the base for T20).
  Names, agreed 2026-10-28, as the FIRST commit of T52 (names only, all
  green; then the behaviour change as a small diff of its own), with the
  rows in `doc/design/renames.md` in that commit:
  - `Mixer` splits: the operations on a buffer's samples →
    `TBufferOperations` (not "kernels": a filter kernel in DSP, and not
    all four mix; not "sample": a sound snippet in a DAW; Remon
    2026-10-28); the fader position mapping and its limits → `TFaderLaw`.
  - `compute_peak(buf, nsamples, current)` → `update_peak(buf, nframes,
    current)`; `apply_gain_to_buffer` → `apply_gain`;
    `mix_buffers_with_gain` / `mix_buffers_no_gain` → `mix_with_gain` /
    `mix`; `default_*` → `portable_*`; `x86_sse_*` and `accel_*` stay
    (assembly symbols, T20). `typedef ..._t` → `using`.
  - dB ↔ gain is audio domain, not fader: free functions in dsp,
    `dB_to_gain()` (was `dB_to_scale_factor()`) and `gain_to_dB()` (was
    `Mixer::coefficient_to_dB()`), used by curves and automation too.
  - `TFaderLaw`: `dB_to_position()`, `position_to_gain()`, `clamp_dB()`,
    `clamp_gain()`; the limits `constexpr`: `MinDB`, `MaxDB`, `MinGain`,
    `MaxGain`. One spelling: the B of dB is always capital (`dB_` in
    snake_case, `DB` in CamelCase), so `ZeroDbPosition` → `ZeroDBPosition`.
  - `FPU`, `fpu.h`/`fpu.cc` → `TCpuFeatures`, `.h`/`.cpp`; with T51
    `TDenormals::prepare()` (off the audio thread) and `enforce()` (every
    cycle).
  - `f_max` stays: `std::max` ignores a NaN where the trick passes it on
    (a meter would hide T8's NaN), and whether it vectorises better is
    T20's measurement, not a rename.
  - **Built** (where it differs from the names above): dB ↔ gain is
    `TGain` (`from_dB()`, `to_dB()`, `clamp()`, `clamp_dB()`), not free
    functions, so `clamp_dB()` is in `TGain` and `TFaderLaw` has
    `dB_to_position()` and `position_to_gain()`; `TDenormals::decide()`
    runs before `main()` instead of a `prepare()`. `f_max` went with T20
    after all (Remon, 2026-10-28): the SSE assembly in use on x86 already
    hid a NaN (measured: except at the last frame), so the reason above
    did not hold; a NaN is kept out of the buffers by T8, and the meter
    does not show one.
- **T51 (done 2026-10-28: merged `28216d8e`; `TDenormals`, DAZ from the FXSAVE mask, FTZ also on the main thread; tested on PipeWire and ALSA, JACK not) Denormal protection on every audio thread** (proposed medium-high;
  after T52; Remon 2026-10-28). `Traverso::setup_fpu()` clears FTZ and then
  sets 0x8000, which is FTZ again (DAZ is 0x0040): net FTZ on a CPU that
  reports DAZ, DAZ never. It runs once on the GUI thread; threads made by
  CoreAudio (possibly PipeWire, JACK) do not inherit it. And it hangs on
  `SSE_OPTIMIZATIONS` (`UNIX AND WANT_SSE` and a known architecture):
  Windows, `WANT_SSE=OFF` and probably macOS have no protection at all.
  Change: one function in dsp (with `fpu.h`), on `__x86_64__`/`_M_X64`
  (and `__SSE__` for 32 bit), independent of `SSE_OPTIMIZATIONS`. The mask
  (FTZ, plus DAZ where the CPU has it, 0 under
  `TRAVERSO_RUNNING_UNDER_VALGRIND`) is decided once off the audio thread
  (`cpuid`, `getenv`); every cycle `TAudioDevice::run_cycle()` (all drivers
  go through it) reads MXCSR and writes it only when bits are missing
  (`T_REALTIME_SAFE`; catches new driver threads and plugins that change
  MXCSR). `Traverso::setup_fpu()` goes. Test: a Dummy-driver cycle in a
  process without `Traverso` reads FTZ and DAZ on the audio thread; clear
  them on the audio thread, the next cycle sets them again. Runtime check
  on ALSA and JACK (CoreAudio when someone can). Not in scope: the IO and
  peak threads (denormals cost throughput there, no glitches); ARM:
  FPCR.FZ, later (Debian ARM builds, Apple Silicon).
- Post-merge leftovers of the peak work: remove the recording post-processing
  glue, check mapping a growing file on Windows and macOS, fix the sentence in
  `diskio-rounds.md` §5 **(check whether done)**.
- Small known bugs: `TViewPort::leaveEvent` FIXME (crash on Enter after a
  context menu); `TConfig::load_configuration` runs twice on first start;
  `TAudioDriver.cpp:64` shadows `sleepTime` (the subtraction on `:68` does
  nothing): fix with the test audio driver (work order step 8).

TAudioDevice review (Remon, 2026-10-28; proposed, Remon ranks):
- **T53 (done 2026-10-28: merged `73dad650`) Races in TAudioDevice** (proposed medium-high):
  `m_processCallBackWaitTime` is added to on the audio thread
  (`run_one_cycle()`) and read and zeroed by the GUI (`get_cpu_time()`),
  not atomic. `m_isRealTime` and `m_processCallBackData.set_real_time()`
  are written by the GUI (`set_free_wheeling()`,
  `driver_changed_free_wheel_mode()`) while the audio thread reads them.
  `m_xrunCount` is written by the audio thread (`xrun()`), reset by a GUI
  timer and read in `audiothread_finished()`. Fix: atomics, or through the
  message queue. No structural change.
  How (Remon, 2026-10-28): the real-time flag is a `std::atomic<bool>` the
  GUI writes; `run_cycle()` copies it into `TProcessContext` at the start
  of every cycle (as `TDenormals::enforce()`), so the context stays a plain
  struct only the audio thread writes, and the cycle uses the copy (also
  for `m_isRealTime`'s own reads, `TAudioDevice.cpp:323,336`). The wait
  time like the CPU time: an atomic, `fetch_add` on the audio thread,
  `exchange(0)` on the GUI; the CPU time's `load()` + `store(0)` gets
  `exchange(0)` too (a `fetch_add` between them is lost now). TSan in its
  own build next to the RTSan one; CMake refuses both at once. Branch
  `audiodevice-races` with T54 and the safety net of T58 step 1.
- **T54 (done 2026-10-28: merged `73dad650`; a flag the GUI watchdog timer takes, untested until the test audio driver) `xrun()` stops the driver from the audio thread** (proposed
  medium): `m_driver->stop()` on a storm runs on the thread the driver
  drives. Stop it from the GUI thread (the storm signal already goes
  there).
  Right after T53 on the same branch (same `m_xrunCount`, same storm
  path).
- **T55 `TAudioDriver::attach()` gives playback channels the capture
  latency** (proposed medium; `TAudioDriver.cpp:114`, copy-paste).
- **T56 Drivers use the singleton while they hold the device** (proposed
  low; `TAudioDriver.cpp:123,131`: `audiodevice().create_channel()` where
  `m_device` is there). Part of T58.
- **T57 Channel ownership in three places** (proposed low): the device
  creates, the driver lists, the driver's destructor deletes through the
  device, `shutdown()` removes them first, the device's destructor deletes
  the rest. One owner: the driver.
- **T62 A stale `QThread::finished` gives a second fallback** (proposed
  low; Fable's review of `audiodevice-races`, 2026-10-28; on master too,
  to verify with a log): after a storm a blocking driver's thread ends on
  its own, so `finished` is queued before `shutdown()` disconnects it; it
  arrives after `switch_to_null_driver()` started the Dummy driver, passes
  `audiothread_finished()`'s guard and restarts the Dummy driver once
  more. Fix: a generation in the connect lambda, not `sender() ==
  m_audioThread` (the freed address may be reused).
- **T63 Off the audio thread into the audio thread's queue** (proposed
  low; same review): JACK calls `xrun()` from its notification thread,
  which posts `bufferUnderRun` into `m_postedFromRTThreadQueue`, a
  single-producer ring, next to the audio thread's own posts (the storm
  no longer posts since `audiodevice-races`). And `set_free_wheeling()`
  stops and starts a driver without native freewheel from the GUI while
  the audio thread runs it (benign on the Dummy driver).
- **T65 The device's rate before the driver granted it** (proposed low;
  Remon 2026-10-28): `set_parameters()` sets `m_rate` to the requested
  rate (`TAudioDevice.cpp:371`) before the driver reports the rate it got
  (`set_sample_rate()`); in between the requested rate is "the rate", also
  when the hardware does not give it. `m_rate` only from the driver. Rate
  model: project (the user's wish), runtime requested (`m_setup`), runtime
  granted (`m_rate`, `TProcessContext`), source (the file's rate); outside
  audioruntime only the granted rate is read, the requested one only by
  the settings dialog and the project save. Also: `set_parameters()`
  writes `m_rate` directly while the cycle's context gets the rate only
  through `set_sample_rate()`; one path, so the two cannot drift.
- **T66 A fallback overwrites the project's driver wish** (proposed
  medium; Remon 2026-10-28): after a fallback `m_setup` is the Dummy setup
  with the granted rate (`fallback_setup()`), and `TProject` saves
  `get_device_setup()` (`TProject.cpp:1445`): saving after a fallback
  writes the Dummy driver into the project, the wish is gone. Against
  "an existing project's rate never changes silently" (decisions
  2026-10-28).

- **T64 (done 2026-10-28: merged `094f3e1b`) Feedback loops in the routing: a bus track can send to itself**
  (proposed medium-high; found 2026-10-28 for T20's `__restrict`; Remon:
  every feedback loop must be excluded): a send to a bus track mixes into that
  track's process bus (`TProject::get_audio_bus()`), and a track's send
  mixes from its own process bus (`TTrack::process_send()`), so a bus
  track with a send to itself mixes a buffer into itself. The send menu
  leaves the track itself out for the masters but not for the project's
  bus tracks (`TTrackManagerDialog.cpp:258`); `TTrack::add_post_send()`
  and `add_pre_send()` only refuse a duplicate, and a project file is
  loaded as it is. Loops through more bus tracks (A to B to A) are not
  refused either: no overlap, but feedback. Fix: `TTrack` refuses a send
  that closes a loop (the target, or a track it sends to, directly or
  further on, is this track; one place for menu, dialog and load), the
  menu leaves those targets out, and `Q_ASSERT(&dest != &src)` in
  `TChannelBuffer::mix_buffers_*()`. Before T20's `__restrict` (with it
  the self-mix is undefined behaviour).
- **T67 Sends only between registered tracks: load and remove/undo**
  (proposed medium; found 2026-10-28 during T64 and in its review; merged
  into one task by Remon). Both halves are sends that exist while their
  track is not registered in the session:
  - **Load** (read in the code, not reproduced): a track's sends load in
    its `set_state()`, and `TSend::set_state()` finds the target through
    `TProject::get_audio_bus()`, which only knows the bus tracks registered
    so far (a track registers after its `set_state()`: `TProject.cpp:409`,
    `TSheet.cpp:236`). A send between two project bus tracks, which the
    send menu allows, survives a reload only when the target comes first
    in the file.
  - **Remove and undo** (Fable's T64 review, traced in the code):
    removing a track only takes it out of the lists
    (`TSession::private_remove_track()`), its sends and the sends to it
    stay. T64's loop check does not see a removed track, so with PB1 to
    PB2 to PB3, removing PB2, adding PB3 to PB1 and undoing the removal
    gives the loop PB1 to PB2 to PB3 to PB1. Already before T64: while PB2
    is removed, PB1 still mixes into PB2's bus, which nothing processes or
    silences.
  - Fix: load creates and registers all tracks first, then restores the
    sends; removing a track also removes its sends and the sends to it,
    and the same command restores them on undo (a removed track has no
    routing). T64's check then sees every send that can come back.
- **T68 (done 2026-10-29: `read()` touches `m_partPath` only once there are blocks) `TPeakStream::read()` reads `m_partPath` while `open()` may write
  it** (proposed medium-high; from the review of the grid-walk work order,
  traced in the code 2026-10-29). `TPeakBuildService::build()` hands the
  stream out at once, `TWaveform::start_build()` keeps it as `m_building`
  (`TWaveform.cpp:160`) and paints from it on every repaint
  (`TWaveform.cpp:211-213`); the build job calls `open()` later on the
  DiskIO thread (`TPeakBuildTask.cpp:117`), which assigns `m_partPath` up to
  a hundred times (`TPeakStream.cpp:80-90`). `read()` constructs
  `QFile file(m_partPath)` before it checks `blocks > 0`
  (`TPeakStream.cpp:334`): a `QString` copied while another thread assigns
  it. Once `blocks > 0` the release store of `written_frames()` orders it.
  Fix: touch `m_partPath` only after `blocks > 0`.
- **T69 Stale comments: "from one frame per pixel on"** (proposed low; same
  review): `TWaveform.h:76` and `TAudioClipView.cpp:815`; the grid starts
  above 32 frames per pixel (`TWaveformColumns.h:30`, `MinShift`).

From the GPU waveform test program, clip edges in variant A (branch
`gpu-waveform-poc`, report `~/Development/Traverso/git/gpu-waveform-poc-results/rapport-clipranden.md`,
2026-10-29/30):
- **T70 The part-blocks at clip edges are clip data** (low; Remon,
  2026-10-30). A clip edge that is not on a 64-frame block boundary lies
  inside a level-0 block. That block's record also holds up to 63 frames
  from outside the clip, so the pixel with the edge must come from the
  samples of the part inside the clip: otherwise it shows a peak up to 63
  frames (1.3 ms) outside the clip (a cut just before a transient shows the
  next hit in the clip), or it loses a peak in the first 63 frames inside.
  Only the first and last pixel of a clip depend on it, but that is the
  pixel an editor looks at when cutting. The part-block depends only on the
  edge, not on the zoom or the scroll position.
  - **Why a task**: the test program reads the part-blocks from the samples
    at every gather (`TAudioReader::read_file_frames()`), and for compressed
    sources that is a seek plus decode: measured per edge WAV 2–9 µs, FLAC
    ~0.3 ms (max 1.8 ms), MP3 ~1.4 ms (max 23 ms). It is a problem of the
    audio clip domain: every view with exact edges needs it, and moving an
    edge changes it at every step.
  - **When the user sees a hitch** (a frame of 30–110 ms instead of 8 ms;
    measured with 26 lanes, 78 clips of WAV/FLAC/MP3, vsync 120 Hz):
    (1) zooming, at every change of pyramid level (every doubling of the
    zoom): 36 ms on average, up to 108 ms a level change; (2) scrolling
    fast or a jump in the timeline, each time the view leaves the gathered
    records (19 times in 8 s at one screen a second, up to 72 ms); (3)
    dragging a clip edge, at every step, in an MP3 up to ~23 ms a step;
    (4) opening a project, once for all visible clips. Playback with the
    view following does not hit it (the records reach ~24 s ahead), nor a
    view that stands still.
  - **Fix** (not built): keep the min/max/RMS of each edge's part-block
    with the clip, computed on load, trim or a move in the source, off the
    GUI thread (the IO thread that serves the peak files); while an edge is
    dragged, keep a decoded window around it so each step reads memory. Two
    records per clip.
  - **Check first**: whether the sheetcanvas has the artifact today.
    `device_columns()` falls back to `query()` at clip edges, and `query()`
    gives a block to the column that holds its first frame, without the
    samples of part-blocks: the last pixel may show up to 63 frames after
    the clip, the first may lose up to 63 frames inside it. Not tested; the
    clip edge test of the test program (`clipedges/`) can run through
    `device_columns()`.
- **T71 Reading and decoding apart: `TAudioByteSource` (now `TByteSource`)** (Remon, 2026-10-30;
  branch `audio-byte-source`). Rule: no disk access the scheduler does not
  know about.
  - **Open questions for step 2c:** `doc/design/byteio-open-questions.md`
    (mlock, readahead and buffer management, Qt in byteio).
  - **Step 1, built:** every decoder reaches its file through one byte
    source; open, seek and stream counted apart, page cache apart from the
    medium, decode time = call time − read time. No scheduler change.
  - **Step 2a, built:** file offsets of 64 bits, also on 32-bit ARM
    (`_FILE_OFFSET_BITS=64` for every library in `CMakeLists.txt`, a
    `static_assert` on `off_t` in `TByteSource.cpp`).
  - **Step 2b, built:** a seek of a stream is a full reset with a
    generation (`TIOStream::next_generation()`, `stale()`,
    `forget_position()`, the scheduler's bump in `TIOScheduler.cpp`): a
    refill in flight across a seek stops at its next `stale()`.
  - **The slot size (T58):** `device-ownership` was merged first
    (2026-10-31); this branch was rebased onto it and keeps its
    `m_bufferSlotFrames` in the seek and in the refill (one source).
  - **Step 2:** `prefetch()` into a window in own memory, with a floor of
    16 KB and a margin that grows after a miss; exact byte ranges for PCM,
    libmpg123 and FAAD; the counter "unplanned reads", target zero.
    The kernel's readahead hides the medium in step 1 (a slow decoder finds
    its pages read already): the prefetch must be the only reader, for
    instance `posix_fadvise(POSIX_FADV_RANDOM)` on the stream's file, only
    with the prefetch in place (without it the library's small reads lose
    their readahead). Measure both.
  - **Step 2c (read pool per medium, decode pool):** ioscheduler becomes free
    of Qt, as part of the redesign of the pools.
    - Look again at who owns the read counters: now the decoder, with a bare
      pointer in `TByteSource`; with a read pool the source could hold them and
      the decoder read them out (Remon, 2026-11-01).
    - `QThread`, `QThreadPool` and `QRunnable` become `std::thread` with
      pools of our own. No new pools on top of Qt.
    - `QObject` and the signal `seekFinished` become a plain callback. Core
      itself sees to it that the message arrives on the GUI thread (now
      through `Qt::QueuedConnection`, `TSheet.cpp:145`).
    - `s_handOverFence` (`TIOScheduler.h:274-278`) exists only because TSan
      does not see `QThreadPool`'s lock. With pools of our own it can go;
      then verify the hand-over contract (`TIOScheduler.h:78-80`) with TSan
      again.
    - `idle_limit_for()` in `TIOScheduler.cpp`, with its `QString` and
      `QFile`, may stay in this step: it belongs to the detection of the
      medium.
    - Platform details go into one small helper in support, next to
      `TPlatform.h`; the pools themselves stay pure standard C++. The helper
      holds only:
      - The thread's name at OS level. Mind the differences:
        `pthread_setname_np` has another call on Linux than on macOS, Windows
        uses `SetThreadDescription`.
      - The thread's priority.
      - The IO priority: `ioprio_set` on Linux; on macOS and Windows the
        equivalent, or a documented no-op.
      - The number of cores: `std::thread::hardware_concurrency`, with a
        fallback when it gives 0.

      Plain functions, no class hierarchy or interface per platform. Each
      function says which platforms it was tested on; macOS and Windows
      cannot be built here, so those branches are marked untested. No other
      functions than these four without consulting Remon.
    - Touches waveform: `TPeakCache.cpp:247` uses
      `QThreadPool::globalInstance()` once. Noted, not changed in this step.
  - **Step 3:** two phases in `fill_realtime_buffers()` and the peak build
    (meets T4 and T6).
  - **Step 4 (after T58, T60):** disk slots and a decode pool (T61); a miss
    asks the scheduler; opening and scanning as an idle task; the MP3 seek
    index kept next to the peak file (own task).
  - Scenario files are still read through `QFile`: a small text file, no
    audio.
  - From Remon's review (2026-10-30), not urgent:
    - Opening reads whole files: `mpg123_scan()`, and FAAD scans an
      ADTS file through, byte by byte at a mismatch. The 16 KB block keeps
      it bearable; the real answer is the seek index next to the peak file
      (step 4).
    - The `(off_t)` cast at `SFAudioReader.cpp:141` (`sf_seek` takes
      `sf_count_t`).
    - FAAD makes a new `QByteArray` per packet: allocations per decode.
    - The MAD points fell away with T73 (2026-10-31): `size()` asked at
      every buffer fill, `K3bMad::decodeNextFrame()`, the pre-roll by
      bitrate (now `MPG123_PREFRAMES`). The whole read at the open stays,
      through `mpg123_scan()`, above.

- **T73 (done 2026-11-01: merged after three Fable reviews)
  `MpgAudioReader`: MP3 on libmpg123, MAD removed** (Remon, 2026-10-31).
  Built as `doc/design/mp3-decoder.md` says, with the new tests listed there;
  the decisions are in that document and in `doc/decisions.md`.
  - Two reports for mpg123 exist as drafts; Remon sends them himself.
- **T75 `interleaved_scratch()` in three files** (low; Remon, 2026-10-31):
  `SFAudioReader.cpp`, `MpgAudioReader.cpp`, `TAudioWriter.cpp`. One place, in
  the clean-up after the release.
- **T77 Reading around damage in an MP3** (parked; Remon, 2026-10-31). Only when a
  real file asks for it: read a damaged file and skip just the broken parts, where
  now the read stops at the damage. Accepted for now: a leaner and more robust
  API and library, at the price of fewer files read than MAD did.
- **T78 The reason of a failed open does not reach the user** (Remon, 2026-11-01).
  A drag onto the canvas is refused without a word (`TClipsViewPort.cpp:110` asks
  `can_read()`, a yes or no). In a project or an import the user sees "Could not
  open file": `TBufferedAudioStreamReader` keeps an error code, the reason goes to
  the log only. Keep the `TAudioFileError` in the stream and show its detail; let
  a refused drag say why.
- **T79 Frame positions past 32 bit** (research; Remon, 2026-11-01). `nframes_t` is
  `uint32_t`: 27 hours at 44.1 kHz, 6.2 at 192 kHz. Above it `MpgAudioReader`
  refuses, `SFAudioReader` and `WPAudioReader` cut the length silently. To find
  out: all of `nframes_t` to 64 bit in one go, signed (`int64_t`) or unsigned;
  WavPack to its `64` calls (also T17); armhf and the three `atomic<nframes_t>`;
  the borders with JACK (32 bit) and PipeWire (`uint64_t`). What can be negative
  keeps a signed type. `-Wsign-conversion` on the targets it touches. A step in
  between: SF and WavPack refuse above the limit.
- **T80 A sample library as a test** (Remon, 2026-11-01). Real and damaged files in
  `~/Music/TraversoSamples/` (local, never in the repository; `manifest.tsv` has
  source, license and result per file). A test target `audio_corpus` that runs only
  when the folder is there (path through a variable): read, seek, build peaks,
  resample per file, also under TSan. Then a project `TraversoSamples` for the
  application: import, waveforms, playback. Not done yet: so far every file only
  went through `TAudioReader` one by one.
- **T81 Judge the files of the sample library** (Remon, 2026-11-01). A file refused
  wrongly is a bug and gets fixed. A damaged file that may be usable is judged on
  its use in Traverso. A file really broken, or without audio, is refused. The
  message to the user is clear and says what is wrong (with T78). The judged
  outcome per file becomes the expectation of `audio_corpus`. First with `ffprobe`
  per file. Candidates: `nero-chapters.m4b`, `bear-mpeg2-aac-only_frag.mp4`,
  `apev2-lyricsv2.mp3`, `synth-bad.mp3`; the vague "FAAD cannot read it".
  Work list from all samples against ffmpeg (2026-11-01; a rough comparison, to
  check by hand):
  - possibly refused wrongly: `apev2-lyricsv2.mp3` (ffmpeg reads 85295 frames),
    `lame397v9short.mp3` (with the reason "-300 frames of audio");
  - shorter than ffmpeg: `double-sfx.ogg` (15435 against 30742, chained Ogg),
    `populated-zero-value-padding.ogg` (48000 against 96000, ffmpeg reports CRC
    errors), `icy_sfx.mp3` (11025 against 14976);
  - opens but reads nothing, better refused: `52-overwritten-metadata.flac`,
    `flac_application.flac`, `ooming-header.flac`;
  - place: `vbri.mp3` (1152 frames), `Example.mp3` (529, an iTunes tag with
    delay 0), `bear-opus.ogg` (312, pre-skip);
  - `bear-audio-10s-CBR-has-TOC.mp3`: the same length, 33 dB apart.
- **T90 Video** (parked; Remon, 2026-11-01). A PoC closed, branch `video-poc` stays as a
  reference, not merged. byteio and the I/O scheduler carry video: warm no missed
  refill next to 32 tracks, 4K on one thread, one line in core. If it goes on: video as
  idle work or at least below audio; as idle tasks a seek of the audio takes 3 ms
  against up to 2 s, but idle work stops while a song records. Open: video while
  recording, peak builds in the same queue, a TVideoTrack apart from `TTrack`, the
  link between a video clip and its audio clip, the sync (never judged). Missing in
  the scheduler: a stream of 0 channels is left out without a word, `TIOStream` is an
  audio interface, a group's seek waits for its slowest stream, a step has no bound.
- **T83 A rare race in `TIOScheduler`** (Remon, 2026-11-01). `io_scheduler` failed
  once under TSan on 2026-11-01 with 22 reports (`TIOScheduler.cpp:44`, `:71`,
  `TIOScheduler.h:289`, `:296`), then passed 6 of 6. Not from FFmpeg's reader.
  Find out what it was.
- **T82 FFmpeg as the required decoder instead of FAAD** (Remon, 2026-11-01). An
  `FFmpegAudioReader` on libavformat and libavcodec, a required dependency, also
  when a distribution's build has fewer codecs. FAAD and the MP4 code of our own
  go; no second AAC path, not per file and not per system. Merged 2026-11-02.
  `FaadAudioReader` stays in the tree and is built, but nothing reaches it, until
  Remon has spoken to Ben, whose code it is.
  - **To show**: exact seeks and length by the contract (`test_audio_decoders`,
    `audio_corpus`), access through `TByteSource` (`AVIOContext`), one lower bound
    without `#if`.
  - **A build without the decoder**: refuse with a reason that names the format as
    the file gives it, and that this FFmpeg has no decoder for it. No tested
    distribution needs this today. Implicit HE-AAC shows as LC in its container.
  - **Measured 2026-11-01**: Fedora 44's `ffmpeg-free` 8.1.3 and Tumbleweed's
    FFmpeg 9.0.2 use the native `aac` decoder. On Fedora all 26 AAC samples came out
    byte for byte as FFmpeg 8.0.1, also HE-AAC v1, v2 and Main. Fedora's other
    decoder, `libfdk_aac` of fdk-aac-free, gives half the samples on implicit HE-AAC
    without an error and refuses Main, so the reader asks for `aac` by name, not for
    what the codec id finds first.
  - **Versions**: FFmpeg 8.0 and 9.0 are tested, 8.0 is the lower bound for now
    (Remon, 2026-11-01): the releases Traverso first lands in have 9.0, Ubuntu 26.04
    LTS and this machine 8.0.1, and stable releases with 7.1 or older do not get it.
    The requirement can change with the outcome of those tests. Measured with the
    PoC built against both: 9.0 adds an end skip to the last packet, 8.0 lacks it, so
    the length comes from the rule below and the reader reads the same on both.
  - **Length of an MP4** (Remon, 2026-11-01): compare the header's length with the
    tables' end, both after the priming; one packet is the index's own packet length.
    - apart by at most one packet: the smallest of the two, healthy;
    - tables more than one packet below the header: open with the header's length,
      damage, the read fails at the end; FFmpeg shortens the header to the tables
      when it reads them (`mov.c`), so a table cut short reads as a shorter file:
      what the tables hold is the file. Audio cut from the file keeps its length
      and fails at the end;
    - tables more than one packet above the header: refuse with a reason;
    - header missing, zero, negative or above `nframes_t`: refuse with a reason;
    - fragmented MP4 under the same rule, but FFmpeg walks every fragment at the
      open, so its header says what the walk found and the open reads the whole
      file (Remon, 2026-11-01: accepted); ADTS has no length and keeps counting.
    - the decoder leaves out what the file asks to skip and moves the stamps with it;
      frame 0 is where the first packet's skip ends, or else the decoder's first
      frame. ADTS says nothing and keeps one AAC frame; an MP4 without an edit list
      keeps the encoder's delay, as FFmpeg's CLI does: such a file says nothing;
    - at the open the last packet is decoded and the length cut to what the decoder
      gives: a healthy file does not end in an error.
    - tables can give the first packet more than the decoder has (Opus in MP4 1008
      against 960, IAMF 15872 against 8192): the audio runs on, the stamps behind it
      are corrected at the open;
    - only ADTS and fragmented MP4 read every packet at the open: an MP4 reads its
      first packets and, from a little before the end, its last.
    - a change of channels, sample format or rate inside a file is damage: the read
      stops with an error there, as for MP3. A sample format the reader does not
      convert is refused at the open.
  - **Other formats**: FFmpeg decodes APE, TTA and WMA; they come only when users ask
    (Remon, 2026-11-01). FLAC stays with libsndfile, measured through both readers
    on 17 files: the audio is bit exact, and FFmpeg gains only 32 bit FLAC. It reads
    the whole file at the open or cannot seek reliably without a seektable, which
    libsndfile's FLAC does not write, and refuses the 8 bit FLAC libsndfile writes.
    MP3 stays with libmpg123, measured through both readers on 63 files: normal audio
    the same and no gain in speed, but FFmpeg goes on silently over damage, which our
    T73 rules report, and keeps the decoder delay where no tag names it.
- **T88 `can_read()` opens an MP4** (low; Fable, 2026-11-01): `avformat_open_input` for
  every MP4, twice on the `can_read()` path, on the GUI thread; a fragmented one is
  walked whole. The signature route could answer from the signature.
- **T89 FFmpeg reader: more reasons** (low; Fable, 2026-11-01): "no audio in it" also
  means that no packet came (`nero-chapters.m4b`); `truncated-64bit.mp4` says "cannot
  seek to frame 0"; FFmpeg's bare text at the open; xHE-AAC on FFmpeg 8 says "the file
  does not say enough" where the decoder refuses it.
- **T91 FFmpeg reader: what the third review left** (low; Fable, 2026-11-02): ADTS behind
  a tag of 1 MiB or more is refused, FFmpeg's probe stops there; the tail read of
  `mp4_length()` loses a read error; a file of which no packet decodes at the open gets
  "the format changes"; `test_ffmpeg_refusals()` skips without a word;
  `avformat_find_stream_info()` runs before the discard, so a video is read up to the
  probe size.
- **T92 Moving clips between tracks is broken** (Remon, 2026-11-02): reimplement, the
  solution of today is weak. `TAudioClipGroup::check_valid_track_index_delta()` ends
  in `return 0` for a valid delta, `MoveClip` adds that to the track, so a drag and
  Up/Down keep the track (read, Remon confirms it is broken). Proposed in step 3 of
  `doc/design/controllers.md`, on its branch.
- **T93 Plugin order** (Remon, 2026-11-02): the order of plugins must be changeable,
  in the way it should be. `MovePlugin` was never finished: it moves the view, not
  the chain, and does not return in the controllers work. To design.
- **T94 `--dump-shortcut-table` crashed at exit: fixed 2026-11-06.** The dump
  returned from `main()` without stopping the audio thread, which runs from
  the start; the statics' destruction then took `tsmp()`'s queue from under
  a running cycle (valgrind: an invalid read in
  `TRealTimeMessenger::apply_posted_messages()`), 4 times in 10.
  The dump now quits as an ordinary exit does (`delete traverso`), and
  `check.sh` runs in ctest as `shortcut_parity`. The kind of bug, a static
  gone while a thread uses it, is what T58 removes for good.
- **T95 The `TTrack` split and the processing node as composition** (Remon,
  2026-11-04; after `object-ids`): `TTrack` the generic track, `TAudioMixerTrack`
  with `audio()` on top, `TAudioTrack` and `TBusTrack` below it; `TAudioClip`
  has its processing node instead of being one; the 13 places that can only fail
  at run time become compiler-checked. Assessment kept locally.
  2026-11-04: step 1, the clip, on branch `clip-processing-node`. Left for the
  track step: the gain factory's second way (a track as the node); the plugin
  chain's parent, now the node, becomes the owner once the node is no
  `TContextItem`; `Mute` and `GainShowAutomation` are registered on the node
  type, so a clip lost them: how one key reaches clips and tracks is Remon's
  decision (`reports/clip-processing-node-2026-11-05/night-status.md`).
  2026-11-05: step B, the track, built (without the split of `TTrack`).
  Mute and Gain Envelope are actions per type in the groups `MuteBase` and
  `GainShowAutomationBase` (Remon, his rule of 2026-10-13: the action per
  entity is the unit of binding); a dispatch to compositions was built and
  removed again the same day. Open: the copy test (copy a clip, paste it on
  another track, undo, reload: a new id and the new track as its owner; open
  from `object-ids`).
- **T96 The clips of a removed track or song stay in use** (Fable's fix review,
  2026-11-04; Remon: a task): `TSession::private_remove_track()` and
  `TProject::private_remove_sheet()` leave the clips in the `TAudioClipManager`
  and do not mark them removed in `TResourcesManager`, so `is_clip_in_use()`
  stays true. Read in the code, not seen at run time: the resources widget keeps
  them black, the song's end (`update_last_frame()`) and probably the snap list
  count them, they are saved as in use and stay in the file for good after the
  next load (an unused clip writes its old DOM node back), and since `object-ids`
  each gives an "owner does not exist" warning at every load. Proposal: removing
  a track or song takes its clips out through `remove_clip()`, its undo puts them
  back through `add_clip()`; old code with a new role, so to Remon first.
- **T97 Lifetime of objects and the history stack** (Remon, 2026-11-04: should be
  a task already, not found in `doc/status.md`, `doc/design` or the notes, so
  written here; merge it if it turns up): who deletes a removed track, clip or
  song, and when; what the history stack holds. With it the id questions: a
  removed object stays in the pool as long as it lives (findable for undo, same
  id after undo); removed clips that are not copies are saved and come back
  after a reload, with no history left, as unused clips that are never deleted;
  when such a clip, and its id, may go; T96's clips of a removed track or song.
- **T98 The id log lines native in the log** (Remon, 2026-11-04): the summary and
  the lines per song and track after a load are temporary code in `TProject.cpp`
  (`log_object_ids()`, `log_track()`); they go once the log can do this itself.
- **T99 A command refused by `prepare_actions()` is not deleted** (Fable,
  2026-11-05, on `clip-processing-node`): `TCommand::process_command()` neither
  deletes nor reports it. Normalize avoids it by returning no command when no
  clip changes; other commands that can refuse are not checked. Old code, so to
  Remon: `delete` there, and whether the user hears why (peaks not ready yet).
- **T100 The panel knobs: gain does not start the fader, the wheel does nothing
  on pan and gain** (Remon, 2026-11-05, found testing `clip-processing-node`;
  his estimate: 2 to 4 weeks old, so not from that branch). Read in the code,
  not traced: `TGainKnobView` has no shortcut functions and no related context
  item; the wheel functions `TrackPanelGainIncrement`/`Decrement` and the gain
  factory's special case are on `TrackPanelGain`, which the panel no longer
  makes (since 2019, `TGainKnobView`); `TPanKnobView` does have its wheel
  functions registered and the wheel still does nothing, so the wheel may not
  reach the dispatcher over the panel. Candidates by date, unverified: the
  wheel zoom changes of 2026-10-17, `TViewPortInterface` of 2026-10-12, the
  compile-time `TActionId` of 2026-10-14. A bisect between builds of
  2026-10-08 and 2026-10-22 would settle it.
- **T101 `TShortCutManager` testable** (Remon, 2026-11-05: he recalled it as a
  task; not found in this list, T58 covers the audio singletons only, the
  Foundations row of the shortcut system has no number): no singleton
  (`tShortCutManager()`, 44 callers in `src`), and what else a headless test
  needs, so the dispatch, the groups and `check_ambiguous_bindings()` get
  tests of their own instead of
  the deferred list.
  Order (Remon, 2026-11-05): not on its own. First T94 and `check.sh` in
  ctest, the cheap net that runs by itself; T101 itself with the redesign of
  the shortcut system or the headless runner of branch 3
  (`run(action, id, args)` goes through the manager's registry), as that
  rewrites the dispatcher anyway. A manager test would not catch T100 either:
  that is before the manager, in the viewport's events.
- **T102 A mouse button pressed during a hold stays held** (Remon, 2026-11-05,
  found testing `clip-processing-node`; the code is the same on `object-ids`,
  so probably since the hold context menu of 2026-10-14): the right button
  during a hold opens the context menu (`ShowContextMenu`, by design, with
  Accept and Reject); its release goes to the popup, not the dispatcher, so
  key 2 stays in `m_holdModifierKeys`, and every later key of the same hold
  dispatches it again: the menu opens on any key. Fix proposed: take the
  button out of `m_holdModifierKeys` when the context menu opens.
- **T103 A context menu entry runs on the object it was built for** (Remon,
  2026-11-05): today the menu re-sends the function's first key, so the first
  item under the cursor that binds it wins (Mute in the Audio Track part of
  the menu mutes the clip on it), and a function without a key cannot run.
  Planned already: `doc/design/input-controllers.md` §4 point 6, open
  question 9, with the shortcut task; Fable's sketch of the smallest change
  (TInputEventDispatcher only, about 50 to 80 lines) in
  `reports/clip-processing-node-2026-11-05/fable-review.md`. Not to be
  planned twice: it is that point.
- **T104 A removed clip dropped again from the resources window is set up a
  second time** (Fable, 2026-11-06, reviewing the `tclip` plan; not checked at
  run time): `get_clip()` hands out the removed clip itself, not a copy
  (`TResourcesManager.cpp:368, 389-390`), and `set_audio_source()` runs again:
  a second `TWaveform`, a second `locationChanged` connect
  (`TAudioClip.cpp:785`) and, in `attach_to_sheet()`, a second `add_stream`
  of a stream `removed_from_track()` only deactivated (`TClipsViewPort.cpp:139-147`;
  the assert at `TIOScheduler.cpp:154-155`, in release a duplicate stream).
- **T105 (done on branch `audio-recorder`: `m_recordingStatus` is gone; the track and the take's clip hold the recorder in a `TRtValue`) The recording state is read in the audio thread without an atomic**
  (Fable, 2026-11-07, reviewing the `tclip` length change): `TAudioClip::m_recordingStatus`
  is written in the GUI thread (`init_recording()`, `finish_recording()`,
  `finish_write_source()`) and read in `TAudioClip::process()`; a plain enum,
  a data race of the same kind as the recording length had.
- **T106 SyncDuringDrag and `m_isMoving` out of `TAudioClip`, into the move
  tool** (Remon, 2026-11-07). Mainly a note for making `TAudioClip` free of
  singletons (with T58), for when `TMoveTool` / `TMoveEdit` exist and use
  these functions; Fable reviews it before it is carried out. Today `TAudioClip` reads the global setting
  `AudioClip/SyncDuringDrag` from `config()` (`update_global_configuration()`),
  connects every clip to `TConfig::configChanged`, and keeps `m_isMoving` to
  switch its read source off while being dragged (`set_sources_active_state()`).
  This is interaction state in the model. Target:
  - The move tool reads the setting once, at the start of a drag. It is a
    user preference, like preview or live.
  - "Is this clip being dragged" is state of the tool, not of the clip.
  - `TAudioClip` gets two named functions, no bool parameter:
    `suspend_playback()` and `resume_playback()`. Not saved, no undo, not the
    same as mute.
  - The tool always resumes, also on cancel or an interrupted hold: a small
    RAII guard in the tool.
  - Removed from `TAudioClip`: `m_syncDuringDrag`,
    `update_global_configuration()`, the connect to `config()`, and
    `m_isMoving` if nothing else needs it.
  - `PlayHeadMove.cpp:40` reads the same setting; check whether it belongs to
    the same tool decision.
  Depends on: the move tool (`TMoveTool` / `TMoveEdit`).
  Found when this was written down (tclip, 2026-11-07), for the design:
  `m_isMoving` has three more users. `set_as_moving()` takes the clip out of
  snapping (`m_location->set_snappable(!moving)`, read by
  `TSnapList.cpp:71`); while moving, `location_set()` skips marking the snap
  list dirty and `clip_position_changed()`, which `set_as_moving(false)` then
  sends once; `TAudioClipView.cpp:167` paints a moving clip as hovered. The
  tool would own these too. `set_as_moving(true)` does not call
  `m_location->set_moving(true)`, only the end calls `set_moving(false)`.
  `PlayHeadMove` uses the setting for something else: seek during the drag of
  the play head instead of once at the end (`PlayHeadMove.cpp:40-46`); the
  settings page shows one check box for both (`Pages.cpp:862, 891`).
  The other singletons in `TAudioClip.cpp` (2026-11-07): `config()` for
  `LockByDefault` in the constructor; `config()` (five reads) and
  `resources_manager()` in `init_recording()` and `finish_write_source()`,
  which go with the recording to `TRecordingSession`; `resources_manager()`
  twice in `calculate_split_mutation()` for the two copies, which goes with
  `TSplitEdit`.
- **T107 Edits on a clip that is still recording are not refused** (Fable,
  2026-11-07, reviewing the `tclip` length change; not a regression): no
  command or canvas code checks `recording_state()` before an edit. Trimming
  an edge of a take while it records gives nonsense: today it clamped against
  the growing length and could drive the source range negative, since
  `tclip` it clamps against the empty source range
  (`TAudioClip::set_left_edge()`, `set_right_edge()`).
  (A take moved to another track while it records no longer reads a source
  without a file: the clip holds its recorder and `process()` returns,
  decision 9 of `doc/design/audio-recorder.md`.)
- **T123 Edits-pijplijn** (Remon, 2026-11-11): tool → edit → changes →
  poort → history step, zie `doc/design/edits.md`. Start met `TSplitEdit`.
  Gevonden op master: stil overslaan in `create_command_split_entities()`
  (verboden door CLAUDE.md), en `validate_split_boundary()` wordt dubbel
  aangeroepen.
  Met de pijplijn (Remon, 2026-11-11): de undo van curves en de commando's
  houden pointers vast (`MoveCurveNode`, `MoveCurveNode.h:28-29`;
  `TCurve::add_node()`/`remove_node()`, `TCurve.cpp:259, 278, 302`; de
  fade-commando's, `Fade.h:62, 93, 114`, `TFadeRangeCommand.h:51-52`). Die
  gaan naar (eigenaar, rol, nummer). Dat moet klaar zijn vóór undo ooit een
  opgeslagen toestand wordt.
- **T124 Maken en koppelen scheiden** (Remon, 2026-11-11; na de id-branch;
  voorwaarde voor het platte formaat, T112, en voor undo als opgeslagen
  toestand). Regel: een gelijke (track, marker, send, song, workspace)
  krijgt geen eigenaar in de constructor. Maken uit de toestand; koppelen is
  alleen een pointer zetten en `setParent()`. Activeren (DiskIO,
  waveform/peaks, sources active) is een aparte stap. Alleen onderdelen en
  1:1-objecten van een eigenaar (curves, masters, ruler) krijgen
  `T(id, owner, args...)`.
  Delen die elders verdwijnen: de history stack in objecten → T123
  (edits-pijplijn); `pm().get_project()` → het opruimen van singletons; het
  activeren → samen met de resources manager op id's.
  Uitzoeken: `TAudioTrack` zet zijn hoogte in de song
  (`sheet->set_track_height()`). Hoort dat in de view?
  Inventaris (toets van 2026-11-11, branch `new-ids`):
  - `TTrack(id, session)`: QObject-ouder, `m_audio(session)`, de history
    stack van de sessie, `connect` naar `pm().get_project()`;
    `TAudioTrack(id, sheet, …)` ook `sheet->set_track_height()`;
    `TBusTrack(id, session, …)` via `TTrack`;
  - `TTimeLineMarker(ruler, …)`: QObject-ouder, de history stack van de ruler;
  - `TSend(track, …)`: QObject-ouder, `m_track`;
  - `TSheet(id, project, …)`: het project, en via het project de factory en
    de pool;
  - `TWorkspace(parentSession)`: via `TSession`;
  - koppelen dat meer doet dan een pointer: `TAudioClip::set_track()` (een
    `connect`, `set_sources_active_state()`), `TAudioClip::attach_to_sheet()`
    (de bron in de DiskIO, de waveform voorbereiden, wat de peaks leest, de
    history stack, de plugin chain krijgt de song).
  In orde: `TAudioClip(name / node)` en de bronnen hebben geen eigenaar.
  Met deze taak (Remon, 2026-11-11): `TObjectFactory::load<T>(node, args…)`
  leest de id uit de node en geeft dezelfde node als laatste argument aan de
  constructor, zodat elk object uit zijn toestand gemaakt wordt. Nu geven
  zeven aanroepen de node twee keer mee (`node.toElement()` voor de id,
  `node` voor de constructor: `TBusTrack` 2×, `TSheet`, `TAudioTrack`,
  `TBufferedAudioStreamReader`, `TAudioClip`, `TTimeLineMarker`) en drie
  alleen het element, met een losse `set_state()` erna (`TWorkspace` 2×,
  `TSend`); die krijgen een constructor met een node.
- **T108 Core links without commands, sheetcanvas and the app** (Remon,
  2026-11-07, from the `TSplitEdit` analysis; before `TSplitTool`): no test
  can link `traversocore` today. Core includes command headers
  (`TAddRemoveCommand.h` in `TFadeCurve.cpp`, `TSession.cpp`,
  `TTimeLineRuler.cpp`, `TTrack.cpp`; `Fade.h` in `TFadeCurve.cpp`;
  `ClipSelection.h` in `TAudioClipManager.cpp`; `CommandGroup.h` in
  `TTimeLineRuler.cpp`; `TMoveCommand.h` in `TInputEventDispatcher.cpp`),
  `TConfig.cpp:26,59` makes `TraversoCommands`, and core uses
  `traversoplugins` (plugin chain, `GainEnvelope`) without linking it while
  the plugins include `TAddRemoveCommand.h`; commands reach sheetcanvas and
  the app. A headless `TAudioClip` also needs `config()` and a `TSheet` with a
  `TProject`, resources manager and io schedulers. Then the edit test of
  `TSplitEdit` with a real sheet (Dummy driver, `test_audio_device`
  pattern). Likely makes T101 (a testable `TShortCutManager`) easier too.
  **With it, the ids of gain and automation curves** (Remon 2026-11-11, from
  the id branch, which does not touch plugins): the owner (clip, audio track,
  bus track, song master, project master) makes its gain curve with a derived
  id `[5|1|owner]` (project master `[5|1|0]`) and hands it to its fader
  (`GainEnvelope::set_curve()`, Q2); the port's saved state fills the existing
  curve, which ends the second curve per fader and its leak (F2). Remon asks:
  why not through the plugin's own `set_state()` at the load; if it must come
  from outside, a narrow named function, not the whole port `set_state()`
  public. Automation curves (several per
  owner) get counter ids. The work as first built:
  `reports/new-ids-2026-11-07/c10-full-2026-11-11.patch`.
- **T109 The gain curve of the right piece of a split is wrong** (Remon,
  2026-11-07, runtime test of `split-edit` step 0; also on d9728974, before
  `tclip`): its nodes stand at the wrong place. The gain curve of a clip has
  three time axes: the audio reads it in source time (`process_gain()` with
  `fileLocation`, `TAudioClip::process()`), the view draws the nodes from the
  source start (`TAudioClipView.cpp:94, 482`), and the model gets the clip's
  timeline position as its offset (`TAudioClip::move_to_location()`), used by
  `TCurveView.cpp:562, 577` and `TSheetView.cpp:1060`. They part as soon as
  the source start is not 0. Likely with `TSplitEdit`: the curve splits with
  its clip.
- **T110 No snap on a single press of split** (Remon, 2026-11-07, runtime
  test of `split-edit` step 0; also before `tclip`): only a hold calls
  `TSplitEntityController::update()`, where the snap is; a single press finds
  `m_splitLocation` unset and `commit()` takes the mouse position unsnapped
  (`TSplitEntityController.cpp:132-136`). With `TSplitTool`.
- **T112 The project file in JSON, with a flat structure** (Remon,
  2026-11-08; an idea for the future, nothing decided): from XML to JSON,
  which needs a flat structure: the objects side by side by their id,
  references by id instead of nesting. `get_state()`/`set_state()` per class
  may then go, serialisation is done in one place. Making objects can then be
  central too, so no one asks for the factory through its parent and project
  (now `m_sheet->get_project()->objects()` in `TTimeLineRuler`, for example).
  With T58 (the singletons: an object made without its parent, or with fewer
  dependencies) and T14, T42 (ids, the converter). It fits the ids: every
  object stands on its id already, and `owner` is a reference by id.
- **T113 A copied audio file may meet a file of the same name** (Remon,
  2026-11-08, from the take names of version 4; not checked): an import that
  is copied or converted into the project's `audiosources` (or a copied
  project) keeps its own name, so two imports with one name from different
  folders can land on the same file name. Check how the copy handles an
  existing file today; it must never overwrite one. Outside the take names,
  which are unique by project, song, track and take.
- **T114 Takes in Broadcast Wave, and a project rebuilt from them** (Remon,
  2026-11-08; for later): a take writes a BWF `bext` chunk (its position on
  the timeline at the start of the recording as TimeReference, the date and
  time) and an `iXML` chunk (the names of project, song and track, the take
  number, the ids, the input it was recorded from). An import reads a folder
  of BWF files back into songs, tracks and clips at their time, also files of
  other programs as far as their `bext`/`iXML` go. Not recoverable from the
  files: routing (the project's, it changes over time; no standard place) and
  every edit after the recording (splits, fades, gain, plugins). WavPack takes
  carry the chunks as a wrapper.
  **What code written now must keep possible** (Remon: T114 must stay doable
  without large structural changes):
  - a take's source gets its id before its file is made, and everything the
    chunks need is known when the writer opens the file (project UUID, song
    and track ids and names, take number, position, input): libsndfile wants
    `bext` before the first audio;
  - the take's file name is made in one place from those data, so the chunks
    and the name cannot tell different stories;
  - an import gets new ids from its own project's factory; ids read from
    another project's files are data (for regrouping), never taken as the
    objects' own ids;
  - names that clash on import go through T113.
- **T115 Sends from a project bus track to song tracks fail at load**
  (medium; found 2026-11-08, confirmed by Fable's review of the version 4
  work): the project's bus tracks load before the songs, so a send whose
  target is a track of a song finds no track and is dropped. Both version 3
  and version 4 lose it. Proposal: load the sends of the project's bus tracks
  after the songs.
- **T116 Under Jack every track got one more send at every load** (medium;
  found 2026-11-08): `connect_to_jack()` adds a send to a new jack bus of the
  track at every call, and the saved send came back next to it. Version 4
  no longer saves a track's own jack sends; check at run time whether this is
  now gone.
- **T117 The jack master was silent after a load** (medium; found
  2026-11-08): a software bus from the file had no channels, because
  `channelids` was never read. Version 4 writes no software buses and makes
  the jack master at every load; check at run time whether it now has its
  channels.
- **T118 `TResourcesManager::import_source()` leaks on a read error** (low;
  Fable, 2026-11-08): when the source gives an error, the copy is deleted but
  the original stream and its `SourceData` are not, and the stream stays in
  the object pool for the project's life. Older than version 4. Proposal:
  delete both there.
- **T120 A project file that is too new or fails to convert opens the
  backups dialog** (low; Fable, Remon 2026-11-08): `PROJECT_FILE_TOO_NEW` and
  `PROJECT_FILE_CONVERSION_FAILED` fall into `TProjectManager.cpp`'s `default:` →
  `project_load_failed()`, which says "you will now be given a list of
  available backups" (`TMainWindow.cpp:1758-1764`). A too-new file needs a
  newer Traverso, and a failed conversion (read-only storage) no backup; each
  needs its own message.
- **T121 Copy-convert and the merger: rework** (medium; Remon, 2026-11-08:
  copy-convert is rewritten anyway). `TAudioFileMerger` returns after a failed
  open of its writer without `taskFinished`, so the 2 → 3 converter dialog can
  wait for ever, and copy-convert only logs a failed open (older than the id
  branch). Telling the user from their own threads, and what a refused open
  means for them: T122. Name clashes of copied files: T113.
- **T127 A copy within the project gets new ids, and its references go
  with it** (medium; Remon, 2026-11-11, found at the T125 runtime test). A
  song made from another song as its template (`NewSheetDialog`) is a copy:
  it carries the ids of the original, so the factory gives every object a
  new one ("used twice: a new one" in the log), but the references inside
  the copy (a send's `targettrack` to its own song master or bus track, a
  workspace's tracks, a clip list) are not mapped and may point at the
  original song's objects (not checked; probably already so on `master`).
  Needed: an old → new table over the copied state, as the 3 → 4 converter
  does, so references inside the copy follow; later also for copy and
  paste. Until then the dialog makes the copy through the load path (no
  second send to the project master).
- **T128 TLog on the real-time threads of PortAudio and CoreAudio** (medium;
  Remon, 2026-11-12; needed for the other platforms). A real-time thread is
  prepared for the log before its real-time part (`TLog::name_thread()`:
  name and the release of its buffer at thread exit, which may allocate):
  `TAudioDeviceThread` (ALSA, dummy) does it before `become_realtime()`,
  JACK in `jack_set_thread_init_callback()`, PipeWire through
  `pw_loop_invoke()` on the stream's data loop. PortAudio and CoreAudio make
  their real-time thread themselves and offer no hook that runs on it before
  the first callback, so their thread logs unnamed (`t<n>`), without
  allocating, and keeps its log buffer for good. Notes in the code at
  `TPortAudioDriver::_process_callback()` (a stub today: it processes
  nothing) and `TCoreAudioDriver::render_callback()`. Find a hook per
  platform (CoreAudio: the device's I/O thread or workgroup properties;
  PortAudio: per host API), or name the thread from a first call outside
  the real-time part. Cannot be built or tested on this machine.
- **T126 Projects known by their UUID, not by their title** (medium; Remon,
  2026-11-11, found at the v4 runtime test). The project dropdown does not
  tell two projects with the same title apart, also when they are separate
  folders in the projects folder, and the app remembers the last project
  by its title (`config "Project/current"`, `TProjectManager.cpp:213`,
  `Traverso.cpp:119`): a copied project opened the original at the next
  start. With the project UUID (version 4) both can be solved; two projects
  may then share a title (Remon is no supporter of that).
- **T125 The default send to the master only for a new track, not at every
  load** (medium; Remon, 2026-11-11, found at the v4 runtime test).
  `TTrack::set_state()` (`TTrack.cpp:182-207`) gives every track without a
  post send a send to its song master (the song master one to the project
  master), at every load. A routing removed on purpose comes back at every
  load, and the send gets a new counter id each time (`next` goes up by one
  per load, `nextobjectid` with it): an edit file or the agent that names
  it does not find it after a reload. The default send belongs to making a
  new track. Careful: the code's own note says a new project goes through
  `set_state()` too (create, then load), so new tracks depend on it today.
  With it, Remon: the 3 → 4 conversion gives an audio track without an
  output (no post send) the send to its song master once in the file, so a
  v3 project keeps what its loads always gave it.
  **Converter part done** (branch `new-ids`, 2026-11-11): every song track,
  song bus track and song master without a post send gets one Send to its
  song master (the song master to the project master), as the v3 load did;
  project bus tracks and the project master get none, as before. Headless
  test in `tests/projectfile`.
  **Load and new-track part done** (branch `new-ids`, 2026-11-11, Remon's
  decision: one place for a new track): the default-send block is gone from
  `TTrack::set_state()`; loading adds no send. A new track is made in one
  place, `TSheet::new_audio_track()` and `TSession::new_bus_track()`, which
  give it its post send to the session's own master by that master's bus
  directly (no `get_audio_bus()` lookup, so it works in a new song not yet
  in the project); project bus tracks get none, as before. A new song's
  master gets its send to the project master in `TSheet`'s new-song
  constructor. Callers: a new song's first tracks, `NewTrackDialog` (the
  outputs chosen there replace the default send, as the old "only when it
  has none" did), `AddNewAudioTrackCommand`. The send is added by one narrow function on the
  track, `TTrack::add_default_post_send()` (no friend on `TTrack`, Remon).
  **Templates** (Remon, 2026-11-11): a template keeps its ids and so its
  routing; `remove_ids()` is gone, and a project made from a template gets
  a new `uuid` and `createdon` only.
- **T122 The writer never overwrites an audio file** (medium; Remon,
  2026-11-09; taken out of the id branch's C8, the work so far in
  `reports/new-ids-2026-11-07/c8-full-2026-11-09.patch`). Take names are
  unique without it (song and track numbers are project-wide, take numbers are
  never reused); this is a safety net.
  - Remon's decision Q-H (a): `TAudioWriter::open()` refuses an existing file,
    for every caller (recording, copy-convert, `TAudioFileMerger`).
  - Prevent, not detect: the three encoders create their file exclusively
    (`QIODevice::NewOnly`, `fopen` with `"x"`): no race between check and
    create, no symlink followed. The check in `open()` stays for the message.
    The full-disk test then needs another way than `/dev/full` (an existing
    device): a file size limit (`RLIMIT_FSIZE`, `SIGXFSZ` ignored).
  - The user is told: the recording on the GUI thread; copy-convert and the
    merger from their own threads to the GUI (with T121).
  - Copy-convert emits `taskFinished` with the path after a refused open
    (`TAudioFileCopyConvert.cpp:103-106, 155`), so the new-project dialog
    imports the file that already had that name: another sound than the one
    chosen (Fable, 2026-11-09).
  - A failed recording start leaves its source in the project
    (`TAudioTrack::init_recording()` destroys only the clip; the source is
    made before the file, as it should). `delete_takes()` would put the file
    on the delete list, and after a refused open that file is someone else's.
    Options: a) a rollback in `TResourcesManager` that takes clip and source
    out without touching files; b) unlink the source from the clip, then
    `remove_source()`.
  - Consequence: an interrupted 2 → 3 conversion cannot be run again while its
    half-written `.wav` is there.
- **T119 Getters by id through the pool, with detection of stale ids**
  (medium; Remon's work order, 2026-11-08). After the id branch; replaces the
  separate question about `get_audio_bus()`. Nothing changes before.
  - **End design.** Getters that walk the tree to find an object by id
    (`get_audio_bus`, `get_track`, `get_sheet`, …) look it up in the pool. The
    pool holds every living object in one of two states: *in the project*
    (reachable in the tree) or *removed* (out of the tree, held only by undo).
    `find(id)` gives only objects in the project; for a removed one it gives
    nullptr. Undo takes a removed object back with its own explicit function,
    used by undo only (name: proposal wanted). The pool holds peers only
    (tag `InPool`, Remon 2026-11-11): a derived peer (a master) is in it, and `find()` of a derived id also checks the "removed"
    state of its owner; parts (curves, the ruler, plugin chains) are not in
    it and are reached by (owner id, role): `pool.find(owner)` + the owner's
    accessor. No `find_in_project()`. **Open (Remon):** whether objects on the
    undo stack stay in the pool. No `qobject_cast` in the getters: a tag for the subtypes with
    a process bus (bus track and both masters), `Object = TBusTrack` (name:
    proposal wanted); the caller does `id.as<…>()` (optional), then
    `pool.find()`. The first user of `as<>()`.
  - **Principles.** The pool for "give me object X"; the tree for "which
    objects are in the project" (lists, counts, the dialog, saving). This
    border goes into the pool's comment. A stale id is never silent: from an
    edit file or the agent (normal use) the edit reports an error with the
    id; from our own code (a bug) an assert in debug, with the id and the
    caller. The detector comes in the first commit, before or with the first
    converted getter.
  - **Mechanical, the agent decides:** includes, forward declarations,
    renames; converting a getter once the detector is there, when its
    behaviour stays the same.
  - **Ask first, with options, advice and consequence:** first the list of
    every place where an object leaves or re-enters the tree
    (`private_remove_track`, sheets, clips, markers, …) and of every getter
    that walks the tree; only then code. Where the state is set: per place,
    or in one place per container. Every getter whose behaviour changes, also
    in an edge case. Every caller that now finds a removed object on purpose
    (except undo). Before building something new: how the existing design
    already does it elsewhere.
  - **Tests.** In debug, at load and save, an invariant check: in the project
    ⇔ reachable in the tree. Sends: remove a bus track while other tracks
    send to it, then undo and redo; nothing asks `get_audio_bus()` for the
    removed track, and if something does, the detector reports it. Selection:
    select a clip, remove it, use a tool on it: cleaned up or reported, never
    silently done. An edit file with the id of a removed object: the edit
    reports an error. Undo and redo of a removal: the object comes back with
    the same id and is in the project again.
  - **Report.** At most five lines, details to `reports/`; say what was not
    tested.
  - **Design question, the selection** (Remon, 2026-11-08). `TSelectionService`
    holds `QHash<ClipId, TTimeLineEntity*>`: keyed by id, the value a pointer.
    It can move to ids only, looked up through `find()`, once the removed
    state exists. Later a selection holds other kinds too (tracks, audio
    clips, markers, also combined). Options: (1) a list per kind (`ClipId`,
    `TrackId`, `MarkerId`): type safe, within "an id never converts across
    kinds", a tool asks for the kind it handles; the order of selection
    across kinds is lost. (2) One list with an id over all kinds: keeps the
    order, but such a type does not exist and would be an exception to the
    kinds rule. Agent's advice: (1).
  - **Starting list** (kept up to date during the id branch, line numbers on
    `new-ids`).
  - Functions that walk the tree to find an object by id:
    - `TProject::get_audio_bus(TrackId)` (`TProject.cpp:932`): masters, the
      songs' and the project's bus tracks;
    - `TProject::get_track(TrackId)` (`:1019`), `get_session(WorkspaceId)`
      (`:1210`), `get_sheet(SongId)` (`:1396`); `get_sheet_index(SongId)`
      (`:1410`) wants the index and stays a walk;
    - `TTrack::get_send(SendId)` (`TTrack.cpp:605`), `remove_post_sends()`
      (`:422`) and `remove_pre_sends()` (`:469`) over the track's own sends;
      `send_closes_loop()`'s `targetsOf` with its project-master case (`:499`);
    - `TSession::get_track(TrackId)` (`TSession.cpp:147`): the master, then
      the hash `m_tracks`;
    - `TAudioClipManager::set_state()` (`TAudioClipManager.cpp:74`): the
      selection's clips over all clips;
    - `MarkerDialog::get_marker(MarkerId)` (`MarkerDialog.cpp:194`).
  - `qobject_cast`/`dynamic_cast` that tell a kind the tag of the id already
    knows (`as<>()` on the id):
    - session is song, project or workspace: `TTrack.cpp:92, 220`,
      `TWorkspace.cpp:22, 65`, `TSnapList.cpp:59`, `TProject.cpp:683, 1240,
      1790`, `TSheetView.cpp:106, 625`, `TSheetWidget.cpp:230`,
      `TClipsViewPort.cpp:212`, `TZoomCommand.cpp:195`, `NewTrackDialog.cpp:91,
      239`, `ResourcesWidget.cpp:272`, `TMainWindow.cpp:504, 1682-1683, 1836`,
      `NewProjectDialog.cpp:333`, `InsertSilenceDialog.cpp:55`,
      `TAudioBusVUMonitorWidget.cpp:171-179`, `TransportConsoleWidget.cpp:141-156`,
      `TTrackManagerDialog.cpp:145, 229`, `TraversoCommands.cpp:463, 576, 632`;
    - track is audio, bus or master: `TSession.cpp:524-549`, `TProject.cpp:234`,
      `TSheetView.cpp:380-381`, `NewTrackDialog.cpp:115-116, 129`,
      `TTrackManagerDialog.cpp:86, 100, 358, 585, 615`, `TVUMeterView.cpp:63`,
      `TraversoCommands.cpp:887`;
    - entity is a clip: `TSelectionService.cpp:22, 41`,
      `TRemoveEntitiesController.cpp:30`, `TSheet.cpp:1348-1353`,
      `TraversoCommands.cpp:520, 625, 642, 744, 841, 917, 927`.
- **T144 A take that cannot start leaves its recording source behind**
  (Fable, 2026-11-08, reviewing `audio-recorder`; as before the branch):
  `TSheet::start_take()` creates the source (`create_recording_source()`
  registers it and emits `sourceAdded`) before the recorder's file is
  prepared; when that fails only the clip is destroyed. The source is saved
  in the project and listed in the resources window.
- **T129 A start right after a stop records into the ended take**
  (Fable, 2026-11-08; as on master): the takes leave their tracks when
  `transportStopped` reaches the GUI thread
  (`TSheet::stop_takes_at_transport_stop()`), as master's takes ended. A
  start before that, from the controller or from JACK, rolls with the
  recorders still attached: frames after the stop go into the ended take,
  and its writer can be told to finish while the audio thread still
  writes. Part of T134.
- **T130 The "Recording did not start: no track could create its file"
  check counts takes that still finish** (Fable, 2026-11-08; as before the branch):
  `prepare_recording()` tests whether any take runs, so takes of the
  previous recording that still write their files hide a new recording
  whose takes all failed. Count what `start_takes()` started.
- **T173 The files of a recording that can never come back, and Discard
  Last Recording** (Remon, 2026-11-16: its own task; the popup of Discard
  Last Recording is very annoying). Today `TRecordingCommand` (since
  f95a33a3, 2026-10-18) wraps the recording's undo step for three reasons:
  one step over the starts a seek made (gone: no locate or rate change while
  recording), the first redo that changes nothing, and the discard: when its
  undone step leaves the stack, and with Edit > Discard Last Recording, it
  hands the takes to `TResourcesManager::discard_takes()`, which deletes or
  keeps the files as Recording > DiscardedTakes says, by default asking
  (`TResourcesManager.cpp:109`, the question installed in
  `TMainWindow.cpp:160`). Before f95a33a3 the recording's step was the plain
  clip mutation pushed at the start (`create_command_mutate_clips()`).
  - 2026-11-16 (Remon): `TRecordingCommand`, the action and the question
    are removed (recording-slim 609e137d); the recording's step is the bare
    clip mutation pushed at the start. Until this task the files of a
    recording that can never come back stay on disk.
  - To decide: where the discard lives (T131, freeing what leaves the
    project for good, is the planned home), and whether a discard action
    comes back, without a question.
- **T174 A sample-rate change during a recording goes through the normal
  stop** (Remon, 2026-11-17, work order "after real-time (Hoppy) and
  recording decisions"). Today a rate change while recording goes through
  its own seek, which Traverso cannot refuse: `TSheet::seek_finished()`
  (`TSheet.cpp`, "A locate Traverso cannot refuse") ends the takes there,
  turns record mode off and rolls on. Wanted: the recording stops the
  normal way first (the files are finished at the old rate), then the rate
  changes. Then only JACK as a slave is left on that path in
  `seek_finished()` and in the comment of
  `TRecordingSession::detach_running_takes()`.
- **T175 The project close: say what it does, and its second wait**
  (Remon, 2026-11-18, Fable review of b42801dc..85f8dd95, minor 10; rank:
  Remon to place). `doc/design/realtime-audio-path.md` 2.3 says a project
  close is "one final transaction; after it came back, the GUI deletes the
  tree", as if it went the Hoppy way. What runs: `TAudioDevice::remove_client()`
  posts the removal and waits with `wait_until_changes_applied()`
  (`TAudioDevice.cpp`), a poll on the cycle counter until two cycles
  passed, then sets the client not connected. After it,
  `TProject::disconnect_from_audio_device()` (`TProject.cpp`) polls
  `is_connected()` for up to a second. When the audio thread applied the
  removal it is already false and the loop does not wait. "Unable to
  disconnect" can occur, with an audio thread that no longer responds
  (corrected 2026-11-18): `wait_until_changes_applied(1000)` times out,
  `remove_client()` returns without setting the client not connected, and
  the loop waits a second more and ends the application (`qFatal()`). Do:
  2.3 describes the close as it is (a poll, older than the box) and names
  it among the versions that stay until a project close goes through the
  box. What becomes of the second loop and its message (it is not dead):
  Remon. Not in it: moving the close onto the box.
- **T176 `TCurve::get_state()` const, instead of `std::as_const`**
  (Remon, 2026-11-18, from the inventory on `cleanup/key-value-loops`;
  after the audio-recorder merge; rank: Remon to place). A range-for over a
  Qt container that the loop does not change goes through a const view;
  where the function can be const, that is the fix, not `std::as_const`.
  `TCurve::get_state()` reads `m_nodes` and `m_defaultValue` only and is
  not virtual: make it const and drop the `std::as_const` on `m_nodes`
  (`TCurve.cpp:86`). It waits for the merge because this branch changes
  `TCurve`. The inventory's other plaster in a file of this branch, the
  local `armedTracks` in master's `TSheet::start_takes()`, goes with the
  merge: this branch has no `start_takes()`. Its own diff first.
- **T177 A close right after a recording's stop: wait until the takes are
  written** (Remon, 2026-11-18, review of audio-recorder; rank: Remon to
  place). After a stop the writers still finish their files on the write
  scheduler's thread. Closing, loading another project, removing or
  restoring the project at once deletes the session: `TRecordingSession::close()`
  takes the writers out before their files are finished, and the last part
  of the takes is lost. Only the signal path (SIGTERM, SIGHUP) waits, with a
  20 ms poll in `Traverso::close_without_questions()`.
  - Not solved in phase A (Remon, 2026-11-21, scope audit): phase A built the parts below it (a writer leaves io by itself, step 9; `remove_client()` waits on an event, step 10), but the asynchronous close is the project manager's lifecycle, its own work order, designed as a whole. Until then, do not close a project while a take is still finishing.
  - Designed and decided for it on 2026-11-21 (the input for its work order): a close the user starts asks first while a recording rolls ("Recording is running. Stop recording and close?"); one close path that never refuses: it ends the takes as at a stop and returns to the event loop, each end set's reply finishes its take, and at "no takes left" the close goes on with its own save; the main window is disabled while takes finish (`closingTakesLeft(count)`); a quit, SIGTERM, SIGHUP or a logout joins the close and replaces what follows it; `commitData()` asks when the session manager allows interaction and otherwise not, and cancels the logout while takes finish; core opens no dialogs (`TInformUser` is its route to the user, its GUI side gives the main window as parent); dialogs with their own event loop get the main window as parent and check a `QPointer` to the project after it.
  - Built on rebuild/phase-a and not committed: step 10d (`TProjectClose`, the manager's close path). It repeated the approach taken out on 2026-11-18 (a deferred close with continuations at every caller of the project manager), and it needed the callers that chain work after a close (`NewProjectDialog`: remove, then create and load) to change as well. Kept as a reference: `~/Development/Traverso/builds/rebuild-phase-a-step10d-async-close-PARKED-2026-11-21.diff`.
  - Tried and taken out (review 2026-11-18): `TProjectManager::when_takes_written(then)`,
    a deferred close on `TProject::recordingTakesChanged`, at six callers
    with 0 = "later" as a return value. Too much code in the project
    manager for one question.
  - Direction (Remon): ask the io-scheduler whether writers are still
    active; a blocking wait with a timeout (`while (!timeout) { sleep;
    check }`).
  - Facts for that design: a writer leaves the write scheduler only in
    `TRecordingSession::finish_take()`, on the GUI thread (the queued
    `fileFinished`); a blocking wait on the GUI thread never sees it leave.
    Whether a writer has work (`disk_state()`) is no answer either: right
    after the stop, before `end_input()` runs after real-time, a writer with
    an empty queue reports no work. What does answer it is the writer's own
    state, its file finished (`m_fileFinished`, a plain bool of the io
    thread today). After such a wait `finish_take()` does not run before the
    close: the files are complete, the peak post-processing waits for the
    next load (not checked).
  - Checked on the PoC `poc/atomic-add` (7c8fe037): the same, its scheduler
    has no question for active writers.
  Runtime check when built: record, stop, then at once close, open another
  project, remove the project (Open Project dialog), restore a backup; the
  files play to the end.
- **T131 Free what leaves the project for good, not at its close**
  (2026-10-13 decision, written down 2026-11-08): a clip removed from its
  track stays alive on the undo stack and in `TResourcesManager`, discarded
  takes in its retired lists; all are freed when the project closes,
  when it is off the audio device. Free them when they can never come back
  (a clip popped from the undo stack for good) and the audio thread can no
  longer reach them (after a cycle that applied their removal).
- **T132** (merged into T134, 2026-11-09) Record mode and the start/stop
  toggle read state the audio thread owns.
- **T133** (merged into T134, 2026-11-09) Test: stop and play at once
  through the controller.
- **T134 Transport state: one writing thread per field** (work order,
  Remon 2026-11-08; on a branch of its own after `audio-recorder`, Remon
  2026-11-09). The fields and the design questions:
  `doc/design/transport-state.md`.
  - Cross-thread plain fields, rechecked in the recording review
    (2026-11-15, `recording-session` 7b346c4c). `TSheet`'s `m_isRecording`,
    `m_readyToRecord` and `m_prepareRecording` (`TSheet.h:225-227`) are
    plain bools written by the GUI and the audio thread:
    `set_recording()` (`TSheet.cpp:949-956`; from the GUI, and from JACK's
    `transport_control()`), `transport_control()` at Starting (`:811-825`,
    the audio thread), `prepare_recording()` (`:1104`, the GUI). The table
    in `transport-state.md` has them with the line numbers of
    `audio-recorder-queue`. Found with them, each with its own task:
    `TAudioClip`'s `m_isReadSourceValid` and `m_readSource`
    (`set_audio_source()` on the GUI, `process()` on the audio thread:
    T146), and the writer's `m_isRecording` (T166).
  - The problems, as on master. *Start race*: the controller's start sets
    rolling at once and the takes reach the audio thread through its queue,
    so the first cycle may miss them (`recording-session.md` section 5).
    *Stop and play*: a start before `transportStopped` reached the GUI
    thread records into the ended take (T129). *Record mode*: written by
    the GUI and, at a JACK stop, by the audio thread (was T132). Also with
    JACK.
  - Tried on `audio-recorder` (2026-11-08) and taken off it (Remon
    2026-11-09: the transport gets its own branch); kept on the branch
    `audio-recorder-queue`, commits d4b4c4d4 and 9f6cf22c. Every GUI
    transport change (stop, start, locate, the resume after a seek) went
    through the audio thread's queue, which is FIFO and drained at the
    start of a cycle: what the GUI posted before (the takes, a detach) is
    in place in the first cycle that sees the change. That solved the start
    race and stop+play for the controller, with
    `tests/audioruntime/test_transport_order.cpp`. It brought regressions,
    each with a fix there or a point below: the GUI showed the old location
    for a cycle after a locate, and a stop sought back up to a buffer (fixed
    in 9f6cf22c with a `TRealTimeValue<LocateRequest>` the GUI shows while it is
    pending); the toggle right after a stop posts a second stop (was T132);
    a second play or record press before the first start was applied
    (below).
  - End design. Two kinds of state, kept apart. *Requested*: what the user
    or the controller wants (rolling, recording, location); only the GUI
    writes it and the GUI decides on it. *Actual*: what the audio thread
    does; only the audio thread writes it; the GUI reads it afterwards
    through `TRealTimeTransportPosition`, also when stopped and after a seek, and
    no longer reads `m_transportLocation` directly.
  - Seek while playing: the audio thread reads the existing
    `TIOGroup::m_seeking` at the start of a cycle; when the seek is done it
    takes the location, ends `is_seeking`, plays on. No GUI hop, no start
    from the GUI (today `TSheet::seek_finished()`).
  - Seek while recording stays through the GUI (`split_takes()` makes
    clips), with the start through the queue.
  - `m_resumeTransport`: read and written by the audio thread only.
  - Record mode: one writer; requested and actual apart (today the GUI
    sets it and the audio thread writes it at a JACK stop).
  - The play/stop toggle decides on the requested state, not on
    `is_transport_rolling()`: a toggle right after a stop is a start.
  - After a seek the GUI shows the requested location until the audio
    thread took it over; the play head does not jump back.
  - Principles: one writing thread per field; the GUI decides on what it
    asked, the audio thread on what it does; the pattern of the JACK path
    (`transport_control()` polls `is_seeking()` in the audio thread), no
    second mechanism; no GUI hop from seek done to playing on; reuse the
    queue (requested) and `TRealTimeTransportPosition` (actual).
  - Ask Remon first, with options, advice and consequence: record mode at
    a JACK stop; every case where behaviour changes (a seek during a seek,
    a stop during a seek, a toggle right after a stop or a start,
    record+start, an empty sheet, JACK).
  - Tests, on order and not timing: a seek while playing plays on with the
    GUI event loop blocked; a seek while recording splits the takes and the
    first cycle after it writes the new ones; a toggle right after a stop
    through the controller is a start; record+start: the first rolling
    cycle has the takes; after a seek the GUI never gives a location older
    than the requested one; stop and play at once through the controller:
    the ended takes get no frame after the stop, the transport rolls again
    (was T133, waits for the headless runner); `test_transport_order`
    (branch `audio-recorder-queue`) green.
  - A second play or record press before the audio thread applied the
    first start (night review 2026-11-09, a regression of the queued
    start on `audio-recorder-queue`): `is_transport_rolling()` is still false, so
    `transport_control_from_gui()` prepares the recording again (two takes
    per armed track, `TAudioTrack::attach_recorder()` replaces the first
    recorder, the first take is dropped as empty) and
    `set_recordable_and_start_transport()` turns record mode off while the
    takes record (`TProject::is_recording()` false, closing waits forever).
    Solved by deciding on the requested state, as the toggle.
  - **The writer depends on the driver (Remon, 2026-11-29; a design
    finding of the atomics inventory, `doc/design/atomics-inventory.md`).**
    `TSheet`'s `m_isSeeking`, `m_transportLocateRequested` and
    `m_transportStopRequested`, `TSession::m_transportRolling` and
    `TIOGroup::m_playing` are written by the GUI without JACK and by the
    audio thread with JACK (`transport_control()`). One cause should have
    one route, so each field has one writer whatever the driver.
- **T143 Click-free start, stop and seek of the transport** (low; Remon,
  2026-11-12; a milestone of the transport branch, T134). Starting,
  stopping and seeking cut the sound hard: a click at the cut, heard on
  the 30/40 Hz test project of the mute ramp (`TGainRamp`, 20 ms
  smoothstep, covers mute and solo only). With the transport design of
  T134 the audio thread decides on stopping itself, so it can ramp out
  first and then stop; at a seek ramp out, jump, ramp in; at a start ramp
  in. Audible but loses no data, so it waits for the transport branch.
- **T135 An armed track without an input is shown to the user**
  (Remon, 2026-11-09): a track armed for recording without an input bus
  records nothing, and `TAudioTrack::process()` skips its recorder without
  a word. The user must see it: visually on the track, a popup or a
  tooltip (the form is open). Also a bus with another channel count than
  the take's (`TBufferedAudioStreamWriter::ringbuffer_write()` asserts it,
  a release build reads past the bus).
- **T139 Dragging the play head during a recording makes no new
  recorders** (Remon, 2026-11-11; proposed medium). Seen in the runtime
  test of 2026-11-11 (`audio-recorder`): one drag of the play head while
  recording gave 17 seeks within 0.3 s and so 18 takes; the 16 between the
  seeks got no frames, were dropped and their files deleted. Each mouse
  move with the transport rolling seeks (`PlayHeadMove::jog()`,
  `PlayHeadMove.cpp:115-117`, when the setting `AudioClip/SyncDuringDrag`
  is on, default off), and every seek during a
  recording ends the takes and starts new ones (`TSheet::seek_finished()` ->
  `split_takes()`). Remon: during a recording a drag must not make new
  recorders. Open: what a drag does then (no seek until the release, or no
  seek at all while recording), and the same question for the other
  callers of `set_transport_location()` while recording (`TSheetView.cpp:839`,
  `TTransport`, `TTimeLineRulerView.cpp:234`). Overlap: T134 (the
  transport's requested state).
- **T145 The gain as a `TRealTimeAtomic<float>` in `TAudioProcessingNode`**
  (Remon, 2026-11-12; the first of T145–T147; milestone: the clip's
  audio-thread fields, after `timeline-index`). An existing race, so a
  silent error: `TAudioClip::process()` and the tracks read the gain
  through `TAudioProcessingNode::get_gain()` (the fader), a plain field
  the GUI writes. The same pattern as the mute target
  (`m_muteGainTarget`): the GUI sets it in the transaction of the user
  action, the audio thread reads `rt_value()`. Found in the inventory of
  `timeline-index` step 1. Also on this list (Remon, 2026-11-13): the
  track's `m_isArmed`, a plain `bool` the GUI writes and the audio thread
  reads (`TAudioTrack::process()`, `armed()`). Confirmed 2026-11-14: the
  gain is `GainEnvelope::m_gain`, a plain `float`
  (`src/plugins/native/GainEnvelope.h:56`), read on the audio thread through
  `TAudioProcessingNode::get_gain()`. Together with T43: the animated gain
  (`set_gain_animated()`) goes once the gain is atomic and glides.
- **T146 The clip's read source on the audio thread** (Remon, 2026-11-12;
  milestone: `TRecordingSession`, T136). An existing race, so a silent
  error: `TAudioClip::process()` reads `m_readSource` and
  `m_isReadSourceValid`, plain fields that `set_audio_source()` changes on
  the GUI thread, also when a recording finishes and the clip gets its
  source. Wanted: the source swap published to the audio thread, the old
  source freed after a grace period (on a non-real-time thread). Found in
  the inventory of `timeline-index` step 1. With it (Remon, 2026-11-13):
  the source in the clip's `ProcessView` (its channel count, its
  validity, the reader pointer), so `process()` reads the source only
  through the view.
  Phase B step 7a (2026-11-23): the reader and its channel count are in the
  `ProcessView`; whether it is valid and has channels is part of
  `is_playable()`, so `process()` reads no validity. Left: the swap of the
  reader published safely and the old reader freed after a grace period.
  Also with it (Remon, 2026-11-14): the fades in the hot path.
  `TAudioClip::process()` walks `m_fades.rt_items()` every cycle and calls
  `fade->process()` for each fade, also when the cycle is not in a fade:
  clip -> fades snapshot -> vector -> fade object -> curve -> nodes, four
  jumps per playing clip per cycle, only to find nothing to do. Direction:
  - the ProcessView carries the fade ranges (the end of the fade-in, the
    start of the fade-out), published with the rest of the view;
  - `process()` compares the cycle with those ranges and calls a fade only
    when the cycle overlaps it; no fade object is touched otherwise;
  - later, with the unified process signatures (clip plan step 5), a fade
    becomes a step in the clip's chain instead of
    `process(context, start, end)`.
  Consider with T146 (Remon, 2026-11-18; a consideration, not a task): the
  fades as two pointers in `TAudioClip::ProcessView`
  (`const TFadeCurve* fadeIn, fadeOut; // borrowed: clip lifetime`),
  published in the transaction of `add_fade()`, instead of the `TRealTimeList`
  `m_fades`. The list holds at most two fixed fades, next to the GUI
  pointers `m_fadeIn`/`m_fadeOut`. Each fade keeps its own
  `TRealTimeSnapshot<TFadeState>`: the fade owns its shape, and a shape change
  need not republish the clip's view. The fade values themselves cannot go
  into `ProcessView`: it must be trivially copyable and `TFadeState` holds
  a `shared_ptr`. Condition: a fade is never removed apart from its clip
  (`reset_fade_in/out` only set the length to 0); check this, also for undo
  of `create_fade()`. Decided when T146 is taken up.
- **T147 The stream reader's window as a snapshot for the DiskIO thread**
  (Remon, 2026-11-12; milestone: the DiskIO work after `timeline-index`).
  An existing race, so a silent error: `TBufferedAudioStreamReader`'s
  `m_streamStart`, `m_streamEnd` (`set_stream_location_window()`) and
  `m_sourceStartLocation` (`set_source_start_location()`), since
  2026-11-15 both from `TAudioClip::give_reader_placement()` (in
  `set_placement()` and `set_audio_source()`), are written by
  the GUI and read by the DiskIO thread (`rb_seek_to_transport_location()`,
  `transport_in_window()`, `disk_state()`, `process_realtime_buffers()`).
  Not the audio thread's `ProcessView`: another reader, another owner.
  Found in the inventory of `timeline-index` step 1.
  The clip's `m_track` on the audio thread (`TAudioClip::process()` reads
  `m_track->get_process_bus()`, the pointer set by `set_track()` on the
  GUI thread) is no task of its own: it is step 5 of the clip plan
  (2026-11-06, updated 2026-11-12): `TAudioClip::process()` gets what it
  needs passed in (the buses, through the `TProcessContext`) instead of
  reaching them through `m_track`. Goal: `m_track` out of the audio path,
  which removes the `m_track` race and the track dependency in the hot
  path. The "audible flag" of the original plan is no longer needed: mute
  is the node's gain ramp. Also in step 5 (Remon, 2026-11-13): silence
  clips and clips with an invalid or inactive source out of `process()`
  itself; they are not playable, so not in the track's clip schedule.
  A design note for step 5 (Remon, 2026-11-14): at most one jump from a
  step to its state. Example: the fades (T146). Today a playing clip goes
  clip -> fades snapshot -> vector -> fade object -> curve -> nodes every
  cycle, four jumps to find that the cycle is in no fade; with the fade
  ranges in the clip's ProcessView the clip decides it from its own view,
  and a fade's state is reached only when there is something to do.
  A design note for step 5 (Remon, 2026-11-15): `TAudioRecorder::process()`
  passes its bus through the context
  (`context.set_ringbuffer_write_bus(m_inputBus)`), and the context keeps
  it for the steps after. With the unified signatures:
  `ringbuffer_write(context, bus)`.
  Also for step 5 (Remon, 2026-11-15, recording review point 6): a clip
  whose source cannot be read is in the clip schedule today; its
  `process()` stops at once (`m_isReadSourceValid`), so that reader, which
  is in no scheduler, is never read. But the schedule's rebuild calls
  `set_active(true)` on it: a source that cannot be read is called active.
  That ends when invalid sources leave `is_playable()` (the note of
  2026-11-13 above).
  A design question for step 5 (Remon, 2026-11-14), for its design session:
  with one process signature for every step, how does a step know the bus
  it works on? Step 5 comes after TRecordingSession (T136); until then
  `apply_pan(context, bus)` and `apply_mute_gain(context, bus)` stay as
  they are.
  - The facts. A node's chain works on one of three kinds of bus: the
    sheet's clip render bus (every clip in turn: fade, gain, mute), the
    sheet's render bus (every audio track in turn: its clips mixed, then
    pan, fader, mute, sends), or a bus track's own
    bus (what its sends brought in). `TAudioProcessingNode` is the same
    class for all three owners. Other `AudioBus`es (the device's capture and
    playback buses, the project's software buses) are
    inputs and outputs, not the bus of a chain. Steps write into the context
    during the chain (`add_ringbuffer_read_wait_time()`, the recorder's
    write bus), so a copy of the context loses those writes.
  - a) The bus as an argument at every call:
    `apply_mute_gain(context, context.clip_bus())`. Readable, nothing
    hidden; but not one signature.
  - b) A scope on the one context (`TProcessContext::BusScope`) that sets
    the bus and puts it back at its end; the node reads
    `context.process_bus()`. One signature, no copy; but the bus is state
    some code set before, and a scope at every change of bus.
  - c) The node knows its owner's role from its creation (`TNodeBus::Clip`,
    `TrackMix`, `Own`) and picks the bus from the context. Rejected
    (Remon): the node would know its owners, and the context would carry
    the sheet's buses only to make that choice.
  - d) The direction (Remon): the graph chooses the bus. The builder binds
    each step to its bus: a step is `{TProcessCallBack, AudioBus*}`, and the
    node gets the bus as an argument (`apply_pan(context, bus)`). The node
    knows no owners; the context stays time and cycle; a bus track that
    recreates its bus is a structural change, so a new graph, no
    `TRealTimeValue` for the bus.
  The signatures on the audio path that are not yet
  `int process(TProcessContext&)` (2026-11-14), for the same session:
  - `TFadeCurve::process(context, clipStart, clipEnd)`: a fade becomes a
    step in the clip's chain (T146: the fade ranges in the ProcessView);
  - `TCurve::process(bus, start, end, nframes, channels, makeupgain)` and
    `GainEnvelope::process(bus, nframes)`, `process_gain(bus, start, end,
    nframes, channels)`: the fader and its curve (T43);
  - `TAudioPlugin::process(bus, nframes)` (virtual) and
    `TAudioPluginChain::process_pre_fader(bus, nframes)`,
    `process_post_fader(bus, nframes)`;
  - `TTrack::process_pre_sends(nframes)`, `process_post_sends(nframes)`;
  - `TAudioProcessingNode::apply_pan(context, bus)`,
    `apply_mute_gain(context, bus)`;
  - the project's meters, `SpectralMeter::process(bus, nframes)` and
    `CorrelationMeter::process(bus, nframes)`.
  Also for that session (Remon, 2026-11-18): `TCurve::process()` takes its
  curve buffer through `m_session->get_curve_buffer()` (`TCurve.cpp:161`):
  a hidden dependency on the session in the audio thread.
  `TFadeCurve::process()` takes the same buffer from the `TProcessContext`.
  The fader's signature changes in this session anyway: give it the
  context (or the buffer) the same way.
  Already `int process(TProcessContext&)`: `TProject`, `TSheet`,
  `TAudioTrack`, `TBusTrack`, `TAudioClip`, `TAudioRecorder`.
- **T140 Headless tests of the real `TAudioTrack` and `TAudioClip`**
  (Remon, 2026-11-11; milestone *core headless*). From the track
  process-callback PoC (`doc/design/track-process-callbacks.md`): two tests
  that need the real classes. For the PoC a test with stand-ins was green
  (a template of the callback build, then moved back into `TAudioTrack`,
  Remon 2026-11-11). Not covered by an automated test now: the two-clip
  case of `tests/dsp/test_gain_ramp.cpp` tests `TGainRamp` alone, and
  `build_process_callbacks()` and `TAudioProcessingNode::apply_mute_gain()`
  have only the manual runtime check (Fable 2026-11-11, finding 2; Remon
  2026-11-12: the tests come when the core objects are headless testable):
  - a track with two clips and a recorder: which process callbacks
    `TAudioTrack::build_process_callbacks()` publishes before, during and
    after a recording, and that mute and solo do not change them;
  - two clips on one track, one muted: `TAudioClip::process()` ramps only
    its own contribution, the other clip is not affected.
  Blocked by (line numbers of audio-recorder b29ed7d2, 2026-11-16):
  - Linking: no test can link `traversocore` yet (T108).
  - The singletons the classes reach (15 uses):
    - `TTrack.cpp`: `pm()` at `:65`, `:239`, `:240`, `:516`, `:607`, `:668`
      (the project, its capture buses, `track_property_changed()`);
    - `TAudioTrack.cpp`: `resources_manager()` at `:145`;
      `tInformUser()` at `:148`, `:193`, `:248`;
    - `TAudioClip.cpp`: `config()` at `:64`, `:75` (in the constructor, so
      always: lock by default, the `configChanged` connect) and `:110`
      (SyncDuringDrag); `resources_manager()` at `:241`, `:242` (the split).
  - What a clip reaches through its track (`get_sheet()`, 25 uses in
    `TAudioClip.cpp`): the DiskIO (`attach_to_sheet()` `:693`, the
    destructor `:102`), the snap list (`:389`), the peak build (`:611`),
    the history stack and the plugin chain (`attach_to_sheet()`), and the
    project: `objects().make` in `create_copy()` (`:571`),
    `is_clip_in_use()` when saved (`:204`), `project_rate()` and
    `audio_device()` for a clip without a source (`:748`, `:734`).
  - A clip's `process()` needs a read source with its ring buffer, and the
    track's constructor a `TSheet` (session, project, render bus).
  Not a blocker: `TAudioRecorder` in the clip. It links in a test already
  (`tests/recording/test_audio_recorder.cpp`), with the writer and its
  stubs for the project export. Whether the clip keeps the recorder pointer
  or only a flag is decided when this task is done (Remon, 2026-11-16: a
  flag is enough for `is_playable()`; the growing length still comes from
  the recorder).
  - When a `TSheet` can be made headless (Remon, 2026-11-14): turn the
    runtime tests of T136 into ctests: two play presses in one cycle give
    one take and keep record mode (night-run finding b1), and removing a
    track during a take is refused (T163).
  - When this is done (Remon, 2026-11-14): the session's services struct
    and `TAudioTake`'s clip creator (T136) are seams for headless tests,
    because `TResourcesManager` and `TAudioClip` cannot be made headless
    yet; replace the functions that only stand in for those objects with
    the objects themselves.
  Overlap: the singleton note under T107, T136.
- **T142 `TBusTrack`: mute through the node's ramp** (Remon, 2026-11-11,
  from the mute gain ramp of `track-steps-poc`). **Done on
  `night/mute-ramp` (2026-11-11):** the whole early return goes (mute and
  gain 0, Remon's answer 4a); `apply_mute()` after the post-fader plugins;
  the masters are bus tracks and ramp too. Remove the early return of
  `TBusTrack::process()` with the plain bool read in the audio thread
  (`TBusTrack.cpp:106`: muted or gain 0 returns at once, a click and a
  read of GUI state), and call `TAudioProcessingNode::apply_mute()` at the
  bus track's mute point instead, as `TAudioTrack` does after its
  post-fader plugins. The node already keeps the target and the ramp
  (`doc/design/track-process-callbacks.md`).
- **T138 (done 2026-11-14 on `recording-session` with `TRtTransaction::after_applied()`; replaced 2026-11-15 by Remon's event form, then the same day by one transaction: the take is deleted in `finish_take()`, its recorder let go of by the batch that detached it; replaced 2026-11-15 by Remon's event form: an event posted after the transaction closed, its worker callback emits a signal, `TRecordingSession::takesDetached()`/`takesReleased()`; test `rt_event_order`, `realtime-audio-path.md` 2.3) A finished recorder's delete does not depend on an open
  transaction** (Remon, 2026-11-11; Fable review of `audio-recorder`,
  2026-11-09; proposed medium). `TSheet::finish_take()` lets go of the
  recorder in a transaction (the clip's `take_file_written()`; the track's
  detach came before in `stop_takes_at_transport_stop()` or `split_takes()`)
  and then posts an empty task whose callback calls `deleteLater()`
  (`doc/design/audio-recorder.md`, section 5). That order holds only when
  no transaction is open: a transaction opened inside another one is posted
  when the outermost one ends, after the empty task, and the audio thread
  would call a deleted recorder (`TAudioTrack::process()`). No path does
  that today (the three are queued slots). An assert
  (`!TRtTransaction::is_open()`, as `TAudioDevice::remove_client()`) only
  detects it; Remon wants it solved (2026-11-11). Direction to investigate:
  the transaction itself carries what comes after it is applied, so the
  delete cannot come before what lets go of the recorder; what exists
  already (the queue's GUI callback, `TRtSnapshot`'s retired snapshots,
  the retired lists of `TResourcesManager`). Overlap: T131 (freeing), T136
  (the session as its own class).
- **T136 The recording session as its own domain, fewer dependencies in
  `TSheet`, `TAudioTrack` and `TAudioClip`** (Remon, 2026-11-09, after
  `audio-recorder`; investigate first, then ask). `audio-recorder` moved the
  recording code out of `TAudioClip` into `TAudioRecorder` and into `TSheet`
  (decision 4 of `doc/design/audio-recorder.md`: the session stays in
  `TSheet` on that branch). `TSheet` grew by about 140 code lines
  (`RunningTake`, `start_takes()`, `start_take()`, `detach_takes()`,
  `finish_take_files()`, `stop_takes_at_transport_stop()`, `split_takes()`,
  `finish_take()`, `close_running_takes()`) and by includes (`TSheet.cpp` 45
  to 48: `TAudioRecorder.h`, `TPeakStream.h`, `TRealTimeTransaction.h`;
  `TSheet.h` 10 to 11). The aim is fewer dependencies in each class, not
  more.
  Work order: `doc/design/recording-session-work-order.md` (2026-11-14),
  Fable reviews it before any code.
  - Already decided or written down, so not a new direction:
    `TRecordingSession` as a class of its own, a permanent member of the
    sheet (composition) with two verbs, `start_takes()` and `end_takes()`
    (`doc/design/diskio-app-wide.md`, "Later", decided 2026-10-21);
    decision 4 of `audio-recorder.md`; step 3 of
    `take-recorder-concept.md` (on master, not committed yet). The overview
    row "Recording session (`TRecordingSession`) | done" above means the
    session's behaviour (`recording-session.md`), not the class.
  - Overlap: the singleton note under T107 (`config()` and
    `resources_manager()` go with the recording to `TRecordingSession`);
    T107 (the question "does this clip record", today
    `TAudioClip::recorder()`); T130 (what `prepare_recording()` counts);
    T131 (freeing); T134 (the transport the session reacts to:
    `transportStopped`, `seek_finished()` calls `split_takes()`).
  - To investigate and to bring to Remon with options, advice and
    consequence: per class (`TSheet`, `TAudioTrack`, `TAudioClip`, the
    view) what it includes and calls for recording today and what would
    remain with a `TRecordingSession` member; which pieces of
    `TSheet::start_take()` belong to the track (next to
    `TAudioTrack::new_take()`, as master's `TAudioTrack::init_recording()`)
    and which to the session; whether `RunningTake::track` can go
    (`clip->get_track()`); what the session needs of the sheet (DiskIO,
    resources manager, undo stack, project save, transport signals) and
    how it gets it without the sheet's header; the library boundary
    (`TRecordingSession` in core).
  - Measure before and after: includes per file, the code lines per
    class.
  - Question for the session (Remon, 2026-11-11, from the track
    process-callback PoC): a take's recorder gets its track's input bus
    when it is made, so an input change during a take does not reach that
    take (`doc/design/track-process-callbacks.md`). Does the session follow
    an input change (end the take, start a new one), or does it stay so?
  - Question for the session (Remon, 2026-11-11, step 5 question 6): what
    disarming a track during a take means (punch-out, or ignored until the
    stop). Today the recorder runs while it is attached, armed or not; mute
    does not affect it (`doc/decisions.md`, the fix of 2026-11-11).
    Edge case (Fable 2026-11-12, finding 1): a take that cannot start.
    Check first, then create: whether the folder is writable and the
    input has channels is checked before a clip exists, and a failure is
    reported (CLAUDE.md), so nothing has to be cleaned up. Today
    `TSheet::start_recording()` makes the clip first and destroys it
    inside the open transaction when `start_take()` fails; since
    2026-11-13 the clip's publishables withdraw themselves from it
    (`~TRealTimePublishable()`), so that is safe, but not the design.
    When this is done, the withdrawal goes (Remon, 2026-11-14):
    `~TRealTimePublishable()` calling `TRealTimeTransaction::withdraw()`, and the test
    `tests/audioruntime/test_realtime_transaction.cpp`. It exists only for this
    one path (`destroy_clip()` from `start_recording()` is its only
    caller); it is a stop-gap, not a mechanism to build on. After its
    removal a publishable destroyed in an open transaction is a
    precondition failure: an assert in the commit, not a silent
    use-after-free.
- **Note for `TClip`** (Remon, 2026-11-06; `TClip` is planned in his
  brainstorm "Traverso begrippen voor tools, edits en de virtuele cursor",
  § Klassen en ids: `TTimeLineEntity` → `TSplitableTimeLineEntity` → a thin
  `TClip` (id, position, length, track) → `TAudioClip`, later video and text;
  `ClipTag::Object = TClip` with a `static_assert` that it is splitable; order:
  ids, the composition (done), `TClip`, then `TSplitEdit`).
  **Done on branch `tclip` (2026-11-07):** `TClip : TContextItem,
  TSplitableTimeLineEntity` with `Q_OBJECT`, the id once as `ClipId`,
  `ClipTag::Object = TClip` with the `static_assert`, the `virtual` base
  dropped. Before it, `m_sheet` and `m_length` left `TAudioClip`. Not in it, by
  Remon's decisions: the track (with `TSplitEdit`, which also brings the typed
  split result and removes the casts below), `get_length()`. Later, with the
  controllers (branch 3) and T106: `TContextItem` out of `TClip`; nearly all
  of it is interaction state (active context, related item, history stack).
  `TSplitableTimeLineEntity` inherits `TTimeLineEntity` virtually, but there
  is no diamond, also not with `TClip` in the chain. The virtual base makes
  casts down possible only with `dynamic_cast`: five in
  `TSplitEntityController.cpp`, two in `TSheet.cpp:1348-1351` whose result goes
  into a list unchecked. Dropping the `virtual` alone does not remove them: it
  only allows `static_cast`, which checks nothing. They go when the type is
  not lost on the way: `pool.find(ClipId)` gives a `TClip*`, the split is a
  virtual function on `TClip`, its result holds `TClip*`s instead of
  `QList<TTimeLineEntity*>`. `TClip` sets the chain up again: drop the
  `virtual` there.
  Also look again at `TAudioClipFactory` there (2026-10-14, 5c4107b8): its own
  work is placing a clip (sheet, track, location, length); making, registering
  and its source are the resources manager's, through the global
  `resources_manager()` (the current project, not the track's). Making a clip
  is likely an edit's job then (an import edit on ids); fold it into that or
  into the resources manager, and the name next to `TObjectFactory` goes
  (Remon: not now).
  The id (Remon, 2026-11-07): `TClip` keeps it once, as `ClipId`, like
  `TTrack` its `TrackId`; `TAudioClip` only names its `IdTag`. For when a
  user needs the exact id (not before): a plain
  `AudioClipId TAudioClip::audio_clip_id() const` that narrows the id of
  `TClip` with a `Q_ASSERT` (the factory always makes a `TAudioClip` under the
  audio subtype), on a small explicit narrowing in `TObjectId`:
  `std::optional<TObjectId<Narrow>> as<Narrow>() const`. No virtual, no second
  copy of the id.
- **Note for branch 3** (Remon, 2026-11-06): every shortcut function's
  invoker is built in `TShortCutManager::add_invoked_function<T>()`, which
  turns what the function returns into the dispatcher's `TCommand*` at
  compile time (`void` to nullptr, `TCommand*` as it is). If, while building
  the controllers, another return form (a result with a reason, a
  controller's undo step) makes the architecture simpler, it is one more
  `if constexpr` branch there; keymaps and dispatcher stay as they are.
- **T168 Undo can fail** (Remon, 2026-11-15; for the controllers, branch 3).
  `TCommand::undo()` ignores `undo_action()`'s result today
  (`TCommand.h:65`), and `TMainWindow::undo()` moves the stack on anyway,
  so a failed undo leaves the stack wrong. The controllers must give undo
  an outcome, and a refused undo keeps the stack where it was. Until then
  there is no undo or redo while a take records or finishes
  (`TProject::undo_refused()`, T136 step 4): the one refusal that exists
  happens before the stack.
- **Note for branch 3** (Remon, 2026-11-15, the timeline contract work
  order): the snap exclusion. `TLocation`'s snappable flag is drag state
  ("leave me out of snapping while I am dragged"), read only by the snap
  list (`TSnapList::update_snaplist_algorithm()`). It is set through the
  temporary `TAudioClip::set_snappable()` (and
  `TClipPosition::set_snappable()` under it) and `TTimeLineMarker::set_snappable()` by `MoveEdge` and
  `MoveMarker`, and by `TAudioClip::set_as_moving()` for a dragged clip or
  group. In branch 3 the drag action tells the snap list what is dragged:
  then the flag, those setters and `TAudioClipGroup` go. The work cursor's
  snap (`TSession::m_workSnap`, a `TLocation` of its own) uses the same
  flag and needs its own answer then. Also then (Remon, 2026-11-15, moved
  from step 7 of the timeline contract): the snap list gets its entities
  passed in instead of fetching them itself
  (`qobject_cast<TSheet*>(m_session)`, then
  `get_all_active_timeline_entities()`), and the snap range instead of
  reading `config()`, so it can be tested headless with the index's fakes.
  The proposal of 2026-11-15: `TSession::get_snap_list()` rebuilds a dirty
  list with the sheet's entities, since every caller goes through it.
- **T170 Keyboard browsing between items, per domain** (branch 3; written
  2026-11-15 for Remon's note, the rewrite itself was planned without a
  number: `doc/design/input-and-viewport-flow.md` §5, the Navigation role;
  `input-controllers.md` §3.4 on its branch). `TSheetView::browse_to_*`
  was a quick prototype and is no reference for the design (Remon,
  2026-10-14); it stays as it is until this task. Note for it (Remon,
  2026-11-15): use the index's `after(entity)` / `before(entity)` for the
  next and previous clip: the time search from the clip's start
  (`get_clip_after(start)`, `get_clip_before(start)`,
  `TSheetView.cpp:1280`, `:1337`) skips a clip with an equal start.
- **T86 A fragmented MP4 cut before the open** (low; Fable, 2026-11-01): it reads as
  a shorter healthy file, no error: the file has no length of its own. Document the
  limit or find one.
- **T76 Decoder leftovers** (low; Remon, 2026-10-31): FAAD's `m_openFailure`, set
  deep in its parsers where its functions could return the reason, and the opener
  every decoder carries while only WavPack's correction file needs it.

From the platform header (`src/support/TPlatform.h`, 2026-10-30):
- **T72 *BSD: allow it or not** (low; Remon, 2026-10-30). `TPlatform.h` stops the
  build unless `Q_OS_LINUX`, `Q_OS_MACOS` or `Q_OS_WIN` is defined, so FreeBSD,
  OpenBSD and NetBSD are a build error now. Qt gives them `Q_OS_FREEBSD` and
  so on plus `Q_OS_UNIX`, not `Q_OS_LINUX`. Not checked: whether Traverso ever
  built or worked there.
  - **To decide**: keep the three platforms, or test
    `!Q_OS_UNIX && !Q_OS_WIN` (macOS is `Q_OS_UNIX` too), which still catches
    a missing platform detection.
  - **If allowed**: the `Q_OS_LINUX` branches fall away there without a word
    (`TAudioDeviceThread.cpp`, `TProject.cpp`, `Main.cpp`, among others), and
    ALSA does not belong there; none of it can be built on this machine.
- **T179 The shutdown race of `message_order` under TSan** (Remon,
  2026-11-19; rank: Remon to place). The test's `Receiver` is destroyed at
  the end of `main()` (`tests/audioruntime/test_message_order.cpp`) while
  the messenger's worker is still inside the activate of
  `Receiver::applied()` (from `TRealTimeMessenger::run_after_applied()`):
  TSan reports two data races in `QObject::~QObject()` against
  `QObjectPrivate::ConnectionData::cleanOrphanedConnections()`. All
  event-order checks pass; it is the order of the test's own shutdown, not
  the code it tests.
  - Seen: 2026-11-16 (night run on `recording-session` with Qt built with
    TSan, 5 of 5 when run alone); again the night of 2026-11-19 on
    `poc/atomic-add` (7c8fe037), in the full ctest and when rerun alone.
    Output:
    `~/Development/Traverso/builds/poc-atomic-add-tsan.night-2026-11-19.ctest.FAILED-keep.log`.
  - Proposal: the test lets the messenger's worker go before the
    `Receiver` is destroyed.
  - Remon 2026-11-19 (choice A): repair the test; the worker stops before
    the receiver goes (`tsmp().stop()` before the end of `main()`). Check:
    20 runs under the Qt built with TSan, green. Also night run 2026-11-19 on
    `audio-recorder` with that Qt: 20 of 20 red, and 10 of 10 without
    suppressions.
  - Note, no code (not seen): `TJackDriver` emits `pcpairRemoved()` the same
    way, from the worker's after-real-time closure (`TJackDriver.cpp:194`,
    `:205`). The driver lives until the audio device stops, so the window
    is only at shutdown.
- **T180 The messenger's worker becomes `TRealTimeMessenger::Worker`**
  (Remon, 2026-11-19, the rename of the real-time names; in phase A of the
  atomic add rebuild; rank: Remon to place).
  - Today it is a class of its own, `TRealTimeMessengerWorker`
    (`src/audioruntime/TRealTimeMessenger.h`). Nobody outside the messenger
    uses it.
  - Why not in the rename: nesting it moves its declaration into the
    messenger, more than a rename.
  - Phase A nests it (nested and private), when the messenger gets its io
    routes anyway.
- **T181 `TRealTimeCallBack` is renamed for what it is, with the process
  callbacks** (Remon, 2026-11-18, the rename of the real-time names; rank:
  Remon to place).
  - It keeps its name in this rename (the work order). The naming rule
    gives `TRealTime...` only to a type that carries state between
    threads, so it gets a name for what it is.
  - It already has its own header (`src/audioruntime/TRealTimeCallBack.h`,
    included by `TAudioDevice.h`).
  - When the process callbacks move into that header, it gets the name of
    what it is.
- **T182 (high): `TJackDriver` grows its port lists on the audio thread**
  (Remon, 2026-11-20; found next to the clazy range-loop check on
  `cleanup/key-value-loops`; rank: Remon to place).
  - `add_channel()` posts `private_add_port_channel_pair()` to the audio
    thread while the driver runs (`TJackDriver.cpp:155`). That function is
    `T_REALTIME_SAFE`, but it calls `m_inputs.append()` /
    `m_outputs.append()` (`:166`, `:169`): when the list is full, that is
    an allocation on the audio thread.
  - Clang says so too: `-Wfunction-effects` warns on `append` (`:166`,
    `:169`) and `removeAll` (`:176`, `:179`) in a nonblocking function.
  - Fix with the audio device refactor; every crossing between threads
    goes through the messenger (`TRealTimeMessenger`), no local fix.
- **T183: `TJackDriver::remove_channel()` reads the port lists the audio
  thread changes** (Remon, 2026-11-20; found next to the clazy range-loop
  check on `cleanup/key-value-loops`; rank: Remon to place).
  - `remove_channel()` runs on the GUI thread
    (`TProject::remove_software_audio_bus()`, `TProject.cpp:974` →
    `TAudioDevice::remove_jack_channel()`). It walks `m_outputs` and
    `m_inputs` (`TJackDriver.cpp:187`, `:201`) to find the pair, then posts
    `private_remove_port_channel_pair()` to the audio thread.
  - An earlier posted add or remove can run on the audio thread while the
    GUI walks the same list: `append()` / `removeAll()` against a read on
    another thread, a data race.
  - Fix with the audio device refactor; every crossing between threads
    goes through the messenger (`TRealTimeMessenger`), no local fix.
- **T184: `TJackDriver::_bufsize_callback()` changes the device and emits
  a Qt signal from a JACK thread** (Remon, 2026-11-20; found next to the
  clazy range-loop check on `cleanup/key-value-loops`; rank: Remon to
  place).
  - The callback (`TJackDriver.cpp:372`, set at `:223`) calls
    `TAudioDevice::set_buffer_size()`, which writes `m_bufferSize` and
    resizes every `AudioChannel`, then emits `driverParamsChanged()`.
  - Which thread calls it: libjack's notification thread, a separate
    non-real-time thread of the JACK client, not the GUI thread and not the
    process thread. Source: the API documentation of
    `jack_set_buffer_size_callback()` in `/usr/include/jack/jack.h` (JACK2
    1.9.22, the libjack installed here; PipeWire's libjack is not on the
    library path, so `pw-jack` is not in use). Not checked at run time:
    whether libjack also calls it once from the thread that calls
    `jack_activate()`.
  - So the device and its channels change on a thread that is neither the
    GUI thread nor the audio thread, while both use them; the signal is
    queued only if its receivers live on another thread.
  - Fix with the audio device refactor; every crossing between threads
    goes through the messenger (`TRealTimeMessenger`), no local fix.
  - **Still open after step 11 (Remon, 2026-11-29):** step 11 removes io's
    old stream half, but not this route. The JACK notification thread also
    writes `TIOScheduler::m_outputRate` and `m_bufferSize` through
    `driverParamsChanged()` and its `Qt::DirectConnection`
    (`TProject.cpp:143`, emitted at `TJackDriver.cpp:387`): a second writer
    (`doc/design/atomics-inventory.md`). This task stays open for the parts
    that remain once the stream half is gone.
- **T185 The test `shortcut_parity` fails now and then under TSan, without
  output** (Remon, 2026-11-20: a test that fails now and then becomes a
  task; rank: Remon to place).
  - What it tests: `tests/shortcut-parity/check.sh` starts the whole app
    headless (`--dump-shortcut-table`) and compares its key table with the
    legacy one.
  - Why there is no output: the script runs the app with `> /dev/null 2>&1`
    under `set -e`. When the app exits with an error (66 is TSan's exit code
    after a report), the script stops on that line and the report is gone.
  - Seen: the night of 2026-11-19 on `poc/atomic-add` (7c8fe037, TSan build
    against the Qt built with TSan, with `tests/tsan.supp`), once in the
    full `ctest -j2`, with no output at all; passed alone. Log:
    `~/Development/Traverso/builds/poc-atomic-add-tsan.night-2026-11-19.ctest.FAILED-keep.log`.
    The night of 2026-11-20 on `audio-recorder` b7b1b6bd (that Qt, without
    `tests/tsan.supp`), once with exit 66 in the run of all tests, 2 at a
    time. Reruns all passed: 63 without the file (23 alone, 40 two at a
    time, the app itself with TSan's `log_path`: no report written) and 4
    with it.
  - Not seen: `audio-recorder` 52e9d755, the night of 2026-11-20 (that Qt,
    with `tests/tsan.supp`): the full `ctest -j2` and 5 of 5 alone passed.
  - Seen again: 2026-11-21 14:36 on `rebuild/phase-a` 85f70988 with the
    uncommitted step 9 (that Qt, with `tests/tsan.supp`), once in the full
    `ctest -j2`, with no output; passed alone. Log:
    `~/Development/Traverso/builds/rebuild-phase-a-step9-tsan.2026-11-21.ctest.log`.
  - Proposal: first keep the app's output (into the script's temp
    directory, printed when the app fails), so the next failure shows the
    report; then fix what it shows.
- **T186 The test `recording_session`: its empty take depends on timing**
  (done 2026-11-20 on `audio-recorder`: the test holds the audio thread
  between two cycles and tests both paths; Remon, 2026-11-20: a test that
  fails now and then becomes a task).
  - What it tests: a take started and stopped at once reaches
    `finish_take()` with 0 frames, as after a JACK relocate right after the
    start (`test_recording_session.cpp`, the check "empty: the writer
    wrote 0 frames").
  - Why it fails now and then: `start()` and `end_takes()` each publish
    their own transaction (`TRecordingSession.cpp:40`, `:113`), so the
    audio thread gets two messages. The test's audio side is the Dummy
    driver, with cycles on its own thread. When a cycle starts between the
    two messages, it applies the start, the recorder captures one buffer,
    and the file holds those frames.
  - Seen: once in 81 runs, the night of 2026-11-20 on `audio-recorder`
    b7b1b6bd (TSan build against the Qt built with TSan, two tests at a
    time). In the same run "every file holds every frame its recorder
    captured" passed: the take was not empty, and its frames were written.
  - Remon, 2026-11-20 (choice 2 A): first see whether the test can drive
    the audio thread's cycles itself, and then test both paths without
    timing: start, no cycle, stop gives 0 frames; start, one cycle, stop
    gives one buffer. If that is not possible: start and stop in one outer
    transaction, after checking that the session accepts that and ends with
    an empty take as after a JACK relocate.
  - Built: the test cannot run a cycle itself (`TAudioDevice::run_cycle()`
    is private). It holds the Dummy driver's audio thread at the end of its
    own process callback and lets one cycle through at a time (`CycleGate`,
    `test_recording_session.cpp`). Both paths are checked: "empty: the
    writer wrote 0 frames" and "one cycle: the writer wrote one buffer".
- **T196 The test `shortcut_parity` fails under ASan: the application leaks
  at exit** (low; Remon, 2026-11-21). The application that check.sh runs
  (`--dump-shortcut-table`) leaks 992 bytes in 5 allocations: the
  TraversoCommands plugin object, made in `TConfig::load_configuration()`
  (`TraversoCommands.cpp:74`), and its `QHash<TActionId, int>`, never
  deleted. LeakSanitizer's exit code stops check.sh, which sends the app's
  output to /dev/null (T185), so ctest shows nothing.
  - Seen: under ASan on 2026-11-15 and 2026-11-16 (rs-asan, night-rs-asan,
    night-slim-asan) and the night of 2026-11-21 on `rebuild/phase-a`
    8ca4b6ab. The leak report, from one run by hand:
    `~/Development/Traverso/builds/rebuild-phase-a-asan.shortcut-parity.manual-2026-11-21.log`.
  - No list of known failures in the night run: a new leak in this test
    must still show.
- **T197 The test `derived_ids` fails under ASan: it does not free the
  QObjects it makes** (low; Remon, 2026-11-21). 7432 bytes in 90
  allocations, the objects made with `TObjectFactory::make_derived()`
  (`test_derived_ids.cpp:157`) and their connection data.
  - Seen: under ASan on 2026-11-15 and 2026-11-16 and the night of
    2026-11-21 on `rebuild/phase-a` 8ca4b6ab. Log:
    `~/Development/Traverso/builds/saved-night-2026-11-21/rebuild-phase-a-asan.night-2026-11-21.ctest.log`.
  - No list of known failures in the night run: a new leak in this test
    must still show.
- **T198 A post after the audio device's last shutdown is not caught at the
  poster** (low; Remon, 2026-11-21, from rebuild phase A step 7b). Since 7b
  nothing is left unapplied at the messenger's stop: `~Traverso()` waits
  until the audio thread applied everything, and `stop()` asserts
  `messages_not_applied() == 0`. A post after `audiodevice().shutdown()`
  trips that assert at the stop, not where it was posted.
  - The obstacle: `shutdown()` is also the first step of every driver
    switch (`set_parameters()`) and of `~TAudioDevice()`, and a post during
    a switch is legitimate (the next driver applies it).
  - Proposal: `shutdown()` keeps only the last stop and marks it; the
    current body becomes a private stop that `set_parameters()` and
    `~TAudioDevice()` call. The messenger holds the mark, and
    `post_rt_task()` asserts on it, so every poster is caught (`commit()`,
    `TSheet.cpp:902`, the JACK driver). Test: a post after the last
    `shutdown()` asserts.
- **T199 Stall detection on the growing io queues** (low; Remon,
  2026-11-22: not now, with the headroom indicator). Since every io request
  and reply goes through the messenger, the growing queues can be watched
  in one place. Per round of the delivery thread, per growing queue (the
  requests to io, the replies from io, the scheduler's inbox): the fill
  rising while its consumer stands still means the consumer stalled (io on
  a hung NAS); the fill rising while the consumer advances slower than the
  posts means a producer floods it (a runaway add, a programming error).
  Log a warning and feed the disk indicator; no intervention. What to do
  with the outcome, how to tell the user and how to show it come later.
  - **What exists:** each growing queue counts its posts (`posted()`,
    `TThreadQueue.h:188`) and has its fill (`size_approx()`, `:170`); what
    the consumer took is posts minus fill, so no second counter is needed.
    `high_water()` and the grown capacity are logged only at the stop, in a
    debug build (`TRealTimeMessenger::log_measurement()`,
    `TRealTimeMessenger.cpp:112`). The delivery round runs on every post
    and at least every 50 ms (`:382`): a check there detects that an event
    did not come, which CLAUDE.md allows. The disk indicator samples the
    scheduler's meters with a display timer
    (`SystemResources::update_status()`, `InfoWidgets.cpp:162`).
  - **What it cannot see yet:**
    - Two of the three queues have the delivery thread itself as their
      consumer (`requests_to_io()`, `replies_from_io()`): it cannot see its
      own stall, only a producer that floods.
    - The scheduler's inbox is the queue where a stall means something.
      The messenger knows no scheduler, but holds the inbox's address while
      it delivers (`TIOAddressedRequest::destination`). Open: who measures
      the inbox, the messenger in its round or the scheduler itself.
    - A hung NAS does not grow the inbox: the scheduler thread never waits
      for io, a hung step blocks one worker. The step load counts finished
      steps only (`get_step_load()`, `TIOScheduler.h:301`), so it drops to
      zero, and `lowest_buffer_fill()` reports 100 when no step reported
      (`:305`): the disk indicator shows full buffers. Catching it needs a
      new measure, a step in flight too long; the scheduler knows which
      steps are in flight, not since when.
  - Look at it during rebuild phase B when a change touches the io queues
    or the meters, and update this task (Remon, 2026-11-22).
- **T200 A clip of length 0 in a saved project: an assert at the close**
  (low; Remon, 2026-11-22: a corner case, not part of rebuild phase B; it
  belongs with T131). Not reproduced: no ctest can make the real clip,
  resources and project yet (T108, T140), and by hand it cannot be made.
  - Where it comes from: a take that gets no frames, stopped within the
    latency compensation (the writer drops the first frames,
    `TAudioRecorder.cpp:54`) or started and stopped in one cycle. It stays
    in its track with length 0, in the recording's undo step
    (`TRecordingSession.cpp:244-246`, Remon 2026-11-16), and is saved so.
  - What follows: at load `get_clip()` gives the clip its reader
    (`TAudioTrack.cpp:145`, `TResourcesManager.cpp:296`), then the load
    skips it with no track (`TAudioTrack.cpp:155`). At the project's close
    `~TAudioClip` asserts `m_track` and calls `get_sheet()` through it
    (`TAudioClip.cpp:100-102`): an assert in a debug build, a null
    dereference in a release build.
  - With phase B the load goes through the mutation route: the skipped clip
    gets no io, but keeps the reader from `get_clip()`.
  - Proposal, with T131: no reader for a clip the load does not place, or
    no take of length 0 kept in the project.
- **T201 Peak builds' results through the messenger?** (low; Remon,
  2026-11-22: its own task, after rebuild phase B, which weighs the pros and
  cons first). A peak build's request reaches io through the messenger
  (`add_idle_task()`, a direct request); its result comes back through
  `QPromise`/`QFuture` (`TPeakBuildJob`, `TPeakBuildService.cpp`), a Qt
  crossing between threads outside the messenger's routes, named as an
  exception in the messenger's contract.
  - For: one boundary with Qt (principle 4: every crossing through the
    messenger); `wait_until_delivered()` covers results still under way at
    the end (today `TPeakBuildJob` has its own path for "DiskIO went
    before the build ended"); the reply counts, the post-to-take
    measurement and T199 see peak builds; an answer to an owner that went
    is dropped by its `QPointer`, as every io answer.
  - Against, or the work: a `QFuture` does more than one answer to one
    owner. One job can have several waiters (a waveform that asks later
    joins the running job, `m_jobs` in `TPeakBuildService`), it reports
    progress (0 to 100) and it can be cancelled. Through the messenger:
    progress as a latest value the GUI reads, the waiters as a list at the
    service, a cancel as a request. It touches `TPeakBuildService` and
    `TWaveform`.
  - Urgent when the end shows a problem (a peak result after a close) or
    T199 needs to see peak builds.
- **T202 "hop" and "Hoppy" leave the code and the docs** (Remon,
  2026-11-22: after rebuild phase B, so it does not run through the clip
  steps; a mechanical rename, no behaviour change). "Hop" belongs to the
  kangaroo, not to the post office the messenger is now.
  - The words: one step after the audio thread applied a transaction is a
    **forward** (the delivery thread forwards it to its one destination);
    the whole way a transaction travels is its **route**. "Hoppy" leaves
    code and docs; it may stay as a nickname in conversation only.
  - The class comment of `TRealTimeMessenger`: "The postman between
    threads. Hoppy is the route a transaction takes with it." becomes "The
    post office between threads: it carries each transaction along its
    route."
  - Scope (about 110 places today, in 24 files): comments, docs and names
    that say hop or Hoppy. Code: `TRealTimeTransaction.h/.cpp` (the member
    `AfterApplied` and its comments, "hops of after_applied()"),
    `TIOTransaction.h/.cpp`, `TIOScheduler.h/.cpp`, `TIOMessages.h`,
    `TRealTimeMessenger.h/.cpp`, `TRealTimeClosure.h`, `Traverso.cpp`, and
    the tests `test_after_applied.cpp`, `test_clip_mutation.cpp`. Docs:
    `doc/design/principles.md` (the real-time vocabulary),
    `realtime-audio-path.md`, `audio-recorder.md`, `transport-state.md`
    ("a GUI hop", a detour through the GUI: to judge), `doc/ahead-of-use.md`,
    `doc/status.md`, the work orders. `doc/decisions.md`: new rows only,
    old rows stay as written.
  - Before the rename: list every place again (file and line; the lines
    move with phase B), then the diff for Remon's akkoord.
- **T203 The N² cases of a clip mutation, measured on the 2000-clip load**
  (low; Remon, 2026-11-22: measure, fix only if it shows).
  - `TClipMutationRoute::answer_clip_mutation()` asks `TClipMutationReply::decide()`
    whether the GUI holds each clip: `TAudioTrack::has_clip()`, a linear
    search of the track's clips (`TTimeLineEntityIndex::contains()`). A load
    is one mutation, so per track it is quadratic in its clips. The others
    of the first question of phase B: `stream_ready()` and
    `waits_for_add()` search every open set, `publish_at_end()` keeps a
    publishable once by `contains()`.
  - Measured with Remon's runtime test on the 2000-clip project, together
    with the time from opening to first play: the load is one set with one
    answer, so nothing plays until every stream of the project is filled.
    If that time is too long, one set per track is the fallback (not now).
- **T204 A take's clip holds a reader while it records** (Remon,
  2026-11-22: belongs to the AudioClip refactor, which takes out of the clip
  what is not its domain: sheet, track, recording, singletons; phase B step
  6 waits for it).
  - Why the clip has it: `giveSource` gives the take's clip its source at
    the start (`TResourcesManager::set_source_for_clip()` ->
    `TAudioClip::set_audio_source()`, which sets the reader and
    `m_readSourceId` together, `TAudioClip.cpp:577-578`). The relation
    clip->source lives only in the clip; the resources manager keeps no
    table of it and reads it back from the clip. A clip without a source is
    not counted, not shown and not saved as a clip of a file, so the take got
    a reader as the carrier of its source id.
  - No audio is read from it while the take records (`process()` does not
    run: `is_playable()` is false). What is read of it then:
    - the channel count, `TAudioClip::get_channel_count()`
      (`TAudioClip.cpp:609`): the view's waveform rows;
    - the bit depth and the rate: both went with step 7a of phase B
      (`get_bitdepth()` had no caller; `AudioClipEditDialog` reads the rate
      of its reader), and the minimum length of an edit is a time (one frame
      at 8 kHz, `placement_limits()`);
    - the source id: `get_state()` (`:209`, a save while recording),
      `TResourcesManager::mark_clip_added()` / `mark_clip_removed()` (the
      count per source, `TResourcesManager.cpp:347`, `:365`), `get_clip()`
      (`:296`), `ResourcesWidget::add_clip()` (`ResourcesWidget.cpp:315`,
      returns without a source: the clip is not shown), `:386`;
    - the file name, `AudioClipEditDialog.cpp:125`;
    - the placement window, `update_read_source_window()` (`:350`);
    - the blocking removal at the close, `~TAudioClip` (`:100`, T131).
  - While it records these belong to the take and its recorder: the
    channels to the input bus, the rate to the device, the file name to
    `recorder->file_name()`, the source id to the take (`m_source`).
  - The direction: the relation clip->source with the resources manager or
    the take; the clip gets its reader once its file is written. Then the
    reader joins io as a forward over the route and the take joins the
    schedule side in io's answer (phase B step 6), with no recording check
    in the sheet. The interims until then: `TSheet::stream_of()` and the
    direct `add_stream()` in `TRecordingSession::finish_take()`.
  - The design that was built and discarded (2026-11-22): a scheduling
    service per end set, `TSheet::schedule_clips()`, a filter of running
    takes in the route; every variant patched the clip that should not hold
    a reader.
- **T205 A take's writer is added direct and ended as a forward** (found
  2026-11-22 with the principle "operations on one object take one route",
  `doc/design/principles.md`).
  - The add of the takes' writers goes direct, at the end of its block in
    `TRecordingSession::start()` (`TRecordingSession.cpp:48`); their end set
    goes as a forward of the stop's transaction (`detach_takes()`). The add
    has no reply the end waits for.
  - The delivery thread takes the forwards before the direct requests in
    each round (`TRealTimeMessenger::release_applied_events()`:
    `deliver_from_audio_thread()`, then `deliver_to_io()`). If it does not
    run between the start and the stop's forward, the end set reaches io
    first: `take_ending()` skips a writer it does not have
    (`TIOScheduler.cpp:422`), the set answers without it, the take never
    finishes, and the add then registers the writer.
  - Unlikely: the post of the add wakes the delivery thread at once, and a
    stop comes at least one cycle later, at the user's pace. By
    construction possible under load.
  - Measured (2026-11-23, `tests/ioscheduler/measure_route_order.cpp`, not
    in ctest): the delivery thread held in an afterApplied while the add
    is posted and the end set's transaction is applied. The add direct: the
    order reversed 10 of 10 runs (the reply names no writer in finished;
    the writer is registered after it and never ends). The add as a
    forward: 0 of 10 (the reply names the writer, it ended and left io).
  - Not the fix: the add as a forward of the start's transaction. It works
    only while the writers' rings are made on the GUI thread; once io gives
    them (the memory pool, T152) a recorder would write a cycle before its
    writer has rings (2026-11-23, discarded).
  - The design (Remon, 2026-11-23): a take starts only when io is ready,
    and the transport starts only when every writer is. In order: the
    request for transport with recording; the takes made and their
    writers to io as one set with `after_io()`; io gives their rings and
    answers; in that answer one transaction puts every recorder in the
    call graph and tells the audio thread it may record; the transport
    starts right after, at the takes' location. The end set's forward can
    only come after that answer: the cause orders add and end.
  - Today (2026-11-23): with JACK as a slave the transport waits in
    `TransportStarting` for `m_readyToRecord` (`TSheet.cpp:817-832`), but
    `prepare_recording()` sets it when `TRecordingSession::start()`
    returns (`TSheet.cpp:1097`): the writers are posted, not answered, and
    the recorders join their tracks in the start's transaction. The other
    drivers go to `TransportRolling` at once: `prepare_recording()` runs and
    the transport rolls right after (`TSheet.cpp:846-850`), waiting for
    nothing. `m_readyToRecord` and `m_prepareRecording` are plain bools
    written on the GUI thread and read on the audio thread (`TSheet.h:249-250`).
  - It belongs with the transport: the transport-state work
    (`doc/design/transport-state.md`), not phase B.
  - To check with the same principle: the blocking `remove_stream()` of
    `~TAudioClip` (T131) and of `TRecordingSession::close()` (T177) against
    forwards still under way at the close.
- **T206 A node's fader gain is a plain float across threads** (found
  2026-11-23 in the list of `TAudioClip::process()`'s reads, phase B step
  7). `GainEnvelope::m_gain` (`GainEnvelope.h:56`) is written by
  `set_gain()` on the GUI thread (`GainEnvelope.cpp:92`) and read on the
  audio thread: `TAudioClip::process()` checks
  `TAudioProcessingNode::get_gain()` against 0 to skip a silent clip. It is
  the node's, used by tracks too, so it stays out of the clip's
  `ProcessView`. Proposal: look at it with the node (as the pan's
  `TRealTimeAtomic`, `TAudioProcessingNode.h:95`).
- **T207 A removal set does not name a stream whose running step was its
  seek** (found 2026-11-23 in the documentation pass, `TIOScheduler.h`). A
  removal with a reply names in `finished` the streams that left io; a
  stream whose running step was its seek leaves without being named
  (`TIOScheduler.cpp:377-382`, `:550-556`, `:405-412`, `:213-218`). Latent:
  no caller asks a removal for a reply yet; the first is T131.
  `TIOTransaction.h:29-31` promises the opposite. Proposal:
  `stream_ready()` skips removal sets.
- **T208 A `set_resampler()` during a round can be lost** (found
  2026-11-23 in the documentation pass, `TIOScheduler.h:311`). The
  resampler is read (`TIOScheduler.cpp:637`) before the flag is exchanged
  (`:644`), so one set between the two is taken as done. A race with a
  small window. Proposal: read the resampler after the flag.
- **T209 `TRealTimeMessenger::stop()` checks its requests to io only after
  its last round** (found 2026-11-23 in the documentation pass,
  `TRealTimeMessenger.h:229-230`, `:454`). The assert that every request
  reached io comes after the last round (`TRealTimeMessenger.cpp:94` against
  `:177`), so it cannot fire, and a request left behind goes into an inbox
  that is already deleted (`Traverso.cpp:101` before `:103`). Latent: the
  owner waits with `wait_until_delivered()` first. Proposal: the check before
  the last round, for the forwards too.
- **T210 `TJackDriver::add_channel()` posts a message inside the project
  load's transaction** (found 2026-11-24 in the documentation pass,
  `TRealTimeTransaction.h:170-173`). The rule "no message of one's own while
  a transaction is open" is broken at every load under JACK: the load opens
  its transaction, and the channels it adds reach `add_channel()`, which
  posts when the driver runs. Harmless today by Fable's analysis (not
  verified): nothing in the load's changes has to be applied before its port
  pair. Proposal: the port pair as a change of the load's transaction, or
  posted after it.
- **T211 `TIOStream::Progress::fill` is the fill from before the step**
  (found 2026-11-24 in the documentation pass, `TIOStream.h:143-145`).
  `TBufferedAudioStream::step()` reads the status before the step's work
  (`TBufferedAudioStream.cpp:220`, `:242`), so a seek reports the fill
  before the seek and a refill the fill before the refill, and the meters
  show that (`TIOScheduler.cpp:784`). A re-seek of a ring that was over 80
  percent full is left at about 70 percent. Proposal: the fill after the
  step's work.
- **T212 `TBufferedAudioStreamStatus` writes 80 itself instead of
  `TIOPlanner::IdleStartThreshold`** (found 2026-11-24 in the documentation
  pass, `TIOPlanner.h:62-64`). `needs_disk_work()` compares the fill with a
  literal 80 (`TBufferedAudioStreamStatus.h:53`). Proposal: the constant.
- **T213 An io reply sent before a later removal of the same stream still
  names it ready** (found 2026-11-24 in the documentation pass, Fable,
  `TClipMutation.h:52-55`, `TClipMutationRoute.h:56-57`; argued from the
  code, not reproduced). An add, a removal and an add of one clip before the
  first reply is handled: the first reply lets the clip enter its schedule
  side while io takes its stream out (`TClipMutationRoute.cpp:100`;
  `TIOScheduler.cpp:385`, `:205-224`), and the audio thread can read rings
  that are freed. Triggers: a short copy-drag, or add, undo, redo with the
  first reply under way; a window of about one cycle. One route does not
  close it: the reply and the later requests cross. Proposal: the PoC of
  2026-11-25 (streams assigned by the audio thread) removes the route's io
  leg for readers; otherwise the route remembers the last mutation per clip.
- **T214 The clip library (`ResourcesWidget`): which song a removed clip
  belongs to, and its usability** (later; Remon, 2026-11-25: mostly legacy,
  and the library has to be reviewed for its usability anyway). The filter
  per song reads `m_clip->get_track()->get_sheet()` for a clip
  (`ResourcesWidget.cpp:433`) and the source's `get_orig_sheet_id()` for a
  source (`:436`, `:462`). Once the clip no longer knows its track (the PoC
  of 2026-11-25, step 8), a removed clip has none. Remon: the song is the
  one whose history holds the clip, not the source's origin. No history can
  answer that today: a removed clip is held only by the `TClipMutation` of a
  command on the undo stack. Proposal (a, 2026-11-25): the mutation command
  answers whether it holds a clip, and a song asks the commands of its undo
  stack; O(commands) per clip that no track holds.
- **T215 Advice to the user when the audio thread is not deterministic:
  compaction of locked pages** (Remon, 2026-11-25; found with T152). On a
  kernel without PREEMPT_RT, compaction may move locked pages
  (`vm.compact_unevictable_allowed` is 1 by default, and here): a minor
  fault on the audio thread that `mlock()` does not prevent. The advice, the
  smaller step first:
  - set `vm.compact_unevictable_allowed = 0` (root, kept in
    `/etc/sysctl.d/`), which removes this cause without another kernel;
  - a PREEMPT_RT kernel (in mainline since 6.12; distributions ship one),
    which sets it to 0 and improves latency in other ways too.
  Told as a failed lock is today: once per kind, in the log and to the user
  (`TInformUser.cpp:49-54`). Options:
  - (a) read the setting at start (1 and no PREEMPT_RT): a log line only;
    the advice to the user goes with the first report of an xrun or a late
    cycle. Little new code; it names a possible cause, not a proven one.
    The agent's advice.
  - (b) measure the audio thread's minor faults: another thread reads its
    counter in `/proc/self/task/<tid>/stat` as a meter samples, and advises
    when faults come while the song rolls. Precise, but new code.
  Not checked: whether Traverso reports xruns and late cycles to the user
  today, or only in the log.
- **T218 audiofileio's frame positions to 64 bits, `frame_position_t`**
  (Remon, 2026-11-28; found with phase B step 9). `TAudioReader` counts its
  positions in `nframes_t` (32 bits): `file_frame_count()`,
  `output_frame_count()`, `read_file_frames(firstFrame)`, `reposition()`,
  and takes a read's place as a `TTimeRef`. That caps a source at about
  24.8 hours at 48 kHz and 6.2 hours at 192 kHz. The RAB counts the same
  frames (a reader's output frames) in `frame_position_t` (64 bits, signed,
  `TTypes.h`). Done when audiofileio's positions, the file's own frames and
  the output frames, are `frame_position_t`, and `nframes_t` is left for
  counts within a read. A change of audiofileio's public API.
- **T219 The real-time checks as errors** (Remon, 2026-11-28; found with
  phase B step 9). `cmake/CompilerFlags.cmake:42-46` turns on
  `-Wfunction-effects` (Clang) as a warning, "an error once it is clean".
  The full build has 7 such warnings today, none in the pool, the RAB or
  its storage. So `T_REALTIME_SAFE` and `T_BLOCKING` are reported but do
  not stop a build: a call to a `T_BLOCKING` destructor (the RAB's, the
  pool's) from a real-time safe function is a warning (checked with a
  small program, 2026-11-28). Done when the 7 are cleared and the flag is
  `-Werror=function-effects`.
- **T220 The RAB's layout: the filler's and the reader's fields on their
  own cache lines** (Remon, 2026-11-28; found in the review of step 9b).
  `TRandomAccessBuffer` keeps the filler's `m_fillFrom` and progress next to
  the reader's `m_readSegment`, so the two threads write the same cache
  line (false sharing). Measure first (the play measurement after the switch), then
  group the fields by writer.
- **T221 Reverse play from the RAB: research** (Remon, 2026-11-28; later,
  not in this work order). The RAB is forward-only: its read segment only
  grows, and the filler frees only slots left behind. Scrubbing works as
  seeking (a jump within the window reads directly, a jump further is a new
  start).
  - **The design (Remon):** reverse play is the RAB in mirrored frames
    (m = end − 1 − f). The RAB stays as in 9b, and a reversal is a new start.
  - **Reverse before resampling, not after:** decode forward, reverse the
    block, then resample. The resampler then sees one continuous stream in
    mirrored frames, so there is no click at segment edges. The resampler
    lives in the audiofileio reader, so the reversal belongs inside the
    reader, before its resampler: the work is a backward mode of the
    audiofileio reader (it delivers decoded blocks in mirrored order), and
    io's filler stays as it is.
  - **Open:**
    - the cost of seeking back per segment in MP3 and AAC (frame
      boundaries, AAC preroll);
    - the gap at every reversal (a new start waits for the first segments)
      for a tape scrub that turns often.
  - **Set aside:** scrubbing in place in the RAB (step 9e, a reader window
    with a reversal acknowledge), checked by Fable on 2026-11-28: three
    blockers, and new state on both threads.
- **T222:** skipped: the number appears in an older commit message (eea918a1); not a task.
- **T223 The legacy writer's `m_isRecording`: two writers** (Remon,
  2026-11-28; step 9f). The GUI sets it in `start_recording()`
  (`TBufferedAudioStreamWriter.cpp:309`), io's step clears it (`:272`); the
  audio thread, io's step and the meter read it. It fits no
  `TCrossThreadValue` and is a `TCrossThreadUnresolved` until the switch
  removes the legacy writer (step 11's checklist).
- **T224 Two exchanges: a named form for an event and a guard** (Remon,
  2026-11-28; step 9f). `TSheet`'s `m_runStartPending`
  (`TSheet.cpp:933` sets it, `:591` takes it once, an exchange) and
  `TPeakCache`'s `evicting` (`TPeakCache.cpp:246`, a guard taken by whoever
  comes first). They are `TCrossThreadUnresolved` until the vocabulary has a
  named form for them.
- **T225 The peak stream's values: one writer per instance, two kinds of
  thread** (Remon, 2026-11-28; step 9f). `TPeakStream`'s `m_writtenFrames`
  and `m_published` are written by io for a recording, and by a legacy
  `QThread` with no role for an import or a merge (`TAudioFileCopyConvert`,
  `TAudioFileMerger`, which also do disk access outside io). They are
  `TCrossThreadUnresolved` until the copy and the merge go through io.
- **T226 `TJackDriver::m_running` is a `volatile` across threads: a data
  race** (Remon, 2026-11-29; now, small; found by the atomics inventory of
  step 9g). `TJackDriver.h:99` is a `volatile size_t`. JACK's shutdown
  callback writes it from a JACK thread (`TJackDriver.cpp:394`), the
  driver's start and stop write it (`:256`, `:315`), and the GUI
  (`TAudioDevice.cpp:1015`) and JACK's callbacks (`TJackDriver.cpp:361`,
  `:375`) read it through `is_running()`. `volatile` orders nothing between
  threads. It has two writers (the shutdown callback, and start and stop),
  so no `TCrossThreadValue` fits as it is: the shutdown is an event, and its
  route is the fix to choose.
- **T227 `TObjectIds::from_owner()`: its acquire is inside a `Q_ASSERT`**
  (Remon, 2026-11-29; now, small; the atomics inventory of step 9g). At
  `TObjectId.cpp:71` the acquire load of the name table sits inside the
  assert, so a Release build loses it, and the relaxed load of the flag at
  `:72` is then ordered by nothing. An assert with a side effect: the load
  moves out of the assert. Not checked: whether every tag is registered
  before other threads start, which would make the order moot.
- **T228 A rate change can seek at the old rate** (2026-11-29; seen by
  Fable in the seq_cst check of step 9g). `TIOScheduler.cpp:637` reads the
  output rate before `:671` takes the seek flag, the same shape as T208: a
  rate change whose seek is taken in that round seeks at the old rate, and
  `sampleRateChanged` comes only with the next seek.
- **T229 A rate change during a seek gets no seek of its own** (2026-11-29;
  the same check). `TSheet.cpp:863-865`.
- **T230 A second producer on a reader's free queue** (2026-11-29; the same
  check). `TBufferedAudioStreamReader.cpp:612-614`: the audio thread stores
  OUT_OF_SYNC before it returns the slot to the free queue; a seek step that
  starts in between is a second producer on that queue (`:345-347`). The
  legacy reader goes in step 11; until then this is a known race.
- **T231 CoreAudio's input ring has two writers of its read index**
  (2026-11-29; the same check). The producer moves `read_ptr` with a load
  then a store (`RingBufferNPT.h:83`, from `TCoreAudioDriver.cpp:738`)
  while the consumer runs `read()` (`:644`): lost updates and torn audio,
  under seq_cst too. Not built or run here (macOS).
- **T232 (low, tied to 10b): `idle_limit_for()` is a platform helper, not planning** (Remon,
  2026-11-29). `TIOScheduler::idle_limit_for()`
  (`src/ioscheduler/TIOScheduler.cpp:823`) finds whether a directory lies
  on a rotational disk (the block device's queue, Linux only), for the idle
  limit `TSheet.cpp:1172` asks for. It is a fact about the platform, not a
  part of io's planning: it can move to support, so that 10b's io keeps
  only its planning.
- **T233 (middle): the test `shortcut_parity` failed once under TSan** (Remon,
  2026-11-29; raised to middle: the silent failure is most likely a TSan
  report that the test swallowed). 2026-11-29, `rebuild/phase-b` at 2d64c495, the TSan build
  against the TSan Qt, `ctest -j2`: Failed after 0.69 s with no output at
  all; run alone (`tests/shortcut-parity/check.sh` on the same binary, and
  `ctest -R` three times) it passes. The test starts the traverso binary
  itself.
  - **Read 2026-11-29:** no timeout and no sleep. `check.sh` runs with
    `set -e` and sends the binary's output to `/dev/null`
    (`tests/shortcut-parity/check.sh:20`), so a non-zero exit of the
    binary (TSan's exit code after a report at start or at exit) ends the
    script at once with no output at all: that fits the failure. Not
    proven: the report itself is lost.
  - **The test fix (Remon, 2026-11-29):** the script keeps the binary's
    output and prints it with the exit code when the binary fails. Then
    `shortcut_parity` runs about twenty times under TSan, and what TSan
    says is reported.
  - **Run 2026-11-29 with the fixed script** (the TSan build of
    `rebuild/phase-b` against the TSan Qt, ctest's `TSAN_OPTIONS`): 20
    runs one at a time and 20 runs two at a time, all exit 0 and no TSan
    report. Not reproduced; the next failure now shows its output.
    Results: `~/Development/Traverso/dev-lab/test-results/t233-shortcut-parity-tsan-x20-2026-11-29/`. Output:
  `~/Development/Traverso/dev-lab/test-results/rebuild-phase-b-tsan-ctest-FAILED-2026-11-29.log`.
- **T234 Live audio while dragging a clip** (Remon, 2026-11-29; a
  possible later feature; rank: Remon to place). Today's decision: moving a
  clip during playback changes the schedule at the drop only; the drag is a
  preview in the GUI, and the clip plays at its old place until the drop
  (`doc/design/stream-classes.md` §2.1, P6). Audio that follows the mouse
  while dragging would be a feature of its own, not part of step 11.
- **T235 The resampler's warm-up after a seek** (2026-11-29, found by step
  10's slice; rank: Remon to place). A 44.1 kHz file read as 48 kHz output
  frames: after a start (a seek of the reader) the first output frames
  differ from the converted signal by up to about 860 file frames on a ramp
  (`tests/streams/test_playback_stream.cpp`, test_output_rate); from about
  frame 300 on the difference is 0.002 file frames, also over segment edges.
  On audio that is a transient at every start of a resampled stream. The
  RAB research §3.7 named it as the seam where play meets a seek, and put
  the fix in audiofileio (a warm-up of some frames before the seek target),
  not in the RAB or the stream. Not measured on music, not heard.
- **T237 A take after a crash can overwrite the crashed take's file**
  (2026-11-30, Fable's conceptual review of the library question; rank:
  Remon to place; found by reading, not reproduced). After a crash during
  a recording the take's file is the user's only copy, and the project does
  not know it (`doc/design/recording-data-safety.md`). The take number is
  saved only with the project (`TAudioTrack.cpp:90`, `:130`, `:169`), and
  the session saves after the last take (`TRecordingSession.cpp:254-258`),
  so the next take on that track can get the same file name. The WAV
  writer opens with `QIODevice::WriteOnly`, which truncates
  (`src/audiofileio/encode/SFAudioWriter.cpp:87`), and nothing on the
  recording path checks whether the file exists, against
  `doc/design/object-ids.md:334` ("an existing file is never overwritten").
  Proposal, awaiting Remon: the create refuses an existing file (or picks
  the next free name); the WavPack writer's open mode is to be checked too.
- **T236 The two-thread playback test depends on its pace** (2026-11-29,
  Fable's review of step 10's slice; rank: Remon to place). In
  `tests/streams/test_playback_stream.cpp`, test_two_threads, the check
  "most cycles are the file's frames" (`fileCycles > cycles / 2`) holds
  only because the audio thread sleeps 50 µs per cycle, so io gets turns.
  Under a heavy load io may get fewer turns, and the check can fail while
  the stream is right (a test that fails now and then, as T141). Proposal,
  awaiting Remon: drop that check and keep the exact ones (every frame the
  file's or a counted zero, nothing missing), or pace by the stream's ring.
- **T141 The test `transport_position` failed once** (low; Remon,
  2026-11-11: a test that fails now and then teaches everyone to ignore
  failing tests, a silent failure). Seen once on branch `track-steps-poc`
  (Clang Debug build, full `ctest -j8`, 2026-11-11 about 20:40); the change
  under test (`TGainRamp`) is not linked into it (the test links only
  `traversosupport`).
  - **The output of that failure is lost:** later ctest runs overwrote
    `Testing/Temporary/LastTest.log`; only the name is left in
    `LastTestsFailed.log`.
  - **Seen again, with its output** (2026-11-11 night, the per-commit check
    of `night/mute-ramp` c4dfb282, GCC and Clang Debug, `ctest -j6
    --output-on-failure` while the other compiler's build had just run):
    one check failed, the rest passed:

        13/46 Test #23: transport_position ...***Failed    0.31 sec
        a concurrent reader never sees fields of two publishes: ok
        the reader is not starved by the writer: FAILED
        1 check(s) failed

    So it is the suspect below (`test_transport_position.cpp:94`, more
    than 1000 reads in 300 ms), not the estimator. Rerun in the same build
    directories: 20 runs alone and a full `ctest -j6` green, on both.
  - **Not reproduced:** passed 25 times on its own, 3 full `ctest -j8`
    runs, and 150 runs under full CPU load (12 busy loops on 12 cores).
  - **Seen a third time** (2026-11-13 about 22:09, branch `timeline-index`
    at the rename to `TTimeLineEntityIndex`, Clang Debug, full `ctest -j6`
    right after the GCC build): the same check, `the reader is not starved
    by the writer: FAILED`, the rest ok. Output kept in
    `reports/night-2026-11-13/tS4-clang-failed.log` and
    `tS4-clang-LastTest.log` (on that branch's worktree, not committed).
    Then 10 runs alone and a full `ctest -j6` green.
  - **First suspect, timing under load:** the estimator checks
    (`TTransportPositionEstimator`) take fixed times as arguments and use
    no clock. The clock is in the seqlock test
    (`test_transport_position.cpp:56-95`): a writer thread publishes
    without pause while the reader reads for 300 ms of wall-clock time and
    must get more than 1000 consistent reads (`:94`, "the reader is not
    starved by the writer"). A loaded or preempted reader, or a writer that
    keeps the sequence odd, gives fewer.
  - To do: run ctest with `--output-on-failure` (or keep the test's
    output) so the next failure shows which check; then make that check
    independent of load, e.g. a count of reads instead of a time window.
  - **Seen again under TSan** (2026-11-29, `rebuild/phase-b` at 2d64c495,
    TSan build against the TSan Qt, `ctest -j2`): the same check, "the
    reader is not starved by the writer: FAILED"; 3 of 3 passed when
    rerun alone. Output:
    `~/Development/Traverso/dev-lab/test-results/rebuild-phase-b-tsan-ctest-FAILED-2026-11-29.log`.
- **T172 The test `audio_recorder` aborted once under ASan** (low; seen
  2026-11-15 on `recording-session`, step 3 of the timeline contract, full
  `ctest -j6` of the ASan build). Its whole output:

        24/59 Test #47: audio_recorder ...Subprocess aborted***Exception: 0.18 sec
        ASSERT failure in TSMP::post_gui_event: "Adding event from other
        than GUI thread!!", file .../TAudioThreadMessageQueue.cpp, line 111

  The queue takes the thread of its first `tsmp()` call, and
  `test_audio_recorder.cpp` (`main()`, `:243`) starts the Dummy driver
  without calling `tsmp()` in the GUI thread first, so the driver's thread
  can make the queue. The session test had the same race (it aborted once
  under ASan, night 2026-11-14/15) and was fixed by a `tsmp()` call before
  the device starts (0770d794, `test_recording_session.cpp:283`).
  Alone, 20 runs under ASan: green. The change under test (the clip's
  position) is not in this test.
  - Proposal: the same line in `test_audio_recorder.cpp`, before the
    device starts, and a check of the other tests that start a driver.

## Plans

- **T58 Remove the singletons** (Remon, 2026-10-28; before T60).
  See also T112 (2026-11-08): with fewer dependencies an object can be made
  without its parent, and making objects can be central.
  2026-11-06: T94 was one such case: the statics' destruction at exit took
  `tsmp()`'s queue while the audio thread still ran a cycle. Fixed in the
  dump path by quitting as an ordinary exit; with the device owning its
  queue (below) and Traverso.cpp owning the device, it cannot happen at all.
  - Safety net first: a headless test with the Dummy driver (start, add a
    client, cycles, remove, switch driver, shut down). **Done 2026-10-28**
    (`test_audio_device`, merged `73dad650`).
  - `audiodevice()` first: map every caller per lib and thread;
    Traverso.cpp owns the device (made after `tsmp()`, before the
    configuration is read; gone after the projects and the window, before
    the static `pm()` and `tsmp()`), `audiodevice()` a temporary
    bridge; replace callers bottom up (drivers: `m_device`; real-time code:
    rate and buffer size from `TProcessContext`, which removes the
    `T_BLOCKING_BY_DESIGN` exception; core and GUI: a reference through
    constructors); then the bridge goes.
  - `tsmp()` after it, by composition: the device owns its queue. Map
    first who uses it directly and through `TRealTimeTransaction`/`TRealTimeList`; a
    queue per device also gives tests a queue they apply on demand. Then a
    callback the audio thread posted that captures the device (`xrun()`'s
    `bufferUnderRun`) can no longer run after the device is gone: the
    queue's worker is joined in the device's destructor (Fable's review of
    `device-ownership`, 2026-10-28).
    A direct use to replace too (2026-11-12): `Main.cpp` writes the exit
    line of the dropped events through
    `tsmp().dropped_messages_in_session()`, before `TLog::stop()`; with the
    device owning its queue, the device (or whoever owns it) writes that
    line before the log stops.
- **T59 TAudioDevice split** (later, each step isolated).
  - `TAudioRuntime`: the control interface (not the GUI interface:
    headless, agent and tests use it), owned by Traverso.cpp; owns the
    cycle, the current driver, setups, watchdog, xrun storm, setup
    messages, the queue.
  - `TAudioDriver`: the backend only, a narrow host interface instead of
    friend access, one `setup(const TAudioDeviceSetup&)`, a factory in one
    place; owns its channels and, for blocking drivers, its thread.
  - The cycle as its own class: clients, process context, posted changes,
    cycle count, CPU time (atomics), a post-cycle hook
    (`TRealTimeCallBack`, for the scheduler tick and later the published
    clock). Testable with the Dummy driver.
  - Transport sync as a driver capability (`TTransportSync`), not in the
    base: JACK follows and controls; PipeWire can follow natively
    (`spa_io_position`), control through pipewire-jack (to verify).
    Traverso's own transport is the sheet's, not the driver's (T35).
  - For headless tests only the singleton removal (T58) and the cycle are
    on the critical path; the rest are separate tasks.
- **T60 IO scheduler step 2: on hold until the singletons are gone (T58).**
  Design changes written 2026-10-28 (to go into `diskio-app-wide.md`):
  - the scheduler reads groups, never writes them (no friend access; the
    seek target in `StepInfo`, the transport written by the audio thread
    only);
  - `TIOHost` in ioscheduler (groups, streams, idle work), the one
    interface core sees, also the scheduler seam for headless tests;
  - the scheduler owned by Traverso.cpp, the tick through the post-cycle
    hook;
  - a group is one transport of a song (comments and names now; the
    transport owns its streams, `multi-transport.md` decisions 1 and 4).
- **T61 Design assignment: one scheduler, disk slots apart from threads.**
  Check `dispatcher-conclusie.md` (which disk, which scenario, CPU or
  disk), measure overdubbing on an HDD with one and two schedulers. Later:
  a prefetch phase holds the disk slot, the decode runs without it.

## Decisions taken (Remon, 2026-10-28)

- **Project rate** is the user's wish, also when the hardware does not run
  at it. New project: the device's rate by default; an existing project's
  rate never changes silently (show both rates when they differ).
  Resampling stays at the source side (per stream, IO threads): no cost to
  the round trip. Recording at the project rate by default (the writer
  resamples on the IO thread, best quality), an option for the hardware's
  rate. Converting on import is an optional optimisation that keeps the
  original. T5 and T7 first.
- **A second output device** (live playhead): left to the sound server
  (PipeWire routing, JACK via zita, macOS aggregate devices, on Windows
  ASIO4ALL or Voicemeeter). Without one: the live device is the master
  clock, the editor output a slave output driver with a ring and an
  adaptive resampler on the slave's side; no resampling on the live
  output. One audio thread processes both transports; open: plugins with
  two transports (an instance per transport, or main transport only).

## Decisions waiting for Remon

- Scenario decoder O1: the wanted core behaviour per fault (after step 3).
- Branch 3: the questions in §10 of `input-controllers.md`.
- Shutdown: an explicit `shutdown()` or the order in the destructors (as
  built)? **(check: still open)**
- Flush-and-wait on the schedulers before saving a project: a requirement?
- Disk-load meter next to or instead of the CPU meter?
- Upgrade path for old projects after the timebase change: before a release.

## Parked / reference

- **Multi-transport** (`doc/design/multi-transport.md`, Ben's plan): reference
  only, not a leading design. Ask before a design choice that makes it
  significantly harder.
- **Multichannel playback**: clips with more than 2 channels read and draw,
  playback plays the first 2 (`7cc72041`); idea: a channel mapping onto mono
  or stereo.
- **Curve GPU benchmark** (`curve-gpu-bench`): kept as reference until the new
  canvas proves itself, then merge its docs and delete it.
- **Processing-node graph**: one root snapshot per batch, clips without
  automation not publishing; not now (load cost harmless).

## Documents

- **In the repo, `doc/design/`:** `diskio-app-wide.md`, `diskio-rounds.md`,
  `peak-records.md`, `waveform-grid.md`, `recording-latency.md`,
  `recording-session.md`, `recording-data-safety.md`, `multi-transport.md`,
  `curves-and-cursors.md`, `input-and-viewport-flow.md`,
  `readahead-investigation.md`; older peak notes (`peak-redesign.md`,
  `peak-diskio.md`, `peaks-v6-report.md`).
- **Next to the repository (`git/`), still to be brought in or retired (learning
  plan step 1):** `actions-and-controllers.md`, `design-principles.md`,
  `realtime-audio-path.md` (old copy; the repo has the current one), the
  scenario-decoder work orders, `fable-review-2026-10-25.md`,
  `fable-review-2-2026-10-25.md`, `leerplan-ontwerpproces.md`.

