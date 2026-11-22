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
#include "TRecordingSession.h"
#include "TTakeName.h"
#include "TPeakStream.h"
#include "TRealTimeTransaction.h"
#include "TExportSpecification.h"
#include "TIOScheduler.h"
#include "TIOTransaction.h"
#include "TClipMutation.h"
#include "TBufferedAudioStreamReader.h"
#include "TResamplerSettings.h"
#include "TAudioClipManager.h"
#include "TRealTimeMessenger.h"
#include "TSelectionService.h"
#include "TSnapList.h"
#include "TBusTrack.h"
#include "TConfig.h"
#include "TUndoCommand.h"
#include "TLog.h"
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

    TRealTimeTransaction transaction;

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
    // At the application's end this line comes before the messenger's
    // stop (Main.cpp): the project's deferred delete runs before exec()
    // returns
    TLOG_I("app", "sheet {} deleted", get_name().toStdString());

    // Its streams went before (~TProject deletes the clips first); the
    // scheduler is the application's
    m_ioScheduler->remove_group(&m_ioGroup);
    // Before the history stack goes: the session holds it
    m_recordingSession->close();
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

    // The application's io scheduler, which the project was handed: this
    // song is a group in it
    m_ioScheduler = &m_project->get_io_scheduler();
    m_ioScheduler->set_output_sample_rate(audio_device().get_sample_rate());
    m_ioScheduler->set_buffer_size(audio_device().get_buffer_size());
    m_ioScheduler->set_resampler(configured_resampler());
    m_ioScheduler->add_group(&m_ioGroup);
    update_idle_limit();

    connect(m_ioScheduler, &TIOScheduler::seekFinished, this, [this](TIOGroup* group) {
        if (group == &m_ioGroup) {
            seek_finished();
        }
    }, Qt::QueuedConnection);

    m_audioClipManager = new TAudioClipManager(this);
    set_related_context_item( m_audioClipManager );
    m_selectionService = new TSelectionService(this);
    create_history_stack();
    m_recordingSession = std::make_unique<TRecordingSession>(recording_services());
    // To the project as well: no undo or redo in it while a take runs
    connect(m_recordingSession.get(), &TRecordingSession::takesChanged, this, &TSheet::recordingTakesChanged);
    connect(this, &TSheet::recordingTakesChanged, m_project, &TProject::recordingTakesChanged);
    m_timeLineRuler = TObjectFactory::make_derived<RulerTag>(this);
    m_timeLineRuler->set_history_stack(get_history_stack());

    connect(this, &TSheet::prepareRecording, this, &TSheet::prepare_recording);
    // The audio thread stopped rolling before it posted transportStopped(),
    // as master's takes ended. A start before this runs rolls with the
    // recorders still attached: the stop+play race of T134
    connect(this, &TSession::transportStopped, this, [this]() { m_recordingSession->end_takes(); });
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
    TRealTimeTransaction transaction;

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

    // The clips of all tracks: one mutation, one set for io, one answer
    TClipMutation load;
    while(!trackNode.isNull()) {
        TAudioTrack* track = m_project->objects().load<TAudioTrack>(trackNode.toElement(), this, trackNode);
        track->set_state(trackNode);
        private_add_track(track, transaction);
        const QList<TAudioClip*> clips = track->load_clips(trackNode);
        if (!clips.isEmpty()) {
            load.toAdd[track] = clips;
        }

        trackNode = trackNode.nextSibling();
    }
    if (!load.toAdd.isEmpty()) {
        apply_clip_mutation(load);
    }

    // After the clips joined the clip manager: the selection names them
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
    // The io scheduler is woken by the project, once per cycle after all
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
        tsmp().emit_from_audio_thread<&TSheet::transportStopped>(this);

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
    m_ioScheduler->set_buffer_size(audio_device().get_buffer_size());
    m_ioScheduler->set_output_sample_rate(outputRate);
    locate_transport(m_transportLocation + TTimeRef(audio_device().get_buffer_size(), outputRate));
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
                Q_ASSERT(!TRealTimePublishable::is_gui_thread());
                tsmp().emit_from_audio_thread<&TSheet::prepareRecording>(this);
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
    Q_ASSERT(!TRealTimePublishable::is_gui_thread());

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

    // A locate Traverso cannot refuse during a recording (JACK as a slave,
    // the rate change's own seek; a user's seek is refused): the recording
    // stops (Remon, 2026-11-16). The takes end where they are, record mode
    // goes off. The transport rolls on behind the detach, through the audio
    // thread's queue (after end_takes()'s transaction closed): a direct
    // start would roll with the recorders still attached
    if (m_resumeTransport && is_recording() && m_readyToRecord) {
        TLOG_I("recording", "the transport moved during the recording: it stops");
        m_recordingSession->end_takes();
        set_recording(false, false);
        tInformUser().information(tr("Recording stopped: the transport moved or the audio device changed"));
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
        tsmp().emit_from_audio_thread<&TSheet::transportStarted>(this);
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
        tsmp().emit_from_audio_thread<&TSheet::recordingStateChanged>(this);
    } else {
        emit recordingStateChanged();
    }
}


bool TSheet::has_unfinished_takes() const
{
    return m_recordingSession->has_takes();
}

bool TSheet::has_take_on(const TAudioTrack* track) const
{
    return m_recordingSession->has_take_on(track);
}

TTakeContext TSheet::take_context() const
{
    // The device's now: after a rate change the takes start at the new rate
    TAudioDevice& device = audio_device();
    return TTakeContext{
        .sourcesDir = get_audio_sources_dir(),
        .projectRate = m_project->project_rate(),
        .device = TRecordingDevice{
            .rate = device.get_sample_rate(),
            .bufferSize = device.get_buffer_size(),
            .captureLatencyFrames = device.get_capture_latency_frames(),
            .playbackLatencyFrames = device.get_playback_latency_frames(),
        },
        .settings = TRecordingSettings{},
        .location = get_transport_location(),
    };
}

TRecordingServices TSheet::recording_services()
{
    return TRecordingServices{
        .ioScheduler = m_ioScheduler,
        .ioGroup = &m_ioGroup,
        .peakBuilds = m_project->get_peak_builds(),
        .prepareTake = [this](TAudioTrack* track, TTakeTarget& target) {
            target.trackName = track->get_name();
            target.inputName = track->get_bus_in_name();
            if (!track->armed()) {
                return TAudioTake::Failure::NotArmed;
            }
            target.bus = track->get_input_bus();
            if (!target.bus) {
                return TAudioTake::Failure::NoInputBus;
            }
            const TTakeName names = TTakeName::make(m_project->get_uuid(), object_id(), track->object_id(),
                                                    track->next_take_number(), get_name(), track->get_name());
            target.name = names.name;
            target.fileName = names.fileName;
            return TAudioTake::Failure::None;
        },
        .startTake = [](TAudioTrack* track, TAudioRecorder* recorder, TRealTimeTransaction& transaction) {
            track->start_take(recorder, transaction);
        },
        .stopTake = [](TAudioTrack* track, TRealTimeTransaction& transaction) { track->stop_take(transaction); },
        .addTakes = [this](const QList<TAudioClip*>& clips) {
            // The recording's undo step, as before 2026-10-18: pushed at the
            // start, the push applies it
            QUndoCommand* command = create_command_mutate_clips(clips, {}, tr("Recording to %n Clip(s)", "", int(clips.size())));
            if (QUndoStack* undoStack = get_history_stack()) {
                undoStack->push(command);
            } else {
                command->redo();
                delete command;
            }
        },
        .save = [this]() { m_project->save(true); },
        .inform = [](const QString& message) { tInformUser().warning(message); },
        .clipCreator = TTakeClipCreator{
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
                clip->become_take(recorder);
                resources_manager()->set_source_for_clip(clip, source);
                // A take that records: length 0 until its file is written
                // (its length meanwhile is the recorder's, get_length())
                clip->set_placement(TClipPlacement{clip->get_location_start(), TTimeRef::zero(), TTimeRef::zero()});
            },
            .openFile = [](TBufferedAudioStreamReader* source, const QString& fileName) {
                return source->set_file(fileName) >= 0;
            },
            .takeWritten = [](TAudioClip* clip, TBufferedAudioStreamReader* source, TRealTimeTransaction& transaction) {
                // The finished take plays: the clip reads its file, and its
                // track's clip schedule takes it in
                clip->take_file_written(source);
                clip->get_track()->clip_playability_changed(transaction);
            },
        },
    };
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

    // The user's settings, read once per recording
    TTakeContext context = take_context();
    context.settings = TRecordingSettings::from_config();
    // What this start started, not takes of an earlier recording that still
    // finish (T130)
    if (m_recordingSession->start(get_armed_tracks(), context) == 0) {
        tInformUser().warning(tr("Recording did not start: no track could create its file"));
        return;
    }

    // The recording clips are painted from their peak pyramid, whose finest
    // level is one block: zoom out to it when zoomed in further
    set_hzoom(get_hzoom());

    m_readyToRecord = true;
}









qreal TSheet::minimum_hzoom() const
{
    if (!m_recordingSession->has_takes()) {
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




void TSheet::set_transport_location(TTimeRef location)
{
    // Q_ASSERT(QThread::currentThread() ==  this->thread());
    if (location < TTimeRef()) {
        // do nothing
        return;
    }

    if (seek_refused()) {
        TLOG_I("transport", "locate to {} refused: recording", TTimeRef::timeref_to_ms_3(location));
        tInformUser().information(tr("No seek while recording: stop the recording first"));
        return;
    }
    locate_transport(location);
}

void TSheet::locate_transport(TTimeRef location)
{
    TLOG_I("transport", "locate to {}", TTimeRef::timeref_to_ms_3(location));
    audio_device().transport_locate(m_audiodeviceClient, location);
}

bool TSheet::seek_refused() const
{
    return is_recording() && is_transport_rolling();
}


void TSheet::config_changed()
{
    const TIOStream::Resampler resampler = configured_resampler();
    if (m_ioScheduler->get_resampler() != resampler) {
        m_ioScheduler->set_resampler(resampler);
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

void TSheet::remove_audio_source_from_diskio(TBufferedAudioStreamReader *source) const {
    // Once the scheduler let go of it
    m_ioScheduler->remove_stream(source);
    delete source;
}

int TSheet::get_read_lowest_buffer_fill()
{
    return m_ioScheduler->lowest_buffer_fill();
}

int TSheet::get_write_lowest_buffer_fill()
{
    // The scheduler keeps the writers' meter apart
    return m_ioScheduler->lowest_writer_fill();
}

// One step load for the reads and the writes: the scheduler's steps
bool TSheet::get_step_load(float &time)
{
    return m_ioScheduler->get_step_load(time);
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
    TClipMutation mutation;
    for (TAudioClip* clip : clipsToRemove) {
        if (clip && clip->has_track()) {
            mutation.toRemove[clip->get_track()].append(clip);
        }
    }
    for (TAudioClip* clip : clipsToAdd) {
        if (clip && clip->has_track()) {
            mutation.toAdd[clip->get_track()].append(clip);
        }
    }

    // The command keeps the mutation; the route is the sheet's. Its own
    // transaction joins the command's
    return new TUndoCommand(
        description, [this, mutation](TRealTimeTransaction&) { apply_clip_mutation(mutation); },
        [this, reversed = mutation.reversed()](TRealTimeTransaction&) { apply_clip_mutation(reversed); });
}

void TSheet::apply_clip_mutation(const TClipMutation& mutation)
{
    // One change for the audio thread; it joins an open transaction (an undo
    // group's, a command's, the load's)
    TRealTimeTransaction transaction;

    // gui: the truth changes now, on every track
    for (const QList<TAudioClip*>& clips : mutation.toRemove) {
        for (TAudioClip* clip : clips) {
            m_audioClipManager->remove_clip(clip);
        }
    }
    QList<TAudioTrack*> tracks = mutation.toAdd.keys();
    for (TAudioTrack* track : mutation.toRemove.keys()) {
        if (!tracks.contains(track)) {
            tracks.append(track);
        }
    }
    for (TAudioTrack* track : tracks) {
        track->apply_clip_mutation(mutation.toAdd.value(track), mutation.toRemove.value(track));
    }
    for (const QList<TAudioClip*>& clips : mutation.toAdd) {
        for (TAudioClip* clip : clips) {
            m_audioClipManager->add_clip(clip);
        }
    }

    if (mutation.toAdd.isEmpty()) {
        // A pure removal: out of the schedule in this transaction, its
        // streams out of io once the audio thread let go of them
        TIOTransaction leave(*m_ioScheduler);
        for (auto it = mutation.toRemove.begin(); it != mutation.toRemove.end(); ++it) {
            it.key()->remove_from_schedule(it.value(), transaction);
            for (TAudioClip* clip : it.value()) {
                if (TIOStream* stream = stream_of(clip)) {
                    leave.remove_stream(stream);
                }
            }
        }
        transaction.after_applied(std::move(leave));
    } else {
        // An add: the clips enter the schedule side in the answer, once io
        // filled their streams; the clips that leave stay on it until then,
        // so a split sounds seamless. Every add of readers is a forward: a
        // direct add can overtake the forward of an earlier removal of the
        // same stream (the fast undo of a removal)
        TIOTransaction fill(*m_ioScheduler, &m_ioGroup);
        bool filling = false;
        for (const QList<TAudioClip*>& clips : mutation.toAdd) {
            for (TAudioClip* clip : clips) {
                if (TIOStream* stream = stream_of(clip)) {
                    fill.add_stream(stream);
                    filling = true;
                }
            }
        }
        if (filling) {
            fill.after_io(this, [this, mutation](const TIOResult& result) { answer_clip_mutation(mutation, result.ready); });
            transaction.after_applied(std::move(fill));
        } else {
            // No stream to fill (Insert Silence): the answer at once, in
            // this transaction
            answer_clip_mutation(mutation, {});
        }
    }
}

void TSheet::answer_clip_mutation(const TClipMutation& mutation, const std::vector<TIOStream*>& ready)
{
    // The GUI as it is now decides: an undo or a later mutation may have
    // changed it since the mutation was applied
    const TMutationReply reply = TMutationReply::decide(
        mutation, ready, [](TAudioClip* clip) { return clip->get_track()->has_clip(clip); },
        [](TAudioClip* clip) { return stream_of(clip); });

    TClipsPerTrack enter;
    for (TAudioClip* clip : reply.enter) {
        enter[clip->get_track()].append(clip);
    }
    TClipsPerTrack leave;
    for (TAudioClip* clip : reply.leave) {
        leave[clip->get_track()].append(clip);
    }

    // One transaction for both: the clips that enter and those that leave
    // change in one cycle; the streams that leave go out of io once the
    // audio thread let go of them
    TRealTimeTransaction transaction;
    for (auto it = enter.begin(); it != enter.end(); ++it) {
        it.key()->add_to_schedule(it.value(), transaction);
    }
    TIOTransaction out(*m_ioScheduler);
    for (auto it = leave.begin(); it != leave.end(); ++it) {
        it.key()->remove_from_schedule(it.value(), transaction);
        for (TAudioClip* clip : it.value()) {
            if (TIOStream* stream = stream_of(clip)) {
                out.remove_stream(stream);
            }
        }
    }
    transaction.after_applied(std::move(out));
}

TIOStream* TSheet::stream_of(const TAudioClip* clip)
{
    // A take that records or finishes its file has no stream in io yet: its
    // reader joins io when the file is written (TRecordingSession). The
    // check is here because the take's clip holds a reader from its start,
    // with no file to read, until T204. A reader without channels (the project's silent reader, Insert Silence) has
    // nothing to fill; an invalid one cannot read
    TBufferedAudioStreamReader* reader = clip->get_readsource();
    if (clip->is_recording() || clip->is_take_finishing() || !reader || clip->is_readsource_invalid()
        || reader->get_channel_count() == 0) {
        return nullptr;
    }
    return reader;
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
    return m_project->get_peak_builds()->build(audioPath, peakPath, rate, channelCount, frames, m_ioScheduler);
}

void TSheet::post_process_peaks(std::shared_ptr<TPeakStream> recorded)
{
    m_project->get_peak_builds()->post_process(std::move(recorded), m_ioScheduler);
}

TAudioTrack* TSheet::new_audio_track(const QString& name, int height)
{
    TAudioTrack* track = m_project->objects().make<TAudioTrack>(this, name, height);
    track->add_default_post_send();
    return track;
}
