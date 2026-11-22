# Work order: io route

Nov 21, 2026 · @Remon (revised Nov 22, 2026)

Names (Remon, 2026-11-22, after the steps were built): the messenger's queues are named by their direction, `requests_to_io()` and `replies_from_io()`; `TIOHandOver` is `TIOAddressedRequest`, its `inbox` is `destination`, and its queue is `TIOAddressedRequestQueue`. This work order uses those names.

## Before you start

Read first: `CLAUDE.md`, `doc/decisions.md`, the work order "io queues" and the contracts it left.

- **Branch:** `io-queues`, after its steps (Remon, 2026-11-22: io route changes the code io queues left, so both stay on one branch). Not phase A.
- **Commits:** one per step, each built with Clang, with ctest green. A commit needs Remon's "akkoord diff" on that step's diff.
- **No push.** One heavy job at a time.

## What it is

The post office (decided by Remon, 2026-11-22). A queue belongs to its consumer, with the consumer's wake. A request carries its address. The messenger delivers it there, and the post wakes the consumer. The messenger knows no scheduler, and the scheduler borrows only the messenger's boxes that it posts into.

| Post office | Traverso | Owner |
| --- | --- | --- |
| A letter with its address | `TIOAddressedRequest{destination, request}`, as a hop carries it (`TIOScheduler::wrap()`) | the sender until delivered, then the scheduler |
| io's letterbox and bell | the scheduler's inbox (one growing queue of `TIORequest*`) and its `TThreadWake` | the io scheduler |
| The boxes the post office empties | from the audio thread (as now), the requests to io from the GUI (new), and the replies from io | the messenger |
| The post office's bell | `m_deliveryWake` | the messenger |
| The postman | the delivery thread | the messenger |

- **The direct requests** (adds, removals, idle tasks, groups) go from the GUI into the messenger's box from the GUI. The delivery thread delivers each one to its address. The delivery thread is then the one producer of the scheduler's inbox. `TIOInbox` and `TIOInbox::Sender` go.
- **Order:** each producer's requests keep their order, and each box is first in, first out. Across routes the order comes from cause (decided by Remon, 2026-11-21): a request that must follow another is sent after that one's reply. No tag and no order in the round.
- **The scheduler's wake** is its own member. It is rung by a post into its inbox (the queue carries it, from "io queues"), by `tick()`, by a step that is done, and by `stop()`.
- **What does not change:** `TIOScheduler::post()` and its thread assert, `TIOTransaction`'s send in its destructor, `wrap()` and `wrap_end_inputs()` on the GUI thread, and every caller in core. The public API changes only in the scheduler's constructor: `TIOScheduler(TIOAddressedRequestQueue& requestsToIO, TIOReplyQueue& repliesFromIO, int threads)`. These are the messenger's box from the GUI and its box for replies, both borrowed.
- **The names follow what a queue carries, not the metaphor** (Remon, 2026-11-22, with these three aliases). They are aliases in `TIOMessages.h`, the same type and no wrapper, so the forms' checks stay:
  - `TIORequestQueue = TThreadQueue<TIORequest*, TQueueForm::Growing>`: the scheduler's own, with its wake (member `m_requests`);
  - `TIOAddressedRequestQueue = TThreadQueue<TIOAddressedRequest, TQueueForm::Growing>`: the messenger's requests to io, from the GUI, each with its destination;
  - `TIOReplyQueue = TThreadQueue<TIOReply, TQueueForm::Growing>`: the messenger's replies from io.

  `TIOInbox` and the full spelling of the reply queue go.
- **The element of the requests to io is `TIOAddressedRequest`:** the type a hop already has, so there is no new type. Its `destination` is a pointer to the scheduler's queue. The scheduler outlives every letter to it (the end, below).

## The end of the application (decided by Remon, 2026-11-21 and 2026-11-22)

As with the audio thread (7b-2):

- **The box from the GUI** gets the same pair of counts (posted, delivered). `wait_until_delivered()` also counts it.
- **The order of the end:** first the messenger is drained (`wait_until_delivered()`), then the scheduler stops.
- **A post to the scheduler after its stop is requested is a precondition violation,** not a case to handle: an assert in `post()`, and the assert below.
- **The scheduler thread's last round:** on the stop, it takes its requests and reports through the normal code, in order (`take_requests()`, `take_reports()`). It starts no steps, and then it ends.
- **`~TIOScheduler`** no longer drains its inbox. It asserts that the inbox is empty. The tasks are retired by the existing loop over `m_idleTasks`. An add taken in the last round gets no first seek, so `m_sets.empty()` fires: an add at the end is the caller's bug.
- **Still possible after a project's close:** a direct request from a take that finishes during the close (`TRecordingSession.cpp:215`, `:228`). It reaches io, because the end drains the box from the GUI first.

## Steps

1. **The box from the GUI:** in the messenger, growing, with the delivery thread's wake, and with the counts posted and delivered. The delivery round delivers each `TIOAddressedRequest` to its destination (`deliver_to_io()`). `TIOScheduler::post()` posts into this box (borrowed in the constructor). `wait_until_delivered()` counts it. Until step 2 the address is the delivery thread's queue of `TIOInbox`, so the inbox still has one producer per queue.
2. **The scheduler owns its inbox and its wake:**
   - `TIOInbox`, `Sender` and the messenger's `io_inbox()` go;
   - `TIOAddressedRequest::destination` points to the scheduler's `TIORequestQueue`;
   - the three aliases, and the reply queue's full spelling replaced by `TIOReplyQueue` (the row of 2026-11-22 in `doc/decisions.md` that named it in full changes);
   - the constructor above;
   - `Traverso()` passes the messenger's two boxes;
   - the measurement of the inbox becomes the scheduler's (`high_water()` of its queue).
3. **The end:** the last round, the assert in `post()`, and the assert in `~TIOScheduler`.
4. **Tests:** the scheduler tests run on the process's one messenger, without a device (Remon, 2026-11-22: the tests talk through the existing mechanism; done before step 1, so every step is tested through it). `tests/common/test_io_scheduler.h` waits for the delivery (`wait_until_delivered()`, which counts the outbox and the box from the GUI) before `deliver()`, `dispatch()` and its destructor; io's answers are waited for in the event loop. The scheduler without a thread stays for the step-by-step tests; its blocking removals wait on its wake until their request is in.
5. **Contracts:** the scheduler's (it owns its inbox and wake; a request carries its address; the end) and the messenger's (the post office: the boxes it empties and the bell it rings by delivering).

## Tests

| Case | Passes when |
| --- | --- |
| One producer | under TSan, only the delivery thread posts into the scheduler's inbox |
| Direct request | reaches io without an audio cycle, in the GUI's posting order |
| Blocking removal | `remove_stream()` and `remove_group()` return without waiting for a cycle |
| Woken by the post | a post into the scheduler's inbox alone wakes the scheduler thread, with no tick |
| End | a direct request posted just before the end reaches io before the scheduler goes |
| Last round | requests in the inbox at the stop are taken in order (an add then a removal of one stream leaves no stream; a task is retired); the inbox is empty after |
| Scheduler on the messenger | the scheduler tests pass on the messenger, with no device |

## Size and risk

About 150 to 250 lines in `TIOScheduler`, `TRealTimeMessenger`, `TIOMessages.h`, `Traverso.cpp`, the test helper and the constructors of about eight tests. Risk low: the round forwards without order logic, and the end is the pattern of the audio thread.

## Not in it

- **More than one io scheduler:** each then needs its own replies from io at the messenger (one producer per queue). Today there is one (`Traverso.h:59`).

## Found on the way (findings list)

- The rings of removed clips stay in io until the close (with T131).
- `TIOTransaction.cpp:32` and `:70` have no caller (dead, or for T131: decided later).
