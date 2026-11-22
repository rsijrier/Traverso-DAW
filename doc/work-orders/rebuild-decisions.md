<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Rebuild: atomic add on audio-recorder (decisions so far)

Nov 19, 2026 · @Remon

## Status and order

This is not the work order yet. It collects what was decided on 2026-11-19, so the work order for the rebuild can be written from it after the PoC review.

The atomic add is rebuilt on `audio-recorder` with the PoC (`poc/atomic-add`) as its reference. The PoC is not merged. Its answers and measurements are the reference, not its tests: of the eight cases in its test table only one passed as a real test, so the rebuild builds them. With the same names on both branches, the final diff against the PoC shows what changed in behaviour.

Order on `audio-recorder`:

1. The Hoppy review and merge (done).
2. The rename of the real-time names, on `audio-recorder` and on the PoC (done on both).
3. Rebuild, phase A: the foundation.
4. T140: the real track, sheet and clip group headless in a test, so the seamless split and the remove while rolling can be tested. Then rebuild, phase B: the atomic add.

The close fix (T177) is not built separately. Its design moves into phase A in its final form. Until then T177 stays an open bug: do not close a project while a take is still finishing.

## Design decisions

1. **Messenger and Hoppy.** The messenger (`TRealTimeMessenger`) is the transport between threads: it carries everything that crosses threads. Hoppy is the route a transaction takes with it.
2. **Two transactions.** `TRealTimeTransaction` is applied in one audio cycle. `TIOTransaction` is sent to one scheduler as one set and answered once. Neither rolls back: the reply holds the outcome per stream.
3. **One destination per hop.** `transaction.after_applied(...)` goes to exactly one place: an io transaction, passed with `std::move`, or an owner with a closure. `ioTransaction.after_io(owner, closure)` brings the reply back. Several calls on one transaction are fine, also from transactions that joined it (a CommandGroup, a hold): each call is one hop with one destination, and the outermost sends them once it is applied (changed 2026-11-20, the assert went). The messenger's thread frees and delivers; it runs no domain code. It is named TRealTimeMessenger::DeliveryThread (decided 2026-11-20, instead of Worker), so nobody gives it work. No hop types: the transactions link directly.
4. **"After applied"** replaces "after real-time": the audio thread applied the transaction and no longer sees the old state.
5. **The reply brings the request back.** The caller keeps no table of pending requests. The owner reads the GUI when the reply arrives.
6. **The io inbox and outbox move into the messenger, in this rebuild.** The queue type lives in `support`, Qt-free. One SPSC queue per producer and consumer pair (GUI to io, delivery thread to io, io to delivery thread). Delivery wakes io. Only the messenger's delivery to the GUI is a queued Qt call: the one Qt boundary. Changed by Remon on 2026-11-22 (work order "io route"), as a post office: a queue belongs to its consumer, with the consumer's wake. The io scheduler owns its inbox and its wake; the messenger owns the boxes its delivery thread empties (from the audio thread, the requests to io from the GUI, and the replies from io) and its own wake. A request carries its destination, the inbox of its scheduler (`TIOAddressedRequest`); the messenger delivers it there, and the post wakes the scheduler. The messenger knows no scheduler; the scheduler borrows only the messenger's boxes it posts into.
7. **Empty transactions do nothing.** The assert on an empty list sits on the scheduler's API, which then never gets one.
8. **Nesting:** at most one level, where the route waits for a reply. A hop that starts a new route calls a named function.
9. **One place for every clip mutation:** `TSheet::apply_clip_mutation`. Split, crop, external processing, import, delete and load are one line each. The details from the PoC stay: running takes join at `takeWritten`, a pure removal goes straight to the swap in the caller's transaction, a clip without a valid reader has no stream, and every track gets one call with its own list.
10. **Names in code:** `addStreamsTransaction`, `swapTransaction`, `removeStreamsTransaction`, `streams_of`. New types and functions use the names of the rename work order from the start.

## Phase A: the foundation

New routes and API, every existing caller moved over, and the tests stay green. The only new behaviour is the guarantee at close (6 and 7). Reviewed on its own, before phase B.

1. **The scheduler-level risk tests:** remove from a pending set, rule 4, an add then a remove before the reply, with real threads under TSan.
2. **The PoC's scheduler part, rebuilt:** sets with one reply, asynchronous removal, rule 4, the `std::vector` API (moved here from phase B on 2026-11-20: the sets exist only on the PoC, and `TIOTransaction` is built on them).
3. **The queue type in `support`,** reusing the messenger's queue.
4. **The io inbox and outbox in the messenger:** every request to the scheduler goes through it. Exceptions until T131: the blocking removals in `~TAudioClip` and `~TSheet`.
5. **`TIOTransaction`** over the sets.
6. **`after_applied()`**, one hop per call.
7. **Every caller moved to the messenger:** the one `add_io` caller and the six emits after `afterApplied`. `TRtAfterRealTime` goes.
8. **The delivery thread nested** as `TRealTimeMessenger::DeliveryThread`. Made with `QThread::create()`, as the scheduler's thread, not a `QThread` subclass moved to itself; no `quit()` (2026-11-20).
9. **Writers leave io by themselves;** `end_inputs` makes a writer due itself. A write error is a latest value the session reads, and ends the take through the stop route.
10. **The project close and the take's save** (playable first, saved after).
11. **Contracts,** with `seekFinished` as the one named Qt exception until the transport refactor.

Phase A is built on its own branch `rebuild/phase-a` and goes into `audio-recorder` once accepted.

## Phase B: the atomic add

On the foundation of phase A, in commits along the final design.

1. **The clip-level tests:** fast undo of a clip, undo then redo, a split undone before the reply, one set in one cycle; with T140, the seamless split and the remove while rolling; 1000 splits once T131 frees clips.
2. **Two sides per track:** `m_clips` for the GUI and `m_scheduledClips` for the schedule, with `TMutationReply::decide`. An empty list becomes an assert, after every caller is checked.
3. **`apply_clip_mutation`** as the one place, with the use cases as one line each.
4. **Takes:** the GUI side at their start, the schedule at `takeWritten`.
5. **Move to another track:** `TTrackMove::plan`, one transaction, no io.
6. **Contracts:** thread lines on every public function on the path, and the comments for borrowed pointers.
7. **Findings from the PoC:** uninitialised members in `TBufferedAudioStream`, `TAudioClipManager` with lists, the N² cases if confirmed. Note (2026-11-20): check whether TAudioClip::attach\_to\_sheet() is still needed once apply\_clip\_mutation owns the clip side. Today the clip puts its own reader into io there (TAudioClip.cpp:680); in the end design the clip does not know the sheet or io. Either the design already removes it, or it is a leftover to name.
8. **Io answers before the audio thread reads: a contract, enforced** (Remon, 2026-11-22). The audio thread reads a reader's rings only after io answered the add of its stream: the first seek, which makes the rings, is done by then. The code enforces this order, not a rule the caller keeps: the audio thread reaches a stream only through the schedule side (2), and only the add's reply puts it there, so a stream that io has not answered cannot be read. `tests/streams/test_stream_rings.cpp` then follows the program's route: its audio thread gets the stream from the add's reply, not straight after `add_stream()`. Cause: night run of 2026-11-22, where the test's audio thread read a stream whose first seek was still making its rings; in phase A the test is fixed to read the status as `ringbuffer_read()` does.

## Research questions

Each one is answered with a test or a list, not an opinion, and goes to Remon before it is built.

1. **Rule 2 in io, through the add generation.** A remove request carries the stream's add generation, and io ignores it if the stream was added again since. That would replace the GUI check after real-time, and the rule that a later add cancels an asynchronous removal. It holds only if every clip that comes back into the GUI goes through `add_streams`. Criterion: a test with fast undo and redo mixed, under TSan. Without that test, the check in the GUI stays.
2. **Is `after_io` optional?** Go through every use case. Expected: needed for add, load, a window change and recording; not for removing reader streams. Writers always get a reply, since their owner deletes them only after it.
3. **One reply per set or per writer** when takes stop. Leaning towards per set.
4. **Macro commands:** does `TUndoCommand` with child commands open one outer transaction? If it does, two removals in one macro call `after_applied` twice on one transaction, and the assert fires. Answered 2026-11-20: a CommandGroup and a hold do join; settled by one hop per call (decision 3). Still to judge in phase B, from the caller's side: is it proper behaviour that two children's removals travel in one outer transaction? Find a real case (a CommandGroup or hold that removes clips in two children); if there is none, consider keeping the assert after all.

## Known patterns

What Traverso builds here is made of known patterns. The design note names them, one line each, so a reader can look them up and see where Traverso differs and why. A pattern is used because the problem is that problem, not pasted onto it.

| Traverso | Pattern | Where Traverso differs |
| --- | --- | --- |
| `TRealTimeSnapshot`, `TRealTimeValue` | RCU (read-copy-update) with deferred reclamation | The grace period is one applied transaction: the delivery thread frees what the audio thread let go of |
| `TRealTimeMessenger` | Message passing; the io scheduler's inbox is its mailbox from the actor model, the messenger the post office that delivers to it | One SPSC queue per pair of threads, not one queue per actor; only the delivery to the GUI goes through Qt |
| The queues inside the messenger | Lock-free queue (moodycamel) | Used as it is, not rebuilt |
| `TRealTimeTransaction` | Transaction, batch of changes | Applied in one cycle, no rollback |
| `TIOTransaction` with one reply | Fork-join | A stream removed before it was ready counts as done; a read error counts as ready |
| `after_applied()`, `after_io()` | Continuations with thread affinity, as `QFuture::then(context, ...)` | One destination per call, each call one hop (decision 3) |
| The undo stack and its commands | Command pattern | Commands become data with the controllers branch |

## Not in the rebuild

- **Seek** and `seekFinished`: they wait for the transport refactor, which gives the transport one owner in the audio thread.
- **The call graph** and the **RT buffer allocator**. The night's numbers go to their design notes: one load transaction applied 20218 changes in 803 µs (60 % of a 64-frame cycle), and the 5.3 s of silence after a load is the ring allocation: 99.7 % of the streams' first placement, 1205 MiB locked for 4000 streams, the same with a warm and a cold cache.
- **The split of branch 3** (`TAudioClipGroup` and `MoveClip` into controller, thin command and sheet function).
- **Playing while dragging** (the user preference of question 7).
- **The `publish_at_end()` fix:** its own commit on `audio-recorder`, measured before and after.

## To check before the work order

- Done (2026-11-20): the PoC measurements, the rename on both branches, the close-fix status. The PoC is accepted as done with two deviations: playing while dragging is not built (its claim of no new mechanism is unproven), and its test table is mostly unbuilt.
- The status of the close-fix agent: what is committed, and what is kept as a patch.
- Opening a new recording: is the writer prepared in io before the recorder writes into it?
