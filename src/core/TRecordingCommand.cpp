// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TRecordingCommand.h"

#include <QUndoStack>

TRecordingCommand::TRecordingCommand(Discard discard, std::unique_ptr<QUndoCommand> step, QList<TAudioClip*> takes,
                                     const QString& text)
    : QUndoCommand(text)
    , m_discard(std::move(discard))
    , m_step(std::move(step))
    , m_takes(std::move(takes))
{
    Q_ASSERT(m_step);
}

TRecordingCommand::~TRecordingCommand()
{
    if (m_applied || m_handled || m_takes.isEmpty() || !m_discard) {
        return;
    }
    // Dropped from the stack while undone: the takes can never come back
    m_discard(m_takes);
}

void TRecordingCommand::redo()
{
    if (m_firstRedo) {
        // Pushed after the recording: the takes are in their tracks already
        m_firstRedo = false;
        return;
    }
    m_step->redo();
    m_applied = true;
}

void TRecordingCommand::undo()
{
    m_step->undo();
    m_applied = false;
    if (m_discardOnUndo) {
        setObsolete(true);
    }
}

TRecordingCommand* TRecordingCommand::last_discardable(const QUndoStack& stack)
{
    if (stack.index() == 0 || stack.index() != stack.count()) {
        return nullptr;
    }
    auto* last = dynamic_cast<const TRecordingCommand*>(stack.command(stack.index() - 1));
    return const_cast<TRecordingCommand*>(last);
}
