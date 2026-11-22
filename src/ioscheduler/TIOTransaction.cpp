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
    , m_ending(std::exchange(other.m_ending, {}))
    , m_leaving(std::exchange(other.m_leaving, {}))
    , m_owner(std::exchange(other.m_owner, nullptr))
    , m_afterIO(std::exchange(other.m_afterIO, nullptr))
    , m_failureOwner(std::exchange(other.m_failureOwner, nullptr))
    , m_onWriteFailure(std::exchange(other.m_onWriteFailure, nullptr))
{
}

TIOTransaction::~TIOTransaction()
{
    // A removal goes only as a forward: the audio thread may still read the
    // streams until the transaction that took them out of its schedule was
    // applied
    Q_ASSERT_X(m_leaving.empty(), "TIOTransaction", "a removal goes only into after_applied(), never at once");
    if (!m_ending.empty()) {
        Q_ASSERT_X(m_afterIO, "TIOTransaction", "an end set without after_io(): its writers are never deleted");
        m_scheduler.end_inputs(std::move(m_ending), m_owner, [closure = std::move(m_afterIO)](std::vector<TIOStream*> finished) {
            closure(TIOResult{{}, std::move(finished)});
        });
        return;
    }
    // Empty is nothing: no request, and no reply
    if (m_streams.empty()) {
        return;
    }
    m_scheduler.add_streams(std::move(m_streams), m_group, m_owner, add_answer(), m_failureOwner, std::move(m_onWriteFailure));
}

std::function<void(std::vector<TIOStream*> ready)> TIOTransaction::add_answer()
{
    if (!m_afterIO) {
        return {};
    }
    return [closure = std::exchange(m_afterIO, nullptr)](std::vector<TIOStream*> ready) {
        closure(TIOResult{std::move(ready), {}});
    };
}

TIOTransaction::operator TIOAddressedRequest() &&
{
    if (!m_leaving.empty()) {
        QObject* owner = std::exchange(m_owner, nullptr);
        std::function<void(std::vector<TIOStream*> finished)> answer;
        if (m_afterIO) {
            answer = [closure = std::exchange(m_afterIO, nullptr)](std::vector<TIOStream*> finished) {
                closure(TIOResult{{}, std::move(finished)});
            };
        }
        return m_scheduler.addressed_remove_streams(std::exchange(m_leaving, {}), owner, std::move(answer));
    }
    if (!m_ending.empty()) {
        Q_ASSERT_X(m_afterIO, "TIOTransaction", "an end set without after_io(): its writers are never deleted");
        QObject* owner = std::exchange(m_owner, nullptr);
        return m_scheduler.addressed_end_inputs(std::exchange(m_ending, {}), owner,
                                           [closure = std::exchange(m_afterIO, nullptr)](std::vector<TIOStream*> finished) {
                                               closure(TIOResult{{}, std::move(finished)});
                                           });
    }
    if (m_streams.empty()) {
        return TIOAddressedRequest{};
    }
    std::function<void(std::vector<TIOStream*> ready)> answer = add_answer();
    QObject* owner = std::exchange(m_owner, nullptr);
    QObject* failureOwner = std::exchange(m_failureOwner, nullptr);
    return m_scheduler.addressed_add_streams(std::exchange(m_streams, {}), m_group, owner, std::move(answer), failureOwner,
                            std::exchange(m_onWriteFailure, nullptr));
}

void TIOTransaction::add_stream(TIOStream* stream)
{
    Q_ASSERT(stream);
    Q_ASSERT_X(m_ending.empty() && m_leaving.empty(), "TIOTransaction::add_stream",
               "one set: adds, ends and removals are never mixed");
    m_streams.push_back(stream);
}

void TIOTransaction::end_input(TIOStream* writer)
{
    Q_ASSERT(writer);
    Q_ASSERT_X(!m_group, "TIOTransaction::end_input", "a writer has no song");
    Q_ASSERT_X(m_streams.empty() && m_leaving.empty(), "TIOTransaction::end_input",
               "one set: adds, ends and removals are never mixed");
    Q_ASSERT_X(!m_onWriteFailure, "TIOTransaction::end_input", "on_write_failure() belongs to the add of writers");
    m_ending.push_back(writer);
}

void TIOTransaction::remove_stream(TIOStream* stream)
{
    Q_ASSERT(stream);
    Q_ASSERT_X(m_streams.empty() && m_ending.empty(), "TIOTransaction::remove_stream",
               "one set: adds, ends and removals are never mixed");
    Q_ASSERT_X(!m_onWriteFailure, "TIOTransaction::remove_stream", "on_write_failure() belongs to the add of writers");
    m_leaving.push_back(stream);
}

void TIOTransaction::on_write_failure(QObject* owner, std::function<void(TIOStream* writer)> closure)
{
    Q_ASSERT_X(owner && closure, "TIOTransaction::on_write_failure", "a failure closure needs its owner and its closure");
    Q_ASSERT_X(!m_onWriteFailure, "TIOTransaction::on_write_failure", "once per transaction");
    Q_ASSERT_X(!m_group, "TIOTransaction::on_write_failure", "a write failure is a writer's: no group");
    Q_ASSERT_X(m_ending.empty(), "TIOTransaction::on_write_failure", "it belongs to the add of writers, not an end set");
    m_failureOwner = owner;
    m_onWriteFailure = std::move(closure);
}

void TIOTransaction::after_io(QObject* owner, std::function<void(const TIOResult& result)> closure)
{
    Q_ASSERT_X(owner && closure, "TIOTransaction::after_io", "a reply needs its owner and its closure");
    Q_ASSERT_X(!m_afterIO, "TIOTransaction::after_io", "one reply per transaction");
    m_owner = owner;
    m_afterIO = std::move(closure);
}
