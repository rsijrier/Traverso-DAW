<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Work order: timeline questions in the index

Branch `recording-session`, after the clip placement work order. Remon,
2026-11-15. One commit per step; each step builds with GCC and Clang,
ctest is read before the commit.

## 1. What it is for

Questions about a clip's neighbours on the timeline are answered by the
track today, from the order of its clips, and checked by the caller. The
dual trim takes the clip before and after the pointed one in the order
and checks that it touches; with a short clip that overlaps between two
touching clips, the neighbour in the order is the short one, the check
fails, and the trim says there is no clip, without a word of why. The
index (`TTimeLineEntityIndex`) holds the order and is tested headless:
the questions belong there.

## 2. The questions

```
// Navigation: the next or previous one in timeline order, also at an
// equal start
Entity* after(const Entity* entity) const;
Entity* before(const Entity* entity) const;
// Edges: the entity that ends exactly at t, or starts exactly at t
Entity* ending_at(const TTimeRef& t) const;
Entity* starting_at(const TTimeRef& t) const;
```

- `after()` and `before()` follow the index's order (sorted by start,
  equal starts in the order they came), so an entity with the same start
  is found, which a time search from the start skips.
- `ending_at()` and `starting_at()` ask the timeline, not the order: an
  entity whose end or start is exactly t, whatever lies between.

## 3. Steps

1. **The four questions and their tests.** In `TTimeLineEntityIndex`, a
   test each in `tests/core/test_timeline_entity_index.cpp`: equal starts,
   the first and the last, an entity not in the index (asserts), several
   entities ending or starting at the same t (which one: the first in the
   order, written in the comment), a short entity overlapping between two
   touching ones.
2. **The dual trim asks the edges.** `TAudioClipDualTrimCommand::begin_hold()`:
   the clip that touches the pointed clip's left edge is
   `ending_at(clip start)`, the one at its right edge
   `starting_at(clip end)`, through the track. The case of a short clip
   overlapping between two touching clips is tested in the index (step 1);
   the command cannot be made headless, so it is listed for Remon's
   run-time test.
3. **The track's neighbour functions go.** `TAudioTrack::get_audio_clip_after()`
   and `get_audio_clip_before()`: the dual trim was their only user (to
   check on the branch before removing).
4. **The time searches.** Who still calls `TAudioTrack::get_clip_after(pos)`
   and `get_clip_before(pos)`. If only the keyboard browse in `TSheetView`
   (`browse_to_next_context_item()`, `browse_to_previous_context_item()`):
   that code stays as it is (its rewrite is planned), and its task gets:
   "use the index's `after(entity)` / `before(entity)`: the time search
   from the clip's start skips a clip with an equal start".
5. **The index's header.** "Users: TAudioTrack. Planned: the markers, and
   video and text clips (with TClip)". The snap list is not a user; its
   row in `doc/ahead-of-use.md` is checked with it.

## 4. Report

`reports/timeline-index-questions.md`, per step: what changed, how it was
checked, what was not run.
