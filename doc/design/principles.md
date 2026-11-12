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

It applies beyond the audio path: the IO scheduler, the object pool, the
controllers. Its application on the audio path:
`realtime-audio-path.md`, section 2.1.
