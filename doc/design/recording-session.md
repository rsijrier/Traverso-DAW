<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Recording sessions (design, 2026-10-19)

Decisions are the user's (2026-10-18); open points are marked.

## 1. Decisions

1. A recording session runs from the start of recording until the
   transport stops. It owns all its takes: one per armed track.
2. A seek the user asks for during a recording is refused (Remon,
   2026-11-15, `recording-slim-work-order.md`; recording in a loop is its own
   feature later). A locate Traverso cannot refuse, an external one (JACK
   as a slave) or the seek that follows a rate change (section 4), stops
   the recording (Remon, 2026-11-16): no locate or rate change is supported
   while recording.
3. The whole session is one undo step (Remon, 2026-11-16, as before
   2026-10-18): the clip mutation of its takes
   (`TSheet::create_command_mutate_clips()`), pushed onto the song's history
   stack at the start; the push applies it, so the takes appear in their
   tracks as they are recorded. Undo is refused while a take records or
   finishes (`TProject::undo_refused()`).
4. A take that got no frames (stopped within the latency compensation;
   rare) stays in its track with length 0, part of the undo step; a project
   load skips a clip of length 0.
5. Takes that can never come back (the step dropped undone, the project
   closed with it undone) keep their files for now; deleting them, and
   whether Edit > Discard Last Recording comes back, is T173 (Remon,
   2026-11-16: `TRecordingCommand`, the action and its question are gone).

## 2. Pieces

- `TRecordingSession` (the sheet's): the takes' life, from the start
  until the last file is written (`recording-slim-work-order.md`). Its
  service `addTakes` is the sheet's: the clip mutation of the takes,
  pushed at the start.
- A locate during a recording that Traverso cannot refuse (JACK as a
  slave, the rate change's own seek) stops the recording: the takes end,
  record mode goes off, the user is told; a seek the user asks for is
  refused (decision 2).

## 3. What does not change

Recording itself (writers, peaks, DiskIO), the take names, the files of
takes that are kept, and undo of everything else.

## 4. Rate changes

A change of the device's rate restarts the device, and
`TSheet::audiodevice_params_changed()` then seeks one buffer ahead so
the read scheduler refills its buffers at the new rate. While recording,
that seek (not refused: it is the sheet's own, `locate_transport()`)
stops the recording (decision 2), so no take holds audio of two rates.
Follows from the code; not tested at runtime yet.

## 5. Open

Found by the review (Fable, 2026-10-19 evening), not changed:
- Restore project from backup: a backup saved before a discard names
  takes whose files the discard deleted. The restore itself saves and
  closes the project first, which deletes the files of discarded takes.
  Options: delete to the trash instead of for good, or warn in the restore
  dialog (user's decision).
- A source is "in use" when a clip in a track uses it. A clip of the same
  source on another sheet that is undone at that moment does not count: its
  redo would bring back a clip without its file. Rare.
- The start of a recording (not a seek) has the race fixed for the seek: the
  takes reach the audio thread through its queue, rolling starts at once,
  and the first cycle may miss them. Legacy, unchanged; T134.
- At project close, the discard question comes before "Save project?"; it
  says the files go "when the project is saved", which stays true when the
  answer to saving is no.

- Runtime tests: a recording (one undo step, pushed at the start), a seek
  during it (refused), a JACK locate and a rate change during it (the
  recording stops), an empty take (stays with length 0), undo and redo.
