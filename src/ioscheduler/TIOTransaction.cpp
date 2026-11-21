// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TIOTransaction.h"

#include "TIOScheduler.h"

#include <utility>

TIOTransaction::TIOTransaction(TIOScheduler& scheduler, TIOGroup* group)
    : m_scheduler(scheduler)
    , m_group(group)
{
}

TIOTransaction::TIOTransaction(TIOTransaction&& other) noexcept
    : m_scheduler(other.m_scheduler)
    , m_group(other.m_group)
    , m_streams(std::exchange(other.m_streams, {}))
    , m_owner(std::exchange(other.m_owner, nullptr))
    , m_afterIO(std::exchange(other.m_afterIO, nullptr))
{
}

TIOTransaction::~TIOTransaction()
{
    // Empty is nothing: no request, and no reply
    if (m_streams.empty()) {
        return;
    }
    if (!m_afterIO) {
        m_scheduler.add_streams(std::move(m_streams), m_group);
        return;
    }
    m_scheduler.add_streams(std::move(m_streams), m_group, m_owner,
                            [closure = std::move(m_afterIO)](std::vector<TIOStream*> ready) {
                                closure(TIOResult{std::move(ready)});
                            });
}

TIOTransaction::operator TIOHandOver() &&
{
    if (m_streams.empty()) {
        return TIOHandOver{};
    }
    std::function<void(std::vector<TIOStream*> ready)> answer;
    if (m_afterIO) {
        answer = [closure = std::exchange(m_afterIO, nullptr)](std::vector<TIOStream*> ready) {
            closure(TIOResult{std::move(ready)});
        };
    }
    QObject* owner = std::exchange(m_owner, nullptr);
    return m_scheduler.wrap(std::exchange(m_streams, {}), m_group, owner, std::move(answer));
}

void TIOTransaction::add_stream(TIOStream* stream)
{
    Q_ASSERT(stream);
    m_streams.push_back(stream);
}

void TIOTransaction::after_io(QObject* owner, std::function<void(const TIOResult& result)> closure)
{
    Q_ASSERT_X(owner && closure, "TIOTransaction::after_io", "a reply needs its owner and its closure");
    Q_ASSERT_X(!m_afterIO, "TIOTransaction::after_io", "one reply per transaction");
    m_owner = owner;
    m_afterIO = std::move(closure);
}
