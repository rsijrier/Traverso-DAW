/*
Copyright (C) 2005-2024 Remon Sijrier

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
#include <QList>
#include <QDomDocument>
#include <QDomNode>

#include <memory>
#include <type_traits>

#include "TAudioProcessingNode.h"
#include "TClip.h"
#include "TProcessContext.h"
#include "TRtList.h"
#include "TRtValue.h"
#include "TTimeRef.h"

class TSheet;
class TBufferedAudioStreamReader;
class TAudioRecorder;
class TAudioTrack;
class TWaveform;
class AudioBus;
class TAudioPluginChain;
class TFadeCurve;
class TRtTransaction;

class TAudioClip : public TClip
{
    Q_OBJECT
    // For QML: clip.audio
    Q_PROPERTY(TAudioProcessingNode* audio READ audio CONSTANT)

public:
    TAudioClip(const QString& name);
    TAudioClip(const QDomNode& node);
    ~TAudioClip() override;

    // Its audio: gain, mute, pan and the plugin chain. A clip has a
    // processing node, it is none (T95)
    TAudioProcessingNode* audio() { return &m_audio; }

    QString get_name() const { return m_name; }
    void set_name(const QString& name);

    // Its id is TClip's; a copy is a new clip with its own
    using IdTag = AudioClipTag;
    // Its owner: the track it is on while it is in use, nullptr when on none. A
    // removed clip is on none, also while it keeps its track for undo

    void set_audio_source(TBufferedAudioStreamReader* source);
    // Makes this the clip of a take that is being recorded
    // (doc/design/audio-recorder.md).
    //   - It is saved as a take.
    //   - Its length is what its recorder has captured so far.
    //   - It shows the recording's waveform.
    //   - It is not in the clip schedule while it has the recorder.
    // Called before its source is set: the source has no file until
    // take_file_written(), so there is no file waveform meanwhile.
    void start_take(const TAudioRecorder* recorder);
    // The take's file is written: the clip lets go of its recorder and reads
    // the file through source, whole (TAudioTrack::take_file_written() puts
    // it in the track's clip schedule)
    void take_file_written(TBufferedAudioStreamReader* source);
    // GUI thread: the recorder while the take records or finishes, else nullptr
    const TAudioRecorder* recorder() const { return m_recorder; }
    // GUI thread. Whether the clip belongs in the clip schedule: yes, unless
    // it is being recorded or dragged without SyncDuringDrag. Mute does not
    // count: a muted clip stays in, at gain 0, so its mute ramp can fade it.
    bool is_playable() const;
    // GUI thread. Set by the track: the clip's source reads from disk exactly
    // while the clip can play.
    void set_source_active(bool active);
    int process(TProcessContext &context) T_REALTIME_SAFE;

    void move_to_location(const TTimeRef& location) final;

    bool validate_split_boundary(const TTimeRef& splitLocation) const final;
    TSplitMutationResult calculate_split_mutation(const TTimeRef& splitLocation) final;


    // Creates the fade if the clip has none yet
    void set_fade_in_length(const TTimeRef& length);
    void set_fade_out_length(const TTimeRef& length);
    void set_track(TAudioTrack* track);
    // After set_track() where the clip is placed: its read source into its
    // track's sheet's disk io, its waveform's peak file, the sheet's undo stack
    // for it and its plugin chain
    void attach_to_sheet();
    void reset_fade_in();
    void reset_fade_out();

    void set_selected(bool selected);
    void set_as_moving(bool moving);
    int set_state( const QDomNode& node );

    TAudioClip* create_copy();
    TAudioTrack* get_track() const;
    TSheet* get_sheet() const;
    TWaveform* get_waveform() const {return m_waveform;}
    QDomNode get_state(QDomDocument doc);
    // Create the fade if the clip has none yet, for user actions that give the
    // clip a fade
    TFadeCurve* get_fade_in();
    TFadeCurve* get_fade_out();
    // nullptr if the clip has no fade
    TFadeCurve* get_existing_fade_in() const {return m_fadeIn;}
    TFadeCurve* get_existing_fade_out() const {return m_fadeOut;}
    bool has_fade_in() const {return m_fadeIn != nullptr;}
    bool has_fade_out() const {return m_fadeOut != nullptr;}

    TTimeRef get_source_length() const;
    // The location's length; while growing, what was captured so far past
    // the latency compensation
    TTimeRef get_length() const;
    TTimeRef get_source_start_location() const {return m_sourceStartLocation;}
    TTimeRef get_source_end_location() const {return m_sourceEndLocation;}
    TTimeRef extandable_length_right() const;
    TTimeRef extandable_lenght_left() const;

    uint get_channel_count() const T_REALTIME_SAFE;
    uint get_rate() const;
    uint get_bitdepth() const;
    AudioSourceId get_readsource_id( ) const {return m_readSourceId;}
    TBufferedAudioStreamReader* get_readsource() const {return m_readSource;};

    QDomNode get_dom_node() const;

    bool is_take() const;
    bool is_selected();
    bool is_locked() const {return m_isLocked;}
    bool has_track() const;
    bool is_readsource_invalid() const {return !m_isReadSourceValid;}

    bool operator<(const TAudioClip &other){
        return this->get_location_start() < other.get_location_start();
    }

    bool is_moving() const {return m_isMoving;}

    // The cut between two adjoining clips moves to location: left's right edge
    // and right's left edge together.
    // Why one function: both edges change in one TRtTransaction, so the audio
    // thread gets the cut as one event. Two separate calls could give it a
    // cycle with a gap or an overlap at the cut.
    static void move_shared_edge(TAudioClip& left, TAudioClip& right, const TTimeRef& location);

    // What the audio thread reads of the clip's position: where it is on the
    // timeline, and which part of its source plays.
    //   - Published by publish_process_view(), in the transaction of the user
    //     action.
    //   - process() reads it once per cycle, and nothing else of the position.
    // See realtime-audio-path.md 2.2.
    struct ProcessView
    {
        // On the timeline
        TTimeRef start;
        TTimeRef end;
        // Where start lies in the source
        TTimeRef sourceStart;
    };
    static_assert(std::is_trivially_copyable_v<ProcessView>);

    float calculate_normalization_factor(float targetdB = 0.0);

    void removed_from_track();

private:
    TAudioProcessingNode            m_audio;
    QString                         m_name;
    TRtList<TFadeCurve>             m_fades;
    TAudioTrack*                    m_track;
    TBufferedAudioStreamReader*     m_readSource;
    TWaveform*                      m_waveform{nullptr};
    TFadeCurve*                     m_fadeIn;
    TFadeCurve*                     m_fadeOut;
    // The clip's state as it was loaded, set or saved when the clip is first
    // used; in a document of its own, as the project file's document is gone
    // after the load. The document is declared first, so it goes last
    QDomDocument                    m_domDocument;
    QDomNode                        m_domNode;

    TTimeRef m_sourceEndLocation;
    TTimeRef m_sourceStartLocation;
    // The audio thread's side of the position (publish_process_view())
    TRtValue<ProcessView> m_processView;
    // While its take is recorded: the recorder (owned by the session). It
    // gives the length, in the device's rate, which need not be the source's
    // until the file is read. GUI thread only. While it is set, the clip is
    // not in the clip schedule.
    const TAudioRecorder* m_recorder{nullptr};
    TTimeRef m_sourceLength;

    bool            m_isTake;
    bool            m_isLocked;
    bool            m_isReadSourceValid{false};
    bool            m_isMoving;
    bool            m_syncDuringDrag;

    AudioSourceId m_readSourceId;

    TFadeCurve* create_fade(int fadeType, TRtTransaction& transaction);
    void init();
    void set_source_end_location(const TTimeRef& location);
    void set_source_start_location(const TTimeRef& location);
    void set_track_end_location(const TTimeRef& location);
    void location_set();
    // The position as it is now, to the audio thread (location_set())
    void publish_process_view();
    TTimeRef source_range_length() const {return m_sourceEndLocation - m_sourceStartLocation;}
    // Whether it plays changed: its track publishes a new clip
    // schedule (TAudioTrack::clip_playability_changed())
    void playability_changed();

    friend class TResourcesManager;

signals:
    // The clip's state: its name, or its gain (the node's gainChanged)
    void stateChanged();
    void lockChanged();
    void fadeAdded(TFadeCurve*);
    void fadeRemoved(TFadeCurve*);
    void edgeMoved(bool);

public slots:
    void set_left_edge(const TTimeRef &location);
    void set_right_edge(const TTimeRef &location);
    void toggle_lock();

    TCommand* lock();

private slots:
    void add_fade(TFadeCurve* fade, TRtTransaction& transaction);
    void update_global_configuration();
    void sync_location_to_stream();
};

