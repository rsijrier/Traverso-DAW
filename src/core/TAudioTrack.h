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

#include "TAudioClipList.h"
#include "TContextItem.h"
#include "TProcessContext.h"
#include "TRealTimeCallBack.h"
#include "TRtValue.h"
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
    // the process callbacks from the cycle that applies the transaction
    void take_file_written(TAudioClip* clip, TBufferedAudioStreamReader* source, TRtTransaction& transaction);
    void apply_clip_mutation(const QList<TAudioClip*>& clipsToAdd, const QList<TAudioClip*>& clipsToRemove,
                             TRtTransaction& transaction);

    TAudioClip* get_clip_after(const TTimeRef& pos) const;
    TAudioClip* get_audio_clip_after(TAudioClip* audioClip) const;
    TAudioClip* get_clip_before(const TTimeRef& pos) const;
    TAudioClip* get_audio_clip_before(TAudioClip* audioClip) const;
    TAudioClip* get_clip_at_location(const TTimeRef& location) const;

    TSheet* get_sheet() const {return m_sheet;}
    QDomNode get_state(QDomDocument doc, bool istemplate=false);
    QList<TAudioClip*> get_audioclips() const {return QList<TAudioClip*>(sorted_clips().begin(), sorted_clips().end());}

    // Return the rightmost AudioClip track end location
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

    // GUI thread, from TAudioClip: the clip was dropped or moved, back in
    // order on the GUI side
    void clip_position_changed(TAudioClip* clip);
    // The clip published its position (TAudioClip::location_set()): the clip
    // list's snapshot in the same transaction
    void clip_position_published(TAudioClip* clip, TRtTransaction& transaction);
    // Whether one of its clips plays changed (a drag began or ended)
    void clip_playability_changed(TRtTransaction& transaction);
    // GUI thread: the call graph process() walks: the recorder while it is
    // attached, then the clip list. It answers "whom do I call" only
    // (realtime-audio-path.md 2.1): rebuilt when the recorder comes or goes,
    // never for a clip
    void build_process_callbacks(TRtTransaction& transaction);


protected:
    void add_input_bus(AudioBus* bus);

private:
    TSheet*          m_sheet;

    // The clips: sorted by start on the GUI side (equal starts keep their
    // order), and the audio thread's side, one step of the call graph.
    // Declared before m_processCallbacks, which starts with its step
    TAudioClipList       m_clipList;
    // GUI thread: the attached take's recorder
    TAudioRecorder*      m_recorder{nullptr};
    // Built by build_process_callbacks(); the audio thread calls those of
    // the last applied transaction, the message queue worker frees the old
    // vector
    TRtValue<std::vector<TProcessCallBack>> m_processCallbacks{
        {TProcessCallBack::from_method<TAudioClipList, &TAudioClipList::process>(&m_clipList)}};

    // Sorted by start
    const std::vector<TAudioClip*>& sorted_clips() const { return m_clipList.index().entities(); }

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


