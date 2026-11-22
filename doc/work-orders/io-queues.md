# Work order: io queues

Nov 21, 2026 · @Remon

## Before you start

Read first: `CLAUDE.md`, `doc/decisions.md`, and the contracts phase A wrote (`TRealTimeMessenger.h`, `TIOScheduler.h`, `TIOTransaction.h`, `support/TThreadQueue.h`, `support/TIOMessages.h`).

- **Branch:** its own, `io-queues`, from `audio-recorder` once phase A is merged into it. Not phase A.
- **Commits:** one per step, each built with Clang, with ctest green. A commit needs Remon's "akkoord diff" on that step's diff.
- **No push.** One heavy job at a time.
- **After it:** the work order "io route" builds on this one.

## What it is

The queues whose two ends are both not real-time grow instead of waiting: the io inbox (its two queues) and the io outbox. Such a queue carries its consumer's wake, so a post wakes the consumer without a call of its own.

- **A growing form of the queue:** moodycamel's `ReaderWriterQueue`, the family of the fixed queue in use now, as a second form of `TThreadQueue` (the decision below). Its post never waits; it allocates when the queue is full. Only for queues whose producer is not the audio thread.
- **The wake in the queue:** a constructor parameter of the Growing form only (`TThreadWake* consumerWake`, borrowed: one consumer sleeps on one wake for several sources); a successful post signals it. The real-time queues have none, and giving a Fixed queue a wake does not compile.
- **`TIOOutbox` goes:** it has one producer already. The outbox becomes a growing queue of `TIOReply` with the delivery thread's wake.
- **The inbox:** its two queues grow and carry the scheduler's wake; `TIOInbox` stays as the pair until "io route" leaves one producer.
- **The wait cycle of finding 14 goes:** it needs the scheduler waiting on a full outbox while the delivery thread waits on a full inbox queue. With growing queues no post waits.
- **The two real-time queues stay as they are,** fixed and without a wake: GUI to audio, because the GUI's wait on a full queue is the back-pressure that keeps a storm off the audio thread, and the audio thread runs on the driver's clock, not on a wake; audio to delivery thread, because its producer is the audio thread (a growing post allocates), and `post_from_audio_thread()` keeps its one `signal()` per cycle.

## Decided (Remon, 2026-11-21)

1. **One template, the form as a parameter:** `enum class TQueueForm { Fixed, Growing };` and `template <class T, TQueueForm Form = TQueueForm::Fixed> class TThreadQueue`. The tree builds as C++23 (`cxx_std_23`, `CMakeLists.txt:99`), so the members of one form only are constrained with `requires (Form == ...)`; no `static_assert` is needed.
2. **The names follow the form, so the wrong call does not compile:**
   - Fixed (the real-time queues): `try_post()` (real-time safe, false when full), `post_waiting()` (the GUI only), `try_retrieve()` (real-time safe), with `waited_pushes()` and `failed_pushes()`.
   - Growing (the io queues): `post()` (never fails, may allocate, never real-time) and `try_retrieve()`.
   - `post()` does not exist on Fixed; `try_post()`, `post_waiting()`, `waited_pushes()` and `failed_pushes()` do not exist on Growing. Both forms keep `try_retrieve()`, `size_approx()`, `capacity()` and `high_water()`.
   - The constructor with a wake exists on Growing only (`requires`): what must not be done does not compile.
   - The role (reply, request) is in the member's name, not in the queue's API: `m_replies.post(reply)`.
3. **The real-time marks:** `T_BLOCKING` is Clang's function effect `[[clang::blocking]]` (Clang 20 and later; `support/TRealTime.h`), and `T_REALTIME_SAFE` is `[[clang::nonblocking]]`; the build has `-Wfunction-effects` on (`cmake/CompilerFlags.cmake:46`, a warning, not an error). `post()` is marked `T_BLOCKING`, `post_waiting()` too; `try_post()` and `try_retrieve()` are nonblocking for a trivially copyable T (`T_REALTIME_SAFE_IF`), as now. Real-time code that calls `post()` then gets a compile-time warning from Clang; GCC does not check.

## Steps

0. **The moodycamel headers on upstream master,** commit `87b1df19256d68a9e093ca1540a5ef96b69145e8` of 2026-11-07 (not a release; v1.0.7 of 2025-04-28 lacks the fences of 2026-08-24 around linking a new block, the path a growing queue takes): `readerwriterqueue.h` added, `readerwritercircularbuffer.h` and `atomicops.h` updated with it (the new queue needs the new `atomicops.h`). Licence: simplified BSD, the same as the fixed queue's (Jeff Preshing's semaphore in `atomicops.h`: zlib); `LICENSE.md` and a note of the commit and its date go next to the headers in `support/cameron/`. Our own `#include <cstdio>` in `atomicops.h` goes: it came with the import of 2024-07-12 (759d67ec) without a reason, no upstream version has it, and the headers use no stdio; a file that relied on it through this header shows in the full compile of this step and includes it itself. The staged files are in `/tmp/io-queues-staging/cameron/`. Check: compile everything, Clang ctest (the fixed queue's semaphore and the TSan detection of `atomicops.h` change with it).
1a. **The names of the Fixed form:** `TThreadQueue` gets the form parameter with Fixed alone, `try_push`, `push_waiting` and `try_pop` become `try_post`, `post_waiting` and `try_retrieve`, and every existing caller is renamed (the messenger, `TIOMessages.h`, `TIOScheduler.cpp`, `test_thread_queue`). Mechanical: compile everything.
1b. **The Growing form** in `TThreadQueue.h`, with its own test: order kept, nothing lost, a post into a full queue grows it, `high_water()` follows the fill; the compile checks of the forms' names (the test table). Behaviour: compile everything, Clang ctest.
2. **The wake in the queue:** the constructor parameter; a successful post signals it. Test: a consumer that sleeps on the wake is woken by a post alone.
3. **The io queues on the Growing form:** the inbox's two queues and the outbox, each with its consumer's wake; `TIOOutbox` goes; their producers call `post()` (a growing post neither waits nor fails); the wait-cycle comments in `TIOMessages.h` go. The scheduler and the delivery round read the queues with `try_retrieve()`.
4. **Contracts and measurement:** `log_measurement()` reports a growing queue's high water and its grown size; the contracts of the inbox, the outbox and the queue's two forms say what grows and what waits.

## Behaviour that changes (Remon confirms)

- A storm of io requests or answers grows memory instead of making its producer wait. A grown queue never shrinks; `high_water()` shows it.
- `pop_waiting_for()` goes with its test cases: it is in neither list of names, and only `test_thread_queue` calls it. A removal Remon did not ask for.

## Tests

| Case | Passes when |
| --- | --- |
| Growing queue | in order, nothing lost, beyond the first capacity |
| Wake in the queue | a post alone wakes a consumer that sleeps on the wake |
| No wait on io | a burst of 10000 requests and 10000 answers: no producer waits, all arrive in order (under TSan) |
| The forms' names | `static_assert`s in the normal build: `static_assert(!requires(TThreadQueue<int, TQueueForm::Fixed> q) { q.post(1); });`, the same for `try_post()` and `post_waiting()` on Growing, and for the constructor with a wake on Fixed |
| Finding 14 | the scheduler and the delivery thread both flood each other's queue: neither waits, both drain |
| The real-time queues | unchanged: the messenger's tests pass as they are, also under RTSan |

## Not in it

- The route of the direct requests (work order "io route").
- The sizes of the two real-time queues (research of 2026-11-21: numbers only, no change).
