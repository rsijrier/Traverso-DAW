/*
Copyright (C) 2005-2010 Remon Sijrier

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

#include <QTextStream>
#include <QString>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QMap>
#include <QDebug>

#include <commands.h>

#include "TGain.h"
#include "TAudioDevice.h"
#include "TPeakPyramid.h"
#include "AudioBus.h"
#include "TAudioDeviceClient.h"
#include "TProjectManager.h"
#include "TInformUser.h"
#include "TSheet.h"
#include "TProject.h"
#include "TObjectFactory.h"
#include "TWorkspace.h"
#include "TAudioTrack.h"
#include "TAudioClip.h"
#include "TAudioRecorder.h"
#include "TAudioTake.h"
#include "TPeakStream.h"
#include "TRtTransaction.h"
#include "TExportSpecification.h"
#include "TIOScheduler.h"
#include "TBufferedAudioStreamReader.h"
#include "TResamplerSettings.h"
#include "TBufferedAudioStreamWriter.h"
#include "TAudioClipManager.h"
#include "TAudioThreadMessageQueue.h"
#include "TSelectionService.h"
#include "TSnapList.h"
#include "TBusTrack.h"
#include "TConfig.h"
#include "TUndoCommand.h"
#include "TLog.h"
#include "TRecordingCommand.h"
#include "TResourcesManager.h"
#include "TTimeLineRuler.h"
#include "TTimeLineMarker.h"
#include "TInputEventDispatcher.h"                       
#include "TSend.h"
#include "TAudioPlugin.h"
#include "TAudioPluginChain.h"
#include "TLocation.h"
#include "Debugger.h"


/**	\class TSheet
	\brief The 'work space' (as in WorkSheet) holding the Track 's and the Master Out AudioBus
	
	A TSheet processes each Track, and mixes the result into it's Master Out AudioBus.
	TSheet connects it's Client to the AudioDevice, to become part of audio processing
	chain. The connection is instantiated by Project, who owns the TSheet objects.
 
 
 */


TSheet::TSheet(SongId id, TProject* project, int numtracks)
    : TSession(project->audio_device())
    , m_project(project)
    , m_objectId(id)
{
    PENTERCONS;
    m_name = tr("Sheet %1").arg(project->get_num_sheets() + 1);
    m_artists = tr("No artists name set");

    init();

    TRtTransaction transaction;

    // A new song's master sends to the project's master
    m_masterOutBusTrack->add_default_post_send();

    for (int i=1; i <= numtracks; i++) {
        int height = TAudioTrack::INITIAL_HEIGHT;
        QString trackname = QString("Audio Track %1").arg(i);
        TAudioTrack* track = new_audio_track(trackname, height);
        private_add_track(track, transaction);
    }

    resize_buffers(audio_device().get_buffer_size());
}

TSheet::TSheet(SongId id, TProject* project, const QDomNode& node)
    : TSession(project->audio_device())
    , m_project(project)
    , m_objectId(id)
{
    PENTERCONS;

    init();
}

TSheet::~TSheet()
{
    PENTERDES;

    // Its streams went before (~TProject deletes the clips first); the
    // schedulers are the application's
    m_readScheduler->remove_group(&m_ioGroup);
    close_running_takes();
    delete m_masterOutBusTrack;
    delete m_renderBus;
    delete m_clipRenderBus;
    delete get_history_stack();
    delete m_audiodeviceClient;
}

void TSheet::init()
{
    PENTER2;

    QObject::tr("TSheet");

    set_transport_seeking_state(false);
    set_transport_locate_requested_state(false);
    set_transport_stop_requested_state(false);

    // The application's schedulers: this song is a group in the read one
    m_readScheduler = pm().get_read_scheduler();
    m_readScheduler->set_output_sample_rate(audio_device().get_sample_rate());
    m_readScheduler->set_buffer_size(audio_device().get_buffer_size());
    m_readScheduler->set_resampler(configured_resampler());
    m_readScheduler->add_group(&m_ioGroup);
    update_idle_limit();

    connect(m_readScheduler, &TIOScheduler::seekFinished, this, [this](TIOGroup* group) {
        if (group == &m_ioGroup) {
            seek_finished();
        }
    }, Qt::QueuedConnection);

    m_writeScheduler = pm().get_write_scheduler();
    m_writeScheduler->set_buffer_size(audio_device().get_buffer_size());

    m_audioClipManager = new TAudioClipManager(this);
    set_related_context_item( m_audioClipManager );
    m_selectionService = new TSelectionService(this);
    create_history_stack();
    m_timeLineRuler = TObjectFactory::make_derived<RulerTag>(this);
    m_timeLineRuler->set_history_stack(get_history_stack());

    connect(this, &TSheet::prepareRecording, this, &TSheet::prepare_recording);
    connect(this, &TSession::transportStopped, this, &TSheet::stop_takes_at_transport_stop);
    connect(&config(), &TConfig::configChanged, this, &TSheet::config_changed);

    TAudioBusConfiguration busConfig;
    busConfig.name = "Sheet Render Bus";
    busConfig.channelcount = 2;
    busConfig.type = "output";
    busConfig.isInternalBus = true;
    m_renderBus = new AudioBus(audio_device(), busConfig);

    busConfig.name = "Sheet Clip Render Bus";
    m_clipRenderBus = new AudioBus(audio_device(), busConfig);

    // One to one with the sheet: their ids are derived from the sheet's
    MasterOutSubGroup* master = TObjectFactory::make_derived<SongMasterTag>(this, tr("Sheet Master"));
    [[maybe_unused]] bool added = m_project->object_pool().add<SongMasterTag>(master);
    Q_ASSERT(added);
    m_masterOutBusTrack = master;
    m_masterOutBusTrack->audio()->set_gain(0.5);

    resize_buffers(audio_device().get_buffer_size());

    m_resumeTransport = m_readyToRecord = false;

    m_changed = m_isRecording = m_prepareRecording = false;

    m_audiodeviceClient = new TAudioDeviceClient(QString::fromStdString(object_id().to_string()));
    m_audiodeviceClient->set_process_callback(
        TProcessCallBack::from_method<TSheet, &TSheet::process>(this)
        );

    m_audiodeviceClient->set_transport_control_callback(
        TTransportControlCallBack::from_method<TSheet, &TSheet::transport_control>(this)
        );
}

int TSheet::set_state( const QDomNode & node )
{
    PENTER;

    // All tracks and clips of the sheet reach the audio thread as one change
    TRtTransaction transaction;

    QDomNode propertiesNode = node.firstChildElement("Properties");
    QDomElement e = propertiesNode.toElement();

    m_name = e.attribute( "title", "" );
    m_artists = e.attribute( "artists", "" );
    set_audio_sources_dir(e.attribute("audiosourcesdir", ""));
    m_scrollBarXValue = e.attribute("sbx", "0").toInt();
    m_scrollBarYValue = e.attribute("sby", "0").toInt();

    bool ok;
    m_workLocation = e.attribute( "m_workLocation", "0").toLongLong(&ok);
    TTimeRef transportLocation = TTimeRef(e.attribute( "transportlocation", "0").toLongLong(&ok));

    // Start seeking to the 'old' transport pos
    set_transport_location(transportLocation);
    set_snapping(e.attribute("snapping", "0").toInt());

    // TTimeLineRuler used to be called TimeLine so to keep old projects
    // working and not lose Markers (which are a child node of TimeLine
    // we keep calling it TimeLine (?)
    m_timeLineRuler->set_state(node.firstChildElement("TimeLine"));


    QDomNode masterOutNode = node.firstChildElement("MasterOut");
    // Force the proper name for our Master Bus Track
    m_masterOutBusTrack->set_name("Sheet Master");
    m_masterOutBusTrack->set_state(masterOutNode.firstChildElement());

    QDomNode busTracksNode = node.firstChildElement("BusTracks");
    QDomNode busTrackNode = busTracksNode.firstChild();

    while(!busTrackNode.isNull()) {
        TBusTrack* busTrack = m_project->objects().load<TBusTrack>(busTrackNode.toElement(), this, busTrackNode);
        busTrack->set_state(busTrackNode);
        private_add_track(busTrack, transaction);

        busTrackNode = busTrackNode.nextSibling();
    }

    QDomNode tracksNode = node.firstChildElement("Tracks");
    QDomNode trackNode = tracksNode.firstChild();

    while(!trackNode.isNull()) {
        TAudioTrack* track = m_project->objects().load<TAudioTrack>(trackNode.toElement(), this, trackNode);
        track->set_state(trackNode);
        private_add_track(track, transaction);

        trackNode = trackNode.nextSibling();
    }

    m_audioClipManager->set_state(node.firstChildElement("ClipManager"));

    // Muted by solo follows from the solos the tracks loaded with; a file's
    // old "mutedbysolo" is not read
    apply_solo_state();

    QDomNode workSheetsNode = node.firstChildElement("WorkSheets");
    QDomNode workSheetNode = workSheetsNode.firstChild();

    while(!workSheetNode.isNull()) {
        TWorkspace* childSession = m_project->objects().load<TWorkspace>(workSheetNode.toElement(), this);
        childSession->set_state(workSheetNode);
        add_child_session(childSession);

        workSheetNode = workSheetNode.nextSibling();
    }

    // After the clips: the largest zoom out follows the sheet's length
    set_hzoom(e.attribute("hzoom", "4096").toDouble());

    return 1;
}

QDomNode TSheet::get_state(QDomDocument doc, bool istemplate)
{
    QDomElement sheetNode = doc.createElement("Sheet");

    TObjectFactory::write(sheetNode, object_id());

    QDomElement properties = doc.createElement("Properties");
    properties.setAttribute("title", m_name);
    properties.setAttribute("artists", m_artists);
    properties.setAttribute("audiosourcesdir", m_audioSourcesDir);
    properties.setAttribute("m_workLocation", m_workLocation.universal_frame());
    properties.setAttribute("transportlocation", get_transport_location().universal_frame());
    properties.setAttribute("hzoom", m_hzoom);
    properties.setAttribute("sbx", m_scrollBarXValue);
    properties.setAttribute("sby", m_scrollBarYValue);
    properties.setAttribute("snapping", m_isSnapOn);
    sheetNode.appendChild(properties);

    sheetNode.appendChild(m_audioClipManager->get_state(doc));

    sheetNode.appendChild(m_timeLineRuler->get_state(doc));

    QDomNode masterOutNode = doc.createElement("MasterOut");
    masterOutNode.appendChild(m_masterOutBusTrack->get_state(doc, istemplate));
    sheetNode.appendChild(masterOutNode);

    QDomNode tracksNode = doc.createElement("Tracks");

    foreach(TAudioTrack* track, m_audioTracks.gui_items()) {
        tracksNode.appendChild(track->get_state(doc, istemplate));
    }

    sheetNode.appendChild(tracksNode);


    QDomNode busTracksNode = doc.createElement("BusTracks");
    foreach(TBusTrack* busTrack, m_busTracks.gui_items()) {
        busTracksNode.appendChild(busTrack->get_state(doc, istemplate));
    }

    sheetNode.appendChild(busTracksNode);

    QDomNode workSheetsNode = doc.createElement("WorkSheets");
    foreach(TWorkspace* session, m_childSessions) {
        workSheetsNode.appendChild(session->get_state(doc));
    }

    sheetNode.appendChild(workSheetsNode);

    return sheetNode;
}

bool TSheet::any_audio_track_armed()
{
    return get_armed_tracks().size() > 0;
}

// Get the CD export range based on the TimeLineRuler Marker positions
// Returns:
// true on success
// false if either or both of the locations can't be determined
bool TSheet::get_cd_export_range(TTimeRef &startLocation, TTimeRef &endLocation)
{
    // auto markers = m_timeline->get_cdtrack_list(spec);

    // for (int i = 0; i < markers.size()-1; ++i) {
    //         // round down to the start of the CD frame (75th of a sec)
    //         spec->set_export_start_location(TTimeRef::cd_to_timeref(TTimeRef::timeref_to_cd(markers.at(i)->get_when())));
    //         spec->set_export_end_location(TTimeRef::cd_to_timeref(TTimeRef::timeref_to_cd(markers.at(i+1)->get_when())));
    //         spec->name          = m_timeline->format_cdtrack_name(markers.at(i), i+1);

    if (m_timeLineRuler->get_start_location(startLocation)) {
        // round down to the start of the CD frame (75th of a sec)
        startLocation = TTimeRef::cd_to_timeref(TTimeRef::timeref_to_cd(startLocation));
        PMESG("Start marker found at %s", qUtf8Printable(TTimeRef::timeref_to_cd(startLocation)));
    } else {
        PMESG("No start marker found");
        return false;
    }

    if (m_timeLineRuler->get_end_location(endLocation)) {
        endLocation = TTimeRef::cd_to_timeref(TTimeRef::timeref_to_cd(endLocation));
        PMESG("End marker found at %s", qUtf8Printable(TTimeRef::timeref_to_cd(endLocation)));
    } else {
        PMESG("No end marker found");
        return false;
    }

    return true;
}

bool TSheet::get_export_range(TTimeRef &exportStartLocation, TTimeRef &exportEndLocation)
{
    QList<TAudioTrack*> tracksToExport;
    auto soloTracks = get_solo_tracks();

    if (soloTracks.size() > 0) {
        tracksToExport = soloTracks;
    } else {
        tracksToExport = m_audioTracks.gui_items();
    }

    TTimeRef trackExportStartlocation;
    TTimeRef trackExportEndlocation;
    exportStartLocation = TTimeRef::max_length();
    exportEndLocation = TTimeRef();

    for(TAudioTrack* track : tracksToExport) {
        if(track->get_export_range(trackExportStartlocation, trackExportEndlocation)) {
            exportStartLocation = std::min(trackExportStartlocation, exportStartLocation);
            exportEndLocation = std::max(trackExportEndlocation, exportEndLocation);
        }
    }

    return (exportStartLocation != TTimeRef::max_length() && exportEndLocation != TTimeRef());
}


void TSheet::set_artists(const QString& pArtists)
{
    m_artists = pArtists;
    emit propertyChanged();
}

void TSheet::set_gain(float gain)
{
    gain = TGain::clamp(gain);

    m_masterOutBusTrack->audio()->set_gain(gain);

    emit stateChanged();
}

void TSheet::set_work_at(const TTimeRef &location, const bool isFolder)
{    
    if ((! isFolder) && m_project->sheets_are_track_folder()) {
        // FIXME
        // m_project->set_work_at calls Sheet::set_work_at effectively crasing the program
        return m_project->set_work_at(location, isFolder);
    }

    TTimeRef workLocation = location;

    // catch location < 0
    if (workLocation < TTimeRef()) {
        workLocation = TTimeRef();
    }

    m_workLocation = workLocation;

    if (m_workSnap->is_snappable()) {
        m_snaplist->mark_dirty();
    }

    emit workingPosChanged();
}

void TSheet::set_work_at_for_sheet_as_track_folder(const TTimeRef &location)
{
    set_work_at(location, true);
}

TCommand* TSheet::toggle_snap()
{
    set_snapping( ! m_isSnapOn );
    return nullptr;
}


void TSheet::set_snapping(bool snapping)
{
    m_isSnapOn = snapping;
    emit snapChanged();
}

/******************************** SLOTS *****************************/


void TSheet::solo_track(TTrack *track)
{
    bool wasSolo = track->is_solo();

    track->set_solo(!wasSolo);

    QList<TAudioTrack*> tracks = get_audio_tracks();


    // If the Track was a Bus Track, then also (un) solo all the AudioTracks
    // that have this Bus Track as the output bus.
    if ((track->get_type() == TTrack::BUS) && !(track == m_masterOutBusTrack)) {
        QList<TAudioTrack*> busTrackAudioTracks;
        foreach(TAudioTrack* sgTrack, tracks) {
            QList<TSend*> sends = sgTrack->get_post_sends();
            foreach(TSend* send, sends) {
                if (send->get_target_track() == track->object_id()) {
                    busTrackAudioTracks.append(sgTrack);
                }
            }
        }

        if (wasSolo) {
            foreach(TAudioTrack* sgTrack, busTrackAudioTracks) {
                sgTrack->set_solo(false);
            }
        } else {
            foreach(TAudioTrack* sgTrack, busTrackAudioTracks) {
                sgTrack->set_solo(true);
            }
        }
    }

    apply_solo_state();
}

void TSheet::apply_solo_state()
{
    QList<TAudioTrack*> tracks = get_audio_tracks();
    bool hasSolo = false;

    foreach(TTrack* t, tracks) {
        t->set_muted_by_solo(!t->is_solo());
        if (t->is_solo()) {
            hasSolo = true;
        }
    }

    if (!hasSolo) {
        foreach(TTrack* t, tracks) {
            t->set_muted_by_solo(false);
        }
    }
}


//
//  Function called in RealTime AudioThread processing path
//
int TSheet::process(TProcessContext &context) T_REALTIME_SAFE
{
    // The schedulers are woken by the project, once per cycle after all
    // sheets (TProject::process())
    if (transport_locate_requested()) {
        TLOG_RT_D("transport", "starting the seek");
        rt_inititate_seek();
        return 0;
    }

    if (is_seeking()) {
        return 0;
    }

    // If no need for playback/record, return.
    if (!is_transport_rolling()) {
        return 0;
    }

    if (transport_stop_requested()) {
        set_transport_rolling_state(false);
        set_transport_stop_requested_state(false);
        m_ioGroup.set_playing(false);
        TLOG_RT_I("transport", "stopped at {} universal frames", m_transportLocation.universal_frame());
        tsmp().post_to_gui_thread(TAudioThreadMessageQueueEvent{
            .rtTask = nullptr,
            .guiCallback = [this]() { emit transportStopped(); }
        });

        return 0;
    }

    int processResult = 0;

    nframes_t nframes = context.get_nframes_to_process();
    context.set_ringbuffer_read_bus(m_clipRenderBus);
    context.set_curve_buffer(&m_curveProcessBuffer);

    // Process all Tracks.
    for(TAudioTrack* track : m_audioTracks.rt_items()) {
        processResult |= track->process(context);
    }

    // Where this buffer starts and when its cycle began, for the GUI's
    // estimate of the position being heard
    if (m_runStartPending.exchange(false, std::memory_order_relaxed)) {
        m_rtRunStart = m_transportLocation;
    }
    publish_transport_position(TTransportPosition{
        .universalFrame = m_transportLocation.universal_frame(),
        .runStartUniversalFrame = m_rtRunStart.universal_frame(),
        .cycleTimeNanoseconds = context.get_cycle_start_nanoseconds(),
        .frames = nframes,
        .sampleRate = context.get_sample_rate()
    });

    // update the transport location
    m_transportLocation.add_frames(nframes, context.get_sample_rate());
    m_ioGroup.set_transport_location(m_transportLocation);

    if (!processResult) {
        return 0;
    }

    for(TBusTrack* busTrack : m_busTracks.rt_items()) {
        busTrack->process(context);
    }

    // Mix the result into the AudioDevice "physical" buffers
    m_masterOutBusTrack->process(context);

    return 1;
}

void TSheet::resize_buffers(nframes_t size)
{
    m_curveProcessBuffer.resize(size);

    QList<AudioChannel*> audioChannels;
    audioChannels.append(m_masterOutBusTrack->get_process_bus()->get_channels());
    audioChannels.append(m_renderBus->get_channels());
    audioChannels.append(m_clipRenderBus->get_channels());

    for(auto chan : audioChannels) {
        chan->set_buffer_size(size);
    }
}

void TSheet::audiodevice_params_changed()
{
    PENTER;
    resize_buffers(audio_device().get_buffer_size());

    // The samplerate possibly has been changed, this initiates
    // a seek in DiskIO, which clears the buffers and refills them
    // with the correct resampled audio data!
    // We need to seek to a different position then the current one,
    // else the seek won't happen at all :)
    auto outputRate = audio_device().get_sample_rate();
    m_readScheduler->set_buffer_size(audio_device().get_buffer_size());
    m_writeScheduler->set_buffer_size(audio_device().get_buffer_size());
    m_readScheduler->set_output_sample_rate(outputRate);
    set_transport_location(m_transportLocation + TTimeRef(audio_device().get_buffer_size(), outputRate));
}

TAudioClipManager * TSheet::get_audioclip_manager( ) const
{
    return m_audioClipManager;
}

QList<TTimeLineEntity *> TSheet::get_all_active_timeline_entities() const
{
    QList<TTimeLineEntity*> locations;
    for (auto& clip : m_audioClipManager->get_clip_list()) {
        locations.append(clip);
    }
    for (auto& marker : m_timeLineRuler->get_markers()) {
        locations.append(marker);
    }

    // locations.append(m_workSnap);

    // How to append TrackStart or Time 0 ?

    return locations;
}

QString TSheet::get_audio_sources_dir() const
{
    if (m_audioSourcesDir.isEmpty() || m_audioSourcesDir.isNull()) {
        TLOG_D("sheet", "no audio sources dir set, returning the project's");
        return m_project->get_audiosources_dir();
    }

    return m_audioSourcesDir;
}

void TSheet::set_audio_sources_dir(const QString &dir)
{
    if (dir.isEmpty() || dir.isNull()) {
        m_audioSourcesDir = m_project->get_audiosources_dir();
        return;
    }

    // We're having our own audio sources dir, do the usual checks.
    m_audioSourcesDir = dir;



    QDir asDir;

    if (!asDir.exists(m_audioSourcesDir)) {
        TLOG_I("sheet", "creating audio sources dir {}", dir);
        if (!asDir.mkdir(m_audioSourcesDir)) {
            tInformUser().critical(tr("Cannot create dir %1").arg(m_audioSourcesDir));
        }
    }
}

TTimeRef TSheet::get_last_location() const
{
    TTimeRef lastAudio = m_audioClipManager->get_last_location();
    TTimeRef endMarkerLocation = TTimeRef();
    m_timeLineRuler->get_end_location(endMarkerLocation);
    return std::max(lastAudio , endMarkerLocation);
}

TCommand* TSheet::add_track(TTrack* track, bool historable)
{
    track->set_muted_by_solo( get_solo_tracks().size() > 0 );

    return TSession::add_track(track, historable);
}

// Function is only to be called from GUI thread.
TCommand * TSheet::set_recordable()
{
    Q_ASSERT(QThread::currentThread() == this->thread());

    // Do nothing if transport is rolling!
    if (is_transport_rolling()) {
        return nullptr;
    }

    // Transport is not rolling, it's save now to switch
    // recording state to on /off
    if (is_recording()) {
        set_recording(false, false);
    } else {
        if (!any_audio_track_armed()) {
            tInformUser().critical(tr("No Tracks armed for recording!"));
            return nullptr;
        }

        set_recording(true, false);
    }

    return nullptr;
}

// Function is only to be called from GUI thread.
TCommand* TSheet::set_recordable_and_start_transport()
{
    PENTER;
    Q_ASSERT(this->thread() == QThread::currentThread());

    if (!is_recording()) {
        set_recordable();
    }

    start_transport();

    return nullptr;
}

// Function is only to be called from GUI thread.
TCommand* TSheet::start_transport()
{
    PENTER;
    // FIXME: is this really true, currently not so for the export thread
    // Q_ASSERT(QThread::currentThread() == m_threadPointer);

    // Delegate the transport start (or if we are rolling stop)
    // request to the audiodevice. Depending on the driver in use
    // this call will return directly to us (by a call to transport_control),
    // or handled by the driver
    if (is_transport_rolling()) {
        audio_device().transport_stop(m_audiodeviceClient, m_transportLocation);
    } else {
        audio_device().transport_start(m_audiodeviceClient);
    }

    return ied().succes();
}

// Function can be called either from the GUI or RT thread.
// So ALL functions called here need to be RT thread save!!
int TSheet::transport_control(TTransportControl *transportControl) T_REALTIME_SAFE
{
    switch(transportControl->get_state())
    {
    case TTransportControl::TransportStopped:
        // printf("Sheet::transport_control: Stopped\n");
        // A seek now is a preparation, idle work for the scheduler
        m_ioGroup.set_playing(false);
        if (transportControl->get_location() != m_transportLocation) {
            initiate_seek_start(transportControl->get_location());
        }
        if (is_transport_rolling()) {
            stop_transport_rolling();
            if (is_recording()) {
                set_recording(false, transportControl->is_realtime());
            }
        }
        return true;

    case TTransportControl::TransportStarting:
        TLOG_RT_I("transport", "starting");
        // From JACK the song starts: it plays once the seek (or the
        // preparation of a recording) is done, the seek goes before all
        // refills. Without JACK this is a locate (TAudioDevice::
        // transport_locate()), which leaves playing as it is: a locate while
        // stopped is a preparation, idle work for the scheduler
        if (transportControl->is_slave()) {
            m_ioGroup.set_playing(true);
        }
        if (transportControl->get_location() != m_transportLocation) {
            initiate_seek_start(transportControl->get_location());
            return false;
        }
        if (is_seeking()) {
            TLOG_RT_D("transport", "starting: still seeking");
            return false;
        }
        if (is_recording())
        {
            if (!m_prepareRecording) {
                m_prepareRecording = true;
                // prepare_recording() is only to be called from the GUI thread
                // so we delegate the prepare_recording() function call via a
                // RT thread save signal!
                Q_ASSERT(transportControl->is_realtime());
                Q_ASSERT(!TRtPublishable::is_gui_thread());
                tsmp().post_to_gui_thread(TAudioThreadMessageQueueEvent{
                    .rtTask = nullptr,
                    .guiCallback = [this]() { emit prepareRecording(); }
                });
                TLOG_RT_D("transport", "starting: asking the GUI thread to prepare the recording");
                return false;
            }
            if (!m_readyToRecord) {
                TLOG_RT_D("transport", "transport starting: still preparing for record");
                return false;
            }
            TLOG_RT_I("transport", "starting: ready for recording");
        }
        TLOG_RT_D("transport", "tranport starting: seek finished");
        return true;


    case TTransportControl::TransportRolling:
        if (!is_transport_rolling()) {
            // When the transport rolling request came from a non slave
            // driver, we currently can assume it's comming from the GUI
            // thread, and TransportStarting never was called before!
            // So in case we are recording we have to prepare for recording now!
            if ( ! transportControl->is_slave() && is_recording() ) {
                Q_ASSERT(!transportControl->is_realtime());
                prepare_recording();
            }
            start_transport_rolling(transportControl->is_realtime());
        }
        return true;
    }

    return false;
}

// can be called from GUI and RT thread
void TSheet::initiate_seek_start(TTimeRef location) T_REALTIME_SAFE
{
    if (is_seeking()) {
        TLOG_RT_D("transport", "already seeking, not starting the seek again");
        return;
    }

    set_transport_seeking_state(true);

    m_seekTransportLocation = location;

    set_transport_locate_requested_state(true);

    TLOG_RT_D("transport", "tranport starting: initiating seek");
}

//
//  Function is ALWAYS called in RealTime AudioThread processing path
//  Be EXTREMELY carefull to not call functions() that have blocking behavior!!
//
void TSheet::rt_inititate_seek() T_REALTIME_SAFE
{
    Q_ASSERT(!TRtPublishable::is_gui_thread());

    if (is_transport_rolling()) {
        m_resumeTransport = true;
    }

    set_transport_rolling_state(false);
    set_transport_locate_requested_state(false);

    // only sets a boolean flag and the new seek location, save to call (a
    // song that rolled plays on after the seek: m_resumeTransport)
    m_ioGroup.request_seek(m_seekTransportLocation);
}

void TSheet::seek_finished()
{
    Q_ASSERT_X(this->thread() == QThread::currentThread(), "Sheet::seek_finished", "Called from other Thread!");

    m_transportLocation  = m_seekTransportLocation;
    TLOG_I("transport", "seek finished, transport at {} ({})", TTimeRef::timeref_to_ms_3(m_transportLocation), get_name());
    set_transport_seeking_state(false);

    // A seek during a recording: the takes end where they are, new ones
    // start here before the transport rolls again (not rolling now, so the
    // switch is exact). Also when no take runs: tracks armed again after a
    // seek without armed tracks record from the next seek on.
    if (m_resumeTransport && is_recording() && m_readyToRecord) {
        split_takes();
        // The new takes reach their tracks through the audio thread's queue:
        // rolling starts through the same queue, behind them, so the first
        // cycle records into them
        tsmp().post_rt_task([this]() T_REALTIME_SAFE { start_transport_rolling(true); });
        m_resumeTransport = false;
    }

    if (m_resumeTransport) {
        start_transport_rolling(false);
        m_resumeTransport = false;
    }

    emit transportLocationChanged();
    PMESG2("Sheet :: leaving seek_finished");
}


// RT thread save function
void TSheet::start_transport_rolling(bool realtime) T_REALTIME_SAFE
{
    m_runStartPending.store(true, std::memory_order_relaxed);
    set_transport_rolling_state(true);
    m_ioGroup.set_playing(true);
    TLOG_RT_I("transport", "rolling from {} universal frames", m_transportLocation.universal_frame());

    if (realtime) {
        tsmp().post_to_gui_thread(TAudioThreadMessageQueueEvent{
            .rtTask = nullptr,
            .guiCallback = [this]() { emit transportStarted(); }
        });
    } else {
        emit transportStarted();
    }

    TLOG_RT_D("transport", "transport rolling");
}

// RT thread save function
void TSheet::stop_transport_rolling() T_REALTIME_SAFE
{
    set_transport_stop_requested_state(true);
    TLOG_RT_D("transport", "transport stopped");
}

// RT thread save function
void TSheet::set_recording(bool recording, bool realtime) T_REALTIME_SAFE
{
    m_isRecording = recording;

    if (!m_isRecording) {
        m_readyToRecord = false;
        m_prepareRecording = false;
    }

    if (realtime) {
        tsmp().post_to_gui_thread(TAudioThreadMessageQueueEvent{
            .rtTask = nullptr,
            .guiCallback = [this]() { emit recordingStateChanged(); }
        });
    } else {
        emit recordingStateChanged();
    }
}


// NON RT thread save function, should only be called from GUI thread!!
void TSheet::prepare_recording()
{
    PENTER;
    Q_ASSERT(QThread::currentThread() == this->thread());

    if (!is_recording()) {
        return;
    }

    if (!any_audio_track_armed()) {
        return;
    }

    m_sessionSettings = TRecordingSettings::from_config();
    start_takes();

    if (m_runningTakes.empty()) {
        tInformUser().warning(tr("Recording did not start: no track could create its file"));
        return;
    }

    // The recording clips are painted from their peak pyramid, whose finest
    // level is one block: zoom out to it when zoomed in further
    set_hzoom(get_hzoom());

    m_readyToRecord = true;
}

// A take on every armed track at the transport location, in its track at
// once (it shows as it records); the session's undo step follows when the
// recording ends (push_recording_session())
void TSheet::start_takes()
{
    // Takes make their sources, and ids are made on the GUI thread only
    Q_ASSERT(QThread::currentThread() == this->thread());
    const QList<TAudioTrack*> armedTracks = get_armed_tracks();

    // The device's now: after a rate change the takes start at the new rate
    TAudioDevice& device = audio_device();
    const TRecordingDevice recordingDevice{
        .rate = device.get_sample_rate(),
        .bufferSize = device.get_buffer_size(),
        .captureLatencyFrames = device.get_capture_latency_frames(),
        .playbackLatencyFrames = device.get_playback_latency_frames(),
    };

    const TTakeContext context{
        .sourcesDir = get_audio_sources_dir(),
        .projectRate = m_project->project_rate(),
        .device = recordingDevice,
        .settings = m_sessionSettings,
        .location = get_transport_location(),
    };
    const TTakeClipCreator creator = take_clip_creator();

    // The recorders reach their clips and tracks in the event that puts the
    // takes in them (the step's own transaction joins this one)
    TRtTransaction transaction;
    std::vector<std::unique_ptr<TAudioTake>> started;
    QList<TAudioClip*> newClips;
    for (TAudioTrack* track : std::as_const(armedTracks)) {
        TTakeTarget target{.track = track};
        if (!track->new_take(target.name, target.fileName)) {
            continue;
        }
        target.bus = track->get_input_bus();
        TAudioTake::Failure failure = TAudioTake::Failure::None;
        std::unique_ptr<TAudioTake> take = TAudioTake::start(target, context, creator, failure);
        if (!take) {
            if (failure == TAudioTake::Failure::NoChannels) {
                tInformUser().warning(tr("Track %1 does not record: its input bus has no channels").arg(track->get_name()));
            } else {
                tInformUser().warning(tr("Track %1 does not record: its file could not be created").arg(track->get_name()));
            }
            continue;
        }
        add_audio_source_to_diskio(take->writer());
        // From the DiskIO thread
        connect(take->writer(), &TBufferedAudioStreamWriter::fileFinished, this,
                [this, t = take.get()]() { finish_take(t); }, Qt::QueuedConnection);
        newClips.append(take->clip());
        started.push_back(std::move(take));
    }
    if (started.empty()) {
        return;
    }
    // The disk belongs to the recording: no peak builds meanwhile
    m_ioGroup.set_recording(true);

    for (std::unique_ptr<TAudioTake>& take : started) {
        take->track()->attach_recorder(take->recorder(), transaction);
        m_runningTakes.push_back(std::move(take));
    }
    std::unique_ptr<QUndoCommand> step(create_command_mutate_clips(newClips, {}, QString()));
    step->redo();
    m_sessionSteps.push_back(std::move(step));
    m_sessionTakes.append(newClips);
}

TTakeClipCreator TSheet::take_clip_creator()
{
    return TTakeClipCreator{
        .makeSource = [this](const QString& name, const QString& fileName, uint channelCount) {
            return resources_manager()->create_recording_source(get_audio_sources_dir(), name, fileName, channelCount,
                                                                object_id());
        },
        .makeClip = [](TAudioTrack* track, const QString& name, const TTimeRef& location) {
            TAudioClip* clip = resources_manager()->new_audio_clip(name);
            clip->set_track(track);
            clip->attach_to_sheet();
            clip->move_to_location(location);
            return clip;
        },
        .giveSource = [](TAudioClip* clip, const TAudioRecorder* recorder, TBufferedAudioStreamReader* source) {
            clip->start_take(recorder);
            resources_manager()->set_source_for_clip(clip, source);
        },
        .openFile = [](TBufferedAudioStreamReader* source, const QString& fileName) {
            return source->set_file(fileName) >= 0;
        },
        .takeWritten = [](TAudioTrack* track, TAudioClip* clip, TBufferedAudioStreamReader* source,
                          TRtTransaction& transaction) { track->take_file_written(clip, source, transaction); },
    };
}

// The running takes leave their tracks: from the cycle that applies the
// transaction the audio thread does not call their recorders
void TSheet::detach_takes(TRtTransaction& transaction)
{
    for (const std::unique_ptr<TAudioTake>& take : m_runningTakes) {
        take->track()->detach_recorder(transaction);
    }
}

// The audio thread no longer writes: the writers complete their files, and
// finish_take() follows for each
void TSheet::finish_take_files()
{
    for (const std::unique_ptr<TAudioTake>& take : m_runningTakes) {
        if (!take->recorder()->is_finishing()) {
            take->finish_file();
        }
    }
}

// The audio thread stopped rolling before it posted transportStopped(), as
// master's takes ended. A start before this runs rolls with the recorders
// still attached: the stop+play race of T134
void TSheet::stop_takes_at_transport_stop()
{
    {
        TRtTransaction transaction;
        detach_takes(transaction);
    }
    finish_take_files();
}

void TSheet::split_takes()
{
    TLOG_I("recording", "seek during the recording: new takes at {}", TTimeRef::timeref_to_ms_3(m_transportLocation));
    // The running takes are written to their end, the new takes keep the
    // session going meanwhile. One event: the old recorders leave and the
    // new ones arrive in the same cycle (start_takes() joins it)
    TRtTransaction transaction;
    detach_takes(transaction);
    // Not rolling during the seek: nothing writes
    finish_take_files();
    start_takes();
}

// A take that got no frames (stopped at once, or within the latency
// compensation): nothing to keep and nothing to ask. Out of its track and
// the session's takes; the removal joins the session's steps, so its undo
// and redo leave the take out as well. Its empty file goes at the next save.
void TSheet::drop_empty_take(TAudioClip* clip)
{
    TLOG_I("recording", "take {} got no frames, dropped", clip->get_name().toStdString());
    std::unique_ptr<QUndoCommand> step(create_command_mutate_clips({}, {clip}, QString()));
    step->redo();
    m_sessionSteps.push_back(std::move(step));
    m_sessionTakes.removeAll(clip);
    resources_manager()->drop_empty_take(clip);
}

void TSheet::push_recording_session()
{
    if (m_sessionTakes.isEmpty()) {
        // Nothing recorded (every take was empty): no undo step
        m_sessionSteps.clear();
        return;
    }
    const QString description = tr("Recording to %n Clip(s)", "", int(m_sessionTakes.size()));
    // Queued on the resources manager: the stack is in the middle of a push
    // or an undo when it drops the session, and the call is dropped if the
    // project goes first
    QPointer<TResourcesManager> resources = resources_manager();
    auto discard = [resources](const QList<TAudioClip*>& takes) {
        if (resources) {
            QMetaObject::invokeMethod(resources.data(), [resources, takes] { resources->discard_takes(takes); },
                                      Qt::QueuedConnection);
        }
    };
    auto* command = new TRecordingCommand(std::move(discard), std::move(m_sessionSteps), m_sessionTakes, description);
    m_sessionSteps.clear();
    m_sessionTakes.clear();
    if (QUndoStack* undoStack = get_history_stack()) {
        // Its first redo does nothing: the takes are in their tracks
        undoStack->push(command);
    } else {
        delete command;   // applied: the takes stay
    }
}

bool TSheet::discard_last_recording()
{
    QUndoStack* undoStack = get_history_stack();
    if (!undoStack || is_recording() || !m_runningTakes.empty()) {
        return false;
    }
    TRecordingCommand* last = TRecordingCommand::last_discardable(*undoStack);
    if (!last) {
        return false;
    }
    // It makes itself obsolete in this undo, so the stack deletes it;
    // deleted undone, it discards its takes
    last->discard_on_undo();
    undoStack->undo();
    return true;
}

void TSheet::discard_undone_recordings()
{
    QUndoStack* undoStack = get_history_stack();
    if (!undoStack) {
        return;
    }
    QList<TAudioClip*> takes;
    for (int i = undoStack->index(); i < undoStack->count(); ++i) {
        if (auto* session = dynamic_cast<const TRecordingCommand*>(undoStack->command(i))) {
            takes.append(session->takes());
            const_cast<TRecordingCommand*>(session)->set_handled();
        }
    }
    if (!takes.isEmpty()) {
        resources_manager()->discard_takes(takes);
    }
}

qreal TSheet::minimum_hzoom() const
{
    if (m_runningTakes.empty()) {
        return TSession::minimum_hzoom();
    }
    // hzoom counts frames per pixel at 44100 Hz and the recording runs at the
    // device rate: zoom in no further than the first power of two that keeps
    // at least one block per pixel
    const qreal rate = audio_device().get_sample_rate();
    qreal limit = 1.0;
    while (limit * rate / 44100.0 < TPeakLevels::BlockFrames) {
        limit *= 2.0;
    }
    return limit;
}

// The writer wrote the take's file to its end (DiskIO, queued)
void TSheet::finish_take(TAudioTake* finished)
{
    auto it = std::find_if(m_runningTakes.begin(), m_runningTakes.end(),
                           [finished](const std::unique_ptr<TAudioTake>& take) { return take.get() == finished; });
    Q_ASSERT(it != m_runningTakes.end());
    TAudioRecorder* recorder = finished->recorder();
    Q_ASSERT(recorder->is_finishing());
    TAudioClip* clip = finished->clip();

    // The writer completed level 0 of the take's peak file on DiskIO; the
    // levels above it follow in the read DiskIO's idle time. Asked for before
    // the clip's file waveform asks for its peak file: that one joins the
    // job and shows level 0 meanwhile.
    if (const std::shared_ptr<TPeakStream> peaks = recorder->peaks(); peaks && !peaks->write_failed()) {
        post_process_peaks(peaks);
    }

    const bool empty = recorder->is_empty();
    if (!finished->open_file()) {
        if (empty) {
            TLOG_W("recording", "{}: no frames recorded", finished->name().toStdString());
        } else {
            TLOG_E("recording", "{}: the recorded file cannot be read", finished->name().toStdString());
        }
    } else {
        add_audio_source_to_diskio(finished->source());
    }

    // The writer is done: out of the disk io, it goes with the recorder
    remove_audio_source_from_diskio(finished->writer());

    // The take waits in m_finishedTakes until the audio thread applied the
    // transaction below, which lets go of its recorder, and the track's
    // detach before it; then it is deleted in the GUI thread (also when this
    // transaction joins an open one: T138)
    m_finishedTakes.push_back(std::move(*it));
    m_runningTakes.erase(it);
    {
        TRtTransaction transaction;
        // Also when the file could not be opened: the clip lets go of its
        // recorder either way
        finished->take_written(transaction);
        transaction.after_applied(this, [this, finished]() {
            std::erase_if(m_finishedTakes,
                          [finished](const std::unique_ptr<TAudioTake>& take) { return take.get() == finished; });
        });
    }

    if (empty) {
        drop_empty_take(clip);
    }

    if (m_runningTakes.empty()) {
        m_ioGroup.set_recording(false);
        // The session is over: one undo step for all its takes
        push_recording_session();
        // all clips have set their resulting ReadSource
        // length and whatsoever, let's do an autosave:
        m_project->save(true);
    }

    // After the session's own handling (an empty take is out of its track)
    recorder->file_opened();
}

// A project closed while takes still finish their files: each file gets
// what was written and its header now (the writer's destructor closes it,
// with its recorder).
// The project is off the audio device by now (TProject::set_project_closed()
// waits for it before the project deletes itself), so nothing writes.
void TSheet::close_running_takes()
{
    for (const std::unique_ptr<TAudioTake>& take : m_runningTakes) {
        remove_audio_source_from_diskio(take->writer());
    }
    m_runningTakes.clear();
    m_finishedTakes.clear();
}


void TSheet::set_transport_location(TTimeRef location)
{
    // Q_ASSERT(QThread::currentThread() ==  this->thread());
    if (location < TTimeRef()) {
        // do nothing
        return;
    }

    TLOG_I("transport", "locate to {}", TTimeRef::timeref_to_ms_3(location));
    audio_device().transport_locate(m_audiodeviceClient, location);
}


void TSheet::config_changed()
{
    const TIOStream::Resampler resampler = configured_resampler();
    if (m_readScheduler->get_resampler() != resampler) {
        m_readScheduler->set_resampler(resampler);
    }
    update_idle_limit();
}

// How many peak builds may read at the same time: from the kind of disk the
// audio sources are on, unless the setting says (DiskIO/IdleLimit, 0: from
// the disk)
void TSheet::update_idle_limit()
{
    const int setting = config().get_property("DiskIO", "IdleLimit", 0).toInt();
    const int limit = setting > 0 ? setting : TIOScheduler::idle_limit_for(get_audio_sources_dir());
    if (limit != m_ioGroup.idle_limit()) {
        m_ioGroup.set_idle_limit(limit);
        TLOG_I("diskio", "{} peak builds at a time{}", limit, setting > 0 ? " (setting)" : "");
    }
}


QList< TAudioTrack * > TSheet::get_audio_tracks() const
{
    return m_audioTracks.gui_items();
}

TAudioTrack * TSheet::get_audio_track_for_index(int index)
{
    for(TAudioTrack* track : m_audioTracks.gui_items()) {
        if (track->get_sort_index() == index) {
            return track;
        }
    }

    return nullptr;
}

void TSheet::add_audio_source_to_diskio(TBufferedAudioStreamReader *source) const {
    m_readScheduler->add_stream(source, &m_ioGroup);
}

void TSheet::remove_audio_source_from_diskio(TBufferedAudioStreamReader *source) const {
    // Once the scheduler let go of it
    m_readScheduler->remove_stream(source);
    delete source;
}

void TSheet::add_audio_source_to_diskio(TBufferedAudioStreamWriter *source) const {
    m_writeScheduler->add_stream(source);
}

void TSheet::remove_audio_source_from_diskio(TBufferedAudioStreamWriter *source) const {
    // Returns once the scheduler let go of it; its recorder deletes it
    m_writeScheduler->remove_stream(source);
}

int TSheet::get_read_lowest_buffer_fill()
{
    return m_readScheduler->lowest_buffer_fill();
}

int TSheet::get_write_lowest_buffer_fill()
{
    return m_writeScheduler->lowest_buffer_fill();
}

bool TSheet::get_read_step_load(float &time)
{
    return m_readScheduler->get_step_load(time);
}

bool TSheet::get_write_step_load(float &time)
{
    return m_writeScheduler->get_step_load(time);
}

QList<TAudioTrack *> TSheet::get_solo_tracks() const
{
    QList<TAudioTrack*> soloTracks;
    for(auto track : m_audioTracks.gui_items()) {
        if (track->is_solo()) {
            soloTracks.append(track);
        }
    }
    return soloTracks;
}

QList<TAudioTrack *> TSheet::get_armed_tracks() const
{
    QList<TAudioTrack*> armedTracks;
    for(auto track : m_audioTracks.gui_items()) {
        if (track->armed()) {
            armedTracks.append(track);
        }
    }
    return armedTracks;
}

QUndoCommand* TSheet::create_command_mutate_clips(const QList<TAudioClip*>& clipsToAdd,
                                                  const QList<TAudioClip*>& clipsToRemove,
                                                  const QString& description)
{
    TAudioClipManager* clipManager = get_audioclip_manager();
    Q_ASSERT(clipManager != nullptr);

    struct TrackMutation {
        QList<TAudioClip*> toAdd;
        QList<TAudioClip*> toRemove;
    };
    QMap<TAudioTrack*, TrackMutation> mutationsPerTrack;

    for (TAudioClip* clip : clipsToRemove) {
        if (clip && clip->has_track()) {
            mutationsPerTrack[clip->get_track()].toRemove.append(clip);
        }
    }

    for (TAudioClip* clip : clipsToAdd) {
        if (clip && clip->has_track()) {
            mutationsPerTrack[clip->get_track()].toAdd.append(clip);
        }
    }

    auto doAction = [mutationsPerTrack, clipManager](TRtTransaction& transaction) {
        for (auto it = mutationsPerTrack.begin(); it != mutationsPerTrack.end(); ++it) {
            for (TAudioClip* oldClip : it.value().toRemove) {
                clipManager->remove_clip(oldClip);
            }
        }

        for (auto it = mutationsPerTrack.begin(); it != mutationsPerTrack.end(); ++it) {
            it.key()->apply_clip_mutation(it.value().toAdd, it.value().toRemove, transaction);
        }

        for (auto it = mutationsPerTrack.begin(); it != mutationsPerTrack.end(); ++it) {
            for (TAudioClip* newClip : it.value().toAdd) {
                clipManager->add_clip(newClip);
            }
        }
    };

    auto undoAction = [mutationsPerTrack, clipManager](TRtTransaction& transaction) {
        for (auto it = mutationsPerTrack.begin(); it != mutationsPerTrack.end(); ++it) {
            for (TAudioClip* newClip : it.value().toAdd) {
                clipManager->remove_clip(newClip);
            }
        }

        for (auto it = mutationsPerTrack.begin(); it != mutationsPerTrack.end(); ++it) {
            it.key()->apply_clip_mutation(it.value().toRemove, it.value().toAdd, transaction);
        }

        for (auto it = mutationsPerTrack.begin(); it != mutationsPerTrack.end(); ++it) {
            for (TAudioClip* oldClip : it.value().toRemove) {
                clipManager->add_clip(oldClip);
            }
        }
    };

    return new TUndoCommand(description, std::move(doAction), std::move(undoAction));
}

QUndoCommand* TSheet::create_command_split_entities(const QList<TSplitableTimeLineEntity*>& entities, const TTimeRef& splitLocation, const QString& description)
{
    QList<TAudioClip*> totalClipsToAdd;
    QList<TAudioClip*> totalClipsToRemove;

    for (TSplitableTimeLineEntity* entity : entities) {
        if (!entity) continue;

        if (!entity->validate_split_boundary(splitLocation)) {
            continue;
        }

        TSplitMutationResult entityResult = entity->calculate_split_mutation(splitLocation);

        if (dynamic_cast<TAudioClip*>(entity)) {
            for (TTimeLineEntity* e : entityResult.toRemove) {
                totalClipsToRemove.append(dynamic_cast<TAudioClip*>(e));
            }
            for (TTimeLineEntity* e : entityResult.toAdd) {
                totalClipsToAdd.append(dynamic_cast<TAudioClip*>(e));
            }
        }
    }

    if (totalClipsToAdd.isEmpty()) {
        return nullptr;
    }

    return create_command_mutate_clips(totalClipsToAdd, totalClipsToRemove, description);
}

//eof

TPeakBuild TSheet::request_peak_build(const QString& audioPath, const QString& peakPath, uint rate, int channelCount, qint64 frames)
{
    return m_project->get_peak_builds()->build(audioPath, peakPath, rate, channelCount, frames, m_readScheduler);
}

void TSheet::post_process_peaks(std::shared_ptr<TPeakStream> recorded)
{
    m_project->get_peak_builds()->post_process(std::move(recorded), m_readScheduler);
}

TAudioTrack* TSheet::new_audio_track(const QString& name, int height)
{
    TAudioTrack* track = m_project->objects().make<TAudioTrack>(this, name, height);
    track->add_default_post_send();
    return track;
}
