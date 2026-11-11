# The audio track's process callbacks (PoC, 2026-11-11)

Branch `track-steps-poc`, on top of `audio-recorder`. Scope:
`TAudioTrack` only. Remon's work order of 2026-11-11 and his answers of
the same day.

## The design

- `TAudioTrack::m_clips` is a plain `QList<TAudioClip*>`, sorted by
  `TSplitableTimeLineEntity::starts_before` (stable), GUI thread only.
  `TRtList` is no longer used by the track.
- `TAudioTrack::m_processCallbacks`, a
  `TRtValue<std::vector<TProcessCallBack>>`, holds what the audio thread
  calls. `process()` walks it without a condition: `processResult |=
  callback(context)`. The message queue worker frees an old vector
  (`TRtSnapshot`), never the audio thread.
- One function builds it:
  `TAudioTrack::build_process_callbacks(transaction)`. In order: the
  attached take's recorder, then every clip that plays, in the clips'
  order. A clip plays when its track is audible (not muted, not muted by
  solo) and `TAudioClip::plays_on_track()`: the clip is not muted, has no
  recorder, and is not dragged without SyncDuringDrag.
- The source of a clip reads from disk exactly while the clip is in the
  process callbacks: the build sets it
  (`TAudioClip::set_source_active()`). The existing active flag of
  `TBufferedAudioStreamReader` stays (Remon, option a);
  `removed_from_track()` still turns it off.
- Who calls the build: `apply_clip_mutation()`,
  `clip_position_changed()`, `attach_recorder()`, `detach_recorder()`,
  `take_file_written()`, the track's `audibleStateChanged` (mute, solo),
  and the clip when whether it plays changes (its mute, `set_as_moving()`,
  `set_audio_source()`). Arm decides nothing in the build: muted and
  armed, the clips are out and the recorder in, as before.
- Stays before the walk: the early return of a muted track that is not
  armed (it skips plugins and sends too). Stays inside a clip's
  `process()`: the time of the cycle, its file not valid (returns 0 now,
  was -1), no channels, gain 0, its mute, its source not active.
- The recorder gets the track's input bus at its creation
  (`TAudioRecorder::create()`) and puts it in the context itself; its
  `process()` returns 0. An input change during a take does not reach that
  take. Input buses live as long as their project (hardware buses are
  deleted at the project's close, after the takes; tracks are not
  deleted).
- A take ends in two transactions, as before: the recorder leaves the
  process callbacks at the stop (`detach_recorder()`), the clip enters
  them when its file is written (`TSheet::finish_take()` calls
  `TAudioTrack::take_file_written()`; later `TRecordingSession`, T136).
- `TRealTimeCallBack` and its aliases live in
  `src/audioruntime/TRealTimeCallBack.h`; its call asserts a bound
  function.

## Behaviour changes

- The source of a take's clip is not active while it records (before: as
  its track's audibility). It has no file until the take is written.

## Not in the PoC

The track's fixed chain (sends, plugins, pan, gain, monitoring) as
process callbacks; bus tracks; `TSheet`; `TRecordingSession`.
