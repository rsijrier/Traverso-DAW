/*
    Copyright (C) 2005-2006 Remon Sijrier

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

    $Id: Traverso.h,v 1.10 2007/10/27 17:57:16 r_sijrier Exp $
*/

#pragma once

#include <QApplication>
#include <QSessionManager>

#include <memory>

class TAudioDevice;
class TIOScheduler;
class TRealTimeMessenger;

class Traverso : public QApplication
{
	Q_OBJECT

public :

        Traverso(int &argc, char **argv );
        ~Traverso();


        // SIGINT, SIGTERM or SIGHUP arrived (Main.cpp): close
        void close_on_signal(int signal);
        void create_interface();

protected:
        void saveState ( QSessionManager& manager );
        void commitData ( QSessionManager& manager );

private :
        // The three that carry the audio and the io, in the order of the
        // flow: made in this order, ended the other way round (the device
        // first, so no audio thread runs when the scheduler and the messenger
        // stop; ~Traverso()). The device is made before the configuration is
        // read (it hands the driver settings to the device)
        std::unique_ptr<TRealTimeMessenger> m_messenger;
        std::unique_ptr<TIOScheduler> m_scheduler;
        std::unique_ptr<TAudioDevice> m_audioDevice;

        void prepare_audio_device();
        void close_without_questions();
};

