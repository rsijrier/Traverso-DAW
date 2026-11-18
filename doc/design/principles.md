<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Design principles

Rules for the design of all Traverso code, for humans and agents alike.
Each rule is Remon's; a change to a rule is his too.

## One question per structure (Remon, 2026-11-12)

Every structure answers one question. From that follow its single owner,
its single reason to change, and one publish path. A structure that starts
answering a second question is the signal to split it, not to add a check.

Two layers, with a different weight:

- **The rule** (one question, one owner, one reason to change): a
  guideline for all code, the GUI and the controllers included.
- **The consequences** (a snapshot per change, immutable after publish,
  one publish path): a hard rule for structures another thread reads
  without a lock: the core, the audio runtime, the IO scheduler, audio
  file IO. There a structure with two questions is not untidy but a race.
- **The GUI and the controllers:** the boundary is the only hard point. A
  user action that changes something the audio thread reads is one
  transaction, through the owner's single path (e.g.
  `TAudioClip::location_set()`). The controller opens it through an
  action scope named in the edit domain; no `TRt` types appear in
  controller or GUI code.
  Today (2026-11-12) that is the goal, not the state: there is no action
  scope yet, and `TRtTransaction` appears directly in `src/commands`
  (`CommandGroup`, `Fade`, `MoveCurveNode`, `TAddRemoveCommand`,
  `TFadeRangeCommand`), `AudioClipEditDialog.cpp` and `TMainWindow.cpp`.
  The way there: T148 (with the controller migration).

Its application on the audio path: `realtime-audio-path.md`, section 2.1.

## Data stays with its owner; logic and coordination get their own place (Remon, 2026-11-18)

Code spread over classes moves by one question: does it hold domain data?

| Answer | Where it goes | Examples |
|---|---|---|
| Yes: it is the domain's state | Stays with its owner | m_clips in TAudioTrack; the ProcessView in TAudioClip |
| No: it only computes | A header of its own, pure, tested headless | TClipPlacement, TTimeLineSearch, TIOPlanner |
| No: it orders work between owners | A class of its own in a layer above them, owning nothing | TAudioRecorder, TRecordingSession; next the sheet graph and transport |

Rules that follow:
- A coordinating class holds no domain data. It borrows what it needs (raw pointers, borrowed by contract) and calls the owners' small functions.
- An owner does not know the order of a change across owners; the coordinating class does, in one function, so the life of a change is visible in one place.
- Pure logic gets no interface and no test-only abstraction: it takes plain values and functions, as TIOPlanner does.
- When coordination first appears inside an owner (as clip mutation did in TSheet), it may stay there while it is visible in one function; moving it into its own class is then a move, not a redesign.

Why: an owner that also coordinates grows into a class with many domains (TSheet), which agents and reviewers work in worse. Data in one place and order in one place keep each readable and testable.

## Qt containers at the Qt boundary, std in the libs below it (Remon, 2026-11-18)

- GUI, QML and code that feeds them (views, signals, the domain objects the GUI reads) use Qt containers: the Qt idiom where the API is Qt.
- The libs below the GUI (ioscheduler, byteio, audiofileio, dsp, the waveform engine, the real-time side) use std containers: they can take an allocator (the mlocked pool, the RAB), have no implicit sharing across threads (no detach, no atomic refcount on a copy), and build and test without Qt.
- The boundary is a step that builds the other side's list anyway (clips to streams); build it in the target's type and move it, so the boundary costs no copy.
- A path that already has a list type keeps it.
- Swapping containers does not make a lib Qt-free; QObject, QString, QThread and QFile are their own steps (the pool rework, T71 step 2c).

## Comparing floats (Remon, 2026-11-14)

What it is for: every float comparison on the audio path says which
question it answers, so a reader does not have to work out why `==` or a
margin was chosen.

- "Does the difference matter for the sound?": `nearly_equal()`,
  `is_nearly_one()`, `is_nearly_zero()`, with a margin of 1e-6 (-120 dB).
- "Are these the same bits?": `exactly_equal()`. For a value against a
  stored copy of itself, against an exact constant it was set to, and
  where samples must stay bit-identical to older code.
- Bounds (`<`, `>`, `<=`, `>=`) are not equality and stay as they are.
- A comment above the comparison says why this kind.

The rules, with the reasons (rounding, exact numbers, FMA on ARM64), are
at the top of `src/support/TFloatCompare.h`. The CMake option
`TRAVERSO_WARN_FLOAT_EQUAL` turns on `-Wfloat-equal` for `src/dsp` and
`src/core`, so the compiler reports every raw `==` on floats.
