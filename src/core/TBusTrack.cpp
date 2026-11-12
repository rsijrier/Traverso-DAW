/*
Copyright (C) 2010 Remon Sijrier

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

#include "TBusTrack.h"

#include "AudioBus.h"
#include "TAudioPluginChain.h"
#include "TSession.h"
#include "TAudioDevice.h"

TBusTrack::TBusTrack(TrackId id, TSession* session, const QString& name, int channelCount)
        : TTrack(id, session)
{
        QObject::tr("TBusTrack");

        m_name = name;
        m_channelCount = channelCount;

        create_process_bus();

        m_processBus->set_name(m_name);

        session->set_track_height(id, INITIAL_HEIGHT);
}

TBusTrack::TBusTrack(TrackId id, TSession *session, QDomNode /*node*/)
        : TTrack(id, session)
{
}

TBusTrack::~TBusTrack()
{
        delete m_processBus;
}

QDomNode TBusTrack::get_state( QDomDocument doc, bool istemplate)
{
        QDomElement node = doc.createElement("BusTrack");
        TTrack::get_state(doc, node, istemplate);

        node.setAttribute("channelcount", m_channelCount);

        return node;
}

int TBusTrack::set_state( const QDomNode & node )
{
        QDomElement e = node.toElement();

        bool ok;
        m_channelCount = e.attribute("channelcount", "2").toInt(&ok);

        create_process_bus();

        TTrack::set_state(node);

        m_processBus->set_name(m_name);

        return 1;
}

void TBusTrack::create_process_bus()
{
        // avoid creating the bus twice!
        if (m_processBus) {
                return;
        }
        m_type = TTrack::TRACKTYPE::BUS;
        TAudioBusConfiguration busConfig;
        busConfig.name = m_name;
        busConfig.channelcount = m_channelCount;
        busConfig.type = "output";
        busConfig.isInternalBus = true;
        m_processBus = new AudioBus(m_session->audio_device(), busConfig);
}

void TBusTrack::set_name( const QString & name )
{
        m_processBus->set_name(name);
        TTrack::set_name(name);
}

int TBusTrack::process(TProcessContext &context) T_REALTIME_SAFE
{
    nframes_t nframes = context.get_nframes_to_process();
    const TTimeRef startLocation = context.get_start_location();
    const TTimeRef endLocation = context.get_end_location();


    process_pre_sends(nframes);

    m_audio.get_plugin_chain()->process_pre_fader(m_processBus, nframes);

    float panFactor;

    if ( (m_processBus->get_channel_count() >= 1) && (m_audio.get_pan() > 0) )  {
        panFactor = 1 - m_audio.get_pan();
        m_processBus->get_buffer(0).apply_gain_to_buffer(nframes, panFactor);
    }

    if ( (m_processBus->get_channel_count() >= 2) && (m_audio.get_pan() < 0) )  {
        panFactor = 1 + m_audio.get_pan();
        m_processBus->get_buffer(1).apply_gain_to_buffer(nframes, panFactor);
    }

    m_audio.get_fader()->process_gain(m_processBus, startLocation, endLocation, nframes, m_processBus->get_channel_count());

    m_audio.get_plugin_chain()->process_post_fader(m_processBus, nframes);

    // The mute point, as an audio track's: mute and solo after the
    // post-fader plugins, before the meters and the post sends. A muted bus
    // runs its pre-fader sends and plugins too; a fader at 0 gives silence
    // The track goes on when the cycle is silent: its meters and post sends
    // run on the silenced bus, so apply_mute()'s answer is not needed here
    (void)m_audio.apply_mute(context, m_processBus, m_processBus->get_channel_count());

    m_processBus->process_monitoring(m_vumonitors);

    process_post_sends(nframes);

    m_processBus->silence_buffers();

    return 1;
}
