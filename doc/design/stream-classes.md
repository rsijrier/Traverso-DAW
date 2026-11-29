# Step 10: the playback and record stream classes (plan, for Remon's OK)

**What this plan is for:** the plan of step 10 in `doc/work-orders/rebuild-phase-b-revised.md`. Nothing is built.

**Its sources:**
- the work order's step 10 and §8;
- the decision rows of 2026-11-28 (the step-10 answers Q2 to Q8, the naming, `TIOTransfer`);
- `doc/design/cross-thread-values.md` (step 9f: `TThreadRole`, `TCrossThreadValue`).

**Names marked *proposal*** are the agent's, chosen by intent. They wait for Remon's OK, because the rule is names in the plan, before building.

## 1. What the two classes are

- **Forced compositions** of the domains: a description, an audiofileio reader or writer, and a RAB (`src/rtmemory`).
  - no common base class;
  - no logic of any domain inside them.
- **They live in core** (Q6/Q8: io reaches them by a function pointer plus context, so io links nothing new).
- **Headless, tested, no users yet.** The switch (step 11) gives them their users; io's new stream half (10b) holds their transfers.

## 2. The playback stream, `TPlaybackStream` (*proposal*)

**Members, by role:**

| member | type | role: who writes, who reads |
|---|---|---|
| `m_description` | `const TStreamDescription` (*proposal*) | written at making (`gui_`), read by every role |
| `m_reader` | `std::unique_ptr<TAudioReader>` | `io_`: opened at enter, closed at leave |
| `m_rab` | `std::unique_ptr<TRandomAccessBuffer>` | `io_` makes it at enter (`make()`, 20 ahead, 12 behind) and destroys it at leave; `rt_` reads it after the acknowledge. A plain member, ordered by the acknowledge |
| `m_assignedFrame` | `TCrossThreadValue<frame_position_t, RT>` | `rt_` publishes it before the count; `io_` observes it after the count |
| `m_assignment` | `TCrossThreadValue<std::uint64_t, RT>` (*proposal*: the assignment count) | `rt_` publishes the new count at `rt_assign()` and `rt_free()`; `io_` observes it |
| `m_acknowledged` | `TCrossThreadValue<std::uint64_t, IO>` | `io_` publishes it after `start_at()` and the fill; `rt_` observes it before every read. The handover of the RAB's read segment (contract 5) |
| `m_lateFrames`, `m_missingFrames` | `TCrossThreadValue<std::uint64_t, RT>` | `rt_` adds after each read; the GUI observes them at a transport stop (Q2) |
| `m_inFailureRun` | `bool` | `rt_` only: for one log line at the start of a run of failures |

**A free assignment** is a count with no frame (`NoFrame`, *proposal*: a `frame_position_t` constant).

**Calls, by role** (each with `T_ASSERT_THREAD_ROLE` in Debug):

- **gui:**
  - **`TPlaybackStream(TStreamDescription, source length)`:** no memory, no reader.
  - **`~TPlaybackStream()`:** @pre no RAB, no open reader (asserts; §5).
  - **`gui_late_frames()`, `gui_missing_frames()`:** the counters, observed at a transport stop. The GUI keeps the last values it saw and reports the difference, so no counter is reset across threads.
- **rt:**
  - **`rt_assign(frame)`, `rt_free()`:** the frame first, then the count, and the ring to io through the existing route (option b: step 10 builds the enter and leave check headless).
  - **`rt_read(frame, frameCount, destination)`:**
    - not acknowledged: zeros, counted as late;
    - otherwise the RAB's `read()`: its late and missing frames added, and its NeedsStart zeros counted as missing (the RAB leaves them to the stream);
    - NeedsStart: `rt_assign(frame)` again;
    - a run of failures (late or missing) starts: one `TLOG_RT_W`.
  - **`rt_has_frames(frame, frameCount)`:** the freewheel question; the RAB's `has_frames()` after the acknowledge, false before it.
- **io:**
  - **`io_fill(context)`,** the transfer's function (Q6/Q8: a function pointer plus context):
    - a new count: open the reader if needed; make the RAB from the pool if needed (`make()`, a failure answered through the reply route); `start_at(frame, the reader's output frames)`; fill; acknowledge;
    - a free count: destroy the RAB, close the reader;
    - otherwise fill on: `next_segment_to_fill()`, read, then `end_fill()`, or `cancel_fill()` on a read error (which then reads as missing).

## 3. The record stream, `TRecordStream` (*proposal*)

**Members, by role:**

| member | type | role: who writes, who reads |
|---|---|---|
| `m_description` | `const TStreamDescription` | written at making, read by every role |
| `m_writer` | `std::unique_ptr<TAudioWriter>` | `io_` opens it at the add (Q4: disk access through io); a failed open refuses that track only (Q2 A), through the add's reply; `io_` closes it in `io_stop()` |
| `m_rab` | `std::unique_ptr<TRandomAccessBuffer>` (32 ahead, 0 behind) | `io_` makes it at the add, before the add's reply; `rt_` fills it after the attach; `io_` reads it; `io_` gives it back to the pool in `io_stop()` (not the GUI when it deletes the take) |
| `m_filling` | `std::optional<segment_position_t>` | `rt_` only: the segment the filler holds across cycles |
| the write position | one counter: `TAudioRecorder::m_captured` already is it (`TCrossThreadValue<qint64, RT>`), no second one | see its block below |
| `m_droppedFrames` | `TCrossThreadValue<std::uint64_t, RT>` | `rt_` adds at a drop; `TRecordingSession` observes it at the end of a take (Q2) |
| `m_inFailureRun` | `bool` | `rt_` only: one log line at the start of a run of drops |

**Where the counters live:** in the stream, not in the RAB. The RAB keeps no counter: `read()` returns each call's late and missing frames.
- `m_droppedFrames`: `rt_write()` adds at a drop.
- the missing count (`TCrossThreadValue<std::uint64_t, IO>`, *proposal*): `io_flush()` adds each `read()`'s missing frames.
- `io_stop()` gives the RAB back to the pool; `finish_take()` reads the stream's counters after io's reply, so nothing it reads goes with the RAB.

**The write position has no permit:** its writer is the audio thread for its whole life (`TCrossThreadValue<qint64, RT>`), so nothing is handed over; io only reads it, after the stop's forward. A stray `rt_write()` after the stop is caught by the RAB's filler permit, which `end_at()` takes back (the Debug test of a3): every `rt_write()` calls the RAB's filler functions, which assert the permit.

**The write position's block** (Remon, 2026-11-29):
```
/// Who writes: the audio thread, each cycle, while the stream is attached
///   to its track; from the cycle that applies the stop it writes no more.
/// Guarantees: it counts every frame given to the RAB, the dropped ones too.
/// Who reads: io in io_stop(); the GUI for the live length.
/// Guarantees: io reads the last position: it reads after the stop's
///   forward, which comes after the cycle that applied the stop.
/// Ordered by the stop's applied route: written before the cycle that
///   applies the stop, read after the forward.
```

**The RAB's `m_fillFrom`, now read by io too,** gets its block in step 10's RAB diff:
```
/// Who writes: the filler, in begin_fill().
/// Who reads: the filler itself; io in end_at() at the stop.
/// Guarantees: io reads the value of the last begin_fill().
/// Ordered by the stop's applied route.
```

**Calls, by role:**

- **gui:**
  - **`TRecordStream(TStreamDescription, TAudioEncodeSettings)`;**
  - **`~TRecordStream()`:** @pre no RAB, no open file: before `io_open()` or after `io_stop()`'s reply (asserts; §5);
  - **`gui_dropped_frames()`.**
- **io:**
  - **`io_open(context)`** (*proposal*), the add function, on a worker: open the writer, make the RAB from the pool; then io's reply to the add (`after_io()`). A failed open or a pool without memory refuses that track only (Remon, Q2 A; see §3.1, the refusal).
  - **`io_flush(context)`,** the transfer's function, on a worker: `has_frames()` on the next segment, `read()`, write to the file; each `read()`'s missing frames are added to the stream's missing count. After a write failure it goes on emptying the RAB, so the dropped count stays equal to the missing count.
  - **`io_stop(context)`,** a function of its own (no flag inside `io_flush()`), the stream's next transfer on a worker, after a running flush reported:
    - read the write position (`observe()`), then `end_at(write position)`: the owner's call, which takes the filler's permit back itself and ends the half segment outside real time. The order of the two does not matter: the stop's forward orders both after the audio thread's last cycle;
    - write the rest up to `end_frame()`, close the file;
    - give the RAB back to the pool;
    - assert that the dropped count equals the missing count;
    - the reply names the stream (`decisions.md`, 2026-11-21, `:654`); the session reads the written frames and the failure itself.
- **rt:**
  - **`rt_write(channels, frameCount)`, the filler:**
    - per cycle `next_segment_to_fill()`, `begin_fill(segment, offset)`, `fill_samples()`, then `end_fill()` at a segment's end;
    - with no slot: `skip_to()`, the drop counted, and one log line at the start of a run.
  - **`rt_can_fill()`:** the freewheel question; `next_segment_to_fill()` has the segment of the next frame.
  - **No `rt_stop()`:** the audio thread does nothing stop-specific.

**The domains in the flows below,** one label per line:
- **session:** `TRecordingSession` (core), on the GUI thread;
- **io:** the scheduler (ioscheduler): it schedules a stream's functions on a worker and replies; its route half, as today;
- **stream:** `TRecordStream` (core): what its functions do; the role in brackets is the thread they run on (`io_` and `rt_` name the role, not io's domain);
- **audio:** the device and the messenger (audioruntime): a cycle, the apply of a real-time transaction, the return "applied";
- **track:** the track's call graph (core), which calls the attached recorder's `rt_write()` each cycle.

io reaches the stream's functions by a function pointer plus context and links nothing new.

### 3.1 The start: one transaction (Remon, 2026-11-29)

```
session 1. Adds the writers to io, as one io transaction.
io      2. Runs each stream's io_open() on a worker.
stream     io_open() (role io): opens its file and makes its RAB
           from the pool. A failed open or a pool without memory: that
           track is refused (Q2 A); the others go on.
io      3. Replies (after_io()).

           Stop between 1 and 3 (Remon, 1 A):
session    Remembers the stop. Nothing is attached yet, so there is no
           take to end. At the reply it attaches nothing and removes the
           writers, over the same route, after the reply. No take, no
           empty file.

session 4. Only at that reply: one real-time transaction that attaches
           all recorders to their tracks. Every RAB exists.
audio   5. Applies it at the start of a cycle.
track      From that cycle on it calls rt_write(): that cycle is every
           take's first frame.
stream     rt_write() (role rt): the write position starts there, at 0.
```

**The latency:** the first L frames are dropped once, at the start, by the stream's `io_flush()` (role io): it reads from frame 0 and discards L (a read that starts at L would raise the read segment past the filler).

**The peaks, later (Remon, 2026-11-29; not built in step 10):** the record stream will later feed the peaks of the file it writes: `io_flush()` hands them the same frames as the file, after the drop of the first L frames. The design leaves room for it: the drop of L lives in `io_flush()`, before the frames go anywhere, so the file and the peaks get the same frames from one place and nothing downstream knows L. The peaks belong to the file's peak domain, not to the stream (the work order's research question before the switch). The take's length is what the stream really wrote; nothing later corrects for latency. The GUI's live length (`TAudioRecorder::captured_length()`) is the one other place that knows L.

**A refusal is per track** (Remon, Q2 A, for a failed open and for a pool without memory): at io's reply the session removes the failed writer, after the reply, and gives the user today's notice for that track (`tell_failure()`); the other recorders are attached in one transaction. The removal (the stream's, role io) closes its file, gives its RAB back if it has one, and deletes its empty file. The same route as a stop between 1 and 3.

**A stop between 4 and 5:** the attach and the detach can be applied in the same cycle, which gives a take of 0 frames. Today's rule applies (Remon, Q1 A), as for a stop within the latency: the take stays in its track with length 0, in the undo step, and a load skips it. It is normal use, not an assert.

**How the audio thread learns the RAB exists:** it does not look. The stream's io_open() writes the RAB's pointer before io's reply, and `rt_write()` reads it only after the attach is applied: the reply, the session and the transaction order it.

**Why:** adding a writer directly but ending it as a forward broke "the same route for operations on the same object" (`doc/design/principles.md`): an end could come before its add, and the take would hang. Attaching after the reply means an end never comes before its add, every take starts in the same cycle, and the start and the stop are symmetric. io's route half stays as it is.

### 3.2 While recording

```
track   Each cycle: calls rt_write() of each attached recorder.
stream  rt_write() (role rt): fills the RAB and raises the write
        position. With no free slot: skip_to(), the drop counted, one
        log line at the start of a run.
io      Schedules the stream's io_flush() on a worker when it has
        segments to write.
stream  io_flush() (role io): reads the RAB and writes the file. After a
        write failure it goes on emptying the RAB, so the dropped count
        stays equal to the missing count (a4).
io      A write failure: the write-failure event to the session.
```

**One gap, two counts:** a drop is counted twice, from two sides: `rt_write()` counts it as dropped (`skip_to()`), and `io_flush()` counts the same frames as missing (`read()`). `finish_take()` reports the dropped count, so one gap is never reported twice. The missing count is the check: `io_stop()` asserts that both are equal, after its last read and before the reply (Remon, 2026-11-29). Their equality follows from the design, so a difference is a bug, not normal use. Checked by reading, every case counts the same frames on both sides:
- a drop inside a take: `skip_to()` on one side, the skipped segments read as missing on the other;
- the resume inside a segment: the zeros before the resume point (`begin_fill()`'s first frame) are missing, and were dropped in the cycles before;
- a stop during a drop: both count up to the end frame, frames past it are counted by neither;
- a drop inside the first L frames: both count it, although io discards those frames;
- a write failure: io goes on reading the RAB (a4), so the missing count goes on too.
The dropped count is read with `observe()` after the stop's forward (the audio thread wrote it last before the stop's cycle).

### 3.3 The stop: one transaction (Q12, variant B; Remon, 2026-11-29)

```
session 1. One real-time transaction: the recorders leave their tracks
           (the existing swap). Behind it one forward after applied to
           io, naming the streams. An end goes only as a forward; a
           direct end_inputs() is an assert (a2).
audio   2. Applies it at the start of a cycle.
track      From that cycle on it calls rt_write() no more. Every take
           ends at the same frame.
audio   3. The messenger returns "applied", and the forward goes to io.
           Also on the Dummy driver: TAudioDevice.cpp:300.
io      4. Schedules the stream's io_stop() on a worker, after a running
           flush (a1).
stream     io_stop(), on that worker (role io):
           a. end_at(write position), the owner's call: it takes the
              filler's permit back and ends the half segment, outside
              real time
           b. writes the rest up to end_frame() and closes the file
           c. asserts dropped == missing, then gives the RAB back to the
              pool (b5)
           A stream without a RAB here is an assert in io_stop(); a take
           of 0 frames is not (today's rule, Q1 A).
io         d. Replies; the reply names the stream (:654).
session 5. finish_take(): reads the frames and the failure at the stream
           itself; the take's length is the frames written to the file,
           with their rate named (d1).
```

### 3.4 A take that ends alone (a write failure)

```
io      The write-failure event goes to the session (3.2).
session end_failed_take(): one real-time transaction with that one take,
        and its forward.
        Then steps 2 to 5 of the stop (3.3), for that one stream.
```

**The end only as a forward (a2), when:** today the application's one end set is already a forward (`TRecordingSession.cpp:149`); only the legacy tests send it directly (`tests/recording/test_audio_recorder.cpp:198`, `:300`, through `TIOScheduler::end_inputs()`), and `~TIOTransaction()` would send an end set directly if one were not forwarded (`TIOTransaction.cpp:35-41`). So the assert in `~TIOTransaction()` (an end set only in `after_applied()`, as the removal) comes in step 11, with the legacy writer and its tests; step 10's record stream is tested headless, without io's end set.

**Why it is safe:** io acts only after "applied", and "applied" comes only after the audio thread let go: the order comes from the cause. The stream's `io_stop()` runs after a running flush, so no two io threads act on the stream at once (both have the role IO, so the permit's Debug check would not see it).

**The rules for step 10 (from Fable's check, Remon 2026-11-29):**
- the stop is the stream's own transfer, `io_stop()`, which io schedules on a worker after a running flush;
- an end goes only as a forward, asserted;
- a Debug test: `rt_write()` after the stop's forward hits the permit's assert;
- the stream's `io_flush()` keeps emptying the RAB after a write failure;
- the stream gives the RAB back in `io_stop()`, not the session when it deletes the take;
- the take's length names its rate (today the final length comes from the opened file, at the file's rate);
- a stream without a RAB at the stop is an assert, not a second path; a take of 0 frames is normal use (today's rule);
- a failing driver needs no design of its own: the watchdog switches to the Dummy driver, which applies transactions (`TAudioDevice.cpp:978-1001`, `:300`).

### 3.5 What B simplifies in the RAB (its own diff in step 10, Remon 2A)

- `end_at()` becomes the owner's call that takes the filler's permit back itself, as `start_at()` does.
- `m_endFrame` gets the owner as its only writer: a `TCrossThreadValue<frame_position_t, IO>`; the playback end is fixed at `start_at()`, the record end is written and read by io alone.
- The end riding on the segment number goes, and with it `TSegmentSlots::segment_number_of()`; the end riding on the progress goes; `read()` reads the end once; `end_segment_after_progress()` goes.
- The class comment's passage on the end gets shorter.
- `test_stop_race` (an end stored while a reader reads) gives way to the Debug test above; the stop tests (inside a segment, on its edge, after a drop) stay.

## 4. Freewheel: the interface only (Q5)

- **The questions:** `rt_has_frames()` (playback) and `rt_can_fill()` (record).
- **The wait hook:** a function the stream calls in freewheel when the answer is "not yet" (`TStreamWait`, *proposal*: a function pointer plus context, given at making; nothing in real time).
- **The wait itself is T34's,** before the switch: a wake from io, never a poll. The stream chooses real time against freewheel; the RAB does not.

## 5. The description, `TStreamDescription` (*proposal*; Remon, Q2, 2026-11-29)

- **One shared description without a length:** immutable, from the GUI: the source (`AudioSourceId`), the file, the channels, the file's rate. A plain struct.
- **Beside it, per stream (composition, no base class):**
  - the playback stream keeps the source's length, in its own frames at the file's rate (Q7);
  - the record stream keeps its encode settings (`TAudioEncodeSettings`); its length is not known at the start, and it has no length field, so no field has two meanings.
- **What neither holds:** no placement, and no timeline time.
- **The RAB's end** in output frames comes from the opened reader, which io passes to `start_at()`; for the record stream the end comes at the stop.

**The transfer's result (Remon, Q1):** step 10's fill, flush and stop functions return a small result type of their own (*proposal* `TStreamTransferResult`), in core but depending on nothing in core: a plain struct, so that 10b can move it to io's side without changing it. io owns the contract it calls.

**The destructor (Remon, Q4):** a stream is destroyed only while it holds no RAB and no open file: before `io_open()`, or after `io_stop()`'s reply (playback: after the free's transfer). Both are asserts in the destructor, so the precondition does not depend on who owns the stream. Which thread destroys it, the owner's, is an open point in the header, for the step-11 research.

## 6. State two threads touch

| state | writes | reads | why it is safe |
|---|---|---|---|
| the assigned frame, then the assignment count | `rt_` (publish, the frame first) | `io_` (observe the count, then the frame) | io seeing a newer count than its frame acknowledges an old count; the audio thread waits; io's next look takes the new one |
| the acknowledged count | `io_` (publish, after `start_at()` and the fill) | `rt_` (observe before every read) | publishes the RAB's state and its pointer (contract 5) |
| the RAB's pointer | `io_` (at enter, before the acknowledge; at leave, after a free count) | `rt_` (after the acknowledge) | safe by cause: a free count is never acknowledged, so the audio thread no longer reads |
| the RAB's own state | the filler and the reader (9b) | | as 9b |
| late, missing, dropped | `rt_` (add) | GUI, `TRecordingSession` (observe at an event) | a counter; read at an event, no polling (Q2) |
| the record stream's RAB pointer | `io_` at the add, before the add's reply | `rt_` after the attach is applied | the reply, the GUI and the attach transaction order it (§3.1) |
| the write position (`m_captured`) | `rt_` each cycle while attached | `io_` in `io_stop()`; the GUI for the live length | the stop's applied route (§3.3) |
| the RAB's `m_fillFrom` | the filler (`rt_` for record) | `io_` in `end_at()` at the stop | the stop's applied route (§3.3) |
| the end of a record stream | `io_` only (`end_at()` at the stop) | `io_` (the flush, the stop) | one io sequence: the stop runs after a running flush |

## 7. Tests (headless, generated WAV files, TSan)

- **Playback:**
  - assign, then io's fill, then read: complete, its own samples;
  - before the acknowledge: zeros counted as late;
  - free: the RAB and the reader are gone, the pool's buffers back, no read after;
  - a re-enter waits for its acknowledge.
- **The missingFrames report (Remon's condition):** a read error (a truncated file) gives `cancel_fill()`, read as missing, counted, and reported at the transport stop. The test fails when the count does not reach the report.
- **Record, the drop with sync:**
  - io stalls longer than 32 segments, then catches up;
  - the file has the take's full length, its own samples, zeros exactly at the drops;
  - the dropped count equals the reader's missing count;
  - both reported at the end of the take.
- **Record, the stop:** inside a segment, on an edge, after a drop; io ends the RAB in `io_stop()` after the forward, at the write position.
- **Record, the start:** the attach only after the add's reply, every take's first frame the same cycle; a stop before the reply leaves no take and no file.
- **Record, after the stop:** in Debug an `rt_write()` after the stop's forward hits the permit's assert.
- **Record, a write failure:** the take ends alone; io went on emptying the RAB, so the dropped count equals the missing count.
- **The RAB, headless:** `end_at(0)` on a fresh RAB (an end before any fill: the progress at 0, `has_frames()` false, `end_frame()` 0).
- **Freewheel:** the questions false, then true after io filled (the wait hook called, no wait implemented).
- **The role asserts** fire in Debug for a call on the wrong thread.
- **Two threads under TSan,** for both streams: assigns, frees and re-enters at random.
- **Option b's enter and leave check, headless:**
  - the next-change time per track, compared each cycle, recomputed at the apply of a new schedule;
  - measured at 4000 clips (work order §6).

## 7b. The test loop: step 10 runs its transfers without io (Remon, 2026-11-29)

**What it is for:** step 10 uses nothing of `TIOScheduler`, in code or in tests. Its headless tests run the stream's transfers directly, with a small loop that runs them in order. What the loop needs to run them correctly is the input for 10b's state table: io is then designed against tested transfers, not against a guessed interface.

**The order of the work:** step 10 first, then io's new stream half (10b). io's states come from the stream's transfers (`io_open()`, the recurring transfer, `io_stop()`) and from how a playback stream seeks; step 10 settles both.

**What the loop tracks, per stream** (a first list; step 10 completes it from the tests):
- **record:**
  - states: added; opening (`io_open()` runs); open (the RAB exists, the attach may come); refused; recording, nothing due; flushing (`io_flush()` runs); stop requested while a flush runs; stopping (`io_stop()` runs); done (replied);
  - events: added; `io_open()` done (open or refused); segments to write (the audio thread filled one: a wake reason); `io_flush()` done (with a write failure or not); the stop's forward; `io_stop()` done; a removal (a refused stream, a stop before the add's reply).
- **playback:**
  - states: no RAB (free); starting (a new assignment count: open the reader, make the RAB, `start_at()`, fill, acknowledge); filled ahead, nothing due; refilling (`io_fill()` runs); outdated (a new count came while a fill runs: the next fill takes it); freeing (a free count: the RAB and the reader go); a removal while a transfer runs (its own state, never taken for ready: T207);
  - events: a new assignment count (the audio thread rings it); room ahead (the reader raised its read segment: a wake reason); `io_fill()` done (a read failure gives `cancel_fill()`, read as missing); a free count; a removal.
- **the order between them:** at most one transfer per stream at a time; a stop or a free waits for the running transfer; a removal never overtakes the add's reply.

## 8. Questions this plan does not answer (not decided)

**Settled by Remon (2026-11-29):**
1. **The transfer's result:** a plain struct of step 10, in core, depending on nothing in core (§5); 10b moves it to io's side.
2. **The description:** one shared description without a length, the length beside it in the playback stream, the encode settings in the record stream (§5).
3. **The ring to io at `rt_assign()` and `rt_free()`:** moves to 10b (its route of enter and leave); step 10 tests with its own loop (§7b).
4. **Who owns a stream between making and removal:** moves to the step-11 research; step 10 fixes the destructor's precondition (§5).
5. **The wait hook's shape:** moves to T34; step 10 only calls the hook.

**Open, for Remon before the plan's OK:**
6. **The silence before io's first confirmation:** is it late, or counted apart as "waiting for the start"? See the question of 2026-11-29.
