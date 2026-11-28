# Work order: rebuild phase B, revised after the clip-streams and RAB PoCs

Status: draft for Remon, 2026-11-28. It continues `doc/work-orders/rebuild-phase-b.md` from its step 7a, on `rebuild/phase-b`. The direction and its reasons are in `doc/design/poc-evaluation-streams.md`, and Remon's decisions are in the rows of 2026-11-28 in `doc/decisions.md`.

## 1. Where phase B stands

Done on `rebuild/phase-b`:
- steps 1–5 and 7, up to 7a: the pure decisions, two sides per track, the io route, the use cases, moves;
- the route in its own class (`TClipMutationRoute`).

Step 6 (takes) waits for T204. What follows here replaces the part of the old work order that assumed a reader per clip with a ring of its own.

## 2. The target

- **A stream per clip, made by the GUI and assigned to the clip in the call graph:** the schedule entry carries it. The clip stays out of io, and only the stream goes to io, through the io route.
- **A stream is a composition:** a description (the source, and the file position to read), a reader (audiofileio) and a RAB. io lends the RAB and the reader, and takes them back.
- **The GUI's schedule knows when:** each entry has its enter time (start − L) and its leave time (end plus the keep-behind).
- **The audio thread notices and rings:** it compares the position with those times and calls the stream's `assign()`, with the file position at enter and a free assignment at leave.
- **io lends in source time:** at enter it gives a RAB from the pool and a reader, fills and acknowledges. At leave it takes them back. That is safe by cause: a free assignment is a count the audio thread never reads at.
- **A seek** goes through io's seek set. **A change of rate or buffer size** is a stop and start of the audio thread, caught at the driver.

## 3. The domain per layer (Remon's condition)

| Layer | Its question | What it holds | What it never holds |
|---|---|---|---|
| GUI | when a clip plays, and when it is needed | the clips, the schedule with enter and leave times | locked memory, io state |
| audio thread | whether the time has come | the schedule (read), the position | rules, pools, keys, a timeline-to-file computation beyond the clip's own |
| io | fill and lend | the streams, the readers, the RABs (lent) | timeline time |
| stream | — (a composition) | its description, its reader, its RAB | io's domain (seek counts as scheduling, steps, planner state), copies of the source's facts |

- A rule that seems to belong on the audio thread goes to Remon before it is built.
- Every step's review checks that each field sits on its layer.

## 4. Steps

Each step has its own commit. Fable reviews in proportion to the change:
- a design step: a plan check and a diff review;
- a step whose design is settled: a work list and one diff review on intent and correctness;
- a mechanical step: compile only.

### Step 8. The memory pool (T152), in support

- **Design** (T152, Remon 2026-11-25 and 2026-11-28):
  - a class of fixed-size blocks per size, each with a free list;
  - one mutex for all requests (io's workers, the GUI; never the audio thread);
  - a class grows by chunks of 2 MiB (`madvise(MADV_HUGEPAGE)`), each chunk locked once;
  - past the lock limit a chunk stays unlocked, reported once;
  - owned by `Traverso` as its first member and lent to its users; no singleton.
- **Platform:** `mmap`/`madvise`/`mlock` on Linux, `mlock` without huge pages on macOS, `VirtualAlloc`/`VirtualLock` on Windows, in one small platform part.
- **API, with the RAB as the first user:** a block of a size asked for, given back by its handle. Names are decided in the plan.
- **Tests:**
  - classes and free lists;
  - growth by chunks, no fragmentation;
  - a block handed out twice never;
  - two threads under TSan;
  - a failed lock reported once.
- **Measure:** making 100 RABs (stereo, 48 kHz) from the pool against `new` + `mlock()`.

### Step 9. The RAB on the pool

- **What:** `TRandomAccessBuffer` from `poc/rab-followups`, written again for reading: the rules in the code and its names, not in long comments (Remon: the PoC's version is hard to read).
- **Memory:**
  - one block per channel from the pool, exactly the source's channels, no fixed limit;
  - 32 × 2048 frames (256 KiB) at 44.1/48 kHz, growing with the rate (512 KiB at 96, 1 MiB at 192), so it divides a 2 MiB chunk exactly;
  - 20 blocks ahead and 12 behind: 0.85 s and 0.51 s at 48 kHz (Remon, 2026-11-28; to be adjusted after measuring).
- **Kept from the PoC:** reading by arithmetic, the stamps, ownership by position, the acknowledge, the outcomes of a read (ready, not ready, late, resync), the stress test.
- **Not kept:** the hot-line layout steps, as their own goal (3b and C7 saved misses but no time), and the near-miss tally as a measurement-only feature.

### Step 10. The clip's source as a value (from the clip-streams PoC, steps 3, 5a and 5b)

- **What:**
  - the clip holds its `AudioSourceId` and no reader;
  - the GUI reads the source's facts in one place (`TResourcesManager`'s `SourceData`);
  - `get_readsource()` goes;
  - the source's record leaves the reader: `TResourcesManager`'s `SourceData` no longer holds a reader as the source's record (name, file, state, channels, error; PoC step 5b, `1e1b21c6`).
- **The legacy readers** (the waveform, a copy, the converter) keep reading their file directly. They stop being `TIOStream`s here, or in a step of their own, as Remon decides.
- **Prerequisite of:** step 11, because the stream reads the clip's source.

### Step 11. The stream as a composition

- **What:** a new, small class: a description, a reader, a RAB, and the step io calls.
- **What it does not carry:**
  - io's scheduling state (that is io's);
  - the source's facts (read from the source);
  - bindings;
  - a ring of its own.
- **`TIOStream`:** what io needs of a stream (its step, its fill, its assign/acknowledge) is decided in the plan. A change of `TIOStream`'s public API goes to Remon.
- **The writer** stays as it is in this step (R24); the same composition with a FIFO is a later step.

### Step 12. Phase B step 4 on this basis: the stream in the route and the call graph

- **The GUI:**
  - makes a stream per clip in the mutation;
  - assigns it in the schedule entry;
  - gives each entry its enter and leave times;
  - sends the stream through the io route (`add_stream`, a forward).
- **The audio thread:**
  - compares the position with the entries' times and rings `assign()` at enter and leave;
  - after a schedule swap, at the start of play and at a seek's end, rings enter for the entries inside L whose stream is not assigned.
- **io:** at enter it gives a RAB and a reader, fills and acknowledges. At leave it takes them back.
- **A removal:** out of the schedule, then out of io after applied.
- **How the audio thread notices the times** (Remon, 2026-11-28):
  - one stored next-change time per track, compared each cycle;
  - recomputed when the real-time transaction applies a new schedule on the audio thread (`apply_in_audio_thread()`), so the transaction is the event;
  - no build-number compare per cycle (row 803; this is candidate C4 without a new mechanism);
  - the schedule is searched only when the stored time is passed.
- **Tests:**
  - the route's cases of phase B (fast undo, a split, a removal before the answer);
  - enter and leave against a forward run;
  - a schedule swap inside L;
  - a seek;
  - leaving safe under TSan (a free assignment, then io takes; a re-enter waits for its acknowledge).

### Step 13. The rest of phase B

- Steps 6 (takes, after T204), 8 (note 8), 9 (contracts) and 10 (findings) of the old work order, revised where this one changed them.
- The waveform, the copy and the converter as plain file readers, if not done in step 10.

## 5. Not in this work order

- **T134:** the transport location (the first rolling cycle after a seek starts at the published, old position) and the queued locate on `audio-recorder-queue`.
- **T34:** freewheel and the export, on the Dummy driver. The audio thread may wait for io there; this work must not stand in its way.
- **The memory-path candidates C1–C6** of the evaluation.
- **Moving today's `mlock()` users** (`TChannelBuffer`, `RingBufferNPT`) to the pool.
- **The writer as a composition.**

## 6. Measurements

- **Step 8:** making 100 RABs from the pool against `new` + `mlock()`.
- **Step 12:** before code, the two forms of noticing the times. After it:
  - a seek with 100 playing tracks;
  - the play phase against measurement 5's RAB (the read must not be slower);
  - the peak memory and the open files against measurement 3.
- Each with a forecast written first, the clock fixed at 1.6 GHz.

## 7. Remon's answers (2026-11-28)

1. **Noticing the times:** a stored next-change time per track, recomputed at the apply of a new schedule (step 12).
2. **A reader per stream (per clip),** opened at enter. io starts 4 s before the clip, and the memory comes from the pool, so only the open and the fill are left in that time. An earlier enter time for a large compressed file, or a reader pool, comes later, and only if a measurement shows the open matters.
3. **A seek waits for the whole window** for now (about 4 ms warm for 80 streams). It is revisited if step 12's seek measurement shows a problem.
4. **The legacy readers stop being `TIOStream`s in a step of their own,** right after step 11, once the new stream exists. After step 10 that step is mostly mechanical: the waveform, the copy and the converter use only the file read and the source's facts, which `TAudioReader` gives.
5. **The RAB:** 32 blocks, 20 ahead and 12 behind (step 9).
