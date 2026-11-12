<!--
SPDX-FileCopyrightText: 2026 Remon Sijrier
SPDX-License-Identifier: GPL-2.0-or-later
-->

# Multiple transports (design, 2026-10-26)

**Status: reference, not a leading design.** This document is not built
against. It is consulted when a new design choice is made: a choice that
makes a multi-transport implementation significantly harder is put to the
user before it is taken. Section 9 lists what main must keep open.

Decisions are the user's (2026-10-26); open points are marked **Open**.
Written against `origin/master` 6dc4fe2 (Remon) and `ben/master` 6f4a1f9
(https://github.com/benjie-git/traverso). Reviewed against the code by the
Fable reviewer on 2026-10-26: the picture of main is accurate; the
findings that matter are noted where they apply.

## 1. Goal

Ben's "live playhead": a second play position that rolls on its own and
plays to its own output, while the cue position is used to listen, seek
and edit. The concept stays and the feature is to land in Traverso. Its
ownership changes (section 3).

What matters now: no design choice in main may stand in the way of this
feature (section 9).

## 2. Ben's implementation, as reference

How it works:

- A `PlayheadId` (`CuePlayhead`, `LivePlayhead`) is passed down the
  process path: `Project::process()` runs `render_pass()` once per
  playhead, `Sheet::render_pass(PlayheadId, nframes)`,
  `AudioTrack::process(nframes, playhead)`,
  `AudioClip::process(nframes, playhead)`,
  `Track::process_send(..., playhead)`.
- Every clip has two read sources: `m_readSource` and `m_liveReadSource`.
  The clip picks one by the id.
- `ReadSource` stores its own `m_playhead` and asks for its position via
  `m_clip->get_sheet()->get_render_location(m_playhead)`. `DiskIO`
  branches on `source->get_playhead()` for seek and resync.
- The live position lives in the session next to the cue one:
  `m_liveFramePosition`, `is_live_transport_rolling()`,
  `start_live_transport()`.
- Routing: the live bus is a post send of the master out bus track.
  `Track::process_send()` filters by playhead and by bus flags
  (`is_live_output()`, `is_internal_bus()`): live buses get the live pass,
  internal buses both passes, hardware buses the cue pass.
- Outputs: JACK gets extra ports (`live_playback_1-2`) on the same client.
  Other backends get a second output device (`LiveOutput`,
  `BufferedLiveOutput` with rings, backends for CoreAudio, PortAudio and
  PipeWire). The PipeWire one is a second `pw_stream` with its own
  thread loop, targeted at a chosen sink.

What is good and stays (as behaviour, not as code):

- each play position needs its own read streams;
- live keeps rolling during a cue seek;
- live starts from the cue position (Ben's "v1 manual-move policy");
- a transport's readers are inactive while it does not roll;
- clips the live position reaches are locked against editing
  (`lock_clips_reached_by_live()`), unlocked when live stops; a clip the
  user unlocks during a run is not locked again;
- the mix topology is the same for both passes;
- live is the master mix at another position;
- JACK ports as the live endpoint.

What does not:

- The id is a switch: every layer that gets it branches on it or picks
  one of two fields. A third position means touching every layer again.
- Clock drift with a second device is not solved: the ring has no drift
  compensation, so it underruns or overruns in time. The PipeWire live
  stream forces quantum and rate (`FORCE_*`, `LOCK_*`) on the graph of the
  second device, which other programs there notice.
- `processPlugins = (playhead == CuePlayhead) && !is_live_transport_rolling()`:
  the cue pass loses its plugins as soon as live rolls.
- Live is silent for a clip while it is moved (`m_isMoving`).
- `AudioDevice::set_live_output_bus()` waits at most 100 × 20 ms, then
  goes on: a use-after-free risk.
- It is built on the old `DiskIO` / `ReadSource`, which main replaced by
  `TIOScheduler` and `TBufferedAudioStreamReader`. Merging means porting.

## 3. The principle

A parameter that is passed through layers and, where it arrives, only
selects (an `if`, or one of two fields) means the state lives in the wrong
place. The id says *which* context it is; the receiver needs *the*
context: the position, the stream, the destination. Pass that and the
branches go.

In Ben's branch the id is consumed in clip, audio track, bus track, fade
curve, `process_send()`, `ReadSource`, `DiskIO` and both `render_pass()`
functions: one cause.

## 4. Decisions

1. **State per play position lives in a transport object**, not in the
   domain objects. Clip, track, bus and reader do not know how many
   transports exist.
2. **The process path gets everything that differs per pass from the
   render pass context** (`TProcessContext`): the position, the
   rate and buffer size, the buses, whether the pass may record, whether
   it feeds meters; later the read stream lookup and the route table. No
   code in the process path asks the sheet, the project or the device for
   the transport.
3. **`TTransport` owns a `TIOGroup` by value**; the group is not extended
   into a transport. The group stays the contract with the scheduler:
   atomics, no Qt, no dependency on core. The transport is the only
   writer of its group. The scheduler already runs several groups
   independently (two-group tests in `tests/ioscheduler`).
4. **Read streams belong to the transport**: a map clip → reader. A
   transport makes its readers when it starts rolling and drops them when
   it stops; a late start costs one seek. Readers follow clip changes
   (add, remove, move, new source) on the GUI thread, with `add_stream()`
   / `remove_stream()` on the transport's own group.
5. **Live is the master mix at another position.** The topology (track →
   bus tracks → master) is shared; only the endpoint differs per
   transport. The destination of a send is resolved through the pass:
   `pass.route(send->get_bus())`.
6. **Clock drift is a property of the endpoint, not of the ownership**,
   and is left to the audio server where there is one (section 7.3).
   **Open** (O1): not tested.
7. **Recording**: the recording session (takes, undo, discard) stays with
   the sheet. Only the transport that records (cue) gets passes that may
   record.
8. **Clip locking** from Ben is policy and is kept; it does not depend on
   who owns the streams.
9. **Names** as in section 8.

## 5. What main already has

- `TProcessContext` is the pass context: `TAudioClip::process()`
  takes its position from `get_start_location()` /
  `get_end_location()` and renders into `get_ringbuffer_read_bus()`. It
  asks the sheet for the curve scratch buffer, not for time. The step from
  transport to pass is in one place: `TProject::process()` →
  `processData.set_start_location(get_transport_location())`.
- The scheduler passes the position to the streams: `disk_state(transportLocation)`
  and `TIOStream::StepInfo` (`transportLocation`, `seekLocation`). The
  reader has no back pointer to clip or sheet.
- `TIOGroup` is already a transport towards the scheduler: own position,
  own seek (one at a time), playing, recording, idle limit. Streams join a
  group with `add_stream(stream, group)`; `seekFinished(group)` reports per
  group.
- No `get_transport_location()`, `is_transport_rolling()` or
  `is_recording()` of the sheet in the process path of clip, track and
  reader. Two device reads remain (`TSheet.cpp` sample rate,
  `TBufferedAudioStreamReader.cpp` buffer size).

A second pass is a copy of the pass with another start location;
`TAudioClip::process()` stays as it is, except for the reader (section 6)
and recording (decision 7).

## 6. `TTransport`

### 6.1 Where the transport state is now

- `TSession`: `m_transportRolling`, `m_transportLocation`,
  `m_seekTransportLocation`, `m_rtTransportPosition`,
  `m_heardPositionEstimator` (+ `m_heardPosition*`), signals
  `transportStarted`, `transportStopped`, `transportLocationChanged`;
  `set_transport_location()` forwards to `m_parentSession`.
- `TSheet`: `m_isSeeking`, `m_transportLocateRequested`,
  `m_transportStopRequested`, `m_resumeTransport`, `m_runStartPending` /
  `m_rtRunStart`, `m_ioGroup`, `rt_inititate_seek()`,
  `initiate_seek_start()`, `seek_finished()`,
  `start_transport_rolling()`, `stop_transport_rolling()`,
  `transport_control()`; the recording state runs through these.
- `TSheet::m_audiodeviceClient`: never registered with the device, but
  the handle `transport_start/stop/locate(client)` address. With JACK the
  request reaches every sheet through the project's client, and the
  "ready" answer is overwritten per sheet, so only the last one counts.
- The device-params seek after a rate or buffer size change, and the
  saved `transportlocation`.
- `TTransportControl` (audioruntime): the transport request the device
  and the JACK driver pass to the clients.
- `TTransport` (core): the command context (start, to start, to end,
  skip).

Because there is no transport object, Ben had to put the live state next
to the cue state in the session: the same smell as `m_liveReadSource`,
one layer up.

### 6.2 The cut

Per transport:

- location, rolling, the seek state (requested, running, target, locate,
  stop), run start;
- its `TIOGroup`;
- its handle towards the device (the client, or a request handler);
- the published position and the heard position estimate;
- the signals started, stopped, location changed;
- later: its readers (decision 4), its route table (section 7), its
  per-pass state such as gain ramps (section 9.3).

Stays with the sheet:

- the recording session (takes, undo, `discard_last_recording()`); the
  transport asks it through two hooks: "may I roll?" and "seek finished,
  before resume";
- tracks and clips, snap list, work location;
- which transport records (cue).

The project fans `TTransportRequest` out and ANDs the readiness of the
transports it reaches. The recorded policy is that JACK drives the cue
transport of the active song (`diskio-app-wide.md` §11).
`TTransportCommands` (now `TTransport`) acts on the active transport.

Child sessions (a sheet acting as folder) point to the transport of their
parent instead of forwarding calls to it.

### 6.3 Sketch

```cpp
class TTransport : public QObject
{
    Q_OBJECT
public:
    // Audio thread, every pass it rolls
    void advance(nframes_t nframes, uint rate);   // location, group, publish
    // GUI thread
    void request_seek(TTimeRef location);         // -> m_ioGroup.request_seek()
    void start();                                 // -> m_ioGroup.set_playing(true)
    void set_records(bool records);               // -> m_ioGroup.set_recording()

signals:
    void started();
    void stopped();
    void locationChanged();

private:
    void on_seek_finished(TIOGroup* group);       // group == &m_ioGroup

    TIOGroup            m_ioGroup;                // by value
    TTimeRef            m_location;
    TTimeRef            m_seekLocation;
    std::atomic<bool>   m_rolling, m_seeking, m_locateRequested, m_stopRequested;
    TRtTransportPosition        m_published;
    TTransportPositionEstimator m_heard;
};
```

Rules:

- The transport calls `add_group()` before its streams come and
  `remove_group()` after they went, the order the scheduler asks now.
- A transport does not advance while its own group seeks
  (`TIOGroup::set_transport_location()` asserts it).
- The idle limit belongs to the disk, not to the transport: the sheet sets
  the same value on the group of every transport; the scheduler takes the
  lowest.
- `TIOGroup`'s documentation changes from "one song (a sheet)" to "one
  transport of a song". Its code does not change.

## 7. Routing and endpoints

### 7.1 Route table

```cpp
void TTrack::process_send(TSend* send, const TProcessContext& pass)
{
    AudioBus* receiver = pass.route(send->get_bus());
    if (!receiver) {
        return;
    }
    // mix as now
}
```

`process_send()` gets the pass instead of `nframes` (12 call sites).
`route()` is a table of the transport:

- internal bus → the same bus (both passes);
- hardware output, including the JACK software master bus → cue: the same
  bus; live: the live endpoint, or none.

Direct sends from a track to a hardware output are dropped in the live
pass (live is the master mix, decision 5).

### 7.2 What the passes share

- Scratch buffers (`m_processBus` of tracks and bus tracks,
  `m_clipRenderBus`) are cleared and filled per pass. The passes run one
  after the other, so this works. Anything that reads them after the
  cycle sees the last pass.
- Meters and monitors: the VU monitors are fed inside the pass
  (`TAudioTrack::process`, `TBusTrack::process`); the correlation and
  spectral meters run in `TProject::process()` on the master's process
  bus. A second pass must not feed them: from the first second pass on,
  only the cue pass feeds them (a flag on the pass).
- Plugins carry state (reverb tails, filter memory) and cannot be shared
  between two positions. From the first second pass on: the live pass
  without plugins, the cue pass unchanged (unlike Ben). Later: plugin
  instances per transport.

### 7.3 Endpoints and clock

- **Other channels of the same device** (or extra ports on the same JACK
  client): same clock, no drift, no ring. The live pass writes into those
  playback channels. Support this first.
- **A second device through an audio server**: PipeWire puts devices with
  different clocks in one graph; one drives, the other follows with rate
  matching. With pipewire-jack, Ben's JACK ports linked to a second device
  should then not drift, without code in Traverso. With jackd, `zita-j2a`
  does the same outside Traverso. macOS: an aggregate device with drift
  correction. **Open** (O1).
- **A second device without a server** (ALSA direct, PortAudio on
  Windows): a ring with adaptive resampling in Traverso, or live is not
  supported there. That is a choice, not a solution.

### 7.4 PipeWire driver: from device to graph

`TPipeWireDriver` now behaves as a sound card: two channels (`FIXME`),
FL/FR, a playback and a capture `pw_stream` with `AUTOCONNECT`,
`supports_software_channels()` false, quantum and rate forced and locked.

Graph based means the JACK model:

1. `pw_filter` instead of `pw_stream`: mono float ports at the graph rate,
   no adapter (an adapter channel-mixes extra channels).
2. Ports per bus ("Master L/R", "Live L/R", capture);
   `supports_software_channels()` true; the bus configuration sets the
   channel count, not the hardware.
3. One node, one clock: all its ports follow one driver; a second device
   linked to it becomes a follower.
4. Links: the user (qpwgraph), WirePlumber for master and the user for
   live, or Traverso itself (registry, links stored per project, restored
   on load and hotplug). The last is most work.
5. Rate and quantum: following the graph is friendlier than forcing, but
   the engine relies on a fixed buffer size (O2).

Until then, the JACK driver over pipewire-jack is the bridge.

## 8. Names

| Now | What it carries | Name |
|---|---|---|
| `TTransport` | command context: play/stop, to start/end, skip | `TTransportCommands` |
| (new) | location, rolling, seek, may record, IO group, device handle, published and heard position, signals | `TTransport` |
| `TProcessCallBackData` | the context of one render pass | `TProcessContext` (renamed 2026-10-26, user; `TRenderPass` dropped) |
| `TTransportControl` | request from device/driver to the clients: state, location, slave, realtime; the sheet answers ready | `TTransportRequest`; `transport_control()` → `handle_transport_request()` |
| `get_ringbuffer_read_bus()` | the bus the clip renders into | `clip_render_bus()` |
| `get_ringbuffer_write_bus()` | the captured audio the clip hands to the writer; reading clears it | `take_capture_bus()` |

The `TTransport` class name is a key of the shortcut registry
(`metaObject()->className()`) and appears in
`tests/shortcut-parity/legacy-resolution-table.txt`; user shortcuts and
keymaps are keyed by command name, so they do not change.
`TProjectManager::m_transport` is dead and goes with the rename.

Kept: `TIOGroup` (seen from the scheduler: streams that seek together and
share a position), `TTransportPosition`, `TRtTransportPosition`,
`TTransportPositionEstimator`, `TPlayHeadView` (the view of a transport's
position), `PlayHeadMove`, `TSheet` (Traverso's word for a song; renaming
it is a product choice).

"Playhead" stays the user's word in the UI ("live playhead"): the user
sees the line, not the mechanism. Transport is the mechanism: the tape
machine moves the tape, the head reads where it passes. Cue and live come
from broadcast: two machines with the same material at different
positions.

`TSession` carries five things: transport state, view state (`m_hzoom`,
scroll bars, track heights, temp follow), the track tree with the mixer,
work cursor and snap list, and the child session hierarchy. A new name
does not fix that; a split does. Transport state goes to `TTransport`,
view state to a view model (with the QML migration). Name the rest after
the split (`TArrangement` is a candidate). **Open** (O4).

Avoid `TTransportControls` next to `TTransportControl`.

## 9. What main must keep open

1. `TProcessContext` stays the only source of time in the process
   path. Nothing in clip, track, curve or plugin asks the sheet, the
   project or the device for the transport, the rate or the buffer size.
   What differs per pass goes into the pass.
2. Recording belongs to the pass: `TAudioClip::process()` decides on
   `m_recordingStatus == RECORDING`; a live pass must not run
   `process_capture()`. Add "this pass may record" to the pass now
   (always true).
3. `m_readSource` is the last per-position state in the clip. Add nothing
   to clip, track or bus that depends on the previous cycle (a gain ramp
   from the last value, a cache of the last position). **Gain ramps**
   (the open click-free mute/solo/fader task) keep their state per
   transport, in or reached through the pass, even while there is one
   transport. Curves and fades take start and end location as arguments,
   which is safe.
   **Dropped** (Remon, 2026-11-11): the two passes per cycle are dropped,
   a track is never walked by two passes; the mute and solo ramp keeps its
   state in the track's or clip's `TAudioProcessingNode` (`TGainRamp`).
4. More readers per source must stay possible: no "one reader per source"
   assumption in `TResourcesManager`, no back pointer from reader to clip.
5. **Most important**: when touching the seek/play/record state machine in
   `TSheet` / `TSession`, gather it in one place, even with one instance.
   That place becomes `TTransport`.
6. The destination of a send is resolved in `TTrack::process_send()` only;
   no direct writes to hardware buses elsewhere.
7. Meters and monitors are fed inside the pass and do not read scratch
   buffers after the cycle.
8. Do not use the name `TTransport` for anything else (section 8).
9. QML: the playhead cursor binds to a transport object, not to sheet
   properties.

## 10. Steps

0. **Test** (O1): Ben's branch, JACK driver on pipewire-jack, live ports
   linked to a second device, `pw-top` shows one driver and rate matching
   on the follower, ten minutes without clicks.
1. Rename `TTransport` → `TTransportCommands`, drop the dead
   `TProjectManager::m_transport`. Own commit: shortcut table and keymaps.
2. Rename `TTransportControl` → `TTransportRequest`; the project ANDs the
   readiness of the sheets. Own commit.
3. Extract `TTransport` with one instance. No behaviour change;
   `TSession` / `TSheet` forward to it; cross-thread plain members move
   unchanged (fixing them is a step of its own). Touches the recording
   flow (`doc/design/recording-session.md`): nothing else in the same
   change, and not at the same time as the `TRecordingSession`
   extraction.
4. `TProcessContext` (renamed 2026-10-26), with the "may record" and
   "feeds meters" flags, rate and buffer size from the pass, and the bus
   getter renames.
5. Readers owned by the transport (decision 4). Splits the reader's two
   roles: source record (file, id, XML state, waveform) and stream (ring,
   group).
6. A second transport, the route table, an endpoint on the same clock,
   live pass without plugins and without meters. Clip locking. A natural
   step for Ben.
7. Plugins and meters per transport.
8. Graph based PipeWire driver.
9. Split `TSession` (with the QML migration).

## 11. Open points

- **O1** Drift: does PipeWire rate-match a second device linked to
  Traverso's ports (step 0)? Does `node.group` work for a stream targeted
  at another device?
- **O2** The engine relies on a fixed buffer size (`TAudioDevice::run_cycle()`
  processes whole buffer-size chunks only; rings and slots are sized by
  it). A graph that changes the quantum needs the device to accumulate or
  split cycles, or the quantum stays locked.
- **O4** The name of what remains of `TSession` after the split.
- **O6** Editing while live plays, beyond locking: moving, splitting,
  deleting a clip inside the live window; what the user may do and hears.
- **O7** Export in main does not render yet. Proposal: export as a
  transport of its own, non real time, so it does not touch cue.
- **O8** Transports and time domains: `doc/design/diskio-app-wide.md` and
  the album decision (2026-10-21) say one transport per playing domain
  (album or song). Ben's live needs two positions in one domain. Does live
  roll over the album in album mode? The 2026-10-21 decision is rewritten
  when step 3 starts.
- Is a second transport's position saved with the project?
