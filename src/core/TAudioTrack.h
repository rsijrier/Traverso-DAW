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
#include "TRtSnapshot.h"
#include "TRtValue.h"
#include "TTimeLineEntityIndex.h"
#include "TTimeRef.h"
#include "TTrack.h"



class TSheet;
class TAudioRecorder;
class TBufferedAudioStreamReader;



class TAudioTrack : public TTrack
{
    Q_OBJECT

public :
    using IdTag = AudioTrackTag;

    TAudioTrack(TrackId id, TSheet* sheet, const QString& name, int height);
    TAudioTrack(TrackId id, TSheet* sheet, const QDomNode node);
    ~TAudioTrack();

    // A clip for a take at the transport location, on this track and its
    // sheet but not in its clips yet; nullptr when the track does not record
    // (not armed, or no input bus: the user is told). fileName: the take's
    // file, without its extension
    TAudioClip* new_take(QString& fileName);
    // A take of this track (doc/design/audio-recorder.md): its recorder, which
    // the session owns, is in its process callbacks from the cycle that applies the
    // transaction
    void attach_recorder(TAudioRecorder* recorder, TRtTransaction& transaction);
    // The recording stops: the recorder leaves the process callbacks, from the cycle that
    // applies the transaction
    void detach_recorder(TRtTransaction& transaction);
    // The take of clip is written: the clip reads it through source and is in
    // the track's clip schedule from the cycle that applies the transaction
    void take_file_written(TAudioClip* clip, TBufferedAudioStreamReader* source, TRtTransaction& transaction);
    void apply_clip_mutation(const QList<TAudioClip*>& clipsToAdd, const QList<TAudioClip*>& clipsToRemove,
                             TRtTransaction& transaction);

    // GUI side, searches on the clips' index (m_clips): the first clip
    // starting after pos; the clip with the latest start before pos; the
    // first clip covering location (start < location < end)
    TAudioClip* get_clip_after(const TTimeRef& pos) const;
    TAudioClip* get_clip_before(const TTimeRef& pos) const;
    TAudioClip* get_clip_at_location(const TTimeRef& location) const;
    // The neighbours in the order, not a time search
    TAudioClip* get_audio_clip_after(TAudioClip* audioClip) const;
    TAudioClip* get_audio_clip_before(TAudioClip* audioClip) const;

    TSheet* get_sheet() const {return m_sheet;}
    QDomNode get_state(QDomDocument doc, bool istemplate=false);
    QList<TAudioClip*> get_audioclips() const {return QList<TAudioClip*>(sorted_clips().begin(), sorted_clips().end());}

    // The latest end of the track's clips (GUI side), zero without clips
    TTimeRef get_end_location() const;

    bool get_export_range(TTimeRef& trackExportStartLocation, TTimeRef& trackExportEndLocation);
    bool show_clip_volume_automation() const {return m_showClipVolumeAutomation;}

    int set_state( const QDomNode& node );

    int arm();
    bool armed() T_REALTIME_SAFE;
    int disarm();
    void toggle_show_clip_volume_automation();

    int process(TProcessContext &context) T_REALTIME_SAFE;

    bool operator<(const TAudioTrack &other) {
        printf("bool operator<(const AudioTrack &other)\n");
        return this->get_sort_index() < other.get_sort_index();
    }

    // GUI thread, from TAudioClip::publish_process_view(): the clip
    // published its position (also during a drag with SyncDuringDrag): a
    // new clip schedule in the same transaction, and back in order on the
    // GUI side unless it is being dragged (the order waits for the drop). A
    // clip that is not (yet) on this track, e.g. while a split prepares its
    // new clips, changes nothing
    void clip_position_changed(TAudioClip* clip, TRtTransaction& transaction);
    // Which of its clips play changed (a take finished, a drag began or
    // ended): their sources and a new clip schedule
    void clip_playability_changed(TRtTransaction& transaction);
    // Audio thread: the call graph's callback for the clips. Calls process() of
    // every clip whose range meets this cycle's
    int process_clips(TProcessContext& context) T_REALTIME_SAFE;
    // GUI thread: the call graph process() walks: the recorder while it is
    // attached, then process_clips(). It answers "whom do I call" only
    // (realtime-audio-path.md 2.1): rebuilt when the recorder comes or goes,
    // never for a clip
    void build_process_callbacks(TRtTransaction& transaction);


protected:
    void add_input_bus(AudioBus* bus);

private:
    TSheet*          m_sheet;

    // GUI thread: the clips, the truth, sorted by start (equal starts keep
    // their order)
    TTimeLineEntityIndex<TAudioClip>      m_clips;
    // Audio thread: the clips that play, as entries {start, end, process()},
    // built from m_clips when the transaction commits (build_rt_clip_schedule());
    // once per transaction however many clips change, the call graph is not
    // rebuilt for it.
    //
    // Lifetime: an entry's callback points to its clip, and releasing an old
    // snapshot (the message queue worker does) frees only the entries, not
    // the clips. Nothing ties a clip's life to the snapshots that hold it:
    // it holds because a clip that was ever on a track is never deleted
    // before the project closes (undone takes are retired, removed tracks
    // kept for undo, the sheet leaves the device before the close). T131
    // (freeing what leaves the project for good) must keep a grace period:
    // a clip may only be deleted once the audio thread no longer sees a
    // snapshot with it (track-process-callbacks.md).
    TRtSnapshot<TClipSchedule>  m_rtClipSchedule{[this]() { return build_rt_clip_schedule(); },
                                              std::make_shared<const TClipSchedule>()};
    // GUI thread: the attached take's recorder
    TAudioRecorder*      m_recorder{nullptr};
    // Built by build_process_callbacks(); the audio thread calls those of
    // the last applied transaction, the message queue worker frees the old
    // vector
    TRtValue<std::vector<TProcessCallBack>> m_processCallbacks{
        {TProcessCallBack::from_method<TAudioTrack, &TAudioTrack::process_clips>(this)}};

    // Sorted by start
    const std::vector<TAudioClip*>& sorted_clips() const { return m_clips.entities(); }
    // GUI thread, when the transaction commits: the snapshot of the clips
    // that play
    std::shared_ptr<const TClipSchedule> build_rt_clip_schedule() const;
    // The one mutation path of a clip coming, going or starting or stopping
    // to play: the sources, and a new clip schedule in the transaction of
    // the user action (a move: clip_position_changed())
    void clips_changed(TRtTransaction& transaction);
    // A clip's source reads from disk exactly while the clip plays. Interim:
    // moves to the I/O scheduler's active sources later (doc/decisions.md)
    void set_sources_active();

    int             m_numtakes{};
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
};

class TBounceTrack : public TAudioTrack
{
    Q_OBJECT

public:
    using IdTag = BounceTrackTag;

    TBounceTrack(TrackId id, TSheet* sheet, const QString& name, int height);
    ~TBounceTrack();

    // Audio thread: its input bus silenced, while it is not armed
    // (TSheet::process())
    void silence_input() T_REALTIME_SAFE;

private:
    // The bounce track owns its input bus: the master out sends to it
    AudioBus* m_bounceInputBus{nullptr};
};


