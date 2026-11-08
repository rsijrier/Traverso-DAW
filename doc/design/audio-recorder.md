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

## 1. Decisions (Remon, 2026-11-08)

1. The class is called `TAudioRecorder`.
2. The session owns the recorders, at once; no step in which the clip
   starts its own recorder.
3. In the audio thread the track calls its recorder, through an RT value
   that an RT transaction sets, at the place where `TAudioClip::process()`
   does the capture today. The order of the cycle stays the same, also
   for a bounce.
4. The session stays in `TSheet` in this branch. A `TRecordingSession`
   class out of `TSheet` is a later step.

5. Decision A: A4, the clip reads its growing length from the recorder
   (section 4).
6. Decision B: B1 with the stop flag (section 5).

## 2. What moves

From `TAudioClip` (`TAudioClip.h/.cpp`, master 2e5d4f45):

| Today in the clip | Goes to |
|---|---|
| `init_recording()` (`TAudioClip.cpp:632-719`): latency, 5 `config()` reads, the export specification, the writer, DiskIO add | The recorder (writer, latency, count, stop flag) and the session (settings, source, DiskIO) |
| `process_capture()` (`:612-630`) | `TAudioRecorder::process(context, inputBus)` |
| `finish_recording()` (`:859-867`) | The session, on `transportStopped` and in `split_takes()` |
| `finish_write_source()` (`:820-857`): peak post-processing, empty-take check, opening the written file, DiskIO swap | The session; the clip opens its file through the existing `set_source_for_clip()` path |
| `m_writer`, `m_captureCompensation`, `m_capturedFrames`, `m_captureRate`, `m_emptyTake`, `m_recordingStatus`, `RecordingStatus`, `recording_state()`, `recordingFinished` | The recorder, or gone (except what decision A keeps) |
| The writer branch of `~TAudioClip()` (`:137-142`) | The session, synchronously at close (section 5) |
| `TAudioTrack::init_recording()` (`TAudioTrack.cpp:186-215`): the take's name (`++m_numtakes`), the input-bus warnings, making the clip | Stays on the track for the name and warnings; the session calls it and makes the recorder |

Stays in the clip: `m_isTake` (the saved `take` attribute) and the read
source of `create_recording_source()`: during the recording the take is
a clip whose source has no file yet. Its `process()` returns -1 at
`:514` every cycle until the file is opened; `TAudioTrack.cpp:288-290`
skips it. That is the intended state. `get_channel_count()` gets its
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
| `TAudioRecorder` (core) | GUI + audio | One take: the writer, its peak stream, the frames to drop, `std::atomic<qint64>` captured frames, the rate, `std::atomic<bool>` stopped. `process(context, inputBus)` runs in the audio thread |
| `TSheet` (the session) | GUI | Makes recorders and take clips in `start_takes()`, attaches each recorder to its track in the transaction that adds the clips, stops and detaches at stop and in `split_takes()`, finishes them on the writer's `fileFinished`, drops empty takes, pushes the undo step |
| `TAudioTrack` | audio | `TRtValue` with its recorder; `process()` passes its `rt_input_bus()` (`TTrack.h:115`, as at `:332`), not the GUI-side `get_input_bus()` that `process_capture()` reads today (`:614`) |

The encoding stays as today: `TExportSpecification`, filled by the
recorder. `TAudioEncodeSettings` gets no new user.

DiskIO: the session adds and removes the writers through
`TSheet::add/remove_audio_source_from_diskio()`; the clip keeps reaching
the sheet for its reader, in `attach_to_sheet()` and when its file is
opened. No new path.

A writer that cannot open its file (`prepare_file()`, today `:696-702`):
that take is not started, its clip is destroyed and the user is told
which track does not record, for every track (today only the bounce is
reported, `TSheet.cpp:979-982`).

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
becomes `TSheet::is_recording_take(const TAudioClip*)` and
`recordingFinished` a sheet signal `takeFinished(TAudioClip*)`. That is
new public API of `TSheet`, used by sheetcanvas and traverso.

The waveform during the recording: the session gives the clip a
waveform of the recorder's peaks (`set_waveform()`), and keeps the
guarantee of `:792`: no file waveform is built over the recording's part
peak file before post-processing renamed it.

## 5. Decision B: stopping and freeing a recorder

The audio thread calls a recorder only while the transport rolls
(`TSheet::process()`, `:533`). The session detaches only when it does
not roll: after `transportStopped` (posted after the audio thread
stopped, `:537-545`) and during a seek (`seek_finished()`, `:893-900`,
where the detach and the new attach are one transaction ahead of the
queued `start_transport_rolling(true)`).

A cycle can still run with the old snapshot: the transport started
directly from the GUI thread (`start_transport_rolling(false)`, `:917`)
before the detach is applied, e.g. play right after a stop. Its frames
would go into the ended take's file. Two parts:

1. **Stopping.** The session sets the recorder's `std::atomic<bool>`
   stopped synchronously, before it posts the detach; `process()`
   returns at once when it is set. This replaces the synchronous
   `FINISHING_RECORDING` of today and is where T105's atomic goes.
2. **Freeing.** Options:
   - B1: the track's snapshot holds a `std::shared_ptr<TAudioRecorder>`;
     the recorder is no QObject. The session and the snapshot share it;
     the last one to let go frees it: the session after `fileFinished`,
     or the message queue worker with the swapped-out snapshot. So the
     recorder, and its stop flag, live as long as the audio thread can
     reach them. The writer is not freed through the recorder: once the
     flag is set the audio thread no longer touches it, so the session
     removes and deletes it in the GUI thread at `fileFinished`, with the
     existing `remove_audio_source_from_diskio()`. The recorder's
     destructor frees only plain memory.
   - B2: the recorder is a QObject owned by the session, which waits with
     `TAudioDevice::wait_until_changes_applied()` before it frees the
     recorders: two cycles in the GUI thread, once per stop.

Proposed: **B1** with the stop flag.

At project close while takes finish (reachable: `TProject::is_save_to_close()`
refuses only while rolling, `TProject.cpp:1627-1637`), the session
removes each writer from its scheduler and closes it synchronously, so
the file gets its header; the order against `~TProject` (resources
manager first, `:151-156`) is checked in the implementation.

Device restart while recording: it goes through the seek path; the
detach is applied by the next driver's thread, which B1 allows.

## 6. Out of scope

- `TRecordingSession` out of `TSheet` (decision 4).
- T107 (refusing edits on a take that records): this branch gives it one
  question, `TSheet::is_recording_take()`. A take removed from its track,
  or a track removed during a recording, keeps today's behaviour (the
  recorder runs on, resp. a gap); both belong to T107.
- The race at the start of a recording (`recording-session.md` 5).
- `TBufferedAudioStreamWriter::m_isRecording`, a plain `bool` between the
  GUI and the DiskIO thread: a new task.

## 7. Commits

1. `TRecordingSettings` (user settings once) and the device facts per
   `start_takes()`; the clip reads them instead of `config()` and the
   device. No behaviour change.
2. `TAudioRecorder`, `TAudioTrack`'s RT value, the session makes, stops,
   detaches and finishes the recorders; the clip's recording code goes;
   the view and the resources widget ask the sheet. One commit: the
   clip's code and the recorder cannot run side by side without a second
   code path.
3. Headless test of `TAudioRecorder` in `tests/recording/` (writer into a
   temporary directory, latency drop, count, stop flag, empty take). The
   session logic in `TSheet` stays runtime-tested.

Each choice of the implementation goes to `doc/decisions.md`. Each
commit builds with GCC and Clang, ctest green. Runtime test before the
merge: the items of `recording-session.md` section 5, plus: four armed
tracks (identical settings); a setting changed during a recording
(running takes unchanged); a seek during a recording; a rate change
during a recording; a save during a recording, then reload (the take is
in its track with its length); stop followed at once by play (nothing
added to the ended take); closing the window while takes finish (the
files are complete); the loopback test (latency unchanged).
