<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# TAudioRecorder: recording out of TAudioClip (plan, 2026-11-08)

Plan, second version, after Fable's review of the first. It carries
out option B of `take-recorder-concept.md` (the session owns the
recorders) in one branch, without the concept's intermediate step 2.
`recording-session.md` stays as it is: the session, its undo step and
discarding takes do not change.

**Approved (Remon, 2026-11-11):** the isolation of `TAudioRecorder` out of
`TAudioClip`, as on the branch at 4ca77d09 (kdiff3 of the whole branch
against its base 2e5d4f45). Before the merge still: the Fable review of
the commits of 2026-11-11, the runtime test of section 7, the rebase on
master.

## 1. Decisions (Remon, 2026-11-08)

1. The class is called `TAudioRecorder`.
2. The session owns the recorders, at once; no step in which the clip
   starts its own recorder.
3. In the audio thread the track calls its recorder, through an RT value
   that an RT transaction sets, at the place where `TAudioClip::process()`
   does the capture today. The order of the cycle stays the same.
4. The session stays in `TSheet` in this branch. A `TRecordingSession`
   class out of `TSheet` is a later step.

5. Decision A: A4, the clip reads its growing length from the recorder
   (section 4).
6. Decision B, changed the same day: no shared pointer and no stop flag
   (section 5). The transport through the queue that went with it is off
   the branch since 2026-11-09 (decision 10).
7. `TSheet::take_state()` with `None`, `Recording`, `Finishing` instead of
   `is_recording_take()`: the view needs both (section 4). *Replaced by
   decision 11.*
8. A take's clip is not processed while it records or finishes: it does
   not belong in the track's real-time list until its file is open
   (Remon, after the step 2 review). `TRealTimeList` gets a filter for its
   snapshot, with three conditions (Remon): it runs only in the GUI thread
   when the snapshot is built; it reads only GUI state that changes in a
   transaction; `republish()` publishes again when that state changed and
   the list did not. *Replaced by decision 9.*
9. Decision 8 replaced (Remon, 2026-11-09): composition, no filter. The
   take's clip stays in the track's real-time list and holds its recorder
   (`TRealTimeValue<const TAudioRecorder*>`); `TAudioClip::process()` returns
   while it has one, and the clip's length is the recorder's captured
   length. `finish_take()` takes the recorder from the clip in the
   transaction that sets its source. `TRealTimeList` stays as on master.
10. The transport changes go to a branch of their own (Remon,
    2026-11-09, T134): the GUI's transport through the queue,
    `test_transport_order` and the locate fix are taken off this branch
    and kept on `audio-recorder-queue`. The takes end at
    `transportStopped`, as master's did (section 5).
11. Composition up to the view (Remon, 2026-11-09): the view takes the
    clip's recorder (`TAudioClip::recorder()`) and asks it
    (`is_finishing()`); the recorder is a `QObject` and emits
    `finished()` once its clip reads the file (decision 12). What is the recorder's is in the recorder (`peaks()`,
    `file_name()`, the captured length; `TCapturedLength`
    goes; `is_empty()` went 2026-11-18: the written frames are the
    writer's `written_frames()`, read at the end set's reply), the settings read themselves
    (`TRecordingSettings::from_config()`), and `TTrack::rt_input_bus()`
    goes.
12. The recorder is a `QObject` with a signal `finished()` (Remon,
    2026-11-09): the take's end is the recorder's, not the clip's. It is
    deleted with its take when the file is written (`finish_take()`): the
    audio thread let go of it before its writer's input ended (the batch
    that detached it, section 5), not kept until the project closes.

## 2. What moves

From `TAudioClip` (`TAudioClip.h/.cpp`, master 2e5d4f45):

| Today in the clip | Goes to |
|---|---|
| `init_recording()` (`TAudioClip.cpp:632-719`): latency, 5 `config()` reads, the export specification, the writer, DiskIO add | The recorder (writer, latency, count) and the session (settings, source, DiskIO) |
| `process_capture()` (`:612-630`) | `TAudioRecorder::process(context)`, the track puts its input bus in the context |
| `finish_recording()` (`:859-867`) | The session, on `transportStopped` and in `split_takes()` |
| `finish_write_source()` (`:820-857`): peak post-processing, empty-take check, opening the written file, DiskIO swap | The session; the clip opens its file through the existing `set_source_for_clip()` path |
| `m_writer`, `m_captureCompensation`, `m_capturedFrames`, `m_captureRate`, `m_emptyTake`, `m_recordingStatus`, `RecordingStatus`, `recording_state()`, `recordingFinished` | The recorder, or gone (except what decision A keeps) |
| The writer branch of `~TAudioClip()` (`:137-142`) | The session, synchronously at close (section 5) |
| `TAudioTrack::init_recording()` (`TAudioTrack.cpp:186-215`): the take's name (`++m_numtakes`), the input-bus warnings, making the clip | Stays on the track for the name and warnings; the session calls it and makes the recorder |

Stays in the clip: `m_isTake` (the saved `take` attribute) and the read
source of `create_recording_source()`: during the recording the take is
a clip whose source has no file yet. That source counts as valid
(`TBufferedAudioStreamReader.cpp:86-98` sets no error), so the clip must
not be processed until its file is open (the early returns of `:503-512`
today). The clip holds its recorder until its file is open, and
`process()` returns while it does; `finish_take()` takes the recorder
from it in the transaction that sets its source (decision 9). `get_channel_count()` gets its
count from that source (`TBufferedAudioStreamReader.cpp:91`), no longer
from the writer.

Readers that change: `TAudioTrack.cpp:280` (an armed, muted track: its
take is no longer in the clip loop, the recorder runs before the mute
check, as the capture does today), `TSheet.cpp:1033` and `:1140`
(the session asks its recorders), `TAudioClipView.cpp:108, 145, 170,
196, 570` and `ResourcesWidget.cpp:402` (see decision A). Unchanged:
`has_unfinished_takes()` (`TSheet.h:141`, `Traverso.cpp:156`) and
`discard_last_recording()` (`:1086`) read `m_recordingClips`, which the
session keeps.

## 3. Pieces

| Piece | Thread | Role |
|---|---|---|
| `TRecordingSettings` (core, value struct) | GUI | The user's settings, filled once in `prepare_recording()`: file format, WavPack options, latency compensation on/off, extra latency. Every take of one recording gets the same |
| Device facts | GUI | Rate, block size, capture and playback latency: read in every `start_takes()`, also after a seek, so the takes after a rate change are written at the new rate (`recording-session.md` 1.2 and 4) |
| `TAudioRecorder` (core) | GUI + audio | One take: the writer, its peak stream, the frames to drop, `std::atomic<qint64>` captured frames, the rate. `process(context)` runs in the audio thread; the track puts its input bus in the context. *Since `track-process-callbacks.md`: it gets the track's input bus at its creation and is one of its track's process callbacks* |
| `TSheet` (the session) | GUI | Makes recorders and take clips in `start_takes()`, attaches each recorder to its clip and track in the transaction that adds the clips, detaches and finishes them at `transportStopped` and in `split_takes()`, finishes them on the writer's `fileFinished`, drops empty takes, pushes the undo step |
| `TAudioClip` | GUI + audio | The take's clip holds its recorder (`TRealTimeValue`) while it records and finishes: its length from it, `process()` returns; the view gets it through `recorder()`. *Since `track-process-callbacks.md`: a plain pointer, the clip is not in its track's process callbacks while it has one* |
| `TAudioTrack` | audio | `TRealTimeValue` with its recorder; `process()` puts the audio thread's side of its input bus (`m_inputBus.rt_value()`) in the context, not the GUI-side `get_input_bus()` that `process_capture()` reads today (`:614`). *Since `track-process-callbacks.md`: the recorder is one of the track's process callbacks* |

The encoding stays as today: `TExportSpecification`, filled by the
recorder. `TAudioEncodeSettings` gets no new user.

DiskIO: the session adds and removes the writers through
`TSheet::add/remove_audio_source_from_diskio()`; the clip keeps reaching
the sheet for its reader, in `attach_to_sheet()` and when its file is
opened. No new path.

A writer that cannot open its file (`prepare_file()`, today `:696-702`):
that take is not started, its clip is destroyed and the user is told
which track does not record, for every track.

## 4. Decision A: the clip's length while recording

`get_length()` is read in many places during a recording, also where the
waveform is drawn (`TAudioClipView.cpp:819`, the columns end at the
clip's length) and when a project is saved (the resources manager writes
the clip's length at `TProject.cpp:700`, before the sheets; a track skips
a clip of length 0, `TAudioTrack.cpp:96`). The first version's A1 (view
and save ask the session, the clip's end set only at the finish) breaks
both. Two options remain:

- **A3: the session keeps the clip's end current.** A timer in the
  session sets each take's end from its recorder's count, and the
  project lets each sheet do it once more before a save. The clip knows
  nothing of the recording. Cost: a timer in core; every update emits
  `locationChanged`, which makes the view recompute its bounding rect and
  repaint the whole clip (`TAudioClipView.cpp:409-415, 475-488`) unless
  the view skips that for a take; the length moves in timer steps.
- **A4: the clip reads its growing length from the recorder.** The
  session gives the take clip a read-only view of the recorder's count
  (a small value: the atomic, the compensation, the rate). `get_length()`
  uses it while it is set, exactly as today; the session clears it when
  the file is opened. The view, the save and every other reader stay as
  they are.

Proposed: **A4**. It keeps today's behaviour without a timer or view
changes, and the hook is one member. It is not "the clip knows nothing
about recording" of the concept: the clip knows its length can grow.

With A4 the view keeps its own questions: "is this a take that records"
and "is it finished". Since decision 11 the view asks the recorder it got
from the clip (`is_finishing()`) and connects to its `finished()`, as
master's `recording_state()` and `recordingFinished`.

The waveform during the recording: the session gives the clip a
waveform of the recorder's peaks (`set_waveform()`), and keeps the
guarantee of `:792`: no file waveform is built over the recording's part
peak file before post-processing renamed it.

## 5. Decision B: stopping and freeing a recorder

Remon's decisions (2026-11-08, after the step 2 review; they replace the
first version's shared pointer and stop flag; the transport part changed
2026-11-09, decision 10):

- The session owns each recorder as a `std::unique_ptr`; the track and
  the take's clip read it through a `TRealTimeValue`.
- At `transportStopped`, when the audio thread no longer rolls, the
  session detaches the recorders from their tracks and the writers
  finish their files (`TSheet::stop_takes_at_transport_stop()`), from
  the controller and from JACK. Master's takes ended at the same moment.
- A finished recorder is deleted when the audio thread can no longer
  reach it (decision 12, below).

The recorder is called only while the transport rolls (`TSheet::process()`
returns before the tracks). A start before `transportStopped` reached the
GUI thread rolls with the recorders still attached: frames after the stop
go into the ended take (T129), as on master. The fix, every GUI transport
change through the audio thread's queue behind the detach, is T134; it
was tried on this branch and is kept on `audio-recorder-queue`.

A seek the user asks for during a recording is refused (Remon,
2026-11-15). An external locate or the rate change's own seek: the
transport does not roll; detach, the end of the files and the new takes
are one transaction, posted before the start that resumes the transport
(`seek_finished()`).

The audio thread may read a recorder its track or clip let go of in the
cycle before that is applied. The recorder owns its writer. The detach is
one transaction (Remon, 2026-11-15): each track's call graph without its
recorder, and the writers of the takes that ended as one end set
(`TIOTransaction::end_input()`, moved into the transaction's
`after_applied()`). Once the audio thread applied the batch, the delivery
thread posts the end set to io; from then on the scheduler makes each
writer's step due without a tick and gives it the end of input
(`StepInfo::endOfInput`). That step clears the writer's recording state (an
atomic that only its steps act on, T166), writes what is left, closes the
file, and the writer leaves the disk io by itself; the set's reply, after
`transportStopped`, names the writers that finished, and `finish_take()`
deletes each take in the GUI thread at once, since the audio thread let go
of the recorder before the input ended, and the clip lets go of it there.
A write error is an event: the writer's step reports it, and the
scheduler posts one message at the writer's first failure to the session
(`TIOTransaction::on_write_failure()`), before any reply that names the
writer. The session ends that take through the same route and tells the
user which file is incomplete; the other takes record on. When the audio thread's
queue is full the batch's return is dropped and counted: the writers'
inputs never end and the takes stay until the project closes, nothing
reads freed memory (Remon, 2026-11-15: an overflow means a hung computer
or a design error, and shows in the log). The session outlives the audio thread's use of the project: it goes
with its sheet, after the project left the audio device.

At project close while takes finish (`TProject::is_save_to_close()`
refuses only while rolling), `~TSheet` removes each writer from its
scheduler and deletes the recorders, whose writers close the files with
their headers. The
project is off the audio device by then: `TProject::set_project_closed()`
calls `TAudioDevice::remove_client()`, which returns once the audio thread
applied the removal of the project's client (its own transaction's hop,
an event) and the delivery thread delivered what came before it, and
only then does the project delete itself (`audio_device_removed_client()`
-> `deleteLater()`).

## 6. Out of scope

- `TRecordingSession` out of `TSheet` (decision 4).
- T107 (refusing edits on a take that records): this branch gives it one
  question, `TAudioClip::recorder()`. A take removed from its track,
  or a track removed during a recording, keeps today's behaviour (the
  recorder runs on, resp. a gap); both belong to T107.
- The race at the start of a recording (`recording-session.md` 5) and
  stop+play (T129): T134.
- `TBufferedAudioStreamWriter::m_isRecording`, a plain `bool` between the
  GUI and the DiskIO thread: a new task.

## 7. Commits

1. `TRecordingSettings` (user settings once) and the device facts per
   `start_takes()`; the clip reads them instead of `config()` and the
   device. No behaviour change.
2. `TAudioRecorder`, `TAudioTrack`'s RT value, the session makes, stops,
   detaches and finishes the recorders; the clip's recording code goes;
   the view asks the clip's recorder. One commit: the
   clip's code and the recorder cannot run side by side without a second
   code path.
3. Headless test of `TAudioRecorder` in `tests/recording/` (writer into a
   temporary directory, latency drop, count, empty take). The
   session logic in `TSheet` stays runtime-tested. Done in
   `tests/recording/test_audio_recorder.cpp`: the Dummy driver's cycles
   and the real io scheduler.

Each choice of the implementation goes to `doc/decisions.md`. Each
commit builds with GCC and Clang, ctest green. Runtime test before the
merge: the items of `recording-session.md` section 5, plus: four armed
tracks (identical settings); a setting changed during a recording
(running takes unchanged); a seek during a recording; a rate change
during a recording; a save during a recording, then reload (the take is
in its track with its length); stop followed at once by play (nothing
added to the ended take); closing the window while takes finish (the
files are complete); the loopback test (latency unchanged).
