# Evaluation of the clip-streams and RAB PoCs, and the direction for phase B

This document answers what the two PoCs showed, which foundations they found weakest, and how phase B continues from here. It is the input for a revised phase B work order.

Written 2026-11-28, after Remon's review of both PoCs. The findings are findings, not tasks: Remon places them.

## 1. The PoCs

| PoC | Branch | What it built |
|---|---|---|
| clip streams | `poc/clip-streams-assign` (7a–7d, head 2afdce7d) | A clip that knows no track and holds no reader. A song's pool of streams, assigned to clips near the playhead by the audio thread, with stream keys from the GUI's schedule |
| RAB | `poc/rab` (head 063e9e1c), `poc/rab-followups` (head ad80c071) | A pool stream reads through a random-access buffer: blocks found by arithmetic from their file position, a stamp per block, ownership by position. Follow-ups: one buffer per channel (1A), the legacy reader's queue path removed (8A), a layout step (C7) |

Neither branch is merged. Both stay as reference.

## 2. What they showed

- **A clip without an owner works.** The clip holds its source as a value. The schedule entry carries what the audio thread needs.
- **Memory follows what plays, not what exists.** At 2000 clips the peak memory went from 1.04 GB to 0.36 GB, and the open files from 4031 to 85 (measurement 3, 7c against the stand before).
- **The RAB works, and its read is cheaper than the queue's:**
  - Per cycle against 7d: −4 to −8 % at 64 frames, and −7 to −16 % at 256 frames. The 80-long case is equal. Measured at 1.6 GHz, median of 3 runs (measurement 5).
  - The read path went from 8.3 % of the audio thread (`pool_slot_for` plus `ringbuffer_read`) to about 4.5 %.
  - Ownership by position holds: io never writes a block the audio thread may read. A two-thread stress test under TSan copies no sample of another block.
- **The memory layout of the stream's hot fields is worth little for time:** the 3b and C7 layout steps took away about 160 L1 misses per cycle, but the time per cycle stayed the same. The cost is elsewhere (§3, item 9).
- **Opening a reader is cheap for normal files and not for large compressed ones:** 1–3 ms for songs up to about 5 minutes, 18 ms for a 60-minute M4A and 41 ms for a 60-minute MP3 (measurement 2).

## 3. The weak foundations

Ranked by how much they weigh for the foundation. Each says what is wrong and what showed it.

1. **`TBufferedAudioStream` is a shell that carries what is not its own.**
   - It sits between io and the audio thread and does almost nothing itself.
   - It carries io's domain: seek counts, steps, `StepInfo`, the planner's state, the wake.
   - It copies the source's facts (rate, channels, length) from its reader and passes them on.
   - Shown by: the PoCs' changes to the reader, which kept moving io's logic into the stream.
2. **The stream's assignment on the audio thread is too heavy for what it buys.**
   - The song's pool, the free list, the stream keys (rules 1–3, the run split, the re-publish with `keyStart`), the reconcile and `due()`.
   - It cost 3–6 % of the cycle and most of 7c/7d's complexity.
   - It existed because a stream had to be exchangeable: the queue followed one mapping.
   - Shown by: the profiles of 7d and the RAB, and the review of follow-up 1 (keys per source would need yet more).
3. **The bindings (`TStreamBinding`) solve the wrong problem.** They tie a file to an exchangeable stream after it is made. The real problem is that a stream did not belong to one clip.
4. **The reader and the writer use different buffers** (the RAB, the queue), so their common base says less and less. With `TIOStream` on top there are three layers with overlapping roles.
5. **The legacy reader is still a `TIOStream`** although it never enters io (the waveform, the copy and the converter only read their file).
6. **The RAB's code is hard to read.** How it works does not follow from the code; the comments carry the rules.
7. **The transport location after a seek:** the first rolling cycle starts at the published position, which is still the old one. All misses in measurement 5 came from it (31–32 per 80-clip run).
   - Confirmed: with the sheet setting the cycle's start from its own location, 0 misses in 3 runs of 65 seeks.
   - It belongs to T134 (`transport-state.md` §2.1–2.2) and the queued locate on `audio-recorder-queue`, not to this work.
8. **Freewheel and the export (T34):** a late block can wait until the watchdog, because no one asks io for the next refill. T34 holds Remon's design.
9. **The audio thread's memory paths per cycle:** about 54 % of the audio thread's clocks are waits on first-touch loads, measured on the RAB build (80 clips, 64 frames). About 45 points of that are:
   - the publish mechanism: owner → `RtSide` → snapshot → buffer, about 25 hops per track per cycle;
   - GUI objects read on the real-time path: the fader's curve chain (up to 17.7 %), the fades, `ProcessView` next to the schedule entry (8.9 %).
   - The code is the same on `rebuild/phase-b`, 7d and the RAB. Candidates C1–C6 are Remon's.
10. **Smaller ones:**
    - a read error becomes zeros and a log line (T10);
    - a locate during a seek is dropped;
    - the flaky test `stream_assignment` (once under load, output lost);
    - no headless test reaches `TAudioClip::process()` or `TSheet::process()`;
    - a peak file is mapped once per clip instead of once per source (T217).

## 4. The direction

**Domain per layer** (Remon's condition for option b: the domain logic must not go wrong again as in the PoCs):
- **the GUI:** when a clip plays and when it is needed (timeline time);
- **the audio thread:** whether that time has come (compare and ring), with no rules of its own;
- **io:** fill and lend (source time);
- **the stream:** a composition, knowing nothing of io.

Every rule that seems to belong on the audio thread goes to Remon first. Every step's review checks that each field sits on its own layer.

### A stream is a composition

A stream is:
- a description: the source and the placement (when it plays);
- a reader (audiofileio): the file, the decoder and the resampler;
- a RAB, with locked memory for exactly the source's channels;
- the step io calls to fill it.

It adds only the connection between them: io fills the RAB with the reader, and the audio thread reads the RAB. Rate, channels and length are the source's facts, read where they live, not copied through the stream. The writer is the same composition with a FIFO, because recording writes forward (R24).

### Who does what

**1. Edit (GUI).**
- The GUI makes a stream per clip, without memory and without a reader.
- It assigns the stream to the clip in the call graph (the schedule entry carries it), in the edit's real-time transaction.
- The stream goes to io in the io transaction, as a forward of that transaction (`add_stream`, the route of phase B). The clip stays out of io.
- A clip that leaves: out of the schedule, then out of io after applied (phases A and B).

**2. Coming near (the GUI knows when, the audio thread notices, io acts).** Remon, 2026-11-28, option b.
- **The GUI:** when it builds the schedule, it gives each entry the times at which its clip comes within L (start − L) and leaves the window (end plus the keep-behind). These are timeline times, and they are the GUI's.
- **The audio thread:** it compares the position with those times and rings io with the stream's `assign()`, carrying the file position to fill from. That is source time.
- **io:**
  - gives the stream a RAB (memory from the pool) and opens its reader (earlier for large compressed files);
  - fills it and acknowledges;
  - works in source time only (the rule of 2026-11-26) and no longer looks at every stream every round.

**3. Playing (audio thread).**
- Per cycle the audio thread reads the stream of each entry in the window.
- Not acknowledged yet: silence. Otherwise it reads from the RAB.
- It assigns nothing and keeps no state for it.

**4. Leaving (the audio thread rings, io takes).**
- When a stream's leave time is passed, the audio thread rings io with a free assignment: a new count, which is never acknowledged.
- io takes the RAB (memory back to the pool) and closes the reader when it takes that assignment.
- That is safe by cause, as removal after applied: from the free assignment on, the audio thread cannot read the stream, because it reads only at an acknowledged live count. A re-enter is a new count, and the audio thread waits for its acknowledge.
- **A new schedule, the start of play and the end of a seek:** the audio thread rings enter for the entries already inside L whose stream is not assigned ("assigned" is the stream's own state, so no new state per entry).
- **A loop jump** (regions, R26, later): as a seek, or loop-aware by ringing enter before the jump.
- **A dropped locate:** the position does not change, so nothing rings (the locate itself is T134's).

**5. A seek.**
- It goes through io's seek set; the audio thread reads nothing while the song seeks.
- io takes the RABs of the old position and gives RABs to the streams around the target.

**6. A change of rate or buffer size.**
- It is a stop and start of the audio thread, caught at the driver. A driver that changes them inside a running callback is not supported.
- **Stop:** the internal `process()` callback stops.
- **While nothing runs:**
  - the buses resize;
  - the readers get the new rate and resampler;
  - io takes every RAB (their blocks are at the old rate).
- **Start:** a seek at the current position refills.
- The 2B guard in `TSheet` goes. This is how io was first built.

**7. Freewheel and the export.** As T34: not real time, so the audio thread may wait for io.

### The order: the pool, then the RAB, then the rest (Remon, 2026-11-28)

- **The pool first:** it depends on nothing, and everything after it uses it. Its API is designed with the RAB as its first user.
- **Then the RAB, in its final form on the pool:** one reservation per stream, laid out [channel][block][frames], with exactly the source's channels. No allocation per channel and no limit of two.
- **Then the rest:** the stream as a composition, phase B's io route with option b, and the enter and leave times in the GUI's schedule.

### Why the pool

- **Why:** every RAB is allocated, zero-filled and locked when io gives it. At a seek with 100 playing tracks that is 100 at once, 45–90 MB, on the seek's path.
- **What the pool does:** it reserves and locks memory beforehand, in large pieces (hugepages). It hands memory out and takes it back without an allocation or a `mlock()`, with one budget of locked memory for the application (T152).
- **What it solves:** the cost of making locked memory, once and for all.

### What goes

- From the PoCs:
  - the song's pool of streams and its free list;
  - the stream keys and their rules;
  - the bindings;
  - `due()` and the reconcile;
  - resynchronizing by reassigning;
  - forgetting a binding at a resampler change.
- From `TBufferedAudioStream`: io's domain (seek counts, steps, planner state) and the copied source facts.

### What stays

- The RAB: reading by arithmetic, stamps, ownership by position, the acknowledge. It is made per stream with the source's channels.
- Phase B's route: the GUI's truth to the audio thread in a real-time transaction, and to io in an io transaction as its forward; removal after applied.
- io's seek set.

## 5. Open questions for Remon

1. **A reader per clip or per source** (D6). Measurement 2 says an open costs 1–3 ms for normal files. A reader pool only if a measurement shows it pays.
2. **How far ahead io opens a large compressed file's reader** (18–41 ms per open), and whether a seek waits for it.
3. **What a seek waits for before play resumes:** the whole window filled (about 4 ms for 80 streams today), or the first blocks.
4. **How the audio thread notices the enter and leave times without polling:** one stored next-change time per track, compared every cycle (cheap, but it needs the schedule swap's signal: row 803, candidate C4), or stateless searches per cycle (estimated +5–10 % of the audio thread). Measure on the RAB build before the work order fixes the form.
5. **The writer** as the same composition with a FIFO, in the same step or later.

## 6. What to measure in the new phase B

- Making 100 RABs (stereo, 48 kHz) without and with the pool: allocation, zero fill, lock.
- A seek with 100 playing tracks.
- io's round at 2000 streams.
- The play phase against measurement 5's RAB (the read path must not get slower).

## 7. Order for the revised phase B

1. **The memory pool (T152).**
2. **The RAB on the pool:** one reservation per stream, [channel][block][frames], exactly the source's channels.
3. **The stream as a composition:** description, reader, RAB, and io's step. Without io's domain inside it.
4. **Phase B step 4 on that basis:**
   - the io route of `TClipMutationRoute::apply()`;
   - the stream assigned in the call graph;
   - the enter and leave times in the GUI's schedule;
   - the audio thread ringing io with `assign()` (option b);
   - io giving and taking the RAB and the reader.
5. **The rest of phase B's steps** as in its work order, revised where this document changes them.

Separate from this order: T134 (the transport location and the queued locate), T34 (freewheel and the export), and the memory-path candidates C1–C6.
