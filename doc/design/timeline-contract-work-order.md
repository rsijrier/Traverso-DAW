<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Work order: the timeline contract, and one truth for the clip's position

Remon, 2026-11-15. Branch `recording-session`, after the `after_applied()`
removal is committed; one commit per step; ctest read before every commit.

## End design

- `TTimeLineEntity` is a contract, not storage: "where are you on the
  timeline, and tell me when that changes". For the rest of the code a clip,
  a marker or later a video clip is a begin and an end.

  ```cpp
  class TTimeLineEntity
  {
  public:
      virtual TTimeRef get_location_start() const = 0;
      virtual TTimeRef get_location_end() const = 0;
      virtual void move_to_location(const TTimeRef& location) = 0;
      static bool comes_before(const TTimeLineEntity* left, const TTimeLineEntity* right);
      // + the change notification (ask first 1)
  };
  ```
- `TAudioClip` has one truth for its position: `TClipPlacement m_placement`
  (start, sourceStart, length). `m_sourceStart` goes. It answers the
  contract from it: `get_location_start()` = `m_placement.start`,
  `get_location_end()` = `m_placement.end()`. `set_placement()` is the one
  writer. The clip keeps no `TLocation` copy of its range.
- Two published views of the placement, as today for one of them:
  `ProcessView` for the audio thread, and the contract for the timeline.
- Entities that only have a plain range or a point (the markers, others the
  inventory finds) keep storing it, behind the same contract.

## Principles

- One question per structure: the contract answers "where on the
  timeline"; the placement answers "where, and which part of the source".
- One truth, published views; nothing stored twice.
- Readers depend on the contract, never on how an entity stores its range.

## Step 0: inventory, report before code

- Every class deriving from `TTimeLineEntity`.
- Every reader of `location()` outside the entity itself (the index, the
  snap list, views, the clip manager, commands, curves and fades via
  `set_parent_timeline_entity()`), and what it reads: start, end, length, a
  flag, the signal.
- Every connect to `TLocation`'s `locationChanged`, and every user of its
  flags (`set_moving`, `set_snappable`, `is_moving`, `is_snappable`).
- Every writer of an entity's position from outside the entity (the public
  non-const `location()` makes that possible today).

## Do mechanically (after step 0 is answered)

1. Readers use `get_location_start()` / `get_location_end()`, never
   `location().get_start()` / `get_end()`. `TTimeLineEntityIndex` first.
2. The non-const `location()` is no longer public; writers from outside go
   through the entity's own functions (`move_to_location()`, the clip's
   edges).
3. `TTimeLineEntity` becomes the contract above; `TLocation` moves into the
   entities that store a plain range.
4. `TAudioClip`: `m_placement` as its one truth, the contract answered from
   it, `m_sourceStart` and its `TLocation` range gone.
5. Tests: the index and the snap list with a clip and a marker through the
   contract only; a clip's edges, move and split change
   `get_location_start()`/`get_location_end()` and `ProcessView` together;
   an old project's render byte-identical.

## Ask first (options, advice, consequence)

1. The change notification. a) a signal on the entity (`TClip` and the
   markers are QObjects): `positionChanged()`; b) `TLocation` stays as a
   small notifier object without the range. Advice: a, one signal on the
   entity; consequence: every connect to `TLocation`'s signal moves to the
   entity.
2. The flags moving and snappable: on the contract, on the entities, or a
   small separate state. Advice: decide from the inventory: if only views
   and the snap list use them, they are GUI state of the entity, not part
   of "where on the timeline".
3. Anything the inventory shows that does not fit the contract (an entity
   that is not a range, a reader that needs more than begin and end).

## Not in this order

- Serialisation, waveform, normalisation out of the clip.
- The clip plan's steps 2 and 3 (split as a model function, config handed
  in).

## Done when

- No reader outside an entity uses `location()`; `TTimeLineEntity` stores
  nothing; `TAudioClip` has one position member.
- GCC and Clang without new warnings; ctest green; ASan + UBSan clean; TSan
  only the known.
- An old project's render byte-identical.
- The decision row: the placement's truth is the clip's (Remon,
  2026-11-15), replacing this morning's row.
