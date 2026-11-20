# Work order: rebuild phase A, the foundation

Nov 20, 2026 · @Remon

## Before you start

Read first: `CLAUDE.md`, `doc/decisions.md`, `doc/design/principles.md` (with the real-time vocabulary from the rename), and the doc "Rebuild: atomic add on audio-recorder (decisions so far)". This work order builds the foundation those decisions describe.

- **Branch:** `audio-recorder`, after the rename. Phase A is reviewed and accepted on its own before phase B starts.
- **What phase A is:** new routes and API, every existing caller moved over, and the guarantee at project close. The atomic add itself (track sides, `apply_clip_mutation`, takes into the schedule, move) is phase B, not here.
- **The reference:** the PoC, `poc/atomic-add` at `071b6138` (renamed; tags `poc-atomic-add-tested` and `poc-atomic-add-measured`). Read it for how the scheduler's sets and replies work. Do not copy it: phase A replaces its API. Its tests are few: of the eight cases in its test table only one passed as a real test, so phase A builds them.
- **Commits:** one per step, each built with Clang, with ctest green. A commit needs Remon's "akkoord diff" on that step's diff; an OK on a plan is not one.
- **One heavy job at a time** on the 16 GB laptop: no build, ctest or sanitizer run while another session builds or the night run runs.
- **No push.**
- **When it is done:** every step below is committed, the tests in the last section pass under TSan (with only the existing `race:queued_activate` suppression), and `TRtAfterRealTime` is gone. A finding after that goes to the findings list, not into phase A.

## End design

When phase A is done, the code reads like this. The example is the stop of the takes; every route has the same shape.

```cpp
// GUI thread. The whole life of stopping the takes: rt -> after applied -> io -> after io
void TRecordingSession::end_takes()
{
    TRealTimeTransaction transaction;                        // gui -> rt
    TIOTransaction endInputs(m_services.writeScheduler);
    for (const std::unique_ptr<TAudioTake>& take : m_running) {
        if (take->is_ended()) {
            continue;
        }
        m_services.stopTake(take->track(), transaction);     // rt: the recorder leaves its track
        take->end();
        endInputs.end_input(take->writer());                 // io: collected, not sent yet
    }
    endInputs.after_io(this, [this](const TIOResult& result) {   // io -> gui, one reply
        for (const TIOStreamResult& written : result.streams) {
            finish_take(take_of(written.stream), written);   // a named function: no second nesting
        }
        emit takesChanged();
    });
    transaction.after_applied(std::move(endInputs));         // io once rt let go; empty: nothing
}
```

- **`TRealTimeMessenger`** is the transport for everything that crosses threads. It has an inbox and an outbox for each io scheduler. Its worker, `TRealTimeMessenger::Worker`, is nested and private.
- **`TIOTransaction`** collects io requests for one scheduler and is sent as one set, with one reply.
- **`TRealTimeTransaction::after_applied()`** takes an io transaction (with `std::move`) or an owner with a closure. One destination; a second call is an assert.
- **`TIOTransaction::after_io(owner, closure)`** brings the reply back to the owner, as a queued Qt call made by the messenger: the one Qt boundary. It is optional.
- **Io is woken by delivery** into its inbox, not by the audio thread's tick alone.
- **A writer leaves io by itself** once its input ended, its ring is empty and its file is closed, or on a write error. The reply says so; the owner deletes it only after.
- **A project close** ends running takes itself, then waits until the write scheduler holds no writers. `TRecordingSession::close()` is gone.
- **`TRtAfterRealTime`** is gone. Every former caller uses `after_applied()`.

## Principles

1. **The route is written at the caller.** Whoever starts a route writes every hop of it in one function: the transaction, `after_applied`, the io transaction, `after_io`. The workers (audio thread, worker, io) know nothing of the route.
2. **One destination per hop.** After the real-time transaction: an io transaction or an owner, never both, never a second one. The worker frees and delivers; it runs no domain code.
3. **The reply brings the request back.** No table of pending requests at the caller. The owner reads the GUI when the reply arrives, not when it asked.
4. **Every crossing between threads goes through the messenger.** The only queued Qt call is the messenger's delivery to the GUI. Io and audioruntime stay Qt-free; the queue type lives in `support`.
5. **One SPSC queue per producer and consumer.** A second producer on a queue is a bug, as found before (the empty wake event in the wrong queue).
6. **At most one level of nesting,** where the route waits for a reply. A hop that starts a new route calls a named function.
7. **Empty is nothing.** An empty transaction does nothing and is not sent. The scheduler's API asserts on an empty list, and never gets one.
8. **A precondition is an assert.** A failure in normal use (a write error, a file that cannot be read) is returned and reported, never a silent early return.
9. **Only what the audio thread touches must be real-time safe.** The audio thread's queues are lock-free and allocation-free; the outbox from io to the worker may be an ordinary queue.
10. **The names are those of the rename** and of `principles.md`: transaction, change, after applied, after io, messenger, Hoppy. "Step" only for io work.

## Mechanical: do it yourself

- Moving a caller from `TRtAfterRealTime::add` or `add_io` to `after_applied()`, when the inventory (the first question) puts it in a class Remon accepted.
- Includes, forward declarations, file moves that follow a class.
- Compiler-guided call-site conversions.
- Record each choice that is yours in `doc/decisions.md`, one line with its reason. A mechanical consequence gets at most a line in the report.

## Ask first, with options, advice and consequence

- **Threads:** which thread runs what, who owns a queue, who may produce into it, how io is woken.
- **A new type, interface or base class** beyond `TIOTransaction`, the inbox and outbox, and the queue type in `support`.
- **Public API of a library:** the scheduler's requests (for example `end_inputs`), its signals, what `TIOResult` holds.
- **Behaviour that changes,** also in an edge case: a close with a take still finishing, a write error while recording, SIGTERM, a reply that arrives after its owner is gone.
- **A caller that does not fit** one of the two destinations, or does domain work on the worker today.
- **An interim state** that deviates from the end design.
- **Before you add mechanism:** how does the existing code already do this? The messenger's queues, the scheduler's sets (the PoC's FillSet) and its reply are there to reuse.

## First question: research only, no code

Report at most five lines on top, details in `reports/rebuild-phase-a-2026-11-20.md`.

1. **Every caller of `TRtAfterRealTime::add` and `add_io`** on `audio-recorder`: file and line, what it does on the worker, and where its work goes. Put each in one class:
   - (a) frees only: stays inside Hoppy, no destination;
   - (b) goes to an owner: `after_applied(owner, closure)`;
   - (c) goes to io: `after_applied(std::move(ioTransaction))`, with which request;
   - (d) fits none: domain work on the worker, or two destinations. List these separately; Remon decides each.
2. **Every crossing between threads that does not go through the messenger today:** every `Qt::QueuedConnection`, `QMetaObject::invokeMethod` with another thread's object, and signal emitted from a non-GUI thread, in `src/` outside `sheetcanvas/`. Per case: from which thread to which, and what it carries. At least these are known: the scheduler's add reply and `seekFinished`, the writer's `fileFinished`, peak builds, `_bufsize_callback()` from a JACK thread, `TAudioRecorder::finished`.
3. **The io scheduler's intake today:** how a request from another thread gets in, who consumes it, and what wakes the scheduler thread. Confirm that nothing ticks it after `disconnect_from_audio_device()`.
4. **Macro commands:** does `TUndoCommand` with child commands open one outer transaction? If it does, two removals in one macro would call `after_applied` twice on one transaction.
5. **Opening a new recording:** is the writer prepared in io before the recorder writes into its ring?
6. **Anything in the code that contradicts the end design.** List it, do not resolve it.

The close-fix research (`reports/writer-exit-and-close-2026-11-18.md` and its patch) is input: read it first, and do not repeat what it already found.

## Steps

After Remon's decisions on the first question. One commit per step, in this order; each layer stands on a tested layer below.

1. **Build the tests of the design's risks.** The PoC has few: only "remove a stream of a set that is still pending" passed as a real test. Build, with real threads at scheduler level and under TSan: fast undo (add, undo before the reply), undo then redo before the reply, a split undone before the reply, all clips of one set entering in one cycle, and rule 4. Port the PoC's table tests of `decide` and its scheduler tests as they are. The seamless split and the remove while rolling need audio through the real track: mark them as waiting for T140. 1000 splits with RSS stays a measuring mode until T131 frees clips.
2. **The queue type in `support`,** Qt-free, with its own test. Reuse the messenger's existing lock-free queue; do not write a new one.
3. **The io inbox and outbox in the messenger,** one SPSC queue per pair (GUI to io, worker to io, io to worker). Delivery wakes the scheduler thread. Tests under TSan: order kept, nothing lost, io woken without a tick.
4. **`TIOTransaction`** over the scheduler's set: collect, send as one set at the end of its scope or when moved into `after_applied`, one reply, an empty one does nothing. Make it the only way in for adds and removes; the old "Any thread" calls become thin wrappers or go.
5. **`TRealTimeTransaction::after_applied()`** with its two forms, and the assert on a second call. Test the destructor order: an io transaction moved into `after_applied` is not sent before the real-time transaction is applied.
6. **Move every caller** of `TRtAfterRealTime::add` and `add_io` to `after_applied()`, by the classes Remon accepted. Then remove `TRtAfterRealTime`.
7. **Nest the worker** as `TRealTimeMessenger::Worker`, private.
8. **Writers leave io by themselves:** `end_inputs` as a request; the writer's step reports "done" (a small struct, not a special value of an int); the scheduler takes it out and replies; the owner deletes it only after. A write error ends the writer the same way.
9. **The project close and the take's save:** end running takes first, then wait, blocking and with no timeout, until the write scheduler holds no writers. `TRecordingSession::close()` goes. A write error ends its take and tells the user which file is incomplete. In `finish_take()` the take becomes playable first and the project is saved after: the save (478 to 603 ms on the GUI thread) is the take's half second, not the scheduler (3.5 to 8 ms). It never saves during a close against "ask". Take along the other close-fix findings: the refusal only `exit()` has, SIGTERM.
10. **Contracts:** "What callers may rely on" in `TIOScheduler.h` (the PoC's section, plus the writer rule), and the same for `TIOTransaction`, `after_applied` and the messenger. The class comment of `TRealTimeMessenger` starts with "The postman between threads. Hoppy is the route a transaction takes with it."

## Tests

All as ctest cases. The race cases also under TSan, with only the existing `race:queued_activate` suppression; the scheduler tests also under ASan.

| Case | Passes when |
| --- | --- |
| Messenger to io | requests arrive in posting order, none lost, io woken without an audio tick |
| Io to owner | the reply arrives in the owner's thread; with the owner gone, it is dropped and nothing leaks |
| Empty transactions | an empty io or real-time transaction sends nothing; the scheduler never sees an empty list |
| Destructor order | an io transaction moved into `after_applied` reaches io only after the real-time transaction is applied |
| Second `after_applied` | asserts |
| Writer leaves by itself | input ended, ring drained, file closed, out of io, then the reply; deleting the writer in the reply is safe while the scheduler runs on |
| Close while finishing | the file holds every written frame and a valid header |
| Close while recording | the take is ended first, its file is complete |
| Close with no takes | the wait returns at once |
| Write error while finishing | the take ends, the user is told, the close completes |
| The design's risks | fast undo, undo then redo, a split undone before the reply, one set in one cycle and rule 4 pass with real threads under TSan; the seamless split and the remove while rolling are marked as waiting for T140 |

## Report

- At most five lines on top: what is done (commits), what needs Remon's decision, what went wrong or is uncertain. Details go to `reports/`, linked.
- The commits, one line each.
- The inventory of the first question, with the class of each caller as it ended up.
- The contracts of `TIOScheduler`, `TIOTransaction`, `after_applied` and the messenger, as written.
- The new rows in `doc/decisions.md`.
- Small findings as a list; do not fix them in phase A.
