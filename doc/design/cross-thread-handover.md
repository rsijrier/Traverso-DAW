# Step 9g: the RAB without hand-written atomics (plan, for Remon's OK)

**What this plan is for:** how `TRandomAccessBuffer` and `TSegmentSlots` show, in their code, who writes each shared value, who reads it, and what a read or a write guarantees. Nothing is built yet.

**Where it comes from:**
- step 9g in `doc/work-orders/rebuild-phase-b-revised.md`;
- Remon's choice of 2026-11-29: (a) the writer's role per instance, and (b) a handover of the right to write;
- the RAB's ownership rules in its header (`src/rtmemory/TRandomAccessBuffer.h:27-60`);
- `TCrossThreadValue` (`src/support/TCrossThreadValue.h`, step 9f).

**Names marked *proposal*** are the agent's, chosen by intent. They wait for Remon's OK.

## 1. Why `TCrossThreadValue` does not fit as it is

`TCrossThreadValue<T, Writer>` fixes one writer role in the type. The RAB breaks that in two ways:

1. **The roles differ per buffer.** For playback io fills and the audio thread reads. For record the audio thread fills and io reads.
2. **The right to write moves.** The owner (io) writes everything in `start_at()`, while neither role acts. After the handover, the filler writes its fields and the reader writes the read segment.
   - The right comes back to the owner at the next `start_at()`: for playback after the stream's next assignment, which tells the reader to stop.
   - So it moves several times, owner → holder → owner, and not once.

## 2. The fields

| field | its writers (one at a time) | its readers | the accesses now |
|---|---|---|---|
| `m_readSegment` | the owner (`start_at()`); then the reader (`raise_read_segment()`) | the filler | the owner: a relaxed store; the reader: a relaxed load of its own, then a release store; the filler: an acquire load |
| `m_fillProgress` | the owner; then the filler (`raise_progress()`) | the reader | the owner: relaxed; the filler: its own relaxed load, a release store; the reader: an acquire load |
| `m_endFrame` | the owner; then the filler once (`end_at()`) | the reader; the filler (`end_segment()`) | the owner: relaxed; the filler in `end_at()`: relaxed with a fill going on (published by the segment's number after it), release with none; the reader: relaxed after an acquire of the progress or of a segment's number, and acquire in `end_frame()` |
| `m_startSegment` | the owner only | the reader (`lowest_readable_segment()`) | relaxed both; ordered by the handover |
| the slots' segment numbers (`m_slotSegment[]`) | the owner (`empty_all()`, making); then the filler (`begin_fill()`, `end_fill()`) | the reader | the owner: relaxed; the filler: its own relaxed load, release stores; the reader: acquire (`holds()`), relaxed in `segment_in_slot_of()` (the filler's own) |
| the slots' valid frames (`m_slotValid[]`) | the owner (making); then the filler (`end_fill()`, before the segment's number) | the reader | the filler: relaxed, published by the segment's number after it; the reader: relaxed after the acquire of that number |
| `m_filling` | the filler only | the filler its own (its asserts; `skip_to()` and the stop through `filling()`); the owner (`empty_all()`'s assert) | the filler: an exchange, relaxed loads and stores; the owner: relaxed |

## 3. The proposal

### 3.1 The right to write: `TCrossThreadWriteRight<Group>` (*proposal*)

One per role of a buffer: the RAB has two, one for the filler and one for the reader. The owner holds both between the roles' turns.

- **`Group`** is a tag type per right (`TRabFillerSide`, `TRabReaderSide`, *proposal*). It lets the compiler check that a value and its partner (3.6) belong to the same right.
- **Made with** the owner's role and the holder's role (`TCrossThreadWriteRight(TThreadRole owner, TThreadRole holder)`). The owner holds it at the start.
- **`hand_over()`:** the owner gives the right to the holder. It orders nothing by itself: the caller's own release (the stream's acknowledge, the writer's start) publishes what the owner wrote.
- **`take_back()`:** the owner takes the right back. @pre the holder no longer writes, and its last writes are ordered before this call by the caller's route (for playback, the reader's new assignment count, observed by io).
- **`assert_writer()`:** in Debug, asserts that the calling thread has the role of whoever holds the right now. In Release, nothing.
- **What it costs:**
  - Release: nothing. The class is empty, and no value holds a pointer to it.
  - Debug: two roles and who holds it now, a few bytes per buffer.
- **The Debug check of its use:** `hand_over()` and `take_back()` assert the owner's role. A `take_back()` while the holder still writes is a race that TSan reports, because the Debug field is plain memory.

### 3.2 The values: `TCrossThreadHeldValue<T, Group>` (*proposal*)

A value whose writer is whoever holds its write right now.

- **The verbs of `TCrossThreadValue`,** which assert through the right:
  - `publish(T)` (release), `own()` (relaxed, the writer's own), `add(T)` (relaxed fetch_add, the writer's);
  - `observe()` (acquire, any thread).
- **Made with** a reference to its write right, kept in Debug only. In Release it is exactly `std::atomic<T>` (a `static_assert` under `NDEBUG`).
- **(a) on its own** is the same type with a right that is never handed over. `m_filling` and the filler's slot fields use it with the filler's right.
- **The partner verbs of 3.6** (`stage()`, `observe_via()`) exist on both types.

### 3.3 The RAB's roles at making

`make(pool, channels, segmentsAhead, segmentsBehind, roles)`, with `roles = {filler, reader}` (*proposal*, a change to rtmemory's public API).

- The owner is io, by rule: io makes every RAB (decision of 2026-11-28, Q4). The tests take the role io for the owner's calls, as 9f's tests do.
- `m_startSegment` has the owner as its only writer: a `TCrossThreadValue<segment_position_t, TThreadRole::Io>`. The reader's load becomes `observe()`: stronger than today's relaxed load, which the policy allows.

### 3.4 Which value has which right

| right | its values |
|---|---|
| the filler's | `m_fillProgress`, `m_endFrame`, the slots' segment numbers and valid frames, `m_filling` |
| the reader's | `m_readSegment` |
| the owner's only (a fixed `TCrossThreadValue`) | `m_startSegment` |

- **`start_at()`:** takes back both rights, empties and sets everything, then hands both over. That says in code what the header now says in words.
- **`TSegmentSlots`** gets the filler's right from the RAB, because the slots are the filler's storage.

### 3.5 `m_filling`

- **No exchange.** One filler per buffer, so `own()`, the assert `== NoSegment` and a store do what the exchange did.
- **The one-fill-at-a-time assert stays.** The role does not catch a second `begin_fill()` on the same thread.
- **The filler's reads** (`filling()`, `filling_segment()`, which `end_at()` uses to pick its branch: decision of 2026-11-29) are `own()`; **the owner's read** in `empty_all()`'s assert is an `observe()`.
- **`m_filling` stays in Release:** `end_at()` picks its branch by it (Remon, 2026-11-29); the option to make it Debug-only lapsed.

### 3.6 The orderings, by Remon's readability rule of 2026-11-29

**The rule:** for every cross-thread value, a reader sees without translating from memory orders who writes it and what that side guarantees, and who reads it on the other thread and what that side guarantees.
- **At the declaration:** the fixed comment "Who writes / Guarantees / Who reads / Guarantees", and for a value that rides on another, "Rides on X: written before its publish(), read after its observe()". The RAB's two headers have it now, before the conversion (`TRandomAccessBuffer.h`, `TSegmentSlots.h`).
- **The verbs, everywhere:** `publish()`, `observe()`, `own()`, `add()`, and the partner verbs `stage(v, partner)` and `observe_via(partner)`, on `TCrossThreadValue` and on `TCrossThreadHeldValue`.
- **Never weaker than today without Fable's proof:** the RAB has no seq_cst access today.

**The RAB with these verbs:**
- **The owner's stores in `start_at()`** become `publish()`: stronger than today's relaxed stores, and the same x86 instruction. No value then rides on the handover itself.
- **`stage(v, partner)`** for a value written before its partner's `publish()`:
  - the valid frames before the segment's number (`TSegmentSlots.cpp:116-117`);
  - the end before the last segment's number (`end_at()` with a fill going on, `TRandomAccessBuffer.cpp:275`).
- **`observe_via(partner)`** for a value read after its partner's `observe()`:
  - the valid frames after the segment's number (`TSegmentSlots.h:98`);
  - the end after the progress or the segment's number (`TRandomAccessBuffer.cpp:105`, `:133`, and `end_segment()` in `has_frames()`).
  - `end_segment()` splits into the filler's own (`own()`) and the reader's (`observe_via()`).
- **The reader's load of `m_startSegment`** becomes `observe()`.
- **The compile-time check:** `observe_via(partner)` compiles only for a partner with the same writer role (`TCrossThreadValue`) or the same right (`TCrossThreadHeldValue`, a tag type per right). `stage(v, partner)` names its partner at the call too, with the same check (Remon, 2026-11-29).

### 3.7 The proof

- **Release assembly per converted function,** as in 9f. It must be identical on x86: every relaxed access with a partner is kept (3.6), and what becomes stronger (the owner's stores, the reader's load of `m_startSegment`) is the same x86 instruction.
- **The tests:**
  - the RAB's and the pool's tests, unchanged in what they check, with roles set in their threads;
  - new: the role asserts fire for a filler call on the reader's role, for a write by the owner after `hand_over()`, and for a `take_back()` from another role (a child process each, as in 9f);
  - a partner of another group does not compile (a compile-fail check, *proposal*: a small CMake `try_compile`);
  - TSan on the stress tests.
- **Fable reviews the diff** against the header's ownership rules: every proof must still hold, and every `stage()` and `observe_via()` with its comment.

## 4. Remon's answers (2026-11-29)

1. **Readability is the requirement** (replaces the two earlier answers). At every declaration the fixed comment "Who writes / Guarantees / Who reads / Guarantees" (and "Rides on X"), checked by Fable; the verbs `publish()`, `observe()`, `own()`, `add()`, `stage(v)` and `observe_via(partner)` everywhere, the partner checked at compile time; seq_cst stays until Fable shows no "store mine, then load theirs". The RAB's header with the comments goes to Remon before the conversion.
2. **A:** one right per group (`TCrossThreadWriteRight`, `TCrossThreadHeldValue<T>`).
