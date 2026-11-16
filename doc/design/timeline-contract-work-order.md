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
      // Where it is on the timeline, with its locationChanged() signal.
      // Real-time safe on the base declaration and on every override
      // (realtime-audio-path.md: mark the base declaration)
      virtual const TLocation& location() const T_REALTIME_SAFE = 0;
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
      // The one writer: both parts, one locationChanged() when the range
      // changes. The source start first: set_range() emits at once, and a
      // receiver reads the whole placement
      void set(const TClipPlacement& to);
      // Drag state, not the range: goes with the controllers branch (the
      // drag action tells the snap list what is dragged)
      void set_snappable(bool snappable);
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
- `location()` is `T_REALTIME_SAFE` on the base declaration and on every
  override, as `realtime-audio-path.md` says; no `final` unless another
  reason needs it (Remon, 2026-11-15, after Fable's review: Clang infers
  `nonblocking` for no virtual function, `final` or not, so the index's
  real-time-checked walk needs the marked base declaration).
- `TAudioClipGroup` goes with the controllers branch, so no design for its
  range here: it keeps its `TLocation` exactly as it uses it today, only as
  its own member instead of the base class's, and implements `location()`
  from it. Its header says "goes with the controllers branch" (Remon,
  2026-11-15).
- `TLocation` keeps range and signal. Its moving flag goes: nothing sets it
  true, for a clip or a marker (Fable checked); its one reader goes with it
  (`TSnapList.cpp:71`, and the write at `TAudioClip.cpp:895`). Its
  snappable flag stays for now: the snap exclusion is planned for the
  controllers branch (the drag action tells the snap list what is
  dragged); note it there.
- The temporary setters `TAudioClip::set_snappable()` and
  `TTimeLineMarker::set_snappable()` write that flag for the drag commands
  (`MoveEdge`, `MoveMarker`), `TClipPosition` passing it on, each with the
  note "goes with the controllers branch (the drag action tells the snap
  list what is dragged)" (Remon, 2026-11-15). `TAudioClipGroup::set_snappable()`
  has no caller and goes.

## Principles

- One question per structure: the contract answers "where on the
  timeline"; `TClipPosition` answers "where, and which part of the source".
- One truth, published views.
- Readers depend on the contract, never on how an entity stores it.

## Do mechanically (one commit per step; read ctest before every commit)

1. `TTimeLineEntity`: `m_location` out, the contract in. `TTimeLineMarker`,
   `TAudioClipGroup` and the test fakes own their `TLocation` and implement
   `location()`, `T_REALTIME_SAFE`. The two test CMake lines that build
   `src/core/TTimeLineEntity.cpp` in (`tests/core/CMakeLists.txt:26-28`,
   `:38-40`) follow; the unused `TSplitableTimeLineEntity::starts_before()`
   goes.
2. `TClipPosition`, with a headless test: `set()` changes both parts and
   fires `locationChanged()` once when the range changes; a receiver
   connected to `locationChanged()` reads `placement()` inside the slot and
   gets what was set (the source start is written first); `placement()`
   gives back what was set.
3. `TAudioClip` uses `TClipPosition`; `m_sourceStart` and the base class's
   `m_location` go from it.
4. Readers outside an entity use the const `location()` or
   `get_location_start/end()`; route every writer from outside through the
   entity's own functions (the drag commands through the temporary
   `set_snappable()`; the six connects work on the const reference). The
   moving flag goes with its reader.
5. The work cursor's snap position keeps a plain `TLocation`, without an
   entity.
6. The fades' unused `set_parent_timeline_entity()` goes.
7. Tests (Remon, 2026-11-15):
   - the index with fakes for a range and a point (start = end), through
     the base;
   - the snap list gets its entities passed in instead of fetching them
     from the sheet (the dependency points the right way, and the
     controllers branch needs it), tested with the same fakes: moved to
     branch 3, where the drag action needs it (Remon, 2026-11-15; the note
     for branch 3 in `doc/status.md`);
   - a clip's edges, move and split (`location()` and `ProcessView`
     together, `locationChanged()` once per change) and an old project's
     byte-identical render: on Remon's run-time list (a real clip needs a
     sheet).

## Fable's review

Done, one round, 2026-11-15; Remon's decisions on it are in this file (the
real-time marker, the temporary setters, the tests, the write order in
`TClipPosition::set()`, the small points).

## Done when

- `TTimeLineEntity` stores nothing; no public non-const `location()`
  anywhere; `TAudioClip` has one position member.
- GCC and Clang without new warnings; ctest green; ASan + UBSan clean; TSan
  only the known.
- An old project's render byte-identical.
- `doc/decisions.md`: a new row "TLocation is each entity's own timeline
  part; TTimeLineEntity is the contract; TAudioClip's position is one
  member, TClipPosition (Remon, 2026-11-15)", which names the rows it
  supersedes (the stored truth and step 2 of the clip placement); those
  rows stay, the log is history. The header comment of `TAudioClip.h`
  (lines 62-64, "never m_location") follows the new member.
