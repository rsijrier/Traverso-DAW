// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TTypes.h"

#include <QtGlobal>

class TProcessContext;
class TTransportControl;

// A member function bound to a function pointer, called like one. On the
// audio processing path (RealtimeSafe, the default) the bound function has to
// be T_REALTIME_SAFE: one that is not does not bind (noexcept, every
// compiler), and Clang checks the call as real-time safe
// (doc/design/realtime-audio-path.md).
template <typename Signature, bool RealtimeSafe = true>
class TRealTimeCallBack;

template <typename ReturnType, typename... Args, bool RealtimeSafe>
class TRealTimeCallBack<ReturnType(Args...), RealtimeSafe> {
public:
    TRealTimeCallBack() : m_instance(nullptr), m_stub(nullptr) {}

    // Safely binds any member function at compile time
    template <typename T, ReturnType(T::*Method)(Args...) T_REALTIME_SAFE_IF(RealtimeSafe)>
    static TRealTimeCallBack from_method(T* instance) {
        TRealTimeCallBack d;
        d.m_instance = instance;
        d.m_stub = [](void* obj_ptr, Args... args) T_REALTIME_SAFE_IF(RealtimeSafe) -> ReturnType {
            return (static_cast<T*>(obj_ptr)->*Method)(args...);
        };
        return d;
    }

    // Invocation operator: executes exactly like a raw function pointer
    ReturnType operator()(Args... args) const T_REALTIME_SAFE_IF(RealtimeSafe) {
        Q_ASSERT(m_stub);
        return (*m_stub)(m_instance, args...);
    }

    explicit operator bool() const T_REALTIME_SAFE { return m_stub != nullptr; }

private:
    void* m_instance;
    ReturnType (*m_stub)(void*, Args...) T_REALTIME_SAFE_IF(RealtimeSafe);
};

using TAudioDriverReadWriteCallBack = TRealTimeCallBack<int(nframes_t)>;
using TProcessCallBack              = TRealTimeCallBack<int(TProcessContext&)>;
// The driver's loop: its clock waits for the device, by design not real-time
// safe; the path starts at TAudioDevice::run_cycle()
using TRunCycleCallBack             = TRealTimeCallBack<int(), false>;
using TTransportControlCallBack      = TRealTimeCallBack<int(TTransportControl*)>;
// Applies the messages the GUI posted to the audio thread, first in every
// cycle (TAudioDevice::set_apply_messages_callback(),
// TRealTimeMessenger::apply_messages_callback())
using TApplyMessagesCallBack        = TRealTimeCallBack<void()>;
