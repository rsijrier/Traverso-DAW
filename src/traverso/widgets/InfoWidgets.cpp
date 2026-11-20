/*
Copyright (C) 2005-2008 Remon Sijrier 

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

#include "InfoWidgets.h"

#include "TAudioDevice.h"
#include "TConfig.h"
#include "TMainWindow.h"
#include "TInputEventDispatcher.h"
#include "MessageWidget.h" 
#include "TProject.h"
#include "TProjectManager.h"
#include "TSheet.h"
#include "TThemer.h"
#include "TAudioTrack.h"
#include "AudioBus.h"
#include "TFloatCompare.h"

#include <QPainter>
#include <QLineEdit>
#include <QByteArray>
#include <QPushButton>
#include <QLabel>
#include <QHBoxLayout>
#include <QAction>


#if defined (Q_OS_WIN)
#include <windows.h>
#elif defined (Q_OS_MAC)
#include <sys/param.h>
#include <sys/mount.h>
#else
#if defined(HAVE_SYS_VFS_H)
#include <sys/vfs.h>
#endif
#endif





#if defined (Q_OS_MAC)
static const int SONG_TOOLBAR_HEIGHT = 27;
#else
static const int SONG_TOOLBAR_HEIGHT = 24;
#endif


SystemResources::SystemResources(QWidget * parent)
	: InfoWidget(parent)
{
	
	m_writeBufferStatus = new SystemValueBar(this);
	m_readBufferStatus = new SystemValueBar(this);
	m_readBufferStatus->setToolTip(tr("Read Buffer Status"));
	m_writeBufferStatus->setToolTip(tr("Write Buffer Status"));
    m_dspCpuUsage = new SystemValueBar(this);
    m_diskReadCpuUsage = new SystemValueBar(this);
    m_diskWriteCpuUsage = new SystemValueBar(this);
    m_icon = new QPushButton(this);
    m_icon->setIcon(TMainWindow::find_pixmap(":/memorysmall"));
    m_icon->setFlat(true);
	m_icon->setMaximumWidth(20);
	m_icon->setFocusPolicy(Qt::NoFocus);

        m_collectedNumber = new QLabel(this);
        m_collectedNumber->setFocusPolicy(Qt::NoFocus);
        collected_number_changed();
	
	m_writeBufferStatus->set_range(0, 100);
	m_writeBufferStatus->add_range_color(0, 40, QColor(255, 0, 0));
	m_writeBufferStatus->add_range_color(40, 60, QColor(255, 255, 0));
	m_writeBufferStatus->add_range_color(60, 100, QColor(227, 254, 227));
	m_writeBufferStatus->setMinimumWidth(60);
    m_writeBufferStatus->set_text("W");

	m_readBufferStatus->set_range(0, 100);
	m_readBufferStatus->add_range_color(0, 40, QColor(255, 0, 0));
	m_readBufferStatus->add_range_color(40, 60, QColor(255, 255, 0));
	m_readBufferStatus->add_range_color(60, 100, QColor(227, 254, 227));
	m_readBufferStatus->setMinimumWidth(60);
    m_readBufferStatus->set_text("R");

    m_dspCpuUsage->set_range(0, 100);
    m_dspCpuUsage->set_int_rounding(false);
    m_dspCpuUsage->setMinimumWidth(90);
    m_dspCpuUsage->add_range_color(0, 60, QColor(227, 254, 227));
    m_dspCpuUsage->add_range_color(60, 75, QColor(255, 255, 0));
    m_dspCpuUsage->add_range_color(75, 100, QColor(255, 0, 0));
    m_dspCpuUsage->set_text("DSP CPU");

    m_diskReadCpuUsage->set_range(0, 100);
    m_diskReadCpuUsage->set_int_rounding(false);
    m_diskReadCpuUsage->setMinimumWidth(70);
    m_diskReadCpuUsage->add_range_color(0, 60, QColor(227, 254, 227));
    m_diskReadCpuUsage->add_range_color(60, 75, QColor(255, 255, 0));
    m_diskReadCpuUsage->add_range_color(75, 100, QColor(255, 0, 0));
    m_diskReadCpuUsage->set_text("CPU");

    m_diskWriteCpuUsage->set_range(0, 100);
    m_diskWriteCpuUsage->set_int_rounding(false);
    m_diskWriteCpuUsage->setMinimumWidth(70);
    m_diskWriteCpuUsage->add_range_color(0, 60, QColor(227, 254, 227));
    m_diskWriteCpuUsage->add_range_color(60, 75, QColor(255, 255, 0));
    m_diskWriteCpuUsage->add_range_color(75, 100, QColor(255, 0, 0));
    m_diskWriteCpuUsage->set_text("CPU");

    QHBoxLayout* lay = new QHBoxLayout(this);
    lay->addSpacing(6);

    lay->addWidget(m_icon);

    lay->addWidget(m_readBufferStatus);
    lay->addWidget(m_diskReadCpuUsage);

    lay->addSpacing(12);

    lay->addWidget(m_writeBufferStatus);
    lay->addWidget(m_diskWriteCpuUsage);

    lay->addSpacing(12);

    lay->addWidget(m_dspCpuUsage);
    lay->addSpacing(12);

    lay->addWidget(TMainWindow::instance()->get_track_finder());
    lay->addWidget(m_collectedNumber);

    lay->setContentsMargins(0, 0, 0, 0);
    lay->addSpacing(6);
    setLayout(lay);
    setFrameStyle(QFrame::NoFrame);

	connect(&m_updateTimer, &QTimer::timeout, this, &SystemResources::update_status);
	
	update_status();

    m_updateTimer.start(750);

	connect(&ied(), &TInputEventDispatcher::collectedNumberChanged, this, &SystemResources::collected_number_changed);
}

void SystemResources::update_status( )
{
    float time = audiodevice().get_cpu_time();

	int bufReadStatus = 100;
	int bufWriteStatus = 100;
	
	if (m_project) {
        auto sheet = m_project->get_active_sheet();
        if (!sheet) {
            return;
        }

        bufReadStatus = sheet->get_read_lowest_buffer_fill();
        bufWriteStatus = sheet->get_write_lowest_buffer_fill();
        // One io scheduler: one step load, read once, shown in both bars
        float stepLoad;
        if (sheet->get_step_load(stepLoad)) {
            m_diskReadCpuUsage->set_value(stepLoad);
            m_diskWriteCpuUsage->set_value(stepLoad);
        }
	}

    m_readBufferStatus->set_value(bufReadStatus);
	m_writeBufferStatus->set_value(bufWriteStatus);
    m_dspCpuUsage->set_value(time);
}


QSize SystemResources::sizeHint() const
{
	return QSize(250, SONG_TOOLBAR_HEIGHT);
}

void SystemResources::collected_number_changed()
{
        QString number = ied().get_collected_number();
        if (!number.isEmpty() || !number.isNull()) {
                m_collectedNumber->setText(tr("Num. Input: ") + number);
        }
}



DriverInfo::DriverInfo( QWidget * parent )
	: InfoWidget(parent)
{
	m_driver = new QPushButton();

    m_driver->setToolTip(tr("Change Audio Device settings"));
//	m_driver->setFlat(true);
	m_driver->setFocusPolicy(Qt::NoFocus);
	
    QHBoxLayout* lay = new QHBoxLayout(this);
    lay->addWidget(m_driver);
    lay->setContentsMargins(0, 0, 0, 0);
	setLayout(lay);
	
	setFrameStyle(QFrame::NoFrame);
	
	connect(&audiodevice(), &TAudioDevice::driverParamsChanged, this, &DriverInfo::update_driver_info);
	connect(&audiodevice(), &TAudioDevice::bufferUnderRun, this, &DriverInfo::update_xrun_info);
    connect(&audiodevice(), &TAudioDevice::latencyChanged, this, &DriverInfo::draw_information);
    connect(m_driver, &QPushButton::clicked, TMainWindow::instance(), &TMainWindow::show_settings_dialog_sound_system_page);
	
	update_driver_info();
}

void DriverInfo::update_driver_info( )
{
	xrunCount = 0;
	draw_information();
}

void DriverInfo::draw_information( )
{
    QString text;
    QString latency = audiodevice().get_driver_latency_in_ms();

    QByteArray xruns;
    if (xrunCount) {
        xruns = QByteArray::number(xrunCount).prepend(" xruns ");
    }

    text = audiodevice().get_driver_information();
    if (audiodevice().is_driver_loaded()) {
        text += "   " + QString::number(audiodevice().get_sample_rate() / 1000.0, 'f', 1) + "KHz @ " + latency + xruns;
    }
    m_driver->setText(text);
    if (audiodevice().get_driver_type() == "Dummy") {
        m_driver->setStyleSheet("QPushButton {color: red;}");
    } else {
        m_driver->setStyleSheet("");
    }
    updateGeometry();
}

void DriverInfo::update_xrun_info( )
{
	xrunCount++;
	draw_information();
}

QSize DriverInfo::sizeHint() const
{
	return QSize(m_driver->width(), SONG_TOOLBAR_HEIGHT);
}

void DriverInfo::enterEvent(QEnterEvent * /*event*/)
{
//	m_driver->setFlat(false);
}

void DriverInfo::leaveEvent(QEvent * /*event*/)
{
//	m_driver->setFlat(true);
}



HDDSpaceInfo::HDDSpaceInfo(QWidget* parent )
	: InfoWidget(parent)
{
	m_button = new QPushButton;
    m_button->setIcon(TMainWindow::find_pixmap(":/harddrivesmall"));
	m_button->setFlat(true);
	m_button->setFocusPolicy(Qt::NoFocus);
	m_button->setEnabled(false);
	
        QHBoxLayout* lay = new QHBoxLayout;
    lay->setContentsMargins(0, 0, 0, 0);
	lay->addWidget(m_button);
	setLayout(lay);
	
	setFrameStyle(QFrame::NoFrame);
	
	connect(&updateTimer, &QTimer::timeout, this, &HDDSpaceInfo::update_status);
	
	update_status();
    updateTimer.start(20000);
}


void HDDSpaceInfo::set_session(TSession* session)
{
        m_session = session;

        if (! m_session) {
        updateTimer.start(20000);
        return;
    }

    update_status();

	connect(m_session, &TSession::transportStopped, this, &HDDSpaceInfo::sheet_stopped, Qt::UniqueConnection);
	connect(m_session, &TSession::transportStarted, this, &HDDSpaceInfo::sheet_started, Qt::UniqueConnection);
}

void HDDSpaceInfo::sheet_started()
{
    updateTimer.start(5000);
    m_button->setEnabled(true);
    update_status();
}

void HDDSpaceInfo::sheet_stopped()
{
    updateTimer.start(60000);
    m_button->setEnabled(false);
    update_status();
}



void HDDSpaceInfo::update_status( )
{
	if (!m_project) {
		m_button->setText("No Info");
		return;
	}
	
	double space = 0.0;
	
#if defined (Q_OS_WIN)
	__int64 freebytestocaller, totalbytes, freebytes; 
	if (! GetDiskFreeSpaceEx(m_project->get_root_dir().toStdWString().c_str(),
					(PULARGE_INTEGER)&freebytestocaller,
					(PULARGE_INTEGER)&totalbytes,
					(PULARGE_INTEGER)&freebytes)) 
	{
// 		info().warning("HHDSpaceInfo: " + QString().sprintf("error: %lu", GetLastError()));
		m_button->setText("No Info");
		return;
	}
	
	space =  double(freebytestocaller / (1 << 20));
#else

#if !defined(HAVE_SYS_VFS_H)
	m_button->setText("No Info");
	return;
#else
	
	struct statfs fs;
	statfs(qUtf8Printable(m_project->get_root_dir()), &fs);
	space = floor (fs.f_bavail * (fs.f_bsize / 1048576.0));
#endif
#endif

	QList<TSheet*> recordingSheets;
	foreach(TSheet* sheet, m_project->get_sheets()) {
		if (sheet->is_recording() && sheet->any_audio_track_armed()) {
			recordingSheets.append(sheet);
		}
	}
	
	QString text;

    // The channels the takes are written with: those of each armed track's
    // input bus (TAudioRecorder writes the input bus), not the track's own
    // channel count. A track without an input bus records nothing
    int recChannelCount = 0;
    for (TSheet* sheet : recordingSheets) {
        for (TAudioTrack* track : sheet->get_armed_tracks()) {
            if (AudioBus* inputBus = track->get_input_bus()) {
                recChannelCount += int(inputBus->get_channel_count());
            }
        }
    }

	if (recChannelCount > 0) {
		uint rate = m_project->project_rate();
		double availabletime = (double(TTimeRef::UNIVERSAL_SAMPLE_RATE) / rate) * space * 1048576.0;
		availabletime /= double(sizeof(float) * recChannelCount);
 		
		QString recordFormat = config().get_property("Recording", "FileFormat", "wav").toString();
		// I think a compression ratio of 40 % with wavpack is a safe estimation
		// and 50% with skipwvx...
		if (recordFormat == "wavpack") {
			QString skipwvx = config().get_property("Recording", "WavpackSkipWVX", "false").toString();
			if (skipwvx == "true") {
				availabletime = qint64(availabletime / 0.5);
			} else {
				availabletime = qint64(availabletime / 0.6);
			}
		}
		
		TTimeRef time(availabletime);
		text = TTimeRef::timeref_to_hms(time);
		if (text < "00:30:00") {
            // QPalette pal;
            // pal.setColor(QPalette::ButtonText, QColor(Qt::red));
            // m_button->setPalette(pal);
        }
	} else {
		if (space > 9216) {
			text.setNum((space/1024), 'f', 2);
			text.append(" GB");
		} else {
			text.setNum(space, 'f', 0);
			text.append(" MB");
		}
	}
	
	m_button->setText(text);
}

QSize HDDSpaceInfo::sizeHint() const
{
	return QSize(90, SONG_TOOLBAR_HEIGHT);
}






InfoWidget::InfoWidget(QWidget* parent)
	: QFrame(parent)
        , m_session(0)
	, m_project(0)
{
	setFrameStyle(QFrame::StyledPanel | QFrame::Sunken);
	connect(&pm(), &TProjectManager::projectLoaded, this, &InfoWidget::set_project);
	
	setFocusPolicy(Qt::NoFocus);
}


void InfoWidget::set_project(TProject* project )
{
	m_project = project;
	if (m_project) {
				connect(m_project, &TProject::currentSessionChanged, this, &InfoWidget::set_session);
	} else {
                set_session(0);
	}
}

void InfoWidget::set_session(TSession* session)
{
        m_session = session;
}


SysInfoToolBar::SysInfoToolBar(QWidget * parent)
	: QToolBar(parent)
{
	setObjectName(tr("System Information"));
        message = new MessageWidget(this);
	resourcesInfo = new SystemResources(this);
	hddInfo = new HDDSpaceInfo(this);
	driverInfo = new DriverInfo(this);
	
        setMovable(false);
	
	QAction* action;
	
	action = addWidget(driverInfo);
	action->setVisible(true);
	addSeparator();
	action = addWidget(resourcesInfo);
	action->setVisible(true);
	addSeparator();
	action = addWidget(hddInfo);
	action->setVisible(true);
	addSeparator();
        action = addWidget(message);
        action->setVisible(true);
}

SystemValueBar::SystemValueBar(QWidget * parent)
	: QWidget(parent)
{
	m_current = m_min = m_max = 0;
	m_text = "";
	m_introunding = true;
}

void SystemValueBar::set_value(float value)
{
    if (TFloatCompare::nearly_equal(m_current, value)) {
		return;
	}
	
	m_current = value;

	update();
}

void SystemValueBar::set_range(float min, float max)
{
	m_min = min;
	m_max = max;
	update();
}

void SystemValueBar::set_text(const QString & text)
{
	m_text = text;
}

void SystemValueBar::paintEvent(QPaintEvent* )
{
    int value = m_current;

    if (value > m_max) {
        value  = m_max;
    }

    if (value < m_min) {
        value = m_min;
    }

	QPainter painter(this);
	painter.setRenderHints(QPainter::Antialiasing);

	
    QColor color = themer()->get_system_palette_color(QPalette::WindowText);
	
    // for (int i=0; i<m_rangecolors.size(); ++i) {
    // 	RangeColor range = m_rangecolors.at(i);
 //        if (value <= range.x1 && value >= range.x0) {
    // 		color = range.color;
    // 		break;
    // 	}
    // }
	
	QRect rect = QRect(0, (height() - 15) / 2, width(), 15);
	painter.drawRect(rect);
	
	painter.setPen(Qt::NoPen);
	float scalefactor = width() / m_max;
    rect = QRect(1, (height() - 15) / 2 + 1, width() - 2 - (int)(scalefactor* (m_max - value)), 13);
	painter.drawRect(rect);

    painter.setPen(color);
	painter.setFont(themer()->get_font("InfoWidget:fontscale:values"));
	
	if (m_introunding) {
		painter.drawText(0, 0, width(), height(), Qt::AlignCenter, 
				m_text + " " + QString::number((int)m_current).append("%"));
	} else {
        painter.drawText(0, 0, width(), height(), Qt::AlignCenter,
                 m_text + " " + QString::number(double(m_current), 'f', 2).append("%"));
	}
}

QSize SystemValueBar::sizeHint() const
{
	return QSize(60, 25);
}

void SystemValueBar::set_int_rounding(bool rounding)
{
	m_introunding = rounding;
}

void SystemValueBar::add_range_color(float x0, float x1, QColor color)
{
	RangeColor range;
	range.x0 = x0;
	range.x1 = x1;
	range.color = color;
	m_rangecolors.append(range);
}

ProgressToolBar::ProgressToolBar(QWidget* parent)
	: QToolBar(tr("Progress Toolbar"), parent)
{
	m_progressBar = new QProgressBar(this);
	m_progressBar->setMinimumWidth(800);
	addWidget(m_progressBar);
	m_progressBar->setEnabled(false);
	filecount = 1;
	filenum = 1;

// 	QString style = "QProgressBar {border: 2px solid grey;border-radius: 5px; height: 10px; width 300px; text-align: center;}"
// "QProgressBar::chunk {background-color: qlineargradient(x1: 0, y1: 0, x2: 1.0, y2: 1.0,stop: 0 white, stop: 1 navy);}";

        // m_progressBar->setStyleSheet(style);
}

ProgressToolBar::~ProgressToolBar()
{
}

void ProgressToolBar::set_progress(int i)
{
	if (i == m_progressBar->maximum()) {
		if (filenum == filecount) {
			hide();
			m_progressBar->reset();
			m_progressBar->setEnabled(false);
			return;
		} else {
			++filenum;
		}
	}

	if (!m_progressBar->isEnabled()) {
		m_progressBar->setEnabled(true);
		show();
	}

	m_progressBar->setValue(i);
}

void ProgressToolBar::set_label(QString s)
{
	Q_UNUSED(s);
	m_progressBar->setFormat(tr("Importing file %1 of %2: %p%").arg(filenum).arg(filecount));
}

void ProgressToolBar::set_num_files(int i)
{
	filecount = i;
	filenum = 1;
}

//eof
