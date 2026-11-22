<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Instructions for agents working on Traverso

## Working with Remon

Remon is the architect. He decides on design, scope and release planning;
the agent implements within those decisions. Reports and questions are
shaped so he can stay in that role.

### Reports
- Start every report with at most five lines:
  1. what is done (commits, branch),
  2. what needs his decision,
  3. anything that went wrong or is uncertain.
- Details (test output, measurements, analysis) go to a file in reports/
  or doc/status.md, linked from the report, not pasted into it.
- Do not present your own work as finished or correct beyond what tests
  and reviews have shown. Say what was not checked.

### What always goes to Remon
Ask before deciding, however small the change looks, when it touches:
- threads: ownership, what is shared, which thread runs what, thread pools;
- new abstractions: interfaces, base classes, strategies, wrappers, flags
  for a second code path;
- disk or network access outside the known paths (everything goes through
  byteio and the ioscheduler);
- public APIs of a library;
- existing (older) code that a change gives a new role: a new caller, a
  new thread, new input;
- functionality that already exists elsewhere in Traverso: reusing it
  across a library boundary, moving it, or writing a second version of
  it;
- the recorded design rules, the scope of the task or the release
  planning.

No polling for a change of state. A change is an event, carried by the
existing routes (the messenger, the io outbox). A timer is allowed only
to sample a display (a meter) or to detect that an event did not come (a
watchdog, a deadline); never to find an event the code can signal. When
no route exists for an event, that is a design question for Remon: ask,
do not add a timer, a sleep or a loop that looks.

When in doubt whether something belongs on this list: ask.

### Questions
A question must be answerable without reading the code. Per question:
- The question itself, in one plain line.
- What happens, in plain words. Explain every project term, or leave
  it out.
- What it means for Remon now: what he sees, what it costs.
- The options as a table "choice | consequence", the consequence in
  practice: what changes, what it costs, what risk stays.
- The agent's advice, in one line, with the reason.
At most two questions per message, numbered, so he can answer by
number and letter ("1 C 2 A").

### What the agent decides itself
Implementation choices inside those boundaries. Record each one in the
decision log with a one-line reason.

### Decision log
- doc/decisions.md, one line per decision:
  date, branch, the choice, the reason, the files.
- Every Fable review reads the decision log of the branch and checks each
  entry against the recorded design rules.
- Every review checks the diff for timers, sleeps and wait loops, and
  names each one.
- Every review checks that operations on the same object (add and
  remove, start and stop, open and close) take the same route, or that the
  second is sent only after the first one's reply
  (doc/design/principles.md), and names each pair that does not.
- Before a merge, Remon reads the decision log of the branch. List the
  new entries in the merge report.

## Design rules

The general design rules are in doc/design/principles.md.

## Writing comments and docs
Write for a human reading it tomorrow, not for an agent reading it now.
- Start with what it is for, in one plain sentence: the question it answers.
- Then where it comes from, and what is in it or what it does.
- One fact per line. Use short headed blocks ("What it is for:",
  "Where it comes from:", "What is in it:") instead of dense paragraphs.
- Say the reason next to the rule ("a muted clip stays in: it must keep
  reading, for its fade out").
- Plain words before project terms. Explain a term on first use, or name
  the file where it is explained.

## doc/ and reports/

Anything a task, a decision or a design note refers to lives in doc/
and is committed. reports/ holds measurements, logs and working
reports only; nothing in doc/ may depend on a file in reports/.

## Preconditions and failures

A precondition is an assert. A failure that can happen in normal use is
returned or reported. Never a silent early return from a void function.

## CMake linking

Every target links PRIVATE, and links every library it uses itself,
also when it only reaches that library through another library's
headers. No PUBLIC links, no exceptions. The purpose: each target's
CMakeLists.txt shows all its dependencies within Traverso.

## Code built ahead of its users

Code without a caller outside tests is allowed only when a planned
ticket will use it, and only with a row in doc/ahead-of-use.md
(planned user, limit).
- When a ticket from that list is merged, update its rows.
- When a limit is reached and the concept still has no caller, it goes
  to Remon: keep it with a new limit, or remove it. Never extend a limit
  yourself.
- Every merge report lists the rows whose limit falls in that merge.
- Looking up an object by id goes through the pool, never by walking
  the tree.
