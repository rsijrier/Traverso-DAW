# Work order: rebuild phase B, the atomic add

Nov 22, 2026 · concept by the agent; Remon's answers of 2026-11-22 are in.

## Before you start

Read first: `CLAUDE.md`, `doc/decisions.md`, `doc/design/principles.md`, the work orders `rebuild-decisions.md` (design decisions 1–10, phase B, research questions), `rebuild-phase-a.md`, `io-queues.md` and `io-route.md`, and the contracts phase A left in `TIOScheduler.h`, `TIOTransaction.h`, `TRealTimeTransaction.h` and `TRealTimeMessenger.h`.

- **Branch:** phase A goes into `audio-recorder` first, as `rebuild-decisions.md` says; `rebuild/phase-b` branches from `audio-recorder` after that merge, in its own worktree (Remon, 2026-11-22).
- **What phase B is:** the atomic add on the foundation of phase A. A clip that joins a track plays from the cycle its stream is ready, never earlier, and every clip mutation goes through one place. T140 (the real track and clip headless in a test) comes after phase B (Remon, 2026-11-22): the cases that need the real track are runtime tests for Remon until then.
- **The reference:** the PoC `poc/atomic-add` at `071b6138`: `TClipMutation.h/.cpp` (`TClipMutation`, `TMutationReply::decide`, `TTrackMove::plan`), the PoC's `TSheet::apply_clip_mutation()` and its answer (phase B puts that route into the existing mutation command instead, see the end design), the two sides of `TAudioTrack`, `tests/core/test_clip_mutation.cpp`. Its core diff against 88cec204 is about 680 lines added in 20 files. Read it for the rules and the pure decisions; do not copy its route: the PoC calls `add_streams()` with a closure, phase B uses `TIOTransaction`, `after_applied()` and `after_io()`.
- **Commits:** one per step, each built with Clang, ctest green. A commit needs Remon's "akkoord diff" on that step's diff.
- **One heavy job at a time. No push.**
- **When it is done:** every step below is committed, the tests of the last section pass, the race cases also under TSan (only `race:queued_activate`), and Remon's runtime list is done.

## End design

Every clip mutation is one line at its caller, as today: a `TClipMutation` into the one mutation command, `TSheet::create_command_mutate_clips()`. The command only keeps the mutation; the route is written once, in `TClipMutationRoute::apply(const TClipMutation&)` (Remon, 2026-11-22; out of `TSheet` into its own class 2026-11-23, one per song, owned by the sheet): the command's redo calls it with the mutation, its undo with the reverse, and the load and the headless tests call it directly. In branch 3 a controller takes the command's place and the route does not move. The GUI side stays per track in `TAudioTrack::apply_clip_mutation()` (build on what exists). One `TIOTransaction` is one set per song, so a mutation over two tracks stays one answer and one cycle; the sheet owns the answer (`after_io(this, ...)`): it owns the song and the io group. The example is a split:

```cpp
// GUI thread. The split: one clip leaves, two join, as one undo step
TClipMutation split;
split.toRemove[track] = {original};
split.toAdd[track] = {left, right};
undoStack->push(sheet->create_command_mutate_clips({left, right}, {original}, tr("Split")));
```

and the route (the command's redo applies the mutation, its undo the reverse):

```cpp
// gui -> rt -> io -> gui -> rt: every request to io is a forward of the transaction
void TClipMutationRoute::apply(const TClipMutation& mutation)
{
    TRealTimeTransaction transaction;                                   // joins an open undo group's
    for (auto [track, clips] : per_track(mutation)) {
        track->apply_clip_mutation(clips.toAdd, clips.toRemove);        // gui: the truth changes now
    }
    if (mutation.toAdd.isEmpty()) {                                     // a pure removal: out of the
        TIOTransaction leave(*m_ioScheduler);                           // schedule now, out of io after applied
        for (auto [track, clips] : mutation.toRemove) {
            track->remove_from_schedule(clips, transaction);
            for (TIOStream* stream : streams_of(clips)) {
                leave.remove_stream(stream);
            }
        }
        transaction.after_applied(std::move(leave));
        return;
    }
    TIOTransaction fill(*m_ioScheduler, &m_ioGroup);                    // a take that records has no stream yet
    for (TIOStream* stream : streams_of(mutation.toAdd)) {
        fill.add_stream(stream);
    }
    // no stream at all (Insert Silence): answer_clip_mutation(mutation, {}) at once, in this transaction
    fill.after_io(this, [this, mutation](const TIOResult& result) {
        answer_clip_mutation(mutation, result.ready);                  // one transaction: enter and leave
    });
    transaction.after_applied(std::move(fill));                         // the add as a forward, never direct
}
```

The answer decides with `TClipMutationReply::decide()`, with the GUI as it is now and `result.ready`. In one transaction the clips that enter join the schedule side and those that leave go off it (a split's original leaves here, so it sounds seamless), and the streams that leave go out of io as a forward of that transaction.

- **Two sides per track:** `m_clips` is the GUI's truth; `m_scheduledClips` is what the clip schedule is made from. A clip enters the schedule side only in the answer of its stream's add (rule 1), or by a move of a clip that is on a schedule side already.
- **Every add of readers goes as a hop** (Remon, 2026-11-22): `after_applied()` on its transaction, so it follows a removal through the one FIFO from the audio thread to the delivery thread and can never overtake it. A direct add of a reader brings the race of the fast undo back; the contract of the mutation route says so.
- **The answer reads the GUI as it is when it runs** (rule 3): `TClipMutationReply::decide()` lets a clip enter only if the GUI still holds it and its stream is ready, and lets a clip leave only if the GUI no longer holds it.
- **One transaction per answer:** the clips that enter and those that leave change in one cycle; a split sounds seamless.
- **A pure removal** leaves the schedule in the caller's transaction; its streams leave io after the audio thread let go of them (`TIOTransaction::remove_stream()`, a hop).
- **Io answers before the audio thread reads** (phase B note 8): the audio thread reaches a stream only through the schedule side, and only the add's answer puts it there.
- **The clip no longer puts its reader into io:** io leaves `TAudioClip::attach_to_sheet()`; the clip still owns its reader, the mutation command decides when it goes into io. The removal in `~TAudioClip` stays the listed exception until T131. What is left of `attach_to_sheet()` (the waveform and its peak build, the history stack, the plugin session) goes later, not in phase B.
- **Takes:** the GUI side at their start, the schedule side at `takeWritten`.
- **A move to another track** is one transaction with no io (`TAudioClipGroup::move_to()`): the GUI side moves, and the schedule side for a clip that is on it; a clip whose answer is pending joins the schedule side of the track that holds it when the answer comes.

## Principles

Phase A's principles hold (the route at the caller, one destination per hop, the reply brings the request back, every crossing through the messenger, one SPSC queue per pair, one level of nesting, empty is nothing, a precondition is an assert). "Every crossing through the messenger", sharpened (Remon, 2026-11-22):

- **A letter** (it has content, each one counts, its order matters, it passes ownership) goes through the messenger.
- **A wake** (a `TThreadWake`, for example `tick()`) may be rung directly.
- **A notice board** (atomics where the latest value counts, for example `TIOGroup`'s transport and seek) may be read directly.
- Do not reroute wakes or atomics through the messenger.

Added for phase B:

1. **One place for every clip mutation** (decision 9): split, crop, external processing, import, delete, load, a copy, and their undo and redo are one line each, a `TClipMutation` into `TClipMutationRoute::apply()` (through the mutation command `TSheet::create_command_mutate_clips()`, or directly for the load).
2. **The GUI owns the state; the schedule follows the answers.** No caller puts a clip into a schedule side.
3. **Pure decisions are pure functions,** tested headless: `TClipMutationReply::decide()` takes the state as arguments, as `TIOPlanner` does.
4. **The order is enforced by the code, not by a rule the caller keeps** (note 8).
5. **What needs the real track and is not testable before T140** goes to Remon's runtime list, named in the report; it is not replaced by a stand-in test that tests the stand-in.

## Mechanical: do it yourself

- Moving each caller of the old add and remove paths to a `TClipMutation`, once the inventory (first question) puts it in a class Remon accepted.
- Includes, forward declarations, compiler-guided call-site changes.
- Each choice of yours in `doc/decisions.md`, one line with its reason.

## Ask first, with options, advice and consequence

As in phase A (threads, new types beyond `TClipMutation`, `TClipMutationReply`, `TClipMutationRoute`, public API of a library, behaviour that changes, interim states, mechanism before searching the existing one). In particular:

- **A removal in an io transaction** (decided, Remon 2026-11-22): `TIOTransaction::remove_stream()`, sent as a hop with `after_applied(std::move(...))`, one route for everything; the new public API of ioscheduler is accepted for this. It does not by itself close the fast undo of a removal (first question, 2).
- **`attach_to_sheet()`** (phase B note 7; Remon 2026-11-22, after the inventory): io leaves it; the mutation command adds the readers. The rest of the function stays until later work.
- **A clip without a valid reader** (decided, Remon 2026-11-22): the PoC's rule stays: it has no stream and enters the schedule at once. A missing file is normal use, not an assert. Confirm it against the inventory and record it in `doc/decisions.md`.

## First question: research only, no code

Report at most five lines on top, details in `reports/rebuild-phase-b-<date>.md`.

1. **Every place a clip joins or leaves a track** on `rebuild/phase-a`: file and line, what it does to the GUI side, the schedule and io today. Classes: (a) becomes one `TClipMutation` line; (b) a take (GUI side at start, schedule at `takeWritten`); (c) a move (`TTrackMove`); (d) fits none: Remon decides each.
2. **The research questions of `rebuild-decisions.md`,** each answered with a test or a list: rule 2 in io through the add generation; is `after_io` optional, per use case; one reply per set or per writer when takes stop; macro commands (a real CommandGroup or hold that removes clips in two children, or none).
   - **Rule 2 starts from the fast undo of a removal** (Remon, 2026-11-22): a pure removal, then its undo before the removal's hop reached io. The undo's add is a direct request and can overtake the remove hop, which waits for the audio thread to apply its transaction. `take_added()` covers remove-then-add only (it cancels a removal that waits); `take_leaving()` then retires the stream of a pending set. Say whether `decide()` must also require the stream in `result.ready`, and whether the add generation in io closes it. Option (a) of the removal route does not close this by itself.
   - **Research first the third way** (Remon, 2026-11-22): the add of an undo also sent as a hop (`after_applied()` on its transaction), so it follows the remove hop through the one FIFO from the audio thread to the delivery thread. Compare the three: `ready` alone, the add generation, the add as a hop. The hop is preferred if it covers the cases (it adds no state); the generation is the fallback. Report its cost: the extra cycle per add, measured on a project load.
3. **What the audio thread reads of a clip today** before io answered its add (the cases note 8 closes), as a list with file and line.
4. **The PoC's findings** (uninitialised members in `TBufferedAudioStream`, `TAudioClipManager` with lists, the N² cases): still there on `rebuild/phase-a`, file and line, or gone.
5. **Which cases need T140,** and which can be tested now with the scheduler, the messenger and pure functions.
6. **Anything that contradicts the end design.** List it, do not resolve it.

## Remon's answers to the first question (2026-11-22)

1. **The fast undo of a removal:** the add as a hop. Every add of readers goes as a hop; the rule is in the contract of the mutation route. The extra cycle is measured on a project load in the step that builds it.
2. **Build on what exists:** `TAudioTrack::apply_clip_mutation()` and `TSheet::create_command_mutate_clips()`; the io route in the command, at sheet level (end design above).
3. **Findings:**
   - the output rate read before the sync check (`TAudioClip.cpp:441`): checked against the TSan night run; if TSan does not report it, the report says why the tests miss it;
   - `m_track` written before a move's commit: into step 7;
   - MoveClip's copy: a copy is an add, so it goes through the mutation route: into step 5;
   - a clip's track set before the mutation (seven places: the factory, crop, split, the copies, the drop, takes, the load; Remon, 2026-11-22): belongs to the AudioClip refactor's agreed step 1, the single creator; once that is done the check in `TAudioTrack::clip_position_changed()` becomes an assert. After step 7 `process()` reads no `m_track`, so it is a GUI-only matter, not a race;
   - a clip of length 0 at the project's close: a corner case, not part of phase B; T200, with T131 (Remon, 2026-11-22).
4. **Class (d)** (MoveClip's copy path apart from its add, a removed track's clips, the others in the report): later, decided by Remon one by one.

## Steps

After Remon's decisions on the first question. One commit per step; each stands on a tested layer below.

1. **The clip-level tests that run without the real track:** the pure decisions (`TMutationReply::decide`, `TTrackMove::plan`) with the PoC's cases (fast undo, undo then redo, a split undone before the reply, a removal of the new clips before the answer). Marked expected to fail until the step that builds them.
2. **`TClipMutation`, `TMutationReply`, `TTrackMove`,** rebuilt from the PoC as pure types in core, with their tests green.
3. **Two sides per track:** `m_scheduledClips` next to `m_clips`; the clip schedule is built from the schedule side. An empty list becomes an assert once every caller is checked.
4. **The io route in `TClipMutationRoute::apply()`** (built in `TSheet`, moved 2026-11-23) on the phase A route: `TIOTransaction::remove_stream()` and the add, both as hops (`after_applied()`), `after_io()` and one transaction per answer; io leaves `attach_to_sheet()`. The project load goes through the same route (moved here from step 5). The extra cycle of the add as a hop measured on a project load.
5. **The use cases, one line each,** moved one or a few per commit: import, delete, split, crop, external processing, MoveClip's copy (an add), and their undo and redo. Every one of them already reaches the route through the mutation command since step 4; this step makes each caller one `TClipMutation` line.
   - Note (Remon, 2026-11-22): `TAudioTrack::clip_position_changed()` checks `m_clips.contains(clip)` because a clip can point to a track it is not on: a split's halves get their track and placement before the mutation adds them, and a removed clip keeps its `m_track` (a clip on the undo stack; MoveClip's copies between the drop and the push). Once no clip changes its position while it points to a track it is not on, the check becomes an assert (`Q_ASSERT(m_clips.contains(clip))`); the assert on `clip->get_track() == this` does not cover it.
6. **Takes:** the GUI side at their start, the schedule side at `takeWritten`. **Waits for the AudioClip refactor** (Remon, 2026-11-22, T204). The take's clip holds a reader from its start, with no file to read, because the clip is the only holder of the relation clip→source that the resources manager, its window and the save read back. Every way to build step 6 on that clip patched the legacy: recording checks in the sheet's route, take-only functions in the sheet, a length-0 rule. Built on the clip as it should be (a reader only once there is a file), step 6 needs no such check: no reader, no stream. Until then two interims stay, named in the code: `TSheet::stream_of()` leaves out a take that records or finishes, and `TRecordingSession::finish_take()` adds the reader directly, so a take plays from `take_written()` before io filled it (note 8's gap for takes). The inventory is in T204.
7. **Move to another track:** one transaction, no io, in `TAudioClipGroup::move_to()` as it is since step 4; no class for it (Remon, 2026-11-22: a move is one transaction already; `TTrackMove` from the PoC is removed, it fixed nothing of the race below). The step is the existing problem (Remon, 2026-11-22):
   1. The race is not the move but `TAudioClip::process()` reading a GUI pointer on the real-time path: `m_track` at `TAudioClip.cpp:437`, `:513`, `:518`. Fixed by design, not by delaying `set_track()`. Then a move is: out of one schedule, into the other, one transaction.
   2. The bus is part of the call graph (decided 2026-11-14): the builder binds each step to its bus, and the step gets it as an explicit argument. Uniform signature, nothing new in `TProcessContext`, no clip context: `int TAudioClip::process(TProcessContext& context, AudioBus* out)`. Until the builder exists, `process_clips()` passes the track's process bus. The return value stays `int`; its meaning is a step 5 question.
   3. Everything else `process()` reads of the clip goes into its `ProcessView` (decided 2026-11-12): the reader, whether it is valid (today the plain bool `m_isReadSourceValid`), its channel count, and the output rate (today `:441`, written by a worker), unless the stream's rate always equals `context.get_sample_rate()` in that cycle; then it comes from the context. Republished where they change: `set_audio_source()`, `take_file_written()`, a seek with a new rate. The rule after step 7: what the audio thread reads of a clip is in its `ProcessView` or comes as an argument.
   4. The mode (downmix a stereo clip on a mono track), routing, not clip state (Remon, 2026-11-23, replacing the interim field of 2026-11-22): a step of the track's call graph. The clips write their channels as they are; a mono track folds its process bus to mono once, after them (`TAudioTrack::fold_process_bus_to_mono()`). The shared render bus stays as it is; a format conversion step (N channels to M) generalises it later, with the builder of the step 5 session.
   5. Before code: every read in `process()` listed with its source (file and line) and where it goes (view, argument, or stays).
   6. Open for Remon (2026-11-23), the output rate (`TAudioClip.cpp:441` before 7a): the stream's rate is not always the context's while it is in sync. A resampler that does not start leaves the reader at its old rate and it plays on (`TBufferedAudioStreamReader.cpp:231-236`, its error state T10). It is written by an io worker at a seek, so the GUI cannot republish it into the view without an event from io. 7a leaves it read from the reader (through the view's reader pointer).
8. **Note 8 enforced:** the audio thread reaches a stream only through the schedule side; `tests/streams/test_stream_rings.cpp` follows the program's route (its audio thread gets the stream from the add's answer).
9. **Contracts:** thread lines on every public function on the path, the comments for borrowed pointers, "What callers may rely on" for the mutation route (every add of readers is a hop; a direct add brings the race back), the two sides and the pure decisions. New and touched headers in Doxygen-light.
10. **The PoC's findings** that the first question confirms, each its own commit or a T task, as Remon decides.

## Tests

As ctest cases where they need no real track; the race cases also under TSan.

| Case | Passes when | Where |
| --- | --- | --- |
| Fast undo of an add | the clip never enters the schedule; its stream leaves io | ctest (pure + scheduler) |
| Undo then redo before the answer | the clip enters once, when its stream is ready | ctest |
| A split undone before the answer | the original stays; the two halves never enter | ctest |
| One set in one cycle | every clip of one mutation enters in the same cycle | ctest (scheduler + messenger) |
| A pure removal | the clip leaves in the caller's transaction; its stream leaves io after applied | ctest |
| Fast undo of a removal | a pure removal, then its undo before the removal's hop reached io: the clip plays again with a ready stream, and no retired stream is ever read | ctest under TSan (scheduler + messenger) |
| A removal with a reply, then an add that brings the stream back | the removal (with `after_io()`) retires the stream at once, a forwarded add brings it back new: the reply names it in finished, the stream is in io again and plays from its new fill; the caller deletes only what it did not add again (first real user: T131) | ctest (scheduler + messenger) |
| Move to another track | one cycle sees it leave the old track and play on the new one; no io request; `process()` reads no `m_track` | Remon, runtime (T140); the reads by review of `process()` |
| Note 8 | the audio thread never reads a stream io has not answered | ctest under TSan (`stream_rings` on the program's route) |
| The seamless split while playing | no gap and no click at the split point | Remon, runtime (T140) |
| Remove while rolling | the clip stops at once, nothing reads a removed stream | Remon, runtime (T140) |
| A take during playback | the take plays after its stop, from `takeWritten` on | Remon, runtime |
| 1000 splits | memory and time per split stay flat | after T131 |

## Not in phase B

- T140 (the real track headless), T131 (freeing clips for good), T177 (the close while a take finishes).
- Seek and `seekFinished` (the transport refactor), the call graph and the RT buffer allocator, the split of branch 3, playing while dragging.
- T199 (stall detection): looked at when a step touches the io queues or the meters, the task updated (Remon, 2026-11-22).

## Report

- At most five lines on top: commits, what needs Remon's decision, what went wrong or is uncertain. Details in `reports/`, linked.
- The commits, one line each.
- The inventory of the first question, with each place's class as it ended up.
- The contracts as written; the new rows in `doc/decisions.md`.
- Remon's runtime list, with what each case checks.
- Small findings as a list; not fixed in phase B.
