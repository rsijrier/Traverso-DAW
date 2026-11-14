/*
    Copyright (C) 2010 - 2026 Remon Sijrier
    This file is part of Traverso
*/

#include "TGain.h"
#include "TAudioProcessingNode.h"
#include <cmath>
#include "AudioBus.h"
#include "TAudioPluginChain.h"
#include "TProcessContext.h"
#include "GainEnvelope.h"
#include "Debugger.h"

// A member of its owner, so it takes no QObject parent; the plugin chain is a
// child of the owner
TAudioProcessingNode::TAudioProcessingNode(TSession *session, TContextItem* owner)
    : m_pluginChain(new TAudioPluginChain(owner, session))
    , m_fader(m_pluginChain->get_fader())
{
    Q_ASSERT(owner);
    m_isMuted = false;
}

void TAudioProcessingNode::set_pan(float pan)
{
    float value = pan;
    // Bounds, not equality: the pan range is -1 .. 1
    if (pan < -1.0f) {
        value = -1.0f;
    } else if (pan > 1.0f) {
        value = 1.0f;
    }
    // Epsilon, not is_nearly_zero(): the threshold of the old pan code, so a
    // Legacy project stays bit-identical
    if (std::fabs(pan) < std::numeric_limits<float>::epsilon()) {
        value = 0.0f;
    }

    // Joins the transaction of a larger change, if one is open
    TRtTransaction transaction;
    m_pan.set(value, transaction);

    emit panChanged();
}

void TAudioProcessingNode::set_pan_law(TPanLaw law)
{
    TRtTransaction transaction;
    m_panLaw.set(law, transaction);
}

void TAudioProcessingNode::set_pan_channels(int channelCount)
{
    Q_ASSERT(channelCount >= 1);
    TRtTransaction transaction;
    m_panChannels.set(channelCount, transaction);
}

void TAudioProcessingNode::apply_pan(const TProcessContext& context, AudioBus* bus, nframes_t nframes) T_REALTIME_SAFE
{
    const TPanGains gains = pan_gains(m_panLaw.rt_value(), m_panChannels.rt_value(), m_pan.rt_value());
    const float leftGain = gains.left;
    const float rightGain = gains.right;

    // A cycle that does not follow the last one (the first, a stopped
    // transport) starts at the gains at once, as the mute ramp does. The
    // same number twice follows too: a late driver wakeup processes more
    // than one block under one cycle number
    const uint64_t cycle = context.get_cycle();
    const bool follows = m_panLastCycle && (cycle == *m_panLastCycle || cycle == *m_panLastCycle + 1);
    m_panLastCycle = cycle;
    if (!follows) {
        m_panLeft.reset(leftGain);
        m_panRight.reset(rightGain);
    }

    const uint rate = context.get_sample_rate();
    m_panLeft.start_block(leftGain, rate, nframes);
    m_panRight.start_block(rightGain, rate, nframes);
    if (bus->get_channel_count() >= 1) {
        m_panLeft.apply(bus->get_buffer(0));
    }
    if (bus->get_channel_count() >= 2) {
        m_panRight.apply(bus->get_buffer(1));
    }
}

void TAudioProcessingNode::set_muted( bool muted )
{
    m_isMuted = muted;
    update_mute_gain_target();
    emit muteChanged(m_isMuted);
}

void TAudioProcessingNode::set_muted_by_solo(bool muted)
{
    m_isMutedBySolo = muted;
    update_mute_gain_target();
}

void TAudioProcessingNode::update_mute_gain_target()
{
    // Joins the transaction of a larger change, if one is open
    TRtTransaction transaction;
    m_muteGainTarget.set((m_isMuted || m_isMutedBySolo) ? 0.0f : 1.0f, transaction);
}

void TAudioProcessingNode::apply_mute_gain(const TProcessContext& context, AudioBus* bus) T_REALTIME_SAFE
{
    m_muteRamp.start_cycle(m_muteGainTarget.rt_value(), context.get_cycle(), context.get_sample_rate(),
                           context.get_nframes_to_process());
    // Always on the buffers: an owner that mixes them on (the track) gets
    // silence; an owner that can skip its mix (the clip) asks
    // mute_silences_cycle()
    for (uint chan = 0; chan < bus->get_channel_count(); ++chan) {
        m_muteRamp.apply(bus->get_buffer(chan));
    }
}

TCommand* TAudioProcessingNode::mute()
{
    PENTER;
    set_muted(!m_isMuted);
    return nullptr;
}

void TAudioProcessingNode::set_gain(float gain)
{
    m_fader->set_gain(TGain::clamp(gain));

    emit gainChanged();
}

float TAudioProcessingNode::get_gain() T_REALTIME_SAFE {
    return m_fader ? m_fader->get_gain() : 1.0f;
}

QString TAudioProcessingNode::get_gain_db_string(int decimals)
{
    return m_fader ? m_fader->get_gain_db_string(decimals) : "0.0 dB";
}

TCommand* TAudioProcessingNode::add_plugin( TAudioPlugin * plugin )
{
    return m_pluginChain->add_plugin(plugin);
}

TCommand* TAudioProcessingNode::remove_plugin( TAudioPlugin * plugin )
{
    return m_pluginChain->remove_plugin(plugin);
}

void TAudioProcessingNode::set_gain_animated(float gain)
{
    gain = TGain::clamp(gain);

    if (m_gainAnimation.isNull()) {
        m_gainAnimation = new QPropertyAnimation(this, "gain");
    }

    if (m_gainAnimation->state() == QPropertyAnimation::Running) {
        m_gainAnimation->stop();
    }

    m_gainAnimation->setStartValue(get_gain());
    m_gainAnimation->setEndValue(gain);
    m_gainAnimation->setDuration(300);
    m_gainAnimation->start(QAbstractAnimation::DeleteWhenStopped);
}
