// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TAudioTake.h"

#include "AudioBus.h"

std::unique_ptr<TAudioTake> TAudioTake::start(const TTakeTarget& target, const TTakeContext& context,
                                              const TTakeClipCreator& creator, Failure& failure)
{
    Q_ASSERT(target.track && target.bus);
    Q_ASSERT(creator.makeSource && creator.makeClip && creator.giveSource && creator.openFile && creator.takeWritten);

    // Check first: what can fail, before anything exists that would have to
    // be undone
    const uint channelCount = target.bus->get_channel_count();
    if (channelCount == 0) {
        failure = Failure::NoChannels;
        return nullptr;
    }
    std::unique_ptr<TAudioRecorder> recorder =
        TAudioRecorder::create(context.sourcesDir, target.fileName, target.bus, context.projectRate, context.settings,
                               context.device, target.bus->get_bus_type() == AudioBus::BusIsHardware);
    if (!recorder) {
        failure = Failure::FileNotCreated;
        return nullptr;
    }

    // Then create: these cannot fail
    TBufferedAudioStreamReader* source = creator.makeSource(target.name, target.fileName, channelCount);
    TAudioClip* clip = creator.makeClip(target.track, target.name, context.location);
    creator.giveSource(clip, recorder.get(), source);

    failure = Failure::None;
    return std::unique_ptr<TAudioTake>(new TAudioTake(target, creator, std::move(recorder), source, clip));
}

TAudioTake::TAudioTake(const TTakeTarget& target, const TTakeClipCreator& creator, std::unique_ptr<TAudioRecorder> recorder,
                       TBufferedAudioStreamReader* source, TAudioClip* clip)
    : m_target(target)
    , m_creator(creator)
    , m_recorder(std::move(recorder))
    , m_source(source)
    , m_clip(clip)
{
}

TAudioTake::~TAudioTake() = default;

void TAudioTake::end()
{
    Q_ASSERT(!m_ended);
    m_ended = true;
    m_recorder->set_finishing();
}

bool TAudioTake::open_file()
{
    return m_creator.openFile(m_source, m_recorder->file_name());
}

void TAudioTake::take_written(TRealTimeTransaction& transaction)
{
    m_creator.takeWritten(m_clip, m_source, transaction);
}
