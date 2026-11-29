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
| `m_assignedFrame` | `TCrossThreadValue<frame_position_t, Rt>` | `rt_` publishes it before the count; `io_` observes it after the count |
| `m_assignment` | `TCrossThreadValue<std::uint64_t, Rt>` (*proposal*: the assignment count) | `rt_` publishes the new count at `rt_assign()` and `rt_free()`; `io_` observes it |
| `m_acknowledged` | `TCrossThreadValue<std::uint64_t, Io>` | `io_` publishes it after `start_at()` and the fill; `rt_` observes it before every read. The handover of the RAB's read segment (contract 5) |
| `m_lateFrames`, `m_missingFrames` | `TCrossThreadValue<std::uint64_t, Rt>` | `rt_` adds after each read; the GUI observes them at a transport stop (Q2) |
| `m_inFailureRun` | `bool` | `rt_` only: for one log line at the start of a run of failures |

**A free assignment** is a count with no frame (`NoFrame`, *proposal*: a `frame_position_t` constant).

**Calls, by role** (each with `T_ASSERT_THREAD_ROLE` in Debug):

- **gui:**
  - **`TPlaybackStream(TStreamDescription)`:** no memory, no reader.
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
| `m_writer` | `std::unique_ptr<TAudioWriter>` | `io_` opens it (Q4: disk access through io), a failed open answered through the reply route; closes it at the end |
| `m_rab` | `std::unique_ptr<TRandomAccessBuffer>` (32 ahead, 0 behind) | `io_` makes it before the first fill; `rt_` fills it; `io_` reads it |
| `m_filling` | `std::optional<segment_position_t>` | `rt_` only: the segment the filler holds across cycles |
| `m_droppedFrames` | `TCrossThreadValue<std::uint64_t, Rt>` | `rt_` adds at a drop; `TRecordingSession` observes it at the end of a take (Q2) |
| `m_inFailureRun` | `bool` | `rt_` only: one log line at the start of a run of drops |
| `m_finished` | `TCrossThreadValue<bool, Io>` | `io_` publishes it when the file is closed; the GUI observes it through the end set's reply |

**Calls, by role:**

- **gui:**
  - **`TRecordStream(TStreamDescription, TAudioEncodeSettings)`;**
  - **`gui_dropped_frames()`.**
- **rt:**
  - **`rt_write(channels, frameCount)`, the filler:**
    - per cycle `next_segment_to_fill()`, `begin_fill(segment, offset)`, `fill_samples()`, then `end_fill()` at a segment's end;
    - with no slot: `skip_to()`, the drop counted, and one log line at the start of a run.
  - **`rt_can_fill()`:** the freewheel question; `next_segment_to_fill()` has the segment of the next frame.
  - **`rt_stop(endFrame)`:** the RAB's `end_at(endFrame)`, one call: the RAB picks by its own state (a fill going on, or none). @pre endFrame equals the stream's write position: the RAB cannot check that the frames up to it were written.
- **io:**
  - **`io_flush(context)`,** the transfer's function: `has_frames()` on the next segment, `read()`, write to the file up to `end_frame()`; at or past the end, close the file and publish finished. Its result carries the reader's `missingFrames`, which must equal the dropped count.

## 4. Freewheel: the interface only (Q5)

- **The questions:** `rt_has_frames()` (playback) and `rt_can_fill()` (record).
- **The wait hook:** a function the stream calls in freewheel when the answer is "not yet" (`TStreamWait`, *proposal*: a function pointer plus context, given at making; nothing in real time).
- **The wait itself is T34's,** before the switch: a wake from io, never a poll. The stream chooses real time against freewheel; the RAB does not.

## 5. The description, `TStreamDescription` (*proposal*)

- **What it holds:** immutable, from the GUI: the source (`AudioSourceId`), the file, the channels, the file's rate, and the source's length in its own frames at the file's rate (Q7).
- **What it does not hold:** no placement, and no timeline time.
- **The RAB's end** in output frames comes from the opened reader, which io passes to `start_at()`.
- **For the record stream** the length is unknown at the start (0), and the end comes at the stop.

## 6. State two threads touch

| state | writes | reads | why it is safe |
|---|---|---|---|
| the assigned frame, then the assignment count | `rt_` (publish, the frame first) | `io_` (observe the count, then the frame) | io seeing a newer count than its frame acknowledges an old count; the audio thread waits; io's next look takes the new one |
| the acknowledged count | `io_` (publish, after `start_at()` and the fill) | `rt_` (observe before every read) | publishes the RAB's state and its pointer (contract 5) |
| the RAB's pointer | `io_` (at enter, before the acknowledge; at leave, after a free count) | `rt_` (after the acknowledge) | safe by cause: a free count is never acknowledged, so the audio thread no longer reads |
| the RAB's own state | the filler and the reader (9b) | | as 9b |
| late, missing, dropped | `rt_` (add) | GUI, `TRecordingSession` (observe at an event) | a counter; read at an event, no polling (Q2) |
| finished | `io_` (publish) | the GUI, through the end set's reply | the existing route |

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
- **Record, the stop:** inside a segment, on an edge, after a drop.
- **Freewheel:** the questions false, then true after io filled (the wait hook called, no wait implemented).
- **The role asserts** fire in Debug for a call on the wrong thread.
- **Two threads under TSan,** for both streams: assigns, frees and re-enters at random.
- **Option b's enter and leave check, headless:**
  - the next-change time per track, compared each cycle, recomputed at the apply of a new schedule;
  - measured at 4000 clips (work order §6).

## 8. Questions this plan does not answer (not decided)

1. **Where `TIOTransferResult` lives before 10b.** The fill and flush functions return it, but 10b designs io's transfer. One option: a small header in ioscheduler made in step 10, used by 10b. Another: step 10 returns its own small result, and 10b adapts it.
2. **One description type or two.** The work order says "the same description", but the record stream also needs encode settings, and its length is unknown at the start. The plan proposes one type, with the settings beside it in the record stream.
3. **The ring to io at `rt_assign()` and `rt_free()`.** Which existing route carries it from the audio thread to io (10b's design question).
4. **Who owns a stream between making and removal** (the step-11 research).
5. **The wait hook's shape** (T34's design decides how the wait works; step 10 only calls the hook).
