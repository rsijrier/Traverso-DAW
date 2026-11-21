<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Work order: rebuild phase A, the foundation

Nov 20, 2026 · @Remon

## Before you start

Read first: `CLAUDE.md`, `doc/decisions.md`, `doc/design/principles.md` (with the real-time vocabulary from the rename), and the doc "Rebuild: atomic add on audio-recorder (decisions so far)". This work order builds the foundation those decisions describe.

- **Branch:** `audio-recorder`, after the rename, built on its own branch rebuild/phase-a (from 88cec204, in its own worktree). It goes into audio-recorder once phase A is reviewed and accepted, before phase B starts.
- **What phase A is:** new routes and API, every existing caller moved over, and the guarantee at project close. The atomic add itself (track sides, `apply_clip_mutation`, takes into the schedule, move) is phase B, not here.
- **The reference:** the PoC, `poc/atomic-add` at `071b6138` (renamed; tags `poc-atomic-add-tested` and `poc-atomic-add-measured`). Read it for how the scheduler's sets and replies work. Do not copy it: phase A replaces its API. Its tests are few: of the eight cases in its test table only one passed as a real test, so phase A builds them.
- **Commits:** one per step. A commit needs Remon's "akkoord diff" on that step's diff; an OK on a plan is not one.
- **The check before a commit depends on what the commit changes** (Remon, 2026-11-21):
  - docs or comments only: no build;
  - mechanical (a rename, includes, a file move, compiler-guided call-site changes): compile everything, test targets included, no ctest run;
  - behaviour or threads: compile, and ctest with Clang;
  - every night: GCC, the sanitizers and the race tests on the head.

  A mechanical diff that contains any change of logic is a behaviour change: the report says so, and it gets the check for behaviour.
- **One heavy job at a time** on the 16 GB laptop: no build, ctest or sanitizer run while another session builds or the night run runs.
- **No push.**
- **When it is done:** every step below is committed, the tests in the last section pass under TSan (with only the existing `race:queued_activate` suppression), and `TRtAfterRealTime` is gone. A finding after that goes to the findings list, not into phase A.

## End design

When phase A is done, the code reads like this. The example is the stop of the takes; every route has the same shape.

```cpp
// GUI thread. The whole life of stopping the takes: rt -> after applied -> io -> after io
void TRecordingSession::end_takes()
{
    TRealTimeTransaction transaction;                        // gui -> rt
    TIOTransaction endInputs(*m_services.ioScheduler);
    for (const std::unique_ptr<TAudioTake>& take : m_running) {
        if (take->is_ended()) {
            continue;
        }
        m_services.stopTake(take->track(), transaction);     // rt: the recorder leaves its track
        take->end();
        endInputs.end_input(take->writer());                 // io: collected, not sent yet
    }
    endInputs.after_io(this, [this](const TIOResult& result) {   // io -> gui, one reply
        for (const TIOStream* writer : result.finished) {    // done and out of io
            finish_take(writer);                             // a named function: no second nesting; it reads the writer
        }
    });
    transaction.after_applied(std::move(endInputs));         // io once rt let go; empty: nothing
}
```

- **`TRealTimeMessenger`** is the transport for everything that crosses threads. It has the inbox and the outbox of the io scheduler. Its delivery thread, `TRealTimeMessenger::DeliveryThread`, is nested and private.
- **`TIOTransaction`** collects io requests for one scheduler and is sent as one set, with one reply.
- **`TRealTimeTransaction::after_applied()`** takes an io transaction (with `std::move`) or an owner with a closure. One destination per call. A transaction may carry several calls, also from transactions that joined it; the outermost sends them all once it is applied. A transaction without changes still waits one cycle.
- **`TIOTransaction::after_io(owner, closure)`** brings the reply back to the owner, as a queued Qt call made by the messenger: the one Qt boundary. It is optional.
- **Io is woken by delivery** into its inbox, not by the audio thread's tick alone.
- **A writer leaves io by itself** once its input ended, its ring is empty and its file is closed, or on a write error. The reply says so; the owner deletes it only after.
- **A project close** ends running takes itself and goes on when no takes are left, without blocking the GUI thread. `TRecordingSession::close()` is gone.
- **`TRtAfterRealTime`** is gone. Every former caller uses `after_applied()`.

## Principles

1. **The route is written at the caller.** Whoever starts a route writes every hop of it in one function: the transaction, `after_applied`, the io transaction, `after_io`. The workers (audio thread, delivery thread, io) know nothing of the route.
2. **One destination per hop.** Each after\_applied call goes to an io transaction or an owner, never both. Several calls on one transaction are fine; the two forms of the API enforce one destination per call. The messenger's thread frees and delivers; it runs no domain code. Its name says so: TRealTimeMessenger::DeliveryThread (decided 2026-11-20; it replaces the name Worker everywhere in this work order, also in step 8).
3. **The reply brings the request back.** No table of pending requests at the caller. The owner reads the GUI when the reply arrives, not when it asked.
4. **Every crossing between threads goes through the messenger.** The only queued Qt call is the messenger's delivery to the GUI. The one known exception is seekFinished, until the transport refactor; the contract names it. Io and audioruntime stay Qt-free; the queue type lives in `support`.
5. **One SPSC queue per producer and consumer.** A second producer on a queue is a bug, as found before (the empty wake event in the wrong queue).
6. **At most one level of nesting,** where the route waits for a reply. A hop that starts a new route calls a named function.
7. **Empty is nothing.** An empty transaction does nothing and is not sent. The scheduler's API asserts on an empty list, and never gets one.
8. **A precondition is an assert.** A failure in normal use (a write error, a file that cannot be read) is returned and reported, never a silent early return.
9. **Only what the audio thread touches must be real-time safe.** The audio thread's queues are lock-free and allocation-free; the outbox from io to the delivery thread may be an ordinary queue.
10. **The names are those of the rename** and of `principles.md`: transaction, change, after applied, after io, messenger, Hoppy. "Step" only for io work.

## Mechanical: do it yourself

- Moving a caller from `TRtAfterRealTime::add` or `add_io` to `after_applied()`, when the inventory (the first question) puts it in a class Remon accepted.
- Includes, forward declarations, file moves that follow a class.
- Compiler-guided call-site conversions.
- Record each choice that is yours in `doc/decisions.md`, one line with its reason. A mechanical consequence gets at most a line in the report.

## Ask first, with options, advice and consequence

- **Threads:** which thread runs what, who owns a queue, who may produce into it, how io is woken.
- **A new type, interface or base class** beyond `TIOTransaction`, the inbox and outbox, and the queue type in `support`.
- **Public API of a library:** the scheduler's requests (for example `end_inputs`), its signals, what `TIOResult` holds.
- **Behaviour that changes,** also in an edge case: a close with a take still finishing, a write error while recording, SIGTERM, a reply that arrives after its owner is gone.
- **A caller that does not fit** one of the two destinations, or does domain work on the delivery thread today.
- **An interim state** that deviates from the end design.
- **Before you add mechanism:** how does the existing code already do this? The messenger's queues, the scheduler's sets (the PoC's FillSet) and its reply are there to reuse.

## First question: research only, no code

Report at most five lines on top, details in `reports/rebuild-phase-a-2026-11-20.md`.

1. **Every caller of `TRtAfterRealTime::add` and `add_io`** on `audio-recorder`: file and line, what it does on the delivery thread, and where its work goes. Put each in one class:
   - (a) frees only: stays inside Hoppy, no destination;
   - (b) goes to an owner: `after_applied(owner, closure)`;
   - (c) goes to io: `after_applied(std::move(ioTransaction))`, with which request;
   - (d) fits none: domain work on the delivery thread, or two destinations. List these separately; Remon decides each.
2. **Every crossing between threads that does not go through the messenger today:** every `Qt::QueuedConnection`, `QMetaObject::invokeMethod` with another thread's object, and signal emitted from a non-GUI thread, in `src/` outside `sheetcanvas/`. Per case: from which thread to which, and what it carries. At least these are known: the scheduler's add reply and `seekFinished`, the writer's `fileFinished`, peak builds, `_bufsize_callback()` from a JACK thread, `TAudioRecorder::finished`.
3. **The io scheduler's intake today:** how a request from another thread gets in, who consumes it, and what wakes the scheduler thread. Confirm that nothing ticks it after `disconnect_from_audio_device()`.
4. **Macro commands:** does `TUndoCommand` with child commands open one outer transaction? If it does, two removals in one macro would call `after_applied` twice on one transaction.
5. **Opening a new recording:** is the writer prepared in io before the recorder writes into its ring?
6. **Anything in the code that contradicts the end design.** List it, do not resolve it.

The close-fix research (`reports/writer-exit-and-close-2026-11-18.md` and its patch) is input: read it first, and do not repeat what it already found.

## Steps

After Remon's decisions on the first question. One commit per step, in this order; each layer stands on a tested layer below. From step 7 on the order is 7, 9, 7b, 8, 10, 11 (Remon, 2026-11-21).

1. **The scheduler-level risk tests,** with real threads and under TSan: remove a stream from a pending set, rule 4 (a later add cancels an asynchronous removal), an add then a remove before the reply. Port the PoC's scheduler tests as they are. They may be marked expected to fail until step 2 is in. The clip-level tests (fast undo of a clip, undo then redo, a split undone before the reply, one set in one cycle, the seamless split, the remove while rolling, 1000 splits) belong to phase B.
2. **The PoC's scheduler part, rebuilt here:** sets with one reply each, asynchronous removal, rule 4, the `std::vector` API, with the PoC at `071b6138` as reference. The blocking removals in `~TAudioClip` and `~TSheet` stay, as listed exceptions with their reason, until T131.
3. **The queue type in `support`,** Qt-free, with its own test. Reuse the messenger's existing lock-free queue; do not write a new one.
   - **Then the messenger's own queues move to `TRealTimeQueue`** (added 2026-11-20), so there is one wrapper over the moodycamel queue. Behaviour unchanged, plus the measurement: a high-water mark and a counter of failed or waiting pushes per queue in `TRealTimeQueue`, and in the messenger the highest number of messages the audio thread applied in one cycle.
4. **The io inbox and outbox in the messenger,** one SPSC queue per pair (GUI to io, delivery thread to io, io to delivery thread). Every request to the scheduler goes through it: adds, removes, `end_inputs`, idle tasks, groups. Delivery wakes the scheduler thread. Tests under TSan: order kept, nothing lost, io woken without a tick.
   - **Then, as its own small step: a stream without channels never enters the scheduler** (Remon, 2026-11-20). `add_stream()` and `add_streams()` assert a channel count above 0 instead of returning silently, and `add_streams()` loses its path that counts such a stream as ready at once. The caller leaves such a stream out, as it already leaves out a reader whose file could not be opened: the project's silent reader (`TResourcesManager::get_silent_readsource()`, used by `TAudioClipFactory::create_silent()` for Insert Silence). On this branch that caller is `TAudioClip::attach_to_sheet()`; in phase B it is `streams_of()`, so a silence clip joins the schedule in the caller's swap without an io hop.
   - **Then, as its own step: one io scheduler at application level** (Remon, 2026-11-20). Created next to the messenger and handed to its users; the scheduler's priorities exist already, so this is a merge, not a rewrite. Writers rank above readers in it if that is possible now (otherwise one priority for both, for now). One owner creates, in this order, the messenger, the scheduler (wired to its three queues, ownership C) and the audio device, so that destruction in reverse order is the shutdown in the order of the flow: the audio device (the audio thread ends), the scheduler, the messenger. With the audio thread gone, the messenger may free what was never applied (with step 7's batch destructor). Two steps if the old accessors can stay as thin forwarders: the owner first, the users second. No measurements in phase A.
5. **`TIOTransaction`** over the set from step 2: collect, send as one set at the end of its scope or when moved into `after_applied`, one reply; an empty one does nothing.
6. **`TRealTimeTransaction::after_applied()`** with its two forms. Each call is one hop; the outermost transaction collects the calls of transactions that joined it (a `CommandGroup`, a hold) and sends them once it is applied. Test the destructor order, and two calls from joined transactions.
7. **Move the emits to the messenger:** the six emits after `afterApplied` on the delivery thread (transport stopped and started, prepare recording, recording state, buffer underrun, PipeWire latency) and `pcpairRemoved` go to the messenger's one delivery. The one caller of `TRtAfterRealTime` (`add_io` in `TRecordingSession::detach_running_takes()`) moves in step 9, where `end_input` becomes an io request anyway; no interim form that step 9 removes again (Remon, 2026-11-21). The delivery keeps the order in which the audio thread made its messages (Remon, 2026-11-21, after the check that it does not today: the delivery thread drains the applied messages before the audio thread's own posts, so a post of cycle N could come after the reply of a batch of cycle N+1, and a project or a driver is deleted without waiting for the delivery):
   - **One queue** from the audio thread to the delivery thread, for the replies of the messages it applied and for its own posts; it is that queue's one producer, so the delivery is in the order of the pushes by construction.
   - **A reply never drops.** The audio thread takes a GUI message only when the queue's free room is larger than the reserve for its own posts ("look, then take", the rule of 2026-11-20); otherwise it leaves it for the next cycle, never skipping one. Its own posts may use the reserve; only a full queue drops one, counted, as now. One queue of 9216 with a reserve of 4096 (the two queues of before, 5120 and 4096).
   - **A message from the audio thread to an object** (the five emits) names the object: the delivery thread posts its call to the object itself, so a call posted before the object's delete is dropped by Qt. Only for messages from the audio thread, where no `QPointer` can exist.
   - **`pcpairRemoved`** (a GUI post): the JACK driver keeps a `QPointer` to itself, made on the GUI thread; its `afterApplied` posts a queued call to the messenger, which reads the `QPointer` on the GUI thread.
   - **Deleting a project or a driver** waits for the delivery of what the audio thread made before it took the object out, so the delivery thread never reads an object that is gone. `remove_client()` stays synchronous: after `wait_until_changes_applied()` it also waits until the delivery thread has delivered everything the audio thread pushed up to then (a count of pushed against delivered). The same wait guards deleting a driver after the audio thread stopped. An asynchronous close, if ever, belongs to step 10.
   - **Test:** a sheet's post made in a cycle before the batch that removes it is delivered before that batch's reply.
8. **Nest the delivery thread** as `TRealTimeMessenger::DeliveryThread`, private. No `QThread` subclass and no `moveToThread()` (Remon, 2026-11-20): the thread has no slots and no event loop (`run()` is its own loop), so moving it to itself only changes its affinity, which is what made the round's assert race, and `quit()` does nothing. It is made as the scheduler makes its own, `QThread::create([this] { run(); })`; the round's assert compares `QThread::currentThread()` with `m_thread.get()`; `quit()` in the destructor goes. The labels in `log_measurement()` name the delivery thread: "delivery thread to io" and "io to delivery thread" (Remon, 2026-11-20), and "audio to delivery thread" for the audio thread's two queues.
9. **Writers leave io by themselves.** The one caller of `TRtAfterRealTime` moves here: `TRecordingSession::detach_running_takes()` ends its writers' inputs with an io request in the real-time transaction's `after_applied()`, instead of `add_io` (Remon, 2026-11-21). `end_inputs` makes the writer due itself, as if it were a tick: a wake alone does not give a writer its last step. The writer's step reports "done" (a small struct, not a special value of an int); the scheduler takes it out and replies; the owner deletes it only after. A write error: the writer's failure is a second latest value next to the captured length, which the session reads each GUI tick. The session then ends that take through the normal stop route; the writer leaves and the normal reply comes.
7b. **`TRtAfterRealTime` goes,** after step 9 has moved its one caller; its tests go or move. A batch's destructor only frees and never runs a continuation (Remon, 2026-11-20): what was never applied can then be freed at the stop. Part of its acceptance: `messenger_stop_dead` passes under ASan, without a suppression (since step A, ASan reports the batch that was never applied as a leak). Note (Remon, 2026-11-21): since step 6 such a batch may hold an io request (`TIOHandOver`), which audioruntime cannot free: it does not know the request's type. And (Remon, 2026-11-21): `TRtAfterRealTime::add()` posts its work with a raw pointer to its context from the worker (`QMetaObject::invokeMethod(context, ...)`); every caller moved in this step goes through `after_applied(owner, closure)`, the guarded form (the closure checks the owner's `QPointer` on the GUI thread, posted to the messenger), and none keeps the raw pattern.
10. **The project close and the take's save: one close path, asynchronous** (design of Remon, 2026-11-21; it replaces the blocking wait for the writers and "the close stays blocking" of the same day). The GUI thread never waits for a disk: slow storage may make Traverso slower, never freeze it.
    - **The question before the close:** a close the user starts asks first, while a recording rolls: "Recording is running. Stop recording and close?" (Stop and close / Cancel). One function in `TProjectManager`, at the entry of each user path before it does anything: `exit()`, `close_current_project()`, `load_project()` (before its `new TProject`), `remove_project()` (for the current project) and `restore_project_from_backup()` (its save before the close becomes the close's own save). Cancel starts nothing. `is_save_to_close()` and its refusal go: the close path never refuses. SIGTERM and SIGHUP never ask.
    - **The start:** the closing state begins, with what follows the close (nothing, a load, a removal, a restore, quitting). Record mode goes off. Each sheet that records stops its transport and calls `end_takes()` directly, as `seek_finished()` does: the takes detach in one real-time transaction and their end set goes after applied, as at a stop. Then the GUI thread returns to its event loop. `end_takes()` may come twice (the close calls it, then `transportStopped`); the second call finds only ended takes and does nothing, by design.
    - **The takes finish as at a stop:** each end set's reply runs `finish_take()`, one function, no split and no flag: the take becomes playable (its file opened, `take_written`, peaks, its reader into io). A write failure's event comes as at a stop (step 9): the take ends and the user is told which file is incomplete.
    - **"No takes left":** the autosave leaves `finish_take()`. One handler of "no takes left" (`TProject`, on its sessions' `takesChanged`, when no sheet has unfinished takes) decides in one place: while closing the close goes on, otherwise the autosave. With takes on two sheets the autosave comes once, after the last.
    - **The close goes on** at "no takes left" (at once when no take ran): its own save per the save policy ("save", or the "ask" question; without questions "ask" is "save"), so it never saves against "ask"; `projectLoaded(nullptr)`, the peak builds cancelled, `set_project_closed()` with `remove_client()` as below, `deleteLater()` as now; then what follows the close.
    - **While takes finish** the main window is disabled (`setEnabled(false)`); a close without takes does not grey it. Qt refuses all its input then (the canvas, menus, action shortcuts, the docks, its child dialogs); the GUI keeps painting and says what it waits for ("Closing: finishing N takes", updated on `takesChanged`). Core tells the window through one signal, `TProjectManager::closingTakesLeft(int count)` (Remon, 2026-11-21): `TMainWindow` disables itself while the count is above 0 and shows the text; 0 means the close goes on. The window's close button still reaches `closeEvent()`: quitting during a close.
    - **Joining:** a second close joins the close that runs; quitting and SIGTERM/SIGHUP join it and replace what follows it with quitting: the application stops. `Traverso::close_without_questions()` loses its 20 ms re-check and its own stop.
    - **The callers** that assume the project is gone after the close get what follows it as the close's continuation: `load_project()` (the new project after the close), `remove_project()` (the files removed after it), `restore_project_from_backup()` (the copy and the load after it), `exit()` (`QApplication::exit()` after `deleteLater()`, so the deferred delete runs before `exec()` returns). The dialogs that chain work after a load or a removal (`NewProjectDialog`, `OpenProjectDialog`, `RestoreProjectBackupDialog`) take it from `projectLoaded` and `projectsListChanged`; a failure after the close becomes a message. `load_renamed_project()` is called inside the project's own function: safe while the project lives until `deleteLater()`, if that function touches nothing after the call.
    - **`TRecordingSession::close()` goes,** with its call in `~TSheet`; `~TSheet` asserts that its session has no takes. Nothing is queued to a session when it is deleted: the close went on only after every reply ran.
    - **`remove_client()` waits for its own removal** (`TAudioDevice`): a member counter that the delivery thread raises and a member wake it then signals, through a third form `after_applied(counter, wake)`; `remove_client()` waits while the counter is below its target, with no timeout; then `wait_until_delivered()`, then `set_connected(false)`. Its `wait_until_changes_applied()` loop goes. The wait is bounded by audio cycles, not by a disk. The old loop in `TProject::disconnect_from_audio_device()` (`msleep`, `qFatal` after one second) goes with it.
    - **Dead code goes:** `TSheet::remove_audio_source_from_diskio(TBufferedAudioStreamWriter*)` (no caller), `TProjectManager::scheduled_for_deletion()`, `delete_sheet()` and `m_deletionSheetList` (no caller).
    - **To decide in this step** (Remon, 2026-11-21): whether leftovers in the inbox at the messenger's `stop()` need freeing (this step makes io empty at the close); how the io request in a batch that was never applied is freed (step 6: audioruntime does not know its type).
    - **Not covered by the disabled window** (Remon, 2026-11-21):
      - **The session manager's `commitData()`** (logout) saves nothing itself any more: the logout is a quit; it starts the close or joins the one that runs (quitting wins), and the close saves per its policy. Decided (Remon, 2026-11-21): when the session manager allows interaction (`QSessionManager::allowsInteraction()`), the same question as a user quit; otherwise as SIGTERM, no question. While takes finish, the session manager could end the application after `commitData()` returns: with interaction, `commitData()` cancels the logout (`manager.cancel()`) and tells the user "Takes are still being saved; log out again when this is done"; without interaction it starts or joins the close and nothing more (a later SIGTERM joins it; a hard kill loses the takes' last part).
      - **Dialogs with their own event loop get the main window as parent.** Parentless today: `QInputDialog::getDouble(0, ...)` (normalise, `TraversoCommands.cpp:749`), `QFileDialog::getSaveFileName(0, ...)` (`SpectralMeterView.cpp:445` and `:494`, `MarkerDialog.cpp:457`), `QInputDialog::getItem(0, ...)` (`SpectralMeterView.cpp:486`), `QMessageBox::...(0, ...)` in `CDWritingDialog.cpp:369`, `:559`, `:567`, `OpenProjectDialog.cpp:257`, `WelcomeWidget.cpp:161`, `ProjectManagerDialog.cpp:369`, `NewProjectDialog.cpp:450`. In core, where the main window is not known: `TProject.cpp:1110` (the rename's notice), `TProjectManager.cpp:165` (the close's "ask" question) and `TInformUser.cpp:126`, `:137` (the stalled audio thread); `TProject.cpp:846` and `:1644` go in this step.
      - **How core reaches the user,** decided (Remon, 2026-11-21): core opens no dialogs itself; `TInformUser` is core's one route to the user, and its GUI side shows every box with the main window as parent. The notice at `TProject.cpp:1110`, the "ask" question at `TProjectManager.cpp:165` and the two boxes in `TInformUser.cpp` go through it. A question's answer comes back to the caller through that route (the close goes on with it).
      - **After every event loop of a dialog that is followed by work on the project, a `QPointer` to the project is checked** before going on; when the project went, the code logs it and does nothing on it. The `exec()` calls followed by project work: `AudioClipExternalProcessing.cpp:58`, `TMainWindow.cpp:1458` (import clips), `TMainWindow.cpp:1640` (add a child session), `TTrackView.cpp:150` (add a plugin); the static dialogs above that are followed by project work: the normalise, `SpectralMeterView.cpp:486`/`:494`, `MarkerDialog.cpp:457`, `TProject.cpp:1110` (then `load_renamed_project()`). The 40 static `QMessageBox` calls with a parent are checked the same way when built. A dialog of the main window that is open when a close starts is disabled with the window while takes finish; when the application quits, `QApplication::exit()` ends its event loop too, and the check above applies.
      - **A transport start from a JACK master** reaches the sheet (`TSheet.cpp:795`): record mode off at the close's start makes it record nothing.
11. **Contracts:** "What callers may rely on" in `TIOScheduler.h` (the PoC's section, plus the writer rule and the listed exceptions), and the same for `TIOTransaction`, `after_applied` and the messenger. The class comment of `TRealTimeMessenger` starts with "The postman between threads. Hoppy is the route a transaction takes with it."

## The lifetime of a TIOTransaction

Decided by Remon, for `after_applied` and the contracts. `TIOTransaction` follows the existing pattern of `TRealTimeChangeBatch`: made on the GUI thread, only pointers travel through the messenger and the audio thread, freed off the audio thread. No new mechanism, and no allocation or free on the audio thread.

Nothing that holds lists goes into a closure that passes the audio thread. `TRealTimeClosure` and `TAfterAppliedClosure` hold at most three pointers inline and are trivially copyable; a `TIOTransaction` goes through them as its request and that request's inbox (`TIOHandOver`, two pointers), never by value. No `std::function` or `std::move_only_function` on that path: neither guarantees that it does not allocate.

Two lifetimes, written into the contract of `TIOTransaction` as they are here:

1. **The transaction itself:** created on the GUI thread, which collects its requests. Moved into `after_applied()`, it becomes one request there, on the GUI thread (`TIOScheduler::wrap()`; a `TIOHandOver`, the request and its scheduler's inbox), and the moved-from transaction is empty and sends nothing. The request passes the audio thread as a pointer, inside the real-time transaction's batch; after applied, the delivery thread posts it into io's inbox; io frees it once it took it, as every request. Changed by Remon on 2026-11-21 (before: the delivery thread puts the requests into the inbox and frees the transaction), for this reason: the reply's QPointer to its owner and a writer's rings must be made on the GUI thread, so the request is made there and not on the delivery thread. A batch that is never applied (at the stop) holds a request that audioruntime cannot free (steps 7 and 10).
2. **The set and its reply:** io owns the set while it runs; when the set is done, its result goes with the `after_io` closure through io's outbox back to the delivery thread; the delivery thread posts the closure to the owner (the one queued Qt call), then frees the set; the closure runs on the GUI thread and is destroyed there. If the owner is gone, Qt drops the call, and the closure is destroyed on the GUI thread as well.

A case in the code that does not fit these two lifetimes goes to Remon with options before it is built.

## Tests

All as ctest cases. The race cases also under TSan, with only the existing `race:queued_activate` suppression; the scheduler tests also under ASan.

| Case | Passes when |
| --- | --- |
| Remove from a pending set | the set's reply counts the removed stream as done; nothing leaks |
| Rule 4 | an add after an asynchronous removal of the same stream keeps it in io |
| Add then remove before the reply | the reply comes once; the stream is out of io |
| Messenger to io | requests arrive in posting order, none lost, io woken without an audio tick |
| Io to owner | the reply arrives in the owner's thread; with the owner gone, it is dropped and nothing leaks |
| Empty transactions | an empty io transaction sends nothing; the scheduler never sees an empty list |
| Destructor order | an io transaction moved into `after_applied` reaches io only after the real-time transaction is applied |
| Joined transactions | two `after_applied` calls from joined transactions both arrive, after the outermost is applied |
| Writer leaves by itself | input ended, ring drained, file closed, out of io, then the reply; deleting the writer in the reply is safe while the scheduler runs on |
| `end_inputs` after the disconnection | the writer gets its last step without a tick |
| Close while finishing | the file holds every written frame and a valid header |
| Close while recording | the take is ended first, its file is complete, then the close's save |
| Close with no takes | the close goes on at once, the window is not disabled |
| Write error while recording | the take ends through the stop route, the user is told, other takes go on, the close completes |
| Quit during a close | the running close completes with its takes, then the application stops; no second close |
| Cancel at the close question | nothing starts: the recording rolls on, the project stays |
| Logout during a close | `commitData()` saves nothing; the close completes with its own save, then the application stops |
| A dialog open when a close starts | the dialog has the main window as parent; after its event loop the code finds the project gone through its `QPointer`, logs it and touches nothing of it (clean under ASan) |

## Report

- At most five lines on top: what is done (commits), what needs Remon's decision, what went wrong or is uncertain. Details go to `reports/`, linked.
- The commits, one line each.
- The inventory of the first question, with the class of each caller as it ended up.
- The contracts of `TIOScheduler`, `TIOTransaction`, `after_applied` and the messenger, as written.
- The new rows in `doc/decisions.md`.
- Small findings as a list; do not fix them in phase A.
