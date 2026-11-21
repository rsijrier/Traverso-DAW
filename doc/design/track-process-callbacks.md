# The audio track's process callbacks (PoC, 2026-11-11)

Branch `track-steps-poc`, on top of `audio-recorder`. Scope:
`TAudioTrack` only; for mute also `TAudioClip`, `TTrack` and
`TAudioProcessingNode`. Remon's work order of 2026-11-11 and his answers of
the same day.

## The design

- `TAudioTrack::m_clips` is a plain `QList<TAudioClip*>`, sorted by
  start (stable), GUI thread only. Since `timeline-index` it is a
  `TTimeLineEntityIndex<TAudioClip>`.
  `TRealTimeList` is no longer used by the track.
- `TAudioTrack::m_processCallbacks`, a
  `TRealTimeValue<std::vector<TProcessCallBack>>`, holds what the audio thread
  calls. `process()` walks it without a condition: `processResult |=
  callback(context)`. The messenger's delivery thread frees an old vector
  (`TRealTimeSnapshot`), never the audio thread.
- One function builds it:
  `TAudioTrack::build_process_callbacks(transaction)`: the attached
  take's recorder, then the clips' callback (`TAudioTrack::process_clips()`;
  `timeline-index` step 5, folded into the track 2026-11-13). It answers "whom do I call" only
  (`realtime-audio-path.md` 2.1): `attach_recorder()` and
  `detach_recorder()` call it, nothing else; the vector starts with the
  clips' callback.
- The track holds its clips: on the GUI side a `TTimeLineEntityIndex<TAudioClip>`
  (`m_clips`, sorted by start, the truth), for the audio thread a
  `TClipSchedule` (`m_rtClipSchedule`, built when the transaction commits)
  of the clips that play
  (`TAudioClip::is_playable()`: no recorder, not dragged without
  SyncDuringDrag), searched by time. A clip that comes, goes, moves or
  starts or stops playing republishes the snapshot, once per transaction,
  through one path (`TAudioTrack::clips_changed()`; a move:
  `clip_position_changed()`): (`apply_clip_mutation()`, `TAudioClip::publish_process_view()` through
  `clip_position_changed()`, `clip_playability_changed()`, also when a
  take's file is written). Mute and solo change nothing in it (the mute
  gain, below).
- A clip's source has no active flag any more (Remon, 2026-11-16). The
  flag kept a clip out of the audio before the clip schedule did; since
  then a clip that cannot play is not in the schedule, so its `process()`
  is never called. For the disk I/O the flag only meant "report a full
  buffer": without it a source that leaves the schedule half empty is
  refilled once. A seek reaches every stream of the song, with or without
  the flag.
- Nothing before the walk. Stays inside a clip's `process()`: the time of
  the cycle, its file not valid (returns 0 now, was -1), no channels,
  gain 0.
- The recorder gets the track's input bus at its creation
  (`TAudioRecorder::create()`) and puts it in the context itself; its
  `process()` returns 0. An input change during a take does not reach that
  take. Input buses live as long as their project (hardware buses are
  deleted at the project's close, after the takes; tracks are not
  deleted).
- A take ends in two transactions, as before: the recorder leaves the
  process callbacks at the stop (`TAudioTrack::stop_take()`), the clip
  enters the clip schedule when its file is written
  (`TRecordingSession::finish_take()`, through the take's clip creator:
  `TAudioClip::take_file_written()`, then
  `TAudioTrack::clip_playability_changed()`).
- A clip outlives every snapshot that holds it, but nothing in the clip
  list makes that so: a snapshot's entry points to its clip, and releasing
  the snapshot frees only the entry. It holds because a clip that was ever
  in a list is never deleted before the project closes (undone takes are
  retired in `TResourcesManager`, removed tracks are kept for undo, the
  sheet leaves the device before the close). T131 (freeing what leaves the
  project for good, not at its close) must keep a grace period: delete a
  clip only once the audio thread no longer sees a snapshot with it. A
  case to keep in mind: `TSheet::drop_empty_take()` puts the take in the
  snapshot and takes it out again within one GUI call, two transactions.
- `TRealTimeCallBack` and its aliases live in
  `src/audioruntime/TRealTimeCallBack.h`; its call asserts a bound
  function.

## Mute and solo as a gain (Remon, 2026-11-11)

- Mute and solo are a value, never a structural change: a toggle sets a
  gain target, nothing is rebuilt, no source is turned off.
- The mute lives in `TAudioProcessingNode`, the audio of a track (every
  `TTrack`) and of a clip: its target and its ramp; `set_muted()` and
  `set_muted_by_solo()` set the target themselves, no connect. The track
  tells its node its solo (`TTrack::set_muted_by_solo()`,
  `set_solo()`); a clip has no solo. The node offers `apply_mute_gain(context,
  bus)` (on every channel of the bus) and `mute_silences_cycle()` (only
  the clip asks, to skip its mix); where they are called stays with the
  owner. Bus tracks
  (also the song's and the project's master) call it after their
  post-fader plugins, as audio tracks (T142).
- `TGainRamp` (`src/dsp/TGainRamp.h`) holds the ramp: 20 ms from 0 to 1
  (`TDeclick`, `src/dsp/TDeclick.h`), across cycles. Its state is a linear position;
  only `apply_ramp()` turns it into the gain, a smoothstep
  (`x * x * (3 - 2 * x)`, 0 and 1 stay exact); a new target while it
  ramps turns the position around from where it is; at its end the gain
  is the target exactly. It is keyed on the audio cycle (`TProcessContext::get_cycle()`,
  `TAudioDevice`'s cycle count): a cycle that does not follow the one of
  its last use means there was no audio in between (the first cycle, a
  stopped transport, a clip out of range, a clip back by undo, a seek
  (tracks are not processed while it seeks)), and the gain is at the
  target at once, so a track or clip loaded muted is silent from its
  first cycle.
- The target is a `TRealTimeAtomic<float>` (`TRealTimeValue.h`), set on the GUI
  thread: `(muted || mutedBySolo) ? 0 : 1`. The audio thread alone writes
  the current gain.
- The track's mute point: after the post-fader plugins, before the
  meters and the post sends, one place in `process()`. The pre-fader
  sends and the plugins run on a muted track too.
- The clip's mute: after its fader, before it mixes into the track; it
  replaces the clip's hard mute check. A muted clip keeps reading from
  disk (correctness over disk and CPU); turning its source off is the
  future structural switch.

## Behaviour changes

- The source of a take's clip is not active while it records (before: as
  its track's audibility). It has no file until the take is written.
- A muted track's clips play into its pre-fader sends (before: skipped).
- A muted clip reads from disk (reverses 76ca2324).
- A recorder runs whenever it is attached; a muted track disarmed during
  a take no longer loses the take's frames (a fix, see
  `doc/decisions.md`).

## Not in the PoC

The track's fixed chain (sends, plugins, pan, gain, monitoring) as
process callbacks; process callbacks for bus tracks (their mute is in:
they ramp through the node, T142); `TSheet`; `TRecordingSession`.
