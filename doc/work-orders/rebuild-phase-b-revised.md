# Work order: rebuild phase B, revised after the clip-streams and RAB PoCs

Status: revised by Remon, 2026-11-28 (the order of section 4). It continues `doc/work-orders/rebuild-phase-b.md` from its step 7a, on `rebuild/phase-b`. The direction and its reasons are in `doc/design/poc-evaluation-streams.md`, and Remon's decisions are in the rows of 2026-11-28 in `doc/decisions.md`.

## 1. Where phase B stands

Done on `rebuild/phase-b`:
- steps 1–5 and 7, up to 7a: the pure decisions, two sides per track, the io route, the use cases, moves;
- the route in its own class (`TClipMutationRoute`).

Done on `phase-b/memory-pool` and `phase-b/rab` (not merged yet):
- step 8, the memory pool (`TLockedMemoryPool`, cedf5f65);
- step 9, the RAB on the pool (`TRandomAccessBuffer`, `TSegmentSlots`, 5f9d1e3b).

Step 6 (takes) waits for T204. What follows replaces the part of the old work order that assumed a reader per clip with a ring of its own.

## 2. The target

- **A stream per clip, made by the GUI and assigned to the clip in the call graph:** the schedule entry carries it. The clip stays out of io, and only the stream goes to io, through the io route.
- **A stream is a composition** of the domains, with no base class and no logic of its own:
  - **a playback stream:** an immutable description (the source, its channels and length; §8), a reader (audiofileio) and a RAB. io fills the RAB and the audio thread reads it. The file position to read belongs to the assignment (`assign()` at enter), not to the description;
  - **a record stream:** the same description, a writer (audiofileio) and a RAB. The audio thread fills it and io reads it to the file.
- **The GUI's schedule knows when:** each entry has its enter time (start − L) and its leave time (end plus the keep-behind).
- **The audio thread notices and rings (option b, decided):** it compares the position with those times and calls the stream's `assign()`, with the file position at enter and a free assignment at leave.
- **io lends in source time:** at enter it gives a RAB from the pool and a reader, fills and acknowledges. At leave it takes them back. That is safe by cause: a free assignment is a count the audio thread never reads at.
- **A seek** goes through io's seek set. **A change of rate or buffer size** is a stop and start of the audio thread, caught at the driver.

## 3. The domain per layer (Remon's condition)

| Layer | Its question | What it holds | What it never holds |
|---|---|---|---|
| GUI | when a clip plays, and when it is needed | the clips, the schedule with enter and leave times | locked memory, io state |
| audio thread | whether the time has come | the schedule (read), the position, the next-change time per track (§7.1) | rules, pools, keys, a timeline-to-file computation beyond the clip's own |
| io | fill and lend | the streams, the readers, the RABs (lent) | timeline time |
| stream | — (a composition) | its description, its reader or writer, its RAB | io's domain (seek counts as scheduling, steps, planner state), copies of the source's facts |

- The next-change time per track (§7.1) is the only state the audio thread keeps itself. What it writes besides is the state of its role in the stream and the RAB (the read segment, the count at `assign()`, the filler's progress and its fill in progress), reached through its role with a thread assert.
- A rule that seems to belong on the audio thread goes to Remon before it is built.
- Every step's review checks that each field sits on its layer.

## 4. Steps

Each step has its own commit. Fable reviews in proportion to the change:
- a design step: a plan check and a diff review;
- a step whose design is settled: a work list and one diff review on intent and correctness;
- a mechanical step: compile only.

### Step 8. The memory pool (T152) — done (cedf5f65), in rtmemory since step 9c

The pool's design is T152. Its review is step 9d.

### Step 9. The RAB on the pool — done (5f9d1e3b)

A buffer of one stream's audio around a read position, built from the contracts in the rows of 2026-11-28: segments of 2048 frames in slots, ownership by position, the outcomes Complete, Late and NeedsStart; 20 segments ahead and 12 behind for playback.

### Step 9b. The RAB for the writer too — done (b01f54c4)

- **What:** the RAB works with the roles reversed (the audio thread fills, io reads), as one class with roles (filler, reader), not a mode flag. Remon's decisions of 2026-11-28 (9b rows):
  - the roles in the docs and the annotations;
  - the filler's progress: a segment below it that is not whole is missing (zeros, counted in `missingFrames`, the read Complete);
  - zeros around a cut, and the valid frames per slot, so that every silent frame is counted;
  - the end set at the stop (`end_last_fill()`, `set_end()`);
  - frames at or past the end are zeros, not counted. io learns the end from `end_frame()` after each read and writes the file only up to it.
- **The requirement and its test:** when io cannot keep up for a while and then catches up, the file has the take's full length, every frame at its own position, and zeros exactly where io could not keep up.

### Step 9c. The library rtmemory — done

- **What:** the pool, the RAB and its storage move out of support to `src/rtmemory` (target `traversortmemory`, tests in `tests/rtmemory`). The class names stay.
- **Kind:** mechanical, its own commit, compile only.

### Step 9d. The pool review

- **Growing ahead on io's request:** `reserve(bytes, count)`, called by io's worker when the GUI sends the need as an io job. One region per lock (T152).
- **Questions for Remon, decided before 9d starts:**
  1. The route by which a failed lock (`RLIMIT_MEMLOCK`) is told to the user (T152, open).
  2. Giving memory back: when free regions go back to the system, and up to which need (T152, open).

### Step 9f. Thread roles and cross-thread values

(9e was the scrubbing plan, set aside: decision row of 2026-11-28.)

- **What (Remon, 2026-11-28):**
  - a thread-local role in support (rt, io, gui), set by each thread at its start, checked in Debug only;
  - `TCrossThreadValue<T, TThreadRole writer>` in support: a value with one writer that other threads observe, with `publish()` (store release), `observe()` (load acquire), `own()` (relaxed load by the writer) and `add()` (relaxed fetch_add, integral `T` only);
  - `publish()`, `own()` and `add()` assert the writer's role in Debug; no exchange in this type;
  - no `memory_order` outside it in new code.
- **Order:**
  1. both APIs shown to Remon with a filled-in example, before building (done: `doc/design/cross-thread-values.md`, approved 2026-11-28);
  2. built with headless tests (the role asserts fire on the wrong thread in Debug);
  3. a small refactor of domain code only: every raw atomic store, load or fetch_add with a memory order in core and waveform moves to `TCrossThreadValue`, behaviour unchanged. First the list of every use with file:line and its meaning; a use that fits none goes to Remon;
  4. its own commit, and Fable reviews the diff on intent (each conversion keeps its ordering).
- **Not in this step:** the building blocks (audioruntime, support, ioscheduler, rtmemory, the RAB). They are converted later, block by block (the findings list, §5).
- **Step 10's classes** use `TCrossThreadValue`.

### Research for step 10. The streams as a forced composition

The question and what to deliver: §8 below (Remon, 2026-11-28). Research only, no code. Every question the design does not answer is written down, not decided.

### Step 10. The playback and record stream classes

- **What:** new playback and record stream classes as a forced composition on the RAB, per the research. They are headless, tested, and have no users yet.
- **The rules from Remon's decisions:**
  - no common base class and no logic of any domain inside them;
  - members reached by role (`io_`, `rt_`, `gui_`), with a debug assert on the thread;
  - io's step per stream as a value;
  - the audio thread keeps no assignment state;
  - real time against freewheel chosen in the stream, which waits at one place (T34);
  - the stream counts and reports `missingFrames`, with a test;
  - the record stream keeps sync at a drop.
- **Option b's enter and leave check, headless:** the audio thread's comparison of the position with the next-change time per track, and the schedule's recomputation of that time at the apply of a new schedule (§7.1), built and tested without users.

### Research for step 11. The switch

How the legacy stream classes are removed in one step, along step 11's build list: their users, what each item of the list changes, and in which order. Research only, as for step 10.

**Findings to take along (Remon, 2026-11-28): a seek whose target the RAB already holds does not reset.**
- **What the RAB allows today:** a jump forward within the segments ahead, or back within the segments behind, reads directly: `has_frames()` is true, so no `start_at()` is needed. Further back needs scrubbing in the RAB (9e) or a new start.
- **The seek path as designed always resets:** io takes the RABs and gives new ones, and the seek waits for the whole window (evaluation §4.5, §7.3 here).
- **The shortcut to add:** if every stream's RAB holds the target, the audio thread only moves its read position. No io seek set, no wait. Otherwise the full seek.
- **To check in the research:**
  - the audio thread asks each stream's `has_frames()` at the target, once per seek. That cost is O(streams);
  - a forward `has_frames()` raises that stream's read segment. If a later stream lacks the target, the full seek follows, and `start_at()` resets the raised ones.
- **What it gives:** snippet scrub (short forward plays at jumping positions) becomes a series of such seeks.
- **Dependencies, not in this work order:**
  - T134: the first rolling cycle after a seek starts at the published, old position;
  - "a locate during a seek is dropped" (evaluation §3 item 10).

### Before the switch

- **Evaluation item 5,** if the research says it is needed: the legacy reader is still a `TIOStream` although it never enters io.
- **The freewheel wait (T34).**
- **A baseline measurement** of the play phase and of a seek, before the switch.

### Step 11. The switch

- **What:** every legacy stream class removed in one step, and the new streams in their place.
- **The build list:**
  1. the clip's source as a value: the clip holds its `AudioSourceId` and no reader; the GUI reads the source's facts in one place (`TResourcesManager`'s `SourceData`); `get_readsource()` goes; the source's record leaves the reader (PoC clip-streams steps 3, 5a and 5b);
  2. the io route: the stream made per clip in the mutation and sent through `TClipMutationRoute` (`add_stream`, a forward of the real-time transaction); a removal out of the schedule, then out of io after applied;
  3. the stream assigned in the call graph: the schedule entry carries it, with its enter and leave times; the enter and leave check of step 10 rings `assign()`;
  4. legacy removed: `TBufferedAudioStream`, its reader and writer, the queue slots, the bindings of the PoCs if any came in.
- **The writer's calls** (`skip_to()`, `set_end()`, `end_last_fill()`, `NoEnd`, `begin_fill()`'s first frame) get their user here (`doc/ahead-of-use.md`, limit: this step's commit).

### The measurement after the switch

Against the baseline before it.

### Then phase B continues

- Steps 6 (takes, after T204), 8 (note 8), 9 (contracts) and 10 (findings) of the old work order, revised where this one changed them.
- The waveform, the copy and the converter as plain file readers, if the switch did not do it.

## 5. Not in this work order

- **T134:** the transport location (the first rolling cycle after a seek starts at the published, old position) and the queued locate on `audio-recorder-queue`.
- **The memory-path candidates C1–C6** of the evaluation.
- **Moving today's `mlock()` users** (`TChannelBuffer`, `RingBufferNPT`) to the pool.

**The end state for cross-thread access (Remon, 2026-11-28), on the findings list:**
- every cross-thread variable goes through `TCrossThreadValue`, or a named form for an exchange or a handover, so cross-thread access is readable and asserted in Debug;
- building blocks are not exempt in principle; they stay outside only where the vocabulary does not cover what they do:
  - the RAB goes under it too: its single-writer fields (progress, end, stamps) with a writer role per instance (the filler is io for playback, the audio thread for record), and the read segment through a named handover form (the owner, then the reader after the acknowledge), to be designed;
  - the queues (`TThreadQueue`, the messenger) stay outside until a named form for a claim (compare-exchange, several producers) exists;
  - moodycamel (`cameron/`) stays outside: third-party code;
- the rule as a check: a build or ctest step that fails when `memory_order_` appears outside an allow-list (`TCrossThreadValue` itself, the queues, the messenger, `cameron/`, until each is converted). The allow-list goes to Remon after 9f.

## 6. Measurements

- **Step 8:** making 100 RABs from the pool against `new` + `mlock()` (done 2026-11-28).
- **Step 10:** the audio thread's enter and leave check, and the schedule's recomputation of the next-change times at apply, at 4000 clips.
- **Before the switch:** a baseline of the play phase and of a seek with 100 playing tracks.
- **After the switch:**
  - the play phase against the baseline and measurement 5's RAB (the read must not be slower);
  - the seek including the opens of the readers (a reader is opened at enter, so a seek opens readers too), also with 50 clips from one 60-minute MP3 (D6);
  - the peak memory and the open files against measurement 3.
- Each with a forecast written first, the clock fixed at 1.6 GHz.

## 7. Remon's answers (2026-11-28)

1. **Noticing the times:** a stored next-change time per track, recomputed at the apply of a new schedule.
2. **A reader per stream (per clip),** opened at enter. io starts 4 s before the clip, and the memory comes from the pool, so only the open and the fill are left in that time. An earlier enter time for a large compressed file, or a reader pool, comes later, and only if a measurement shows the open matters.
3. **A seek waits for the whole window** for now. The 4 ms for 80 streams was measured with readers already open; with a reader opened at enter, a seek also opens readers, so the seek is measured again including the opens (§6). It is revisited if that measurement shows a problem.
4. **The legacy readers stop being `TIOStream`s** at the latest in the switch.
5. **The RAB:** 32 segments, 20 ahead and 12 behind for playback; 32 ahead and none behind for the writer.

## 8. The research question for step 10 (Remon, 2026-11-28)

Start after 9b is committed and rtmemory exists.

**The question:** what do a playback stream and a record stream look like as a forced composition of the domains, on the RAB of 9b, with no common base class and no logic of any domain inside them?

**The design to check against:**
- **Playback stream:**
  - an immutable description from the GUI: source, channels, length; no placement, no timeline time;
  - an audiofileio reader;
  - a RAB: io fills, the audio thread reads.
- **Record stream:**
  - the same description;
  - an audiofileio writer;
  - a RAB: the audio thread fills, io reads to the file; 32 ahead, 0 behind.
- **The stream has no behaviour of its own.** Members are reached by role (`io_` / `rt_` / `gui_`), with a debug assert on the thread.
- **io holds a step per stream (fill or flush) as a value,** not through a base class (today `TIOStream` with virtual `disk_state()`). Seek counts, steps and planner state stay in io.
- **The audio thread keeps no assignment state.**
- **Real time against freewheel is chosen in the stream, not in the RAB.** In freewheel the stream asks `has_frames()` (playback) or `next_segment_to_fill()` (record), and waits at one place, T34.
- **A read with missingFrames > 0 reads as Complete.** So the stream counts missingFrames and reports them: a read error (T10), a writer drop. Silence from a failure never stays silent.
- **The record stream keeps sync at a drop:** zeros where it dropped, the take's full length.

**Deliver:**
1. The members of both classes, their names and roles, and which thread holds which role. Names in the plan, before building.
2. Who owns each stream, who makes it, and who frees it on which thread.
3. Every piece of state two threads touch: who writes it, who reads it, the race it could have.
4. What io's step as a value needs from ioscheduler, and what that breaks there, with file:line.
5. The tests step 10 needs, the missingFrames report and the drop with sync among them.

Stop at every question the design does not answer, and write it down instead of deciding it.
