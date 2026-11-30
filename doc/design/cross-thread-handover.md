# Step 9g: the RAB without hand-written atomics (plan, for Remon's OK)

**What this plan is for:** how `TRandomAccessBuffer` and `TSegmentSlots` show, in their code, who writes each shared value, who reads it, and what a read or a write guarantees. Built in step 9g; the code and its declaration blocks are the reference now, this plan keeps the reasons.

**Where it comes from:**
- step 9g in `doc/work-orders/rebuild-phase-b-revised.md`;
- Remon's choice of 2026-11-29: (a) the writer's role per instance, and (b) a handover of the permit to write;
- the RAB's ownership rules in its header (`src/rtmemory/TRandomAccessBuffer.h:27-60`);
- `TCrossThreadValue` (`src/support/TCrossThreadValue.h`, step 9f).

**Names marked *proposal*** are the agent's, chosen by intent. They wait for Remon's OK.

## 1. Why `TCrossThreadValue` does not fit as it is

`TCrossThreadValue<T, Writer>` fixes one writer role in the type. The RAB breaks that in two ways:

1. **The roles differ per buffer.** For playback io fills and the audio thread reads. For record the audio thread fills and io reads.
2. **The permit to write moves.** The owner (io) writes everything in `start_at()`, while neither role acts. After the handover, the filler writes its fields and the reader writes the read segment.
   - The permit comes back to the owner at the next `start_at()`: for playback after the stream's next assignment, which tells the reader to stop. The writer's stop (`end_at()`) takes both back too: it keeps the filler's and hands the reader's over again at its end.
   - So it moves several times, owner → holder → owner, and not once.

## 2. The fields

| field | its writers (one at a time) | its readers | the accesses now |
|---|---|---|---|
| `m_readSegment` | the owner (`start_at()`); then the reader (`raise_read_segment()`) | the filler | the owner: a relaxed store; the reader: a relaxed load of its own, then a release store; the filler: an acquire load |
| `m_fillProgress` | the owner; then the filler (`raise_progress()`); the owner again in `end_at()` | the reader | the owner: relaxed; the filler: its own relaxed load, a release store; the reader: an acquire load |
| `m_endFrame` | the owner only: `start_at()`, and once `end_at()` (the writer's stop, variant B) | the reader; the filler (`end_segment()`) | the owner: `publish()`; the filler and the reader: `observe()`. No reader reads during `end_at()` and the filler acts no more after it: the stop's route orders both |
| `m_startSegment` | the owner only | the reader (`lowest_readable_segment()`) | relaxed both; ordered by the handover |
| the slots' segment numbers (`m_slotSegment[]`) | the owner (`empty_all()`, making); then the filler (`begin_fill()`, `end_fill()`) | the reader | the owner: relaxed; the filler: its own relaxed load, release stores; the reader: acquire (`holds()`), relaxed in `segment_in_slot_of()` (the filler's own) |
| the slots' valid frames (`m_slotValid[]`) | the owner (making); then the filler (`end_fill()`, before the segment's number) | the reader | the filler: relaxed, published by the segment's number after it; the reader: relaxed after the acquire of that number |
| `m_filling` | the filler; the owner in `end_at()` (the last fill's end) | the filler its own (its asserts; `skip_to()` and the stop through `filling()`); the owner (`empty_all()`'s assert) | the filler: an exchange, relaxed loads and stores; the owner: relaxed |

## 3. The proposal

### 3.1 The permit to write: `TCrossThreadWritePermit<Group>` (*proposal*)

One per role of a buffer: the RAB has two, one for the filler and one for the reader. The owner holds both between the roles' turns.

- **`Group`** is a tag type per permit (`TRABFillerWrites`, `TRABReaderWrites`, *proposal*). It lets the compiler check that a value and its publishing value (3.6) belong to the same permit.
- **Made with** the owner's role and the holder's role (`TCrossThreadWritePermit(TThreadRole owner, TThreadRole holder)`). The owner holds it at the start.
- **`hand_over()`:** the owner gives the permit to the holder. It orders nothing by itself: the caller's own release (the stream's acknowledge, the writer's start) publishes what the owner wrote.
- **`take_back()`:** the owner takes the permit back. @pre the holder no longer writes, and its last writes are ordered before this call by the caller's route (for playback, the reader's new assignment count, observed by io).
- **`assert_writer()`:** in Debug, asserts that the calling thread has the role of whoever holds the permit now. In Release, nothing.
- **What it costs:**
  - Release: nothing. The class is empty, and no value holds a pointer to it.
  - Debug: two roles and who holds it now, a few bytes per buffer.
- **The Debug check of its use:** `hand_over()` and `take_back()` assert the owner's role. A `take_back()` while the holder still writes is a race that TSan reports, because the Debug field is plain memory.

### 3.2 The values: `TCrossThreadHeldValue<T, Group>` (*proposal*)

A value whose writer is whoever holds its write permit now.

- **The verbs of `TCrossThreadValue`,** which assert through the permit:
  - `publish(T)` (release; it wakes nobody: whoever looks sees it), `my_value()` (relaxed, the writer's own), `add(T)` (relaxed fetch_add, the writer's);
  - `observe()` (acquire, any thread).
- **Made with** a reference to its write permit, kept in Debug only. In Release it is exactly `std::atomic<T>` (a `static_assert` under `NDEBUG`).
- **(a) on its own** is the same type with a permit that is never handed over. `m_filling` and the filler's slot fields use it with the filler's permit.
- **`store_before()` and `observe_after()` of 3.6** exist on both types.

### 3.3 The RAB's roles at making

`make(pool, channels, segmentsAhead, segmentsBehind, roles)`, with `roles = {filler, reader}` (*proposal*, a change to rtmemory's public API).

- The owner is io, by rule: io makes every RAB (decision of 2026-11-28, Q4). The tests take the role io for the owner's calls, as 9f's tests do.
- `m_startSegment` has the owner as its only writer: a `TCrossThreadValue<segment_position_t, TThreadRole::IO>`. The reader's load becomes `observe()`: stronger than today's relaxed load, which the policy allows.

### 3.4 Which value has which permit

| permit | its values |
|---|---|
| the filler's | `m_fillProgress`, the slots' segment numbers and valid frames, `m_filling` |
| the reader's | `m_readSegment` |
| the owner's only (a fixed `TCrossThreadValue`) | `m_startSegment`, `m_endFrame` |

- **`start_at()`:** takes back both permits, empties and sets everything, then hands both over. That says in code what the header now says in words.
- **`end_at()`, the writer's stop:** takes back the filler's permit and keeps it: the filler acts no more. It ends the fill going on, or raises the progress, as the owner.
- **`TSegmentSlots`** gets the filler's permit from the RAB, because the slots are the filler's storage.

### 3.5 `m_filling`

- **No exchange.** One filler per buffer, so `my_value()`, the assert `== NoSegment` and a store do what the exchange did.
- **The one-fill-at-a-time assert stays.** The role does not catch a second `begin_fill()` on the same thread.
- **The filler's reads** (`filling()`, `filling_segment()`) are `my_value()`; `end_at()` reads `filling_segment()` as the owner, after taking the filler's permit back. **The owner's read** in `empty_all()`'s assert is an `observe()`.
- **`m_filling` stays in Release:** `end_at()` picks its branch by it (Remon, 2026-11-29); the option to make it Debug-only lapsed.

### 3.6 The orderings, by Remon's readability rule of 2026-11-29

**The rule:** for every cross-thread value, a reader sees without translating from memory orders who writes it and what that side guarantees, and who reads it on the other thread and what that side guarantees.
- **At the declaration:** the fixed comment "Who writes / Guarantees / Who reads / Guarantees", and for a value carried by another one's publish(), "Stored before X's publish(), observed after X's observe()". The RAB's two headers have it now, before the conversion (`TRandomAccessBuffer.h`, `TSegmentSlots.h`).
- **The verbs, everywhere:** `publish()`, `observe()`, `my_value()`, `add()`, `store_before(publishingValue, v)` and `observe_after(publishingValue)`, on `TCrossThreadValue` and on `TCrossThreadHeldValue`. The names state the rule: stored before the publishing value's `publish()`, observed after its `observe()`. The publishing value is another variable, not a thread (Remon, 2026-11-29).
- **Never weaker than today without Fable's proof:** the RAB has no seq_cst access today.

**The RAB with these verbs:**
- **The owner's stores in `start_at()`** become `publish()`: stronger than today's relaxed stores, and the same x86 instruction. No value is then carried by the handover itself.
- **`store_before(publishingValue, v)`** for a value written before its publishing value's `publish()`:
  - the valid frames before the segment's number (`TSegmentSlots::end_fill()`).
- **`observe_after(publishingValue)`** for a value read after its publishing value's `observe()`:
  - the valid frames after the segment's number (`TSegmentSlots::valid_frames()`).
- **The end rides on nothing** since variant B: the owner sets it while no reader reads, so `read()`, `has_frames()` and `segments_filled_ahead()` observe it once.
- **The reader's load of `m_startSegment`** becomes `observe()`.
- **The compile-time check:** `observe_after(publishingValue)` compiles only for a publishing value with the same writer role (`TCrossThreadValue`) or the same permit (`TCrossThreadHeldValue`, a tag type per permit). `store_before(publishingValue, v)` names its publishing value at the call too, with the same check (Remon, 2026-11-29).

### 3.7 The proof

- **Release assembly per converted function,** as in 9f. It must be identical on x86: every relaxed access with a publishing value is kept (3.6), and what becomes stronger (the owner's stores, the reader's load of `m_startSegment`) is the same x86 instruction.
  - **The intended differences (Remon, 2026-11-29):**
    - `TSegmentSlots::begin_fill()`: the relaxed exchange of `m_filling` (an `xchg` on x86) becomes a load and a store (3.5, no exchange);
    - the constructors of `TSegmentSlots` and `TRandomAccessBuffer`: they take the permit and the roles, and the slot arrays get their first values at making;
    - `TRandomAccessBuffer::make()`: it passes the roles on.
  - Every other function of `TSegmentSlots.cpp`, `TRandomAccessBuffer.cpp` and `TLockedMemoryPool.cpp` is identical, also `end_fill()` and the destructor of `TSegmentSlots`.
- **The tests:**
  - the RAB's and the pool's tests, unchanged in what they check, with roles set in their threads;
  - new: the role asserts fire for a filler call on the reader's role, for a write by the owner after `hand_over()`, and for a `take_back()` from another role (a child process each, as in 9f);
  - a publishing value of another group or role does not compile (a ctest that builds `tests/support/compile_check_publishing_value.cpp` once per case);
  - TSan on the stress tests.
- **Fable reviews the diff** against the header's ownership rules: every proof must still hold, and every `store_before()` and `observe_after()` with its comment.

## 4. Remon's answers (2026-11-29)

1. **Readability is the requirement** (replaces the two earlier answers). At every declaration the fixed comment "Who writes / Guarantees / Who reads / Guarantees" (and "Rides on X"), checked by Fable; the verbs `publish()`, `observe()`, `my_value()`, `add()`, `store_before(publishingValue, v)` (the publishing value at the call: Remon's later remark) and `observe_after(publishingValue)` everywhere, the publishing value checked at compile time; seq_cst stays until Fable shows no "store mine, then load theirs". The RAB's header with the comments goes to Remon before the conversion.
2. **A:** one permit per group (`TCrossThreadWritePermit`, `TCrossThreadHeldValue<T>`).
