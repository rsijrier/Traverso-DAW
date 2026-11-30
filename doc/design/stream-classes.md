# Step 10: the playback and record stream classes (plan, approved by Remon on 2026-11-29)

**What this plan is for:** the plan of step 10 in `doc/work-orders/rebuild-phase-b-revised.md`. Nothing is built.

**Its sources:**
- the work order's step 10 and §8;
- the decision rows of 2026-11-28 (the step-10 answers Q2 to Q8, the naming, `TIOTransfer`);
- `doc/design/cross-thread-values.md` (step 9f: `TThreadRole`, `TCrossThreadValue`).

**Names marked *proposal*** are the agent's, chosen by intent. They wait for Remon's OK, because the rule is names in the plan, before building.

## 0. The build order (Remon, 2026-11-29)

The plan is ready; what is still open belongs to 10b and 11. Before the full step, a thin slice, so that the design meets code early.

1. **T178 first:** the death tests green under RTSan, before the new real-time code lands.
2. **The thin slice:** one playback stream, headless, in the test loop (§7b), with only P1 (`rt_jump()`, `io_serve()`'s start, the confirmation) and P3 (`rt_read()`, the refill), plus the counters (waiting, late, missing) and the read assert. Its tests, at least:
   - a jump, then reads until the confirmation (waiting), then reads from the RAB;
   - a jump inside the window: no count and no zeros;
   - a jump back inside the kept segments: whether late frames appear while the window ahead is smaller (to report);
   - an `rt_free()` followed at once by an `rt_jump()`: the newest request wins, and nothing reads a freed RAB;
   - `rt_read()` under RTSan: clean.
3. **The slice's follow-up (Remon, 2026-11-29):**
   - the refill by the stream's fill level (P3), with a test that counts the rings per second of playback (about 2 expected);
   - **the segments before the confirmation (Remon, 2026-11-29, C): 20, the whole window, kept a parameter (`segmentsBeforeConfirm`); io's order by deadline comes in 10b.** The condition the measurement shows: no late frames as long as the storm of starts after a jump (N / workers × the cost of one start) is shorter than what a confirmed stream holds (K × 42.7 ms, about 850 ms at K = 20). With real decoding a start costs the open plus K decodes, so at N = 128 the storm can come close to that limit: 10b's acceptance measurement checks it with a real compressed file (the work order). Measured in the slice (a 30 ms open, a decode that costs almost nothing, 9 workers): late frames from N = 30 at K ≤ 2, N = 64 at K ≤ 4, N = 128 at K ≤ 10; none at K = 20; the waiting is the opens' (N / 9 × 30 ms: 448 ms at 128). It was chosen by a measurement: a jump with N streams (N = 8, 30, 64, 128), the audio thread paced in real time, a simulated open of 30 ms (a compressed file's), io's workers with starts before refills. Per stream the waiting and late frames; from which N late frames appear. The pool's memory reserved before the jump, `RLIMIT_MEMLOCK` reported, and a refused take() counted apart (NoMemory), so that it measures io and not the lock limit. If no value gives zero late frames without a long wait, that is a design finding: stop and tell Remon. A measurement, not a ctest (`tests/streams/measure_playback_jump.cpp`).
4. **A report after the slice:** what held and what did not, before P2, P4, P5 and the record stream are built. If the slice shows that something in the design does not work, that is a design finding: stop and tell Remon.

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
| `m_requestCount`, `m_requestFrames[2]` | `TCrossThreadValue<std::uint64_t, RT>` and two `TCrossThreadValue<frame_position_t, RT>` | `rt_` makes a new request at `rt_enter()`, `rt_jump()` and `rt_free()`: the frame into slot count % 2, then the count, both published; `io_` observes the count, the frame in its slot, and the count again. An unchanged count means the frame is that count's own: the slot is written again only for count + 2, after count + 1 was published. A changed count means a newer request, served at its own ring |
| `m_requestKind` | `enum class TStreamRequest { Enter, Jump }` (*proposal*), plain | `rt_` only: the kind of the current request, for counting the silence before its first confirmation |
| `m_nextReadFrame` | `frame_position_t`, plain, Debug only (*proposal*) | `rt_` only: where the next read must continue; no cross-thread value |
| `m_acknowledged` | `TCrossThreadValue<std::uint64_t, IO>`, `NoCount` before the first | `io_` publishes it at the end of a start: after `start_at()` and the first fill, or after a failed start; `rt_` observes it before every read and jump. The handover of the RAB's read segment (contract 5). A free count is never confirmed |
| `m_startOutcome` | `TCrossThreadValue<StartOutcome, IO>`: Started or Failed | `io_` stores it before `m_acknowledged`'s publish; `rt_` observes it after `m_acknowledged`'s observe: Started, the RAB is there; Failed, the reads are missing until the next request |
| `m_lateFrames`, `m_missingFrames`, `m_waitingFrames` | `TCrossThreadValue<std::uint64_t, RT>` | `rt_` adds after each read; the GUI observes them at a transport stop (Q2). Waiting: the silence before the first confirmation of a jump (expected, not a failure) |
| `m_inFailureRun` | `bool` | `rt_` only: for one log line at the start of a run of failures |

**A free assignment** is a count with no frame (`NoFrame`, *proposal*: a `frame_position_t` constant).

**The stream's frames are output frames** (Remon, 2026-11-29 and 2026-11-30): the stream has an output rate (the record stream an input rate), given by its owner at its making and fixed for the stream (a change of rate resets the graph and its buffers). The stream knows nothing of a project and looks no rate up; its owner gives it the project's rate, the rate between the files and the audio device. Its RAB holds frames at that rate; the reader (audiofileio) translates them to the file's own frames with `TTimeRef`, and solves the rounding of a sample rate conversion itself. Positions reach the stream as time (Remon, 1 A: `rt_jump()`, `rt_enter()` and `rt_read()` take a `TTimeRef`, the read also a frame count), by the one rule of `TClipPlacement::part_in_cycle()`; the stream maps the time onto its RAB's grid. Until that is built, the `rt_` calls take output frames. The source's length is in the file's own frames at its sample rate (`TStreamDescription::fileSampleRate`), so it is not compared with a jump's frame: io asserts the jump's frame against the reader's output length at the start, where that length is known.

**The jump's frame and the reader's output length use the same rounding** (Remon's question, 2026-11-29): the reader's output length is `TTimeRef::frame_at_or_after(length, rate)` (`TAudioReader.cpp:100-101`), rounded up; a track that computes its frame with `TTimeRef::frame_nearest()` for a location inside the file never exceeds it. So the start's assert (`frame <= output_frame_count()`) fires only if the track rounds otherwise: a rule for step 11's track, which turns a jump into `rt_jump()`.

**The request: a count and two frame slots** (Remon, 1 A, 2026-11-29). The count is a 64-bit value that grows by one per request, so it does not wrap in any stream's life, and the frame is a full `frame_position_t`. The audio thread writes request n's frame into slot n % 2, then publishes n. io observes the count, then the frame in its slot, then the count again:
- the same count: the frame is that count's own. The slot is written again only for n + 2, and that write comes after n + 1 was published, so a frame from it would show as a newer count;
- a newer count: io serves nothing in that call. The newer request rang io itself, and io serves it then.

No limit on the request needs a guard: the only limit on a source's length is the reader's 32-bit output length (T218).

**The stream's end is the file's end, not the clip's end** (Remon, 2026-11-29): the RAB's end comes from the opened reader (§5), so io fills the RAB past a clip's end, up to the file's end. A clip's edges are the reader's business, not the stream's: the track reads only its clip's part of each cycle (the RAB research §3.6). That is what lets the stream play on over a split point (§2.1, P6): the frames after the clip's end are already in the RAB.

**Calls, by role** (each with `T_ASSERT_THREAD_ROLE` in Debug):

- **gui:**
  - **`TPlaybackStream(TStreamDescription, source length)`:** no memory, no reader.
  - **`~TPlaybackStream()`:** @pre no RAB, no open reader (asserts; §5).
  - **`late_frames()`, `missing_frames()`, `waiting_frames()`:** the counters, observed at a transport stop. The GUI keeps the last values it saw and reports the difference, so no counter is reset across threads.
- **rt:**
  - **`rt_enter(frame)`, `rt_jump(frame)`, `rt_free()`** (*proposal*): the frame into its slot, then the count, and the ring to io through the existing route (option b: step 10 builds the enter and leave check headless). The kind is named at the call, by the function (no bool parameter), and follows from what triggers the request, not from where its frame lies (Remon, 2026-11-29):
    - **`rt_enter()`:** only the enter check during steady playback (the enter time is the clip's start minus the enter margin, about 4 s);
    - **`rt_jump()`:** every jump of the transport, whatever its source (a play, a seek, a JACK relocation), also for a clip that starts just after the new position. The stream does not know where a jump comes from, only that there is one (§2.1, P1).
    - **A jump inside the RAB's window is served at once, without zeros** (Remon, 2026-11-29; the seek shortcut of a75bec5d, per stream): when the stream is acknowledged and its RAB holds the new frame (`has_frames()`: back within the kept segments, ahead within what is filled), `rt_jump()` sends no new count, but sets `m_nextReadFrame` to the new frame (or the read assert fires); the next read reads from the RAB at the new frame, and io's refill follows the read segment as always. Only a jump outside the window sends a new count (start), and only that one gives waiting zeros. Per stream: a stream that holds its target plays on, whatever the other streams do.
  - **`rt_read(frame, frameCount, destination)`:**
    - Debug: asserts that `frame` is exactly where the stream expects the next read (`m_nextReadFrame`). Every request sets it (`rt_jump()`, `rt_enter()`, and the shortcut inside the window), every read moves it on (Remon, 2026-11-29, B; Fable reached the same). An unannounced jump fires here, at the read where the question is asked wrongly, also a small jump inside the window that NeedsStart never sees, and a first read after a jump at another frame than the jump's;
    - not acknowledged: zeros, counted as waiting after `rt_jump()` (expected), as late after `rt_enter()` (io missed its enter margin: a failure that stays visible);
    - otherwise the RAB's `read()`: its late and missing frames added, and its NeedsStart zeros counted as missing (the RAB leaves them to the stream);
    - NeedsStart: a broken contract, not normal use (see §2.1, P4): an assert in Debug; in Release the zeros count as missing and a new request of the enter kind follows, made by `rt_read()` itself at the frame where the next read starts (the recovery after NeedsStart; not through `rt_enter()`, whose precondition is a free stream);
    - a run of failures (late or missing) starts: one `TLOG_RT_W`.
  - **`rt_has_frames(frame, frameCount)`:** the freewheel question, asked at the frame where the next read starts: false before the acknowledge; true after a failed start (the read gives all it ever will, as the RAB counts a segment that never comes as there); otherwise the RAB's `has_frames()`, which raises the RAB's read segment as the read does.
- **io:**
  - **`io_serve(context)`** (*proposal*), the one entry io calls (Q6/Q8: a function pointer plus context). It serves the newest request, so several quick seeks cost one start; inside it three named steps, chosen by the newest request (Remon, 2026-11-29):
    - **start** (a new count with a frame): open the reader if it is not open, make the RAB from the pool if there is none (`make()`, a failure answered through the reply route); `start_at(frame, the reader's output frames)`; fill; acknowledge. On a jump in a stream that is already open: no new open and no new RAB; the reader is reused (it seeks) and `start_at()` is called on the RAB it has;
    - **refill** (the same count): `next_segment_to_fill()`, read, then `end_fill()`, or `cancel_fill()` on a read error (which then reads as missing);
    - **release** (a free count): destroy the RAB, close the reader.

### 2.1 The playback flows (Remon, 2026-11-29)

The domains are those of §3 (session, io, stream, audio, track), plus **schedule**: the GUI's schedule with each clip's enter and leave moments, which the audio thread reads.

**Two margins, two names** (Remon, 2026-11-29): the **enter margin** (*proposal* `enterMarginFrames`, about 4 s) is how long before a clip's start io gets its request; the **latency drop** (*proposal* `latencyDropFrames`, §3.1) is the recording latency's frames a record stream drops at its start. They are different things and never share a name.

**P1. Play or seek: a jump**

Every jump of the transport, whatever its source (a play, a seek, a JACK relocation), is one event: the stream does not need to know where it comes from, only that there is one. The transport is the one place that reports a jump: today `TSheet::initiate_seek_start()` (`TSheet.cpp:861`) already collects every jump, a JACK relocation included (`TIOGroup.h:57-58`). At the switch that becomes the place that reports the jump, and the track turns it into `rt_jump()` for the clips of the rule below. The transport-location refactor makes that place cleaner later; steps 10 and 11 do not wait for it (Remon, 2026-11-29).

```
schedule   The transport starts at, or jumps to, position p (the existing
           transaction).
audio   1. Applies it at the start of a cycle.
track      rt_jump(frame) for every clip whose enter moment lies before p
           (start < p + the enter margin) and that has not ended: the clip
           under p, and every clip that starts within the enter margin
           after it. The enter check (P2) handles only clips whose enter
           moment lies after p: no gap, and no double request.
stream     rt_jump() (role rt):
           - its RAB holds the new frame: nothing to send; it sets
             m_nextReadFrame to the new frame, and the next read reads
             there at once, no zeros;
           - otherwise: a new request (frame, then count); kind Jump. The
             ring to io (10b's question; step 10's test loop).
io      2. Schedules the stream's io_serve() on a worker (urgent: a seek
           while playing).
stream     io_serve() (role io), start: opens the reader and makes the RAB,
           or, in a stream already open, reuses the reader and calls
           start_at() on its RAB; fills; acknowledges the count.
transport 3. Holds at p (Remon, 2026-11-30, as the old seek did): each
           cycle the audio thread asks every stream that covers p
           rt_has_frames() for the cycle's range; until all say yes the
           transport stays at p and the output is silence. A stream whose
           start failed says yes (its frames are missing anyway). A jump
           inside every stream's RAB window is answered yes in the same
           cycle: a seamless seek, no hold.
track   4. From the first cycle all say yes: rt_read() on every stream,
           all together: every track sounds from the same cycle on.
stream     rt_read() (role rt): read() from the RAB; late and missing from
           read(). A read before the confirmation still gives zeros
           counted as WAITING, but with the hold the track does not read
           then; the counter stays a safety net.
```

**The seek holds the transport** (Remon, 2026-11-30): the user expects that after a seek everything sounds, not some tracks first and others later. The question is the one freewheel asks (T34) and JACK's slow-sync answers: `rt_has_frames()`, one rule for all three. A known jump (a region list, a loop) can be filled ahead later (findings: seamless jumps).

**P2. Steady playback: an enter, with the enter margin**
```
audio   1. Each cycle compares the position with each track's
           next-change time.
track      A clip's enter moment (start − the enter margin):
           rt_enter(frame).
stream     rt_enter() (role rt): a new request (frame, then count); kind
           Enter.
io      2. Schedules io_serve() (normal); start, as in P1.
track   3. At the clip's start: rt_read().
stream     rt_read() (role rt):
           - acknowledged: read() from the RAB (the normal case);
           - not yet acknowledged: zeros, counted as LATE: io missed its
             enter margin, a failure that stays visible.
```

**P3. While playing**
```
track      Each cycle: rt_read().
stream     rt_read() (role rt): read() from the RAB, raises the read
           segment; read() also returns the fill level ahead (the RAB's
           progress minus its read segment, in segments).
           The level drops below the threshold (refillBelow): one ring.
           It rings again only after the level was at or above it
           (hysteresis): one ring per crossing.
io         Schedules io_serve() (normal: a refill).
stream     io_serve() (role io), refill: fills to full and returns the
           fill level. A read error gives cancel_fill(), which reads as
           missing.
io         A partial fill (a limit per serve, or the end of a read,
           moreDue): io puts the stream back in its queue itself. This is
           required: the stream rings only once per crossing, so without
           it the stream runs dry.
```
**Who tells io that a stream needs a refill** (Remon, 2026-11-29): the stream, by its fill level, as legacy's threshold (`needs_disk_work()`) and `Progress::fill` did; legacy's tick every cycle, after which io asks every stream, goes. read() loads the progress anyway, so the level costs nothing more. Nobody polls. In step 10 the test loop puts a stream back while more is due, in 10b io. How the ring reaches io (its route) stays a 10b question (the work order's findings list: "a deadline plus hysteresis"). The number to multiply by is not every clip: only the clips inside the enter margin hold a stream, about one or two per track.

**Measured (the slice, 2026-11-29):** 20 seconds of playback, io serving at every ring: 1.35 rings per second at a threshold of 4 segments, 1.80 at 8 (the default), 2.60 at 12 and 4.65 at 16; no late frame at any of them.
A read error shows up only as missing frames here; the notice to the user stays T10 (read errors are hidden in core).

**P4. NeedsStart: a broken contract**
```
stream     rt_read() (role rt): read() gives NeedsStart. It does so only
           for a frame below the lowest readable segment (behind the kept
           segments, or before the start: TRandomAccessBuffer.cpp:58-61,
           :110). An underrun and a jump forward raise the read segment
           and read as late, not NeedsStart; every jump comes through
           rt_jump(). So NeedsStart means the track failed to report a
           jump.
           - Debug: an assert. It is the second net: rt_read()'s own
             assert (the read continues the previous one, unless a
             request came in between) fires first, also for a small
             unannounced jump inside the window.
           - Release, the safety net: the zeros count as missing, then a
             new request of the enter kind, made by rt_read() itself at
             the frame where the next read starts (the recovery after
             NeedsStart): its silence counts as late.
io         Then as P1, step 2.
```

**P5. Leave: the release**
```
audio      The position passes the clip's leave moment (its end plus the
           kept segments behind).
track      rt_free().
stream     rt_free() (role rt): a count with no frame. It is never
           acknowledged, so from now on the audio thread provably reads no
           more.
io         Schedules io_serve().
stream     io_serve() (role io), release: destroys the RAB, closes the
           reader. Then the stream may go (the destructor's asserts: no
           RAB, no open reader).
```

**P6. The schedule changes during playback (built in step 11)**

An edit under the playhead: a split, a trim, a delete, or the drop of a moved clip while playing. Neither a transport jump (P1) nor the enter check (P2) asks for a clip that is moved to under the playhead, and nothing frees a clip that is deleted while it plays (Remon, 2026-11-29).

**The requirement:** an edit that changes nothing at the current position does not interrupt playback. Two rules meet it, both in the plan:
- in P6, a clip that still covers the position and still maps it to the same source frame gets no request; only its leave moment and the next-change time are recomputed (a split or a trim that leaves the position as it was);
- a `rt_jump()` inside the RAB's window is served at once, without zeros (§2): it covers a small move.

**A move changes the schedule at the drop, not while dragging** (Remon, 2026-11-29): the drag is a preview in the GUI only, and the clip keeps playing at its old place until the drop. The drop is one transaction and one undo step, and P6 applies to it. If the playhead lies inside the moved clip, the source frame at the position changes:
- a shift that stays inside the RAB's window (at 48 kHz about half a second back, 12 segments, and nearly a second ahead, 20 segments) plays on without a gap;
- a larger shift gives a short gap, counted as waiting: correct, because what you hear really jumps.

```
schedule   An edit while playing: a new schedule, through the existing
           real-time transaction (a move: at the drop).
audio   1. Applies it at the start of a cycle.
track      Compares the old schedule with the new one:
           - a clip that still covers the position and maps it to the
             same source frame: no request; its leave moment and the
             next-change time are recomputed;
           - a clip that covers the position with another source frame
             (a moved clip): rt_jump(frame): inside the window at once,
             outside it waiting;
           - a clip that is added and whose enter moment already lies
             before the position: rt_jump(frame). There is no margin, so
             a start counts as waiting;
           - a clip that is added and whose enter moment lies after the
             position: nothing now; the recomputed next-change time lets
             the enter check (P2) find it;
           - a clip that is removed: rt_free().
stream     Nothing new: rt_jump() (P1, §2) and rt_free() (P5).
io      2. As in P1 (start) or P5 (release), or nothing for a jump
           inside the window.
```
The work is the track's, at the apply of the schedule: it belongs to step 11 (the work order's build list), not to step 10.

**The handover of a stream (built in step 11; Remon, 2026-11-29).** A split, its undo and every other edit that makes copies give new entries, so a rule keyed by clip id would open a new stream under the playhead. Instead:
- **Who owns what:** the schedule (GUI) owns the streams; an entry holds one stream or none; the stream knows nothing of entries. A clip does not own its stream (the step-11 research's ownership question, Q4).
- **The stream moves as one:** description, reader and RAB together. The two heavy parts, the RAB (pool memory) and a reader on a compressed file (18–41 ms to open), are never made again at a split, an undo or a trim; only the entry's reference moves, on the GUI thread, at the rebuild of the schedule.
- **The takeover:** at every rebuild of the schedule (also the undo of a split), a new entry that covers the position with the same file and the same source frame takes over the stream of the entry that plays now. Keyed by file and source frame, never by clip id.
- **Transfers before frees:** a removed entry whose stream was taken over gets no `rt_free()`; otherwise a split's original clip would free the very stream its copy just took over.
- **A continuation over a boundary** (a split just before the playhead: the right part reads on exactly where the left part ends, with the same file and the next source frame): open for step 11, Remon's decision then:

| form | consequence |
|---|---|
| a run: the GUI groups the contiguous pieces of one file into one entry that holds the stream | one holder in the structure; the stream never moves during playback; the track has no special case (Remon's preference) |
| a successor: entries stay one clip each, and a successor flag lets the stream move at the boundary during playback | the entry stays simpler; a special case in the track; "one holder" holds only in time |

The flows (the composition `[description | reader | RAB]`; the schedule owns the streams):
```
A1. A split with the playhead in the right part
schedule   E (clip C) holding S goes; L (left copy) and R (right copy)
           come. R covers the position with the same file and source
           frame: R takes over S. L lies behind the playhead: no stream.
           E is gone but S was taken over: no rt_free().
track      The entry under the position holds the same S, same source
           frame: no request.
stream     S reads on: the same reader, the same RAB.
io         Nothing: no open, no RAB.

A2. A split just before the playhead (position 10.0 s, split at 10.2 s)
schedule   L covers the position: L takes over S. R reads on where L
           ends (same file, next source frame): a run or a successor
           (open, above); R gets no stream of its own.
track      At 10.2 s nothing: no rt_free() and no request.
stream     S reads on over the split point: the RAB holds the frames
           past L's end (the stream's end is the file's end, §2).
io         Nothing.

A3. The undo of a split
schedule   L and R go; C' (the original, a new entry) comes and covers
           the position with the same file and source frame: C' takes
           over S. No rt_free().
track      The same S, same source frame: no request. io: nothing.

A4. A trim under the playhead
schedule   The same entry with another leave moment (or in or out
           point): the same S.
track      No request; the leave moment and the next-change time are
           recomputed. io: nothing.
```
Without the continuation, A2 would give R a new stream: a second open of the same file and a second RAB from the pool, to be ready in the 200 ms before the split point, or a gap there counted as waiting.

**A start that fails (Remon, 2026-11-29): no memory, no file, a file unlike its description.** Three layers, so nobody can ignore it:
1. `TSegmentSlots::take_buffers()` and the RAB's `make()` are `[[nodiscard]]` (the pool's `take()` was already).
2. `TStreamTransferResult` is `[[nodiscard]]` as a type: io cannot ignore the result of any transfer, a partial fill included (it puts that stream back in its queue).
3. The audio thread learns it too: io confirms the count with an outcome, started or failed (`m_startOutcome`, stored before the confirmation). After a failed start `rt_read()` gives zeros counted as missing, not as waiting; the next request (a jump, later an enter) tries again. There is no retry loop. The result's outcome is `StartFailed` or `NoMemory` (the pool's refusal, counted apart from io's own failures).

**What the GUI sees at a transport stop:** `waiting_frames()`, `late_frames()`, `missing_frames()`, each as the difference since the last stop. Waiting may be above zero after a play or seek; late above zero means io missed an enter margin.

## 3. The record stream, `TRecordStream` (*proposal*)

**Members, by role:**

| member | type | role: who writes, who reads |
|---|---|---|
| `m_description` | `const TStreamDescription` | written at making, read by every role |
| `m_writer` | `std::unique_ptr<TAudioWriter>` | `io_` opens it at the add (Q4: disk access through io); a failed open refuses that track only (Q2 A), through the add's reply; `io_` closes it in `io_stop()` |
| `m_rab` | `std::unique_ptr<TRandomAccessBuffer>` (32 ahead, 0 behind) | `io_` makes it at the add, before the add's reply; `rt_` fills it after the attach; `io_` reads it; `io_` gives it back to the pool in `io_stop()` (not the GUI when it deletes the take) |
| `m_filling` | `std::optional<segment_position_t>` | `rt_` only: the segment the filler holds across cycles |
| `m_writePosition` | `TCrossThreadValue<frame_position_t, RT>`: the stream owns it (Remon, 2026-11-30); the recorder's `m_captured` goes with the legacy writer at the switch | see its block below |
| `m_droppedFrames` | `TCrossThreadValue<std::uint64_t, RT>` | `rt_` adds at a drop; `TRecordingSession` observes it at the end of a take (Q2) |
| `m_inFailureRun` | `bool` | `rt_` only: one log line at the start of a run of drops |

**Where the counters live:** in the stream, not in the RAB. The RAB keeps no counter: `read()` returns each call's late and missing frames.
- `m_droppedFrames`: `rt_write()` adds at a drop.
- the missing count (`TCrossThreadValue<std::uint64_t, IO>`, *proposal*): `io_flush()` adds each `read()`'s missing frames.
- `io_stop()` gives the RAB back to the pool; `finish_take()` reads the stream's counters after io's reply, so nothing it reads goes with the RAB.

**The write position has no permit:** its writer is the audio thread for its whole life (`TCrossThreadValue<frame_position_t, RT>`), so nothing is handed over; io only reads it, after the stop's forward. A stray `rt_write()` after the stop is caught in Debug: during `io_stop()` by the RAB's filler permit, which `end_at()` takes back (the RAB's own Debug test); after it by the stream's assert, since the RAB is gone.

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
  - **`dropped_frames()`** (any thread, at an event; a counter has no role prefix).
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

**The latency drop:** the recording latency's frames (*proposal* `latencyDropFrames`; not the playback's enter margin, §2.1) are dropped once, at the start, by the stream's `io_flush()` (role io): it reads from frame 0 and discards them (a read that starts after them would raise the read segment past the filler).

**The peaks, later (Remon, 2026-11-29; not built in step 10):** the record stream will later feed the peaks of the file it writes: `io_flush()` hands them the same frames as the file, after the latency drop. The design leaves room for it: the latency drop lives in `io_flush()`, before the frames go anywhere, so the file and the peaks get the same frames from one place and nothing downstream knows the latency. The peaks belong to the file's peak domain, not to the stream (the work order's research question before the switch). The take's length is what the stream really wrote; nothing later corrects for latency. The GUI's live length comes from the stream too (its write position minus the latency drop), so the latency is known in the stream only; `TAudioRecorder::captured_length()` reads it there from the switch on.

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
- a drop inside the latency drop's frames: both count it, although io discards those frames;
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
- a Debug test: `rt_write()` after the stop's forward asserts (during `io_stop()` the RAB's permit, after it the stream's own assert: the RAB is gone);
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
- **The wait is not the stream's** (Remon, 2026-11-30): freewheel blocks until the frames are there, and that wait, with its event, is T34's. The stream gives the questions only, and has no wait hook.
- **The wait itself is T34's,** before the switch: a wake from io, never a poll. Neither the stream nor the RAB chooses real time against freewheel: they answer the question, T34's freewheel decides and waits.

## 5. The description, `TStreamDescription` (*proposal*; Remon, Q2, 2026-11-29)

- **One shared description without a length:** immutable, from the GUI: the source (`AudioSourceId`), the file, the channels, the file's own sample rate (`fileSampleRate`; not the stream's output rate). A plain struct.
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
| the request (a count, its frame in one of two slots) | `rt_` (publish: the frame, then the count) | `io_` (observe: the count, the frame, the count again) | an unchanged count means the frame is its own; a changed one means a newer request, served at its own ring; the audio thread reads the RAB no more until io confirms the new count |
| the confirmation and its outcome | `io_` (the outcome stored, then the count published) | `rt_` (observe the count, then the outcome) | Started: the RAB and its first segments are there; Failed: no RAB, the reads are missing |
| the acknowledged count | `io_` (publish, at the end of a start: after `start_at()` and the fill, or after a failed start) | `rt_` (observe before every read) | publishes the RAB's state and its pointer (contract 5) |
| the RAB's pointer | `io_` (at enter, before the acknowledge; at leave, after a free count) | `rt_` (after the acknowledge) | safe by cause: a free count is never acknowledged, so the audio thread no longer reads |
| the RAB's own state | the filler and the reader (9b) | | as 9b |
| late, missing, dropped | `rt_` (add) | GUI, `TRecordingSession` (observe at an event) | a counter; read at an event, no polling (Q2) |
| the record stream's RAB pointer | `io_` at the add, before the add's reply | `rt_` after the attach is applied | the reply, the GUI and the attach transaction order it (§3.1) |
| the write position (`m_writePosition`) | `rt_` each cycle while attached | `io_` in `io_stop()`; the GUI for the live length | the stop's applied route (§3.3) |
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
- **Record, after the stop:** in Debug an `rt_write()` after the stop's forward asserts (the permit during `io_stop()`, the stream's assert after it).
- **Record, a write failure:** the take ends alone; io went on emptying the RAB, so the dropped count equals the missing count.
- **Playback, an unannounced jump (Debug):** a read that does not continue the previous one, with no `rt_jump()` between, fires `rt_read()`'s assert, also inside the window (a child process).
- **The RAB, headless:** `end_at(0)` on a fresh RAB (an end before any fill: the progress at 0, `has_frames()` true, since segments at or past the end are there as zeros, `end_frame()` 0).
- **Freewheel:** the questions false, then true after io filled; true after a failed start.
- **The role asserts** fire in Debug for a call on the wrong thread.
- **Two threads under TSan,** for both streams: assigns, frees and re-enters at random.
- **Option b's enter and leave check, headless:**
  - the next-change time per track, compared each cycle, recomputed at the apply of a new schedule;
  - measured at 4000 clips (work order §6).

## 7b. The test loop: step 10 runs its transfers without io (Remon, 2026-11-29)

Step 10 uses nothing of `TIOScheduler`, in code or in tests. Its headless tests run the stream's transfers directly, with a small loop that runs them in order. What the loop needs to run them correctly is the input for 10b's state table: io is then designed against tested transfers, not against a guessed interface.

**The order of the work:** step 10 first, then io's new stream half (10b). io's states come from the stream's transfers (`io_open()`, the recurring transfer, `io_stop()`) and from how a playback stream seeks; step 10 settles both.

**What the loop tracks, per stream** (a first list; step 10 completes it from the tests):
- **record:**
  - states: added; opening (`io_open()` runs); open (the RAB exists, the attach may come); refused; recording, nothing due; flushing (`io_flush()` runs); stop requested while a flush runs; stopping (`io_stop()` runs); done (replied);
  - events: added; `io_open()` done (open or refused); segments to write (the audio thread filled one: a wake reason); `io_flush()` done (with a write failure or not); the stop's forward; `io_stop()` done; a removal (a refused stream, a stop before the add's reply).
- **playback:**
  - states: no RAB (free); starting (a new assignment count: open the reader, make the RAB, `start_at()`, fill, acknowledge); filled ahead, nothing due; refilling (`io_serve()` runs its refill); outdated (a new count came while a fill runs: the next fill takes it; a new count while `io_serve()` reads the request returns `Outdated`, and io must answer every ring with a serve that begins after it, so a ring during a serve means one serve more); freeing (a free count: the RAB and the reader go); a removal while a transfer runs (its own state, never taken for ready: T207);
  - events: a new assignment count (the audio thread rings it); room ahead (the reader raised its read segment: a wake reason); `io_serve()` done (a read failure gives `cancel_fill()`, read as missing); a free count; a removal.
- **the order between them:** at most one transfer per stream at a time; a stop or a free waits for the running transfer; a removal never overtakes the add's reply.

## 8. Questions this plan does not answer (not decided)

**Settled by Remon (2026-11-29):**
1. **The transfer's result:** a plain struct of step 10, in core, depending on nothing in core (§5); 10b moves it to io's side.
2. **The description:** one shared description without a length, the length beside it in the playback stream, the encode settings in the record stream (§5).
3. **The ring to io at `rt_assign()` and `rt_free()`:** moves to 10b (its route of enter and leave); step 10 tests with its own loop (§7b).
4. **Who owns a stream between making and removal:** moves to the step-11 research; step 10 fixes the destructor's precondition (§5).
5. **The wait in freewheel:** T34's, not the stream's: no wait hook in the stream (Remon, 2026-11-30).

6. **The silence before io's first confirmation (Remon, B):** counted as waiting after a jump, as late after an enter; the kind follows from the trigger, named at the call (`rt_enter()`, `rt_jump()`).

7. **NeedsStart (Remon, A after the check):** in normal use it does not happen (§2.1, P4): an assert in Debug, and in Release the recovery as a request of the enter kind.
