<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Code built ahead of its users

Code built before it has a caller, on purpose: so later work uses the
mechanism instead of patching around it. Each row names the ticket that
will call it and a limit, a milestone, at which the row is settled: in use,
or the code removed. Status: waiting / in use / removed. A caller only in a
test does not count.

Checked against `master` at `9aa3cdfe` (the merge of `new-ids`), 2026-11-11.

| Concept | Files | Planned user (ticket) | Limit | Status |
|---|---|---|---|---|
| `TObjectPool::find()` (and `find_raw()`): an object by its id | `src/core/TObjectPool.h` | T119: getters by id through the pool | merge of T119 | waiting (callers only in tests) |
| `TObjectPool::remove()` | `src/core/TObjectPool.h` | T119: the state "removed, held by undo" | merge of T119 | waiting (callers only in tests) |
| `InPool` on the tags (peer or part) | `src/core/TObjectIdTags.h`, `src/core/TObjectPool.h` | T119: `find()` reaches every peer by a bare id; today it only guards `add()` | merge of T119 | waiting |
| `AudioMixerTrackTag` (set tag: audio and bus tracks) | `src/core/TObjectIdTags.h` | T95: the `TTrack` split, `TAudioMixerTrack` | merge of T95 | waiting (no id of this tag is used) |
| `owner` attribute in the project file (`TObjectFactory::write_owner()`): written, never read | `src/core/TObjectFactory.h`; writers in `TTrack.cpp`, `TSend.cpp`, `TTimeLineMarker.cpp`, `TAudioClip.cpp`, `TWorkspace.cpp` | T112: the flat project file places objects by their owner | merge of T112 | waiting |
| Reserved numbers without a tag: kinds 11 plugin chain, 12 plugin; curve subtypes 1 gain, 4 automation; the plugin subtypes | `src/core/TObjectIdTags.h`, `doc/design/object-ids.md` | T108: gain curve ids, plugins | merge of T108 | waiting |
| `TProjectFileConversion3To4`: v3 project files to v4 on load | `src/core/TProjectFileConversion3To4.h/.cpp`, `tests/projectfile/` | `TProject::load()` (every v3 file, template and backup) | one release after v4 | in use (temporary by nature) |
| `TObjectPool::id_of()` (an object's id through the pool) | `src/core/TObjectPool.h` | none: every object with an id has `object_id()`; its one user, the owner check, was removed | — | removed (Remon, 2026-11-11) |
| `std::hash<TObjectId>` | `src/support/TObjectId.h` | none: the code uses `qHash`; comes back with a Qt-free library that needs it, as its user | — | removed (Remon, 2026-11-11) |
| `TGainRamp::current()`, `target()`, `frames_remaining()` | `src/dsp/TGainRamp.h` | T43: the fader ramp, which starts from where the gain is | merge of T43 | waiting (callers only in tests) |
| `TTimeLineEntityIndex<Entity>::window(low, high)` (a vector of the entities in a range), `longest()`, `is_empty()`: callers only in tests | `src/core/TTimeLineEntityIndex.h`, `tests/core/test_timeline_entity_index.cpp` | the markers (`TTimeLineMarker`, their lookups), and video and text clips (with `TClip`). Not the snap list (Remon, 2026-11-15) | Remon to set: the old limit was the snap list moving to the index, which is not a user | waiting |
| `TGainSmoother` on several channels: one `start_block()`, then `apply()` (const) on every channel with the same values | `src/dsp/TGainSmoother.h` | T43: the fader's gain, one value for all channels, glides instead of stepping per block; the interface fits (checked on branch `pan-law`, test "one smoother on two channels"). Pan uses one smoother per channel | merge of T43 | waiting (pan uses it per channel; the several-channel use only in a test) |
| `TClipChannelMode::Left` and `Right`: one channel of a clip into both channels of the render bus | `src/dsp/TClipChannelMix.h/.cpp`, `tests/dsp/test_clip_channel_mix.cpp` | T162: the per-clip channel mode as a user setting | merge of T162 | waiting (callers only in tests) |
| `TPanLaw::gains()` for the sends: sends pan linearly today (`TTrack.cpp`, the send loop), with their own pan | `src/dsp/TPanLaw.h` | the rebuilt sends: they call `TPanLaw::gains()` (one law: equal power for mono, balance for stereo; sends were never released, so no old projects to keep) (Remon, 2026-11-13). **No ticket yet** | merge of the sends rebuild | waiting |
| `TClipPlacement` (a clip's place: the edges, the split, `timeline_of()`) | `src/core/TClipPlacement.h/.cpp`, `tests/core/test_clip_placement.cpp` | `TAudioClip::set_placement()`, step 2 of the clip placement work order (`doc/design/clip-placement-work-order.md`) | step 2 of that work order, on `recording-session` | in use (`TAudioClip`, step 2) |
| `TTimeLineEntityIndex<Entity>::after(entity)`, `before(entity)`: the next and previous in the order, also at an equal start | `src/core/TTimeLineEntityIndex.h`, `tests/core/test_timeline_entity_index.cpp` | T170: the keyboard browse between clips, which today searches by time from the clip's start and skips a clip with an equal start | merge of T170 | waiting (callers only in tests) |
| `TClipPosition` (a clip's whole position: its `TLocation` and its source start, one writer) | `src/core/TClipPosition.h/.cpp`, `tests/core/test_clip_position.cpp` | `TAudioClip`'s one position member, step 3 of the timeline contract work order (`doc/design/timeline-contract-work-order.md`) | step 3 of that work order, on `recording-session` | in use (`TAudioClip`, step 3) |
| `TRtAfterRealTime::add(transaction, context, work)`: GUI work after real-time, to its owner (the Hoppy pattern) | `src/audioruntime/TRtAfterRealTime.h/.cpp`, `tests/audioruntime/test_after_real_time.cpp` | the track's add and removal of a clip's stream (`TSheet::add_to_diskio()`, `take_out_of_diskio()`), with the atomic add (design note "clip streams, io-scheduler and atomic adds") | the Foundations release | waiting (callers only in tests; `add_io()` is in use by `TRecordingSession`) |
| The delivery thread's queue of the io scheduler's inbox (`TIOInbox::post_from_delivery_thread()`), taken by the scheduler (`TIOInbox::try_pop()`) | `src/support/TIOMessages.h`, `src/ioscheduler/TIOScheduler.cpp` | `TIOTransaction` sent after applied: the worker (the delivery thread) puts its requests into io's inbox, steps 5 and 6 of the rebuild phase A work order (`doc/work-orders/rebuild-phase-a.md`) | step 6 of that work order, on `rebuild/phase-a` | waiting: its producer since step 6 is `TRealTimeTransaction::after_applied()` (the delivery thread posts an io hop), whose callers are only in tests until step 7 |
| `TIOTransaction` (one set, one reply; `TIOResult`), and under it `add_streams()` with writers and without an answer | `src/ioscheduler/TIOTransaction.h/.cpp`, `src/ioscheduler/TIOScheduler.h/.cpp`, `tests/ioscheduler/test_io_transaction.cpp` | rebuild phase A step 7: the one `add_io` caller (`TRecordingSession::detach_running_takes()`) moved to `after_applied(std::move(ioTransaction))`; phase B: `apply_clip_mutation` | merge of rebuild/phase-a into audio-recorder | waiting (callers only in tests) |
| `TRealTimeTransaction::after_applied()`, both forms (to io, `TIOHandOver`; to an owner), and `TIOTransaction`'s move and `operator TIOHandOver() &&` | `src/audioruntime/TRealTimeTransaction.h/.cpp`, `src/ioscheduler/TIOTransaction.h/.cpp`, `src/support/TIOMessages.h`, `tests/ioscheduler/test_after_applied.cpp` | rebuild phase A step 7: the one `add_io` caller and the six emits after `afterApplied` move to it | merge of rebuild/phase-a into audio-recorder | waiting (callers only in tests) |
