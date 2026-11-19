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

#include "TSession.h"

#include <algorithm>

#include "TAudioDevice.h"
#include "TAddRemoveCommand.h"
#include "TAudioTrack.h"
#include "TConfig.h"
#include "TBusTrack.h"
#include "TSheet.h"
#include "TSend.h"
#include "TObjectFactory.h"
#include "TProject.h"
#include "TSnapList.h"
#include "TLocation.h"
#include "TTimeLineRuler.h"
#include "TWorkspace.h"

#include "Debugger.h"
#include "TFloatCompare.h"
#include "TInformUser.h"
#include <qpoint.h>

TSession::TSession(TAudioDevice& device)
    : TSession(device, nullptr)
{
}

TSession::TSession(TSession* parentSession)
    : TSession(parentSession->audio_device(), parentSession)
{
}

TSession::TSession(TAudioDevice& device, TSession *parentSession)
	: TContextItem()
    , m_device(device)
    , m_curveProcessBuffer(device.get_buffer_size())
{
	m_parentSession = nullptr;
    m_masterOutBusTrack = nullptr;
    m_snaplist = nullptr;
    m_timeLineRuler = nullptr;
    m_workSnap = nullptr;

	if (!parentSession) {
        // The ruler: made by the song and the project, which have an id to
        // derive its id from (not yet here, in the base)
		m_snaplist = new TSnapList(this);
        m_workSnap = new TLocation(this);
	} else {
		set_parent_session(parentSession);
	}

    // TODO seek to old position on project exit ?
    m_workLocation = TTimeRef();
    m_transportLocation = TTimeRef();
    m_scrollBarXValue = m_scrollBarYValue = 0;
    m_hzoom = config().get_property("Sheet", "hzoomLevel", 8192).toDouble();
    set_transport_rolling_state(false);
    m_isSnapOn=true;
}

TSession::~TSession()
{
    delete m_snaplist;
}

void TSession::set_parent_session(TSession *parentSession)
{
//        if (m_isProjectSession) {

		if (m_parentSession) {
			disconnect(m_parentSession, &TSession::transportStarted, this, &TSession::transportStarted);
			disconnect(m_parentSession, &TSession::transportStopped, this, &TSession::transportStopped);
            disconnect(m_parentSession, &TSession::transportLocationChanged, this, &TSession::transportLocationChanged);
			disconnect(m_parentSession, &TSession::workingPosChanged, this, &TSession::workingPosChanged);
			disconnect(m_parentSession, &TSession::hzoomChanged, this, &TSession::hzoomChanged);
			disconnect(m_parentSession, &TSession::horizontalScrollBarValueChanged, this, &TSession::horizontalScrollBarValueChanged);
		}
		connect(parentSession, &TSession::transportStarted, this, &TSession::transportStarted);
		connect(parentSession, &TSession::transportStopped, this, &TSession::transportStopped);
        connect(parentSession, &TSession::transportLocationChanged, this, &TSession::transportLocationChanged);
		connect(parentSession, &TSession::workingPosChanged, this, &TSession::workingPosChanged);
		connect(parentSession, &TSession::hzoomChanged, this, &TSession::hzoomChanged);
		connect(parentSession, &TSession::horizontalScrollBarValueChanged, this, &TSession::horizontalScrollBarValueChanged);
//        }

	m_parentSession = parentSession;

    if (!m_isProjectSession) {
        set_history_stack(m_parentSession->get_history_stack());
    }

	emit horizontalScrollBarValueChanged();
	emit hzoomChanged();
}


TBusTrack* TSession::get_master_out_bus_track() const
{
    if (is_project_session()) {
        return m_masterOutBusTrack;
    }

	if (m_parentSession) {
        return m_parentSession->get_master_out_bus_track();
	}

	return m_masterOutBusTrack;
}
QList<TTrack*> TSession::get_tracks() const
{
    QList<TTrack*> list;
    for(TAudioTrack* track : m_audioTracks.gui_items()) {
		list.append(track);
	}
    for(TBusTrack* track : m_busTracks.gui_items()) {
		list.append(track);
	}

	return list;
}

TTrack* TSession::get_track(TrackId id) const
{
	if (m_masterOutBusTrack && m_masterOutBusTrack->object_id() == id) {
		return m_masterOutBusTrack;
	}

	return m_tracks.value(id);
}


QList<TBusTrack*> TSession::get_bus_tracks() const
{
	return m_busTracks.gui_items();
}

TSnapList* TSession::get_snap_list() const
{
	if (m_parentSession) {
		return m_parentSession->get_snap_list();
	}
	return m_snaplist;
}

TLocation* TSession::get_work_snap() const
{
	if (m_parentSession) {
		return m_parentSession->get_work_snap();
	}

	return m_workSnap;
}

TProject* TSession::get_project() const
{
	// A song and the project answer themselves; this is a workspace
	Q_ASSERT(m_parentSession);
	return m_parentSession->get_project();
}

TTimeLineRuler* TSession::get_timeline_ruler() const
{
	if (m_parentSession) {
        return m_parentSession->get_timeline_ruler();
	}

    return m_timeLineRuler;
}

TTimeRef TSession::get_work_location() const
{
	if (m_parentSession) {
		return m_parentSession->get_work_location();
	}
	return m_workLocation;
}

TTimeRef TSession::get_last_location() const
{
	if (m_parentSession) {
		return m_parentSession->get_last_location();
	}

	PERROR("TSession::get_last_location(): unsupported configuration, this function needs a parentSession to work!");

	return TTimeRef();
}

TTimeRef TSession::get_transport_location() const T_REALTIME_SAFE
{
	if (m_parentSession) {
		return m_parentSession->get_transport_location();
	}

    // The audio thread moves the location while rolling: read what it
    // published, up to the end of its last buffer
    if (is_transport_rolling()) {
        const TTransportPosition published = m_rtTransportPosition.read();
        if (published.sampleRate == 0) {
            return TTimeRef(published.universalFrame);
        }
        return TTimeRef(published.universalFrame) + TTimeRef(nframes_t(published.frames), uint(published.sampleRate));
    }

    // Stopped: a requested seek is where the transport will be; the audio
    // thread confirms it later (seek_finished), without a jump back meanwhile
    return is_seeking() ? m_seekTransportLocation : m_transportLocation;
}

TTransportPosition TSession::get_published_transport_position() const
{
    if (m_parentSession) {
        return m_parentSession->get_published_transport_position();
    }

    return m_rtTransportPosition.read();
}

TTimeRef TSession::get_heard_transport_location(uint64_t nowNanoseconds)
{
    if (m_parentSession) {
        return m_parentSession->get_heard_transport_location(nowNanoseconds);
    }

    if (!is_transport_rolling()) {
        m_heardPositionEstimator.reset();
        return is_seeking() ? m_seekTransportLocation : m_transportLocation;
    }

    if (nowNanoseconds != m_heardPositionNanoseconds) {
        m_heardPositionNanoseconds = nowNanoseconds;
        m_heardPosition = m_heardPositionEstimator.heard_position(
            m_rtTransportPosition.read(), nowNanoseconds, audio_device().get_playback_latency());
    }

    return m_heardPosition;
}

qreal TSession::get_hzoom() const
{
	if (m_parentSession) {
		return m_parentSession->get_hzoom();
	}
    return m_hzoom;
}

QPoint TSession::get_scrollbar_xy()
{
	QPoint point;

	if (m_parentSession) {
		point.setX(m_parentSession->get_scrollbar_xy().x());
	} else {
        point.setX(m_scrollBarXValue);
	}

    point.setY(m_scrollBarYValue);

	return point;
}

bool TSession::is_transport_rolling() const T_REALTIME_SAFE
{
	if (m_parentSession) {
		return m_parentSession->is_transport_rolling();
	}
    return get_transport_rolling_state();
}

bool TSession::is_child_session() const
{
    if (is_project_session()) {
        return false;
    }

	if (!m_parentSession) {
		return false;
	}

	return true;
}

qreal TSession::minimum_hzoom() const
{
    return 1.0 / 32.0;   // 32 pixels per frame
}

qreal TSession::maximum_hzoom() const
{
    // The whole session on 32 pixels; the views keep it on screen
    const qreal frames = qreal(get_last_location().universal_frame()) * 44100.0 / qreal(TTimeRef::UNIVERSAL_SAMPLE_RATE);
    return std::max(1024.0, frames / 32.0);
}

void TSession::set_hzoom( qreal hzoom )
{
	if (m_parentSession) {
		m_parentSession->set_hzoom(hzoom);
		m_hzoom = m_parentSession->m_hzoom;
		return;
	}

    const qreal maximum = maximum_hzoom();
    if (hzoom > maximum) {
        hzoom = maximum;
    }

    const qreal minimum = minimum_hzoom();
    if (hzoom < minimum) {
        hzoom = minimum;
    }

	qreal old_hzoom = get_hzoom();
	m_hzoom = hzoom;

    if (!TFloatCompare::nearly_equal(old_hzoom, get_hzoom())) {
		emit hzoomChanged();
	}
}

void TSession::scale_hzoom(qreal scale)
{
	this->set_hzoom(m_hzoom * scale);
}

void TSession::set_work_at(const TTimeRef &location, bool isFolder)
{
	if (m_parentSession) {
        m_parentSession->set_work_at(location, isFolder);
    }
}

void TSession::set_transport_location(TTimeRef location)
{
	if (m_parentSession) {
		m_parentSession->set_transport_location(location);
	}
}

void TSession::set_temp_follow_state(bool state)
{
	emit tempFollowChanged(state);
}

void TSession::set_scrollbar_x(int x)
{
	// this session mirrors a parent session
	// when transport rolls, this sessions playhead will _also_ try to
	// update the scrollbars position, but it's already taken care of by
	// the parent session. So do nothing here.
	// FIXME: is this a real fix? Should it be managed in PlayHead (Cursors.cpp) ??
	if (m_parentSession && m_parentSession->is_transport_rolling()) {
		return;
	}

	if (m_parentSession) {
		return m_parentSession->set_scrollbar_x(x);
	}

    m_scrollBarXValue = x;

	emit horizontalScrollBarValueChanged();
}

void TSession::set_scrollbar_y(int y)
{
    m_scrollBarYValue = y;

	emit verticalScrollBarValueChanged();
}

void TSession::set_name(const QString& name)
 {
	m_name = name;
	emit propertyChanged();
}

TCommand* TSession::toggle_solo()
{
	if (m_parentSession) {
		return m_parentSession->toggle_solo();
	}

	bool hasSolo = false;

    const auto tracks = get_tracks();

    for(TTrack* track : tracks) {
        if (track->is_solo()) {
            hasSolo = true;
        }
	}

    for (TTrack* track : tracks) {
		track->set_solo(!hasSolo);
		track->set_muted_by_solo(false);
	}

    return nullptr;
}

TCommand* TSession::toggle_mute()
{
	if (m_parentSession) {
		return m_parentSession->toggle_mute();
	}

	bool hasMute = false;
    for(TAudioTrack* track : m_audioTracks.gui_items()) {
        if (track->audio()->is_muted()) {
            hasMute = true;
        }
	}

    for(TAudioTrack* track : m_audioTracks.gui_items()) {
		track->audio()->set_muted(!hasMute);
	}

    return nullptr;
}

TCommand* TSession::toggle_arm()
{
	if (m_parentSession) {
		return m_parentSession->toggle_arm();
	}

	bool hasArmed = false;
	foreach(TAudioTrack* track, m_audioTracks.gui_items()) {
		if (track->armed()) hasArmed = true;
	}

	// Disarming every track: refused as a whole while one of them records,
	// with one message. The check is disarm()'s (is_recording_take(), the
	// same thread), so a track that gets here does not refuse a second time
	if (hasArmed) {
		for (TAudioTrack* track : m_audioTracks.gui_items()) {
			if (track->is_recording_take()) {
				tInformUser().information(tr("The tracks cannot be disarmed while %1 records").arg(track->get_name()));
				return nullptr;
			}
		}
	}

	foreach(TAudioTrack* track, m_audioTracks.gui_items()) {
		if (hasArmed) {
			track->disarm();
		} else {
			track->arm();
		}
	}

    return nullptr;
}


TCommand* TSession::start_transport()
{
	if (m_parentSession) {
		return m_parentSession->start_transport();
	}
    return nullptr;
}

TCommand* TSession::add_track(TTrack* track, bool historable)
{
    if (is_child_session()) {
        set_track_height(track->object_id(), m_parentSession->get_track_height(track->object_id()));
        TRealTimeTransaction transaction;
        private_add_track(track, transaction);
        return nullptr;
    }

    return new TAddRemoveCommand(
        this,
        track,
        historable,
        [this, track](TRealTimeTransaction& transaction) { private_add_track(track, transaction); },
        [this, track](TRealTimeTransaction& transaction) { private_remove_track(track, transaction); },
        tr("Added %1: %2").arg(track->metaObject()->className(), track->get_name())
        );
}

TCommand* TSession::remove_track(TTrack* track, bool historable)
{
    // Its take would lose its track (T163), also while the take finishes its
    // file (the clip and the take's end need the track): the sheet's
    // recording session knows. Also from a work sheet, which shares the
    // sheet's tracks
    if (auto* audioTrack = qobject_cast<TAudioTrack*>(track);
        audioTrack && audioTrack->get_sheet()->has_take_on(audioTrack)) {
        tInformUser().information(tr("Track %1 cannot be removed while it records or its recording is written")
                                      .arg(track->get_name()));
        return nullptr;
    }

    if (m_parentSession) {
        TRealTimeTransaction transaction;
        private_remove_track(track, transaction);
        return nullptr;
    }

    return new TAddRemoveCommand(
        this,
        track,
        historable,
        [this, track](TRealTimeTransaction& transaction) { private_remove_track(track, transaction); },
        [this, track](TRealTimeTransaction& transaction) { private_add_track(track, transaction); },
        tr("Removed %1: %2").arg(track->metaObject()->className(), track->get_name())
        );
}

void TSession::private_add_track(TTrack* track, TRealTimeTransaction& transaction)
{
	switch(track->get_type()) {
    case TTrack::AUDIO:
        m_audioTracks.add(qobject_cast<TAudioTrack*>(track), transaction);
		break;
    case TTrack::BUS:
        m_busTracks.add(qobject_cast<TBusTrack*>(track), transaction);
		break;
	default:
        qFatal("TSession::private_add_track() Unknown Track type, this is a programming error!");
	}

	m_tracks.insert(track->object_id(), track);

	if ( (!is_child_session()) && (audio_device().get_driver_type() == "Jack")) {
		track->connect_to_jack(true, true);
	}

	emit trackAdded(track);
}

void TSession::private_remove_track(TTrack* track, TRealTimeTransaction& transaction)
{
	// Every path here is closed during a take: remove_track() refuses, and
	// there is no undo or redo then (TProject::undo_refused())
	Q_ASSERT_X(!(track->get_type() == TTrack::AUDIO
	             && qobject_cast<TAudioTrack*>(track)->get_sheet()->has_take_on(qobject_cast<TAudioTrack*>(track))),
	           "TSession::private_remove_track", "a track removed during its take");

	switch(track->get_type()) {
    case TTrack::AUDIO:
        m_audioTracks.remove(qobject_cast<TAudioTrack*>(track), transaction);
		break;
    case TTrack::BUS:
        m_busTracks.remove(qobject_cast<TBusTrack*>(track), transaction);
		break;
	default:
        qFatal("TSession::private_remove_track() Unknown Track type, this is a programming error!");
	}

	m_tracks.remove(track->object_id());

	if ( (!is_child_session()) && (audio_device().get_driver_type() == "Jack")) {
		track->disconnect_from_jack(true, true);
	}

	emit trackRemoved(track);
}

void TSession::add_child_session(TWorkspace *child)
{
	m_childSessions.append(child);
	emit sessionAdded(child);
}

void TSession::remove_child_session(TWorkspace *child)
{
	m_childSessions.removeAll(child);
	emit sessionRemoved(child);
}

TBusTrack* TSession::new_bus_track(const QString& name, int channelCount)
{
    TObjectFactory& objects = get_project()->objects();
    TBusTrack* track = objects.make<TBusTrack>(this, name, channelCount);
    if (!is_project_session()) {
        track->add_default_post_send();
    }
    return track;
}
