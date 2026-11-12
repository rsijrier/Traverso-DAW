// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TAudioClipList.h"

#include "TAudioClip.h"
#include "TRtTransaction.h"

TAudioClipList::TAudioClipList()
    : m_snapshot([this]() { return Snapshot::build(m_index.entities()); }, std::make_shared<const Snapshot>())
{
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

void TAudioClipList::position_changed(TRtTransaction& transaction)
{
    m_snapshot.mark_changed(transaction);
}

void TAudioClipList::reorder(TAudioClip* clip)
{
    m_index.update(clip);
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
    snapshot->window(low, high, [&](const Snapshot::Entry& entry) T_REALTIME_SAFE { result |= entry.clip->process(context); });
    return result;
}
