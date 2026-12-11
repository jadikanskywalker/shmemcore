# shmemcore API: one card per function

Status: **draft for discussion; nothing here runs on a network yet.** This document is the contract for each function of `shmemc_operations_t` in [include/shmemcore.h](include/shmemcore.h). [DESIGN.md](DESIGN.md) explains the design and defines the numbered clauses (its section 6) that the cards cite. `shmemvv-core` will implement the tests listed here.

## How to read a card
Every card has the same parts, and omits a part that would be empty.

- **The caller must** lists what the caller guarantees. The caller is shmemlight, or a test. Breaking one is undefined behavior, and debug builds trap.
- **The transport must** lists what the function does and promises, in the order it matters.
- **Returns** lists the results of a control function. Data calls, fences, flushes and `progress` return no error.
- **If absent** gives the default for an optional function.
- **Tests** lists what `shmemvv-core` checks. Only forbidden outcomes fail a test; allowed behavior is not checked.

## The functions
| Function | Required | What it does |
|---|---|---|
| [`open`](#open) | always | open the device; make the interface |
| [`peer_address`](#peer_address) | optional: present means per-peer addresses | make the address this PE gives one peer |
| [`peer_connect`](#peer_connect) | always | record how to reach a peer |
| [`memory_register`](#memory_register) | when `memory_support` is not `NONE` | register or allocate memory; return its handle and key |
| [`key_prepare`](#key_prepare) | optional | make a peer's key usable |
| [`put_nbi`](#put_nbi) | always | start a put |
| [`get_nbi`](#get_nbi) | always | start a get |
| [`atomic_nbi`](#atomic_nbi) | when `atomic_ops_32` or `atomic_ops_64` is not `NONE` | start an atomic |
| [`flush_global`](#flush_global), [`flush_peer`](#flush_peer) | at least one | complete earlier operations |
| [`fence_global`](#fence_global), [`fence_peer`](#fence_peer) | optional | order earlier operations before later ones |
| [`progress`](#progress) | optional: present means caller-driven progress | do pending work |
| [`load`](#load) | optional | read a word this transport's atomics may write, coherently with them |
| [`key_release`](#key_release) | optional | undo `key_prepare` |
| [`memory_release`](#memory_release) | optional | undo `memory_register` |
| [`close`](#close) | optional | release everything the interface holds |

## Lifecycle
```
open
  -> peer_address for every peer              (only when the transport has peer_address)
  -> peer_connect for every peer (including this PE if the transport lists atomics)
  -> memory_register for each region; key_prepare for each key received
  -> barrier
  -> work (put_nbi, get_nbi, atomic_nbi, fence_*, flush_*, progress)
  -> flush, then barrier
  -> key_release, memory_release, close
```

## Rules for every function
- **Order of calls.** Nothing is called before `open` returns OK or after `close`. A call that names a peer needs that peer connected. A call that passes a key needs a valid key: made by the target's `memory_register` (or the default key when there is none), accepted by `key_prepare` if the transport has one, and not released.
- **Buffers.** An address parameter points to `address_bytes` bytes and a key parameter to `key_bytes` bytes (a `shmemc_default_key_t` when there is no `memory_register`), 8-byte aligned. Local buffers follow the local-buffer rule (DESIGN.md 5.6).
- **Local only.** A function marked local only exchanges nothing with other PEs and waits for none.
- **Threads.** Calls on one interface are serialized (clause 10): one at a time, from any thread, each ordered after the one before. A transport must not depend on which thread calls. Calls on different interfaces may overlap.
- **No error returns on the hot path.** Data calls, fences, flushes and `progress` never ask the caller to retry. A transport with a fixed queue declares `max_outstanding_operations`, and shmemlight flushes before exceeding it, so the transport never waits for room. A transport that declares no limit (zero) and still runs out makes progress internally until it has room. An unrecoverable error goes to `on_fatal_error`, a function passed to `open`. It ends the job (as `shmem_global_exit` does), so a transport needs no recovery path after calling it.
- **Control functions** return a result. On any error they have left nothing for the caller to undo.

# Setup

### `open`
*Required.* Open the device or socket and make the interface.
```c
shmemc_result_t open(const shmemc_open_options_t *options, shmemc_interface_t *interface_out,
                     shmemc_address_t *my_address);
```
**The transport must**
- Open the device, driver or socket, and make the interface, valid until `close`. Local only.
- Without `peer_address`, write into `my_address` the address every peer uses to reach this PE. With it, ignore `my_address`: the addresses come from `peer_address`.
- Allow `open` to be called again in the same process with a different `my_peer`, each call making an independent interface. A transport that cannot returns `ERR_NO_RESOURCES`.

**Returns**
- `ERR_UNSUPPORTED`: the device or network is not on this node. shmemlight drops the transport.
- `ERR_NO_RESOURCES`.
- `ERR_INVALID`: bad options.

After an error the outputs are unspecified.

**Tests**
- Returns an address of `address_bytes` bytes.
- Two PEs open independently in one process.
- After a failed open nothing is left behind: opening again succeeds.
- `open` sends nothing and does not wait for a peer.

### `peer_address`
*Optional; its presence means addresses are per peer (connected transports).* Make the address this PE gives to one peer, so that peer can reach it.
```c
shmemc_result_t peer_address(shmemc_interface_t, shmemc_peer_t peer, shmemc_address_t *address_out);
```
**The caller must**
- Call it once per peer, for this PE's own number only if the transport lists atomics.
- Deliver the address to `peer`, which passes it to its own `peer_connect`.

**The transport must**
- Make whatever local state the peer needs (a queue pair reserved for `peer`, say). Local only.
- Write an address that is self-contained (it includes any device-level part) and made from the peer's number alone.

**Returns**
- `ERR_NO_RESOURCES`: out of per-peer resources. Nothing is kept for that peer.

**Tests**
- Two interfaces: A makes an address for B and B makes one for A, each `peer_connect`s with the other's, and a put and a flush succeed.
- No step needs the other side's interface address first.
- Running out of per-peer resources returns `ERR_NO_RESOURCES`.

### `peer_connect`
*Required.* Record how to reach a peer.
```c
shmemc_result_t peer_connect(shmemc_interface_t, shmemc_peer_t peer, const shmemc_address_t *address);
```
**The caller must**
- Pass the address that peer made for this PE: its address from `open`, or, on a transport with `peer_address`, that function's result for this PE.
- Call it once per peer, for this PE's own number (with this PE's own address) only if the transport lists atomics.
- Issue no operation to the peer before shmemlight's barrier.

**The transport must**
- Record what it needs to reach the peer, including local connection state such as moving a queue pair to ready. Local only.

**Returns**
- `ERR_UNREACHABLE`: this transport cannot reach that peer. The interface stays usable and the peer stays unconnected.

**Tests**
- Every peer connects.
- An unreachable peer returns `ERR_UNREACHABLE` and the others still work.
- `peer_connect` puts nothing on the network.
- A transport that lists atomics connects to its own PE.

### `memory_register`
*Required when `memory_support` is not `NONE`.* Register memory the caller has, or allocate memory, and return its handle and key.
```c
shmemc_result_t memory_register(shmemc_interface_t, uint32_t region, size_t bytes, void **address,
                                shmemc_memory_t *memory_out, shmemc_key_t *key_out);
```
**The caller must**
- Pass as `region` its number for this region: the same at every PE for the same symmetric region, and never the number of another live region on this interface.
- Pass `bytes >= 1`.
- To register, pass `*address` pointing to valid CPU memory, aligned to `memory_alignment`, that overlaps no live registration on this interface.
- To allocate, pass `*address` NULL. This needs `CAN_ALLOCATE`; with both abilities, NULL means allocate.

**The transport must**
- Make the memory usable as a local buffer (the handle) and as a remote target (the key). Local only, though pinning pages may take time.
- Describe exactly `bytes` bytes in the key, with offset 0 at `*address`.
- Build the key from `region` and from what is the same at every PE (a job key, a protection domain chosen at `open`) where the network lets the caller choose keys and address by offset. Such a key is the same bytes at every PE, and shmemlight then keeps one copy for all peers (DESIGN.md 5.2). A network that assigns keys itself ignores `region`.
- When allocating, return the memory in `*address` with unspecified contents (not zeroed).
- Return a non-NULL `*memory_out` and fill `key_out`. All three stay valid until `memory_release` or `close` (clause 14).
- Accept any number of calls, each region independent.

**Returns**
- `ERR_NO_RESOURCES`: registration or pinned-memory limit. Freeing a region may let a retry succeed.
- `ERR_UNSUPPORTED`: this transport cannot take that memory.
- `ERR_INVALID`: a condition above that can be checked.

Nothing is registered after an error.

**Tests**
- A registered buffer works as a put source, a get destination and, through its key, a remote target.
- Allocation returns an aligned address and a key that works.
- Two regions are independent.
- `key_out` holds exactly `key_bytes` meaningful bytes; the rest of a larger buffer is untouched.
- Where the key is built from `region`, every PE returns the same bytes, and one stored copy works toward every peer.
- At the registration limit the call returns `ERR_NO_RESOURCES`; after a release it succeeds.

### `key_prepare`
*Optional.* Make a peer's key usable: attach a segment, open a handle, load the board's table.
```c
shmemc_result_t key_prepare(shmemc_interface_t, shmemc_peer_t peer, shmemc_key_t *key);
```
**The caller must**
- Call it once per (peer, key), with the key received from that peer, before any data call uses the key.
- Keep the key in storage that stays put for the key's life.

**The transport must**
- Do whatever remote access to that key needs. Local only.
- Read the key as given, or rewrite its bytes in place into a local form of at most the same size. Data calls then read the rewritten form.

**Returns**
- `ERR_UNREACHABLE` or `ERR_UNSUPPORTED`: the key is not accessible through this transport. shmemlight routes that peer elsewhere.
- `ERR_NO_RESOURCES`: the same, until the caller frees something.

After an error nothing is kept, and the key is not used with this transport.

**If absent**: the key is used exactly as received.

A transport with `key_prepare` has per-peer keys: shmemlight keeps a prepared copy per (peer, key), even when the bytes are the same at every PE. A transport that wants symmetric keys needs none.

**Tests**
- A prepared key then works for put, get and atomics.
- A key the transport cannot use returns an error and leaks nothing.
- The rewritten key keeps working when the caller passes the same storage to every data call.
- A loop of prepare and release does not run out of resources.

# Data movement

### `put_nbi`
*Required.* Start copying bytes from a local buffer to a peer's registered memory. It completes at a flush.
```c
void put_nbi(shmemc_interface_t, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
             const void *source, shmemc_memory_t source_memory, size_t bytes);
```
**The caller must**
- Pass `1 <= bytes <= max_transfer_bytes`, with `offset + bytes` inside the memory the key describes (clause 11).
- Pass a source that obeys the local-buffer rule (DESIGN.md 5.6): a handle covering the whole source; or a NULL handle and at most `max_inline_bytes`; or a NULL handle and any size with `LOCAL_ANY`; or `memory_support` `NONE`.
- Never name this PE as `peer`. shmemlight copies those.
- Not exceed `max_outstanding_operations` operations outstanding on the interface (when it is not zero); every put, get and atomic counts until a flush covering it is complete.
- Not write the source until a flush covering `peer` is complete. A source of at most `max_inline_bytes` passed with a NULL handle on a registering transport is the exception: it was read during the call and is reusable at once.

**The transport must**
- Return without waiting.
- Make the bytes deliverable to (key, `offset`) on `peer`, complete remotely at a flush covering `peer` (clause 4): visible then to the target CPU's ordinary loads. A put has no `load` escape; the application reads delivered data with plain loads.
- Make earlier caller accesses visible to the read of the source (clause 12).
- Read a NULL-handle source of at most `max_inline_bytes` during the call, when `memory_support` is not `NONE`.
- Order delivery against other operations to the same peer only as the description's `order` promises, plus any fence (clauses 2, 3). Order means visibility in target memory, not completion order.
- Not tear an aligned put of 1, 2, 4 or 8 bytes against an atomic load of that width at the target (clause 6).
- Not treat a put as a release: it does not synchronize (clause 13).

**Tests**
- Message-passing litmus (data, flag) with the allowed outcomes enumerated; then the same with a fence and with a flush, global and peer-scoped.
- Data is complete at the target after a flush.
- Sizes 1, 2, 4, 8, an odd size and `max_transfer_bytes`; the last byte of the region.
- A NULL-handle source of at most `max_inline_bytes` overwritten right after the call still arrives intact.
- With `LOCAL_ANY`: a put from a stack buffer and a get into a `malloc` buffer, both unregistered, work.
- With `max_outstanding_operations` set: exactly that many operations in flight, then a flush, never stall inside a data call.
- After a flush completes, a chaos transport that replays or delays duplicates of covered operations is detected: a later local write to the target is never overwritten.
- A registered source overwritten after the flush completes is not corrupted.
- An aligned whole-value put is never seen torn.

### `get_nbi`
*Required.* Start copying bytes from a peer's registered memory into a local buffer. It completes at a flush.
```c
void get_nbi(shmemc_interface_t, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
             void *destination, shmemc_memory_t destination_memory, size_t bytes);
```
**The caller must**
- Meet the `bytes`, `offset` and `peer` requirements of `put_nbi`.
- Pass a writable destination that has a memory handle on a transport that registers, unless it lists `LOCAL_ANY`: a get has no inline form.
- Neither read nor write the destination until a flush covering `peer` is complete.

**The transport must**
- Return without waiting.
- Have written exactly `bytes` bytes to the destination, and nothing past them, once a flush covering `peer` is complete.
- Make earlier caller accesses visible (clause 12).
- Not let a fence order get results (clause 3). A get does not see an earlier put by this PE to the same location until a flush covering `peer` has completed between them (clause 2).

**Tests**
- Put, flush, get returns the data.
- A chaos transport that completes gets late shows the destination untouched until the flush.
- Sizes as for `put_nbi`.
- Several gets in flight are all complete after one flush.

### `atomic_nbi`
*Required when `atomic_ops_32` or `atomic_ops_64` is not `NONE`.* Start an atomic read-modify-write on a peer's memory. It completes at a flush.
```c
void atomic_nbi(shmemc_interface_t, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
                shmemc_atomic_op_t op, uint32_t width_bytes, uint64_t operand, uint64_t compare,
                void *result, shmemc_memory_t result_memory);
```
**The caller must**
- Pass `width_bytes` 4 or 8 and an `op` in that width's set. shmemlight derives other operations of a width from listed ones of the same width (a compare-and-swap loop; fetch as add 0), never from a wider one. A width that cannot offer every operation that way is, by the user's choice (`SHMEMLIGHT_ATOMICS`), either partial (the rest are unavailable) or gated: shmemlight does all its atomics as lock, get, compute, put of exactly that width, flush, release, using a listed atomic for the lock (DESIGN.md 5.5). The transport sees only puts, gets and lock atomics.
- Pass a target (`base + offset`) that is naturally aligned to `width_bytes` and inside the key's memory.
- Pass a non-NULL `result` for `FETCH`. Any other operation may pass NULL.
- Pass a `result` that is writable for `width_bytes` and obeys the local-buffer rule (on a transport that registers it has a handle, unless the transport lists `LOCAL_ANY`), and not read it until a flush covering `peer` is complete.

**The transport must**
- Do the operation of `shmemc_atomic_op_t` as one indivisible read-modify-write on the target, touching exactly `width_bytes` bytes: a native or masked atomic of that width, never a wider compare-and-swap on the containing word. `operand` and `compare` hold the value in their low `width_bytes * 8` bits, as an unsigned integer in host byte order, and the rest is ignored. Arithmetic wraps.
- Write the old value of the target to a non-NULL `result`, for every operation. A listed operation therefore supports both its fetching and non-fetching forms; a network with only one form does not list it.
- Accept `peer` being this PE itself. Such an atomic goes through the transport like any other, so it stays atomic against remote atomics.
- Be atomic against every other atomic of the same width on the location through this transport, and not tear against aligned atomic loads at the target (clause 7).
- Make the result at the target visible to the target CPU's aligned atomic loads once a flush covering it is complete, or provide `load` (clause 15).
- Order the atomic after every caller memory access that happens before the call (clause 13).
- Order it against other operations to the same peer only by a fence or the description's `order` (clauses 2, 3).
- Return without waiting. The write at the target is remotely complete, and `result` is written, once a flush covering `peer` is complete.

**Tests**
- Each listed operation and width against a sequential model, with and without a result.
- `COMPARE_SWAP` succeeds and fails as specified.
- Many PEs each adding 1 a large number of times give the exact sum.
- A lock from each listed lock-capable operation (compare-and-swap, swap, fetch-add) gives mutual exclusion.
- The result is not read before the flush.
- An aligned atomic load at the target never sees a torn value.
- A local store before an atomic set is visible to a peer that sees the set (clause 13).

# Ordering and completion

### `flush_global`
*Required unless `flush_peer` is present.* Complete every earlier operation, to every peer.
```c
shmemc_flush_status_t flush_global(shmemc_interface_t, shmemc_callback_t callback, void *callback_argument);
```
It returns one of three statuses:

| Status | Meaning | The caller then |
|---|---|---|
| `DONE` | every covered operation is complete; the callback is not used | goes on |
| `WILL_CALL_BACK` | not complete yet; the transport calls `callback(callback_argument)` exactly once after completion. Only with a non-NULL callback | waits for the callback, calling `progress` meanwhile if the transport needs it |
| `CALL_AGAIN` | not complete yet; the callback is not kept | calls flush again, and repeats |

**The caller must**
- Pass a callback (or NULL) that only sets a flag and never calls into the transport. It may run on any thread, even before flush returns, and inside `progress` on a transport that has it.
- Keep a non-NULL callback callable until it has run.

**The transport must**
- Cover every operation issued on this interface, to every peer, before the call. A later call covers at least what an earlier one did.
- Make progress on every call, and return `DONE` when nothing is outstanding.
- Once `DONE` is returned or the callback has run: have every covered operation remotely complete, every get and atomic result written (clauses 4, 5), and the call have been a full ordering point for the caller's own memory accesses.
- From then on, have no covered operation take any further effect at the target or on its local buffers: no late duplicate, retransmission or replay (clause 4). A network that retransmits must discard stale copies before it reports completion.
- Run the callback exactly once, after that completion, so a flag the callback sets synchronizes with the completed data.
- Allow several callbacks outstanding at once. A transport that cannot track one returns `CALL_AGAIN`.

**If absent**: derived from `flush_peer` over the active peers (DESIGN.md 5.4).

**Tests**
- `DONE` with nothing outstanding.
- After `DONE`, every earlier put is visible at the target and every get is filled.
- Repeated `CALL_AGAIN` ends in `DONE`, never in a callback.
- `WILL_CALL_BACK` runs the callback exactly once and never before completion (checked by reading the data inside the callback), from another thread and from inside `progress`.
- A second flush while a callback is pending.
- A transport that always blocks and returns `DONE` passes every test.

### `flush_peer`
*Required unless `flush_global` is present.* Complete every earlier operation to one peer.
```c
shmemc_flush_status_t flush_peer(shmemc_interface_t, shmemc_peer_t peer, shmemc_callback_t callback,
                                 void *callback_argument);
```
**The caller must** meet the requirements of `flush_global`.

**The transport must**
- Do what `flush_global` does, covering only operations issued on this interface to `peer`. Operations to other peers may still be in flight when it returns `DONE`.
- Limit the ordering point for the caller's own accesses to later operations and result reads involving `peer` (clause 4).

**If absent**: `flush_global`.

**Tests**
- Those of `flush_global`.
- A chaos transport holds back operations to peer B while flushing peer A: A's flush completes with A's data at the target, and B's data may be absent.
- Flushing a peer with nothing outstanding returns `DONE`.

### `fence_global`
*Optional.* Order every earlier put and atomic before every later one, to every peer, without completing anything.
```c
void fence_global(shmemc_interface_t);
```
**The transport must**
- For every peer, deliver every put and atomic issued on this interface before the call before any put or atomic issued on it after the call (clause 3).
- Order the caller's earlier memory accesses before every operation issued after the fence.
- Not order get results, and complete nothing.
- Return without waiting. A native fence only emits an ordering.

**If absent**: derived from the description's `order`, then from `flush_peer` or `flush_global` (DESIGN.md 5.4).

**Tests**
- Message-passing litmus on a transport with `order` `NONE`: put data, fence, put or set the flag. A target that sees the flag always sees the data.
- The same with several peers, fencing once.
- An operation issued before the fence is never seen after one issued after it.

### `fence_peer`
*Optional.* Order every earlier put and atomic before every later one, to one peer.
```c
void fence_peer(shmemc_interface_t, shmemc_peer_t peer);
```
**The transport must**
- Do what `fence_global` does for operations issued on this interface to `peer` only. Operations to other peers may still be reordered across it.

**If absent**: derived as for `fence_global`, for one peer.

**Tests**
- Those of `fence_global`, for one peer. The forbidden outcome is checked only for the fenced peer.

### `progress`
*Optional; its presence means operations advance only inside calls, and shmemlight calls it regularly.* Do pending work.
```c
void progress(shmemc_interface_t);
```
**The caller must**
- Call it regularly on every PE, including inside every wait (clause 8).

**The transport must**
- Advance this PE's operations, serve requests that arrived from other PEs, and run the flush callbacks that are due.
- Do a bounded amount of work and return. It never waits for the network, and is harmless when nothing is pending.

**Tests**
- With a caller-progress chaos transport, a get completes only while both PEs call `progress`, and a flush returns `CALL_AGAIN` until they do.
- Callbacks run inside `progress`.
- A PE that never calls `progress` is the only PE that stalls.
- Calling it with nothing pending returns promptly.

### `load`
*Optional.* Read a word of this PE's own memory that this transport's atomics may write, coherently with them. For a transport whose atomic results are not visible to the CPU's aligned atomic loads: an atomic unit that caches values in the device, or an atomic path the CPU does not snoop.
```c
uint64_t load(shmemc_interface_t, shmemc_memory_t memory, const void *address, uint32_t width_bytes);
```
**The caller must**
- Pass an `address` in this PE's own memory, naturally aligned to `width_bytes`, which is 1, 2, 4 or 8, with the handle of the registered region that contains it (NULL when `memory_support` is `NONE`).
- Use it for every read shmemlight makes of a word on a heap whose atomics go through this transport (duty 3): `wait_until`, `test`, and the wait loop of a lock. shmemlight never reads such a word with a CPU load.

**The transport must**
- Return the word's current value, zero-extended: every completed write to it, by this transport's atomics, by puts through any transport, or by the CPU, as the target's memory holds it once the transport's own cached state is taken into account. Local only: never wait for the network.
- Act as an acquire (clause 15): once it returns a value written by an operation, the caller's later memory accesses observe every write that was ordered before that operation by a fence, a flush or the description's `order`.
- Not tear the value.

**If absent**: shmemlight reads with an aligned CPU atomic load with acquire ordering (`shmemc_load` in `include/shmemcore_derive.h`), which clauses 4 and 7 make correct.

**Tests**
- A word set by a remote atomic is seen by `load` after the issuer's flush completes, and a `wait_until` on it wakes.
- Message-passing litmus: put data, fence, atomic set of a flag; a target that sees the flag through `load` sees the data with plain loads.
- Each width returns the value a plain store left, zero-extended.
- `load` returns promptly with nothing pending and does not depend on `progress` being called.

# Teardown

### `key_release`
*Optional.* Undo `key_prepare`: detach, close the handle.
```c
void key_release(shmemc_interface_t, shmemc_peer_t peer, shmemc_key_t *key);
```
**The caller must**
- Call it only for a key that `key_prepare` accepted, and only when no outstanding operation uses it.

**The transport must**
- Undo what `key_prepare` did. The key is invalid afterwards.

**If absent**: nothing to release; `close` releases everything.

**Tests**
- Those of `key_prepare`.

### `memory_release`
*Optional.* Undo one `memory_register`.
```c
void memory_release(shmemc_interface_t, shmemc_memory_t memory);
```
**The caller must**
- Pass a handle from `memory_register` that is not yet released.
- Have no operation outstanding that uses the memory as a local buffer, and no peer targeting its key (shmemlight flushed and synchronized).

**The transport must**
- Undo the registration. Memory that `memory_register` allocated is freed; memory the caller registered stays the caller's.
- Leave the handle and the key invalid.

**If absent**: nothing to release; the registration lives until `close`.

**Tests**
- Register, release, register again repeatedly without running out of resources.
- Releasing one region leaves another working.

### `close`
*Optional.* Release everything the interface holds.
```c
void close(shmemc_interface_t);
```
**The caller must**
- Have no operation outstanding on the interface (a flush completed), and no peer targeting this PE again (shmemlight's final barrier). `close` does not flush.

**The transport must**
- Release the interface, every registration still held, every prepared key and all per-peer state, whether or not `memory_release` and `key_release` were called. After it, nothing from this interface is used.

**If absent**: nothing to release; the operating system reclaims it at process exit.

**Tests**
- Open, use, close, then open again in the same process.
- Close with registrations still held releases them: a loop of open, register, close does not run out.

# Choices made while writing these cards
Each was a gap in DESIGN.md and the header. They are decisions for review, not facts from earlier discussion.
1. `open` may be called more than once in a process, with different `my_peer`, so the conformance tests can run PEs as threads. A transport that cannot says `ERR_NO_RESOURCES`.
2. Puts and gets never target the issuing PE (shmemlight copies those). A transport that lists atomics accepts atomics aimed at its own PE; only such a transport gets `peer_connect` and `peer_address` for its own number.
3. `peer_connect` and `peer_address` are each called once per peer; `peer_connect` consumes what the other side made.
4. Data calls require `bytes >= 1`; shmemlight handles zero-length operations.
5. `memory_register`: the start of registered memory is aligned to `memory_alignment`; registrations on one interface do not overlap; allocated memory is not zeroed.
6. A listed atomic operation supports both its fetching and non-fetching forms, and the old value comes back whenever `result` is non-NULL; `FETCH` requires a result; `operand` and `compare` use their low `width_bytes * 8` bits.
7. A get does not see an earlier put by the same PE until a flush has completed between them.
8. `key_release` is called only for keys that `key_prepare` accepted; `key_prepare` may be given a `shmemc_default_key_t` when there is no `memory_register`.
9. `close` requires no outstanding operations; it does not flush.
10. A flush callback's invocation happens after the completion it reports, so a flag set by the callback and read by shmemlight synchronizes with the completed data.
11. `LOCAL_ANY` lets a registering transport take any CPU address as a local buffer with a NULL handle. Such a buffer stays in use until the flush; only a put source of at most `max_inline_bytes` is read during the call.
12. `order` means visibility in target memory, the promise a fence makes; in-order completion with out-of-order placement is `NONE`.
13. A completed flush is final: no operation it covers has any later effect.
14. `max_outstanding_operations` (zero = no limit) counts puts, gets and atomics on an interface until a flush covering them completes; shmemlight flushes before exceeding it.
15. A 32-bit atomic is never done as a 64-bit compare-and-swap on the containing word: it is not atomic against plain stores to the neighbouring bytes. `atomic_ops_32` lists only native or masked operations.
16. "Visible at the target" means visible to the target CPU's loads. Puts have no exception. An atomic result may instead be visible through the transport's optional `load`, which shmemlight then uses for every read of a word on a heap whose atomics go through that transport; it is an acquire. Chosen over a description flag, whose zero would have changed every existing transport and whose fallback, polling through a fetch derived from compare-and-swap, writes the word.
17. The atomic floor is "a listed width includes compare-and-swap, swap or add", not compare-and-swap: a fetch-add-only network (Ultra Ethernet's AI Full profile) is a target. What a width cannot do natively or derive at the same width is gated: every atomic of that width, through a per-PE lock built from a listed atomic, with exact-width get and put. Correct and slow (four round trips or more, serialized per target); chosen over leaving 32-bit atomics absent, which failed the 1.4 `int` atomics on 64-bit-only networks. The transport only declares what is native; the user chooses at job start between `complete` (default: everything works, gated where needed) and `native` (full speed, missing operations a named fatal), so neither speed nor completeness is decided for them, and the bench measures both.
18. Symmetric keys are a rule, not an option. `memory_register` is told the region's number, the same at every PE; a transport that builds its key from it gets the same bytes everywhere, and shmemlight, finding that with one check, stores one key per region instead of one per peer. Chosen over a description field (a key scope), which would be a second thing to get right and could be declared wrongly: equality is checked, so it cannot be. Offset addressing (key + offset) was already the contract, which is what makes such keys possible.
19. Behaviour is declared by which optional functions exist, values and promises (`order`, `memory_support`, the atomic sets) by description fields; no field restates whether a function exists. A transport has per-peer addresses if it has `peer_address`, and needs caller-driven progress if it has `progress`. Chosen over the `address_scope` and `progress` enums, each of which only restated whether a function was present and could disagree with the table. ABI version 2.
