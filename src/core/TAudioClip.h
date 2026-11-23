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

#include <type_traits>

#include "TAudioProcessingNode.h"
#include "TClip.h"
#include "TClipPlacement.h"
#include "TClipPosition.h"
#include "TProcessContext.h"
#include "TRealTimeList.h"
#include "TRealTimeValue.h"
#include "TTimeRef.h"

class TSheet;
class TBufferedAudioStreamReader;
class TAudioRecorder;
class TAudioTrack;
class TWaveform;
class AudioBus;
class TAudioPluginChain;
class TFadeCurve;
class TRealTimeTransaction;

// TAudioClip
//
// What it is for:
//   A piece of an audio file placed on a track's timeline: where it plays,
//   which part of the file, and how loud (gain, mute, pan, fades, plugins).
//
// Where it comes from:
//   - Made by an import, a split, a copy, a recording (a take) or a project
//     load; kept by the TResourcesManager, which retires it on undo instead
//     of deleting it.
//   - A GUI-thread object. The audio thread reaches it only through the
//     track's clip schedule (TClipSchedule), which calls process().
//
// What the audio thread reads of it:
//   - its position through m_processView (ProcessView, published per user
//     action), never m_position;
//   - its fades (m_fades), its node (m_audio) and its read source.
//     The last two are still plain GUI fields: T145 (the gain), T146 (the
//     source), clip plan step 5 (m_track); doc/status.md.
class TAudioClip : public TClip
{
    Q_OBJECT
    // For QML: clip.audio
    Q_PROPERTY(TAudioProcessingNode* audio READ audio CONSTANT)

public:
    TAudioClip(const QString& name);
    TAudioClip(const QDomNode& node);
    ~TAudioClip() override;

    // Its audio: gain, mute, pan and the plugin chain. The clip owns a node;
    // it is not one itself (composition, T95)
    TAudioProcessingNode* audio() { return &m_audio; }

    QString get_name() const { return m_name; }
    void set_name(const QString& name);

    // Its id is TClip's; a copy is a new clip with an id of its own
    using IdTag = AudioClipTag;

    // The file it reads, through a stream reader (the disk side of playback).
    // The placement stays as it is: the reader is given it. A caller that
    // wants the whole file says so with set_placement()
    void set_audio_source(TBufferedAudioStreamReader* source);
    // Makes this the clip of a take that is being recorded
    // (doc/design/audio-recorder.md).
    //   - It is saved as a take.
    //   - Its length is what its recorder has captured so far.
    //   - It shows the recording's waveform.
    //   - It is not in the clip schedule while it has the recorder.
    // Called before its source is set: the source has no file until
    // take_file_written(), so there is no file waveform meanwhile.
    void become_take(const TAudioRecorder* recorder);
    // The take's file is written.
    //   - The clip lets go of its recorder and reads the whole file through
    //     source.
    //   - Its track's clip schedule takes it in after this, in the same
    //     transaction (the take's clip creator, TSheet::recording_services()).
    void take_file_written(TBufferedAudioStreamReader* source);
    // GUI thread. Its take records: the recorder runs
    bool is_recording() const;
    // GUI thread. Its take stopped recording and its file is being completed
    bool is_take_finishing() const;
    // GUI thread. Whether the clip has something to play: a valid reader
    // with channels. A clip of silence (the project's silent reader) or one
    // whose file cannot be read has none
    bool has_sound() const { return m_isReadSourceValid && get_channel_count() > 0; }
    // GUI thread. Whether the clip belongs in the clip schedule: yes when it
    // has sound (has_sound()), unless it is being recorded or dragged without
    // SyncDuringDrag. Mute does not count: a muted clip stays
    // in, at gain 0, so its mute ramp can fade it.
    bool is_playable() const;
    // Audio thread, called by the track's clip schedule when the cycle meets
    // the clip: reads its frames, applies its fades, gain and mute ramp, and
    // mixes them into out. What it reads of the clip is its ProcessView; it
    // reads nothing of its track. out: borrowed, for the call (the track's
    // process bus, until the call graph's builder binds each step to its
    // bus). Returns 0 when it gave no sound
    int process(TProcessContext& context, AudioBus* out) T_REALTIME_SAFE;

    void move_to_location(const TTimeRef& location) final;

    bool validate_split_boundary(const TTimeRef& splitLocation) const final;
    TSplitMutationResult calculate_split_mutation(const TTimeRef& splitLocation) final;


    // Creates the fade if the clip has none yet
    void set_fade_in_length(const TTimeRef& length);
    void set_fade_out_length(const TTimeRef& length);
    // The track it is on, nullptr when on none. A removed clip is on none, also
    // while the undo history still names its track
    void set_track(TAudioTrack* track);
    // After set_track(), once the clip is placed, it joins its sheet:
    //   - its read source joins the sheet's disk I/O;
    //   - its waveform prepares its peak file (needed before it is seen);
    //   - it gets the sheet's undo stack and its plugin chain the sheet.
    void attach_to_sheet();
    void reset_fade_in();
    void reset_fade_out();

    void set_as_moving(bool moving);
    int set_state( const QDomNode& node );

    TAudioClip* create_copy();
    TAudioTrack* get_track() const;
    TSheet* get_sheet() const;
    TWaveform* get_waveform() const {return m_waveform;}
    QDomNode get_state(QDomDocument doc);
    // For user actions that give the clip a fade: creates it if the clip has
    // none yet
    TFadeCurve* get_fade_in();
    TFadeCurve* get_fade_out();
    // nullptr if the clip has no fade
    TFadeCurve* get_existing_fade_in() const {return m_fadeIn;}
    TFadeCurve* get_existing_fade_out() const {return m_fadeOut;}
    bool has_fade_in() const {return m_fadeIn != nullptr;}
    bool has_fade_out() const {return m_fadeOut != nullptr;}

    TTimeRef get_source_length() const;
    // How long the clip is on the timeline. While its take is being recorded:
    // what the recorder has captured so far, minus the frames the latency
    // compensation drops at its start
    TTimeRef get_length() const;
    TTimeRef get_source_start_location() const { return m_position.placement().sourceStart; }

    // Its place: where it is on the timeline and which part of its source
    // plays there (TClipPlacement.h); the ends are derived
    TClipPlacement placement() const { return m_position.placement(); }
    // Where it is on the timeline (the contract)
    const TLocation& location() const T_REALTIME_SAFE override { return m_position.location(); }
    // Drag state, not the range: goes with the controllers branch (the drag
    // action tells the snap list what is dragged)
    void set_snappable(bool snappable);
    // The one way its position changes: the timeline range and the source
    // start. The read source's window and the process view follow together
    // (location_set()), during a drag only with SyncDuringDrag. The edges
    // and a move compute the placement with TClipPlacement and call this
    void set_placement(const TClipPlacement& placement);
    // What its edges and a split keep to: the source's length, and 4 frames
    // at the source's rate
    TClipPlacement::Limits placement_limits() const;
    TTimeRef extandable_length_right() const;
    TTimeRef extandable_lenght_left() const;

    uint get_channel_count() const T_REALTIME_SAFE;
    AudioSourceId get_readsource_id( ) const {return m_readSourceId;}
    TBufferedAudioStreamReader* get_readsource() const {return m_readSource;};

    QDomNode get_dom_node() const;

    bool is_take() const;
    bool is_locked() const {return m_isLocked;}
    bool has_track() const;
    bool is_readsource_invalid() const {return !m_isReadSourceValid;}

    bool operator<(const TAudioClip &other){
        return this->get_location_start() < other.get_location_start();
    }

    bool is_moving() const {return m_isMoving;}

    // The cut between two adjoining clips moves to location: left's right edge
    // and right's left edge together.
    // Why one function: both edges change in one TRealTimeTransaction, so the audio
    // thread gets the cut as one event. Two separate calls could give it a
    // cycle with a gap or an overlap at the cut.
    static void move_shared_edge(TAudioClip& left, TAudioClip& right, const TTimeRef& location);

    // What the audio thread reads of the clip: its placement (where it is on
    // the timeline, which part of its source plays), its reader and what it
    // reads of it.
    //   - Published by publish_process_view(), in the transaction of the user
    //     action, where one of them changes: the position (location_set(),
    //     the drop), the reader (set_audio_source()).
    //   - process() reads it once per cycle, and nothing else of the clip.
    // See realtime-audio-path.md 2.2.
    struct ProcessView
    {
        TClipPlacement placement;
        // The stream reader of its file; borrowed: the clip's (m_readSource).
        // In the schedule only when valid (is_playable())
        TBufferedAudioStreamReader* reader{nullptr};
        // The reader's channels, for the mix; at least 1 in the schedule
        uint channelCount{0};
    };
    static_assert(std::is_trivially_copyable_v<ProcessView>);

    float calculate_normalization_factor(float targetdB = 0.0);

private:
    TAudioProcessingNode            m_audio;
    QString                         m_name;
    // Its fades, as the audio thread walks them (TRealTimeList: the GUI changes the
    // list in a transaction, process() reads the published one)
    TRealTimeList<TFadeCurve>             m_fades;
    // GUI thread. The audio thread reads it only through the ProcessView
    TAudioTrack*                    m_track;
    // The stream reader of its file. GUI thread; the audio thread reads it
    // through the ProcessView
    TBufferedAudioStreamReader*     m_readSource;
    TWaveform*                      m_waveform{nullptr};
    TFadeCurve*                     m_fadeIn;
    TFadeCurve*                     m_fadeOut;
    // The clip's state as XML: as it was loaded, or as set or saved when the
    // clip was first used.
    //   - In a document of its own: the project file's document is gone after
    //     the load.
    //   - Declared before m_domNode, so it is destroyed after it.
    QDomDocument                    m_domDocument;
    QDomNode                        m_domNode;

    // Its whole position, the one truth: the timeline range with its
    // signal, and the source start (TClipPosition.h). The source end and
    // the length are derived
    TClipPosition m_position;
    // Audio thread. Its position as process() reads it (published by
    // publish_process_view())
    TRealTimeValue<ProcessView> m_processView;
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

    TFadeCurve* create_fade(int fadeType, TRealTimeTransaction& transaction);

    void location_set();
    // The placement a project file gives, checked; an invalid one is
    // logged and has length 0
    static TClipPlacement placement_from(const QDomElement& e);
    // The read source's source start and stream window, from the placement
    void update_read_source_window();
    // Publishes the view as it is now to the audio thread, in transaction:
    // the one location_set(), set_audio_source() or the drop
    // (set_as_moving(false)) opened for the user action
    void publish_process_view(TRealTimeTransaction& transaction);
    // Whether it can play changed (its source, a drag began or ended): its
    // track publishes a new clip schedule in transaction
    // (TAudioTrack::clip_playability_changed())
    void playability_changed(TRealTimeTransaction& transaction);

    friend class TResourcesManager;

signals:
    // The clip's state: its name, or its gain (the node's gainChanged)
    void stateChanged();
    void lockChanged();
    void fadeAdded(TFadeCurve*);
    void fadeRemoved(TFadeCurve*);
    void edgeMoved(bool);
    // Its take is done: the clip reads the take's file (the recorder's
    // finished(), passed on)
    void takeFinished();

public slots:
    void set_left_edge(const TTimeRef &location);
    void set_right_edge(const TTimeRef &location);
    void toggle_lock();

    TCommand* lock();

private slots:
    void add_fade(TFadeCurve* fade, TRealTimeTransaction& transaction);
    void update_global_configuration();
};

