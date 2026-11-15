<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Work order: one placement for TAudioClip's position

Branch `recording-session`, after the recording review fixes. Remon's
decisions of 2026-11-15 on Fable's research of the same day. One commit
per step; each step builds with GCC and Clang, ctest is read before the
commit, ASan + UBSan and TSan run on the clip and recording tests.

## 1. What it is for

A clip's position is held in six places today, kept in step by hand:
- `m_location`: start and end on the timeline;
- `m_sourceStartLocation`, `m_sourceEndLocation`: which part of the file;
- the read source: its source start and its stream window (written
  through `locationChanged` by `sync_location_to_stream()`);
- the fader curve's start offset;
- `m_processView`: start, end and source start for the audio thread;
- `m_sourceLength`: the file's length.

It works through an unwritten rule (length on the timeline = length of the
source range), half-changed states inside the edge functions (T159), a
"whole file" guess in `set_audio_source()` and a fader offset that is
wrong for every clip trimmed on the left. After this work order the
position is one value, set in one place.

## 2. Decisions (Remon, 2026-11-15)

- **The stored truth.** `m_location` (the timeline range, which
  `TTimeLineEntity` already has) and `m_sourceStart`. The source end is
  derived (source start + the location's length), so it is never stored
  twice. `m_sourceEndLocation` goes. Same information, same project file
  (`trackstart`, `sourcestart`, `length`; `length` stays `get_length()`,
  which during a take is the recorder's). This reverses the decision of
  2026-11-07 that the source range gives the end: a new row in
  `doc/decisions.md`.
- **Q1, one placement.** `TClipPlacement` is the value. `ProcessView`
  stays the struct the audio thread reads, because T146 adds the source
  and the fade ranges to it:
  `struct ProcessView { TClipPlacement placement; /* T146: source, fade ranges */ };`
  No position field outside the placement.
- **Q2, the caller says it.** `set_audio_source()` never changes the
  placement. A caller that wants the whole file says so with
  `set_placement()`. The empty-range check and its "don't change" note go.
- **Q3, one minimum.** The edges' 4 frames at the source's rate, also for
  the split. Today the split allows a part of one universal frame, and on
  a part shorter than 4 frames an edge's clamp turns negative and moves
  the edge the other way: a bug. A test shows that a split giving a part
  shorter than the minimum is refused.
- **Q4, the fader curve's offset.** `TCurve::m_startoffset` goes; its
  readers compute the timeline position from the clip. A step of its own,
  after the placement: it is a visible bug (keyboard node navigation and
  the canvas cursor on a node are wrong for every clip trimmed on the left
  and for the right part of a split) and it touches GUI code outside the
  clip.
- **Q5.** A running take's clip has length 0: allowed.
- **Q6.** `set_placement()` writes the read source's source start and
  window itself; the connect of `locationChanged` to
  `sync_location_to_stream()` goes.

## 3. The facts it rests on (read in the code, 2026-11-15)

- Only `TAudioClip` writes a clip's start or end (`m_location.set_range()`
  in `move_to_location()`, `set_end()` in `set_track_end_location()`); no
  command, view, group or track does. The flags of `TLocation`
  (`set_snappable()`, `set_moving()`) emit `locationChanged` too, and today
  each rewrites the reader's window for nothing.
- The entry points of a position change: `move_to_location()` (load, copy,
  split, the left edge, import, drop, move, take start, crop, the edit
  dialog), `set_left_edge()`, `set_right_edge()` (MoveEdge, the dual trim
  through `move_shared_edge()`, crop, silence, the edit dialog),
  `set_audio_source()`, `calculate_split_mutation()`, the drop
  (`set_as_moving(false)`).
- `set_state()` writes the source start but not the reader's copy; it
  works only because the reader got the same number before or gets it
  after. With `set_placement()` writing the reader, that order no longer
  matters.
- The audio thread reads only `m_processView` of the position. The DiskIO
  thread reads the reader's window and source start, written by the GUI
  without synchronisation: T147. `set_placement()` makes that write
  visible at one call; it does not make it safe (T147 stays).
- The split computes left = {start, sourceStart, d} and right = {split,
  sourceStart + d, length − d}, with d = split − start: exactly what a pure
  `split_at()` gives.
- The fader curve's nodes are in source time (the audio thread reads the
  curve at the file position; the clip view maps a node with the source
  start). The curve's start offset is set to the timeline start and read
  in three GUI places that add it to a node's time: `get_node_view_before()`,
  `get_node_view_after()` (keyboard node navigation) and the canvas cursor
  on a node (`TSheetView`). Right only while the source start is 0. No
  audio-thread reader.
- `set_audio_source()` has these callers, and they expect:
  - `TResourcesManager::get_clip()` (load, copy, split, crop, group copy,
    a clip dropped from the resources window): the clip's own placement;
  - `TAudioClipFactory` (import, and a silence clip): the whole file, then
    placed;
  - `TClipsViewPort` (a source dropped from the resources window): the
    whole file;
  - the take's `giveSource` (`TSheet::recording_services()`): a source
    without a file, length 0;
  - `TAudioClip::take_file_written()`: the whole written file at the
    clip's start.

## 4. The shape

```
// A clip's place: where it is on the timeline and which part of its
// source plays there. A value to compute with; the clip applies it with
// set_placement().
struct TClipPlacement
{
    TTimeRef start;        // on the timeline
    TTimeRef sourceStart;  // where start lies in the source
    TTimeRef length;       // 0 for a take that records

    TTimeRef end() const;
    TTimeRef source_end() const;
    // A time in the source (a curve node's) on the timeline
    TTimeRef to_timeline_location(const TTimeRef& sourceTime) const;

    // What a placement is clamped to; the clip gives them
    struct Limits { TTimeRef sourceLength; TTimeRef minimumLength; };

    TClipPlacement moved_to(const TTimeRef& start) const;
    // The edges: never before 0 on the timeline, never past the source's
    // ends, never shorter than the minimum
    TClipPlacement with_left_edge_at(const TTimeRef& at, const Limits& limits) const;
    TClipPlacement with_right_edge_at(const TTimeRef& at, const Limits& limits) const;
    // The two parts at one position; none when a part would be shorter
    // than the minimum. One position (Remon, 2026-11-15): several are a loop
    // over it in TSplitEdit (split-edit.md)
    struct Split { TClipPlacement left; TClipPlacement right; };
    std::optional<Split> split_at(const TTimeRef& at, const Limits& limits) const;
};
```

- No Qt, nothing audio: the clip gives the limits
  (`{source length, 4 frames at the source's rate}`). A video clip can use
  it as it is.
- `TAudioClip::placement()` returns it, built from `m_location` and
  `m_sourceStart`.
- `TAudioClip::set_placement(const TClipPlacement&)`, GUI thread, the one
  writer: asserts a length and a source start of at least 0, not the
  bound of the source (a file changed outside Traverso, or missing, is
  normal use; length 0 is a new clip before its source, or a take that
  records, Q5); in one `TRtTransaction`: `m_sourceStart`,
  `m_location.set_range()` once (one `locationChanged`), the reader's
  source start and window, the fader's offset until step 5, the process
  view.
- Header and source in `src/core` next to the clip (`TClipPlacement.h`,
  `.cpp`); the test in `tests/core`, built in like the index's.

## 5. Steps

1. **`TClipPlacement` and its test.** The value and its pure functions,
   headless test `clip_placement`:
   - `moved_to()`; `end()`, `source_end()`, `to_timeline_location()`;
   - the left and the right edge: the same rule mirrored; at 0 on the
     timeline, at the source's start and end, at the minimum; an edge on a
     placement at the minimum does not move the other way;
   - `split_at()`: the same values as the split computes today; refused
     (none) when a part would be shorter than the minimum, at either end;
   - `to_timeline_location()` on a clip trimmed on the left and on a split's right
     part.
   A row in `doc/ahead-of-use.md` until step 2 gives it its caller.
2. **The clip stores the truth.** `m_sourceEndLocation` goes;
   `placement()`, `set_placement()`; `ProcessView { TClipPlacement placement; }`
   and `process()` reads it; `move_to_location()`, `set_left_edge()`,
   `set_right_edge()` become thin callers (T159 done: one publish per
   change); `move_shared_edge()` wraps two `set_placement()` calls in one
   transaction; `calculate_split_mutation()` uses `split_at()`;
   `validate_split_boundary()` the minimum. `set_source_start_location()`,
   `set_source_end_location()`, `set_track_end_location()`,
   `source_range_length()`, `get_source_end_location()` go (their readers
   use the placement). Until step 3, `set_audio_source()` keeps its whole
   file guess on an empty placement. The decisions row for the reversal of
   2026-11-07; `realtime-audio-path.md` 2.2 and the `ProcessView` comment.
3. **The caller says "the whole file" (Q2).** `set_audio_source()` no
   longer changes the placement: it gives the reader the clip's
   placement. The five whole-file places call `set_placement()`: import
   and silence (`TAudioClipFactory`, one placement each, no `max_length()`
   publish for silence), a dropped source (`TClipsViewPort`), the take's
   start (`giveSource`, length 0), the take's file written
   (`take_file_written()`, the file's length). The empty-range check, its
   note, and the emptying in `take_file_written()` go.
4. **The reader's window from the placement (Q6).** `set_placement()`
   writes the reader's source start and window; the connect in
   `set_audio_source()` and `sync_location_to_stream()` go (and with them
   the double connect of a take, T160, and the rewrites on
   `set_snappable()`/`set_moving()`). T147 stays: the same plain fields.
5. **The fader curve's offset (Q4).** `TCurve::m_startoffset` and its
   setter and getter go; `set_placement()` no longer writes it.
   `get_node_view_before()`, `get_node_view_after()` and the canvas cursor
   on a node compute the timeline position with the clip's
   `placement().to_timeline_location(node time)`; a track's curve (no clip) keeps
   the node time. The headless test of step 1 covers the computation;
   Remon checks at run time: node navigation and the cursor on a node, on
   a clip trimmed on the left and on a split's right part.

## 6. Not in it

- T146 (the source and the fade ranges in the process view) and T147 (the
  reader's window for the DiskIO thread): the placement makes room, they
  stay.
- The commands keep their form: `MoveEdge` and the dual trim still undo
  by replaying the edge (exact, the old position was valid); storing a
  placement before and after belongs to the edits pipeline (T123, T148).
- `TSplitEdit`: several positions are `split_at()` applied to the right
  part once per position, a loop in `TSplitEdit`, one history step
  (`split-edit.md`).

## 7. Report

`reports/clip-placement.md`, per step: what changed, how it was checked,
the five whole-file places of step 3 (file and line), what was not run.
