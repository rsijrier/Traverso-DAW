<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Work order: a slimmer TRecordingSession

Written 2026-11-15 by the agent from Remon's decisions of that evening,
branch `recording-slim` off `recording-session` (a62becf5). Fable reviews
it once before code; Remon reviews the branch on 2026-11-16. Nothing
merges without him.

## Why

`TRecordingSession` does more than a take's life: it splits takes at a
seek, builds and pushes the recording's undo step from steps it collects,
discards recordings, and tells the user why a track does not record. For
most of that Traverso already has, or has planned, the mechanism
(Remon, 2026-11-15: "bestaande code en geplande logica gaan voor").

## Remon's decisions (2026-11-15)

1. A seek while recording is refused for now. Recording in a loop (a
   take per pass) is its own feature later, not a seek.
2. The take's end is one transaction whose batch ends the writers'
   inputs (built on `recording-session`, a62becf5); the session keeps
   that.
3. The recording's undo step uses the existing clip mutation
   (`TSheet::create_command_mutate_clips()`, a `TUndoCommand`), as the
   controllers plan a live edit: the model already holds the takes, the
   commit gives one undo command whose first redo changes nothing
   (`input-controllers.md` on branch `input-controllers`, section 2 and
   section 6, the one undo owner).
4. The session's own undo bookkeeping goes where the existing or planned
   logic has a place for it; Remon is not keen on `TRecordingCommand`.

## End design

- `TRecordingSession`: the takes' life only.
  - `start(tracks, context)`: a take per track that can record; the writers
    into the write scheduler; in one transaction the recorders into the call
    graphs and the takes into their tracks. Returns what started and, per
    track that does not record, why (`TAudioTake::Failure`); it tells the
    user nothing itself.
  - `end_takes()`: one transaction, the recorders out, the writers' inputs
    end (unchanged).
  - `finish_take()` at `fileFinished`: peaks, the file opened, the writer
    out, `take_written()`, the take deleted; an empty take out of its track
    at once, with no undo step. When the last take is written:
    `recordingFinished(takes)`, the written takes that are not empty.
  - `has_takes()`, `has_take_on()`, `close()`.
- `TSheet`, the owner:
  - refuses a seek while it records and the transport rolls
    (`set_transport_location()`), with a message to the user;
  - tells the user why a track did not record (from `start()`'s result);
  - at `recordingFinished(takes)`: one undo step "Recording to N Clip(s)",
    the clip mutation of those takes, whose first redo changes nothing, onto
    its history stack; then the autosave.
- Gone from the session: `split()`, `tell_failure()`, `push_session()`,
  `drop_empty_take()`'s undo step, `m_sessionSteps`, `m_sessionTakes`, and
  the services `addTakesStep`, `inform`, `save` (and `dropEmptyTake` becomes
  a plain "out of the track and the resources manager").

## Ask first (Remon)

- **Q1, an external locate while recording** (JACK transport as a slave,
  `TSheet::rt_inititate_seek()` → `seek_finished()`): Traverso cannot
  refuse it. Proposal: it ends the recording (`end_takes()`, the transport
  does not resume recording), so nothing is lost and no take spans a jump.
  Built that way, marked pending.
- **Q2, the files of a recording that can never come back and "discard the
  last recording"**: today `TRecordingCommand` deletes or keeps the takes'
  files (the user's Recording > DiscardedTakes preference) when its undone
  step leaves the stack, and `discard_last()`/`discard_undone()` find it on
  the stack. Neither the clip mutation nor the controllers' plan has this.
  Until Remon decides: `TRecordingCommand` stays as the wrapper of the one
  clip mutation step (no list of steps), and `discard_last()`/
  `discard_undone()` stay in the session. Options for him: a rule in
  `TResourcesManager` for files Traverso made itself (a recording's file
  goes when no clip and no undo step uses it), or the undo owner of the
  controllers branch.

## Steps (one commit each; GCC build and the changed code's own headless
tests by day, the full runs at night)

1. The seek refused while recording (`TSheet::set_transport_location()`,
   a message); the split path in `seek_finished()` goes, an external locate
   while recording ends the takes (Q1); `TRecordingSession::split()` goes.
   The session test's seek case becomes "a second start while takes finish"
   (T130), which stays possible.
2. `start()` returns the failures; `tell_failure()` moves to `TSheet`;
   the service `inform` goes. Test: the result names the failing tracks and
   their reasons.
3. The undo step from the written takes: the session no longer collects
   steps; it emits `recordingFinished(takes)` with the non-empty written
   takes; the sheet makes the step (clip mutation inside
   `TRecordingCommand`, Q2) and saves. An empty take leaves its track at
   once without an undo step. The services `addTakesStep`'s keeping and
   `save` go. Test: the session's stand-ins see the finished takes once, and
   an empty one is not among them.
4. Documents: `recording-session.md`, `audio-recorder.md`, the session's
   header comment; decisions rows; ahead-of-use if anything waits.

## Done when

- The session holds only the takes' life (the list above); no undo steps
  of its own, no messages to the user, no split.
- GCC and Clang without new warnings; ctest green; ASan, UBSan clean; TSan
  only the known (night run).
- Remon's run-time list: record, stop, the undo and redo of a recording, a
  refused seek, an empty take, discard the last recording.
