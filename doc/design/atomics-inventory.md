# The atomics outside rtmemory: who writes, who reads, which form fits

This file lists every variable in `src/` that several threads share through a `std::atomic`, outside `src/rtmemory`, and says per variable who writes it, who reads it, and whether a cross-thread form can describe it. It comes from the research beside step 9g (2026-11-29, `doc/work-orders/rebuild-phase-b-revised.md`, "Step 9g"), for step 9g's forms and for the conversion of io's route half before step 10b. It decides nothing: it is the input for what is converted, and when.

**The forms named here:**
- `TCrossThreadValue<T, Role>`: one writer role in the type; `publish()` is a release store, `observe()` an acquire load by any thread, `my_value()` a relaxed load by the writer, `add()` a relaxed fetch_add by the writer (`src/support/TCrossThreadValue.h`).
- **(a)**: the writer's role given per instance, not in the type (step 9g, being designed).
- **(b)**: `hand_over_to(role)`, a value whose writer changes once at a named moment (step 9g, being designed).
- **fits none**: no form above describes it; the reason is in the row and in "Fits none".

**How to read the "form" column:**
- "ordering same": the conversion keeps every ordering the code uses now.
- "ordering changes": a store or load would get another ordering than today (for example a relaxed load by a reader becomes `observe()`, an acquire load; a seq_cst store becomes `publish()`, a release store). Step 9f converted with each ordering kept, so a change is a choice of its own.

**How the threads are named:**
- Gui: the main thread (`main()` sets the role, `src/traverso/Main.cpp:100`).
- Io: io's scheduler thread (`TIOScheduler::run()`, `src/ioscheduler/TIOScheduler.cpp:168`) and every job of its pool (`TIOScheduler.cpp:776`, `:808`).
- Rt: the thread that runs `TAudioDevice::run_cycle()` (`src/audioruntime/TAudioDevice.cpp:272`), also in freewheel; for JACK and PipeWire that is the server's process thread.
- A thread "without a role": a thread that never calls `t_set_thread_role()`, such as JACK's notification thread, a `QThread` of its own, the log's drain thread.

**Not in this file:**
- `src/rtmemory` (converted in step 9g itself);
- the two types `TCrossThreadValue.h` and `TCrossThreadUnresolved.h` themselves (their uses are listed);
- `TRealTimeValue`, `TRealTimeSnapshot` and `TRealTimeList`: they hold no `std::atomic`. The audio thread swaps a `shared_ptr` in a change it applies (`src/audioruntime/TRealTimeSnapshot.h:115`). `TRealTimeAtomic` does hold one and is listed under audioruntime.

## Summary

**After Fable's seq_cst check** (the sections at the end): `s_lockFailureHandler` no longer fits `TCrossThreadValue` (half of a handshake that needs seq_cst), and the accesses of `RingBufferNPT` and the four transport flags stay seq_cst. The counts below are those of the first pass.

Counted per declaration (an array or a static counts once; the six fields of the transport position count six).

| group | atomics | `TCrossThreadValue` as is | (a) | (b) | fits none | already converted (9f) | kept | removed in step 11 | unsure |
|---|---|---|---|---|---|---|---|---|---|
| io route half | 4 | 2 | 0 | 0 | 2 | 0 | 4 | 0 | 0 |
| io stream half | 15 | 6 | 0 | 0 | 9 | 0 | 0 | 13 | 2 |
| core | 8 | 0 | 0 | 0 | 7 | 1 | 6 | 2 | 0 |
| audioruntime | 15 | 3 | 0 | 0 | 12 | 0 | 15 | 0 | 0 |
| drivers | 5 | 3 | 0 | 0 | 2 | 0 | 5 | 0 | 0 |
| waveform | 5 | 0 | 0 | 0 | 4 | 1 | 5 | 0 | 0 |
| support | 14 | 5 | 1 | 0 | 8 | 0 | 14 | 0 | 0 |
| dsp | 3 | 1 | 0 | 0 | 2 | 0 | 3 | 0 | 0 |
| **total** | **69** | **20** | **1** | **0** | **46** | **2** | **52** | **15** | **2** |

Of the 69:
- 62 are a raw `std::atomic`;
- 5 are a `TCrossThreadUnresolved` (T223-T225);
- 2 are a `TCrossThreadValue` already.

Of the 20 that fit `TCrossThreadValue` as is, 5 keep every ordering; 15 change one or more (see the rows).

**Stays outside (allow-list), one row each, not counted above:**

| what | file | lines with `memory_order` | atomics declared | default-ordering uses |
|---|---|---|---|---|
| the third-party queues | `src/support/cameron/atomicops.h` (775 lines), `src/support/cameron/readerwriterqueue.h` (987 lines) | 44 and 32 | 2 and 12 lines with `atomic<` | not counted (third-party) |
| the queues | `src/support/TThreadQueue.h` (268 lines) | 9 | 4 (`:263`, `:265-267`) | none |
| the messenger | `src/audioruntime/TRealTimeMessenger.h` (534 lines), `TRealTimeMessenger.cpp` (436 lines) | 0 and 26 | 13 (`.h:450-505`) | `.h:247`, `.cpp:34`, `:86`, `:94`, `:139` (`m_running`, `m_droppedMessages*`, `m_deliveredToIO`) |

## io route half

Kept as it is in step 10b and converted before it (work order, step 10b, "Before 10b").

| atomic (file:line) | for | writer(s) | readers | operations | form | kept/removed |
|---|---|---|---|---|---|---|
| `TIOScheduler::m_stopRequested` (`src/ioscheduler/TIOScheduler.h:546`) | the scheduler's stop: its last round | Gui: `~TIOScheduler()` (`TIOScheduler.cpp:127`); the owner deletes the scheduler (Traverso, GUI thread) | Io: the scheduler thread's loop (`TIOScheduler.cpp:178`); Gui: the assert in `post()` (`:288`, the writer reading its own value) | store, load: seq_cst (default) | `TCrossThreadValue<bool, GUI>`; ordering changes (seq_cst becomes release/acquire; `post()`'s read becomes `my_value()`, relaxed) | kept, converted before 10b |
| `TIOScheduler::s_handOverFence` (`TIOScheduler.h:562`, defined `TIOScheduler.cpp:97`) | a fence a thread sanitizer sees: a job handed to the pool sees what the scheduler made before it; counts nothing anyone reads | Io, the scheduler thread: `fetch_add(1)` release (`TIOScheduler.cpp:797`, `:819`) | Io, the pool's jobs: load acquire (`:780`, `:810`) | fetch_add release, load acquire | fits none: a fetch_add with release (`add()` is relaxed); static, so every scheduler's thread writes it | **removed 2026-11-29:** not needed with the TSan Qt (a TSan ctest without it: no report) |
| `TIOScheduler::m_idleLimit` (`TIOScheduler.h:595`) | the most idle steps at a time with no song | no writer in `src/`; tests: `tests/ioscheduler/test_io_queues.cpp:214`, `measure_idle_builds.cpp:87` (the test's thread); its doc says "any thread" (`TIOScheduler.h:329`) | Io: `start_steps()` (`TIOScheduler.cpp:700`); `idle_limit()` (`TIOScheduler.h:332`, no caller in `src/`) | store, load: relaxed | `TCrossThreadValue<int, GUI>` if the owner is the one writer; ordering changes (relaxed becomes release/acquire) | kept, converted before 10b |
| `TIOScheduler::m_stepTime` (`TIOScheduler.h:593`) | the time io's steps took, for the load meter | Io, the scheduler thread: `fetch_add` relaxed in `take_reports()` (`TIOScheduler.cpp:591`); Gui: `exchange(0)` seq_cst in `get_step_load()` (`:1095`, from `TSheet.cpp:1216`, `InfoWidgets.cpp:179`) | Gui (the exchange) | fetch_add relaxed, exchange seq_cst | fits none: the reader takes and zeroes it (an exchange: two writers) | kept; it times stream steps and idle steps alike, so its stream part goes in step 11 (not verified what 10b keeps of it) |

## io stream half

The old stream half that step 11 replaces (work order, step 10b, "Replaced (in step 11)"): `TIOStream`, `StreamWork`, the groups' transport, the seek count in the stream, the planner's input, the rate path. Decision 1A of 2026-11-29: no new forms for these.

| atomic (file:line) | for | writer(s) | readers | operations | form | kept/removed |
|---|---|---|---|---|---|---|
| `TIOScheduler::m_ticks` (`TIOScheduler.h:547`) | the audio thread's ticks: a stream takes one refill step per tick | Rt: `tick()` (`TIOScheduler.h:174`), from `TProject::process()` (`TProject.cpp:1718`), which `run_cycle()` calls | Io: `start_steps()` (`TIOScheduler.cpp:640`) | fetch_add relaxed, load relaxed | `TCrossThreadValue<quint64, RT>` with `add()`; ordering changes (Io's load becomes acquire) | removed in step 11 (unsure: the work order does not name the tick; it serves only `StreamWork::stepTick`, `TIOScheduler.cpp:725`, `:767`) |
| `TIOScheduler::m_outputRate` (`TIOScheduler.h:584`) | the output rate for the streams' next seek | Gui: `set_output_sample_rate()` (`TIOScheduler.cpp:1125`) from `TProjectManager.cpp:113`, `TSheet.cpp:158`, `TSheet.cpp:646`; JACK's notification thread: `TSheet.cpp:646` also runs there, see below | Io: `start_steps()` (`TIOScheduler.cpp:637`); Gui: `prepare_writer()` (`:930`) | store seq_cst, loads relaxed | fits none today: a second writer thread without a role (T184). Would be `TCrossThreadValue<uint, GUI>` with that path gone | removed in step 11 (the rate path) |
| `TIOScheduler::m_bufferSize` (`TIOScheduler.h:587`) | the audio device's buffer size for new rings | Gui: `set_buffer_size()` (`TIOScheduler.h:318`) from `TProjectManager.cpp:114`, `TSheet.cpp:159`, `TSheet.cpp:645`; JACK's notification thread through `TSheet.cpp:645` (T184) | Io (`TIOScheduler.cpp:638`); Gui (`:931`) | store, loads: relaxed | fits none today, as `m_outputRate` | removed in step 11 (the rate path) |
| `TIOScheduler::m_resampler` (`TIOScheduler.h:585`) | the owner's resampler choice | Gui: `set_resampler()` (`TIOScheduler.cpp:1118`) from `TProjectManager.cpp:115`, `TSheet.cpp:160`, `TSheet.cpp:1161` (`config_changed()`, `TMainWindow.cpp:990`) | Io (`TIOScheduler.cpp:562`, `:639`); Gui (`TIOScheduler.h:324` from `TSheet.cpp:1160`; `TIOScheduler.cpp:932`) | store seq_cst, loads relaxed | `TCrossThreadValue<TIOStream::Resampler, GUI>`; ordering changes | removed in step 11 (the rate path; unsure: 10b's question "a resampler change for open readers" may need a successor) |
| `TIOScheduler::m_resamplerChanged` (`TIOScheduler.h:586`) | a new resampler waits for the next round | Gui: store true seq_cst (`TIOScheduler.cpp:1119`); Io: `exchange(false)` seq_cst (`:646`) | Io (the exchange) | store, exchange: seq_cst | fits none: the reader takes it (exchange), two writers | removed in step 11 (the rate path; known gap T208) |
| `TIOScheduler::m_lowestBufferFill` (`TIOScheduler.h:590`) | the emptiest reader's fill, for the GUI's meter | Io: load and store relaxed in `take_reports()` (`TIOScheduler.cpp:592-593`); Gui: `exchange(100)` seq_cst (`:1107`, from `TSheet.cpp:1204`, `InfoWidgets.cpp:175`) | Gui (the exchange) | load/store relaxed, exchange seq_cst | fits none: the reader resets it (exchange) | removed in step 11 ("the fill in percent", step 11's checklist) |
| `TIOScheduler::m_lowestWriterFill` (`TIOScheduler.h:591`) | the same for the writers | Io (`TIOScheduler.cpp:595-596`); Gui: `exchange(100)` (`:1113`, from `TSheet.cpp:1210`, `InfoWidgets.cpp:176`) | Gui | as above | fits none, as above | removed in step 11 |
| `TIOGroup::m_transportLocation` (`src/ioscheduler/TIOGroup.h:97`) | where the song's transport is, in universal frames | Rt: `set_transport_location()` (`TIOGroup.h:44`) from `TSheet::process()` (`TSheet.cpp:604`); Io: at a seek (`TIOScheduler.cpp:674`) | Io (`TIOScheduler.cpp:618`, `:719`) | store, load: relaxed | fits none: the writer goes back and forth at every seek (Rt while rolling, Io from the request until `seekFinished`); (b) as the work order defines it changes once. It is the repeated handover the 9g plan describes (`doc/design/cross-thread-handover.md` §1), if that form comes | removed in step 11 (the groups' transport) |
| `TIOGroup::m_seekLocation` (`TIOGroup.h:98`) | where a requested seek goes | Rt: `request_seek()` (`TIOGroup.h:65`) from `TSheet::rt_inititate_seek()` (`TSheet.cpp:894`, asserted not the GUI thread at `:883`) | Io (`TIOScheduler.cpp:674`) | store, load: relaxed; ordered by `m_seekRequested` | `TCrossThreadValue<qint64, RT>`; ordering changes | removed in step 11 |
| `TIOGroup::m_seekRequested` (`TIOGroup.h:99`) | a seek waits for the scheduler | Rt: store true release (`TIOGroup.h:66`); Io: `exchange(false, acquire)` (`TIOScheduler.cpp:671`) | Io (the exchange) | store release, exchange acquire | fits none: the reader takes it (exchange) | removed in step 11 |
| `TIOGroup::m_seeking` (`TIOGroup.h:102`) | a seek runs, for two asserts | Rt: `exchange(true)` relaxed (`TIOGroup.h:61`); Io: store false relaxed in `finish_sets()` (`TIOScheduler.cpp:475`) | Rt: the assert in `set_transport_location()` (`TIOGroup.h:42`) | exchange, store, load: relaxed | fits none: two writers and an exchange | removed in step 11 |
| `TIOGroup::m_playing` (`TIOGroup.h:103`) | the song plays: the planner's order | Rt: `TSheet.cpp:571` (`process()`); `TSheet.cpp:789`, `:809`, `:935` when `transport_control()` runs on the audio thread (JACK, `TJackDriver.cpp:330`) or through `post_rt_task` (`TSheet.cpp:916`); Gui: the same `:789`, `:809`, `:935` through `TAudioDevice::transport_start/stop/locate()` (`TAudioDevice.cpp:1114`, `:1133`, `:1153`) without JACK, and from `seek_finished()` (`TSheet.cpp:921`) | Io (`TIOScheduler.cpp:704`, `:715`) | store, load: relaxed | fits none: two writer roles, and which one writes depends on the driver | removed in step 11 (the planner's input) |
| `TIOGroup::m_recording` (`TIOGroup.h:104`) | a song records: no idle work starts | Gui: `TRecordingSession::start()` (`TRecordingSession.cpp:72`) and `finish_take()` (`:255`) | Io (`TIOScheduler.cpp:702`) | store, load: relaxed | `TCrossThreadValue<bool, GUI>`; ordering changes | a design question of 10b (Remon, 2026-11-29): it gates idle tasks, which stay |
| `TIOGroup::m_idleLimit` (`TIOGroup.h:105`) | the most idle steps at a time for the song's disk | Gui: `set_idle_limit()` (`TIOGroup.h:87`) from `TSheet::update_idle_limit()` (`TSheet.cpp:1174`, from `init()` and `config_changed()`) | Io (`TIOScheduler.cpp:703`); Gui (`TSheet.cpp:1173`, the writer's own) | store, load: relaxed | `TCrossThreadValue<int, GUI>`; ordering changes | a design question of 10b, as `m_recording` |
| `TIOStream::m_generation` (`src/ioscheduler/TIOStream.h:222`) | the stream's seek count: a running step learns it is outdated | Io, the scheduler thread: `next_generation()` at a song's seek (`TIOScheduler.cpp:682`); Io, a pool job: the stream's own seek in its step (`TBufferedAudioStream.cpp:244`) | Io (`TIOScheduler.cpp:555`, `:622`; `TBufferedAudioStream.h:70`) | fetch_add, load: seq_cst (default) | `TCrossThreadValue<quint64, IO>` with `add()` by role; two Io threads add at the same time (a read-modify-write, so none is lost); ordering changes (seq_cst becomes relaxed/acquire) | removed in step 11 (the seek count in the stream) |

## core

| atomic (file:line) | for | writer(s) | readers | operations | form | kept/removed |
|---|---|---|---|---|---|---|
| `TSheet::m_isSeeking` (`src/core/TSheet.h:202`) | the sheet seeks | Gui: `init()` (`TSheet.cpp:151`), `seek_finished()` (`:903`), `initiate_seek_start()` (`:868`) through `transport_locate()` without JACK; Rt: `:868` through `transport_control()` with JACK | Rt (`TSheet.cpp:559`, `:815`, `:863`); Gui (`TSession.cpp:230`, `:250`) | store, load: seq_cst (default, `TSheet.h:218`, `:221`) | fits none: two writer roles, which one depends on the driver | kept (not in step 11's list; the transport-state work is separate) |
| `TSheet::m_transportLocateRequested` (`TSheet.h:203`) | a locate waits for the audio thread | Gui: `TSheet.cpp:152`, `:872` without JACK; Rt: `:872` with JACK, `:890` (`rt_inititate_seek()`) | Rt (`TSheet.cpp:553`) | seq_cst (default, `TSheet.h:212`, `:215`) | fits none: two writer roles | kept |
| `TSheet::m_transportStopRequested` (`TSheet.h:204`) | a stop waits for the audio thread | Gui: `TSheet.cpp:153`, `:950` (`stop_transport_rolling()` through `transport_stop()` without JACK); Rt: `:570`, `:950` with JACK | Rt (`TSheet.cpp:568`) | seq_cst (default, `TSheet.h:224`, `:227`) | fits none: two writer roles | kept |
| `TSession::m_transportRolling` (`src/core/TSession.h:155`) | the transport rolls | Gui: `TSession.cpp:80`; `TSheet.cpp:934` (`start_transport_rolling()`) without JACK and from `seek_finished()`; Rt: `TSheet.cpp:569`, `:889`, and `:934` with JACK or through `post_rt_task` (`:916`) | Rt (`TSheet.cpp:564` and others); Gui (`TSession.cpp:220`, `PlayHeadMove.cpp`, `TPlayHeadView.cpp`, `TSheetView.cpp`, `TMainWindow.cpp:1821`, `Traverso.cpp:180`, ...) | seq_cst (default, `TSession.h:163`, `:166`) | fits none: two writer roles | kept |
| `TSheet::m_runStartPending` (`TSheet.h:208`), a `TCrossThreadUnresolved` (T224) | the first cycle of a run takes the run's start | Gui or Rt: `store_relaxed(true)` in `start_transport_rolling()` (`TSheet.cpp:933`); Rt: `exchange_relaxed(false)` (`:591`) | Rt (the exchange) | store, exchange: relaxed | fits none: an exchange, and two writer roles | kept |
| `TBufferedAudioStreamStatus::m_syncStatus` (`src/core/TBufferedAudioStreamStatus.h:86`) | the legacy stream's sync state | Io: the steps (`TBufferedAudioStreamReader.cpp:318`, `:323`, `:411`, `:423`, `:434`, `:503`, `:516`, `:529`); Rt: `ringbuffer_read()` (`:612`); Gui or Io: `prepare_ring_buffers()` (`TBufferedAudioStream.cpp:103`, `:127`; Gui for a writer, Io at a seek); construction (`TBufferedAudioStream.cpp:49`, `:63`); `TBufferedAudioStreamWriter.cpp:323` | Rt, Io, Gui (`TBufferedAudioStreamStatus.h:45`, `:52`, `:60`) | store, load: seq_cst (default); an implicit load in a switch (`:70`) | fits none: writers of three roles | removed in step 11 (legacy stream; "the sync status" in step 11's checklist) |
| `TBufferedAudioStreamWriter::m_isRecording` (`src/core/TBufferedAudioStreamWriter.h:91`), a `TCrossThreadUnresolved` (T223) | the legacy writer records | Gui: `start_recording()` (`TBufferedAudioStreamWriter.cpp:309`, release); Io: its step (`:272`, relaxed) | Rt (`:187`); Io (`:248`); the meter (`:320`, acquire) | stores release and relaxed; loads relaxed and acquire | fits none: two writers | removed in step 11 (step 11's checklist) |
| `TAudioRecorder::m_captured` (`src/core/TAudioRecorder.h:107`) | the frames the recorder captured | Rt (`TAudioRecorder.cpp:77`, `add()`) | any (`TAudioRecorder.cpp:106`, `observe()`) | already `TCrossThreadValue<qint64, RT>` | converted in 9f | kept |

## audioruntime

| atomic (file:line) | for | writer(s) | readers | operations | form | kept/removed |
|---|---|---|---|---|---|---|
| `TAudioDevice::m_cycleCount` (`src/audioruntime/TAudioDevice.h:219`) | the audio thread's cycle count; the GUI's watchdog sees progress | Rt: `run_cycle()` (`TAudioDevice.cpp:315`: its own relaxed load, a release store) | Rt (`:288`, own); Gui: the watchdog (`:475` in `set_parameters()`, `:987`, `:991` in `check_audio_thread_progress()`, a GUI timer) | load relaxed, store release | `TCrossThreadValue<cycle_t, RT>`; the writer's part is the same, the GUI's loads change (relaxed becomes acquire) | kept (T187, the watchdog, is open) |
| `TAudioDevice::m_processCallBackCpuTime` (`TAudioDevice.h:231`) | the audio thread's CPU time, for the load meter | Rt: `fetch_add` relaxed (`TAudioDevice.h:274`, `set_transport_cycle_end_time()` from each driver's cycle, e.g. `TJackDriver.cpp:341`), `fetch_sub` relaxed (`TAudioDevice.cpp:334`); Gui: store 0 in the constructor (`:162`), `exchange(0)` in `get_cpu_time()` (`:894`, from `InfoWidgets.cpp:164`) | Gui (the exchange) | fetch_add, fetch_sub relaxed; store, exchange seq_cst | fits none: the reader takes and zeroes it (exchange) | kept |
| `TAudioDevice::m_xrunStorm` (`TAudioDevice.h:233`) | an xrun storm, for the GUI's watchdog | the thread that calls `xrun()`: store true (`TAudioDevice.cpp:973`); `xrun()` comes from JACK's notification thread (`TJackDriver.cpp:362`), the ALSA driver's audio thread (`TAlsaDriver.cpp:1117`), CoreAudio's callback (`TCoreAudioDriver.cpp:634`, `:715`); Gui: store false (`:381`), `exchange(false)` (`:980`) | Gui (the exchange) | store, exchange: seq_cst (default) | fits none: an exchange, writers of several threads, one without a role | kept |
| `TAudioDevice::m_runAudioThread` (`TAudioDevice.h:234`) | the blocking driver's loop goes on | Gui: `TAudioDevice.cpp:155`, `:416`, `:664`; the thread that calls `xrun()`: `:974` (as above) | the blocking driver's audio thread (`TAudioDeviceThread.cpp:108`, through `TAudioDevice.h:281`); Gui (`TAudioDevice.cpp:949`, `:985`) | store, load: seq_cst (default) | fits none: writers of several threads | kept |
| `TAudioDevice::m_isRealTime` (`TAudioDevice.h:237`) | real time or freewheel | Gui: the constructor (`TAudioDevice.cpp:165`), `set_free_wheeling()` (`:506`, from `TransportConsoleWidget.cpp:87`); JACK's freewheel callback (`:516`, via `TJackDriver.cpp:407`) | Rt (`:286`); the blocking driver's thread (`:263`); Gui (`TransportConsoleWidget.cpp:110-111`); `TAudioDriver.cpp:63` | stores seq_cst; loads relaxed (`TAudioDevice.h:100`) | fits none: two writers, one of them JACK's callback thread (not verified which JACK thread) | kept |
| `TAudioDevice::m_xrunCount` (`TAudioDevice.h:244`) | the xruns since the last reset | the thread that calls `xrun()`: `fetch_add` relaxed (`TAudioDevice.cpp:960`); Gui: store 0 (`:161`, `:380` seq_cst; `TAudioDevice.h:336` relaxed, from the reset timer `:196`) | Gui (`TAudioDevice.cpp:949`); the xrun thread (the fetch_add's result) | fetch_add relaxed; stores relaxed and seq_cst; load seq_cst | fits none: writers of several threads | kept |
| `TAudioDeviceThread::watchdogCheck` (`src/audioruntime/TAudioDeviceThread.h:42`) | the blocking driver's loop ran since the last check | the blocking driver's audio thread: store true (`TAudioDeviceThread.cpp:113`); `WatchDogThread`, a `QThread` of its own without a role: store false (`:71`) | `WatchDogThread` (`:63`) | store, load: relaxed | fits none: two writers, one without a role | kept (unsure: T187 may change the watchdogs) |
| `TAudioDeviceClient::m_connected` (`src/audioruntime/TAudioDeviceClient.h:55`) | the client is in the device's list | Gui: `add_client()` (`TAudioDevice.cpp:910`), `remove_client()` (`:943`) | no reader in `src/`; `tests/audioruntime/test_audio_device.cpp` | store, load: seq_cst (default) | `TCrossThreadValue<bool, GUI>`; ordering changes | kept (no reader in the application) |
| `TRealTimeTransportPosition`: `m_sequence`, `m_universalFrame`, `m_runStartUniversalFrame`, `m_cycleTimeNanoseconds`, `m_frames`, `m_sampleRate` (`src/audioruntime/TRealTimeTransportPosition.h:89-94`), six atomics | the transport position of the last cycle, for the GUI's frame clock | Rt: `publish()` (`:42`), from `TSheet::process()` (`TSheet.cpp:594`, through `TSession.h:188`) | Gui: `read()` (`:64`), from `TSession.cpp:221`, `:239`, `:256` | a sequence lock: relaxed stores and loads, a release and an acquire fence (`:50`, `:80`), a release store and an acquire load of the sequence | fits none: a sequence lock (fences, relaxed fields, the reader retries) | kept |
| `TRealTimeAtomic<T>::RtSide::value` (`src/audioruntime/TRealTimeValue.h:121`); 3 instances: `m_muteGainTarget`, `m_pan`, `m_panChannels` (`src/core/TAudioProcessingNode.h:86`, `:93`, `:95`) | the audio thread's copy of a value the GUI sets | Rt: `StoreChange::apply_in_audio_thread()` (`TRealTimeValue.h:128`), applied in `run_cycle()` (`TAudioDevice.cpp:300`) | Rt: `rt_value()` (`TRealTimeValue.h:111`), from `TAudioProcessingNode.cpp:52`, `:97`, `TAudioProcessingNode.h:59` | store, load: relaxed | `TCrossThreadValue<T, RT>` with `publish()` and `my_value()`; ordering changes (the store becomes release). In `src/` only the audio thread touches it | kept |

## drivers

| atomic (file:line) | for | writer(s) | readers | operations | form | kept/removed |
|---|---|---|---|---|---|---|
| `TAudioDriver::m_captureFrameLatency` (`src/audioruntime/TAudioDriver.h:115`) | the measured capture latency | per driver: JACK: JACK's latency callback, a non-real-time JACK thread without a role (`TJackDriver.cpp:281`, relaxed); PipeWire: Rt (`TPipeWireDriver.cpp:352`, relaxed); every driver at setup, on the GUI thread before its callbacks run: implicit stores (`TJackDriver.cpp:105`, `TPipeWireDriver.cpp:88`, `TAlsaDriver.cpp:136`) | Gui: `get_capture_latency_frames()` (`TAudioDriver.h:94`, `TJackDriver.cpp:286`, `TPipeWireDriver.cpp:314`) from `TSheet.cpp:992`, `Pages.cpp:1121`; Rt (`TPipeWireDriver.cpp:325`, `:350`); implicit loads at setup (`TJackDriver.cpp:143`, `TAudioDriver.cpp:108`, `:114`, `TAlsaDriver.cpp:1607`, `:1613`, `TPipeWireDriver.cpp:244`, `:250`, `TPortAudioDriver.cpp:334`, `:344`, `TCoreAudioDriver.cpp:552`) | stores, loads: relaxed, and seq_cst where implicit | fits none: JACK's writer has no role. (a) would fit PipeWire (Rt) and the drivers that set it only at setup (Gui) | kept |
| `TAudioDriver::m_playbackFrameLatency` (`TAudioDriver.h:116`) | the measured playback latency | as above: JACK `TJackDriver.cpp:301`; PipeWire `TPipeWireDriver.cpp:351`; setup (`TJackDriver.cpp:105`, `TPipeWireDriver.cpp:88`, `TAlsaDriver.cpp:137`) | Gui (`TAudioDriver.h:88`, `TJackDriver.cpp:306`, `TPipeWireDriver.cpp:306`, `TAlsaDriver.cpp:1592`) through `TAudioDevice.cpp:1176-1197`, from `TSession.cpp:256`, `TSheet.cpp:993`, `Pages.cpp:1122`; Rt (`TPipeWireDriver.cpp:324`, `:349`); `TCoreAudioDriver.cpp:556` | as above | fits none, as above | kept |
| `TJackDriver::m_latencyReferencePort` (`src/audioruntime/TJackDriver.h:81`) | the output port JACK's playback latency is read from | Gui: `add_channel()` (`TJackDriver.cpp:147`, release, once per driver, after its own relaxed check at `:146`) | JACK's latency callback thread (`:294`, acquire) | load relaxed by the writer, store release, load acquire | `TCrossThreadValue<jack_port_t*, GUI>`; ordering same | kept |
| `TJackDriver::m_captureLatencyReferencePort` (`TJackDriver.h:82`) | the input port for the capture latency | Gui (`TJackDriver.cpp:150`, after `:149`) | JACK's latency callback thread (`:274`) | as above | `TCrossThreadValue<jack_port_t*, GUI>`; ordering same | kept |
| `TJackDriver::m_readyAtFrame` (`TJackDriver.h:116`) | the frame Traverso is ready to roll at, for JACK's sync callback | Rt: `process_callback()` (`TJackDriver.cpp:333`, release) | JACK's sync callback (`:355`, acquire); its thread differs per JACK version (comment at `:345-351`) | store release, load acquire | `TCrossThreadValue<std::int64_t, RT>`; ordering same | kept |

## waveform

| atomic (file:line) | for | writer(s) | readers | operations | form | kept/removed |
|---|---|---|---|---|---|---|
| the static `writers` in `TPeakStream::open()` (`src/waveform/TPeakStream.cpp:77`) | a unique number per part file | every thread that opens a peak stream: Io (peak builds, a recording's peaks); legacy `QThread`s without a role (`TAudioFileCopyConvert`, `TAudioFileMerger`, T225) | the same threads (the fetch_add's result) | fetch_add seq_cst (default) | fits none: one counter that threads of several roles add to; a read-modify-write shared by all | kept |
| `TPeakStream::m_writtenFrames` (`src/waveform/TPeakStream.h:130`), a `TCrossThreadUnresolved` (T225) | the frames written to the peak file so far | per instance: Io for a recording, a legacy `QThread` without a role for an import or a merge (`TPeakStream.cpp:240`, release) | Gui: the waveform (`TPeakStream.h:53`, acquire) | store release, load acquire | fits none today: one writer per instance, but the legacy thread has no role. (a) once the copy and the merge run on io | kept |
| `TPeakStream::m_published` (`TPeakStream.h:131`), a `TCrossThreadUnresolved` (T225) | the peak file is in place | as above (`TPeakStream.cpp:318`, release) | any (`TPeakStream.h:66`, acquire; also the writer itself, `TPeakStream.cpp:61`, `:282`) | store release, load acquire | fits none today, as above | kept |
| `evicting` in the peak cache's state (`src/waveform/TPeakCache.cpp:31`), a `TCrossThreadUnresolved` (T224) | one eviction at a time | the caller of `evict_later()`: `exchange(true)` (`TPeakCache.cpp:246`); callers `TPeakBuildService.cpp:48` and `TBufferedAudioStreamWriter.cpp:114` (threads not verified, see below); a job of `QThreadPool::globalInstance()`: store false (`:251`) | the exchange | exchange, store: seq_cst (default) | fits none: a guard taken by whoever comes first (exchange), two writers | kept |
| `TPeakBuildTask::m_cancelled` (`src/waveform/TPeakBuildTask.h:104`) | a build is cancelled | already `TCrossThreadValue<bool, IO>` (`publish()` at `:73`) | `observe()` (`TPeakBuildTask.cpp:142`) | release/acquire | converted in 9f | kept |

## support

| atomic (file:line) | for | writer(s) | readers | operations | form | kept/removed |
|---|---|---|---|---|---|---|
| `TLog::s_level` (`src/support/TLog.h:192`, defined `TLog.cpp:26`) | the log level | Gui: `set_level()` (`TLog.cpp:132`) from `main()` (`Main.cpp:117`), before the log starts and before any other thread | any thread: `level()` (`TLog.h:80`) | store, load: relaxed | `TCrossThreadValue<TLogLevel, GUI>`; ordering changes (every log call's level check becomes an acquire load) | kept |
| `TLogThreadBuffer::state` (`TLog.cpp:37`), one per slot | the slot is free, owned or released | any thread that claims a slot: compare-exchange (`:99`); the owning thread at its end: store release (`:66`); the drain thread: store Free (`:437`) | any claiming thread (`:95`); the drain (`:401`) | load relaxed, compare-exchange acq_rel, stores release | fits none: a compare-exchange, writers of any thread | kept |
| `TLogThreadBuffer::head` (`TLog.cpp:38`) | where the owning thread writes next | the owning thread (`:199`, release); the drain resets it once the owner ended (`:429`) | the owner (`:178`, relaxed); the drain (`:406`, acquire) | load relaxed, store release, load acquire | fits none: the writer is the thread that owns the slot, of any role (two Io jobs share a role); the drain thread has no role | kept |
| `TLogThreadBuffer::tail` (`TLog.cpp:39`) | where the drain reads next | the drain thread, a `std::thread` without a role (`:412` release, `:430` reset) | the owner (`:179`, acquire); the drain (`:405`) | store release, loads | fits none: the writer has no role | kept |
| `TLogThreadBuffer::dropped` (`TLog.cpp:40`) | records the owner dropped | the owner: `fetch_add` (`:180`); the drain: reset (`:431`) | the drain (`:414`) | fetch_add, store, load: relaxed | fits none: two writers, one without a role | kept |
| `TLogThreadBuffer::named` (`TLog.cpp:41`) | the slot's thread name is set | the owner (`:155`, release); the drain: reset (`:435`) | the owner (`:150`); the drain and the fatal-message path (`:323`, acquire) | store release, loads relaxed and acquire | fits none: two writers, one without a role | kept |
| `s_claimed` (`TLog.cpp:53`) | the highest slot ever claimed | any claiming thread: compare-exchange loop (`:101`) | the drain (`:397`, acquire) | compare-exchange acq_rel, loads | fits none: a compare-exchange by any thread | kept |
| `s_unclaimedDropped` (`TLog.cpp:54`) | records dropped while no slot was free | any thread: `fetch_add` (`:175`); the drain: `exchange(0)` (`:441`) | the drain | fetch_add, exchange: relaxed | fits none: writers of any thread, and an exchange | kept |
| `s_running` (`TLog.cpp:305`) | the drain thread runs | Gui: `start()` (`:560`), `stop()` (`:575`), from `Main.cpp:155`, `:201`, `:259`, and the static `TLogShutdown` at exit (`:316-318`, the main thread) | the drain (`:488`, acquire); Gui (`:536`, `:572`) | store release, load acquire | `TCrossThreadValue<bool, GUI>`; ordering same | kept |
| `s_stderr` (`TLog.cpp:306`) | the log goes to stderr too | Gui: `start()` (`:539`); `set_stderr()` (`:567`, no caller in `src/`) | the drain (`:340`); any thread on the fatal-message path | store, load: relaxed | `TCrossThreadValue<bool, GUI>`; ordering changes | kept |
| the name table `names()` (`src/support/TObjectId.cpp:46-48`), one array | an id kind's name for the log | Gui: `register_tag()` (`TObjectId.cpp:65`, release) from `register_object_id_names()` (`Traverso.cpp:52`, at start-up) | any thread: `name_of()` (`:75`), the assert in `from_owner()` (`:70`), acquire | store release, load acquire | an array of `TCrossThreadValue<const char*, GUI>`; ordering same | kept |
| the flag table `from_owner_flags()` (`TObjectId.cpp:57-59`), one array | an id kind is made from its owner | Gui: `register_tag()` (`:64`, relaxed, before the name's release) | any thread: `from_owner()` (`:71`, relaxed) | store, load: relaxed | an array of `TCrossThreadValue<bool, GUI>`; ordering changes | kept |
| `RingBufferNPT::write_ptr` (`src/support/RingBufferNPT.h:124`) | a single-producer ring: where the producer writes | per instance: the spectral meter: Rt (`SpectralMeter.cpp:159-160`, from `TProject::process()`); CoreAudio's input ring: the input callback (`TCoreAudioDriver.cpp:740`); `reset()`/`set()` (`RingBufferNPT.h:60`, `:66`, "not thread safe") | the consumer: Gui for the meter (`SpectralMeter.cpp:172-213`); CoreAudio's output callback (`TCoreAudioDriver.cpp:644`) | store, load: seq_cst (default) | (a) for the role, but its accesses stay seq_cst: unsure under release/acquire (see "seq_cst uses"); not verified for CoreAudio (its callback threads have no role) | kept |
| `RingBufferNPT::read_ptr` (`RingBufferNPT.h:125`) | where the consumer reads | the consumer (`RingBufferNPT.h:83`, `:163`); CoreAudio's input callback, the producer, also moves it when the ring is full (`TCoreAudioDriver.cpp:738`) | the producer (`:94`, `:109`, `:214`, `:253`) | store, load: seq_cst (default) | fits none: CoreAudio's instance has two writers; (a) would fit the meter (Gui) | kept |

## dsp

| atomic (file:line) | for | writer(s) | readers | operations | form | kept/removed |
|---|---|---|---|---|---|---|
| `s_lockFailureHandler` (`src/dsp/TChannelBuffer.cpp:22`) | who to tell that memory could not be locked | Gui: `set_memory_lock_failure_handler()` (`:37`) from `TInformUser`'s constructor (`TInformUser.cpp:73`) | every thread that makes a locked buffer (`:29`): Gui, Io (rings made at a seek), JACK's notification thread (T184's resize) | store, load: seq_cst (default) | fits none: half of a handshake with `s_lockFailed`, which needs seq_cst (see "seq_cst uses"); the writer "Gui" not verified | kept |
| `s_lockFailed[2]` (`TChannelBuffer.cpp:23`) | a kind of lock failure happened | every thread that makes a locked buffer: `exchange(true)` (`:50`) | Gui (`:39`) | exchange, load: seq_cst (default) | fits none: an exchange by threads of several roles | kept |
| `s_lockFailureTold[2]` (`TChannelBuffer.cpp:24`) | that failure was told once | every thread that calls `tell_lock_failure()`: `exchange(true)` (`:30`) | the exchange | exchange seq_cst | fits none: an exchange by threads of several roles | kept |

## Atomics with default ordering

These use no `memory_order` argument (seq_cst; `operator=` and implicit loads included):
- `TIOScheduler`: `m_stopRequested` (`TIOScheduler.cpp:127`, `:178`, `:288`); `m_outputRate` store (`:1125`); `m_resampler` store (`:1118`); `m_resamplerChanged` (`:646`, `:1119`); `m_stepTime` exchange (`:1095`); `m_lowestBufferFill`, `m_lowestWriterFill` exchanges (`:1107`, `:1113`).
- `TIOStream::m_generation` (`TIOStream.h:167`, `:170`).
- `TSheet`'s three flags (`TSheet.h:212-227`); `TSession::m_transportRolling` (`TSession.h:163`, `:166`).
- `TBufferedAudioStreamStatus::m_syncStatus` (`TBufferedAudioStreamStatus.h:45`, `:52`, `:57`, `:60`, `:70`).
- `TAudioDevice`: `m_runAudioThread` (`TAudioDevice.cpp:155`, `:416`, `:664`, `:949`, `:974`, `:985`, `TAudioDevice.h:281`); `m_xrunCount` (`:161`, `:380`, `:949`); `m_processCallBackCpuTime` (`:162`, `:894`); `m_isRealTime` stores (`:165`, `:506`, `:516`); `m_xrunStorm` (`:381`, `:973`, `:980`).
- `TAudioDeviceClient::m_connected` (`TAudioDeviceClient.h:44`, `:58`).
- `TAudioDriver`'s two latencies, implicit stores and loads: `TAlsaDriver.cpp:136-137`, `:1607`, `:1613`; `TPipeWireDriver.cpp:88`, `:244`, `:250`; `TJackDriver.cpp:105`, `:143`; `TAudioDriver.cpp:108`, `:114`; `TPortAudioDriver.cpp:334`, `:344`; `TCoreAudioDriver.cpp:552`, `:556`.
- `TPeakStream.cpp:77` (fetch_add); the peak cache's `evicting` through `TCrossThreadUnresolved::exchange()` and `store()` (`TPeakCache.cpp:246`, `:251`).
- `TChannelBuffer.cpp:29`, `:30`, `:37`, `:39`, `:50`.
- `RingBufferNPT`: every access (`RingBufferNPT.h:60-253`).
- The messenger (allow-list): `TRealTimeMessenger.h:247`, `TRealTimeMessenger.cpp:34`, `:86`, `:94`, `:139`.

## Fits none

| atomic | reason |
|---|---|
| `TIOScheduler::s_handOverFence` | a release fetch_add (`add()` is relaxed); a static every scheduler thread writes |
| `TIOScheduler::m_stepTime` | the GUI takes and zeroes it: an exchange, a second writer |
| `TIOScheduler::m_outputRate`, `m_bufferSize` | a second writer: JACK's notification thread, through the direct connection at `TProject.cpp:143` (T184) |
| `TIOScheduler::m_resamplerChanged` | io takes the flag: an exchange, two writers |
| `TIOScheduler::m_lowestBufferFill`, `m_lowestWriterFill` | the GUI resets them: an exchange, two writers |
| `TIOGroup::m_transportLocation` | the writer alternates at every seek (Rt, then Io, then Rt) |
| `TIOGroup::m_seekRequested` | io takes the flag: an exchange |
| `TIOGroup::m_seeking` | an exchange and two writers |
| `TIOGroup::m_playing` | two writer roles; which one writes depends on the driver |
| `TSheet::m_isSeeking`, `m_transportLocateRequested`, `m_transportStopRequested`, `TSession::m_transportRolling` | two writer roles: the GUI without JACK, the audio thread with JACK |
| `TSheet::m_runStartPending` | an exchange, and a store from either role (T224) |
| `TBufferedAudioStreamStatus::m_syncStatus` | writers of three roles |
| `TBufferedAudioStreamWriter::m_isRecording` | two writers (T223) |
| `TAudioDevice::m_processCallBackCpuTime` | the GUI takes and zeroes it: an exchange |
| `TAudioDevice::m_xrunStorm` | an exchange, and writers of several threads |
| `TAudioDevice::m_runAudioThread`, `m_xrunCount` | writers of several threads, one of them JACK's notification thread |
| `TAudioDevice::m_isRealTime` | two writers, one of them JACK's freewheel callback |
| `TAudioDeviceThread::watchdogCheck` | two writers, one a `QThread` without a role |
| `TRealTimeTransportPosition` (six fields) | a sequence lock: fences, relaxed fields, a reader that retries |
| `TAudioDriver::m_captureFrameLatency`, `m_playbackFrameLatency` | JACK's writer is its latency thread, which has no role |
| `TPeakStream.cpp:77` `writers` | one counter that threads of several roles add to |
| `TPeakStream::m_writtenFrames`, `m_published` | the legacy copy and merge threads have no role (T225) |
| the peak cache's `evicting` | a guard: an exchange by whoever comes first (T224) |
| `TLogThreadBuffer::state`, `s_claimed` | a compare-exchange by any thread |
| `TLogThreadBuffer::head` | the writer is the slot's thread, of any role; the drain resets it |
| `TLogThreadBuffer::tail`, `dropped`, `named`, `s_unclaimedDropped` | the drain thread writes them, and it has no role (`dropped`, `named`, `s_unclaimedDropped`: also a second writer) |
| `RingBufferNPT::read_ptr` | CoreAudio's producer also moves it |
| `s_lockFailed`, `s_lockFailureTold` | an exchange by threads of several roles |

No atomic outside rtmemory fits (b) as the work order defines it (one change of writer). `TIOGroup::m_transportLocation` and `TLogThreadBuffer::head` change writer more than once.

## Not verified

- **JACK's threads.** That `_bufsize_callback` runs on JACK's notification thread comes from T184 (`doc/status.md`), not from a run here. Which thread runs the freewheel callback (`TJackDriver.cpp:402`) and the sync callback (`:353`) was not checked.
- **CoreAudio and PortAudio.** Not built here; the threads of their callbacks (`RingBufferNPT`'s CoreAudio instance, the latencies, `xrun()` from `TCoreAudioDriver.cpp:634`, `:715`) are read from the code only.
- **The destructor's thread.** That `~TIOScheduler()` runs on the GUI thread (the owner, Traverso) was taken from the comments (`TIOScheduler.cpp:121-125`), not traced to the delete.
- **The peak cache's callers.** The threads of `TPeakBuildService.cpp:48` (a build's result) and `TBufferedAudioStreamWriter.cpp:114` (`finish_file()`) were not traced.
- **Start-up order.** That `register_object_id_names()` (`Traverso.cpp:52`) and `TLog::set_level()` run before any other thread starts was not traced. `from_owner()` in Release has no acquire (its acquire load sits in a `Q_ASSERT`), so it relies on that order.
- **Tests as writers.** Only the tests named in the rows were checked. A test that writes from a thread without a role would fail a role assert after a conversion; not searched.
- **`TRealTimeAtomic`'s readers.** `rt_value()` only asserts "not the GUI thread"; that no io thread reads it was taken from the three callers in `TAudioProcessingNode`, not from every path.
- **Kept or removed for `TIOGroup::m_recording` and `m_idleLimit`:** a design question of 10b now (Remon, 2026-11-29).
- **Seen, out of scope:** `TJackDriver::m_running` is a `volatile size_t` that JACK's shutdown callback writes (`TJackDriver.cpp:394`) and other threads read: shared across threads without an atomic. `src/traverso/Main.cpp:62` is a `volatile sig_atomic_t` for a signal handler, which is correct as it is.

## seq_cst uses: does release/acquire keep their meaning?

**What this section is for:** Remon's rule of 2026-11-29. A use that is seq_cst now (the default ordering) stays seq_cst until Fable shows it has no "store mine, then load theirs" pattern. That pattern is a store to one atomic followed by a load of another, mirrored on the other thread (a Dekker pattern), or a flag followed by a check before sleeping. Release and acquire do not keep that order. The Release assembly comparison does not cover it.

**Where it comes from:** Fable's check of 2026-11-29, a reading of the code on both threads; nothing was built. Line numbers are relative to `src/`.

**The counts:** 28 of the 69 atomics have a seq_cst access.

| verdict | count |
|---|---|
| release/acquire keeps its meaning | 20 |
| needs seq_cst | 2 (`s_lockFailureHandler`, `s_lockFailed[2]`) |
| unsure, so seq_cst stays | 6 (`TSheet`'s three transport flags, `TSession::m_transportRolling`, `RingBufferNPT`'s `write_ptr` and `read_ptr`) |

Eleven have a seq_cst read-modify-write whose result matters. Only `s_lockFailed`'s exchange needs seq_cst; the others only need to stay one atomic read-modify-write.

**Needs seq_cst: the lock-failure handshake** (`dsp/TChannelBuffer.cpp:22-23`, its contract at `dsp/TChannelBuffer.h:63-67`).
- Thread A, whoever makes `TInformUser` (`core/TInformUser.cpp:73`): stores the handler (`:37`), then loads `s_lockFailed[k]` (`:39`).
- Thread B, any thread that makes a locked buffer: exchanges `s_lockFailed[k]` to true (`:50`), then loads the handler (`:29`, through `:58`).
- seq_cst makes sure at least one of them sees the other, and `s_lockFailureTold` makes it once.
- Under release/acquire both can miss: the log line is written, the user is never told, and every later failure of that kind returns early (`:50-52`).
- It can happen on x86, and not only at start-up: `TInformUser` is a function-local static, made at the first `tInformUser()` call while io threads make rings.
- All four accesses (`:29`, `:37`, `:39`, `:50`) stay seq_cst.

**Unsure: the four transport flags** (`core/TSheet.h:202-204`, `core/TSession.h:155`).
- **The pattern is there**, in two shapes: one with JACK not the transport master, and one with JACK as master.
  - In the first, the GUI stores the seek and locate flags and then loads rolling; the audio thread stores rolling and the stop flag and then loads the locate flag in the next cycle.
  - In the second, the same happens between `seek_finished()` on the GUI and `transport_control()` on the audio thread.
- **No new wrong end state could be shown:** the stale stop request it allows is reachable under seq_cst too.
- **Why the verdict stays unsure:** the flags are one state machine with plain companions (`m_resumeTransport`, `m_seekTransportLocation`) that no flag orders.
- **Decided with:** the transport-state work (T134, one writer per field).
- **What does hold under release/acquire:** "the audio thread reads no clip while the song seeks" (`core/TBufferedAudioStream.cpp:91-102`).

**Unsure: `RingBufferNPT`** (`support/RingBufferNPT.h:124-125`).
- **The pattern:** each side stores its own index and then loads the other's.
- **What release/acquire would change:** both sides can see a stale value at once, so each under-estimates (less room, less data).
- **For the spectral meter that is harmless:** nobody waits.
- **Until Remon decides** whether "each side only under-estimates and nobody waits" counts as shown, seq_cst stays.

**The 20 that keep their meaning:**
- io: `m_stopRequested`, `m_stepTime`, `m_outputRate`, `m_resampler`, `m_resamplerChanged`, `m_lowestBufferFill`, `m_lowestWriterFill`, `TIOStream::m_generation`;
- core: `m_syncStatus`;
- audioruntime: `TAudioDevice`'s `m_runAudioThread`, `m_xrunCount`, `m_processCallBackCpuTime`, `m_isRealTime`, `m_xrunStorm`; `TAudioDeviceClient::m_connected`; the two latencies;
- waveform: `writers`, `evicting`;
- dsp: `s_lockFailureTold[2]`.

The messenger's atomics with default ordering, on the allow-list, also keep their meaning.

**Holds while:** `m_stopRequested`'s read stays behind the wake (`TIOScheduler.cpp:178`, after `wait_and_take_all()`).

## Recurring patterns among "fits none"

The 46 atomics that fit no form, by pattern (Fable, 2026-11-29). Remon asked for named forms for the first three, proposed later with the uses each would cover.

| pattern | count | atomics |
|---|---|---|
| a meter the reader takes and zeroes | 5 | `m_stepTime`, `m_lowestBufferFill`, `m_lowestWriterFill` (a minimum, reset to 100), `m_processCallBackCpuTime`, `s_unclaimedDropped` |
| a one-shot event | 7 | `m_resamplerChanged`, `m_seekRequested`, `m_transportLocateRequested`, `m_transportStopRequested`, `m_runStartPending`, `m_xrunStorm`, `watchdogCheck` |
| a first-comes guard | 5 | `m_seeking`, `evicting`, `TLogThreadBuffer::state`, `s_lockFailed`, `s_lockFailureTold` |
| a sequence lock | 6 | the transport position's fields |
| other | 23 | below |

The 23 "other", in kinds:
- **More than one writer thread (8):** plain state or a setting with more than one writer thread, `m_outputRate`, `m_bufferSize`, `m_playing`, `m_isSeeking`, `m_transportRolling`, `m_syncStatus`, `m_runAudioThread`, `m_isRealTime`.
- **One writer, only the role is missing (5):** the two latencies, `m_writtenFrames`, `m_published`, `tail`.
- **One writer at a time, handed over (5):** `m_transportLocation`, `head`, `dropped`, `named`, `m_isRecording`.
- **A counter by read-modify-write from several threads, whose result is used (3):** `writers`, `s_claimed`, `m_xrunCount`.
- **A fence only (1):** `s_handOverFence`.
- **A ring index with a second writer (1):** `read_ptr`.

## Corrections from Fable's check (2026-11-29)

The rows above stand. These corrections come from Fable's check:

- **`m_isSeeking`, `m_transportLocateRequested`:** a third writer, JACK's notification thread. It runs `TSheet.cpp:647`, and with JACK not slaved goes on through `TSheet.cpp:1148` and `TAudioDevice.cpp:1137-1153` to the stores at `TSheet.cpp:868` and `:872`.
- **The four transport flags:** "with JACK / without JACK" should read "JACK as transport master (`jackslave`, `TJackDriver.cpp:435`) / otherwise". With JACK not master, the reads at `TSheet.cpp:815` and `:863` run on the GUI thread or that JACK thread.
- **`m_syncStatus`:** two more writers, `TBufferedAudioStreamReader.cpp:189` (`init()`, a silent source) and `TBufferedAudioStream.cpp:254` (`retire()`, the scheduler thread).
- **`evicting`:** a third caller, `TProjectManager.cpp:78`.
- **`writers`:** the fetch_add is at `TPeakStream.cpp:80`; `:77` is the declaration.
- **The latencies:** `TJackDriver.cpp:143` is in `add_channel()`, which also runs while JACK runs (`:153`), not only at setup.
- **`m_isRecording` (T223):** the GUI writes it once at the start and io once at the end of input. That is one change of writer; nothing follows from it under decision 1A.
- **`m_generation`:** `add()` is a relaxed fetch_add, one step weaker than publish. That is fine here, because nothing rides on the count.

