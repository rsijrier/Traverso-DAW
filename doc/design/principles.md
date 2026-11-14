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
