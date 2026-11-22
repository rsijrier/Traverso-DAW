// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the message order through the messenger: a message
// posted after a transaction closed comes after that transaction's batch,
// in the audio thread (its task sees the changes applied) and in the worker
// (its callback runs after the batch's), and a signal its callback emits
// reaches a slot in the GUI thread, queued, in the order of the messages.
// Also when the transaction was nested: the message follows the outermost
// commit. With the Dummy driver, so the changes are applied as in the
// application.

#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TRealTimeMessenger.h"
#include "TRealTimeTransaction.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QObject>
#include <QThread>

#include <atomic>
#include <cstdio>
#include <memory>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

// What happened, in order, across the threads
static std::atomic<int> s_applied{0};
static std::atomic<int> s_order{0};
static std::atomic<int> s_batchDone{0};

// A change that counts its apply; the worker deletes it with its batch, which
// is the batch's callback
// The tests' way into the closed TRealTimeChange (TRealTimeTransaction.h): defined here
// only, so the application cannot make a change of its own
class TRealTimeChangeTestAccess : public TRealTimeChange
{
protected:
    TRealTimeChangeTestAccess() = default;
};

class CountingChange final : public TRealTimeChangeTestAccess
{
public:
    ~CountingChange() override { s_batchDone.store(s_order.fetch_add(1) + 1); }
    void apply_in_audio_thread() T_REALTIME_SAFE override { s_applied.fetch_add(1); }
};

class CountingPublishable final : public TRealTimePublishable
{
public:
    void change(TRealTimeTransaction& transaction) { publish_in(transaction); }

private:
    std::unique_ptr<TRealTimeChange> create_change() override { return std::make_unique<CountingChange>(); }
};

// The GUI-thread object the worker's callbacks emit on, as the recording
// session does
class Receiver final : public QObject
{
    Q_OBJECT

public:
    Receiver()
    {
        connect(this, &Receiver::applied, this, &Receiver::record, Qt::QueuedConnection);
    }

    std::vector<int> numbers;
    bool guiThread{true};

signals:
    void applied(int number);

private:
    void record(int number)
    {
        numbers.push_back(number);
        guiThread = guiThread && QThread::currentThread() == QCoreApplication::instance()->thread();
    }
};

// What a message saw
struct Seen
{
    std::atomic<int> appliedInTask{-1};
    std::atomic<int> callbackOrder{-1};
};

static void post_after(Receiver& receiver, Seen& seen, int number)
{
    tsmp().post_rt_task([&seen]() T_REALTIME_SAFE { seen.appliedInTask.store(s_applied.load()); },
                        [&receiver, &seen, number]() {
                            seen.callbackOrder.store(s_order.fetch_add(1) + 1);
                            emit receiver.applied(number);
                        });
}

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
    // The messenger first, as the application's owner makes it (Traverso)
    TRealTimeMessenger messenger;
    TAudioDevice device;
    device.set_apply_messages_callback(messenger.apply_messages_callback());
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(48000);
    setup.set_buffer_size(256);
    device.set_parameters(setup);

    Receiver receiver;
    CountingPublishable publishable;

    // One transaction, then a message: the message's task sees the change, its
    // callback runs after the batch's, its signal reaches the GUI
    {
        Seen seen;
        {
            TRealTimeTransaction transaction;
            publishable.change(transaction);
        }
        post_after(receiver, seen, 1);
        check(wait_for(app, [&] { return receiver.numbers.size() == 1; }), "one transaction: the signal arrives");
        check(seen.appliedInTask.load() == 1, "one transaction: the message's task runs after the change");
        check(seen.callbackOrder.load() > s_batchDone.load() && s_batchDone.load() > 0,
              "one transaction: the message's callback runs after the batch's");
        check(receiver.guiThread, "one transaction: the slot runs in the GUI thread");
    }

    // Nested: the message posted after the outermost closed follows the
    // outer's later change too
    {
        Seen seen;
        {
            TRealTimeTransaction outer;
            {
                TRealTimeTransaction inner;
                publishable.change(inner);
            }
            publishable.change(outer);
        }
        post_after(receiver, seen, 2);
        check(wait_for(app, [&] { return receiver.numbers.size() == 2; }), "nested: the signal arrives");
        check(seen.appliedInTask.load() == 2, "nested: the message's task runs after the outermost commit's change");
        check(seen.callbackOrder.load() > s_batchDone.load(), "nested: the message's callback runs after the batch's");
    }

    // Two messages in a row: the slots run in their order
    {
        Seen first;
        Seen second;
        post_after(receiver, first, 3);
        post_after(receiver, second, 4);
        check(wait_for(app, [&] { return receiver.numbers.size() == 4; }), "two messages: both signals arrive");
        check(receiver.numbers == std::vector<int>({1, 2, 3, 4}), "the slots run in the order of the messages");
    }

    check(!TRealTimeTransaction::is_open(), "no transaction left open");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all message order tests passed\n");
    return 0;
}

#include "test_message_order.moc"
