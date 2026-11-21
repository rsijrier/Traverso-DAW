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

#pragma once

#include "TAudioDriver.h"
#include "TTypes.h"
#include <jack/jack.h>
#include <QObject>
#include <QPointer>
#include <QVector>

#include <atomic>
#include <cstdint>

class TJackDriver : public TAudioDriver
{
    Q_OBJECT
public:
    TJackDriver(TAudioDevice* device);
    ~TJackDriver();

    int  process_callback (nframes_t nframes);
    int _read(nframes_t nframes) T_REALTIME_SAFE override;
    int _write(nframes_t nframes) T_REALTIME_SAFE override;
    int _run_cycle() override {return 1;}
    int setup(QList<AudioChannel* > channels, const QString &projectName);
    int attach() override;
    int start() override;
    int stop() override;

    QString get_device_name() override;
    QString get_device_longname() override;

    void add_channel(AudioChannel* channel);
    void remove_channel(AudioChannel* channel);

    float get_cpu_load();

    size_t is_running() const {return m_running == 1;}
    jack_client_t* get_client() const {return m_jackClient;}
    bool is_slave() const {return m_isSlave;}
    void update_config();

    virtual bool supports_free_wheeling() const override {
        return true;
    }

    void start_free_wheeling() final;
    void stop_free_wheeling() final;

    virtual bool runs_in_blocking_mode() const override {
        return false;
    }

    nframes_t get_playback_latency_frames() const override;
    nframes_t get_capture_latency_frames() const override;

private:

    // The output (input) port whose playback (capture) latency stands for
    // all of them: the first one registered. Written in the GUI thread, read
    // in JACK's latency callback thread
    std::atomic<jack_port_t*> m_latencyReferencePort{nullptr};
    std::atomic<jack_port_t*> m_captureLatencyReferencePort{nullptr};

    static void _latency_callback(jack_latency_callback_mode_t mode, void* arg);
    void update_playback_latency();
    void update_capture_latency();

    struct PortChannelPair {
        PortChannelPair() {
            jackport = nullptr;
            channel = nullptr;
        }

        jack_port_t*    jackport;
        AudioChannel*   channel;
        QString         name;
    };

    volatile size_t         m_running;
    jack_client_t*          m_jackClient;
    QList<PortChannelPair*> m_inputs;
    QList<PortChannelPair*> m_outputs;
    // Made on the GUI thread with the driver: a removed port's pcpairRemoved
    // reaches the GUI thread through the messenger, which reads this there
    // (deliver_pcpair_removed())
    QPointer<TJackDriver> m_self{this};
    // The delivery thread, after the audio thread let go of pcpair: a queued
    // call to the messenger with a copy of m_self; the driver is deleted
    // only after the delivery (TRealTimeMessenger::wait_until_delivered())
    void deliver_pcpair_removed(PortChannelPair* pcpair);
    TTransportControl       m_transportControl;

    // The transport position at which Traverso is ready to roll, -1 when it
    // is not ready. Written by the process callback, read by the sync
    // callback, which may run in another thread, see jack_sync_callback().
    std::atomic<std::int64_t> m_readyAtFrame{-1};

    bool                    m_isSlave;

    int  jack_sync_callback (jack_transport_state_t, jack_position_t*);

    static int _xrun_callback(void *arg);
    static int  _process_callback (nframes_t nframes, void *arg);
    static void _thread_init_callback(void *arg);
    static int _bufsize_callback(jack_nframes_t nframes, void *arg);
    static void _freewheel_callback(int starting, void* arg);
    static void _on_jack_shutdown_callback(void* arg);
    static int  _jack_sync_callback (jack_transport_state_t, jack_position_t*, void *arg);

private slots:
    // In the audio thread (post_rt_task())
    void private_add_port_channel_pair(PortChannelPair* pair) T_REALTIME_SAFE;
    void private_remove_port_channel_pair(PortChannelPair* pair) T_REALTIME_SAFE;
    void cleanup_removed_port_channel_pair(PortChannelPair* pair);

signals:
    void jackShutDown();
    void pcpairRemoved(PortChannelPair*);

};



//eof

