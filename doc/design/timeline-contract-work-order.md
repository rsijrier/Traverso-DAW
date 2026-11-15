<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Work order: the timeline contract, and the clip's position as one member

Remon, 2026-11-15, second version: it replaces the first version of this
file and Remon's decisions 1 to 5 on the inventory; decisions 6 and 7 stay.
Branch `recording-session`, built after the `after_applied()` removal is
committed. Fable reviews this work order first, one round, before any code.

## Why

`TLocation` already is what the timeline needs of an entity: begin, end,
and a signal that fires by itself when it is set. What is wrong is where it
lives: in the base class `TTimeLineEntity`, as storage, with a public
writable `location()`. And the clip's position is split: begin and end in
the base class's `TLocation`, the source start loose in the clip.

## End design

- `TTimeLineEntity` is the contract only, it stores nothing:

  ```cpp
  class TTimeLineEntity
  {
  public:
      virtual ~TTimeLineEntity() = default;
      // Where it is on the timeline, with its locationChanged() signal
      virtual const TLocation& location() const = 0;
      virtual void move_to_location(const TTimeRef& location) = 0;
      TTimeRef get_location_start() const { return location().get_start(); }
      TTimeRef get_location_end() const { return location().get_end(); }
      static bool comes_before(const TTimeLineEntity* left, const TTimeLineEntity* right);
  };
  ```
- Every entity owns its `TLocation` (composition) and is the only one with
  non-const access to it.
- `TAudioClip` has one member for its whole position:

  ```cpp
  // The clip's position.
  //   - location: the timeline part, with its signal (the contract)
  //   - sourceStart: the part only a clip has
  class TClipPosition
  {
  public:
      const TLocation& location() const { return m_location; }
      TClipPlacement placement() const
      {
          return {m_location.get_start(), m_sourceStart, m_location.get_length()};
      }
      // The one writer: both parts, one locationChanged()
      void set(const TClipPlacement& to);
  private:
      TLocation m_location;
      TTimeRef  m_sourceStart;
  };
  ```

  `TAudioClip`: `TClipPosition m_position`; `location()` returns
  `m_position.location()`; `placement()` returns `m_position.placement()`;
  `set_placement()` calls `m_position.set()` and then does what it does
  today (the reader's window, the ProcessView, the track).
- `TClipPlacement` stays the value to compute with and to send to the
  audio thread (trivially copyable; `TLocation` is a QObject and cannot go
  in it).
- Nothing stored twice: `TLocation` is the clip's own timeline part, no
  longer the base class's; `ProcessView` is the audio thread's published
  view.
- The signal stays `TLocation`'s `locationChanged()`: no new notifier, no
  virtual begin/end getters.
- `TAudioClip::location()` is `final`, so `TTimeLineEntityIndex<TAudioClip>`
  calls it directly and the real-time check of the shared
  `TTimeLineSearch` walk sees no virtual call. Where an index holds a base
  type, the implementation of `location()` is `T_REALTIME_SAFE` (Remon,
  2026-11-15).
- `TAudioClipGroup` goes with the controllers branch, so no design for its
  range here: it keeps its `TLocation` exactly as it uses it today, only as
  its own member instead of the base class's, and implements `location()`
  from it. Its header says "goes with the controllers branch" (Remon,
  2026-11-15).
- `TLocation` keeps range and signal. Its moving flag goes if nothing sets
  it true (the inventory says nothing does for a clip; check the markers).
  Its snappable flag stays for now: the snap exclusion is planned for the
  controllers branch (the drag action tells the snap list what is
  dragged); note it there.

## Principles

- One question per structure: the contract answers "where on the
  timeline"; `TClipPosition` answers "where, and which part of the source".
- One truth, published views.
- Readers depend on the contract, never on how an entity stores it.

## Do mechanically (one commit per step; read ctest before every commit)

1. `TTimeLineEntity`: `m_location` out, the contract in. `TTimeLineMarker`,
   `TAudioClipGroup` and the test fakes own their `TLocation` and implement
   `location()`.
2. `TClipPosition`, with a headless test: `set()` changes both parts and
   fires `locationChanged()` once; `placement()` gives back what was set.
3. `TAudioClip` uses `TClipPosition`; `m_sourceStart` and the base class's
   `m_location` go from it.
4. Readers outside an entity use the const `location()` or
   `get_location_start/end()`; route every writer from outside through the
   entity's own functions (`set_snappable()` and the six connects from the
   inventory; connects work on the const reference).
5. The work cursor's snap position keeps a plain `TLocation`, without an
   entity.
6. The fades' unused `set_parent_timeline_entity()` goes.
7. Tests: the index and the snap list through the contract with a clip and
   a marker; a clip's edges, move and split change `location()` and
   `ProcessView` together, `locationChanged()` once per change; an old
   project's render byte-identical.

## For Fable's review (one round, answer only these)

1. Does the contract (const `location()`, `move_to_location()`) cover every
   reader in the inventory?
2. Can every writer from outside go through the entity's own functions,
   without a new public setter that brings the problem back?
3. `TClipPosition`: anything in today's `TAudioClip` that sets `m_location`
   or the source start outside `set_placement()` and would bypass it?
4. Anything in this work order that goes against CLAUDE.md or
   `doc/decisions.md`.

Report per question: OK, or the problem and a proposal.

## Done when

- `TTimeLineEntity` stores nothing; no public non-const `location()`
  anywhere; `TAudioClip` has one position member.
- GCC and Clang without new warnings; ctest green; ASan + UBSan clean; TSan
  only the known.
- An old project's render byte-identical.
- `doc/decisions.md`: "TLocation is each entity's own timeline part;
  TTimeLineEntity is the contract; TAudioClip's position is one member,
  TClipPosition (Remon, 2026-11-15)", replacing the earlier rows about the
  placement's stored truth.
