# Work order: rebuild phase B, revised after the clip-streams and RAB PoCs

Status: revised by Remon, 2026-11-28 (the order of section 4). It continues `doc/work-orders/rebuild-phase-b.md` from its step 7a, on `rebuild/phase-b`. The direction and its reasons are in `doc/design/poc-evaluation-streams.md`, and Remon's decisions are in the rows of 2026-11-28 in `doc/decisions.md`.

## 1. Where phase B stands

Done on `rebuild/phase-b`:
- steps 1–5 and 7, up to 7a: the pure decisions, two sides per track, the io route, the use cases, moves;
- the route in its own class (`TClipMutationRoute`).

Also done on `rebuild/phase-b`, from `phase-b/memory-pool`, `phase-b/rab` and `phase-b/thread-roles` (merged 2026-11-29, 421854cc):
- step 8, the memory pool (`TLockedMemoryPool`, cedf5f65);
- step 9, the RAB on the pool (`TRandomAccessBuffer`, `TSegmentSlots`, 5f9d1e3b);
- step 9b, the RAB for the writer too (b01f54c4);
- step 9c, the library rtmemory (ccc1bf3b);
- step 9d, the pool review (eb4b3c5e);
- step 9f, thread roles and `TCrossThreadValue` (f9c83b64).

**Branches (Remon, 2026-11-28):**
- `phase-b/memory-pool`, `phase-b/rab` and `phase-b/thread-roles` joined `rebuild/phase-b` after 9d and 9f;
- from here one branch per step (9g, 10, 10b, 11), each off `rebuild/phase-b`.

Step 6 (takes) waits for T204. What follows replaces the part of the old work order that assumed a reader per clip with a ring of its own.

## 2. The target

- **A stream per clip, made by the GUI and assigned to the clip in the call graph:** the schedule entry carries it. The clip stays out of io, and only the stream goes to io, through the io route.
- **A stream is a composition** of the domains, with no base class and no logic of its own:
  - **a playback stream:** an immutable description (the source, its channels and length; §8), a reader (audiofileio) and a RAB. io fills the RAB and the audio thread reads it. The file position to read belongs to the assignment (`assign()` at enter), not to the description;
  - **a record stream:** the same description, a writer (audiofileio) and a RAB. The audio thread fills it and io reads it to the file.
- **The GUI's schedule knows when:** each entry has its enter time (start − the enter margin, about 4 s; not the recording's latency drop) and its leave time (end plus the keep-behind).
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
  - the end set at the stop (`end_at()`, since 2026-11-29; first `end_last_fill()` and `set_end()`);
  - frames at or past the end are zeros, not counted. The writer's io sets the end itself (`end_at()`, the stop) and writes the file only up to it.
- **The requirement and its test:** when io cannot keep up for a while and then catches up, the file has the take's full length, every frame at its own position, and zeros exactly where io could not keep up.

### Step 9c. The library rtmemory — done

- **What:** the pool, the RAB and its storage move out of support to `src/rtmemory` (target `traversortmemory`, tests in `tests/rtmemory`). The class names stay.
- **Kind:** mechanical, its own commit, compile only.

### Step 9d. The pool review — done (eb4b3c5e)

Remon's answers of 2026-11-28 (decision log) settle its design:
- **`reserve(needs)`: one function for growing and shrinking, with the whole picture** (every class's need at once; a class not in it needs nothing; equal sizes add up; the RAB converts its shape to the need, `pool_need()`).
  - io's worker calls it when the GUI sends the need as an io job. It sets the pool's target both ways, in steps of a region (2 MiB).
  - The target is the sum of the regions per size class plus one region of margin.
  - A region is mapped, advised and locked outside the mutex, also by `take()`, and unlocked and unmapped outside it: no system call under the mutex, in any call.
  - It unmaps the free regions above the target, and only free ones.
  - Closing a project sends an empty picture, so after a very large project a small one gives the locked memory back.
- **A failed lock told to the user:**
  - the application gives the pool its report function at its making, a constructor argument (a `std::function`, no Qt in rtmemory);
  - the pool calls it at the moment a lock fails: at the start, after reading `RLIMIT_MEMLOCK`, and after a `reserve()` or `take()` that could not lock;
  - the function runs on the caller's thread, and the application's function hops to the GUI thread.
- **Tests:**
  - grow and shrink by `reserve()`;
  - the margin;
  - no region in use unmapped;
  - a project closed (an empty picture);
  - the report once per `reserve()` with a failure, and from `take()` once until a lock or map succeeds again;
  - two threads.
- **Not in 9d:** making the pool the first member of `Traverso`, and the GUI's computation of the need. Both come with their users (step 11).

### Step 9f. Thread roles and cross-thread values — done (f9c83b64)

(9e was the scrubbing plan, set aside: decision row of 2026-11-28.)

- **What (Remon, 2026-11-28):**
  - a thread-local role in support (rt, io, gui), set by each thread at its start, checked in Debug only;
  - `TCrossThreadValue<T, TThreadRole writer>` in support: a value with one writer that other threads observe, with `publish()` (store release), `observe()` (load acquire), `my_value()` (relaxed load by the writer) and `add()` (relaxed fetch_add, integral `T` only);
  - `publish()`, `my_value()` and `add()` assert the writer's role in Debug; no exchange in this type;
  - no `memory_order` outside it in new code.
- **Order:**
  1. both APIs shown to Remon with a filled-in example, before building (done: `doc/design/cross-thread-values.md`, approved 2026-11-28);
  2. built with headless tests (the role asserts fire on the wrong thread in Debug);
  3. a small refactor of domain code only: every raw atomic store, load or fetch_add with a memory order in core and waveform moves to `TCrossThreadValue`, behaviour unchanged. First the list of every use with file:line and its meaning; a use that fits none goes to Remon;
  4. its own commit, and Fable reviews the diff on intent (each conversion keeps its ordering).
- **Not in this step:** the building blocks (audioruntime, support, ioscheduler, rtmemory, the RAB). They are converted later, block by block (the findings list, §5).
- **Step 10's classes** use `TCrossThreadValue`.

### Step 9g. The RAB without hand-written atomics

- **Why (Remon, 2026-11-29):** step 10 is written right beside the RAB. Code that shows its thread contract (who writes, who reads, what a read or a write guarantees) is what new code copies, so the RAB is converted before step 10, which builds on code with no hand-written atomics.
- **What (Remon, 2026-11-29, directions a and b):**
  - **(a) the writer's role per instance:** given when the value is made, not in the type (the RAB's filler is io for playback and the audio thread for record);
  - **(b) `hand_over_to(role)`:** a value whose writer changes once, at a named moment; after it, only the new role may write.
- **Order:**
  1. **The plan, for Remon's OK:** name, API, guarantees and the Debug assert of (a) and (b). It covers every field whose writer changes:
     - the read segment (the owner in `start_at()`, then the reader after the acknowledge);
     - the fill progress (the owner, then the filler);
     - the end (the owner only: `start_at()`, or once `end_at()`, the writer's stop);
     - the slots in `empty_all()` (the owner, while neither role acts).
     It also confirms that `TSegmentSlots`' `m_filling` needs no exchange: with one filler per instance, `my_value()`, the assert and `publish()` do the same. The one-fill-at-a-time check stays an assert: the role does not catch a second `begin_fill()` on the same thread. The owner's `filling()` becomes an `observe()`.
  2. **Convert `TRandomAccessBuffer` and `TSegmentSlots`** mechanically, each ordering kept; `m_filling` stays in Release (making it Debug-only is a decision of its own).
  3. **The proof, as in 9f:** the Release assembly compared per converted function.
  4. **Fable reviews the diff against 9b's ownership rules** (the RAB's header, `src/rtmemory/TRandomAccessBuffer.h:31-60`): every proof must still hold after the conversion.
- **Beside 9g, research only: the inventory of the other atomics** (Remon, 2026-11-29). Per atomic:
  - file:line;
  - its writer;
  - its operations;
  - the form that fits, or "fits none";
  - kept, or removed (with the step that removes it).
  The queues, the messenger and `cameron/` are listed too, as staying outside.
- **Then step 10.**

### Research for step 10. The streams as a forced composition

The question and what to deliver: §8 below (Remon, 2026-11-28). Research only, no code. Every question the design does not answer is written down, not decided.

### Step 10. The playback and record stream classes

- **What:** new playback and record stream classes as a forced composition on the RAB, per the research. They are headless, tested, and have no users yet.
- **The rules from Remon's decisions:**
  - no common base class and no logic of any domain inside them;
  - members reached by role (`io_`, `rt_`, `gui_`), with a debug assert on the thread: a thread-local role in support, set by each thread at its start, checked in Debug only (built in step 9f: `TThreadRole.h`, `T_ASSERT_THREAD_ROLE`);
  - io reaches a stream's work through a function pointer plus context (as `TProcessCallBack` binds the call graph's steps): the classes give fill (playback: file to RAB) and flush (record: RAB to file), and io links nothing new;
  - the description holds the source's own frames at the file's rate; io passes the RAB's end in output frames at `start_at()`;
  - io opens the record stream's writer and makes its RAB; a failed open comes back through the existing reply route;
  - the audio thread keeps no assignment state;
  - real time against freewheel is not chosen in the stream (Remon, 2026-11-30); step 10 gives the interface only (`rt_has_frames()`, the record stream's can-fill question); the wait, which blocks, is T34's, not the stream's (Remon, 2026-11-30: no wait hook in the stream);
  - counters on the stream (late, missing, dropped), read at an event (the GUI at a transport stop, `TRecordingSession` at the end of a take), plus one real-time log line at the start of a run of failures; with a test;
  - the record stream keeps sync at a drop.
- **Option b's enter and leave check, headless:** the audio thread's comparison of the position with the next-change time per track, and the schedule's recomputation of that time at the apply of a new schedule (§7.1), built and tested without users.

### Step 10b. io's new stream half

- **What:** io's stream half rebuilt as its own entity, headless, no users, tested with step 10's classes (Remon, 2026-11-28).
- **Kept as it is (the route half):** `TIOTransaction`, `after_applied`, the io queues and delivery, replies, workers, idle tasks, thread checks, and their tests.
- **Before 10b (Remon, 2026-11-29):** the atomics of io's route half, which stays (transactions, queues, workers, idle tasks), are converted to `TCrossThreadValue` or a named form, from 9g's inventory, so 10b is written beside code with no hand-written atomics. The atomics of the old stream half get no new forms (decision 1A of 2026-11-29): step 11 removes them, and the inventory marks them "removed in step 11".
- **A design question of 10b (Remon, 2026-11-29):** `TIOGroup::m_recording` and `m_idleLimit` gate the idle tasks, which stay; the inventory could not settle their writer and whether they stay (`doc/design/atomics-inventory.md`).
- **Replaced (in step 11; until then both live):** `TIOStream` and its virtuals, `StreamWork`, `State` and `StepInfo`, the groups' transport (timeline time), the seek count in the stream, the planner's input, "writer = no song", the rate path.
- **The new half:**
  - per stream its transfer as a value, `TIOTransfer`, with `run()` and its result `TIOTransferResult`, bound to the stream's fill or flush;
  - a stream without a RAB until it is rung;
  - source time only.
- **Its specification:** the contracts in today's headers (`TIOStream.h`, `TIOScheduler.h`) and the route tests.
- **Its design questions** (raised by the research for step 10):
  - one list or two, and what a reply names;
  - the route of enter and leave from the audio thread to io (a round over 4000 streams costs about 64 µs, Remon's estimate of 2026-11-28, so io wakes only at enter and leave: measured at 4000);
  - a running transfer that learns it is outdated;
  - the writer's end (the RAB's end or the end set);
  - who computes a stream's start in source time at a seek;
  - how io gets the pool;
  - a resampler change for open readers;
  - a read failure in `TIOTransferResult`.
- **Naming:** "step" leaves io (it is the call graph's word). What io does per stream is a transfer.
- **The order (Remon, 2026-11-29):** step 10 first, then 10b. io's states come from the stream's transfers (`io_open()`, the recurring transfer, `io_stop()`) and from how a playback stream seeks; step 10 settles both, and its test loop's list of states and events (`doc/design/stream-classes.md` §7b) is the input for 10b's state table.
- **Acceptance criteria (Remon, 2026-11-29):**
  - io's contract fits in one paragraph: it runs transfers on workers in priority order and idle tasks in the free time, and it replies when a set is done;
  - io knows source time and a priority per transfer only, for example urgent (a writer's flush, a seek while playing), normal (a refill) and idle. It knows no song, no transport, and no playing or recording (the rule that io knows source time only);
  - a stream's life in io is a state table (state × event → state + action), tested headless, like `TIOPlanner`. T207 is a test case: a removal while a step runs has its own state, so it can never be taken for "ready";
  - requests and sets get one type per kind, so that no field has two meanings (the cause of T207 is `FillSet::waiting`, which means three things);
  - **io's health** (Remon, 2026-11-29): io notices and reports by itself that it does not answer. An io that hangs is a state of the system, not of one stream;
  - **io orders its work by deadline** (Remon, 2026-11-29, from step 10's N-stream measurement): a confirmed stream's refill before a start whose frame is due later, so a refill no longer waits behind a storm of starts. The "deadline plus hysteresis" item of the findings list;
  - **the acceptance measurement:** a jump with N playback streams (N = 8, 30, 64, 128) on a real compressed file, the audio thread paced in real time, as step 10's `tests/streams/measure_playback_jump.cpp`. It checks the condition: no late frames as long as the storm of starts (N / workers × the cost of one start: the open plus the decodes before the confirmation) is shorter than what a confirmed stream holds (K × 42.7 ms). The refill threshold (`refillBelow`) is measured again there, since refills can also wait behind a storm.
- **Open for the 10b research:** whether a playback seek is a transfer of its own or a restart.
- **Open for Remon (ask-first, not decided):** whether the sets (`FillSet`) go with the stream half or stay in the route half.

### Research for step 11. The switch

How the legacy stream classes and io's old stream half are removed in one step, along step 11's build list: their users, what each item of the list changes, and in which order. Research only, as for step 10. It takes along who owns a stream between its making and its removal (with Remon's rule of 2026-11-29: the schedule owns the streams, a clip does not own its stream, and a stream passes from entry to entry on the GUI thread, `stream-classes.md` §2.1, P6), and lists again, with file:line, what the switch breaks in ioscheduler and core.

It also delivers:
- **The contracts the switch must keep, each with a test:** as the observable behaviour, not the mechanism, so the decisions on the end (10b: the writer's end) and on the seek (a jump outside the RAB's window is a new start; the seek count leaves the stream) stay open where they are taken:
  - `TRecordingSession`: the stop flow; the writer's finishing (everything put in before the stop is written, then the file closes); the empty take; the normalization range;
  - the reader: the seek (a seek plays from its target); freewheel.
- **The recording session's new start** (Remon, 2026-11-30): io opens the take's file (the record stream's `io_open()`), and the session attaches the recorders, adds the clips and registers the sources only at io's reply, for the tracks io opened. A stop before the reply, or a refusal after the open, is the rollback of a start that could not happen: the stream's `io_remove()` removes the file (`TAudioWriter::discard()`) and reports it; at the reply the session drops that take and gives the take number back to the track if it is still the last one given out (otherwise a gap, never a reused name; T237). Today the GUI thread opens the file and attaches before io replies (`TAudioRecorder::create()`, `TRecordingSession::start()`).
- **Research question: `TAudioClip` without processing** (Remon, 2026-11-30; a direction to decide at step 11, not a decision):
  - **The clip becomes data:** a range of a file placed on the timeline (placement, offset, length, gain, fades as curves, which file). Its gain and fades reach the audio thread as the clip's snapshot (`ProcessView` in a `TRealTimeValue`, Remon's design of 2026-11-12).
  - **The processing of one clip becomes its own named step in the call graph** (for example the existing `TClipProcessCallBack`, `TClipSchedule.h:20`): a function of the clip's snapshot, the samples from its stream and the cycle's part (`TClipPlacement::part_in_cycle()`, the one rule of 1 A). It owns nothing.
  - **Per clip in the clip's step, between clips in the track:** a fade-in, a fade-out and the clip's gain belong to the clip's step. Which clips play now, their order, crossfades between overlapping clips and the mix into the bus belong to the track. The clip's logic does not move into `TAudioTrack`'s body: that would move the god-class problem from the clip to the track.
  - **One process path:** when the track's step reads the new streams (step 11), `TAudioClip::process()` has no caller left and goes in that same step.
  - **Words:** in code and docs the clip is "a range of a file placed on the timeline", not a "view": in Traverso a view is the GUI side.
  - **Open in the question:**
    - where the state of a clip's ramp lives (a mute ramp keeps its gain across cycles), when the clip's step keeps no state;
    - the domain table (§3) names the next-change time per track as the only state the audio thread keeps itself, and the existing gain ramps (`TGainRamp` in the node) already keep some.
- **The library of audio files** (Fable's conceptual review, Remon 2026-11-30): the clip holds the id of the source it shows and owns nothing of the file; the library is the catalogue (id, path, facts, origin, "its file is complete") and counts the clips' ids; peaks are their own domain keyed by the id; disk effects are io's, decided by the coordinator of the change. Open for Remon from the same review: whether a "recording" state is saved and what a load does with it; that `:43` (a stream holds no copies of the source's facts) and `stream-classes.md` §5 (channels and rate in the description) disagree; deleting a file with audio stays T173's.
- **The design of a change of rate or buffer size** as a stop and start of the audio thread (the placeholder before the switch).
- **The legacy-mechanism checklist:** per mechanism what replaces it, or that it goes:
  - slot queues and their recycling;
  - a position per slot;
  - draining at a seek;
  - the sync status and the resync count;
  - the ring's zero fill;
  - the fill in percent;
  - the blocking queue;
  - the log line per cycle (`TAudioClip.cpp:608` on master's last commit of 2026-11-15, 899f7816): the new streams count and log once per run of failures;
  - the unused timeline location in the writer's slot (`TBufferedAudioStreamWriter.cpp:191` there);
  - the legacy writer's `m_isRecording` with two writers (the GUI and io's step), which fits no `TCrossThreadValue` (step 9f; T223).

**Findings to take along (Remon, 2026-11-28): a seek whose target the RAB already holds does not reset.**
- **What the RAB allows today:** a jump forward within the segments ahead, or back within the segments behind, reads directly: `has_frames()` is true, so no `start_at()` is needed. Further back needs a new start (Remon, 2026-11-28: the RAB stays forward-only, decision log).
- **The seek path as designed always resets:** io takes the RABs and gives new ones, and the seek waits for the whole window (evaluation §4.5, §7.3 here).
- **The shortcut to add** (now per stream, in the step-10 plan §2: a `rt_jump()` inside a stream's window is served at once; Remon, 2026-11-29): if every stream's RAB holds the target, the audio thread only moves its read position. No io seek set, no wait. Otherwise the full seek.
- **To check in the research:**
  - the audio thread asks each stream's `has_frames()` at the target, once per seek. That cost is O(streams);
  - a forward `has_frames()` raises that stream's read segment. If a later stream lacks the target, the full seek follows, and `start_at()` resets the raised ones.
- **What it gives:** snippet scrub (short forward plays at jumping positions) becomes a series of such seeks.
- **Dependencies, not in this work order:**
  - T134: the first rolling cycle after a seek starts at the published, old position;
  - "a locate during a seek is dropped" (evaluation §3 item 10).

### Before the switch

- **Research question: the peaks during a recording (Remon, 2026-11-29).** How does the record stream feed the peaks of the file it writes, so that the peaks belong to the file's peak domain (found by the file's id) and neither the clip nor the stream owns them?
  - **The rule (Remon):** a peak file belongs to the audio file, not to a clip and not to a stream; one peak domain per audio file, found through the file's id; `TAudioClip` knows nothing of peaks (his direction of 2026-11-22).
  - **The legacy ties, none to be copied** (checked on `rebuild/phase-b` at 2d64c495):
    - `TBufferedAudioStreamWriter::set_process_peaks()` makes its `TPeakStream`, owns it (`shared_ptr`) and opens the part file, on the caller's thread: the GUI thread for a recording (`TAudioRecorder.cpp:52`), a legacy `QThread` for an import or a merge (`TAudioFileCopyConvert.cpp:108`, `TAudioFileMerger.cpp:99`);
    - the writer finishes the peaks itself (`TBufferedAudioStreamWriter.cpp:102-110`); a recording's post-processing is started by `TRecordingSession::finish_take()` (`TRecordingSession.cpp:215`, through `TPeakBuildService::post_process()`), no longer by `TAudioClip::finish_write_source()` as on master of 2026-11-15; `TSheet::post_process_peaks()` (`TSheet.cpp:1304`) is a second way in;
    - `TAudioClip::set_audio_source()` keeps one writer per peak file: a take being recorded keeps the recording's waveform and gets no file waveform, so no build (`TAudioClip.cpp`, the comment at the `!m_recorder` branch).
  - **The answer covers at least:**
    - who owns the peak writer during the recording (the file's peak domain; the stream only borrows it), and who opens the part file (io, not the GUI thread);
    - who starts `finish()` and `post_process()` after the take, without `TAudioClip`;
    - how the peak domain itself keeps one writer per peak file (no build while a recording feeds it);
    - how the GUI reads the live waveform by the file's id (T225: `written_frames()` and `published()` across threads);
    - that a peak write failure stays a log line: the recording goes on, and the waveform is built from the audio later.
  - **First, what exists:** part of the peak domain per file may be there already (`TWaveform`, `TPeakBuildService`, `TPeakCache`).
  - **Ask-first:** `TPeakStream` gets a new caller with this, so the research answer goes to Remon before anything is built.

- **A change of rate or buffer size as a stop and start of the audio thread** (evaluation §4.6): a placeholder; its design comes from the step-11 research.
- **Evaluation item 5,** if the research says it is needed: the legacy reader is still a `TIOStream` although it never enters io.
- **The freewheel wait (T34).**
- **A baseline measurement** of the play phase and of a seek, before the switch.

### Step 11. The switch

- **What:** every legacy stream class and io's old stream half removed in one step, and the new streams and io's new stream half (10b) in their place.
- **The build list:**
  1. the clip's source as a value: the clip holds its `AudioSourceId` and no reader; the GUI reads the source's facts in one place (`TResourcesManager`'s `SourceData`); `get_readsource()` goes; the source's record leaves the reader (PoC clip-streams steps 3, 5a and 5b);
  2. the io route: the stream made per clip in the mutation and sent through `TClipMutationRoute` (`add_stream`, a forward of the real-time transaction); a removal out of the schedule, then out of io after applied;
  3. the stream assigned in the call graph: the schedule entry carries it, with its enter and leave times; the enter and leave check of step 10 rings `assign()`;
     - **the schedule changes during playback** (`doc/design/stream-classes.md` §2.1, P6; Remon, 2026-11-29): at the apply of a new schedule the track compares it with the old one: a clip that still covers the position with the same source frame gets no request; a moved clip under the position gets `rt_jump()`; an added clip whose enter moment already lies before the position gets `rt_jump()`; a removed clip gets `rt_free()`. A move changes the schedule at the drop, not while dragging. The stream needs nothing new;
     - **the handover of a stream** (`stream-classes.md` §2.1, P6, A1–A4; Remon, 2026-11-29): the schedule owns the streams, an entry holds one or none, the stream knows nothing of entries; at every rebuild of the schedule (also the undo of a split) a new entry that covers the position with the same file and source frame takes over the stream, keyed by file and source frame, never by clip id; transfers before frees. Open, Remon's decision in step 11: a continuation over a boundary as a run (the GUI groups contiguous pieces of one file into one entry; his preference) or as a successor;
     - **its tests:** a split under the playhead, its undo and a trim, each during playback, give no waiting frames and no `rt_free()` on the stream that plays on; a split just before the playhead gives no second open; three contiguous pieces of one file play on one stream without waiting frames; a drop that shifts the clip inside the RAB's window gives no waiting frames;
  4. the GUI's computation of the memory need: the maximum overlap, including the enter margin, over the schedule, sent to io as `reserve()` (9d);
  5. the pool as the first member of `Traverso` (9d defers it to here);
  6. legacy removed: `TBufferedAudioStream`, its reader and writer, the queue slots, the bindings of the PoCs if any came in, and io's old stream half (`TIOStream` and what 10b replaces).
- **The buffer-fill meter (Remon, 2026-11-29): a successor from the RAB, or it goes; decided here, not lost by accident.** The GUI's meter (`InfoWidgets.cpp:175-176`, through `TSheet::get_read_lowest_buffer_fill()` and `get_write_lowest_buffer_fill()`, `TSheet.cpp:1202-1210`) reads io's `m_lowestBufferFill` and `m_lowestWriterFill`, which go with io's old stream half. A successor could come from the RAB (`segments_filled_ahead()` per stream, the lowest of them); or the meter goes, with the counters (late, missing, dropped) as the report instead.
- **The writer's calls** (`skip_to()`, `end_at()`, `NoEnd`, `begin_fill()`'s first frame) get their user here (`doc/ahead-of-use.md`, limit: this step's commit).

### The measurement after the switch

Against the baseline before it.

### Then phase B continues

- Steps 6 (takes, after T204), 8 (note 8), 9 (contracts) and 10 (findings) of the old work order, revised where this one changed them.
- The waveform, the copy and the converter as plain file readers, if the switch did not do it.

## 5. Not in this work order

- **T134:** the transport location (the first rolling cycle after a seek starts at the published, old position) and the queued locate on `audio-recorder-queue`.
- **The memory-path candidates C1–C6** of the evaluation.
- **Moving today's `mlock()` users** (`TChannelBuffer`, `RingBufferNPT`) to the pool.
- **Scrub and reverse play:**
  - scrubbing works as seeking (Remon, 2026-11-28: the RAB stays forward-only; a jump within the window reads directly, a jump further is a new start);
  - reverse play is T221 (the RAB in mirrored frames, a backward mode of the audiofileio reader).
- **Today's findings list (Remon, 2026-11-28),** kept here until each has its task:
  - the RAB's end (`m_endFrame`) has the owner as its only writer since variant B (`end_at()` is io's call at the stop) and rides on nothing (the plan §3.5, built 2026-11-30);
  - named forms for the recurring patterns among the inventory's "fits none" (Remon, 2026-11-29): a meter the reader takes and zeroes, a one-shot event, a first-comes guard; proposed later, each with the uses it would cover (`doc/design/atomics-inventory.md`). The sequence lock is not among them;
  - **gain stages** (Remon, 2026-11-30, a research question for the clip's step and the call graph):
    - per stage between two taps (plugins and sends are taps), all linear factors are combined into one gain vector and applied once;
    - **the clip's stage:** fade-in × fade-out × clip envelope × clip gain × mute ramp, applied while mixing into the track's bus (out += in × g): four passes over the samples become two. The copy out of the RAB stays (`copy_out()` keeps the RAB closed);
    - **the track's stage, after the pre-fader plugins:** pan (per channel) × fader envelope × mute ramp × glide, one vector per channel, one pass. Pre-sends and pre-fader plugins stay separate: a compressor must see the signal before the fader;
    - **curves no longer touch audio:** `TFadeCurve`, `TCurve` and `GainEnvelope` only write their factor into the stage's vector, and one place applies it. The stage converts time to frames once (its offset and count), and each curve fills its part, instead of every curve computing its own offset (today `TFadeCurve.cpp:143-162`);
    - this also fixes the clip envelope that starts at frame 0 when the clip starts mid-cycle (`TAudioClip.cpp:510`, "FIXME: offset is no longer given to fader");
    - the reason is design, not speed (the audio thread runs at about 0.5 % CPU). The memory gain is small: the cold read of the RAB's samples stays, and the later passes hit L1. Measure the worst cycle before and after; no optimising for memory without that measurement;
  - a deadline plus hysteresis;
  - the range window and signed speed;
  - a wake reason per user instead of the tick;
  - the function-effect warnings as errors (T219);
  - the RAB's layout (T220);
  - the building blocks to `TCrossThreadValue`, block by block (audioruntime, support, ioscheduler, rtmemory, the RAB), after step 9f;
  - a role handover for `TCrossThreadValue`, when the RAB is converted (step 9g; its read segment has two writers one after the other: the owner in `start_at()`, the reader after the acknowledge);
  - the exchanges `m_runStartPending` (`TSheet.cpp:591`) and `TPeakCache.cpp:246` (Remon, a finding of step 9f; T224);
  - the copy and the merge (`TAudioFileCopyConvert`, `TAudioFileMerger`) as `QThread`s of their own with no role and disk access outside io; their peak streams' values fit no `TCrossThreadValue` until they go through io (T225).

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
