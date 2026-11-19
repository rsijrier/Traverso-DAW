/*
    Copyright (C) 2010 - 2026 Remon Sijrier
    This file is part of Traverso
*/

#pragma once

#include "TAudioCycle.h"
#include "TCommand.h"
#include "TContextItem.h"

#include "TGainRamp.h"
#include "TPanLaw.h"
#include "TRealTime.h"
#include "TRealTimeValue.h"
#include "TGainSmoother.h"

#include <QPointer>
#include <QPropertyAnimation>

class AudioBus;
class TAudioPlugin;
class TProcessContext;
class TAudioPluginChain;
class TSession;
class GainEnvelope;

// The audio of a clip or a track: gain, mute, pan and the plugin chain. A
// member of its owner (audio()); it knows no clips, tracks or views
class TAudioProcessingNode : public QObject
{
    Q_OBJECT
    Q_PROPERTY(float gain READ get_gain WRITE set_gain NOTIFY gainChanged)

public:
    // owner: the clip or track this is the audio of, and the parent of the
    // plugin chain; session: the chain's, when the owner knows it already
    explicit TAudioProcessingNode(TSession* session, TContextItem* owner);
    ~TAudioProcessingNode() override {}

    TCommand* add_plugin(TAudioPlugin* plugin);
    TCommand* remove_plugin(TAudioPlugin* plugin);

    TAudioPluginChain* get_plugin_chain() const {return m_pluginChain;}
    // The gain of the chain, also in the audio thread
    GainEnvelope* get_fader() const T_REALTIME_SAFE {return m_fader;}
    // GUI thread: the pan, -1 (left) to 1 (right)
    float get_pan() const {return m_pan.gui_value();}

    void set_muted(bool muted);
    // GUI thread: its track's solo mutes it (TTrack); a clip has no solo
    void set_muted_by_solo(bool muted);
    void set_pan(float pan);
    // GUI thread: the channels of the track's sound (1: mono, 2: stereo),
    // which decide how pan sounds (TPanLaw.h)
    void set_pan_channels(int channelCount);
    // Audio thread: the track's sound is mono (set_pan_channels(1)). Read by
    // the pan law and by a clip's mix into a mono track (TAudioClip::process())
    bool is_mono() const T_REALTIME_SAFE { return m_panChannels.rt_value() == 1; }

    bool is_muted() const {return m_isMuted;}

    // Audio thread: mute and solo as a gain on every channel of bus, ramped
    // (TGainRamp); the owner calls it at its mute point, in a cycle in which
    // it plays
    void apply_mute_gain(const TProcessContext& context, AudioBus* bus) T_REALTIME_SAFE;
    // Audio thread, after apply_mute_gain(): the mute makes this whole cycle
    // silent (an owner that mixes its bus on may skip the mix)
    bool mute_silences_cycle() const T_REALTIME_SAFE { return m_muteRamp.is_silent(); }

    // Audio thread: the pan on the first two channels of bus, the left gain
    // on channel 0, the right one on channel 1, by the pan law (TPanLaw::gains()).
    // The pan is read once per cycle; its gains glide (TGainSmoother), so a
    // pan dragged in the GUI gives no zipper noise. The owner calls it at its
    // pan point, once per cycle in which it plays
    void apply_pan(const TProcessContext& context, AudioBus* bus) T_REALTIME_SAFE;

private:
    // Made with the node and never replaced: the audio thread reads them
    TAudioPluginChain* const      m_pluginChain;
    GainEnvelope* const           m_fader;
    bool                          m_isMuted;
    bool                          m_isMutedBySolo{false};
    // Mute as a gain: the GUI sets the target (0 muted or muted by solo, 1
    // not), the audio thread alone ramps to it (apply_mute_gain())
    TRealTimeAtomic<float>              m_muteGainTarget{1.0f};
    TGainRamp                     m_muteRamp;

    void update_mute_gain_target();

    // The pan: the GUI sets it, the audio thread reads it once per cycle
    // (apply_pan())
    TRealTimeAtomic<float>              m_pan{0.0f};
    // Set by the owner when the project or the track changes them
    TRealTimeAtomic<int>                m_panChannels{2};
    // The audio thread's: the left and the right gain, gliding to the gains
    // of the pan; the cycle of the last apply_pan()
    TGainSmoother                m_panLeft;
    TGainSmoother                m_panRight;
    TAudioCycle                   m_panCycle;
    QPointer<QPropertyAnimation>  m_gainAnimation;

public slots:
    float get_gain() T_REALTIME_SAFE;
    QString get_gain_db_string(int decimals=1);

    void set_gain(float gain);
    void set_gain_animated(float gain);
    TCommand* mute();

signals:
    // One signal per fact; what follows from several (being heard, the
    // state shown) is the owner's
    void muteChanged(bool isMuted);
    void panChanged();
    void gainChanged();
};
