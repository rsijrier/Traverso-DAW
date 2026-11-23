/*
Copyright (C) 2005-2019 Remon Sijrier

This file is part of Traverso

Traverso is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA.

*/


#pragma once

#include <QString>
#include <QDomDocument>
#include <QList>

#include <vector>

#include "TClipSchedule.h"
#include "TContextItem.h"
#include "TProcessContext.h"
#include "TRealTimeCallBack.h"
#include "TRealTimeSnapshot.h"
#include "TRealTimeValue.h"
#include "TTimeLineEntityIndex.h"
#include "TTimeRef.h"
#include "TTrack.h"



class TSheet;
class TAudioRecorder;
class TBufferedAudioStreamReader;



// TAudioTrack
//
// What it is for: a track that plays audio clips, and records a take from
// its input when it is armed.
//
// What is in it:
//   - its clips, on two sides: m_clips (GUI thread, the truth, sorted by
//     start) and m_scheduledClips (the clips the clip schedule is made
//     from); the clip schedule m_rtClipSchedule is what the audio thread
//     walks;
//   - its call graph, m_processCallbacks: whom process() calls, the take's
//     recorder while one records, then process_clips();
//   - its audio (gain, mute, pan, plugins) in the node it has from TTrack.
//
// The bus its chain works on (TTrack::m_processBus) is not its own: it is
// the sheet's render bus, shared by every audio track of the sheet in turn
// (the bus's ownership is TSheet's; how a step gets its bus: clip plan step 5).
//
// What the audio thread reads of it: the call graph and the clip schedule,
// both published per transaction; and m_isArmed, still a plain bool (T145).
class TAudioTrack : public TTrack
{
    Q_OBJECT

public :
    using IdTag = AudioTrackTag;

    TAudioTrack(TrackId id, TSheet* sheet, const QString& name, int height);
    TAudioTrack(TrackId id, TSheet* sheet, const QDomNode node);
    ~TAudioTrack();

    // GUI thread. The number of this track's next take, counted and saved
    // with the track. A take that then fails still used its number, so no
    // two takes get the same file name (TTakeName)
    int next_take_number();
    // GUI thread. A take of this track starts (doc/design/audio-recorder.md):
    // its recorder (its take's, TAudioTake) joins the call graph, from the
    // cycle that applies the transaction
    void start_take(TAudioRecorder* recorder, TRealTimeTransaction& transaction);
    // GUI thread. The recording stops: the recorder leaves the call graph,
    // from the cycle that applies the transaction
    void stop_take(TRealTimeTransaction& transaction);
    /// Clips leave and join the track's GUI side (a split, an undo, a move
    /// between tracks). The schedule side follows separately
    /// (add_to_schedule(), remove_from_schedule()).
    /// GUI thread.
    /// @param clipsToAdd borrowed: project lifetime (a clip is freed only
    ///        when the project closes, until T131).
    /// @param clipsToRemove borrowed, as clipsToAdd.
    /// @pre At least one clip to add or to remove (asserts).
    void apply_clip_mutation(const QList<TAudioClip*>& clipsToAdd, const QList<TAudioClip*>& clipsToRemove);
    /// Clips join the schedule side: they play from the cycle that applies
    /// transaction. One new clip schedule in transaction, however many clips
    /// join; a clip already on it stays once. None joins: nothing changes.
    /// GUI thread.
    /// @param clips borrowed: project lifetime.
    /// @pre The GUI side holds each clip (asserts).
    void add_to_schedule(const QList<TAudioClip*>& clips, TRealTimeTransaction& transaction);
    /// Clips leave the schedule side: none plays from the cycle that applies
    /// transaction. One new clip schedule in transaction, however many clips
    /// leave; a clip not on it is ignored. None leaves: nothing changes.
    /// GUI thread.
    void remove_from_schedule(const QList<TAudioClip*>& clips, TRealTimeTransaction& transaction);
    /// Returns whether clip is on the schedule side.
    /// GUI thread.
    bool is_scheduled(const TAudioClip* clip) const;
    /// Returns whether the GUI side holds clip.
    /// GUI thread.
    bool has_clip(const TAudioClip* clip) const;
    /// Returns the clips of a saved track (node), made and attached to the
    /// sheet, on no side yet: the sheet adds all its tracks' clips in one
    /// mutation (TSheet::apply_clip_mutation()). A clip missing from the
    /// project's resources is reported and left out; a clip of length 0 is
    /// left out.
    /// GUI thread, at the load, after set_state().
    QList<TAudioClip*> load_clips(const QDomNode& node);

    // GUI thread. Time searches on m_clips:
    //   get_clip_after():       the first clip that starts after pos
    //   get_clip_before():      the clip with the latest start before pos
    //   get_clip_at_location(): the first clip that covers location
    //                           (start < location < end)
    TAudioClip* get_clip_after(const TTimeRef& pos) const;
    TAudioClip* get_clip_before(const TTimeRef& pos) const;
    TAudioClip* get_clip_at_location(const TTimeRef& location) const;
    // The clip that ends exactly at t, or starts exactly at t, whatever lies
    // between (the index's ending_at(), starting_at())
    TAudioClip* get_clip_ending_at(const TTimeRef& t) const;
    TAudioClip* get_clip_starting_at(const TTimeRef& t) const;

    TSheet* get_sheet() const {return m_sheet;}
    // Its recorder is attached: the audio thread records into it
    bool is_recording_take() const { return m_recorder != nullptr; }
    QDomNode get_state(QDomDocument doc, bool istemplate=false);
    QList<TAudioClip*> get_audioclips() const {return QList<TAudioClip*>(sorted_clips().begin(), sorted_clips().end());}

    // The latest end of the track's clips (GUI side), zero without clips
    TTimeRef get_end_location() const;

    // The range its unmuted clips cover, for an export; false when it has none
    bool get_export_range(TTimeRef& trackExportStartLocation, TTimeRef& trackExportEndLocation);
    bool show_clip_volume_automation() const {return m_showClipVolumeAutomation;}

    int set_state( const QDomNode& node );
    // GUI thread. The channel count, and the call graph with it: a mono
    // track folds its process bus to mono after its clips
    void set_channel_count(int count) override;

    int arm();
    // Also read on the audio thread (process(), the sheet): a plain bool the
    // GUI writes, a race (T145)
    bool armed() T_REALTIME_SAFE;
    // Refused while it records a take (is_recording_take()), the user is
    // told, 0 returned; once the recorder left the track it is harmless
    // (punch-out is T165)
    int disarm();
    void toggle_show_clip_volume_automation();

    // Audio thread, once per cycle from the sheet. Its chain, in order:
    //   1. the render bus silenced, then the call graph (the recorder, the
    //      clips) mixes into it;
    //   2. the pre-fader sends and plugins;
    //   3. pan, fader, the post-fader plugins;
    //   4. mute and solo (the mute ramp);
    //   5. when it gave sound: the meters (unless armed) and the post sends.
    // Returns whether it gave sound
    int process(TProcessContext &context) T_REALTIME_SAFE;

    bool operator<(const TAudioTrack &other) {
        printf("bool operator<(const AudioTrack &other)\n");
        return this->get_sort_index() < other.get_sort_index();
    }

    // GUI thread. One of its clips published a new position: only the clip
    // itself calls it, for its own track (TAudioClip::publish_process_view();
    // clip->get_track() is this track, an assert).
    //
    // What it does:
    //   - a new clip schedule, in the same transaction as the clip's
    //     ProcessView, when the clip is on the schedule side;
    //   - m_clips back in order, unless the clip is being dragged: during a drag
    //     the order waits for the drop.
    //
    // A clip whose track is set but which is not on it yet (a split gives its
    // new clips their placement before the mutation adds them) changes
    // nothing.
    void clip_position_changed(TAudioClip* clip, TRealTimeTransaction& transaction);
    // Which of its clips play changed (a take finished, a drag began or
    // ended): a new clip schedule
    void clip_playability_changed(TRealTimeTransaction& transaction);
    // Audio thread. The call graph's callback for the clips: finds the clips
    // that are due in this cycle (the clip schedule's window) and calls their
    // process(). Each clip still decides its own first and last frame.
    int process_clips(TProcessContext& context) T_REALTIME_SAFE;
    // Audio thread, a step of a mono track's call graph after process_clips():
    // its clips wrote their channels as they are into the process bus; this
    // averages its two channels into both, once for all clips
    // (TClipChannelMix::fold_to_mono()). Returns 0: it gives no sound of its
    // own
    int fold_process_bus_to_mono(TProcessContext& context) T_REALTIME_SAFE;
    // GUI thread. Builds the call graph that process() walks: the recorder
    // while one is attached, then process_clips(). It only answers "whom do I
    // call", so it is rebuilt when the recorder comes or goes, never for a clip
    // (realtime-audio-path.md 2.1).
    void build_process_callbacks(TRealTimeTransaction& transaction);


protected:
    // Refused while it records a take: its recorder reads the bus
    bool add_input_bus(AudioBus* bus) override;

private:
    // The sheet it is on; its render bus is the track's process bus
    TSheet*          m_sheet;

    // GUI thread. The track's clips, sorted by start (equal starts keep their
    // order). This is the truth, the GUI side: the views, the searches, save
    // and export read it. Nothing is played from it.
    TTimeLineEntityIndex<TAudioClip>      m_clips;
    // GUI thread. The schedule side: the clips the clip schedule is made from
    // (build_rt_clip_schedule()), a set. Only clips the GUI side holds come
    // in. The order is the order they came in; TClipSchedule::build() sorts.
    // Borrowed: project lifetime
    QList<TAudioClip*>                    m_scheduledClips;
    // Audio thread. The clip schedule: the clips that can play, made from
    // the schedule side when the transaction commits (build_rt_clip_schedule()). Made
    // once per transaction, however many clips change; the call graph is not
    // rebuilt for it.
    //
    // Lifetime:
    //   - An entry's callback points to its clip. Releasing an old schedule
    //     frees the entries, not the clips.
    //   - That is safe because a clip that was ever on a track is never deleted
    //     before the project closes: undone takes are retired, removed tracks
    //     are kept for undo, and the sheet leaves the device before the close.
    //   - T131 (freeing what leaves the project for good) must keep a grace
    //     period: delete a clip only when the audio thread no longer sees a
    //     schedule with it (track-process-callbacks.md).
    TRealTimeSnapshot<TClipSchedule>  m_rtClipSchedule{[this]() { return build_rt_clip_schedule(); },
                                              std::make_shared<const TClipSchedule>()};
    // GUI thread. The take's recorder while one is attached
    TAudioRecorder*      m_recorder{nullptr};
    // Audio thread. The call graph, built by build_process_callbacks(). The
    // audio thread calls those of the last applied transaction; the
    // messenger's delivery thread frees the old vector. Starts with
    // process_clips() alone
    TRealTimeValue<std::vector<TProcessCallBack>> m_processCallbacks{
        {TProcessCallBack::from_method<TAudioTrack, &TAudioTrack::process_clips>(this)}};

    // Sorted by start
    const std::vector<TAudioClip*>& sorted_clips() const { return m_clips.entities(); }
    // GUI thread, when the transaction commits: the new clip schedule
    std::shared_ptr<const TClipSchedule> build_rt_clip_schedule() const;
    // The one path for a clip that comes, goes, or starts or stops playing:
    // a new clip schedule in the transaction of the user action. (A move
    // goes through clip_position_changed().)
    void clips_changed(TRealTimeTransaction& transaction);

    // How many takes were recorded on it: the number in a new take's name
    int             m_numtakes{};
    // GUI thread writes it; also read on the audio thread (armed(): T145)
    bool            m_isArmed{};
    bool		m_showClipVolumeAutomation{};

    void set_armed(bool armed);
    void init();

public slots:
    TCommand* toggle_arm();

signals:
    void audioClipAdded(TAudioClip* clip);
    void audioClipRemoved(TAudioClip* clip);

    void armedChanged(bool isArmed);
    // start_take() or stop_take(): is_recording_take() answers otherwise now
    void recordingTakeChanged();
};


