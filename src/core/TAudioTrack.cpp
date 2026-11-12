/*
Copyright (C) 2005-2007 Remon Sijrier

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

#include "TAudioTrack.h"
#include "TObjectFactory.h"
#include "TSplitableTimeLineEntity.h"

#include <QDomElement>
#include <QDomNode>

#include <algorithm>
#include <QUuid>

#include "TSheet.h"
#include "TProject.h"
#include "TAudioClip.h"
#include "TAudioRecorder.h"
#include "TAudioClipManager.h"
#include "AudioBus.h"
#include "TAudioDevice.h"
#include "TAudioPluginChain.h"
#include "TInformUser.h"
#include "TProjectManager.h"
#include "TResourcesManager.h"
#include "TLocation.h"
#include "Debugger.h"


TAudioTrack::TAudioTrack(TrackId id, TSheet* sheet, const QString& name, int height )
    : TTrack(id, sheet)
    , m_sheet(sheet)
{
    PENTERCONS;
    m_name = name;
    sheet->set_track_height(id, height);
    m_numtakes = 0;
    m_showClipVolumeAutomation = false;

    m_busInName = "Capture 1-2";

    init();
}

TAudioTrack::TAudioTrack(TrackId id, TSheet * sheet, const QDomNode node)
    : TTrack(id, sheet)
    , m_sheet(sheet)
{
    PENTERCONS;
    Q_UNUSED(node);
    init();
}


TAudioTrack::~TAudioTrack()
{
    PENTERDES;
}

void TAudioTrack::init()
{
    QObject::tr("TAudioTrack");

    m_type = TRACKTYPE::AUDIO;
    m_isArmed = false;
    m_processBus = m_sheet->get_render_bus();
}

void TAudioTrack::sort_clips()
{
    std::stable_sort(m_clips.begin(), m_clips.end(), TSplitableTimeLineEntity::starts_before);
}

QDomNode TAudioTrack::get_state( QDomDocument doc, bool istemplate)
{
    QDomElement node = doc.createElement("Track");
    TTrack::get_state(doc, node, istemplate);

    node.setAttribute("numtakes", m_numtakes);
    node.setAttribute("showclipvolumeautomation", m_showClipVolumeAutomation);
    node.setAttribute("InputBus", m_busInName);


    if (! istemplate ) {
        QDomNode clips = doc.createElement("Clips");

        for(TAudioClip* clip: m_clips) {
            if (clip->get_length() == qint64(0)) {
                PERROR("Clip length is 0! This shouldn't happen!!!!");
                continue;
            }

            QDomElement clipNode = doc.createElement("Clip");
            TObjectFactory::write_reference(clipNode, "clip", clip->object_id());
            clips.appendChild(clipNode);
        }

        node.appendChild(clips);
    }

    return node;
}

TTimeRef TAudioTrack::get_end_location() const
{
    TTimeRef endLocation{};
    if (!m_clips.isEmpty()) {
        endLocation = m_clips.last()->get_location_end();
    }
    return endLocation;
}


int TAudioTrack::set_state( const QDomNode & node )
{
    QDomElement e = node.toElement();

    TTrack::set_state(node);

    m_numtakes = e.attribute( "numtakes", "").toInt();
    m_showClipVolumeAutomation = e.attribute("showclipvolumeautomation", nullptr).toInt();

    QDomElement ClipsNode = node.firstChildElement("Clips");
    QList<TAudioClip*> clipsToAdd;
    if (!ClipsNode.isNull()) {
        QDomNode clipNode = ClipsNode.firstChild();
        while (!clipNode.isNull()) {
            QDomElement clipElement = clipNode.toElement();
            const std::optional<ClipId> id = TObjectFactory::read_reference<ClipTag>(clipElement, "clip");

            TAudioClip* clip = id ? resources_manager()->get_clip(*id) : nullptr;
            if (!clip) {
                // One missing clip loses only itself
                tInformUser().critical(tr("Track: AudioClip with id %1 not "
                                   "found in Resources database!").arg(clipElement.attribute("clip")));
                clipNode = clipNode.nextSibling();
                continue;
            }

            clip->set_track(this);
            clip->attach_to_sheet();
            clip->set_state(clip->get_dom_node());
            m_sheet->get_audioclip_manager()->add_clip(clip);

            clipsToAdd.append(clip);

            clipNode = clipNode.nextSibling();
        }
    }

    // Loading a project, publish all clips of this track as one event
    TRtTransaction transaction;
    apply_clip_mutation(clipsToAdd, {}, transaction);

    return 1;
}



int TAudioTrack::arm()
{
    PENTER;
    set_armed(true);
    return 1;
}


int TAudioTrack::disarm()
{
    PENTER;
    set_armed(false);
    return 1;
}

bool TAudioTrack::armed() T_REALTIME_SAFE
{
    return m_isArmed;
}

TAudioClip* TAudioTrack::new_take(QString& fileName)
{
    PENTER2;

    if(!m_isArmed) {
        return nullptr;
    }

    if (!get_input_bus()) {
        tInformUser().critical(tr("Unable to Record to AudioTrack"));
        tInformUser().warning(tr("AudioDevice doesn't have this Capture Bus: %1 (Track %2)").
                       arg(m_busInName, QString::fromStdString(object_id().to_string())) );
        return nullptr;
    }

    const int take = ++m_numtakes;
    const QString name = m_sheet->get_name() + "-" + m_name + "-take-" + QString::number(take);

    // <12 hex of the project's UUID>-<song 5 hex>-<track 5 hex>-<take 4 digits>
    // (doc/design/object-ids.md); the writer adds the extension of the format
    const QUuid uuid = m_sheet->get_project()->get_uuid();
    Q_ASSERT(!uuid.isNull());
    fileName = QString("%1-%2-%3-%4")
                   .arg(uuid.toString(QUuid::Id128).left(12))
                   .arg(m_sheet->object_id().sequence(), 5, 16, QChar('0'))
                   .arg(object_id().sequence(), 5, 16, QChar('0'))
                   .arg(take, 4, 10, QChar('0'));

    TAudioClip* clip = resources_manager()->new_audio_clip(name);
    clip->set_track(this);
    clip->attach_to_sheet();
    clip->move_to_location(m_sheet->get_transport_location());

    return clip;
}

void TAudioTrack::attach_recorder(TAudioRecorder* recorder, TRtTransaction& transaction)
{
    Q_ASSERT(recorder && !m_recorder);
    m_recorder = recorder;
    build_process_callbacks(transaction);
}

void TAudioTrack::detach_recorder(TRtTransaction& transaction)
{
    m_recorder = nullptr;
    build_process_callbacks(transaction);
}

void TAudioTrack::take_file_written(TAudioClip* clip, TBufferedAudioStreamReader* source, TRtTransaction& transaction)
{
    Q_ASSERT(clip->get_track() == this);
    clip->take_file_written(source);
    build_process_callbacks(transaction);
}

void TAudioTrack::set_armed( bool armed )
{
    m_isArmed = armed;
    if (AudioBus* inputBus = get_input_bus()) {
        if (m_isArmed) {
            for (uint i=0; i<inputBus->get_channel_count(); i++) {
                inputBus->get_channel(i)->add_monitor(m_vumonitors.at(int(i)));
            }
        } else {
            for (uint i=0; i<inputBus->get_channel_count(); i++) {
                inputBus->get_channel(i)->remove_monitor(m_vumonitors.at(int(i)));
            }
        }
    }

    emit armedChanged(m_isArmed);
}

void TAudioTrack::add_input_bus(AudioBus *bus)
{
    //        if (m_inputBus/* && m_isArmed*/) {
    //                for (int i=0; i<m_inputBus->get_channel_count(); i++) {
    //                        m_inputBus->get_channel(i)->remove_monitor(m_vumonitors.at(i));
    //                }
    //        }
    ////        if (m_isArmed) {
    //                for (int i=0; i<bus->get_channel_count(); i++) {
    //                        if (bus->get_channel_count() < i) {
    //                                bus->get_channel(i)->add_monitor(m_vumonitors.at(i));
    //                        }
    //                }
    ////        }
    TTrack::add_input_bus(bus);
}

//
//  Function called in RealTime AudioThread processing path
//
int TAudioTrack::process(TProcessContext &context) T_REALTIME_SAFE
{
    int processResult = 0;

    nframes_t nframes = context.get_nframes_to_process();
    const TTimeRef startLocation = context.get_start_location();
    const TTimeRef endLocation = context.get_end_location();


    // Get the 'render bus' from sheet, a bit hackish solution, but
    // it avoids to have a dedicated render bus for each Track,
    // or buffers located on the heap...
    m_processBus->silence_buffers();

    float panFactor;


    // The recorder of a take, and the clips that play
    // into the process bus (build_process_callbacks())
    for (const TProcessCallBack& callback : m_processCallbacks.rt_value()) {
        processResult |= callback(context);
    }

    // Then do the pre-send:
    process_pre_sends(nframes);


    // Then apply the pre fader plugins;
    m_audio.get_plugin_chain()->process_pre_fader(m_processBus, nframes);


    // Apply PAN
    if ( (m_processBus->get_channel_count() >= 1) && (m_audio.get_pan() > 0) )  {
        panFactor = 1 - m_audio.get_pan();
        m_processBus->get_buffer(0).apply_gain_to_buffer(nframes, panFactor);
    }

    if ( (m_processBus->get_channel_count() >= 2) && (m_audio.get_pan() < 0) )  {
        panFactor = 1 + m_audio.get_pan();
        m_processBus->get_buffer(1).apply_gain_to_buffer(nframes, panFactor);
    }

    // Apply fader Gain/envelope
    m_audio.get_fader()->process_gain(m_processBus, startLocation, endLocation, nframes, m_processBus->get_channel_count());

    // Post fader plugins now
    processResult |= m_audio.get_plugin_chain()->process_post_fader(m_processBus, nframes);

    // The mute point: mute and solo, after the post-fader plugins, before the
    // meters and the post sends. The pre-fader sends and the plugins run on
    // a muted track too
    // The track goes on when the cycle is silent: its meters and post sends
    // run on the silenced bus, so apply_mute()'s answer is not needed here
    (void)m_audio.apply_mute(context, m_processBus, m_processBus->get_channel_count());

    // TODO: is there a situation where we still want to call process_post_sends
    // even if processresult == 0?
    if (processResult) {
        if (!m_isArmed) {
            m_processBus->process_monitoring(m_vumonitors);
        }

        // And finally do the post sends
        process_post_sends(nframes);
    }

    if (m_type == BOUNCE) {
        if (AudioBus* inputBus = m_inputBus.rt_value()) {
            inputBus->process_monitoring(m_vumonitors);
            inputBus->silence_buffers();
        }
    }

    return processResult;
}


TCommand* TAudioTrack::toggle_arm()
{
    if (m_isArmed) {
        disarm();
    } else {
        arm();
    }
    return nullptr;
}


bool TAudioTrack::get_export_range(TTimeRef& trackExportStartLocation, TTimeRef& trackExportEndLocation )
{
    if(m_clips.isEmpty()) {
        return false;
    }

    trackExportStartLocation = TTimeRef::max_length();
    trackExportEndLocation = TTimeRef();

    for(TAudioClip* clip : m_clips) {
        if (! clip->audio()->is_muted() ) {
            if (clip->get_location_end() > trackExportEndLocation) {
                trackExportEndLocation = clip->get_location_end();
            }

            if (clip->get_location_start() < trackExportStartLocation) {
                trackExportStartLocation = clip->get_location_start();
            }
        }
    }

    return (trackExportStartLocation != TTimeRef::max_length() && trackExportEndLocation != TTimeRef());
}

TAudioClip* TAudioTrack::get_clip_after(const TTimeRef& pos) const
{
    for(TAudioClip* clip : m_clips) {
        if (clip->get_location_start() > pos) {
            return clip;
        }
    }
    return nullptr;
}

TAudioClip *TAudioTrack::get_audio_clip_after(TAudioClip *audioClip) const
{
    auto index = m_clips.indexOf(audioClip);
    if (index >= 0 && (index + 1) < m_clips.size()) {
        return m_clips.at(index + 1);
    }

    return nullptr;
}

TAudioClip *TAudioTrack::get_audio_clip_before(TAudioClip *audioClip) const
{
    auto index = m_clips.indexOf(audioClip);
    if ((index - 1) >= 0) {
        return m_clips.at(index - 1);
    }

    return nullptr;
}


TAudioClip* TAudioTrack::get_clip_before(const TTimeRef& pos) const
{
    TTimeRef shortestDistance = TTimeRef::max_length();
    TAudioClip* nearest = nullptr;

    for(TAudioClip* clip : m_clips) {
        if (clip->get_location_start() < pos) {
            TTimeRef diff = pos - clip->get_location_start();
            if (diff < shortestDistance) {
                shortestDistance = diff;
                nearest = clip;
            }
        }
    }

    return nearest;
}


TAudioClip *TAudioTrack::get_clip_at_location(const TTimeRef &location) const
{
    for(TAudioClip* clip : m_clips) {
        if (clip->get_location_start() < location && clip->get_location_end() > location) {
            return clip;
        }
    }
    return nullptr;
}

void TAudioTrack::clip_position_changed(TAudioClip* clip)
{
    // Clips that are not (yet) on this track, e.g. while a split prepares its
    // new clips, don't affect the order of this track's clips.
    // A changed position is a complete change on its own; called during a
    // larger change, this transaction joins that one.
    if (m_clips.contains(clip)) {
        sort_clips();
        TRtTransaction transaction;
        build_process_callbacks(transaction);
    }
}

void TAudioTrack::apply_clip_mutation(const QList<TAudioClip*>& clipsToAdd, const QList<TAudioClip*>& clipsToRemove,
                                      TRtTransaction& transaction)
{
    for (auto* clip : clipsToRemove) {
        m_clips.removeAll(clip);
        clip->removed_from_track();
        emit audioClipRemoved(clip);
    }

    for (auto* clip : clipsToAdd) {
        m_clips.append(clip);
        sort_clips();
        clip->set_track(this);
        emit audioClipAdded(clip);
    }
    build_process_callbacks(transaction);
}

void TAudioTrack::build_process_callbacks(TRtTransaction& transaction)
{
    std::vector<TProcessCallBack> callbacks;
    callbacks.reserve(size_t(m_clips.size()) + 1);
    if (m_recorder) {
        callbacks.push_back(TProcessCallBack::from_method<TAudioRecorder, &TAudioRecorder::process>(m_recorder));
    }
    for (TAudioClip* clip : std::as_const(m_clips)) {
        const bool plays = clip->is_playable();
        // A clip's source reads from disk exactly while the clip is in them
        clip->set_source_active(plays);
        if (plays) {
            callbacks.push_back(TProcessCallBack::from_method<TAudioClip, &TAudioClip::process>(clip));
        }
    }
    m_processCallbacks.set(std::move(callbacks), transaction);
}

void TAudioTrack::toggle_show_clip_volume_automation()
{
    m_showClipVolumeAutomation = !m_showClipVolumeAutomation;
    emit automationVisibilityChanged();
}

TBounceTrack::TBounceTrack(TrackId id, TSheet *sheet, const QString &name, int height)
    : TAudioTrack(id, sheet, name, height)
{
    m_type = TTrack::TRACKTYPE::BOUNCE;
    TAudioBusConfiguration busConfig;
    busConfig.name = "Bounce Input Bus";
    busConfig.channelcount = 2;
    busConfig.type = "input";
    busConfig.isInternalBus = true;

    // Joins the transaction that creates the sheet, if one is open
    m_bounceInputBus = new AudioBus(m_session->audio_device(), busConfig);
    TRtTransaction transaction;
    set_input_bus(m_bounceInputBus, transaction);
}

TBounceTrack::~TBounceTrack()
{
    delete m_bounceInputBus;
}

void TBounceTrack::silence_input() T_REALTIME_SAFE
{
    m_bounceInputBus->silence_buffers();
}
