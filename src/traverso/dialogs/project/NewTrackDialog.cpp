/*
Copyright (C) 2007-2019 Remon Sijrier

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


#include "NewTrackDialog.h"
#include <QPushButton>
#include <QRadioButton>

#include "TAudioDevice.h"
#include "AudioBus.h"
#include "TInformUser.h"
#include "TProject.h"
#include "TProjectManager.h"
#include "TSheet.h"
#include "TBusTrack.h"
#include "TAudioTrack.h"

#include <CommandGroup.h>

NewTrackDialog::NewTrackDialog(QWidget * parent)
	: QDialog(parent)
{
    setupUi(this);

    set_project(pm().get_project());

    update_buses_comboboxes();
    monoRadioButton->setChecked(true);
    reset_information_label();
    m_timer.setSingleShot(true);
    m_completer.setFilterMode(Qt::MatchContains);
    m_completer.setCaseSensitivity(Qt::CaseInsensitive);

    connect(&pm(), &TProjectManager::projectLoaded, this, &NewTrackDialog::set_project);
    connect(closeButton, &QPushButton::clicked, this, &NewTrackDialog::close_clicked);
    connect(addTrackBusButton, &QPushButton::clicked, this, &NewTrackDialog::create_track);
    connect(isBusTrack, &QCheckBox::toggled, this, &NewTrackDialog::update_buses_comboboxes);
    connect(&m_timer, &QTimer::timeout, this, &NewTrackDialog::reset_information_label);
    connect(trackName, &QLineEdit::textChanged, this, &NewTrackDialog::update_completer);
}

void NewTrackDialog::showEvent(QShowEvent */*event*/)
{
        update_driver_info();
        if (m_project->get_current_session() == m_project) {
                isAudioTrack->hide();
                isBusTrack->setChecked(true);
        } else {
                isAudioTrack->show();
                isAudioTrack->setChecked(true);
        }
}

void NewTrackDialog::create_track()
{
	if (! m_project) {
        tInformUser().information(tr("New Track cannot be created if there is no Project loaded!!"));
		return;
	}
	
        TSession* session = m_project->get_current_session();
        if ( ! session ) {
		return ;
	}
	
        QString title = trackName->text();
	
	if (title.isEmpty()) {
		title = "Untitled";
	}
	
        QString driver = audiodevice().get_driver_type();
        TSheet* sheet = qobject_cast<TSheet*>(session);
        TTrack* track;

        const int channelCount = stereoRadioButton->isChecked() ? 2 : 1;

        // A bus track gets its channels when it is made: its process bus has
        // that many, now and after a reload. An audio track plays into the
        // song's two-channel render bus; its count is that of its Jack ports
        // and of the pan law
        if (isBusTrack->isChecked()) {
                track = session->new_bus_track(title, channelCount);
        } else {
                Q_ASSERT(sheet);
                track = sheet->new_audio_track(title, TAudioTrack::INITIAL_HEIGHT);
                track->set_channel_count(channelCount);
        }


        TCommand* command = session->add_track(track);
        command->setText(tr("Added %1: %2").arg(track->metaObject()->className(), track->get_name()));
        TCommand::process_command(command);

        if (driver == "Jack") {
                track->connect_to_jack(true, true);
        } else {
            TAudioTrack* audioTrack = qobject_cast<TAudioTrack*>(track);
            TBusTrack* busTrack = qobject_cast<TBusTrack*>(track);

            QList<QListWidgetItem*> selectedItems = routingInputListWidget->selectedItems();
            foreach(QListWidgetItem* item, selectedItems) {
                // add external input (AudioTrack only)
                if (audioTrack) {
                    track->add_input_bus(item->text());
                }
                // If new track is a Bus Track, and the selected item is an AudioTrack
                // then we route AudioTrack to this Bus by adding Bus to the post send
                // of AudioTrack.
                // If AudioTrack already had any post sends then we remove it by default here
                if (busTrack) {
                    TAudioTrack* inputAudioTrack = qobject_cast<TAudioTrack*>(m_project->get_track(item->data(Qt::UserRole).value<TrackId>()));
                    if (inputAudioTrack) {
                        inputAudioTrack->remove_all_post_sends();
                        inputAudioTrack->add_post_send(busTrack->object_id());
                    }
                }
            }

            // add post send to Track/Bus if any was selected; the outputs chosen
            // replace the default send to the master
            QList<QListWidgetItem*> selectedOutputItems = routingOutputListWidget->selectedItems();
            if (!selectedOutputItems.isEmpty()) {
                track->remove_all_post_sends();
            }
            foreach(QListWidgetItem* item, selectedOutputItems) {
                // A track, or a port by name
                if (item->data(Qt::UserRole).canConvert<TrackId>()) {
                    track->add_post_send(item->data(Qt::UserRole).value<TrackId>());
                } else if (AudioBus* port = m_project->get_playback_bus(item->text())) {
                    track->add_post_send(port);
                }
            }
        }

        QString styleSheet = "color: darkGreen; background: lightGreen; padding: 5px; border: solid 1px;";
        // informationLabel->setStyleSheet(styleSheet);
        informationLabel->setText(tr("Created new Track '%1'' in Sheet '%2'").arg(track->get_name(), session->get_name()));

        m_timer.start(2000);

        trackName->setFocus();
        trackName->setText("");
}

void NewTrackDialog::update_completer(const QString &text)
{
    if (!isBusTrack->isChecked()) {
        return;
    }

    routingInputListWidget->setCurrentRow(-1, QItemSelectionModel::Clear);

    if (text.isEmpty()) {
        return;
    }

    m_completer.setCompletionPrefix(text);

    for (int i = 0; m_completer.setCurrentRow(i); i++) {
        for(int j = 0; j < routingInputListWidget->count(); ++j) {
            QListWidgetItem* item = routingInputListWidget->item(j);
            if (item->text() == m_completer.currentCompletion()) {
                routingInputListWidget->setCurrentRow(j, QItemSelectionModel::Select);
            }
        }
    }
}

void NewTrackDialog::set_project(TProject * project)
{
	m_project = project;
}

void NewTrackDialog::update_buses_comboboxes()
{
        routingInputListWidget->clear();
        routingOutputListWidget->clear();

        TSession* session = m_project->get_current_session();

        if ( ! session ) {
                return ;
        }

        if (isBusTrack->isChecked()) {
                jackInPortsCheckBox->setChecked(false);
                routingInputListWidget->setSelectionMode(QAbstractItemView::SelectionMode::MultiSelection);
        } else {
                routingInputListWidget->setSelectionMode(QAbstractItemView::SelectionMode::SingleSelection);
                jackInPortsCheckBox->setChecked(true);
        }

        QListWidgetItem* item = new QListWidgetItem(routingOutputListWidget);
        item->setText(tr("Internal Buses:"));
        item->setForeground(QColor("grey"));
        item->setFlags(Qt::NoItemFlags);

        QList<TBusTrack*> subs;
        subs.append(session->get_master_out_bus_track());
        subs.append(session->get_bus_tracks());
        subs.append(m_project->get_master_out_bus_track());
        foreach(TBusTrack* sg, subs) {
            QListWidgetItem* item = new QListWidgetItem(routingOutputListWidget);
            item->setText(sg->get_name());
            item->setData(Qt::UserRole, QVariant::fromValue(sg->object_id()));
        }

        QList<AudioBus*> hardwareBuses = m_project->get_hardware_buses();

        item = new QListWidgetItem(routingOutputListWidget);
        item->setText(tr("External Outputs:"));
        item->setForeground(QColor("grey"));
        item->setFlags(Qt::NoItemFlags);
        foreach(AudioBus* bus, hardwareBuses) {
            if (isAudioTrack->isChecked() && bus->get_type() == AudioChannel::ChannelIsInput) {
                QListWidgetItem* item = new QListWidgetItem(routingInputListWidget);
                item->setText(bus->get_name());
            }
            if (bus->get_type() == AudioChannel::ChannelIsOutput) {
                QListWidgetItem* item = new QListWidgetItem(routingOutputListWidget);
                item->setText(bus->get_name());
            }
        }

        TSheet* sheet = qobject_cast<TSheet*>(session);
        if (isBusTrack->isChecked() && sheet) {
            foreach(TAudioTrack* at, sheet->get_audio_tracks()) {
                QListWidgetItem* item = new QListWidgetItem(routingInputListWidget);
                item->setText(at->get_name());
                item->setData(Qt::UserRole, QVariant::fromValue(at->object_id()));
            }
        }


        if (isAudioTrack->isChecked()) {
            routingInputListWidget->setCurrentRow(0);
        }
        routingOutputListWidget->setCurrentRow(1);
        m_completer.setModel(routingInputListWidget->model());

        update_completer(trackName->text());
}

void NewTrackDialog::update_driver_info()
{
        QString driver = audiodevice().get_driver_type();
        if (driver == "Jack") {
                jackFrame->show();
        } else {
                jackFrame->hide();
        }
}

void NewTrackDialog::close_clicked()
{
    hide();
}

void NewTrackDialog::reset_information_label()
{
        QString styleSheet = "color: black;";
        // informationLabel->setStyleSheet(styleSheet);
        informationLabel->setText(tr("Fill in Track name, and hit enter to add new Track"));
}
