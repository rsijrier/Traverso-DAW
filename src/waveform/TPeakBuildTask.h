// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TCrossThreadValue.h"
#include "TPeakFile.h"
#include "TPeakPyramid.h"
#include "TPeakStream.h"
#include "TWaveformColumns.h"

#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

/**
 * @brief What a peak build reads: an audio source at its own rate.
 *
 * read() keeps the contract of TAudioDecoder (TAudioDecoder.h), through
 * which peaks of an audio file are built: it gives the count asked, fewer
 * only at the end of the source or on an error, and 0 after that. The end
 * can come before frame_count() (a file cut short, a damaged part): the
 * pyramid ends there. A negative count: the read failed, the build fails.
 */
class TPeakBuildSource : public TWaveformSampleSource
{
public:
    virtual uint rate() const = 0;
    virtual int channel_count() const = 0;
    // As the source reports it
    virtual qint64 frame_count() const = 0;
};

/**
 * @brief Makes the peak file of one audio source in a TPeakStream, one step
 * at a time: a build reads the source into level 0, then post-processes;
 * a recording's stream (level 0 complete) is post-processed only.
 *
 * Whoever runs it calls step() until it returns false; each step reads
 * about a second of the source, or post-processes a piece. The first step opens the source, so the decoder is opened on the
 * thread that builds. A reader of the stream sees the waveform grow. The
 * last step puts the file under its name. State, error and progress belong
 * to the thread that steps; cancel() is io's (the thread role io).
 */
class TPeakBuildTask
{
public:
    using OpenSource = std::function<std::unique_ptr<TPeakBuildSource>(QString* error)>;

    enum class State
    {
        Waiting,    // not started
        Running,
        Done,       // the peak file is in place
        Failed,     // see error()
        Cancelled
    };

    // stream: where the peaks go, at the rate and channel count the source
    // must have (its waveform knows them). readFrames: frames per step, 0
    // for a second of the source.
    TPeakBuildTask(OpenSource openSource, QString audioPath, std::shared_ptr<TPeakStream> stream, qint64 readFrames = 0);
    // A recording's stream after its finish(): post-processing only
    explicit TPeakBuildTask(std::shared_ptr<TPeakStream> recorded);
    ~TPeakBuildTask();

    // One read of the source into the stream, or a piece of
    // post-processing; true while work remains
    bool step();
    void cancel() { m_cancelled.publish(true); }

    State state() const { return m_state; }
    const QString& error() const { return m_error; }
    int progress() const { return m_progress; }
    const QString& peak_path() const { return m_stream->peak_path(); }
    const std::shared_ptr<TPeakStream>& stream() const { return m_stream; }

    // Opens an audio file with Traverso's decoders, at the file's own rate
    static OpenSource audio_file(const QString& fileName);

private:
    bool start();
    bool read_source();
    bool fail(const QString& error);
    void release();

    OpenSource m_openSource;
    QString m_audioPath;
    std::shared_ptr<TPeakStream> m_stream;
    qint64 m_readFrames;

    std::unique_ptr<TPeakBuildSource> m_source;
    std::vector<std::vector<float>> m_samples;
    std::vector<float*> m_channels;
    std::vector<const float*> m_constChannels;
    qint64 m_reportedFrames{0};
    qint64 m_position{0};

    // io's worker cancels (in the service's step(), when the future was
    // cancelled) and observes it in step()
    TCrossThreadValue<bool, TThreadRole::IO> m_cancelled{false};
    State m_state{State::Waiting};
    QString m_error;
    int m_progress{0};
};
