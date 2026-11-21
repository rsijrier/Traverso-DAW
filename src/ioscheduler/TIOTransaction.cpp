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
