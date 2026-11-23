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
#include "TClipChannelMix.h"
#include "TObjectFactory.h"

#include <QDomElement>
#include <QDomNode>

#include <algorithm>

#include "TSheet.h"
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
#include "TLog.h"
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

QDomNode TAudioTrack::get_state( QDomDocument doc, bool istemplate)
{
    QDomElement node = doc.createElement("Track");
    TTrack::get_state(doc, node, istemplate);

    node.setAttribute("numtakes", m_numtakes);
    node.setAttribute("showclipvolumeautomation", m_showClipVolumeAutomation);
    node.setAttribute("InputBus", m_busInName);
    // Mono or stereo, as made (the new-track dialog): the pan law pans a
    // mono track with equal power
    node.setAttribute("channelcount", m_channelCount);


    if (! istemplate ) {
        QDomNode clips = doc.createElement("Clips");

        for(TAudioClip* clip: sorted_clips()) {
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
    return m_clips.latest_end();
}


int TAudioTrack::set_state( const QDomNode & node )
{
    QDomElement e = node.toElement();

    TTrack::set_state(node);

    m_numtakes = e.attribute( "numtakes", "").toInt();
    m_showClipVolumeAutomation = e.attribute("showclipvolumeautomation", nullptr).toInt();
    // A project file from before had no channel count for an audio track:
    // stereo, as it loaded then, so it keeps its balance and its two Jack ports
    bool ok = false;
    const int channelCount = e.attribute("channelcount", "2").toInt(&ok);
    set_channel_count(ok && channelCount >= 1 ? channelCount : 2);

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
    if (is_recording_take()) {
        tInformUser().information(tr("Track %1 cannot be disarmed while it records").arg(get_name()));
        return 0;
    }
    set_armed(false);
    return 1;
}


bool TAudioTrack::armed() T_REALTIME_SAFE
{
    return m_isArmed;
}

int TAudioTrack::next_take_number()
{
    return ++m_numtakes;
}

void TAudioTrack::start_take(TAudioRecorder* recorder, TRealTimeTransaction& transaction)
{
    Q_ASSERT(recorder && !m_recorder);
    m_recorder = recorder;
    build_process_callbacks(transaction);
    emit recordingTakeChanged();
}

void TAudioTrack::stop_take(TRealTimeTransaction& transaction)
{
    m_recorder = nullptr;
    build_process_callbacks(transaction);
    emit recordingTakeChanged();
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

bool TAudioTrack::add_input_bus(AudioBus *bus)
{
    if (is_recording_take()) {
        tInformUser().information(tr("The input of track %1 cannot change while it records").arg(get_name()));
        return false;
    }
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
    return TTrack::add_input_bus(bus);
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


    // The call graph (build_process_callbacks()): the take's recorder while it
    // records, then process_clips(), all into the process bus
    for (const TProcessCallBack& callback : m_processCallbacks.rt_value()) {
        processResult |= callback(context);
    }

    // Then do the pre-send:
    process_pre_sends(nframes);


    // Then apply the pre fader plugins;
    m_audio.get_plugin_chain()->process_pre_fader(m_processBus, nframes);


    // The pan point: after the pre-fader plugins, before the fader
    m_audio.apply_pan(context, m_processBus);

    // Apply fader Gain/envelope
    m_audio.get_fader()->process_gain(m_processBus, startLocation, endLocation, nframes, m_processBus->get_channel_count());

    // Post fader plugins now
    processResult |= m_audio.get_plugin_chain()->process_post_fader(m_processBus, nframes);

    // The mute point: mute and solo, after the post-fader plugins, before the
    // meters and the post sends. The pre-fader sends and the plugins run on
    // a muted track too
    m_audio.apply_mute_gain(context, m_processBus);

    // TODO: is there a situation where we still want to call process_post_sends
    // even if processresult == 0?
    if (processResult) {
        if (!m_isArmed) {
            m_processBus->process_monitoring(m_vumonitors);
        }

        // And finally do the post sends
        process_post_sends(nframes);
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
    if(sorted_clips().empty()) {
        return false;
    }

    trackExportStartLocation = TTimeRef::max_length();
    trackExportEndLocation = TTimeRef();

    for(TAudioClip* clip : sorted_clips()) {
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
    return m_clips.first_starting_after(pos);
}


TAudioClip* TAudioTrack::get_clip_before(const TTimeRef& pos) const
{
    return m_clips.last_starting_before(pos);
}


TAudioClip *TAudioTrack::get_clip_at_location(const TTimeRef &location) const
{
    return m_clips.first_covering(location);
}

TAudioClip* TAudioTrack::get_clip_ending_at(const TTimeRef& t) const
{
    return m_clips.ending_at(t);
}

TAudioClip* TAudioTrack::get_clip_starting_at(const TTimeRef& t) const
{
    return m_clips.starting_at(t);
}

void TAudioTrack::clip_position_changed(TAudioClip* clip, TRealTimeTransaction& transaction)
{
    // Only the clip itself calls it, for its own track
    // (TAudioClip::publish_process_view()). A clip whose track is set before
    // it is added (a split's halves get their placement before the mutation
    // adds them) is not on the track yet: nothing changes for it. The GUI
    // side keeps its order; the schedule changes only for a clip on the
    // schedule side
    Q_ASSERT_X(clip->get_track() == this, "TAudioTrack::clip_position_changed", "a clip of another track");
    if (m_clips.contains(clip) && !clip->is_moving()) {
        m_clips.resort();
    }
    if (m_scheduledClips.contains(clip)) {
        m_rtClipSchedule.mark_changed(transaction);
    }
}

void TAudioTrack::clip_playability_changed(TRealTimeTransaction& transaction)
{
    clips_changed(transaction);
}

void TAudioTrack::clips_changed(TRealTimeTransaction& transaction)
{
    m_rtClipSchedule.mark_changed(transaction);
}

std::shared_ptr<const TClipSchedule> TAudioTrack::build_rt_clip_schedule() const
{
    // What it is for: the list the audio thread walks, made from the schedule
    // side (m_scheduledClips).
    //
    // What is in it:
    //   - every clip of the schedule side that can play (is_playable()), with
    //     its start and end now;
    //   - as the callback: the clip's process().
    //
    // Why build() sorts: the schedule side keeps the order the clips came in.
    std::vector<TScheduledClip> entries;
    entries.reserve(size_t(m_scheduledClips.size()));
    for (TAudioClip* clip : m_scheduledClips) {
        if (clip->is_playable()) {
            entries.push_back(TScheduledClip{clip->location().get_start(), clip->location().get_end(),
                                                       TClipProcessCallBack::from_method<TAudioClip, &TAudioClip::process>(clip)});
        }
    }
    return TClipSchedule::build(std::move(entries));
}

int TAudioTrack::process_clips(TProcessContext& context) T_REALTIME_SAFE
{
    const TClipSchedule* schedule = m_rtClipSchedule.rt_snapshot();
    // The cycle's range as low and high: the same in both play directions
    const TTimeRef start = context.get_start_location();
    const TTimeRef end = context.get_end_location();
    const TTimeRef low = std::min(start, end);
    const TTimeRef high = std::max(start, end);

    int result = 0;
    // Into the track's process bus, given to each clip (until the call
    // graph's builder binds each step to its bus). The search is generous at
    // the edges; the clip's own rounding decides
    AudioBus* out = get_process_bus();
    schedule->window(low, high, [&](const TScheduledClip& entry) T_REALTIME_SAFE { result |= entry.process(context, out); });
    return result;
}

void TAudioTrack::apply_clip_mutation(const QList<TAudioClip*>& clipsToAdd, const QList<TAudioClip*>& clipsToRemove)
{
    Q_ASSERT_X(!clipsToAdd.isEmpty() || !clipsToRemove.isEmpty(), "TAudioTrack::apply_clip_mutation",
               "a mutation without clips");
    for (auto* clip : clipsToRemove) {
        m_clips.remove(clip);
        emit audioClipRemoved(clip);
    }

    for (auto* clip : clipsToAdd) {
        clip->set_track(this);
        m_clips.insert(clip);
        emit audioClipAdded(clip);
    }
}

void TAudioTrack::add_to_schedule(const QList<TAudioClip*>& clips, TRealTimeTransaction& transaction)
{
    bool changed = false;
    for (TAudioClip* clip : clips) {
        Q_ASSERT_X(m_clips.contains(clip), "TAudioTrack::add_to_schedule", "a clip the GUI side does not hold");
        if (!m_scheduledClips.contains(clip)) {
            m_scheduledClips.append(clip);
            changed = true;
        }
    }
    if (!changed) {
        return;
    }
    clips_changed(transaction);
}

void TAudioTrack::remove_from_schedule(const QList<TAudioClip*>& clips, TRealTimeTransaction& transaction)
{
    bool changed = false;
    for (TAudioClip* clip : clips) {
        changed = m_scheduledClips.removeAll(clip) > 0 || changed;
    }
    if (!changed) {
        return;
    }
    clips_changed(transaction);
}

QList<TAudioClip*> TAudioTrack::load_clips(const QDomNode& node)
{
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
            // A clip saved with length 0 has nothing to play: skipped (Remon,
            // 2026-11-15). It stays in the project's resources, on no track
            if (clip->get_length() == TTimeRef::zero()) {
                TLOG_W("project", "track {}: clip {} has length 0 in the project file, not loaded",
                       m_name.toStdString(), clipElement.attribute("clip").toStdString());
                clipNode = clipNode.nextSibling();
                continue;
            }

            clip->set_track(this);
            clip->attach_to_sheet();
            clip->set_state(clip->get_dom_node());

            clipsToAdd.append(clip);

            clipNode = clipNode.nextSibling();
        }
    }

    return clipsToAdd;
}

bool TAudioTrack::has_clip(const TAudioClip* clip) const
{
    return m_clips.contains(clip);
}

bool TAudioTrack::is_scheduled(const TAudioClip* clip) const
{
    return m_scheduledClips.contains(clip);
}

int TAudioTrack::fold_process_bus_to_mono(TProcessContext& context) T_REALTIME_SAFE
{
    Q_ASSERT(m_processBus->get_channel_count() >= 2);
    TClipChannelMix::fold_to_mono(m_processBus->get_buffer(0), m_processBus->get_buffer(1), context.get_nframes_to_process());
    return 0;
}

void TAudioTrack::set_channel_count(int count)
{
    TTrack::set_channel_count(count);
    TRealTimeTransaction transaction;
    build_process_callbacks(transaction);
}

void TAudioTrack::build_process_callbacks(TRealTimeTransaction& transaction)
{
    std::vector<TProcessCallBack> callbacks;
    callbacks.reserve(3);
    if (m_recorder) {
        callbacks.push_back(TProcessCallBack::from_method<TAudioRecorder, &TAudioRecorder::process>(m_recorder));
    }
    callbacks.push_back(TProcessCallBack::from_method<TAudioTrack, &TAudioTrack::process_clips>(this));
    // A mono track: its clips' channels averaged into both, once, after all
    // of them
    if (get_channel_count() == 1) {
        callbacks.push_back(TProcessCallBack::from_method<TAudioTrack, &TAudioTrack::fold_process_bus_to_mono>(this));
    }
    m_processCallbacks.set(std::move(callbacks), transaction);
}

void TAudioTrack::toggle_show_clip_volume_automation()
{
    m_showClipVolumeAutomation = !m_showClipVolumeAutomation;
    emit automationVisibilityChanged();
}
