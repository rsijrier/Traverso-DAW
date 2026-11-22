// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// What it is for: a stream for the io scheduler's tests that reads and
// writes nothing and counts what the scheduler does with it.
// Where it comes from: test_io_scheduler.cpp; shared with
// test_io_scheduler_risks.cpp.
// What is in it: its steps, seeks, rate changes, rings and retirement as
// atomics (the steps run on the pool's threads), a hook at the start of
// each step that a test can hold the step in, and a wake it signals when a
// step starts and ends and when it is retired, so a test waits on events.

#include "TIOStream.h"
#include "TThreadWake.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>

// A stream that counts what the scheduler does with it
class FakeStream final : public TIOStream
{
public:
    explicit FakeStream(bool needsWork, int fill = 100, int stepMicroseconds = 0)
        : m_needsWork(needsWork), m_fill(fill), m_stepMicroseconds(stepMicroseconds) {}

    TIOStream::State disk_state(const TTimeRef&) override { return {.needsWork = m_needsWork, .countsForFill = true, .fill = m_fill}; }
    Progress step(const StepInfo& info) override
    {
        return Progress{step_body(info), false};
    }
    int step_body(const StepInfo& info)
    {
        m_entered.fetch_add(1);
        if (m_wake) {
            m_wake->signal();
        }
        if (m_onStep) {
            m_onStep();
        }
        if (m_retired.load()) {
            m_stepsAfterRetire.fetch_add(1);
        }
        // Out of the scheduler since retire(): only a first seek with a new
        // rate may come, that of the stream added again (it makes new rings)
        if (m_out.load()) {
            if (info.seek && info.sampleRateChanged) {
                m_out.store(false);
            } else {
                m_stepsWhileOut.fetch_add(1);
            }
        }
        if (m_stepMicroseconds > 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(m_stepMicroseconds));
        }
        m_lastTransport.store(info.transportLocation.universal_frame());
        m_lastGeneration.store(info.generation);
        if (info.seek) {
            m_lastSeek.store(info.seekLocation.universal_frame());
            m_seeks.fetch_add(1);
            if (info.sampleRateChanged) {
                m_rateChanges.fetch_add(1);
                m_rate.store(info.outputRate);
            }
        }
        m_steps.fetch_add(1);
        if (m_wake) {
            m_wake->signal();
        }
        return m_fill;
    }
    void set_output_rate_and_resampler(int outputRate, const Resampler& resampler) override
    {
        m_rate.store(uint(outputRate));
        m_quality.store(resampler.choice.quality);
    }
    uint get_channel_count() const T_REALTIME_SAFE override { return 1; }
    void prepare_ring_buffers(nframes_t) override { m_prepared.fetch_add(1); }
    void retire() override
    {
        m_retired.fetch_add(1);
        m_out.store(true);
        if (m_wake) {
            m_wake->signal();
        }
    }

    bool m_needsWork;
    int m_fill;
    int m_stepMicroseconds;
    // Runs at the start of each step, on the worker (a test holds a step
    // there); set before the stream is added
    std::function<void()> m_onStep;
    // Signalled when a step starts and when it ends, and at retire() (a
    // test's wait_until()); borrowed, set before the stream is added
    TThreadWake* m_wake{nullptr};
    std::atomic<int> m_entered{0};       // steps that started
    std::atomic<int> m_steps{0};
    std::atomic<int> m_seeks{0};
    std::atomic<int> m_rateChanges{0};
    std::atomic<uint> m_rate{0};
    std::atomic<int> m_quality{-1};
    std::atomic<int> m_prepared{0};
    std::atomic<int> m_retired{0};
    std::atomic<int> m_stepsAfterRetire{0};
    std::atomic<bool> m_out{false};          // retired, not added again
    std::atomic<int> m_stepsWhileOut{0};     // steps on rings that went
    std::atomic<qint64> m_lastTransport{0};
    std::atomic<qint64> m_lastSeek{0};
    std::atomic<quint64> m_lastGeneration{0};
};
