# Step 9f: thread roles and cross-thread values

The plan of step 9f in `doc/work-orders/rebuild-phase-b-revised.md`. Remon approved the APIs on 2026-11-28, with the answers in §6.

## 1. The thread role (Q3), `src/support/TThreadRole.h`

```cpp
/// The role of a thread: which side of Traverso's threads it is.
enum class TThreadRole : std::uint8_t
{
    None,  ///< not set yet
    Gui,   ///< the GUI thread
    Io,    ///< io: its scheduler thread and every worker of its pool
    Rt,    ///< the audio thread, also in freewheel
};

/// Sets the calling thread's role. Each thread once, at its start.
void t_set_thread_role(TThreadRole role);

/// The calling thread's role; None until it is set. A thread_local load,
/// real-time safe.
TThreadRole t_thread_role() T_REALTIME_SAFE;

/// Debug only: the calling thread has role. Nothing in Release.
#define T_ASSERT_THREAD_ROLE(role) assert(t_thread_role() == (role))
```

**Who sets it.** These are existing code that gets a new caller, so the list is for Remon:
- **the GUI thread:** in `main()`, before the application is made;
- **io:** the scheduler thread at its start, and each worker of its pool at its start (`TIOScheduler`);
- **the audio thread:** it is the driver's thread (JACK and PipeWire make it), and that thread can change (JACK's freewheel takes over, `TAudioDevice.cpp:502`; a driver restart). So the audio thread sets its role at the start of every cycle (`TAudioDevice::run_cycle()`: one thread_local store a cycle, Remon 2026-11-28);
- **tests:** each test thread sets its role at its start.

## 2. The cross-thread value, `src/support/TCrossThreadValue.h`

```cpp
/// A value with one writer that other threads observe. The writer's role is
/// part of the type; publish(), my_value() and add() assert it in Debug.
template <class T, TThreadRole Writer>
class TCrossThreadValue
{
    static_assert(std::atomic<T>::is_always_lock_free, "observed without a lock, also by the audio thread");

public:
    constexpr explicit TCrossThreadValue(T initial = T()) noexcept;

    /// The writer: makes value visible to every observer, together with all
    /// the writer wrote before it (a release store).
    void publish(T value) T_REALTIME_SAFE;

    /// Any thread: the last published value, and all the writer wrote before
    /// it (an acquire load).
    T observe() const T_REALTIME_SAFE;

    /// The writer: its own last value (a relaxed load; only the writer may,
    /// asserted).
    T my_value() const T_REALTIME_SAFE;

    /// The writer: adds amount (a relaxed fetch_add), a counter. Observers see
    /// the sum, without order towards other data.
    T add(T amount) T_REALTIME_SAFE
        requires std::is_integral_v<T>;

private:
    std::atomic<T> m_value;
};
```

**No exchange,** as decided: an exchange is two threads taking over the same thing, which one writer excludes.

### The filled-in example (Remon's): the RAB's read segment

```cpp
TCrossThreadValue<segment_position_t, TThreadRole::RT> m_readSegment;

m_readSegment.publish(segment);  // the audio thread, in read(): io may free the slots left behind
m_readSegment.observe();         // io, in next_segment_to_fill()
m_readSegment.my_value();             // the audio thread, at the start of read()
```

**A gap this example shows, for the later conversion of the RAB (not this step):** today the RAB's read segment has two writers one after the other. The owner writes it in `start_at()` while nobody reads, and the audio thread writes it after the acknowledge (contract 5). With one writer role in the type, `start_at()` on io fails `publish()`'s assert. That is a question for when the RAB is converted: for example a handover method, or `start_at()` writing it under its precondition without the role assert.

### A domain example: the peak stream's written frames

```cpp
TCrossThreadValue<qint64, TThreadRole::IO> m_writtenFrames;   // TPeakStream.h:128

m_writtenFrames.publish(m_frames - m_blockFill);   // TPeakStream.cpp:240, write_records() on io's worker
qint64 written_frames() const { return m_writtenFrames.observe(); }   // TPeakStream.h:52, the GUI's waveform
```

## 3. TRealTimeValue and TRealTimeAtomic: another idea, so no overlap

`src/audioruntime/TRealTimeValue.h`:
- **What they are:** a value the GUI thread owns and changes in a real-time transaction. The audio thread sees it from the start of the cycle that applies the transaction, and the GUI keeps its own copy (`gui_value()`).
- **`TRealTimeAtomic`'s atomic** (`RtSide::value`) is written by the audio thread when it applies the change (`apply_in_audio_thread()`, a relaxed store, `:128`), and read by the audio thread (`rt_value()`, a relaxed load, `:114`). No other thread touches it, and the order comes from the transaction's queue.
- **So:** `TRealTime*` means "changed by the GUI, applied at a cycle". `TCrossThreadValue` means "one writer, observed at any moment". They are two ideas with two names. When the building blocks are converted, `TRealTimeAtomic`'s inner atomic can become a `TCrossThreadValue<T, TThreadRole::RT>` (`publish()` at the apply, `my_value()` in `rt_value()`).

## 4. The uses in core and waveform (step 3's list)

All 15 lines with an explicit memory order, on `phase-b/rab`. Uses without one (the default sequential order) are not counted here.

| file:line | what it is | who | meaning |
|---|---|---|---|
| `src/waveform/TPeakStream.cpp:240` | `m_writtenFrames.store(…, release)` | io's worker (`write_records()`) | **publish** |
| `src/waveform/TPeakStream.h:52` | `m_writtenFrames.load(acquire)` | the GUI | **observe** |
| `src/waveform/TPeakStream.cpp:318` | `m_published.store(true, release)` | `post_process()`: io's idle task, or the GUI for an import (`TBufferedAudioStreamWriter::finish_file()`) | **publish**, but the writer's role is not one thread (question 1) |
| `src/waveform/TPeakStream.h:65` | `m_published.load(acquire)` | the GUI | **observe** |
| `src/core/TAudioRecorder.cpp:77` | `m_captured.fetch_add(…, relaxed)` | the audio thread (`process()`) | **add** |
| `src/core/TAudioRecorder.cpp:106` | `m_captured.load(relaxed)` | the GUI (`captured_length()`) | a relaxed read by another thread: **fits none** (`observe()` would make it acquire) |
| `src/waveform/TPeakBuildTask.h:72` | `m_cancelled.store(true, relaxed)` | the GUI (`cancel()`) | a relaxed store across threads: **fits none** (`publish()` would make it release) |
| `src/waveform/TPeakBuildTask.cpp:142` | `m_cancelled.load(relaxed)` | io's worker (`step()`) | as above |
| `src/core/TBufferedAudioStreamWriter.cpp:309` | `m_isRecording.store(true, release)` | the GUI (`start_recording()`) | **fits none: two writers** (the GUI sets true, io's step sets false) |
| `src/core/TBufferedAudioStreamWriter.cpp:272` | `m_isRecording.store(false, relaxed)` | io's step | as above |
| `src/core/TBufferedAudioStreamWriter.cpp:187` | `m_isRecording.load(relaxed)` | the audio thread (an assert) | as above |
| `src/core/TBufferedAudioStreamWriter.cpp:248` | `m_isRecording.load(relaxed)` | io's step | as above |
| `src/core/TBufferedAudioStreamWriter.cpp:320` | `m_isRecording.load(acquire)` | the scheduler thread (the meter) | as above |
| `src/core/TSheet.cpp:933` | `m_runStartPending.store(true, relaxed)` | `start_transport_rolling()` | **an exchange pair** (below) |
| `src/core/TSheet.cpp:591` | `m_runStartPending.exchange(false, relaxed)` | the audio thread (`process()`) | **an exchange** (below) |

**The exchanges, brought to you separately:**
- **`TSheet.cpp:591`, `m_runStartPending`:**
  - `start_transport_rolling()` (`:933`, `T_REALTIME_SAFE`) sets a flag, and the audio thread's `process()` takes it once;
  - it is a one-shot event, not a value. Which thread runs `start_transport_rolling()` (the driver's transport callback, or the audio thread itself) I have not checked.
- **`TPeakCache.cpp:244`, `cache_state().evicting.exchange(true)`:** default order, so not in the 15. One eviction at a time among the threads that call `evict_later()`: a guard taken by whoever comes first.

## 5. Questions for Remon

1. **The relaxed uses across threads** (`m_captured`'s read, `m_cancelled`): convert to `observe()` and `publish()` (acquire and release: stronger, and on x86 free), or leave them as they are until you decide? `publish()` also needs one writer's role, and `m_published`'s writer is io or the GUI.
2. **The two that fit none:**
   - `m_isRecording` (two writers, the legacy writer, which goes in the switch);
   - `m_runStartPending` (an exchange).

   Leave both as they are? The legacy writer is on the step-11 checklist anyway.

## 6. Remon's answers (2026-11-28)

- **The places:** the audio thread at the start of every cycle; `main()` for the GUI; io's scheduler thread and each worker at their start; each test thread at its start.
- **1, yes:** the relaxed uses across threads become `observe()` and `publish()` (`m_captured`'s read, `m_cancelled`).
- **2, yes:** the ones that fit none stay, each listed with its reason:
  - the legacy writer's two writers (`m_isRecording`): on the step-11 legacy checklist;
  - the exchanges `m_runStartPending` (`TSheet.cpp:591`) and `TPeakCache.cpp:244`: to Remon as a finding.
- **`m_published` and `m_writtenFrames` (`TPeakStream`):** one writer per instance, but two kinds of thread.
  - **io for a recording's peaks:** io's step at the end of input (`TBufferedAudioStreamWriter.cpp:261` → `:110`), io's idle task (`TPeakBuildTask.cpp:157`).
  - **A legacy `QThread` with no role for an import or a merge:** `TAudioFileCopyConvert.cpp:140`, `TAudioFileMerger.cpp:128`. They also do disk access outside io.
  - So they fit none, until the copy and the merge go through io.
- **Findings list:** a role handover for `TCrossThreadValue`, when the RAB is converted (its read segment has two writers one after the other).
