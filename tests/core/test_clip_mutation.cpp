// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TMutationReply::decide(): the decision of a clip
// mutation's answer, and of TTrackMove::plan(): what a mutation's answer and
// a move decide, whatever the io scheduler does underneath.
//
// What it checks, as a table: the orderings of a mutation, its undo and redo
// and their answers, each answer deciding on the GUI as it is when it runs
// (rule 3):
//   - add, answer: the clip enters;
//   - fast undo (add, undo before the answer): the clip never enters;
//   - undo then redo before the answer: the clip enters (twice, one per
//     answer; the track's schedule side is a set);
//   - a stream removed before it was ready (rule 4): its clip does not enter;
//   - a clip without a valid reader: enters with the answer, no io;
//   - the undo of a removal (its add a hop after the removal's): the clip
//     enters again when its stream is ready; a stream retired before the
//     answer is not ready, and the clip does not enter;
//   - split, answer: left and right enter, old leaves, in one answer;
//   - split, undo before the answer: nothing enters, old stays;
//   - split, left and right removed before the answer: nothing enters, old
//     leaves (a clip to remove leaves when the GUI no longer holds it,
//     whatever entered);
//   - split, undo then redo before the answer: left and right enter, old
//     leaves;
//   - split, undo, redo, all before the answers: each answer takes out only
//     what the GUI let go of when it runs;
//   - undo of a split after its answer: old enters, left and right leave in
//     the same answer (no gap).
//
// And TTrackMove::plan(), a move to another track:
//   - a clip on the schedule side moves on both sides, in one plan (the
//     caller applies it in one transaction: one cycle), with no io part;
//   - a clip whose add's answer is still pending moves on the GUI side only;
//     its answer then lets it enter (decide(): the new track holds it);
//   - a take that records moves on the GUI side only; at takeWritten it joins
//     the schedule side of the track that holds it then;
//   - a clip without a target track stays.
//
// Not checked here: the real track, its schedule side and the transaction
// (TSheet::create_command_mutate_clips(); T140, the core headless). The clips,
// tracks and streams are opaque pointers: decide() reads none of them.

#include "TClipMutation.h"

#include <QSet>

#include <cstdio>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

// Stand-ins: addresses only, never read
static char s_clips[8];
static char s_streams[8];
static char s_track[3];
static TAudioClip* clip(int i) { return reinterpret_cast<TAudioClip*>(&s_clips[i]); }
static TIOStream* stream(int i) { return reinterpret_cast<TIOStream*>(&s_streams[i]); }
static TAudioTrack* const Track = reinterpret_cast<TAudioTrack*>(&s_track[0]);
static TAudioTrack* const Other = reinterpret_cast<TAudioTrack*>(&s_track[1]);

static TAudioClip* const Old = clip(0);
static TAudioClip* const Left = clip(1);
static TAudioClip* const Right = clip(2);
static TAudioClip* const Added = clip(3);
static TAudioClip* const NoReader = clip(4);

// Each clip's stream: clip i reads stream i, the clip without a reader none
static TIOStream* stream_of(TAudioClip* c)
{
    return c == NoReader ? nullptr : stream(int(reinterpret_cast<char*>(c) - s_clips));
}

// The GUI as the test sets it before an answer runs
struct Gui
{
    QSet<TAudioClip*> holds;
    std::function<bool(TAudioClip*)> in() const { return [this](TAudioClip* c) { return holds.contains(c); }; }
};

static TMutationReply answer(const TClipMutation& mutation, const std::vector<TIOStream*>& ready, const Gui& gui)
{
    return TMutationReply::decide(mutation, ready, gui.in(), stream_of);
}

static TClipMutation add(QList<TAudioClip*> clips)
{
    return TClipMutation{{{Track, clips}}, {}};
}

static TClipMutation split()
{
    return TClipMutation{{{Track, {Left, Right}}}, {{Track, {Old}}}};
}

int main()
{
    using Clips = QList<TAudioClip*>;
    Gui gui;

    // Add, answer
    gui.holds = {Added};
    TMutationReply reply = answer(add({Added}), {stream_of(Added)}, gui);
    check(reply.enter == Clips{Added} && reply.leave.isEmpty(), "add: the clip enters");

    // Fast undo: add, undo before the answer (the GUI let go; io may still
    // answer its stream as ready, or without it when the removal came first)
    gui.holds = {};
    reply = answer(add({Added}), {stream_of(Added)}, gui);
    check(reply.enter.isEmpty(), "fast undo, stream ready: the clip never enters");
    reply = answer(add({Added}), {}, gui);
    check(reply.enter.isEmpty(), "fast undo, stream removed first (rule 4): the clip never enters");

    // Undo then redo before the answer: two adds, two answers, the GUI holds
    // it at both
    gui.holds = {Added};
    const TMutationReply first = answer(add({Added}), {stream_of(Added)}, gui);
    const TMutationReply second = answer(add({Added}), {stream_of(Added)}, gui);
    check(first.enter == Clips{Added} && second.enter == Clips{Added},
          "undo then redo: each answer lets it enter (the schedule side is a set: once)");

    // A stream removed before it was ready: not in ready
    gui.holds = {Added, Left};
    reply = answer(add({Added, Left}), {stream_of(Left)}, gui);
    check(reply.enter == Clips{Left}, "rule 4: a clip whose stream is not in ready does not enter");

    // The undo of a removal: the removal's hop and then the add's, through
    // the one FIFO; the add finds the stream (taken back, or added again)
    // and answers it as ready: the clip enters again
    gui.holds = {Added};
    reply = answer(add({Added}), {stream_of(Added)}, gui);
    check(reply.enter == Clips{Added}, "undo of a removal: the clip enters again with its stream ready");
    // Its stream retired before the answer: not in ready, the clip does not
    // enter (it would read freed rings)
    reply = answer(add({Added}), {}, gui);
    check(reply.enter.isEmpty(), "undo of a removal, stream retired: the clip does not enter");

    // A clip without a valid reader: no io, it enters with the answer
    gui.holds = {NoReader, Added};
    reply = answer(add({NoReader, Added}), {stream_of(Added)}, gui);
    check(reply.enter == Clips({NoReader, Added}), "no reader: it enters with the others, in the same answer");
    reply = answer(add({NoReader}), {}, gui);
    check(reply.enter == Clips{NoReader}, "no reader alone: it enters with the (empty) set's answer");

    // Split, answer: left and right in, old out, one answer (one transaction)
    gui.holds = {Left, Right};
    reply = answer(split(), {stream_of(Left), stream_of(Right)}, gui);
    check(reply.enter == Clips({Left, Right}) && reply.leave == Clips{Old}, "split: left and right enter, old leaves");

    // Split, undo before the answer: their streams are ready, the GUI holds
    // old again: nothing enters, old stays
    gui.holds = {Old};
    reply = answer(split(), {stream_of(Left), stream_of(Right)}, gui);
    check(reply.enter.isEmpty() && reply.leave.isEmpty(), "split, undo before the answer: nothing enters, old stays");

    // Split, then left and right removed before the answer (a plain removal,
    // old untouched): nothing enters, and old still leaves, else it would
    // play on with no GUI holding it
    gui.holds = {};
    reply = answer(split(), {stream_of(Left), stream_of(Right)}, gui);
    check(reply.enter.isEmpty() && reply.leave == Clips{Old},
          "split, left and right removed before the answer: nothing enters, old leaves");

    // Split, undo then redo before the answer: the GUI holds left and right
    gui.holds = {Left, Right};
    reply = answer(split(), {stream_of(Left), stream_of(Right)}, gui);
    check(reply.enter == Clips({Left, Right}) && reply.leave == Clips{Old},
          "split, undo then redo before the answer: left and right enter, old leaves");

    // Split, undo, redo, all before the answers. The GUI at the end: left and
    // right. The three answers run in that order
    gui.holds = {Left, Right};
    reply = answer(split(), {stream_of(Left), stream_of(Right)}, gui);
    check(reply.enter == Clips({Left, Right}) && reply.leave == Clips{Old}, "split, undo, redo: the split's answer swaps");
    reply = answer(split().reversed(), {stream_of(Old)}, gui);
    check(reply.enter.isEmpty() && reply.leave.isEmpty(),
          "split, undo, redo: the undo's answer takes nothing out (the GUI holds left and right)");
    reply = answer(split(), {stream_of(Left), stream_of(Right)}, gui);
    check(reply.enter == Clips({Left, Right}) && reply.leave == Clips{Old}, "split, undo, redo: the redo's answer as the split's");

    // Undo of a split after its answer: a mutation with an add, so the swap
    // back is one answer
    gui.holds = {Old};
    reply = answer(split().reversed(), {stream_of(Old)}, gui);
    check(reply.enter == Clips{Old} && reply.leave == Clips({Left, Right}),
          "undo of a split: old enters, left and right leave, in one answer (no gap)");

    // Only a remove, if it came here (it does not: a pure removal leaves the
    // schedule in the caller's transaction): the GUI alone decides, the clip
    // leaves
    gui.holds = {};
    reply = answer(TClipMutation{{}, {{Track, {Old}}}}, {}, gui);
    check(reply.enter.isEmpty() && reply.leave == Clips{Old}, "a remove alone: the GUI let go, it leaves");

    // Moves to another track (TTrackMove::plan()): from Track to Other. What
    // is on the schedule side now: Added only
    {
        const QSet<TAudioClip*> scheduled{Added};
        const auto from = [](TAudioClip*) { return Track; };
        const auto toOther = [](TAudioClip* c) { return c == Old ? nullptr : Other; };
        const auto isScheduled = [&scheduled](TAudioClip* c) { return scheduled.contains(c); };
        using PerTrack = TClipsPerTrack;

        // A clip that plays moves on both sides in one plan, no io
        TTrackMove move = TTrackMove::plan({Added}, from, toOther, isScheduled);
        check(move.guiLeave == PerTrack{{Track, {Added}}} && move.guiJoin == PerTrack{{Other, {Added}}}
                  && move.scheduleLeave == PerTrack{{Track, {Added}}} && move.scheduleJoin == PerTrack{{Other, {Added}}},
              "move a clip that plays: it leaves the old track's schedule side and joins the new one in one plan");

        // A clip whose add's answer is pending: GUI side only; the answer then
        // finds it in the new track's GUI and lets it enter
        move = TTrackMove::plan({Left}, from, toOther, isScheduled);
        check(move.guiJoin == PerTrack{{Other, {Left}}} && move.scheduleLeave.isEmpty() && move.scheduleJoin.isEmpty(),
              "move a clip whose answer is pending: the GUI side only");
        gui.holds = {Left};     // the new track holds it now
        reply = answer(add({Left}), {stream_of(Left)}, gui);
        check(reply.enter == Clips{Left}, "its pending answer lets it enter, on the track that holds it then");

        // A take that records: on no schedule side; it moves on the GUI side
        // only, and joins the new track's schedule side at takeWritten
        move = TTrackMove::plan({Right}, from, toOther, isScheduled);
        check(move.guiJoin == PerTrack{{Other, {Right}}} && move.scheduleJoin.isEmpty(),
              "move a take that records: the GUI side only");

        // No target track: it stays
        move = TTrackMove::plan({Old}, from, toOther, isScheduled);
        check(move.guiLeave.isEmpty() && move.guiJoin.isEmpty() && move.scheduleLeave.isEmpty() && move.scheduleJoin.isEmpty(),
              "a clip without a target track stays");
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all clip mutation tests passed\n");
    return 0;
}
