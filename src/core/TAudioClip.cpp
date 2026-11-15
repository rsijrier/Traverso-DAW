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

#include <cfloat>

#include "TGain.h"
#include "TAudioThreadMessageQueue.h"
#include "TContextItem.h"
#include "TBufferedAudioStreamReader.h"
#include "TAudioClip.h"
#include "TObjectFactory.h"
#include "TLocation.h"
#include "TSheet.h"
#include "TSnapList.h"
#include "TAudioTrack.h"
#include "AudioBus.h"
#include "TClipChannelMix.h"
#include "TAudioDevice.h"
#include "TAudioClipManager.h"
#include "TResourcesManager.h"
#include "TCurve.h"
#include "TFadeCurve.h"
#include "TRtTransaction.h"
#include "TProjectManager.h"
#include "TPeakPyramid.h"
#include "TPeakStream.h"
#include "TWaveform.h"
#include "TProject.h"
#include "TConfig.h"
#include "TAudioRecorder.h"
#include "TAudioPluginChain.h"
#include "GainEnvelope.h"
#include "TInputEventDispatcher.h"
#include "Debugger.h"
#include "TFloatCompare.h"

#include <algorithm>

/**
 *	\class TAudioClip
    \brief Represents (part of) an audiofile.
 */

TAudioClip::TAudioClip(const QString& name)
    : TClip()
    , m_audio(nullptr, this)
{
    PENTERCONS;
    m_name = name;
    QObject::tr("TAudioClip");

    m_track = nullptr;
    m_readSource = nullptr;
    m_isReadSourceValid = m_isMoving = false;
    m_isLocked = config().get_property("AudioClip", "LockByDefault", false).toBool();
    m_isTake = false;
    m_syncDuringDrag = false;
    m_fadeIn = nullptr;
    m_fadeOut = nullptr;
    m_audio.get_fader()->automate_port(0, true);
    // Its state shows its gain; muted, it plays at gain 0 (its node's mute
    // ramp) and keeps reading
    connect(&m_audio, &TAudioProcessingNode::gainChanged, this, &TAudioClip::stateChanged);

    update_global_configuration();
    connect(&config(), &TConfig::configChanged, this, &TAudioClip::update_global_configuration);
}

void TAudioClip::set_name(const QString& name)
{
    m_name = name;
    emit stateChanged();
}

TAudioClip::TAudioClip(const QDomNode& node)
    : TAudioClip("")
{
    PENTERCONS;

    QDomElement e = node.toElement();
    m_readSourceId = TObjectFactory::read_reference<AudioSourceTag>(e, "audiosource").value_or(AudioSourceId());
    m_name = e.attribute( "clipname", "" ) ;
    m_audio.set_muted(e.attribute( "mute", "" ).toInt());
    const TTimeRef length(e.attribute( "length", "0" ).toLongLong());
    m_sourceStartLocation = TTimeRef(e.attribute( "sourcestart", "" ).toLongLong());

    m_sourceEndLocation = m_sourceStartLocation + length;
    TTimeRef location(e.attribute( "trackstart", "" ).toLongLong());
    m_domNode = m_domDocument.importNode(node, true);
    move_to_location(location);
}

TAudioClip::~TAudioClip()
{
    PENTERDES;
    if (m_readSource) {
        Q_ASSERT(m_track);
        get_sheet()->remove_audio_source_from_diskio(m_readSource);
    }

    delete m_waveform;
}

void TAudioClip::init()
{
}

void TAudioClip::update_global_configuration()
{
    m_syncDuringDrag = config().get_property("AudioClip", "SyncDuringDrag", false).toBool();
}

int TAudioClip::set_state(const QDomNode& node)
{
    PENTER;

    Q_ASSERT(m_track);

    QDomElement e = node.toElement();

    m_isTake = e.attribute( "take", "").toInt();
    m_isLocked = e.attribute( "locked", "0" ).toInt();
    m_readSourceId = TObjectFactory::read_reference<AudioSourceTag>(e, "audiosource").value_or(AudioSourceId());
    m_audio.set_muted(e.attribute( "mute", "" ).toInt());

    bool ok;
    m_sourceStartLocation = TTimeRef(e.attribute( "sourcestart", "" ).toLongLong(&ok));
    const TTimeRef length(e.attribute( "length", "0" ).toLongLong(&ok));
    m_sourceEndLocation = m_sourceStartLocation + length;

    emit stateChanged();

    {
        // A transaction opened while another one is open joins it: it hands its
        // changes to the outermost one and publishes nothing itself. When a
        // project loads, that is the transaction TProjectManager opens around
        // the load (TSheet::set_state() opens one too, which joins it as well),
        // so the fades reach the audio thread with the whole project in one
        // event. When a clip is copied, this one publishes them.
        TRtTransaction transaction;

        QDomElement fadeInNode = node.firstChildElement("FadeIn");
        if (!fadeInNode.isNull()) {
            if (!m_fadeIn) {
                TFadeCurve* fade = TObjectFactory::make_derived<FadeInCurveTag>(this, transaction);
                fade->set_parent_timeline_entity(this);
                add_fade(fade, transaction);
            }
            m_fadeIn->set_state( fadeInNode );
        }

        QDomElement fadeOutNode = node.firstChildElement("FadeOut");
        if (!fadeOutNode.isNull()) {
            if (!m_fadeOut) {
                TFadeCurve* fade = TObjectFactory::make_derived<FadeOutCurveTag>(this, transaction);
                fade->set_parent_timeline_entity(this);
                add_fade(fade, transaction);
            }
            m_fadeOut->set_state( fadeOutNode );
        }
    }

    QDomNode pluginChainNode = node.firstChildElement("PluginChain");
    if (!pluginChainNode.isNull()) {
        m_audio.get_plugin_chain()->set_state(pluginChainNode);
    }

    // Curves rely on our start position, so only set the start location
    // after curves (those created in plugins too!) are inited and having
    // their state set.
    TTimeRef location(e.attribute( "trackstart", "" ).toLongLong(&ok));
    move_to_location(location);

    return 1;
}

QDomNode TAudioClip::get_state( QDomDocument doc )
{
    QDomElement node = doc.createElement("Clip");
    node.setAttribute("trackstart", get_location_start().universal_frame());
    node.setAttribute("sourcestart", m_sourceStartLocation.universal_frame());
    node.setAttribute("length", get_length().universal_frame());
    node.setAttribute("mute", m_audio.is_muted());
    node.setAttribute("take", m_isTake);
    node.setAttribute("clipname", m_name );
    TObjectFactory::write(node, object_id());
    // A removed clip keeps m_track for undo; its project's resources manager
    // knows whether it is in use. Clips of a removed track or song still count
    // as in use (T96)
    if (m_track && get_sheet()->get_project()->get_audiosource_manager()->is_clip_in_use(object_id())) {
        TObjectFactory::write_owner(node, m_track->object_id());
    }
    node.setAttribute("locked", m_isLocked);

    if (m_readSourceId.is_valid()) {
        TObjectFactory::write_reference(node, "audiosource", m_readSourceId);
    }

    if (m_fadeIn) {
        node.appendChild(m_fadeIn->get_state(doc));
    }
    if (m_fadeOut) {
        node.appendChild(m_fadeOut->get_state(doc));
    }

    QDomNode pluginChainNode = doc.createElement("PluginChain");
    pluginChainNode.appendChild(m_audio.get_plugin_chain()->get_state(doc));
    node.appendChild(pluginChainNode);

    return node;
}

bool TAudioClip::validate_split_boundary(const TTimeRef& splitLocation) const
{
    TTimeRef start = get_location_start();
    TTimeRef end = get_location_end();

    return (splitLocation > (start + TTimeRef(1)) && splitLocation < (end - TTimeRef(1)));
}

TSplitMutationResult TAudioClip::calculate_split_mutation(const TTimeRef& splitLocation)
{
    Q_ASSERT(validate_split_boundary(splitLocation));
    TSplitMutationResult result;

    // get_clip() returns copies of this clip, including gain and lock state, each
    // with its own read source. Clips must not share a read source: it holds the
    // clip's source start and location window.
    TAudioClip* leftClip = resources_manager()->get_clip(object_id());
    TAudioClip* rightClip = resources_manager()->get_clip(object_id());
    Q_ASSERT(leftClip && rightClip);

    for (TAudioClip* c : {leftClip, rightClip}) {
        // The copy got its read source after it was attached to its sheet,
        // attach it again so the read source is added to the sheet's disk io.
        c->set_track(m_track);
        c->attach_to_sheet();
    }

    TTimeRef distanceToSplit = splitLocation - get_location_start();

    // Use the setters, they keep the length and the read source in sync
    leftClip->set_source_end_location(m_sourceStartLocation + distanceToSplit);
    leftClip->move_to_location(get_location_start());
    leftClip->reset_fade_out();

    rightClip->set_source_start_location(m_sourceStartLocation + distanceToSplit);
    rightClip->move_to_location(splitLocation);
    rightClip->reset_fade_in();

    result.toRemove.append(this);
    result.toAdd.append(leftClip);
    result.toAdd.append(rightClip);

    return result;
}


void TAudioClip::toggle_lock()
{
    m_isLocked = !m_isLocked;
    emit lockChanged();
}

void TAudioClip::playability_changed()
{
    if (m_track) {
        // Joins the transaction of a larger change, if one is open
        TRtTransaction transaction;
        m_track->clip_playability_changed(transaction);
    }
}

bool TAudioClip::is_playable() const
{
    const bool stopSyncDueMove = m_isMoving && !m_syncDuringDrag;
    return !m_recorder && !stopSyncDueMove;
}

void TAudioClip::set_source_active(bool active)
{
    if (m_readSource) {
        m_readSource->set_active(active);
    }
}

void TAudioClip::removed_from_track()
{
    m_readSource->set_active(false);
}

void TAudioClip::set_left_edge(const TTimeRef &location)
{
    // The source start and the position change together: one transaction,
    // so the audio thread never sees the new source start at the old start
    TRtTransaction transaction;
    TTimeRef newLeftLocation = location;

    if (newLeftLocation < TTimeRef()) {
        newLeftLocation = TTimeRef();
    }

    if (newLeftLocation < get_location_start()) {

        TTimeRef availableTimeLeft = extandable_lenght_left();

        TTimeRef movingToLeft = get_location_start() - newLeftLocation;

        if (movingToLeft > availableTimeLeft) {
            movingToLeft = availableTimeLeft;
        }

        set_source_start_location( m_sourceStartLocation - movingToLeft );
        move_to_location(get_location_start() - movingToLeft);
    } else if (newLeftLocation > get_location_start()) {

        TTimeRef availableTimeRight = source_range_length();

        TTimeRef movingToRight = newLeftLocation - get_location_start();

        if (movingToRight > (availableTimeRight - TTimeRef(nframes_t(4), get_rate())) ) {
            movingToRight = (availableTimeRight - TTimeRef(nframes_t(4), get_rate()));
        }

        set_source_start_location( m_sourceStartLocation + movingToRight );
        move_to_location(get_location_start() + movingToRight);
    }
    emit edgeMoved(true);
}

void TAudioClip::move_shared_edge(TAudioClip& left, TAudioClip& right, const TTimeRef& location)
{
    TRtTransaction transaction;
    left.set_right_edge(location);
    right.set_left_edge(location);
}

void TAudioClip::set_right_edge(const TTimeRef &location)
{
    TRtTransaction transaction;
    TTimeRef newRightLocation = location;

    if (newRightLocation < TTimeRef()) {
        newRightLocation = TTimeRef();
    }

    if (newRightLocation > get_location_end()) {

        TTimeRef availableTimeRight = extandable_length_right();

        TTimeRef movingToRight = newRightLocation - get_location_end();

        if (movingToRight > availableTimeRight) {
            movingToRight = availableTimeRight;
        }

        set_source_end_location( m_sourceEndLocation + movingToRight );
        set_track_end_location( get_location_end() + movingToRight );

    } else if (newRightLocation < m_location.get_end()) {

        TTimeRef availableTimeLeft = source_range_length();

        TTimeRef movingToLeft = get_location_end() - newRightLocation;

        if (movingToLeft > availableTimeLeft - TTimeRef(nframes_t(4), get_rate())) {
            movingToLeft = availableTimeLeft - TTimeRef(nframes_t(4), get_rate());
        }

        set_source_end_location( m_sourceEndLocation - movingToLeft);
        set_track_end_location( get_location_end() - movingToLeft );
    }
    emit edgeMoved(false);
}

TTimeRef TAudioClip::extandable_length_right() const
{
    return m_sourceLength - m_sourceEndLocation;
}

TTimeRef TAudioClip::extandable_lenght_left() const
{
    return m_sourceStartLocation;
}

void TAudioClip::set_source_start_location(const TTimeRef& location)
{
    Q_ASSERT(m_readSource);

    m_sourceStartLocation = location;
    m_readSource->set_source_start_location(location);
}

void TAudioClip::set_source_end_location(const TTimeRef& location)
{
    m_sourceEndLocation = location;
}

void TAudioClip::move_to_location(const TTimeRef& location)
{
    PENTER2;

    // Start and end at once: a reader of the length between the two would
    // see the old end with the new start
    m_audio.get_fader()->get_curve()->set_start_offset(location);
    m_location.set_range(location, location + source_range_length());

    location_set();
}

void TAudioClip::set_track_end_location(const TTimeRef& location)
{
    m_location.set_end(location);
    location_set();
}

void TAudioClip::location_set()
{
    // Every position change ends here. The new position goes to the audio
    // thread (publish_process_view()), during a drag only when the clip is
    // heard while dragged (SyncDuringDrag). Otherwise the drop publishes it
    // once (set_as_moving(false)).
    if (!m_isMoving || m_syncDuringDrag) {
        publish_process_view();
    }

    // The snap list is updated after the drop only (the track's order too, in
    // clip_position_changed())
    if ( (!is_moving()) && m_track) {
        get_sheet()->get_snap_list()->mark_dirty();
    }
}

void TAudioClip::publish_process_view()
{
    // Joins the transaction of the user action when one is open
    TRtTransaction transaction;
    m_processView.set(ProcessView{m_location.get_start(), m_location.get_end(), m_sourceStartLocation}, transaction);
    // The track's clip schedule in the same transaction: one user action,
    // one cycle. And the track's index (m_clips) back in order, unless the
    // clip is being dragged
    if (m_track) {
        m_track->clip_position_changed(this, transaction);
    }
}

void TAudioClip::set_fade_in_length(const TTimeRef& length)
{
    TRtTransaction transaction;
    if (!m_fadeIn) {
        create_fade(TFadeCurve::FadeIn, transaction);
    }
    m_fadeIn->set_length(length, transaction);
}

void TAudioClip::set_fade_out_length(const TTimeRef& length)
{
    TRtTransaction transaction;
    if (!m_fadeOut) {
        create_fade(TFadeCurve::FadeOut, transaction);
    }
    m_fadeOut->set_length(length, transaction);
}

void TAudioClip::set_selected(bool /*selected*/)
{
    emit stateChanged();
}

//
//  Function called in RealTime AudioThread processing path
//
int TAudioClip::process(TProcessContext &context) T_REALTIME_SAFE
{
    // Handle silence clips
    if (get_channel_count() == 0) {
        return 0;
    }

    nframes_t nframes = context.get_nframes_to_process();
    const TTimeRef startLocation = context.get_start_location();
    AudioBus* bus = context.get_ringbuffer_read_bus();

    if (!m_isReadSourceValid) {
        return 0;
    }

    if (!m_readSource->is_active()) {
        return 0;
    }

    if (TFloatCompare::is_nearly_zero(m_audio.get_gain())) {
        return 0;
    }

    // The position, once: nothing else of it is read on this thread
    const ProcessView& view = m_processView.rt_value();

    Q_ASSERT(m_track);
    Q_ASSERT(m_readSource);

    TTimeRef fileLocation;
    uint outputRate = m_readSource->get_output_rate();
    // At most the channels of the clip render bus: of a source with more,
    // the rest is not played until the routing knows where they go
    const uint channelcount = std::min(get_channel_count(), bus->get_channel_count());

    // Which frames of this cycle belong to the clip: from offset, framesToProcess
    // of them.
    //
    // How: the clip's start and end, as positions in this cycle, rounded to a
    // frame with frame_nearest(). That is the same rounding the stream reader
    // uses when it fills its slots, so the clip and its reader always agree on
    // which frame is the first.
    //
    // No frames in this cycle when:
    //   - the first frame rounds into the next cycle, or
    //   - the end rounds to the start of this cycle (or before).
    // Otherwise offset < nframes and framesToProcess > 0, as the assert checks.
    const qint64 first = TTimeRef::frame_nearest(view.start - startLocation, outputRate);
    const qint64 end = std::min<qint64>(TTimeRef::frame_nearest(view.end - startLocation, outputRate), nframes);
    if (first >= qint64(nframes) || end <= std::max<qint64>(first, 0)) {
        return 0;
    }
    const nframes_t offset = TTimeRef::to_nframes(std::max<qint64>(first, 0));
    const nframes_t framesToProcess = TTimeRef::to_nframes(end) - offset;
    Q_ASSERT(offset < nframes && framesToProcess > 0 && offset + framesToProcess <= nframes);

    fileLocation = (startLocation - view.start + view.sourceStart);
    if (offset != 0) {
        TLOG_RT_D("clip", "file location with offset {}", offset);
    }

    // Read the frames from the ringbuffers
    nframes_t readFrames = m_readSource->ringbuffer_read(context, fileLocation);


    if (readFrames == 0) {
        bus->silence_buffers();
        return 0;
    }

    // The slot holds the file on past the clip's end: in the clip's last
    // cycle the frames after its end are silence, so they do not sound with
    // what follows (a clip split there plays them itself, from the same
    // rounded position on)
    const nframes_t clipEnd = offset + framesToProcess;
    if (clipEnd < nframes) {
        for (uint chan = 0; chan < channelcount; ++chan) {
            bus->get_buffer(chan).silence(clipEnd, nframes - clipEnd);
        }
    }

    // The slot holds the file from the clip's first frame to the end of the
    // cycle: the stream reader put its offset where the clip starts, with
    // the same rounding as above
    Q_ASSERT(readFrames == nframes - offset);

    for (TFadeCurve* fade : m_fades.rt_items()) {
        fade->process(context, view.start, view.end);
    }

    TTimeRef faderEndLocation = fileLocation + TTimeRef(readFrames, outputRate);

    // FIXME: offset is no longer given to fader, so how to deal with partial buffer processing?
    m_audio.get_fader()->process_gain(bus, fileLocation, faderEndLocation, readFrames, channelcount);

    // Its mute, after its fader: muted, it has read and plays nothing
    m_audio.apply_mute_gain(context, bus);
    if (m_audio.mute_silences_cycle()) {
        return 0;
    }

    AudioBus* processBus = m_track->get_process_bus();

    // Into the track's render bus, the whole cycle (the frames outside the
    // clip are silent). A stereo clip on a mono track plays as mono
    // (TClipChannelMix.h)
    const TClipChannelMode mode = channelcount > 1 && m_track->audio()->is_mono() ? TClipChannelMode::Downmix
                                                                                  : TClipChannelMode::Normal;
    Q_ASSERT(channelcount >= 1 && channelcount <= 2);
    const TChannelBuffer* const clipChannels[2] = {&bus->get_buffer(0), channelcount > 1 ? &bus->get_buffer(1) : nullptr};
    TClipChannelMix::mix(mode, clipChannels, channelcount, processBus->get_buffer(0), processBus->get_buffer(1), nframes);

    return 1;
}

TCommand* TAudioClip::lock()
{
    toggle_lock();
    return nullptr;
}

void TAudioClip::reset_fade_in()
{
    if (m_fadeIn) {
        TRtTransaction transaction;
        m_fadeIn->set_length(TTimeRef(), transaction);
    }
}

void TAudioClip::reset_fade_out()
{
    if (m_fadeOut) {
        TRtTransaction transaction;
        m_fadeOut->set_length(TTimeRef(), transaction);
    }
}

TAudioClip* TAudioClip::create_copy( )
{
    PENTER;
    Q_ASSERT(m_track);
    QDomDocument doc("AudioClip");
    QDomNode clipState = get_state(doc);
    auto clip = get_sheet()->get_project()->objects().make<TAudioClip>(m_name);
    clip->set_track(m_track);
    clip->attach_to_sheet();
    clip->set_state(clipState);
    return clip;
}

void TAudioClip::set_audio_source(TBufferedAudioStreamReader* rs)
{
    PENTER;

    if (!rs) {
        m_isReadSourceValid = false;
        return;
    }

    if (rs->get_error() < 0) {
        m_isReadSourceValid = false;
    } else {
        m_isReadSourceValid = true;
    }

    m_readSource = rs;    
    m_readSource->set_source_start_location(get_source_start_location());
    m_readSourceId = rs->object_id();
    m_sourceLength = rs->get_length();
    sync_location_to_stream();
    connect(&m_location, &TLocation::locationChanged, this, &TAudioClip::sync_location_to_stream);

    // An empty source range means we are importing stuff instead of reloading from project file.
    // it's a bit weak this way, hopefull I'll get up something better in the future.
    // The positioning-length-offset and such stuff is still a bit weak :(
    // NOTE: don't change, a finished take (take_file_written()) empties the range for this check !!!
    if (m_sourceEndLocation == m_sourceStartLocation) {
        m_sourceEndLocation = rs->get_length();
    }

    playability_changed();

    // A take that is recorded keeps the recording's waveform: its peak file is
    // the recording's part file until post-processing renames it, and a
    // build of it would be a second writer of the same peak file
    if (!m_recorder) {
        delete m_waveform;
        m_waveform = nullptr;
        if (m_isReadSourceValid) {
            // Built in the idle time of this clip's sheet's DiskIO
            m_waveform = new TWaveform(rs, [this](const QString& audioPath, const QString& peakPath, uint rate, int channelCount,
                                                  qint64 frames) {
                return m_track ? get_sheet()->request_peak_build(audioPath, peakPath, rate, channelCount, frames) : TPeakBuild{};
            });
            if (m_track) {
                m_waveform->prepare();
            }
        }
    }

    // This will also emit locationChanged() which is more or less what we want.
    set_track_end_location(m_location.get_start() + source_range_length());
}

void TAudioClip::sync_location_to_stream()
{
    Q_ASSERT(m_readSource);

    m_readSource->set_stream_location_window(get_location_start(), get_location_end());
}

uint TAudioClip::get_channel_count( ) const T_REALTIME_SAFE
{
    if (m_readSource) {
        return m_readSource->get_channel_count();
    }

    return 0;
}

TTimeRef TAudioClip::get_length() const
{
    if (m_recorder) {
        return m_recorder->captured_length();
    }
    return m_location.get_length();
}

void TAudioClip::become_take(const TAudioRecorder* recorder)
{
    Q_ASSERT(recorder && !m_recorder);
    m_isTake = true;
    m_recorder = recorder;
    // The clip hears of the end twice, on purpose: take_file_written() lets
    // go of the recorder when the file is written, and takeFinished() comes
    // later, from the recorder's finished(). The session lets the recorder
    // emit that (file_opened()) only after an empty take left its track. One
    // signal at the first moment would show the views an empty take that
    // finishes before it goes
    connect(recorder, &TAudioRecorder::finished, this, &TAudioClip::takeFinished);
    // Painted from level 0 of its peak file until the take is finished
    delete m_waveform;
    m_waveform = new TWaveform(recorder->peaks());
}

bool TAudioClip::is_recording() const
{
    return m_recorder && !m_recorder->is_finishing();
}

bool TAudioClip::is_take_finishing() const
{
    return m_recorder && m_recorder->is_finishing();
}

void TAudioClip::take_file_written(TBufferedAudioStreamReader* source)
{
    Q_ASSERT(m_recorder && source);
    m_recorder = nullptr;
    // An empty range: set_audio_source() takes the whole file
    m_sourceEndLocation = m_sourceStartLocation;
    set_audio_source(source);
}

TSheet* TAudioClip::get_sheet( ) const
{
    Q_ASSERT(m_track);
    return m_track->get_sheet();
}

TAudioTrack* TAudioClip::get_track( ) const
{
    Q_ASSERT(m_track);
    return m_track;
}

// Not done by set_track(): the track calls that on every add, undo, redo and
// move, and the read source would be added to the disk io again
void TAudioClip::attach_to_sheet()
{
    Q_ASSERT(m_track);
    TSheet* sheet = m_track->get_sheet();

    if (m_readSource && m_isReadSourceValid) {
        sheet->add_audio_source_to_diskio(m_readSource);
    } else {
        PWARN("AudioClip::attach_to_sheet() : no ReadSource available!!");
    }

    // The peak file is needed before the clip is ever seen
    if (m_waveform) {
        m_waveform->prepare();
    }

    set_history_stack(sheet->get_history_stack());
    m_audio.get_plugin_chain()->set_session(sheet);
}


// TODO: this function is (also) called from the GUI thread when moving a clip from one track
//      to another. When this clip is being 'played' during the move, m_track is changed in the gui
//      thread, but we use m_track in ::process(). Could this result in an invalid pointer?
void TAudioClip::set_track( TAudioTrack * track )
{
    // Only the pointer. The clip plays once the track has it in m_clips
    // (TAudioTrack::apply_clip_mutation()). Mute and solo change no list:
    // they set the node's gain target.
    m_track = track;
}

bool TAudioClip::is_selected( )
{
    Q_ASSERT(m_track);
    return get_sheet()->get_audioclip_manager()->is_clip_in_selection(this);
}

bool TAudioClip::is_take( ) const
{
    return m_isTake;
}

uint TAudioClip::get_bitdepth( ) const
{
    if (m_readSource) {
        return m_readSource->get_bit_depth();
    }

    Q_ASSERT_X(m_track, "TAudioClip::get_bitdepth", "a clip without a source answers its sheet's device");
    return get_sheet()->audio_device().get_bit_depth();

}

uint TAudioClip::get_rate( ) const
{
    // The source's rate: the file's
    if (m_readSource) {
        return m_readSource->get_sample_rate();
    }

    // No source yet (a take being recorded): the rate it is written at,
    // its sheet's project's
    Q_ASSERT_X(m_track, "TAudioClip::get_rate", "a clip without a source answers its sheet's project rate");
    return get_sheet()->get_project()->project_rate();
}

TTimeRef TAudioClip::get_source_length( ) const
{
    return m_sourceLength;
}

float TAudioClip::calculate_normalization_factor(float targetdB)
{
    float target = TGain::from_dB(targetdB);

    if (TFloatCompare::is_nearly_one(target)) {
        /* do not normalize to precisely 1.0 (0 dBFS), to avoid making it appear
           that we may have clipped.
        */
        target -= FLT_EPSILON;
    }

    // From the peak pyramid plus a few samples, at most 0.006 dB above the
    // real peak (the gain is never too high); -1 while the peak
    // file is still being built
    audio_sample_t maxamp = m_waveform ? m_waveform->max_amplitude(m_sourceStartLocation, m_sourceEndLocation) : -1.0f;
    if (maxamp < 0.0f) {
        PWARN("AudioClip::normalization: the waveform's peak data is not ready yet");
        return m_audio.get_gain();
    }

    if (TFloatCompare::is_nearly_zero(maxamp)) {
        PWARN("AudioClip::normalization: max amplitude == 0");
        /* don't even try */
        return m_audio.get_gain();
    }

    if (TFloatCompare::nearly_equal(maxamp, target)) {
        PWARN("AudioClip::normalization: max amplitude == target amplitude");
        /* we can't do anything useful */
        return m_audio.get_gain();
    }

    /* compute scale factor */
    return float(target/maxamp);
}

// Returns fade in curve, creates one if it does not exist
TFadeCurve * TAudioClip::get_fade_in()
{
    if (!m_fadeIn) {
        set_fade_in_length(TTimeRef());
        Q_ASSERT(m_fadeIn);
    }
    return m_fadeIn;
}

// Returns fade out curve, creates one if it does not exist
TFadeCurve * TAudioClip::get_fade_out()
{
    if (!m_fadeOut) {
        set_fade_out_length(TTimeRef());
        Q_ASSERT(m_fadeOut);
    }
    return m_fadeOut;
}

void TAudioClip::add_fade(TFadeCurve* fade, TRtTransaction& transaction)
{
    m_fades.add(fade, transaction);

    if (fade->get_fade_type() == TFadeCurve::FadeIn) {
        m_fadeIn = fade;
    } else if (fade->get_fade_type() == TFadeCurve::FadeOut) {
        m_fadeOut = fade;
    }
}

// The fade, its first state and its place in the clip reach the audio thread
// together, as part of transaction
TFadeCurve* TAudioClip::create_fade(int fadeType, TRtTransaction& transaction)
{
    if (fadeType != TFadeCurve::FadeIn && fadeType != TFadeCurve::FadeOut) {
        PERROR("FadeType unknown");
        return nullptr;
    }

    // A new fade has the default shape, the "Fast" preset
    TFadeCurve* fadeCurve = fadeType == TFadeCurve::FadeIn ? TObjectFactory::make_derived<FadeInCurveTag>(this, transaction)
                                                           : TObjectFactory::make_derived<FadeOutCurveTag>(this, transaction);
    fadeCurve->set_history_stack(get_history_stack());
    fadeCurve->set_parent_timeline_entity(this);

    add_fade(fadeCurve, transaction);

    emit fadeAdded(fadeCurve);

    return fadeCurve;
}

QDomNode TAudioClip::get_dom_node() const
{
    return m_domNode;
}

bool TAudioClip::has_track() const
{
    return m_track != nullptr;
}

void TAudioClip::set_as_moving(bool moving)
{
    // First, so the change of whether it plays and, on the drop, its new
    // position reach the audio thread together, also without an outer
    // transaction.
    TRtTransaction transaction;
    m_isMoving = moving;
    m_location.set_snappable(!m_isMoving);
    playability_changed();

    // if moving is false, then the user stopped moving this audioclip
    // this is the point where we have to emit locationChanged() to notify
    // AudioTrack and GUI of the changed clip position
    if (!moving) {
        // The drop: the position to the audio thread once, with the track's
        // order, in the same transaction
        publish_process_view();
        if (m_track) {
            m_location.set_moving(false);
        }
    }
}

