# Work order: PoC clip streams — a clip that knows no owner, streams assigned by the audio thread

Status: accepted (Remon, 2026-11-25, D1). Branch `poc/clip-streams` from `rebuild/phase-b` at ef02af88: the code of 11250e80 (phase B through step 7a and the route's move) with the documentation pass's comments. A worktree of its own. Local only, never pushed, not merged: what holds becomes a work order of its own.

This work order stands on its own. The research and proposal it came from are working material, not part of it.

## 1. The goal (Remon's research question)

A PoC that gives:

1. a structural answer to the ownership problem inside `TAudioClip`: the clip neither knows its track nor owns its stream;
2. a structural answer to the memory pressure of streams: today every clip holds a reader with its rings, also when it does not play and will not play soon;
3. use of the call graph, and running ahead of its plans where the PoC needs it;
4. use of the clip-cursor PoC (`poc/clip-cursor`: d0a0b746 v1, 428bea3e v2, e5e27ded the benchmark; worktree `traverso-poc-clip-cursor`).

The answers must come from the architecture, not from plasters around legacy code (section 8).

## 2. Scope

- **In:**
  - playback of audio clips on audio tracks;
  - the edit core: load, import, split, crop, delete, move, undo and redo, Insert Silence, a take after its recording;
  - seek and JACK relocate;
  - export (freewheel).
- **Out, and the design must not block it:**
  - recording writers and their rings;
  - bus tracks;
  - plugins;
  - multi-transport;
  - loops and regions;
  - moving today's other `mlock()` users to the pool (T152).
- **Phase B's 7b** (the grouping by the mutation's key, the guard of the route's reply) waits for the PoC's outcome. Step 7 removes the route's io leg for readers, and with it 7b's open points.

## 3. The target

```
GUI thread                                   audio thread                        io
──────────                                   ────────────                        ──
TAudioClip: a description                    per track:
  source id (a value), placement,              cursor over the plan
  fades, gain; no track, no reader             assigned slots {clip, stream, generation}
TAudioTrack: owns its clips (m_clips)        per song:
  builder: the clip plan (immutable)  ──tx──►   free list of streams
    assign start = start - L, start, end       enter ─► assign S (g, from, binding) ─► seek S, refill
    maxActive (streams it needs)               leave ─► free S, to the free list   ─► S's steps end
TPlaybackStreams (per song): owns    ──tx──►   (handed over by transaction)
  streams; rings from the memory pool        slots labelled g; the audio thread
                                               is the only consumer of its rings
```

| Thing | Owner | Thread | What changes against today |
|---|---|---|---|
| `TAudioClip` | the song (the tracks' GUI sides) | GUI | no `m_track`, no reader; holds its source id as a value |
| `TAudioTrack` | the song | GUI builds, audio runs | builds the clip plan in its call graph; the plan replaces the clip schedule |
| Clip plan | the track | built on GUI, immutable, published as a snapshot | the clip-cursor PoC's `TClipCursorPlan`, ported, with an assign start per clip |
| Cursor and assigned slots | the track | audio thread only | the PoC's `TClipCursor`, with enter and leave reported |
| Free list | the song | audio thread only; filled by transaction | new |
| `TPlaybackStreams` | the song (per transport later) | GUI owns, io fills, audio borrows | new; replaces the reader per clip |
| `TStreamAssignment` per stream | written by the audio thread, read by io | audio → io | new; published by `TRealTimeStreamAssignment` |
| Notice queue | the messenger | audio → delivery → io | new; carries `TIOStream*` only |
| Memory pool | the application (`Traverso`) | GUI, io; never the audio thread | new, in support (T152 turned around) |

The rule behind it: data stays with its owner (`principles.md:39`). The track owns its clips, the song owns its streams, and the audio thread owns what it assigns. Nobody asks a clip for its owner.

## 4. Decisions

### 4.1 Remon's (2026-11-25; rows in `doc/decisions.md`)

- **D1:** the PoC as described here.
- **D2, D11:** the song's playback streams are owned per song by `TPlaybackStreams`, a member of the sheet (not inside `TSheet`'s code). It is the song's one transport today; per transport later is a move, not a redesign (`multi-transport.md:114-118`, reference only).
- **D10:**
  - Which track holds a clip is answered by the domain, derived from its owners: the song's track whose `has_clip(clip)` is true (GUI thread; O(clips in the song) with today's index, `TTimeLineEntityIndex.h:83-86`; nullptr when no track holds it). No register.
  - The GUI is never the domain's context: an action about a track gets the target's `TrackId` as input.
- **D15:**
  - **Where:** the memory pool lives in support, with one budget for every user of locked memory. It is owned by the application, lent to its users, never a singleton, never called on the audio thread.
  - **Growth:** the rings grow it inside an io job; the small users at their setup, on the thread they use today, under the same mutex.
  - **Sizes:** see T152.
  - **In the PoC (step 9):** a stream takes one block per ring and `TQueueBufferSlot`'s private storage points into it. `TChannelBuffer`'s API does not change.
- **The assignment route:**
  - `TStreamAssignment` (assigned or free, generation, `from`, an opaque binding), published per stream by `TRealTimeStreamAssignment` with a sequence lock, as `TRealTimeTransportPosition` (`src/audioruntime/TRealTimeTransportPosition.h`) publishes the transport.
  - A notice queue of its own carries only which stream has a new assignment, at most one notice per stream in flight. Its capacity is the streams handed to the audio thread, so a full queue is a design error: an assert.
  - io reads only its part. The clip's part reaches the stream through the binding, by a `TIOStream` virtual; no core type crosses into io. The binding lives as long as its source, not as long as a plan entry.
  - **Invariant, from step 7 on:** no forward or request names a stream handed to the audio thread. The resync after a label mismatch moves to step 7.
- **The order:** section 5.

### 4.2 The agent's, within this scope (Remon, 2026-11-25)

New APIs and thread boundaries inside this work order's design are the agent's decisions, with a Fable review, each logged in `doc/decisions.md`. They are:

- **D3:** the notice queue in the messenger, io's inbox for notices, and the binding virtual.
- **D4:** the change class that adds streams to the audio thread's free list, and the transaction that takes them back.
- **D5:** whether a seek waits for its assignments' fill (today `seekFinished`) or rolls at once. The proposal is to wait, as today.
- **D6:** whether the decoder lives per stream or per source. Measure first; if too dear, the seek knowledge per source (the kept seek index, T71 step 4) and the decoder state per stream.
- **D7:** a source's facts in `TResourcesManager`'s `SourceData`.
- **D8:** the track's two sides become one in step 7, the plan built from the GUI side filtered by `is_playable()`.
- **D9:** L, the lookahead (proposal 4 s, measured on a slow disk), and whether today's random 1–4 s spread is still needed.
- **D13:** the cursor's capacity comes from the plan's `maxActive`; when it is exceeded, the builder reports it on the GUI thread.
- **D14:** one free list per song.
- **7.6:** the output rate travels in the slot.

### 4.3 Stays with Remon

- what changes this scope, this order or the gate before steps 6 and 7;
- reversing a recorded decision (for example 725: the move stays outside the route);
- a design rule or a planned goal;
- docs that contradict each other;
- everything outside this scope (CLAUDE.md's list);
- every "akkoord diff".

## 5. The order of the work

1. **Steps 1, 3, 4 and 5.** Each stands on its own, without a change of behaviour.
2. **The marking of step 8.**
3. **Two measurements (section 10):**
   - io's round cost against the number of streams, on today's code with one stream per clip;
   - the decoder's open per assignment.
4. **Remon decides** between steps 2, 6 and 7 (the assignment) and variant B (section 9).
5. **Then steps 2, 6 and 7, the rest of step 8, and step 9.**

## 6. The steps

Every step follows the procedure of section 11. Its plan lists:
- its files;
- the existing mechanism for each part;
- the legacy it touches;
- its tests;
- its decision-log rows;
- one line per planned goal (section 11.6).

### Step 1. The cursor ported, as a pure type

- **Does:**
  - ports `TClipCursor.h` (v2) and its tests from `poc/clip-cursor` onto this base: the new names, entries from the schedule side, the clip step with its bus argument (`TClipSchedule.h:20`).
  - The cursor reports enter and leave to its caller. In the PoC, `add()` and `remove()` are silent (PoC `TClipCursor.h:278-298`).
  - D13: capacity from the plan's `maxActive`, checked and reported at the build on the GUI thread, never a silent drop on the audio thread (PoC `:278-286`).
- **Does not:** replace `window()` in the play path (that is step 2).
- **Tests:** the PoC's oracle against `window()`, and enter and leave per cycle, per stepped jump and per resync.
- **Ahead of use:** a row in `doc/ahead-of-use.md` (planned user: step 2; limit: Remon's decision after the measurements).
- **Facts:** the PoC branches from 85f8dd95, before phase A and B. Its plan is built from `m_clips` (PoC `TAudioTrack.cpp:422`), its callback has no bus argument (PoC `:443`), and it uses the old names (`TRtSnapshot`, PoC `TAudioTrack.h:205`). Taking it over is a port, not a merge.

### Step 2. The track's clip step runs the cursor (call graph)

After Remon's decision on the assignment.

- **Does:**
  - `process_clips()` advances the cursor over the plan instead of walking `window()` (`TAudioTrack.cpp:399-415`).
  - The plan replaces `m_rtClipSchedule`, published the same way: a snapshot swapped at the apply (`TRealTimeSnapshot.h:103-125`).
  - The builder binds the bus into the clip step and the fold step (option d, `status.md:2210-2215`; decided 2026-11-14), so `process_clips()` no longer reads `get_process_bus()` itself (`TAudioTrack.cpp:409-411`).
- **Behaviour:** the same clips per cycle in another order, so the bus sums can differ by float rounding.
- **Docs:** correct `track-process-callbacks.md:23-25` and `realtime-audio-path.md:81`. They name only the recorder as a rebuild of the graph; `set_channel_count()` rebuilds it too (`TAudioTrack.cpp:518-523`).

### Step 3. The clip's source as a value; the reader only plays

- **Does:**
  - `TAudioClip` holds its `AudioSourceId`. Every GUI user of the reader reads the source's facts instead (D7: `SourceData`). The users:
    - `TAudioClipView.cpp:162`, `:200`, `:245`, `:318`, `:424`, `:625`;
    - `AudioClipEditDialog.cpp:125-135`;
    - `ResourcesWidget.cpp:315`, `:386`, `:435-436`;
    - `ExternalProcessingDialog.cpp:79-90`;
    - the save (`TAudioClip.cpp:209-210`);
    - the resources manager's counts (`TResourcesManager.cpp:347`, `:365`).
  - `has_sound()` becomes a fact of the source.
- **Does not:** take the reader out of the clip (step 5).
- **Solves:** T204's root. The relation clip→source lived only in the clip's reader (`status.md:2805-2812`).

### Step 4. Slots carry the generation; the audio thread is the only consumer of its ring

- **Does:**
  - Every slot carries the generation of the step that filled it (the worker's `m_stepGeneration`, `TBufferedAudioStream.cpp:244`) and its output rate (7.6).
  - The audio thread compares a slot with the stream's generation (`TIOStream.h:162-170`) and puts a foreign slot back on the free queue itself.
  - io no longer drains the rt queue in a seek (`TBufferedAudioStreamReader.cpp:343-352`).
  - The audio thread no longer reads the reader's plain `m_outputRate` (`TAudioClip.cpp:447`).
- **Solves:**
  - old data in a ring is recognised by its label, before any assignment exists;
  - io no longer acts as a second consumer and producer of an SPSC queue. Today that is excluded only by the song's seek, during which the audio thread reads no clip (`TSheet.cpp:559-561`; the free contract, `TBufferedAudioStream.cpp:91-102`);
  - the output-rate race.
- **Tests:** `tests/streams/test_stream_rings.cpp` on the program's route, under TSan.

### Step 5. `TPlaybackStreams`: the stream leaves the clip

- **Does:**
  - The song's `TPlaybackStreams` owns the streams and makes them from a source id. That replaces the resources manager's deep copy per clip on this path (`TResourcesManager.cpp:233-247`).
  - Still one stream per clip. The builder takes the clip's stream into the plan entry, so the `ProcessView` has no reader; the route's `stream_of()` asks `TPlaybackStreams`.
  - `~TAudioClip`'s blocking removal goes (`TAudioClip.cpp:97-103`).
- **Does not:** change `TWaveform`'s own reader (`TWaveform.cpp:79-91`; not a stream).

### Step 6. The assignment route

After Remon's decision on the assignment.

- **Does:** what section 4.1 describes:
  - `TStreamAssignment`, `TRealTimeStreamAssignment` and the notice queue, with one notice per stream in flight;
  - io takes the newest assignment, and a newer generation ends a running step of an older one (`stale()`);
  - the binding virtual on `TIOStream`.
- **No caller in this step** (an ahead-of-use row until step 7).

### Step 7. Assignment

- **Does:**
  - The builder makes each clip's assign start `start - L`; the plan's `maxActive` is the number of streams the track needs.
  - Enter takes S from the song's free list and publishes its assignment. Leave publishes S free and puts it back on the free list.
  - At a jump, the audio thread compares its assigned set before and after, and publishes only the difference.
  - At a rebuild, the builder hands a table from old index to new index along with the new plan.
  - The free list reaches the audio thread by transaction (D4), and a reserve of N streams is an io request. When the free list is empty, the clip is silent, a warning is logged, and more is reserved.
  - The resync becomes an assignment with a new generation, replacing `OUT_OF_SYNC` (`TBufferedAudioStreamReader.cpp:612`, `TBufferedAudioStream.cpp:242-245`).
  - The invariant of section 4.1 holds from here on, with an assert where a forward or a request is made.
- **What it takes away:**
  - **The route's io leg for readers.** Every mutation is decided at once in its own transaction.
  - **The track's second side** (D8).
- **Solves:** T213, a moved clip whose reply is pending, the undo-move-split family, the fast-undo race for readers, the take's direct add (`TRecordingSession.cpp:230-231`) and T147.
- **Gains:**
  - **Memory:** the song's peak overlap including L, instead of one ring per clip.
  - **Open files:** the number of assigned streams, instead of one per clip.
  - **The open-file limit:** `Main.cpp:155-171` raises it "because every clip keeps its file open" (`TByteSource.cpp:217`, `TBufferedAudioStreamReader.cpp:207`). After this step that is no longer needed.

### Step 8. The track leaves the clip

- **First, the marking:** `[[deprecated]]` on `TAudioClip::get_track()` and `get_sheet()`, the pattern already used at `TAudioClipManager.h:45`. The compiler lists the callers.
- **Then:**
  - The PoC's own paths use neither: the route, the builder, the cursor, `TPlaybackStreams`, the move.
  - The move stays one transaction (725). The drag group gets its tracks by D10, not from the clip.
  - The clip's calls up to its track are turned around: what changes a clip asks the track's builder for a new plan. Those calls are `playability_changed()`, and `publish_process_view()` → `clip_position_changed()`.
  - `m_track` goes once no caller on these paths is left.
- **Lists to deliver:**
  - where today's callers take the track from a view: `TraversoCommands.cpp:698`, `Crop.cpp:72`, `AudioClipExternalProcessing.cpp:45`, `MoveClip.cpp:162`, `TSheetView.cpp:1148`, and what the compiler finds besides;
  - who relies on a removed clip keeping its `m_track`: the route's removal key, `get_state()`'s owner, `ResourcesWidget.cpp:433` (T214).

### Step 9. The memory pool for the rings

- **Does (D15):**
  - The pool lives in support and is owned by `Traverso` as its first member, so that it outlives its users.
  - The io scheduler gets it from the application, and hands it on in its `StepInfo` and in `prepare_writer()`.
  - A stream takes one block per ring in `prepare_ring_buffers()` and gives it back in `retire()`; `TQueueBufferSlot`'s private storage points into it.
  - Chunks are 2 MiB with `madvise(MADV_HUGEPAGE)`. The rings start at the `RLIMIT_MEMLOCK` soft limit, or 8 MiB when it is unlimited. Past the lock limit a chunk stays unlocked and this is reported once (T152).
- **Does not:**
  - move the other `mlock()` users;
  - change `TChannelBuffer`.

## 7. Races

### Solved

| Race | Where today | Corner case? | Step |
|---|---|---|---|
| T213: an old reply lets a clip enter on a stream leaving io | `TClipMutation.h:52-55` | yes | 7 |
| A clip moved before its reply never plays | `TClipMutationRoute.cpp:84-95` | no, under disk load | 7 |
| Undo, move and split before a reply | the route | yes | 7 |
| io drains the rt queue: a second consumer and producer of an SPSC queue | `TBufferedAudioStreamReader.cpp:343-352` | latent today, real once rings are assigned | 4 |
| The output rate, a plain field across threads | `TAudioClip.cpp:447` | yes (rate changes) | 4 |
| T147: the window fields, GUI ↔ io, unsynchronised | `TAudioClip.cpp:353-362` | no | 7 |
| The take's reader added directly (two routes) | `TRecordingSession.cpp:230-231` | no | 3, 7 |
| `~TAudioClip`'s blocking removal (a second route) | `TAudioClip.cpp:97-103` | no | 5 |

### Remaining

| Race | Where it goes |
|---|---|
| T171: a second producer on the audio thread's queue (not on the notice queue) | T171 |
| A delivery thread that lags behind: assignments come late, which is silence, not an overflow | a machine overloaded beyond its hardware (Remon) |
| T205: writers | writers are out of scope |
| T207–T212 | their own tasks |
| T131: a description freed while a plan or a slot points to it | the grace period (`TAudioTrack.h:238-246`) |
| Freewheel waits for the fill by design | it stays; after step 4 it waits for slots of its generation |
| New: a rebuild while streams are assigned; a re-assignment while an old fill runs | steps 4 and 7, under TSan before step 7 counts as done |

## 8. Legacy that would ask for plasters

Each row is an old place the PoC must not plaster around, with the architecture's answer.

| Legacy | The plaster it would ask for | The answer | Step |
|---|---|---|---|
| The resources manager reads clip→source back from the clip's reader (T204) | checks for takes without a file | the source id as a value; counting by id | 3 |
| `get_readsource()` deep copy per clip, as an XML round trip (`TResourcesManager.cpp:233-247`) | a reader per clip kept alive | `TPlaybackStreams` makes streams from a source id | 5, 7 |
| The reader as a QObject with its own window and a random 1–4 s lead | window updates from `location_set()` | the window is the plan's assign start and end | 7 |
| The seek drains the ring from io | a second seek-like exclusion | slots labelled with a generation; one consumer | 4 |
| `~TAudioClip` removes its reader from io, blocking | a check at close | the clip has no stream | 5 |
| `finish_take()` adds the reader directly | a recording check in the route | a take's clip gets a stream when the cursor reaches it | 7 |
| MoveClip's copy-drag: three mutations, an add at pick-up | a guard for a pending reply | after step 7 a mutation costs no io; its design stays class (d) | marked |
| `TAudioClipGroup::move_to()` asks the clip for its track | — | D10 | 8 |
| `create_copy()` as an XML round trip | — | untouched (the AudioClip refactor) | marked |
| About 28 `get_track()` and 12 `get_sheet()` callers | — | `[[deprecated]]`, the AudioClip refactor | 8 |
| `Main.cpp:155-171` raises the open-file limit for one file per clip | a higher limit | files open = assigned streams | 7 |
| Every clip opens its own decoder (a full `mpg123_scan()` per MP3 clip, `MpgAudioReader.cpp:152` → `:217`) | a decoder cache per clip | the seek knowledge per source (T71 step 4), decoder state per stream (D6) | 7 |

## 9. Variant B, the fallback if steps 6 and 7 cost too much

io gives rings out only inside the stream's own steps: a reader out of its window has no ring, and gets one from the pool when the transport comes near (`diskio-app-wide.md:192-198`).

- **Solves:** the memory.
- **Keeps:**
  - a stream, an open file and a decoder per clip;
  - the per-stream window (T147);
  - the route's io leg (T213, the pending move).
- **Needs:** step 4's generation labels, for a ring attached and detached while the audio thread may read the clip.

## 10. Measurements

Before Remon's decision on steps 6 and 7 or variant B:

1. **io's round cost against the number of streams.** io asks every stream in every round (`TIOScheduler.cpp:707-727`). Measured on today's code, one stream per clip, at 100, 1000 and 4000 clips.
2. **The decoder's open per assignment:**
   - MP3 with its scan (`MpgAudioReader.cpp:152` → `:217`);
   - MP4/AAC with `avformat_open_input()` and `avformat_find_stream_info()` (`FFmpegAudioReader.cpp:74`, `:182`).

   Against L, on the sample library. Short and long files.

Protocol:
- the CPU clock is checked and set first;
- a forecast is written down before each measurement and the result is tested against it, not against a factor;
- one heavy job at a time;
- results go to `reports/poc-clip-streams/`.

## 11. Working agreements

### 11.1 Per step

1. **Plan:** the agent writes the step's plan in `reports/poc-clip-streams/step-N-plan.md`, with the contents of section 6's opening.
2. **Checker:** a fresh agent, the Fable reviewer, reads the plan, not the agent's reasoning, beside the rule sources (section 12). It is asked to find what contradicts the plan, and returns:
   - violations;
   - questions already answered, each with its source (file:line);
   - questions that remain, classified by section 4.
3. **Fixes:** the agent fixes the violations. An answered question is not asked; it becomes a decision-log row: "answered from X".
4. **Remon** gets the plan's head and at most two architecture questions (section 4.3), as a table of choice, consequence and advice.
5. **Build**, inside the plan.
6. **Diff review:** a fresh Fable review of the diff. It reads the branch's decision-log rows against the design rules, names every timer, sleep and wait loop, and checks that operations on one object take one route.
7. **Commit:** the diff in kdiff3 (`kdiff3 /abs/before /abs/after`, opened with its PID, closed only by that PID); "akkoord diff"; one commit per step; never a push.
8. **Status:** a status file per step: done, deviations from the plan, findings, what was not checked.

### 11.2 Scope fence

- Anything outside the step's "does" becomes a finding in its status file, and then a T task. It is not built.
- A diff that grows beyond its plan (more files, a legacy flow that would be reworked) stops before it is built, and goes back to the plan.

### 11.3 Legacy

- No plaster around legacy code.
- A legacy quirk is traced to its root, and the root is reported.
- Old paths get `[[deprecated]]` where it fits, and new code calls no marked path.
- Every step lists the legacy it touched.

### 11.4 No second mechanism

- Before any new type or mechanism, search Traverso, this branch's new classes included, and name the existing one in the plan.
- A new one comes only with the reason why the existing one does not fit. Inside the scope Fable reviews that reason; outside it, Remon decides.

### 11.5 Stop rules

Every step's plan and diff are checked against CLAUDE.md:
- threads;
- new abstractions;
- public APIs of a library;
- older code given a new role;
- disk or network access outside byteio and the ioscheduler;
- no polling: a timer only to sample a display or to detect that an event did not come;
- a precondition is an assert, and a failure in normal use is reported, never a silent early return;
- PRIVATE linking;
- code ahead of its users only with a row in `ahead-of-use.md`.

Inside this scope the first four are the agent's, with Fable (section 4.2); outside it they are Remon's.

### 11.6 Planned goals: one line each in every plan

- controllers ready for QML: ids, no GUI context (D10);
- multi-transport: not made harder (`multi-transport.md`, reference only);
- T131, freeing what leaves for good;
- T152, the pool;
- the call graph's builder (option d, `status.md:2210-2215`);
- branch 3 (`edits.md`: edit → changes → gate → history step; the route survives branch 3);
- the principles (`principles.md`): one question per structure; data with its owner; conditions first, then the work; operations on one object take one route; Qt containers at the Qt boundary, std below.

### 11.7 Checks by kind of change

- docs: no build;
- mechanical: compile everything;
- behaviour or threads: Clang ctest; step 4 and step 7's race tests also under TSan, 10 runs each;
- every night with new commits: GCC, ASan, RTSan and TSan (Qt 6.12.0 TSan prefix).

Also:
- the build is checked by its exit status and the binary's mtime;
- the output of a failing test is kept before a rerun;
- results are read before any commit.

### 11.8 Reports

At most five lines on top: done, what needs Remon, what went wrong or is uncertain. Details go in `reports/poc-clip-streams/`.

## 12. Rule sources: the index for the checker

Where each rule lives. The checker reads the source, not this list.

| Rule | Source |
|---|---|
| What goes to Remon; reports; the decision log; no polling; preconditions; PRIVATE linking; code ahead of its users; ids through the pool | `CLAUDE.md` |
| The principles listed in 11.6 | `doc/design/principles.md` |
| The real-time path: no allocation, lock or wait on the audio thread; the change classes; snapshots | `doc/design/realtime-audio-path.md`, `TRealTimeTransaction.h` |
| The post office: forwards, routes, return, reply, out of io | `TRealTimeMessenger.h`, `TRealTimeTransaction.h`, `TIOScheduler.h`, `TIOTransaction.h` |
| The mutation route and its contract | `TClipMutationRoute.h`, `TClipMutation.h`, `doc/work-orders/rebuild-phase-b.md` |
| Decisions so far, per branch | `doc/decisions.md` |
| Known gaps and their tasks | `doc/status.md` (T131, T140, T147, T152, T171, T204, T205, T207–T215) |

Remon's corrections of the past weeks that are not written in `doc/` are below. Each is binding.

| Rule | In short |
|---|---|
| No plaster on legacy | trace a quirk to its root and ask; measure a claim first |
| Existing solution first | search Traverso, this branch's new classes included, and name the existing mechanism before building one |
| Stop at scope drift | a step that starts reworking surrounding legacy stops before it is built |
| Prevent, do not detect | the simplest mechanism that excludes a rare failure |
| KISS | no abstraction that is not needed |
| Run-time breaks to compile checks | a failure only seen at run time becomes a compiler check (`[[deprecated]]`, types) |
| Comments describe now | no history, no plans; a T number only for a known gap |
| Return early | a guard and return when nothing is left, not before later checks |
| No caller for removal candidates | do not use a mechanism on its way out unless it is the one needed |
| Forward, not hop | "hop" stays out of new code and comments (T202) |
| House types | frames `nframes_t`, cycles `cycle_t`; `TTimeRef` owns every unit conversion |
| Code style | no namespaces; `#pragma once`; new files get the SPDX GPL-2.0-or-later header; notices are never stripped |
| Commits | only on "akkoord diff" for that step's diff; one heavy job at a time; build GCC and Clang |
| kdiff3 | `kdiff3 /abs/before /abs/after`, no `-L`; closed only by the PID it was started with |
| Taken alone | a real choice the agent takes (alternative, behaviour, contract, measurement) is a pending row in the decision log and a report line, before the diff |

## 13. Existing mechanisms to use

| Need | Existing | Where |
|---|---|---|
| GUI-built state to the audio thread | snapshot swapped at the apply, the old one freed by the delivery thread | `TRealTimeSnapshot.h`, `TRealTimeValue.h` |
| One user action, one real-time change | `TRealTimeTransaction`, joined transactions, `after_applied()` | `TRealTimeTransaction.h` |
| A latest value from the audio thread to another thread | sequence lock | `TRealTimeTransportPosition.h` |
| A song's latest-value notice board for io | atomics | `TIOGroup.h` |
| io requests and replies | `TIOTransaction`, `after_io()` | `TIOTransaction.h` |
| A stream's step generation, stale steps | `TIOStream` generation, `stale()` | `TIOStream.h:162-170`, `TBufferedAudioStream.h:69-73` |
| The cursor | `TClipCursorPlan`, `TClipCursor` | `poc/clip-cursor` |
| The clip's audio-thread view | `ProcessView`, `TClipPlacement` | `TAudioClip.h` |
| The call graph | `TRealTimeCallBack`, `build_process_callbacks()` | `TRealTimeCallBack.h`, `TAudioTrack.cpp:525-539` |
| Ids | `TObjectPool`, `TObjectId` | `TObjectPool.h` |
| Reporting a failed lock once per kind | the lock failure handler | `TChannelBuffer.h:58-69`, `TInformUser.cpp:49-54` |
| The mutation route | `TClipMutationRoute::apply()` | `TClipMutationRoute.h` |
