// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TTimeLineEntity.h"
#include "TTimeLineSearch.h"
#include "TTimeRef.h"

#include <algorithm>
#include <cstddef>
#include <type_traits>
#include <vector>

/**
 * @brief The entities of a timeline, sorted by start. GUI side.
 *
 * What it is for:
 *   Which entities lie in a time range, and the searches around a time
 *   (the clip after, before, or under a time).
 *
 * What is in it:
 *   - the entities, sorted by start (equal starts in the order they came);
 *   - the longest length, so a search can start at low - longest.
 *
 * The range:
 *   - always low and high, whatever the play direction; a loop jump inside
 *     one cycle is two ranges, searched one after the other;
 *   - generous at the edges: an entity that ends exactly at low or starts
 *     exactly at high is in. The entity's own rounding decides (a clip's
 *     process()).
 *
 * After an entity's start or end changes, resort() puts them back in order.
 *
 * Example, a track's clips:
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
 * Users: TAudioTrack. Planned: the markers, and video and text clips (with
 * TClip) (doc/ahead-of-use.md).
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

    // GUI-side searches, in the index's order (sorted by start, equal starts in
    // the order they came). Each returns nullptr when nothing matches.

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

    // The first entity that covers t, strictly: it starts before t and ends
    // after it (a clip under the cursor)
    Entity* first_covering(const TTimeRef& t) const
    {
        Entity* found = nullptr;
        TTimeLineSearch::window(m_entities.data(), m_entities.size(), t, t, m_longest,
                        [](const Entity* entity) { return entity->location().get_start(); },
                        [](const Entity* entity) { return entity->location().get_end(); },
                        [&found, &t](Entity* entity) T_REALTIME_SAFE {
                            if (!found && entity->location().get_start() < t && entity->location().get_end() > t) {
                                found = entity;
                            }
                        });
        return found;
    }

    // Navigation: the next or previous one in timeline order, also at an
    // equal start (equal starts in the order they came). The entity is in
    // the index
    Entity* after(const Entity* entity) const
    {
        const auto at = std::find(m_entities.begin(), m_entities.end(), entity);
        Q_ASSERT(at != m_entities.end());
        return at + 1 != m_entities.end() ? *(at + 1) : nullptr;
    }
    Entity* before(const Entity* entity) const
    {
        const auto at = std::find(m_entities.begin(), m_entities.end(), entity);
        Q_ASSERT(at != m_entities.end());
        return at != m_entities.begin() ? *(at - 1) : nullptr;
    }

    // Edges: the entity that ends exactly at t, or starts exactly at t,
    // whatever lies between; of several the first in the order
    Entity* ending_at(const TTimeRef& t) const
    {
        Entity* found = nullptr;
        // The window at t holds every entity that ends at t (its edges are
        // in)
        TTimeLineSearch::window(m_entities.data(), m_entities.size(), t, t, m_longest,
                        [](const Entity* entity) { return entity->location().get_start(); },
                        [](const Entity* entity) { return entity->location().get_end(); },
                        [&found, &t](Entity* entity) T_REALTIME_SAFE {
                            if (!found && entity->location().get_end() == t) {
                                found = entity;
                            }
                        });
        return found;
    }
    Entity* starting_at(const TTimeRef& t) const
    {
        const std::size_t i = first_at_or_after(t);
        return i < m_entities.size() && start_of(m_entities[i]) == t ? m_entities[i] : nullptr;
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
        TTimeLineSearch::window(m_entities.data(), m_entities.size(), low, high, m_longest,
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
        return TTimeLineSearch::first_at_or_after(m_entities.data(), m_entities.size(), t,
                                          [](const Entity* entity) { return entity->location().get_start(); });
    }

    void update_longest()
    {
        m_longest = TTimeLineSearch::longest(m_entities.data(), m_entities.size(),
                                     [](const Entity* entity) { return entity->location().get_start(); },
                                     [](const Entity* entity) { return entity->location().get_end(); });
    }

    std::vector<Entity*> m_entities;
    TTimeRef             m_longest = TTimeRef::zero();
};
