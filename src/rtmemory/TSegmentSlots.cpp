// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TSegmentSlots.h"

#include <cassert>
#include <cstring>

static_assert(std::atomic<segment_position_t>::is_always_lock_free, "the reader loads the slots without a lock");

static std::vector<audio_sample_t*> samples_of(const std::vector<TLockedMemoryPool::Buffer>& buffers)
{
    std::vector<audio_sample_t*> samples;
    samples.reserve(buffers.size());
    for (const TLockedMemoryPool::Buffer& buffer : buffers) {
        samples.push_back(reinterpret_cast<audio_sample_t*>(buffer.data));
    }
    return samples;
}

std::optional<std::vector<TLockedMemoryPool::Buffer>> TSegmentSlots::take_buffers(TLockedMemoryPool& pool, std::uint32_t channels,
                                                                                     std::uint32_t slotCount)
{
    assert(channels > 0 && slotCount > 0);
    assert(TLockedMemoryPool::RegionBytes % channel_bytes(slotCount) == 0);

    std::vector<TLockedMemoryPool::Buffer> buffers;
    buffers.reserve(channels);
    for (std::uint32_t channel = 0; channel < channels; ++channel) {
        TLockedMemoryPool::Buffer buffer = pool.take(channel_bytes(slotCount));
        if (!buffer.data) {
            for (const TLockedMemoryPool::Buffer& taken : buffers) {
                pool.give_back(taken);
            }
            return std::nullopt;
        }
        buffers.push_back(buffer);
    }
    return buffers;
}

TSegmentSlots::TSegmentSlots(TLockedMemoryPool& pool, std::vector<TLockedMemoryPool::Buffer> buffers, std::uint32_t slotCount)
    : m_pool(pool)
    , m_buffers(std::move(buffers))
    , m_channelSamples(samples_of(m_buffers))
    , m_slotCount(slotCount)
    , m_slotSegment(new std::atomic<segment_position_t>[slotCount])
    , m_slotValid(new std::atomic<std::uint32_t>[slotCount])
{
    static_assert(SegmentFrames <= 0xffffu, "the valid frames are packed in 16 bits each");
    assert(!m_buffers.empty() && slotCount > 0);
    for (const TLockedMemoryPool::Buffer& buffer : m_buffers) {
        assert(buffer.data && buffer.bytes == channel_bytes(slotCount));
        (void)buffer;
    }
    for (std::uint32_t slot = 0; slot < m_slotCount; ++slot) {
        m_slotSegment[slot].store(NoSegment, std::memory_order_relaxed);
        m_slotValid[slot].store(std::uint32_t(SegmentFrames) << 16, std::memory_order_relaxed);
    }
}

TSegmentSlots::~TSegmentSlots() T_BLOCKING
{
    for (const TLockedMemoryPool::Buffer& buffer : m_buffers) {
        m_pool.give_back(buffer);
    }
}

void TSegmentSlots::copy_out(segment_position_t segment, nframes_t offset, nframes_t frameCount,
                             audio_sample_t* const* destination, nframes_t at) const T_REALTIME_SAFE
{
    assert(offset + frameCount <= SegmentFrames);
    const std::size_t first = slot_of(segment) * SegmentFrames + offset;
    for (std::size_t channel = 0; channel < m_channelSamples.size(); ++channel) {
        std::memcpy(destination[channel] + at, m_channelSamples[channel] + first, frameCount * sizeof(audio_sample_t));
    }
    // The filler never fills a segment its user lets the reader read: the
    // slot still holds it after the copy
    assert(holds(segment));
}

void TSegmentSlots::begin_fill(segment_position_t segment) T_REALTIME_SAFE
{
    assert(segment != NoSegment);
    const segment_position_t before = m_filling.exchange(segment, std::memory_order_relaxed);
    assert(before == NoSegment && "one fill at a time");
    (void)before;
    std::atomic<segment_position_t>& slot = m_slotSegment[slot_of(segment)];
    if (slot.load(std::memory_order_relaxed) != NoSegment) {
        slot.store(NoSegment, std::memory_order_release);
    }
}

audio_sample_t* TSegmentSlots::fill_samples(segment_position_t segment, std::uint32_t channel) T_REALTIME_SAFE
{
    assert(channel < m_channelSamples.size());
    assert(m_filling.load(std::memory_order_relaxed) == segment && "samples of a segment not being filled");
    return m_channelSamples[channel] + slot_of(segment) * SegmentFrames;
}

void TSegmentSlots::zero_frames(segment_position_t segment, nframes_t from, nframes_t to) T_REALTIME_SAFE
{
    assert(m_filling.load(std::memory_order_relaxed) == segment && "zeros in a segment not being filled");
    assert(from <= to && to <= SegmentFrames);
    const std::size_t first = slot_of(segment) * SegmentFrames + from;
    for (audio_sample_t* samples : m_channelSamples) {
        std::memset(samples + first, 0, std::size_t(to - from) * sizeof(audio_sample_t));
    }
}

void TSegmentSlots::end_fill(segment_position_t segment, ValidFrames valid) T_REALTIME_SAFE
{
    assert(m_filling.load(std::memory_order_relaxed) == segment && "the end of a fill not begun");
    assert(valid.from <= valid.to && valid.to <= SegmentFrames);
    // The valid frames before the number: a reader that finds the number sees them
    m_slotValid[slot_of(segment)].store(std::uint32_t(valid.from) | (std::uint32_t(valid.to) << 16), std::memory_order_relaxed);
    m_slotSegment[slot_of(segment)].store(segment, std::memory_order_release);
    m_filling.store(NoSegment, std::memory_order_relaxed);
}

void TSegmentSlots::cancel_fill(segment_position_t segment) T_REALTIME_SAFE
{
    assert(m_filling.load(std::memory_order_relaxed) == segment && "a cancel of a fill not begun");
    (void)segment;
    m_filling.store(NoSegment, std::memory_order_relaxed);
}

void TSegmentSlots::empty_all()
{
    assert(m_filling.load(std::memory_order_relaxed) == NoSegment && "a fill not ended or cancelled");
    for (std::uint32_t slot = 0; slot < m_slotCount; ++slot) {
        m_slotSegment[slot].store(NoSegment, std::memory_order_relaxed);
    }
}
