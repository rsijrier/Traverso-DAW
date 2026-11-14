<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Work order: TRecordingSession and TAudioTake (T136, with T163)

Branch `audio-recorder`, on top of 0ebd7dc1 (2026-11-14). Written
2026-11-14 from Fable's research of the recording session and Remon's
decisions on it (`doc/decisions.md`, 2026-11-14), revised after Fable's
review of the order (one round, 2026-11-14). Not started.

## 1. What it is for

Recording as a domain of its own. Today the recorder is out of
`TAudioClip` (`TAudioRecorder`), but the session that runs it sits in
`TSheet`: about 140 lines in `TSheet.cpp` (`:958-1286`, `:1351-1358`) and
the members `RunningTake`, `m_runningTakes`, `m_sessionTakes`,
`m_sessionSteps`, `m_sessionSettings` (`TSheet.h:167-194`). The recorder
branch is done when:
- `TRecordingSession` runs the recording, a member of `TSheet`
  (composition);
- `TAudioTake` holds one take on one track;
- `TSheet` is back to what it was, plus one member, the transport's calls
  to it, and two questions that read `has_takes()`:
  `has_unfinished_takes()` (`TSheet.h:149`, called from `Traverso.cpp:156`)
  and the zoom clamp in `minimum_hzoom()` (`TSheet.cpp:1196-1210`);
- `TAudioTrack` does not grow: it keeps the take number and name, puts the
  recorder in and out of its call graph, and puts a finished take in its
  clip schedule (`take_file_written()`, `TAudioTrack.cpp:245-252`).

## 2. Who owns what

| Object | Owns | Owned by | Thread |
|---|---|---|---|
| `TRecordingSession` | its `TAudioTake`s, running and finishing; the session's takes and steps (one undo step) | `TSheet`, by value or `unique_ptr`, for the sheet's life | GUI |
| `TAudioTake` | its `TAudioRecorder` (`unique_ptr`); it holds, without owning, the take's track, clip and source | the session | GUI |
| `TAudioRecorder` | its writer | the take | GUI; `process()` on the audio thread |
| the take's clip and source | | the resources manager, as today | GUI; the clip's `process()` on the audio thread once it plays |
| the bus a take records | | the project, as today | read by the recorder on the audio thread |

- `TRecordingSession` coordinates across tracks: every armed track's take
  starts in the same cycle (one `TRtTransaction`), the session is one undo
  step, it switches the disk to recording and back.
- `TAudioTake` does one take: checks first, then makes the recorder, the
  source and the clip, gives the clip its source, and finishes when the
  file is written. "Owns the clip and source" in the decision of
  2026-11-14 means it is responsible for them during the take; the
  resources manager owns them, as today (`TResourcesManager.cpp:285`,
  `:399`).
- `TAudioTrack` keeps the take number and its name (`m_numtakes`, saved
  with the track), the recorder's place in its call graph, and puts the
  finished take in its clip schedule.
- `TAudioRecorder` stays as it is: one bus into one file, without a take,
  a clip or a track (section 7).

## 3. The two function structs: seams for headless tests

`TResourcesManager` and `TAudioClip` cannot be made headless yet (T140:
`TResourcesManager` needs a `TProject`, a clip needs `config()`,
`resources_manager()`, a track a `TSheet`). So the session and the take
reach them through small structs of functions that `TSheet` fills in. Real
objects where they can be made headless today.

### 3.1 The session's services (about 10)

Given to the session when the sheet makes it:
- `TIOScheduler& readScheduler`, `TIOScheduler& writeScheduler`,
  `TIOGroup& ioGroup`: the real objects (headless today: the ioscheduler
  tests make them).
- `QUndoStack* undoStack`: the sheet's history stack, nullptr when it has
  none (`TSheet::get_history_stack()`).
- `TPeakBuildService& peakBuilds`: the project's peak builds, a real
  object without a project dependency (`TPeakBuildService.h:47-59`); the
  session calls `post_process(peaks, readScheduler)` as `TSheet.cpp:1506`
  does today.
- `QString sourcesDir`, `uint projectRate`: values.
- Track operations, the track's part of a take:
  - `prepare_take(track) -> optional<TTakeTarget>`: the track, the take's
    name, its file name (both from the track's numbering,
    `TAudioTrack::new_take()` `:211-222` today) and the bus it records (the
    track's input bus); none
    when the track does not record (not armed, no input bus), with the
    message the track gives today (`:203-208`);
  - `start_take(track, recorder, transaction)`: the recorder into the
    track's call graph (`attach_recorder()` today);
  - `stop_take(track, transaction)`: out of it (`detach_recorder()`).
- `add_takes_step(clips) -> unique_ptr<QUndoCommand>` and
  `remove_take_step(clip) -> unique_ptr<QUndoCommand>`: the sheet's clip
  mutation commands (`create_command_mutate_clips()`).
- `discard_takes(clips)`: the resources manager's, queued as today
  (`TSheet.cpp:1140-1149`).
- `save()`: the autosave at the session's end (`TSheet.cpp:1262`).
- `inform(text)`: a message to the user (`tInformUser()`).

Not in the struct: the armed tracks, the device facts and the settings.
The sheet gives them per start: `start_takes(armedTracks, location,
device, settings)` (`TRecordingDevice`, `TRecordingSettings`, read by the
sheet as today, `TSheet.cpp:972`, `:998-1003`).

### 3.2 The take's clip creator (5)

Given to each take when it is made (the sheet fills it in once):
- `make_clip(track, name, location) -> TAudioClip*`: a new clip on the
  track at location (`TAudioTrack::new_take()` `:224-227` today:
  `new_audio_clip()`, `set_track()`, `attach_to_sheet()`,
  `move_to_location()`);
- `make_source(name, fileName, channelCount) -> TBufferedAudioStreamReader*`:
  `create_recording_source()` with the sources dir and the song's id; the
  take's name, not the clip: the source is made before the clip;
- `give_source(clip, recorder, source)`: `clip->start_take(recorder)`,
  then `set_source_for_clip()` (this order: the clip's waveform depends on
  the recorder, `TAudioClip.cpp:676`);
- `open_file(source, fileName) -> bool`: `source->set_file()`; false when
  the file cannot be read;
- `take_written(track, clip, source, transaction)`: the track's
  `take_file_written()`. Runs in both outcomes of `open_file()`: the clip
  lets go of its recorder (`TAudioClip.cpp:732`) before the recorder dies;
  the outcome only decides whether the reader goes into the read scheduler.

No `destroy_clip()`: the take checks before it creates (section 4), so
nothing is made that has to be undone.

`TAudioTake.cpp` includes neither `TAudioClip.h` nor
`TResourcesManager.h`: the track, the clip and the source are pointers it
passes on.

### 3.3 When T140 is done

Replace the functions that only stand in for `TResourcesManager`,
`TAudioClip` and `TAudioTrack` with the objects themselves (the row in
`doc/decisions.md`, 2026-11-14, and T140).

## 4. TAudioTake

- `static unique_ptr<TAudioTake> start(target, context, creator, &reason)`:
  context = sources dir, project rate, device facts, settings, location.
  Check first, then create (Remon, T136 note): the bus has channels (else
  reason); `TAudioRecorder::create()`, which can fail and needs no clip
  (`TAudioRecorder.h:57-59`; else reason); then `make_source()` and
  `make_clip()`, which cannot fail (`TResourcesManager.cpp:276-298`,
  `:396-407`); `give_source()`. Returns nullptr with a reason the session
  tells the user (the texts of `TSheet.cpp:1048-1051`, `:1058-1061`).
- No clip and no source exist for a take that fails: no clip is destroyed
  in an open transaction, and no source stays registered (T144 resolved).
  The withdrawal in `~TRtPublishable()` (`TRtTransaction.cpp:65-77`) and
  its test go in step 6 (T136 note, Remon 2026-11-14).
- `recorder()`, `writer()`; the clip and source for the session's lists
  and steps, never dereferenced by the session.
- `finish_file()`: the recorder's.
- `open_file() -> bool` and `take_written(transaction)`: through the
  creator (section 5 gives the order).

## 5. TRecordingSession

GUI thread, all of it. A `QObject`: the writers' `fileFinished` comes
queued from the DiskIO thread.

- `start_takes(armedTracks, location, device, settings) -> int`: per
  track `prepare_take()` and `TAudioTake::start()`, all in one
  `TRtTransaction`; the writers into the write scheduler; `fileFinished`
  connected; `ioGroup.set_recording(true)`; `start_take()` per take;
  `add_takes_step()` applied and kept. Returns how many started: the sheet
  sets ready from it, so takes still finishing no longer count. That is
  T130, part of this work if it is only this return value (Remon); if it
  turns out bigger, it stays apart.
- `end_takes()`: one transaction, `stop_take()` per running take; then
  `finish_file()` per take. At the transport stop and at a seek.
- At a seek the sheet calls `end_takes()` and `start_takes()` within one
  transaction (`split_takes()` today, `TSheet.cpp:1105-1116`).
- At `fileFinished`, in the order of `finish_take()` today
  (`TSheet.cpp:1213-1273`): peaks; empty or not; `open_file()`; the reader
  into the read scheduler when it opened; the writer out of the write
  scheduler; then one transaction for `take_written()` (the clip into the
  schedule only once its reader is in the scheduler); the take off the
  running list; an empty take dropped (`remove_take_step()`); the last
  take ends the session (`ioGroup.set_recording(false)`,
  `TRecordingCommand` pushed on `undoStack`, `save()`); the clip's
  take-finished signal (section 6); the take deleted after the round trip
  (section 5.1).
- `has_takes()`, `has_take_on(track)`: running or finishing.
- `close()`: the project closes with takes finishing
  (`close_running_takes()` today). Called from `~TSheet` only, before the
  history stack is deleted (`TSheet.cpp:128`, `:132`): the session holds
  `undoStack`, and a queued `fileFinished` dies with its receiver.
- `discard_last()`, `discard_undone()`: `discard_last_recording()` and
  `discard_undone_recordings()` today, on `undoStack`.

### 5.1 Lifetimes across threads

- The recorder leaves the call graph in a transaction (`stop_take()`);
  the take, its recorder and its writer are deleted on the GUI thread after
  an RT round trip behind that transaction and the clip's
  (`TSheet.cpp:1272` today: an empty RT task whose callback deletes).
- One owner for the whole life: the session keeps the finished take in its
  list (no longer running); the round trip's callback, which runs on the
  worker thread, queues a call to the session on the GUI thread that
  erases it (`QMetaObject::invokeMethod(..., Qt::QueuedConnection)`). No
  `release()`, no `deleteLater()` of a `unique_ptr`-owned object.
- The round trip is right only when no transaction is open when it is
  posted (T138). Step 0b solves it: the transaction carries what must
  happen after the audio thread applied it, and the take's delete is
  that.
- The audio thread can drop the empty task when its queue is full
  (`TAudioThreadMessageQueue.h:69`): the take is then not freed, and the
  drop is counted, as today.
- Builder to check: nothing else of the take is held by the audio thread
  (the clip is in the schedule only after `file_written()`; the source is
  inactive until then).

## 6. The view asks the clip (Q7)

- `TAudioClip::is_recording()`: its take records (has a recorder, not
  finishing).
- `TAudioClip::takeFinished` (signal): the take's file is read (what
  `TAudioRecorder::finished` tells the view today). `TAudioRecorder` loses
  `file_opened()` and `finished()`: the session emits the clip's signal
  instead; export needs neither.
- `TAudioClipView` (`:109-117`, `:151`, `:203`, `:562-578`) uses those and
  `get_length()`; `TAudioClip::recorder()` goes from the public API, and
  `TAudioClipView` no longer includes `TAudioRecorder.h`.
- The clip keeps `m_recorder` for its length while it records (decision A4
  of `audio-recorder.md`).

## 7. Kept open for bounce and export

- A take records the bus it is given (`TTakeTarget::bus`), not "the
  track's input": a bounce can give a bus track's bus. Where the recorder
  runs is the audio track's call graph today (`start_take()`, the first
  callback, before the clips, `TAudioTrack.cpp:513-516`); a bounce of a
  bus track must run after that bus track mixed (`TSheet.cpp:588-593`),
  and `TBusTrack` has no call graph: that slot is the bounce's own work.
- A take assumes neither realtime nor the hardware clock: its location,
  device facts and settings are given at the start (for a freewheel run
  `TRecordingDevice` is filled from the run, not the device); the latency
  compensation is 0 for a bus that is not hardware (`TAudioRecorder::create()`,
  `hardwareInput`). A freewheel run over a transport range uses the same.
- `TAudioRecorder` stays usable without `TAudioTake`: export can be a
  recorder on the master with a file and no clip (T41).

## 8. Refused during a take, never silently (Q4-Q6, T163)

"During a take": the track has a take that runs or finishes
(`has_take_on(track)`).
- Who answers "during a take": the sheet's session (`has_take_on(track)`),
  also while a take finishes, when the track's recorder is already
  detached. The track asks its sheet's session; it cannot answer alone.
- Disarm (Q4): refused with a message; the R button shows it cannot change
  (disabled, or the message on a press). Also `TSession::toggle_arm()`
  (`TSession.cpp:444-464`), which disarms every track. Punch-out is T165.
- An input change (Q5): the Track Manager's input list is disabled while
  the track records; `add_input_bus()` refuses with a message.
- A track removal (Q6, T163), also the undo of an added track (Remon):
  the check is in `TSession::private_remove_track()` itself, where all
  paths meet. It refuses and says so to its caller (a failure in normal
  use is returned, CLAUDE.md), and every path shows a message: the remove
  command (`TraversoCommands.cpp:581-601`), `remove_track()`'s child-session
  branch (`TSession.cpp:496-500`), the undo of a track's add
  (`TAddRemoveCommand`), a sheet's removal. The builder lists every path
  to `private_remove_track()` in the step's report.
- Record mode, `m_prepareRecording`, `m_readyToRecord` stay in `TSheet`,
  with T134 (Q3).

## 9. Steps

Each step: build with GCC and Clang, read ctest, kdiff3, Remon's OK, then
commit. A row in `doc/decisions.md` per implementation choice.

0. Fable reviews this order before any code (one round, done 2026-11-14;
   no second review, every step gets its kdiff3 review).
0b. T138, its own step and commit, before the take and the session:
   `TRtTransaction` carries what must happen after the audio thread has
   applied it, run on the GUI thread after the round trip. Its own tests:
   with no transaction open, inside an open transaction, nested. If it is
   more than a small addition to `TRtTransaction`: stop, and fall back to
   naming the precondition and asserting it (`!TRtTransaction::is_open()`
   where the delete is posted), and tell Remon.
1. `TAudioTake` and the clip creator. Headless test with a stand-in
   creator, the real recorder and write scheduler: a take that starts; one
   whose recorder fails (no creator call at all, the reason given); one
   whose bus has no channels; the order of the creator's calls;
   `open_file()` failing still calls `take_written()`. TSan reports the
   writer's `m_isRecording` here (T166), a known report.
2. `TRecordingSession` and its services; `TSheet` uses it; the session's
   code leaves `TSheet`; `TAudioTrack::new_take()` keeps the name and
   number only, `attach_recorder()`/`detach_recorder()` become
   `start_take()`/`stop_take()`. Headless tests with stand-in track
   operations: two armed tracks start in one transaction and one add step;
   a track that fails while the other records; none starts (the message,
   0 returned); stop; a seek (old takes end, new ones start, one
   transaction); `fileFinished` in the order of section 5; an empty take
   dropped; the session's end pushes one step; the take deleted only after
   the round trip; `close()`; `discard_last()` and `discard_undone()` on a
   real `QUndoStack`; `has_take_on()`.
3. The view asks the clip (section 6).
4. The refusals (section 8). No ctest for them yet: they need a
   `TSheet`, which cannot be made headless (T140); step 5 tests them at
   run time, and T140 turns them into ctests.
5. Runtime tests, by Remon: two play presses in one cycle give one take
   and keep record mode (night-run finding b1); removing a track during a
   take is refused (T163); disarm and an input change during a take are
   refused with a message; a recording, a seek during it, the stop, undo
   and redo.
6. The withdrawal in `~TRtPublishable()` and its test go (T136 note).
   Docs: decision 4 of `audio-recorder.md` and section 2 of
   `recording-session.md` describe the new classes; T136, T144 and T163
   done; `TSheet.cpp`'s line count and the includes of `TSheet.h` and
   `TSheet.cpp` (`TSheet.h:29`, `TSheet.cpp:43-48`) against master.

## 10. Open

- The undo of a track's add during a take: refused (section 8).
- T138: step 0b (Remon: option b, with a) as the fallback).
- T130: included if it is only the return value (section 5).
