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
3. **One destination per hop.** `transaction.after_applied(...)` goes to exactly one place: an io transaction, passed with `std::move`, or an owner with a closure. `ioTransaction.after_io(owner, closure)` brings the reply back. A second call on the same transaction is an assert. The worker frees and delivers; it runs no domain code. No hop types: the transactions link directly.
4. **"After applied"** replaces "after real-time": the audio thread applied the transaction and no longer sees the old state.
5. **The reply brings the request back.** The caller keeps no table of pending requests. The owner reads the GUI when the reply arrives.
6. **The io inbox and outbox move into the messenger, in this rebuild.** The queue type lives in `support`, Qt-free. One SPSC queue per producer and consumer pair (GUI to io, worker to io, io to worker). Delivery wakes io. Only the messenger's delivery to the GUI is a queued Qt call: the one Qt boundary.
7. **Empty transactions do nothing.** The assert on an empty list sits on the scheduler's API, which then never gets one.
8. **Nesting:** at most one level, where the route waits for a reply. A hop that starts a new route calls a named function.
9. **One place for every clip mutation:** `TSheet::apply_clip_mutation`. Split, crop, external processing, import, delete and load are one line each. The details from the PoC stay: running takes join at `takeWritten`, a pure removal goes straight to the swap in the caller's transaction, a clip without a valid reader has no stream, and every track gets one call with its own list.
10. **Names in code:** `addStreamsTransaction`, `swapTransaction`, `removeStreamsTransaction`, `streams_of`. New types and functions use the names of the rename work order from the start.

## Phase A: the foundation

New routes and API, every existing caller moved over, and the tests stay green. The only new behaviour is the guarantee at close (6 and 7). Reviewed on its own, before phase B.

1. **Build the tests of the design's risks first:** the table tests of `decide`, the scheduler tests (sets, rule 4, cancelling) and the eight cases of the PoC's test table, including 1000 splits with RSS. The PoC passed only one of its eight cases as a real test: fast undo, undo then redo and a split undone before the reply are built here with real threads; the two that need audio wait for T140.
2. **The io routes in the messenger:** the queue type in `support`, the inbox and outbox of io, and the wake on delivery. Tests under TSan.
3. **`TIOTransaction`** over the scheduler's set (the PoC's FillSet): one reply per set, an empty transaction does nothing.
4. **`after_applied()`:** first an inventory of every caller of `TRtAfterRealTime::add` and `add_io`, with what each does on the worker. Then every caller moves to `after_applied()`, and `TRtAfterRealTime` goes.
5. **The worker** becomes `TRealTimeMessenger::Worker`, nested and private.
6. **Writers leave io by themselves**, once their input ended, their ring is empty and their file is closed, or on a write error. `end_inputs` is a request in the inbox. The reply comes through `after_io`, and the owner deletes a writer only after it.
7. **The project close:** it first ends running takes itself, then waits, blocking and with no timeout, until the write scheduler holds no writers. `TRecordingSession::close()` goes. A write error ends its take and tells the user which file is incomplete.
8. **The findings of the close-fix research** (reports/writer-exit-and-close-2026-11-18.md): `finish_take()` saving during a close against "ask", the refusal that only `exit()` has, the write error path, SIGTERM.
9. **Contracts:** "What callers may rely on" in `TIOScheduler.h` (the PoC's section plus the writer rule), and the same for `TIOTransaction` and `after_applied`.

## Phase B: the atomic add

On the foundation of phase A, in commits along the final design.

1. **The scheduler API from the PoC:** prepare on a worker, sets, asynchronous removal, rule 4, `std::vector` at the boundary.
2. **Two sides per track:** `m_clips` for the GUI and `m_scheduledClips` for the schedule. An empty list becomes an assert, after every caller is checked: the reply, the move, the load and the take.
3. **`apply_clip_mutation`** as the one place, with the use cases as one line each.
4. **Takes:** the GUI side at their start, the schedule at `takeWritten`. The take's half second is the project save in finish\_take() on the GUI thread (478 to 603 ms; the scheduler is done in 3.5 to 8 ms): the take becomes playable first, the save comes after (this is step 9 of phase A). That the save itself takes half a second goes to the JSON format research.
5. **Move to another track:** `TTrackMove::plan`, one transaction, no io.
6. **Contracts:** thread lines on every public function on the path, and the comments for borrowed pointers.
7. **New tests:** the destructor order at `after_applied`, a close while a take's io set is still running, a fast undo with real threads (rule 4).
8. **Findings from the PoC:** uninitialised members in `TBufferedAudioStream`, `TAudioClipManager` with lists, the N² cases if confirmed.

## Research questions

Each one is answered with a test or a list, not an opinion, and goes to Remon before it is built.

1. **Rule 2 in io, through the add generation.** A remove request carries the stream's add generation, and io ignores it if the stream was added again since. That would replace the GUI check after real-time, and the rule that a later add cancels an asynchronous removal. It holds only if every clip that comes back into the GUI goes through `add_streams`. Criterion: a test with fast undo and redo mixed, under TSan. Without that test, the check in the GUI stays.
2. **Is `after_io` optional?** Go through every use case. Expected: needed for add, load, a window change and recording; not for removing reader streams. Writers always get a reply, since their owner deletes them only after it.
3. **One reply per set or per writer** when takes stop. Leaning towards per set.
4. **Macro commands:** does `TUndoCommand` with child commands open one outer transaction? If it does, two removals in one macro call `after_applied` twice on one transaction, and the assert fires. Report only; Remon decides whether it needs handling.

## Known patterns

What Traverso builds here is made of known patterns. The design note names them, one line each, so a reader can look them up and see where Traverso differs and why. A pattern is used because the problem is that problem, not pasted onto it.

| Traverso | Pattern | Where Traverso differs |
| --- | --- | --- |
| `TRealTimeSnapshot`, `TRealTimeValue` | RCU (read-copy-update) with deferred reclamation | The grace period is one applied transaction: the worker frees what the audio thread let go of |
| `TRealTimeMessenger` | Message passing; its inbox and outbox for io are mailboxes from the actor model | One SPSC queue per pair of threads, not one queue per actor; only the delivery to the GUI goes through Qt |
| The queues inside the messenger | Lock-free queue (moodycamel) | Used as it is, not rebuilt |
| `TRealTimeTransaction` | Transaction, batch of changes | Applied in one cycle, no rollback |
| `TIOTransaction` with one reply | Fork-join | A stream removed before it was ready counts as done; a read error counts as ready |
| `after_applied()`, `after_io()` | Continuations with thread affinity, as `QFuture::then(context, ...)` | Exactly one destination per step, enforced with an assert |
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
