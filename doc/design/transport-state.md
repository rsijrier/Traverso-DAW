<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Transport state: one writing thread per field (T134)

## 1. Overview: every field, its writers and readers (2026-11-08)

Work order "transporttoestand, één schrijvende thread per toestand", step 1.
Read in the code of branch `audio-recorder` at c7ec8b4a (commit 3 of that
branch, d4b4c4d4, already puts the GUI's stop, start and locate through
the queue). Nothing run. Since 2026-11-09 those transport commits are off
`audio-recorder` and kept on the branch `audio-recorder-queue` (d4b4c4d4,
and the interim locate fix 9f6cf22c): "commit 3", "the interim fix" and
the line numbers below are of that branch, which T134 starts from. Threads: **GUI**; **RT** (the audio thread,
including tasks the GUI posts, which run there); **JACK** (JACK's process
or sync callback: the audio thread too, but its own entry); **IO** (the
read scheduler thread); **worker** (the messenger's worker thread).

### TSession (`TSession.h:147-150`)

| Field | Kind | Written by | Read by |
|---|---|---|---|
| `m_transportRolling` | `atomic<bool>`, seq_cst | RT: `start_transport_rolling()` (`TSheet.cpp:983`), stop in `process()` (`:543`), `rt_inititate_seek()` (`:939`). Constructor (`TSession.cpp:75`) | RT: `process()`, `transport_control()`, the posted tasks. GUI: `start_transport()` toggle (`:759`), `transport_control_from_gui()` (`:859, :881`), `set_recordable()` (`:707`), `get_transport_location()` and `get_heard_transport_location()` (`TSession.cpp:278-304`), `TProject::is_recording()`, `Traverso.cpp:152-156`, views |
| `m_transportLocation` | `TTimeRef`, plain | RT: `process()` adds the cycle (`:581`). **GUI**: `seek_finished()` (`:951`). Constructor | RT: `process()`, `transport_control()` (`:785, :806`), tasks (`:868, :886`), logs. GUI: `get_transport_location()` when stopped and not seeking (`TSession.cpp:284`), `start_transport()` passes it to `transport_stop()` (`:761`), `audiodevice_params_changed()` (`:636`), logs. **Two writers, plain** |
| `m_seekTransportLocation` | `TTimeRef`, plain | RT only since commit 3: `initiate_seek_start()` (`:920`), from a task or JACK | RT: `rt_inititate_seek()` (`:944`). GUI: `seek_finished()` (`:951`), `get_transport_location()` while seeking (`TSession.cpp:284, 304`), `get_seek_transport_location()`. Plain, read across threads |
| `m_rtTransportPosition` | seqlock (`TRealTimeTransportPosition.h`) | RT: `publish_transport_position()` in `process()`, only while rolling (`:572-578`) | GUI: `get_transport_location()` while rolling, `get_heard_transport_location()` |
| `m_workLocation` | plain | GUI (`TSheet.cpp:224, 438`) | GUI. Not transport state of the audio thread |

### TSheet (`TSheet.h:219-251`)

| Field | Kind | Written by | Read by |
|---|---|---|---|
| `m_isSeeking` | `atomic<bool>`, seq_cst | RT: `initiate_seek_start()` (`:916`). **GUI**: `seek_finished()` (`:953`). `init()` (`:136`) | RT: `process()` (`:528`), `transport_control()` (`:810`, the JACK poll), `initiate_seek_start()` (`:911`). GUI: `get_transport_location()`, views |
| `m_transportLocateRequested` | `atomic<bool>` | RT: `initiate_seek_start()` (`:922`), `rt_inititate_seek()` (`:940`). `init()` | RT: `process()` (`:522`) |
| `m_transportStopRequested` | `atomic<bool>` | RT: `stop_transport_rolling()` (`:1000`), `process()` (`:544`). `init()` | RT: `process()` (`:537`) |
| `m_runStartPending`, `m_rtRunStart` | atomic, plain | RT (`:982`, `:569-570`) | RT. One writer already |
| `m_resumeTransport` | plain `bool` | RT: `rt_inititate_seek()` (`:936`). **GUI**: `seek_finished()` (`:965, :970`). Constructor (`:193`) | GUI: `seek_finished()` (`:959, :968`). Two threads, plain |
| `m_isRecording` (record mode) | plain `bool` | GUI: `set_recordable()` -> `set_recording(…, false)` (`:715, :722`), `transport_control_from_gui()` at a stop (`:861`). **JACK**: `transport_control(Stopped)` (`:791`). Constructor | GUI: `is_recording()` everywhere (start, prepare, widgets, close checks). JACK: `transport_control(Starting)` (`:814`). Two writers, plain |
| `m_prepareRecording` | plain `bool` | JACK: `transport_control(Starting)` (`:817`). GUI/JACK: `set_recording(false)` (`:1009`) | JACK (`:816`) |
| `m_readyToRecord` | plain `bool` | GUI: `prepare_recording()` (`:1050`), `set_recording(false)` (`:1008`; also from JACK). Constructor | JACK: `transport_control(Starting)` (`:830`). GUI: `seek_finished()` (`:959`) |
| `m_ioGroup` (`TIOGroup`) | atomics (`TIOGroup.h:67-74`) | `m_transportLocation`: RT (`:582`). `m_seekLocation`, `m_seekRequested`, `m_seeking` = true: RT only (`request_seek()` in `rt_inititate_seek()`, `:944`). `m_seeking` = false: **IO** (`TIOScheduler::finish_seeks()`, `TIOScheduler.cpp:296`, relaxed). `m_playing`: RT (`:546, :784, :804, :867`, the stop task, `:984`); GUI before commit 3. `m_recording`: GUI (start/finish of takes) | IO thread (the scheduler); RT for nothing yet |

The "seek done" event today: IO sets `TIOGroup::m_seeking` false and emits
`seekFinished` (`TIOScheduler.cpp:295-297`), queued to the GUI
(`TSheet.cpp:153-157`), which runs `seek_finished()`: takes the location,
clears `m_isSeeking`, splits takes or resumes the transport through the
queue. The resume of a seek during playback therefore waits for the GUI
thread.

### TAudioDevice and the drivers

| Field | Kind | Written by | Read by |
|---|---|---|---|
| `TAudioDevice::m_transportControl` | plain struct (`TAudioDevice.h:233`) | GUI: `transport_start/stop/locate()` (`TAudioDevice.cpp:1117-1161`) | GUI, synchronously: `TSheet::transport_control()` -> `transport_control_from_gui()` copies state and location before it posts. One thread |
| `TJackDriver::m_transportControl` | plain struct | JACK (`TJackDriver.cpp:313-318`) | JACK, synchronously: `TAudioDevice::transport_control()` -> clients. One thread |

### Where one field has more than one writing thread

1. `m_transportLocation`: RT (every cycle) and GUI (`seek_finished()`).
2. `m_isSeeking`: RT (set) and GUI (clear in `seek_finished()`).
3. `m_resumeTransport`: RT (set) and GUI (clear).
4. `m_isRecording`: GUI and JACK; `m_readyToRecord`, `m_prepareRecording`
   follow it through `set_recording()`.
5. `TIOGroup::m_seeking`: RT or GUI set it, IO clears it; that one is by
   design (request and answer) and atomic.

Reads across threads of plain fields: `m_seekTransportLocation` (RT writes,
GUI reads), `m_transportLocation` (both), `m_resumeTransport`,
`m_isRecording`, `m_readyToRecord`.

### What the existing design already has

- **The JACK poll.** `transport_control(Starting)` runs in the audio thread
  and returns false while `is_seeking()` (`:810-812`); JACK asks again next
  cycle. The audio thread decides when to roll on, no GUI hop.
- **Request and answer through an atomic.** `TIOGroup::request_seek()` /
  `m_seekRequested` (release) for the request, `m_seeking` cleared by the
  scheduler for the answer: the answer exists already, only nobody in the
  audio thread reads it.
- **Actual state to the GUI.** `TRealTimeTransportPosition` (seqlock), published
  only while rolling.
- **Requested state to the audio thread.** The queue (commit 3).

## 2. Design questions (2026-11-08)

### 2.1 Seek done: `TIOGroup::m_seeking` (Remon's answer)

No new atomic. The scheduler clears `m_seeking` when the group's last
stream sought (`TIOScheduler::finish_seeks()`, `TIOScheduler.cpp:294-297`;
a group without streams finishes in the next pass, `:354-362`). The audio
thread reads it at the start of `TSheet::process()` while it seeks.

- Memory order: the scheduler stores `false` with **release** (relaxed
  today), the audio thread loads with **acquire**. Advice: so the audio
  thread sees everything the scheduler did before it, whatever the streams'
  own ordering; it costs nothing on x86 and little on ARM.
- `TIOGroup` gets a read for it (`seek_done()` or `is_seeking()`, a name for
  Remon), audio thread only.
- At seek done the audio thread takes `m_seekTransportLocation` as
  `m_transportLocation`, ends `m_isSeeking`, and plays on if
  `m_resumeTransport`, unless a recording runs (2.4).
- `seekFinished` stays for the GUI (views, `split_takes()` while
  recording); `seek_finished()` no longer writes transport state.

### 2.2 `m_transportLocation` and how the GUI reads it (Remon's answer)

Only the audio thread writes it: every rolling cycle, and at seek done. The
GUI reads the location through `TRealTimeTransportPosition` only, also stopped
and after a seek.

- Today the audio thread publishes only while rolling
  (`TSheet.cpp:572-578`). Options: (a) publish in every cycle, rolling or
  not; (b) publish also at a stop and at seek done. **Advice: (a)**: one
  place, the GUI always reads the newest, one seqlock write per cycle.
- "Until it catches up" needs to know which request the published location
  answers. Options: (a) compare locations (the GUI shows the requested one
  until the published one equals it); (b) a locate number: the GUI counts
  its locates, sends the number with the locate, the audio thread publishes
  the number of the last one it took over. **Advice: (b)**: an order, not a
  value; (a) fails when the audio thread takes another location (a locate
  dropped while a seek runs, a JACK locate) and the GUI waits for ever.
  Consequence: `TTransportPosition` gets a field.
- GUI readers that change: `get_transport_location()` and
  `get_heard_transport_location()` (`TSession.cpp:265-305`),
  `start_transport()`'s stop location (`TSheet.cpp:761`),
  `audiodevice_params_changed()` (`:636`), `request_locate()` (the interim
  fix), the logs. The audio thread's own readers stay.
- The interim fix on `audio-recorder` already carries the request as
  `TRealTimeValue<LocateRequest>` with a number (`TSession::m_requestedTransportLocation`);
  what T134 adds is the answer: the audio thread publishes the number it
  took over in `TTransportPosition`, and `pending` ends there instead of in
  `seek_finished()`.

### 2.3 Record mode at a JACK stop (open)

Today `transport_control(Stopped)` from JACK, in the audio thread, calls
`set_recording(false, true)` (`TSheet.cpp:791`): the audio thread writes
record mode, `m_readyToRecord` and `m_prepareRecording`.

Options:

- **(a) Record mode is requested state only.** The GUI writes it; the audio
  thread reads an `TRealTimeValue<bool>` copy (for JACK's `TransportStarting`,
  `:814`). At a JACK stop the audio thread writes nothing; the GUI turns
  record mode off when it handles `transportStopped`, as the controller's
  stop does at its request. `m_readyToRecord` becomes the same kind (GUI
  writes, `TRealTimeValue` for the audio thread); `m_prepareRecording` the audio
  thread's only.
- **(b) Requested and actual both.** The audio thread keeps an *actual*
  "recording" of its own and sets it false at the stop; the GUI turns its
  requested record mode off when it sees actual off.
- **(c) A JACK stop leaves record mode on.** The user turns it off; a
  JACK start right after records again. Behaviour change for JACK users.

**Advice: (a).** One writer, no second state that says the same, and the
same order as the controller. Consequence: between a JACK stop and the GUI
handling `transportStopped`, a JACK start sees record mode still on and
prepares a recording again (the same window as T129; with (b) the audio
thread would know at once, at the price of two record states).

### 2.4 Cases where behaviour changes

| Case | Today | After |
|---|---|---|
| A seek during a seek | Before `audio-recorder`: the second locate was dropped (`initiate_seek_start()`: "already seeking") | Since the interim fix: the request waits in `m_requestedTransportLocation` and the audio thread starts it when the running seek is done; the last request wins. T134 keeps that |
| A stop during a seek | The stop does nothing while not rolling; `m_resumeTransport` stays set, and after the seek the transport plays on: the stop is lost | The stop task clears `m_resumeTransport` (audio thread only): it stays stopped. A fix |
| Toggle right after a stop | `is_transport_rolling()` is still true until the stop is applied: a second stop | Decides on requested rolling: a start. Right after a start: a stop, also before the audio thread rolls |
| Record+start | Works since the queue: the takes are posted before the start | The same; decided on requested record mode and requested rolling |
| An empty sheet | A seek finishes in the scheduler's next pass (no streams); the GUI resumes | The audio thread resumes at the next cycle after that pass; no GUI hop |
| A seek while playing | Resumes after the GUI handled `seekFinished` (a GUI hop) | Resumes in the audio thread at the first cycle after the seek is done |
| A seek while recording | GUI: `split_takes()`, then the queued start | The same: the audio thread does not resume when a recording runs; it needs to know that (requested record mode as in 2.3 (a), or "takes attached") |
| JACK | `TransportStarting` polls `is_seeking()`, which the GUI clears in `seek_finished()`: JACK waits for the GUI | The audio thread ends `is_seeking` itself: JACK's poll sees it a GUI hop earlier. Record mode as in 2.3 |

### 2.5 How the existing design does this already

- Requested state to the audio thread: the queue (since `audio-recorder`)
  and `TRealTimeValue` for a value both threads read.
- Actual state to the GUI: `TRealTimeTransportPosition`, a seqlock the audio
  thread publishes once per cycle.
- Request and answer between threads: `TIOGroup::request_seek()` /
  `m_seekRequested` (release/acquire) and `m_seeking` cleared by the
  scheduler.
- The audio thread polling for a state instead of waiting for the GUI:
  JACK's `TransportStarting` (`TSheet.cpp:810-812`).
Nothing new is needed but the locate number in `TTransportPosition` (2.2)
(the request itself is already a `TRealTimeValue`, 2.4).
