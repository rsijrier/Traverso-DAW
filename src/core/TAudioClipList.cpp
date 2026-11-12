// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TAudioClipList.h"

#include "TAudioClip.h"
#include "TRtTransaction.h"

TAudioClipList::TAudioClipList()
    : m_snapshot([this]() { return build_snapshot(); }, std::make_shared<const Snapshot>())
{
}

std::shared_ptr<const TAudioClipList::Snapshot> TAudioClipList::build_snapshot() const
{
    // The clips that play, with their position now and their process() as
    // the entry's step
    std::vector<Snapshot::Entry> entries;
    entries.reserve(m_index.size());
    for (TAudioClip* clip : m_index.entities()) {
        if (clip->is_playable()) {
            entries.push_back(Snapshot::Entry{clip->location().get_start(), clip->location().get_end(),
                                              TProcessCallBack::from_method<TAudioClip, &TAudioClip::process>(clip)});
        }
    }
    return Snapshot::build(std::move(entries));
}

void TAudioClipList::insert(TAudioClip* clip, TRtTransaction& transaction)
{
    m_index.insert(clip);
    update_sources();
    m_snapshot.mark_changed(transaction);
}

void TAudioClipList::remove(TAudioClip* clip, TRtTransaction& transaction)
{
    m_index.remove(clip);
    update_sources();
    m_snapshot.mark_changed(transaction);
}

void TAudioClipList::position_changed(TAudioClip* clip, TRtTransaction& transaction)
{
    // The one gate for a clip whose track is set but which is not listed
    if (m_index.contains(clip)) {
        if (!clip->is_moving()) {
            m_index.resort();
        }
        m_snapshot.mark_changed(transaction);
    }
}

void TAudioClipList::playability_changed(TRtTransaction& transaction)
{
    update_sources();
    m_snapshot.mark_changed(transaction);
}

void TAudioClipList::update_sources()
{
    for (TAudioClip* clip : m_index.entities()) {
        clip->set_source_active(clip->is_playable());
    }
}

int TAudioClipList::process(TProcessContext& context) T_REALTIME_SAFE
{
    const Snapshot* snapshot = m_snapshot.rt_snapshot();
    // The covered range as low and high, whatever the direction
    const TTimeRef start = context.get_start_location();
    const TTimeRef end = context.get_end_location();
    const TTimeRef low = std::min(start, end);
    const TTimeRef high = std::max(start, end);

    int result = 0;
    // Each clip still decides its own overlap and rounding
    snapshot->window(low, high, [&](const Snapshot::Entry& entry) T_REALTIME_SAFE { result |= entry.process(context); });
    return result;
}
