// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TTimeLineEntity.h"
#include "TTimeRef.h"

#include <algorithm>
#include <cstddef>
#include <type_traits>
#include <vector>

// The first of count items, sorted by start, whose start is at or after
// key; count when there is none. startOf(item) gives an item's start.
// Hand-written, real-time safe: the audio thread's side of a time window
// (TAudioClipList) uses it too
template <class Item, class StartOf>
std::size_t timeline_first_at_or_after(const Item* items, std::size_t count, const TTimeRef& key,
                                       StartOf startOf) T_REALTIME_SAFE
{
    std::size_t low = 0;
    std::size_t high = count;
    while (low < high) {
        const std::size_t middle = low + (high - low) / 2;
        if (startOf(items[middle]) < key) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low;
}

/**
 * @brief The entities of a timeline, sorted by start: the GUI side of "which
 *        of them lie in a time range".
 *
 * One question (principles.md): whose time range meets [low, high]. The index
 * keeps its entities sorted by start (TTimeLineEntity::comes_before; equal
 * starts keep the order in which they came) and the longest length, so a
 * window starts its walk at low - longest: no entity that starts earlier can
 * reach low.
 *
 * The range is low and high, whatever the playback direction: a reverse
 * play or a loop never changes the index, a loop jump inside one cycle is two
 * ranges, searched one after the other. The search is generous at the
 * edges, never strict: an entity that ends exactly at low or starts exactly at
 * high is in the window, the entity's own rounding decides (a clip's
 * process()).
 *
 * GUI thread only. After an entity's start or end changes, update() puts it
 * back in order and recomputes the longest length.
 *
 * Example, a track's clips (TAudioClipList):
 *
 *     TTimeLineIndex<TAudioClip> index;
 *     index.insert(clipA);                          // A: 0 s .. 30 s
 *     index.insert(clipB);                          // B: 10 s .. 12 s
 *     index.insert(clipC);                          // C: 20 s .. 25 s
 *     index.insert(clipD);                          // D: 40 s .. 45 s
 *     std::vector<TAudioClip*> found = index.window(TTimeRef::seconds_to_timeref(26.0), TTimeRef::seconds_to_timeref(26.0));
 *     // found == {clipA}: the walk starts at 26 s - 30 s (the longest, A),
 *     // checks A, B and C, and stops at D, which starts after 26 s
 *
 * Users: TAudioClipList (a track's clips); planned: the markers
 * (TTimeLineMarker) and the snap list (doc/ahead-of-use.md).
 */
template <class Entity>
class TTimeLineIndex
{
public:
    // The entity, in order of its start (after equal starts)
    void insert(Entity* entity)
    {
        // Here, not on the class: a member of an Entity's class may hold the
        // index while Entity is still incomplete
        static_assert(std::is_base_of_v<TTimeLineEntity, Entity>, "a TTimeLineIndex holds timeline entities");
        Q_ASSERT(entity);
        Q_ASSERT(!contains(entity));
        const auto at = std::upper_bound(m_entities.begin(), m_entities.end(), entity, &TTimeLineEntity::comes_before);
        m_entities.insert(at, entity);
        update_longest();
    }

    void remove(Entity* entity)
    {
        const auto at = std::find(m_entities.begin(), m_entities.end(), entity);
        Q_ASSERT(at != m_entities.end());
        m_entities.erase(at);
        update_longest();
    }

    // Its start or end changed: back in order, the longest length again
    void update(Entity* entity)
    {
        Q_ASSERT(contains(entity));
        std::stable_sort(m_entities.begin(), m_entities.end(), &TTimeLineEntity::comes_before);
        update_longest();
    }

    bool contains(const Entity* entity) const
    {
        return std::find(m_entities.begin(), m_entities.end(), entity) != m_entities.end();
    }

    // Sorted by start
    const std::vector<Entity*>& entities() const { return m_entities; }
    std::size_t size() const { return m_entities.size(); }
    bool is_empty() const { return m_entities.empty(); }

    // The longest length of an entity, 0 when there is none
    TTimeRef longest() const { return m_longest; }

    // The entities whose range meets [low, high] (low <= high), in order of
    // their start
    std::vector<Entity*> window(const TTimeRef& low, const TTimeRef& high) const
    {
        Q_ASSERT(low <= high);
        std::vector<Entity*> found;
        const std::size_t first = timeline_first_at_or_after(m_entities.data(), m_entities.size(), low - m_longest,
                                                             // Inline, so the real-time search can check it
                                                             [](const Entity* entity) { return entity->location().get_start(); });
        for (std::size_t i = first; i < m_entities.size(); ++i) {
            Entity* entity = m_entities[i];
            if (entity->get_location_start() > high) {
                break;
            }
            if (entity->get_location_end() >= low) {
                found.push_back(entity);
            }
        }
        return found;
    }

private:
    void update_longest()
    {
        m_longest = TTimeRef();
        for (const Entity* entity : m_entities) {
            const TTimeRef length = entity->get_location_end() - entity->get_location_start();
            if (length > m_longest) {
                m_longest = length;
            }
        }
    }

    std::vector<Entity*> m_entities;
    TTimeRef             m_longest;
};
