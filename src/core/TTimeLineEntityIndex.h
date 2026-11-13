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
// Hand-written, real-time safe: timeline_window() starts with it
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

// The window walk: visit(item) for every one of count items, sorted by
// start, whose range meets [low, high] (low <= high), inclusive at both edges.
// longest is the longest length among them: the walk starts at low - longest
// (no item that starts earlier can reach low), stops at the first start after
// high, and keeps the ones that end at or after low. startOf(item) and
// endOf(item) give an item's range. Real-time safe: the one walk of
// TTimeLineEntityIndex::window() and the audio thread's TClipListSnapshot::window()
template <class Item, class StartOf, class EndOf, class Visit>
void timeline_window(const Item* items, std::size_t count, const TTimeRef& low, const TTimeRef& high,
                     const TTimeRef& longest, StartOf startOf, EndOf endOf, Visit visit) T_REALTIME_SAFE
{
    // low - longest is the first calculation with low: the invalid time may
    // not reach it
    Q_ASSERT(low.is_valid());
    for (std::size_t i = timeline_first_at_or_after(items, count, low - longest, startOf); i < count; ++i) {
        const Item& item = items[i];
        if (startOf(item) > high) {
            break;
        }
        if (endOf(item) >= low) {
            visit(item);
        }
    }
}

// The longest length of count items, 0 when there is none (GUI thread: the
// value timeline_window() needs)
template <class Item, class StartOf, class EndOf>
TTimeRef timeline_longest(const Item* items, std::size_t count, StartOf startOf, EndOf endOf)
{
    TTimeRef longest = TTimeRef::zero();
    for (std::size_t i = 0; i < count; ++i) {
        longest = std::max(longest, endOf(items[i]) - startOf(items[i]));
    }
    return longest;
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
 * GUI thread only. After an entity's start or end changes, resort() puts them
 * back in order and recomputes the longest length.
 *
 * Example, a track's clips (TAudioTrack):
 *
 *     TTimeLineEntityIndex<TAudioClip> index;
 *     index.insert(clipA);                          // A: 0 s .. 30 s
 *     index.insert(clipB);                          // B: 10 s .. 12 s
 *     index.insert(clipC);                          // C: 20 s .. 25 s
 *     index.insert(clipD);                          // D: 40 s .. 45 s
 *     std::vector<TAudioClip*> found = index.window(TTimeRef::seconds_to_timeref(26.0), TTimeRef::seconds_to_timeref(26.0));
 *     // found == {clipA}: the walk starts at 26 s - 30 s (the longest, A),
 *     // checks A, B and C, and stops at D, which starts after 26 s
 *
 * Users: TAudioTrack (a track's clips); planned: the markers
 * (TTimeLineMarker) and the snap list (doc/ahead-of-use.md).
 */
template <class Entity>
class TTimeLineEntityIndex
{
public:
    // The entity, in order of its start (after equal starts)
    void insert(Entity* entity)
    {
        // Here, not on the class: a member of an Entity's class may hold the
        // index while Entity is still incomplete
        static_assert(std::is_base_of_v<TTimeLineEntity, Entity>, "a TTimeLineEntityIndex holds timeline entities");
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

    // A start or end changed: all back in order, the longest length again
    // (a stable sort of all, so a group drop may call it once per entity)
    void resort()
    {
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

    // The searches of the GUI side, in the order of the index (sorted by
    // start; equal starts in the order they came). nullptr when none.

    // The first entity whose start lies after t
    Entity* first_starting_after(const TTimeRef& t) const
    {
        std::size_t i = first_at_or_after(t);
        while (i < m_entities.size() && !(start_of(m_entities[i]) > t)) {
            ++i;
        }
        return i < m_entities.size() ? m_entities[i] : nullptr;
    }

    // The entity with the latest start before t; of equal starts the first
    Entity* last_starting_before(const TTimeRef& t) const
    {
        const std::size_t end = first_at_or_after(t);
        if (end == 0) {
            return nullptr;
        }
        std::size_t i = end - 1;
        const TTimeRef start = start_of(m_entities[i]);
        while (i > 0 && start_of(m_entities[i - 1]) == start) {
            --i;
        }
        return m_entities[i];
    }

    // The first entity that covers t: starts before it and ends after it,
    // both strictly (a clip under the cursor)
    Entity* first_covering(const TTimeRef& t) const
    {
        Entity* found = nullptr;
        timeline_window(m_entities.data(), m_entities.size(), t, t, m_longest,
                        [](const Entity* entity) { return entity->location().get_start(); },
                        [](const Entity* entity) { return entity->location().get_end(); },
                        [&found, &t](Entity* entity) T_REALTIME_SAFE {
                            if (!found && entity->location().get_start() < t && entity->location().get_end() > t) {
                                found = entity;
                            }
                        });
        return found;
    }

    // The latest end of all entities, zero when there is none. Not the end
    // of the last one in the order: an entity that starts earlier can end
    // later
    TTimeRef latest_end() const
    {
        TTimeRef end = TTimeRef::zero();
        for (const Entity* entity : m_entities) {
            end = std::max(end, entity->location().get_end());
        }
        return end;
    }

    // The entities whose range meets [low, high] (low <= high), in order of
    // their start
    std::vector<Entity*> window(const TTimeRef& low, const TTimeRef& high) const
    {
        Q_ASSERT(low <= high);
        // The walk is real-time safe, so its visitor may not allocate: it
        // fills a vector as large as the index
        std::vector<Entity*> found(m_entities.size());
        Entity** out = found.data();
        std::size_t count = 0;
        timeline_window(m_entities.data(), m_entities.size(), low, high, m_longest,
                        // Inline, so the real-time walk can check them
                        [](const Entity* entity) { return entity->location().get_start(); },
                        [](const Entity* entity) { return entity->location().get_end(); },
                        [out, &count](Entity* entity) T_REALTIME_SAFE { out[count++] = entity; });
        found.resize(count);
        return found;
    }

private:
    static TTimeRef start_of(const Entity* entity) { return entity->location().get_start(); }

    // The first index whose entity starts at or after t
    std::size_t first_at_or_after(const TTimeRef& t) const
    {
        return timeline_first_at_or_after(m_entities.data(), m_entities.size(), t,
                                          [](const Entity* entity) { return entity->location().get_start(); });
    }

    void update_longest()
    {
        m_longest = timeline_longest(m_entities.data(), m_entities.size(),
                                     [](const Entity* entity) { return entity->location().get_start(); },
                                     [](const Entity* entity) { return entity->location().get_end(); });
    }

    std::vector<Entity*> m_entities;
    TTimeRef             m_longest = TTimeRef::zero();
};
