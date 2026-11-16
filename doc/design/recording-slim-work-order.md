<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Work order: a slimmer TRecordingSession

Written 2026-11-15 by the agent from Remon's decisions of that evening,
branch `recording-slim` off `recording-session` (a62becf5). Second
version, after Fable's review of the first (same evening): what is
Remon's to decide is under "Ask first" and is not built. Remon reviews
the branch on 2026-11-16. Nothing merges without him.

## Why

`TRecordingSession` does more than a take's life: it splits takes at a
seek, builds the recording's undo step from steps it collects, discards
recordings, and tells the user why a track does not record. For part of
that Traverso already has, or has planned, the mechanism (Remon,
2026-11-15: existing code and planned logic come first).

## Remon's decisions (2026-11-15)

1. A seek while recording is refused for now. Recording in a loop (a
   take per pass) is its own feature later, not a seek.
2. The take's end is one transaction whose batch ends the writers'
   inputs (built on `recording-session`, a62becf5); unchanged here.
3. The recording's undo step is the existing clip mutation
   (`TSheet::create_command_mutate_clips()`, a `TUndoCommand`), as the
   controllers plan a live edit: the model already holds the takes, the
   commit gives one undo command (`input-controllers.md` on branch
   `input-controllers`, sections 2 and 6). The mutation itself always runs
   its action (`TUndoCommand::redo()` is final, `TUndoCommand.h:41-45`):
   "the first redo changes nothing" does not come with it, see Q2.
4. Remon is not keen on `TRecordingCommand`.

## Built in this order

### Step 1: the seek refused while recording

- `TSheet::seek_refused()`: it records and the transport rolls (the same
  condition as `TProject::is_recording()`).
- `TSheet::set_transport_location()` refuses then, with a message to the
  user, and logs it. Every seek the user asks for goes through it
  (`PlayHeadMove`, `TTransport`, the ruler, a click in the sheet, work
  sheets through `TSession::set_transport_location()`, JACK as master).
- `audiodevice_params_changed()` seeks itself (`TSheet.cpp:623-638`): it
  uses the locate without the refusal (a private `locate_transport()`), so
  a rate change during a recording splits the takes as `recording-session.md`
  section 4 says.
- `PlayHeadMove` does not hide the play cursor when the sheet refuses
  (`PlayHeadMove.cpp:49-56`; the cursor shows again only at
  `transportStarted`).
- `split()` and the split branch of `seek_finished()` stay: an external
  locate (JACK as a slave) and the rate change still reach them (Q1).

### Step 2: the undo step from the written takes

- At start the takes go into their tracks through the clip mutation:
  `create_command_mutate_clips(clips, {})`, `redo()`, and the command goes
  (its transaction joins the open one). The session no longer keeps it.
- An empty take leaves its track at once through the mutation as well,
  with no undo step.
- The session keeps the written takes that are not empty (`m_written`).
  When the last take is written (`m_running` empty): one undo step
  "Recording to N Clip(s)" for a list that is not empty, the clip mutation
  of those takes (the sheet's `addTakesStep` service) inside
  `TRecordingCommand` (one step, no list, Q2), whose first redo changes
  nothing; then the autosave, also for an empty list (the save deletes the
  empty takes' files, `TProject.cpp:638-640`). Built: the session still
  pushes the step, not the sheet, so the discard paths stay in the
  headless test until Q2 is answered (decisions row, pending review).
- Kept as they are: `ioGroup->set_recording()`, `recorder->file_opened()`
  after an empty take left its track, `takesChanged()` after the undo step
  is on the stack (the undo controls, `TMainWindow::update_undo_enabled()`).
- A second recording that starts while the first's takes still finish
  (T130): its takes join the same `m_written`, so one undo step holds both,
  as today (Q3).
- Tests: `test_recording_session.cpp` (the service gets the written takes
  once, an empty take is not among them, an all-empty recording still
  saves); `test_recording_command.cpp` reduced to one step (first redo,
  undo and redo, the discard cases).

### Step 3: documents

`recording-session.md` (decisions 2 and 3 of 2026-10-18 and section 4,
superseded where step 1 and 2 change them), `audio-recorder.md`
(section 5), the session's header comment, `TSheet.h`'s comments,
decisions rows.

## Ask first (Remon, 2026-11-16)

- **Q1, an external locate while recording** (JACK transport as a slave:
  `TJackDriver.cpp:310-322` → `transport_control()` →
  `initiate_seek_start()`; and the rate change). Traverso cannot refuse it.
  Until Remon answers, it splits the takes as today. Options:
  a. it ends the takes and leaves record mode: after `end_takes()` closed its
     transaction, `set_recording(false, false)`, and the resume goes behind it
     through the queue (`post_rt_task(start_transport_rolling(...))`, as
     `TSheet.cpp:907` does now; a direct resume rolls with the recorders still
     attached, the T134 race);
  b. it ends the takes and keeps record mode without takes (the transport
     rolls, `transport_control()` must then not answer "ready" with no takes);
  c. it splits as today; `split()` stays.
- **Q2, the wrapper `TRecordingCommand`**: it gives the first redo that
  changes nothing and deletes or keeps the files of a recording that can
  never come back (Recording > DiscardedTakes) when its undone step leaves
  the stack; `discard_last()`/`discard_undone()` find it on the stack.
  Options:
  a. the wrapper stays, slimmed to one step (what step 2 builds);
  b. `TUndoCommand` gets an "already applied" form (a change to a shared
     class), and the discard goes to T131 (`doc/status.md`: free what leaves
     the project for good, the planned home in `TResourcesManager`);
  c. an idempotent clip mutation (a special case in generic code; not
     advised).
- **Q3, T130's undo**: one step for two recordings that overlap (today, kept
  in step 2), or one step per `start()` (the session then keeps a small
  record per start).
- **Q4, the failure messages to the sheet**: Remon decided "one failure
  type and one place for the messages, the session's inform"
  (`doc/decisions.md`, 2026-11-14). Moving `tell_failure()` to the sheet
  reverses that; not built. If he wants it: `start()` returns the failures,
  `TTakeTarget::trackName`/`inputName` become unused, and the sheet's
  "no track could create its file" (`TSheet.cpp:1098-1100`) can name the
  reasons.

## Done when

- Step 1 and 2 built; the questions answered or listed for Remon.
- GCC and Clang without new warnings; ctest green; ASan, UBSan clean; TSan
  only the known (night run).
- Remon's run-time list: record, stop, undo and redo of a recording, a
  refused seek (the play cursor stays), a rate change while recording, an
  empty take, discard the last recording.

## Remon's answers (2026-11-16)

- Q1: no locate or rate change is supported while recording: one Traverso
  cannot refuse stops the recording (step 4, 7842fe76); `split()` is gone.
- Q2: `TRecordingCommand`, Discard Last Recording and its question go; the
  undo step is the bare clip mutation pushed at the start, as before
  2026-10-18; an empty take stays with length 0 (rare). The files of a
  discarded recording are T173 (step 5, 609e137d).
- Q3: answered by Q1: a recording has one start.
- Q4: open.
