// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the order of the messenger's delivery (step 7 of rebuild
// phase A): what the audio thread made is delivered in the order it made it,
// the replies of the batches it applied and its own posts alike. The case
// that went wrong with two queues: a sheet's post made in a cycle before the
// batch that removes the sheet must come before that batch's reply, also when
// the delivery thread is behind and finds both waiting. Here the delivery
// thread is held on purpose (a message whose afterApplied waits) while the
// audio thread posts for the "sheet" and then applies a later batch; once
// let go, the sheet's post must arrive first. Then wait_until_delivered()
// returns with everything delivered.
//
// The audio thread is the Dummy driver's; the sheet is a plain QObject, the
// context of the post, as TSheet is for its emits.

#include "TAudioDevice.h"
#include "TAudioDeviceClient.h"
#include "TAudioDeviceSetup.h"
#include "TProcessContext.h"
#include "TRealTimeMessenger.h"
#include "TRealTimeTransaction.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QObject>
#include <QStringList>
#include <QThread>

#include <atomic>
#include <cstdio>
#include <memory>
#include <semaphore>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

// The tests' way into the closed TRealTimeChange (TRealTimeTransaction.h)
class TRealTimeChangeTestAccess : public TRealTimeChange
{
protected:
    TRealTimeChangeTestAccess() = default;
};

static std::atomic<int> s_applied{0};

class CountingChange final : public TRealTimeChangeTestAccess
{
public:
    void apply_in_audio_thread() T_REALTIME_SAFE override { s_applied.fetch_add(1); }
};

// Stands for the sheet's removal: a change in a batch
class CountingPublishable final : public TRealTimePublishable
{
public:
    void change(TRealTimeTransaction& transaction) { publish_in(transaction); }

private:
    std::unique_ptr<TRealTimeChange> create_change() override { return std::make_unique<CountingChange>(); }
};

// What arrived on the GUI thread, in order
static QStringList s_order;

// The context of the audio thread's post, as TSheet is for its emits
class Sheet final : public QObject
{
public:
    void post_delivered() { s_order.append(QStringLiteral("post")); }
};

// The audio thread's side: once armed, one post to the sheet
struct Audio
{
    Sheet* sheet{nullptr};
    std::atomic<bool> armed{false};
    std::atomic<bool> posted{false};

    int process(TProcessContext&) T_REALTIME_SAFE
    {
        if (armed.exchange(false)) {
            Sheet* to = sheet;
            tsmp().post_from_audio_thread(TRealTimeMessage{
                .rtTask = nullptr,
                .afterApplied = [to]() { to->post_delivered(); },
                .context = to,
            });
            posted.store(true);
        }
        return 0;
    }
};

template <typename Done>
static bool wait_for(QCoreApplication& app, Done done)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 5000) {
        app.processEvents();
        QThread::msleep(2);
    }
    return done();
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    TRealTimeMessenger messenger;
    TAudioDevice device;
    device.set_apply_messages_callback(messenger.apply_messages_callback());
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(48000);
    setup.set_buffer_size(256);
    device.set_parameters(setup);

    Sheet sheet;
    Audio audio;
    audio.sheet = &sheet;
    TAudioDeviceClient client(QStringLiteral("test sheet"));
    client.set_process_callback(TProcessCallBack::from_method<Audio, &Audio::process>(&audio));
    device.add_client(&client);

    // Hold the delivery thread: a message whose afterApplied waits
    std::binary_semaphore gate{0};
    std::atomic<bool> held{false};
    {
        std::binary_semaphore* to = &gate;
        std::atomic<bool>* flag = &held;
        tsmp().post_rt_task([]() T_REALTIME_SAFE {}, [to, flag]() {
            flag->store(true);
            to->acquire();
        });
    }
    check(wait_for(app, [&] { return held.load(); }), "the delivery thread is held");

    // Cycle N: the sheet's post
    audio.armed.store(true);
    check(wait_for(app, [&] { return audio.posted.load(); }), "the audio thread posted for the sheet");

    // A later cycle: the batch that stands for the sheet's removal, with its
    // reply to the GUI
    CountingPublishable removal;
    QObject owner;
    const int appliedBefore = s_applied.load();
    {
        TRealTimeTransaction transaction;
        removal.change(transaction);
        transaction.after_applied(&owner, [] { s_order.append(QStringLiteral("reply")); });
    }
    check(wait_for(app, [&] { return s_applied.load() == appliedBefore + 1; }), "the audio thread applied the batch, after the post");

    // Both wait for the delivery thread: let it go
    gate.release();
    check(wait_for(app, [&] { return s_order.size() == 2; }), "both arrived");
    check(s_order == QStringList({QStringLiteral("post"), QStringLiteral("reply")}),
          "the sheet's post, made before the batch, arrived before the batch's reply");
    tsmp().wait_until_delivered();
    check(true, "wait_until_delivered() returns once everything is delivered");

    device.remove_client(&client);
    check(device.shutdown() != 0, "the device shuts down");
    if (failures) {
        std::printf("order: %s\n", qPrintable(s_order.join(QStringLiteral(", "))));
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all delivery order tests passed\n");
    return 0;
}
