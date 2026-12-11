# shmemcore design (minimal)

Status: **draft for discussion; nothing here runs on a network yet.** The code-level contract is [include/shmemcore.h](include/shmemcore.h); this document defines what it means, and [API.md](API.md) has one contract card for each function.

Two compile-checked example transports: [examples/cma_transport.c](examples/cma_transport.c) (five functions, the smallest legal transport) and [examples/fpga_transport.c](examples/fpga_transport.c) (seven, with registration and atomics).

Everything beyond the minimal layer (GPU memory, execution lanes, OpenSHMEM 2.0 realms, and more) is in [EXTENSIONS.md](EXTENSIONS.md) and is deliberately absent here.

Sources and their limits: the project owner's scope notes; OpenSHMEM 1.6 text (1.4 is a subset for every routine used here; diff the routine list against the 1.4 PDF); and the formal API memory model, read from a local checkout of the specification repository (`origin/joalsop/formal_mcm`, commit 6c8f61d) plus a follow-on branch (`origin/joalsop/follow_on_prs`).

## 1. Scope

- **Number one priority: the smallest possible set of things a network implementer must write.** A transport answers a few questions (description values) and implements a few functions. Everything else has a specified default.
- **Use cases.** (A) 15 FPGAs on an isolated network, supporting and testing OpenSHMEM 1.4 operations as cheaply as possible. (B) A GPU cluster using drivers and custom CUDA code (its GPU-specific parts are extensions).
- **What a transport is, and is not.** A lean, shmem-specific replacement for what a UCT transport is used for. It moves bytes and atomics to and from memory at a peer. It does **not** bootstrap, discover peers, manage a symmetric heap, route between networks, stage buffers, or do collectives; the layer above, **shmemlight**, does those.
- **What is in the API and what is an extension.** The API holds whatever some common transport needs in order to work at all, even as an optional function (per-peer addresses: InfiniBand RC cannot connect without them). Extensions hold what only improves performance or reach; no transport needs one to function.
- **One interface, one rail.** shmemcore is agnostic to what a transport does below an interface: one device, or several striped internally. A transport that stripes answers `order` and atomics for the interface as a whole (striping usually means `ORDER_NONE`, and every atomic aimed at one target must reach that target through one atomic unit). shmemlight choosing among devices and opening one interface per device is an extension (EXTENSIONS.md section 7).
- **Assumption.** The network has IP (TCP/UDP) for setup. shmemlight uses it, or a launcher, to exchange addresses and keys.
- **OpenSHMEM 1.4 only.** Nothing from 1.5 / 1.6 (no grouping or per-thread scoping objects) appears in the API, names or documents.

## 2. Words used in this document
| Word | Meaning |
|---|---|
| **peer** | dense number naming any entity that can be the target of an operation (a PE) |
| **transport** | one network implementation (shm, cxi, fpga, cma): what a network implementer writes |
| **interface** | one PE's running instance of a transport |
| **address** | opaque bytes telling peers how to reach an interface; the transport declares their size (`address_bytes`) and defines its own struct |
| **key** | opaque bytes telling peers how to access a region of memory at an interface; size declared as `key_bytes` |
| **memory** (handle) | the transport's local name for memory it registered or allocated, passed to data calls: the local half of a registration, as the key is the remote half |
| **symmetric heap** | what `shmem_malloc` hands out: the same layout at every PE, registered so peers can target it |
| **bounce buffer** | registered memory private to one PE that shmemlight stages local buffers through; never visible to the application |
| **flush** | completes every earlier operation (OpenSHMEM's quiet) |
| **fence** | orders earlier operations before later ones, without completing them |
| **nbi** | OpenSHMEM `_nbi` (nonblocking implicit): returns early, completes at flush |
| **active peer** | a peer that has had an operation issued to it on an interface since that interface's last flush |
| **shmemlight** | the layer above shmemcore (provisional name) |

## 3. Layering

```
 OpenSHMEM API shim (1.4)                        shmem_put -> shmemlight
 ------------------------------------------------------------------------------------------------
 shmemlight                                      bootstrap (TCP / PMIx), symmetric heap + allocator, routing
                                                 between transports, atomics routing, operand staging (bounce
                                                 buffers), fence + flush fan-out, locks, wait/test, bring-up
                                                 barrier/sync
 ------------------------------------------------------------------------------------------------
 shmemcore                                       transport contract (5 required functions + description),
                                                 header-only derivations, conformance suite (shmemvv-core),
                                                 reference transports (cma, chaos)
 ------------------------------------------------------------------------------------------------
 transports (what a network implements)          cma, shm (XPMEM), cxi, fpga, udp software transport, chaos
                                                 (chaos = deliberately the weakest legal behavior, for testing)
```

`shmembench` can drive a transport's operations table directly (latency, bandwidth, atomic rate) with no shmemlight. shmemcore never sees heaps, routes, other transports or collectives. A transport never talks to another transport: all choices between networks are shmemlight's.

## 4. The questions a transport answers (description)
Every value is an enum or a bit set defined in the header, one comment per value. Zero is always the most conservative answer, so a transport only writes the values that differ.

| Question | Field | Values |
|---|---|---|
| (required) | `name`, `max_transfer_bytes`, `address_bytes` | a name; the largest put or get per call (shmemlight splits larger ones); the size of one address in bytes |
| **1. What do you do with memory?** | `memory_support` (bit set), `memory_alignment`, `max_inline_bytes`, `key_bytes` | `MEMORY_NONE` (reads any CPU memory directly; nothing to register) / `CAN_REGISTER` (registers memory the caller allocated) / `CAN_ALLOCATE` (allocates and places memory itself) / `LOCAL_ANY`, added to either (only remote targets need registering; any CPU address is a valid local buffer, so shmemlight never stages). `max_inline_bytes`: the largest put source it takes from unregistered memory, reading it during the call (zero = none; meaningful only when registering). `key_bytes`: the size of one key; required when `memory_support` is not `NONE` |
| **2. How do peers address you?** | whether `peer_address` exists | absent: one address for every peer, from `open` / present: a different address per peer, for connected transports |
| **3. What do you promise about delivery order?** | `order` (enum) | `NONE` / `PER_PEER` (puts and atomics from the interface to one peer become visible in target memory in issue order) / `GLOBAL` (in issue order whatever the peer). Order means visibility, the promise a fence makes: a network that completes in order but places bytes out of order (packet spraying, direct data placement) answers `NONE` |
| **4. Who moves operations forward?** | whether `progress` exists | absent: the transport / present: only inside calls; shmemlight calls `progress` regularly, including inside any wait |
| **5. What are your atomics?** | `atomic_ops_32`, `atomic_ops_64` (bit sets) | native atomic operations (a listed width includes compare-and-swap, swap or add; zero = no atomics; what is missing is derived or gated, section 5.5). A width is listed only if its atomics touch exactly that many bytes (native or masked). A transport that lists any also accepts atomics whose target is its own PE (section 5.5) |
| **6. How many operations can you hold?** | `max_outstanding_operations` | the most puts, gets and atomics outstanding on an interface between flushes; zero = no limit. shmemlight flushes before exceeding it, so a fixed descriptor ring never makes a data call wait |

**Not asked, and why.** *Who can you reach?* Depends on the peer's address and the topology: discovered by `peer_connect`. *Which transport is preferred?* shmemlight's build-time list. *Which memory is symmetric, how heaps are laid out, which transport carries atomics:* shmemlight.

## 5. The functions a transport implements

### 5.1 What is required
| Function | When required | If NULL |
|---|---|---|
| `open`, `peer_connect`, `put_nbi`, `get_nbi` | always | not allowed |
| `flush_global` and/or `flush_peer` | **at least one**, always | the other is derived (section 5.4) |
| `peer_address` | never | one address for every peer, from `open` |
| `memory_register` | `memory_support` is not `NONE` | memory is not registered; shmemlight builds the key (section 5.2) |
| `key_prepare` | never | the key is used exactly as received |
| `atomic_nbi` | any `atomic_ops` is not none | the transport has no atomics |
| `progress` | never | the transport advances its own operations |
| `fence_global`, `fence_peer` | never | derived (section 5.4) |
| `load` | never | shmemlight reads words with aligned CPU atomic loads (clause 15) |
| `close`, `memory_release`, `key_release` | never | nothing to release at process exit |

**The smallest legal transport is five functions** (`open`, `peer_connect`, `put_nbi`, `get_nbi`, one flush) plus four required description fields: [examples/cma_transport.c](examples/cma_transport.c). A transport with registration and atomics, like the FPGA example, writes at least seven. `shmemc_transport_is_complete` in the header checks a table against its description.

### 5.2 Memory
Three nouns. **Memory**: bytes the transport can use for remote access. A **memory handle** (`shmemc_memory_t`): the transport's local name for memory it registered or allocated (an InfiniBand local key, a board's translation-table entry). A **key**: opaque bytes describing that memory to peers.

`memory_register(region, bytes, &address, &memory, &key)` covers both ways a transport can want to handle memory, and returns both halves of the registration:

| `memory_support` | `*address` in | What the transport does | Typical |
|---|---|---|---|
| `NONE` | (function absent) | nothing; shmemlight builds the key; the handle is always NULL | shared-memory copy (CMA) |
| `CAN_REGISTER` | non-NULL | registers that memory, returns its handle and key | NIC pinning pages; FPGA DMA |
| `CAN_ALLOCATE` | NULL | allocates `bytes`, places it where it likes, returns the address, handle and key | a board with its own coherent memory |
| both bits | NULL: allocate; non-NULL: register | either | |
| either, plus `LOCAL_ANY` | as above | as above, and accepts any CPU address as a local buffer with a NULL handle | XPMEM, POSIX shm, InfiniBand implicit on-demand paging, a software transport |

- **The transport never sees `shmem_malloc`.** shmemlight asks for one region (or several) to back its symmetric heap and its bounce buffers, and sub-allocates. Remote addressing is (key, offset), so the base address may differ at every PE. How the heap and the bounce buffers are laid out is section 5.6.
- **Static and global data** cannot be relocated, so they need `NONE` or `CAN_REGISTER`. A `CAN_ALLOCATE`-only transport cannot reach them.
- **Default key** when there is no `memory_register`: `shmemc_default_key_t`, two `uint64_t` (base address, length) in host byte order. The transport computes the remote address as base + offset. `key_bytes` is ignored.
- **Symmetric keys.** `region` is shmemlight's number for the region, the same at every PE. Where the network lets the caller choose keys and address by offset (libfabric with caller-chosen keys, Slingshot, Portals, Ultra Ethernet, the FPGA example), the transport builds its key from `region` and whatever else is the same at every PE, so the key is the same bytes everywhere. shmemlight finds out with one check per region (one PE's key broadcast, each PE compares its own, an AND reduction) and, if the keys match and the transport has no `key_prepare`, keeps one copy for all peers: no all-gather and no per-peer key table, so key state is O(regions) rather than O(regions × peers). Otherwise it all-gathers and keeps one per peer, as a network that assigns its own keys (InfiniBand rkeys) needs. The default key falls under the same rule: on a heap placed at the same address at every PE it matches too. Nothing is declared, so nothing can be declared wrongly.
- **`key_prepare` (optional).** Called once per (peer, key) before the key is used. A transport whose remote access needs setup does it here and may rewrite the key bytes in place into a local form: XPMEM `xpmem_get` + `xpmem_attach`, opening a CUDA IPC or fabric handle, loading the key into a board's table. An error means "not accessible through this transport", and shmemlight routes elsewhere. NIC transports with self-contained keys (an InfiniBand remote key, a CXI key) never implement it. Doing the same lazily on the first put would stall that `_nbi` call, add a lookup to every put, and hide a failure inside a call that returns nothing; `key_prepare` is where the failure can still reroute.
- **Sizes.** `address_bytes` and `key_bytes` are declared by the transport (UCT does the same: `iface_addr_len`, `rkey_packed_size`). shmemlight stores addresses and keys 8-byte aligned, so the transport may cast them to a struct of its own.

### 5.3 Addresses and bootstrap
The transport **defines and produces** addresses and keys. shmemlight **moves** them. The transport never discovers peers or exchanges anything. The same split exists in UCT (device address, interface address and key packing, all exchanged by the caller; `uct_iface_get_address`, `uct_md_mkey_pack`) and, for connected transports, a per-endpoint address (`uct_ep_get_address`, `uct_ep_connect_to_ep`); the per-peer scope here is that case.

**Per-peer addresses need no allgather first.** The set of peers is known from the launcher (`peer_count`), and shmemlight's bootstrap network reaches every rank whatever the transport is. `peer_address(j)` takes only the peer number and returns the address "I want j to use to reach me"; it is self-contained, so it includes the device-level part. For InfiniBand RC: PE i creates the queue pair reserved for j (nothing needed from j) and returns {device address, queue pair number}; one all-to-all delivers it to j; j calls `peer_connect(i, address)`, which moves its queue pair for i to ready-to-receive with that remote number. A transport that needed the remote's interface address *before* it could make a per-peer address would need two exchange rounds; none is known, and UCT's own connected-endpoint flow does not need it.

Wiring, in order:
1. `open` for each transport: returns the interface and (without `peer_address`) its address.
2. Exchange addresses, one round: one address per PE by allgather; with `peer_address`, shmemlight calls `peer_address(j)` for every peer j and does an all-to-all.
3. `peer_connect(peer, address)` on every transport for every peer, with the address that peer made for this PE. This PE's own number is included only for a transport that lists atomics (section 5.5). It talks to nobody. `SHMEMC_ERR_UNREACHABLE` means "not through this transport" (shm compares a node id; cma the same; cxi a NIC address).
4. Memory: shmemlight gets the heap from `memory_register` (or allocates it and builds the default key), checks whether the key is the same at every PE (section 5.2) and keeps one copy if so; otherwise it gathers the keys and calls `key_prepare` for each (peer, key) where the transport has it.
5. A barrier; only then may operations flow.

Addresses and keys are self-describing (transport id + version) and carry no local pointers.

### 5.4 Flush and fence
Rule 0: **a transport provides at least one of `flush_global`, `flush_peer`.** Everything else is derived when its pointer is NULL.

**Flush returns a status.** `flush_global(interface, callback, argument)` and `flush_peer(interface, peer, callback, argument)` return one of:
| Status | Meaning | What the caller does |
|---|---|---|
| `DONE` | everything issued before the call is complete | nothing; the callback is not used |
| `WILL_CALL_BACK` | not complete yet; the transport calls `callback(argument)` exactly once when it is (only if the callback is non-NULL) | waits for the callback, calling `progress` meanwhile if the transport has it |
| `CALL_AGAIN` | not complete yet; the callback is not kept | calls flush again, and repeats; every call makes progress |

A transport chooses per call. A flush that blocks until complete and always returns `DONE` is legal, so the simplest transport writes a spin loop; a polling transport writes one iteration of it; a transport with completion events may return `WILL_CALL_BACK`. A callback may run on any thread (inside `progress` on a transport that has it; otherwise on a thread the transport owns), even before the flush call returns, and must only record completion (set a flag), never call into the transport. This is UCT's `uct_iface_flush` (OK / INPROGRESS, optional completion); a callback-free transport needs no `progress` function unless its description says `CALLER`.

**shmemlight's blocking flush.** Call flush on every transport with unfinished operations, passing a callback that sets a flag; then loop until all are done: call again for each `CALL_AGAIN`, call `progress` on transports that have it, check the flag of each `WILL_CALL_BACK`. Polling all transports together matters: two caller-progress transports flushed one after the other by blocking calls can deadlock (one PE waits inside A for a peer that is waiting inside B).

**Derived flush.**
| Missing | Derived as |
|---|---|
| `flush_peer` (only `flush_global` exists) | `flush_global` |
| `flush_global` (only `flush_peer` exists) | `flush_peer` for every active peer of the interface, passing no callback: `DONE` when every one is done, else `CALL_AGAIN` (the next call polls only the peers still pending). It never returns `WILL_CALL_BACK`. The active peers are one bit per peer, set when a data call is issued and cleared when that peer's flush returns `DONE` |

**Fence**, derived in this order by the advertised `order`:
1. `ORDER_GLOBAL`: every missing fence (`fence_global`, `fence_peer`) is a no-op on the network.
2. `ORDER_PER_PEER`: a missing `fence_peer` is a no-op on the network; a missing `fence_global` is `fence_peer` on every active peer.
3. `ORDER_NONE`: a missing `fence_peer` is `flush_peer` if native, else `flush_global`; a missing `fence_global` is `fence_peer` on every active peer if `fence_peer` is native, else `flush_global`.

A fence derived from a flush waits for it with the blocking flush (the loop above, calling `progress` while it waits for a callback). A native fence returns nothing: it only emits an ordering command. In every case clause 3's local memory ordering remains (the derivation performs a barrier instruction for CPU memory).

**Where the derivations live.** `include/shmemcore_derive.h` has them as `static inline` functions: `shmemc_flush_global`, `shmemc_flush_peer`, `shmemc_fence_global`, `shmemc_fence_peer`, the blocking flushes, `shmemc_progress` (a no-op when the transport has none), and the data calls `shmemc_put_nbi`, `shmemc_get_nbi` and `shmemc_atomic_nbi`, which record the peer when a derivation needs it. Each takes the transport's table and description first. shmemlight keeps a `shmemc_active_peers_t` beside a transport's interface handle (storage it supplies) only when `shmemc_needs_active_peers(ops, description)` is true, and passes NULL otherwise. It is true when `flush_global` is missing, or when `fence_global` is missing, a native `fence_peer` exists and `order` is not `GLOBAL`. A transport that provides `flush_global` and `fence_global` (or advertises `GLOBAL`) needs no record, and the bookkeeping compiles away. Derived fences always end with a full memory barrier, the local part of clause 3.

### 5.5 Atomics
A transport lists the atomic operations it does natively, per width. Each listed width includes `COMPARE_SWAP`, `SWAP` or `ADD`: one step that reads and writes, from which a lock can be built (test-and-set from compare-and-swap or swap, a ticket lock from fetch-add). The transport says only what it does natively. **The user chooses the policy** when the job starts, the same at every PE (`SHMEMLIGHT_ATOMICS`, checked at bootstrap):
- `complete` (the default): every OpenSHMEM atomic works; what a width cannot do natively or derive is gated, so its native operations are given up too.
- `native`: native operations and same-width derivations only, at full speed; any other atomic is a named fatal at its first call, giving the operation, the width, the transport and the setting that would allow it.

shmemlight then gives each width on a heap one of three tiers, fixed when the heap is set up so that a location's atomics never mix tiers, and reports them at start-up:

| Tier | When | How each OpenSHMEM atomic of the width is done | Cost |
|---|---|---|---|
| **native / derived** | every operation the program may use is listed, or derives from listed ones of the **same** width | listed: one `atomic_nbi`. Otherwise a compare-and-swap loop (FETCH is compare-and-swap with equal operand and compare) or, from `ADD`, FETCH as add 0 and inc as add 1 | one round trip; a loop takes two or more under contention |
| **gated** (`complete` only) | anything else: the width lacks an operation that cannot be derived (no compare-and-swap at it, or the width not listed at all) | **all** atomics of the width, listed ones too, go through a lock gate (below) | four round trips or more; every gated atomic aimed at one PE is serialized |
| **partial** (`native` only) | the same widths as gated | listed operations and same-width derivations; the rest fail at the call | native |
| **absent** | the transport lists no atomics at any width | none | |

**The gate.** One lock per target PE, in shmemlight's symmetric memory, taken with the transport's own listed atomic (at either width). A gated atomic is: take the target's lock; `get_nbi` exactly `width_bytes` of the target word and flush; compute; `put_nbi` exactly `width_bytes` and `flush_peer`; release the lock. It is sound where the containing-word compare-and-swap is not:
- it writes exactly `width_bytes`, so a plain store to the neighbouring bytes is never overwritten;
- every atomic of that width on the heap takes the same lock, so they are mutually atomic, and none is done natively beside them (the tier is per width, never per operation);
- the write is a put, so it is visible to the target CPU's loads at completion (clauses 4, 6), and a wait on a gated word needs no `load`;
- the put is complete before the release, so the next holder's get sees it.

A gated atomic aimed at the issuing PE does its read and write as CPU accesses inside the same lock, with an acquire after taking it and a release before releasing it. Gating trades speed for completeness: a fetch-add-only network (Ultra Ethernet's AI Full profile) gates its 64-bit width, adds included, to offer compare-and-swap and swap; the FPGA example (section 9 B) gates its 32-bit width. Under `native` the same networks keep their adds native (AI Full) or offer only 64-bit atomics (the FPGA), and shmemcore-bench compares the two policies on one network.

**A width never derives from a wider one.** A 32-bit operation done as a 64-bit compare-and-swap on the containing word rewrites the neighbouring 4 bytes with the value it read; network atomics are atomic only against network atomics, so a plain store or put to the neighbour between the read and the write is lost (in `struct { int counter; int x; }`, a remote increment of `counter` can undo a local `x = 5`). A transport therefore lists `atomic_ops_32` only for native or masked 32-bit atomics; otherwise 32-bit atomics are gated, or under `native` unavailable. **Atomics cannot be emulated from put, get and flush alone**: a read-modify-write across PEs is not atomic that way, and the gate needs one native atomic for its lock. A transport without native atomics offers none, and shmemlight then reports no atomics (and no locks, which need them). A software transport can still offer atomics natively by implementing them in its target-side handler.

**Operations aimed at the issuing PE.** shmemlight does a put or get to its own PE with a plain copy (symmetric memory is CPU memory), so a transport is never asked to. An atomic is different: one aimed at this PE must go through the same mechanism as every remote atomic, or it is not atomic against them (a Slingshot NIC does its atomics in the device even for the local PE). So a transport that lists atomics accepts them for its own PE as well, and `peer_connect` and `peer_address` are called for this PE's own number only for such a transport. A network that cannot loop back lists no atomics; letting CPU atomics cover this PE is an extension (EXTENSIONS.md section 6).

### 5.6 Local buffers, staging, and the two kinds of registered memory
**Why this exists.** A network that DMAs (a NIC, the FPGA board) can read a put's source and write a get's destination only in memory it has registered. The **remote** side of every operation is symmetric memory, which shmemlight registers. The **local** side is not: OpenSHMEM takes any local address as a put source or get destination (the specification says "Local address of the data object"), for example a stack variable or a plain `malloc` buffer, and in 1.4 the atomics return their result by value, so shmemlight chooses where the result lands. A transport never copies, stages or registers on shmemlight's behalf; shmemlight makes every local buffer acceptable.

**The rule.** shmemlight keeps a table of the regions it registered: base, length, and one memory handle per transport. Every data call passes an address and a memory handle:

| `memory_support` | The local buffer | What shmemlight passes | Cost |
|---|---|---|---|
| `NONE` | any CPU address | the address, handle NULL | none. No bounce buffers exist for this transport and it has no `max_inline_bytes` |
| `LOCAL_ANY` (with either ability) | any CPU address | the handle when the range lies in one registered region, else NULL; a NULL-handle buffer stays in use until the flush, except a put source of at most `max_inline_bytes`, read during the call | none. No bounce buffers for this transport; shmemlight may still copy a small blocking put into a slot so its source is reusable at once |
| `CAN_REGISTER` / `CAN_ALLOCATE` | the whole range lies inside one registered region | the address and that region's handle | none |
| | a put source of at most `max_inline_bytes`, outside every region | the address, handle NULL: the transport reads it during the call (into the command, or into the board's buffer) | none |
| | anything else | a registered bounce-buffer slot and its handle: a put is copied into the slot at the call (so its source is reusable at once); a get lands in the slot and is copied out when the flush that covers it completes; an atomic result is handled like a get | one copy |

Inlining applies to put sources only. A get destination or a fetched atomic result has to land somewhere registered, so outside every region it is always staged. A put larger than a slot is sent in slot-sized pieces. A slot is recycled when the flush covering it completes. Instead of copying, shmemlight may register the application's buffer on the fly (a registration cache), since `memory_register` accepts any address; the transport sees an ordinary registration, and the choice is shmemlight's.

**Two kinds of registered memory, with different rules.**

| | Symmetric heap | Bounce buffers |
|---|---|---|
| What it is | what `shmem_malloc` hands out | staging space for local buffers |
| Visible to the application | yes | no |
| Same layout at every PE | yes: identical offsets | no: private to each PE, any size |
| A remote target | yes (its key is exchanged) | never (its key is unused) |
| Lifetime | until `shmem_free` | recycled at every completed flush |

- **Symmetric heap.** At a minimum, `shmem_malloc` returns symmetric memory. That does not require one contiguous region: it may be one registered region per allocation. One large region is better where the transport allows it: its key is exchanged once at start rather than at every collective `shmem_malloc`, and finding a local buffer's handle is one range compare rather than a search over many regions. With per-allocation regions, shmemlight maps a heap offset to (region, offset in region) and exchanges keys at each `shmem_malloc`. A transport that can register less than the heap makes only the registered part a remote target through it (a key always describes registered memory); peers that need the rest route through another transport.
- **Bounce buffers.** A pool of fixed-size slots, sized at start. If every slot is in flight shmemlight flushes (completes outstanding operations and recycles slots) rather than allocating. Where they live: a **fixed reserved tail of the single heap registration**, beyond the symmetric range (one registration; symmetric offsets are unaffected and the tail may differ in size between PEs), or **a small registered region of their own** when the heap is not one region. They are not borrowed dynamically from free heap space: every PE's symmetric allocator must make identical decisions, a PE-private borrow would make them diverge, and a borrowed slot may still be in flight when a collective `shmem_malloc` needs the space.

### 5.7 Contract on the transport side
A transport can rely on these four guarantees; it need not check them.
1. A non-NULL memory handle came from this interface's `memory_register`, and the whole address range lies inside what it registered.
2. A NULL handle occurs only with `memory_support` `NONE`, with `LOCAL_ANY`, or for a put source of at most `max_inline_bytes` (which the transport reads during the call).
3. A get destination or atomic result on a registering transport without `LOCAL_ANY` always has a handle.
4. No more than `max_outstanding_operations` operations are outstanding on the interface, when it is not zero.

### 5.8 Dispatch and derived defaults at compile time
shmemcore ships its derivations (section 5.4) as `static inline` functions that take the operations table. A transport's table is `const` data, so a compiler that can see it resolves calls through it. Measured with gcc 7.5 -O2 on x86-64 in a scratch experiment (six fake transports, a derived `flush_peer`); these are observations of the generated code, not timings:

| Situation | What the compiler produced |
|---|---|
| One transport, known at compile time | a direct jump to the transport's function; the native-or-derived test is gone, the derived default is picked at compile time |
| Two transports chosen at run time by id (an X-macro `switch`) | a compare and two direct jumps |
| Six transports chosen at run time by id | a bounds check, one indirect jump through a jump table, then a direct jump: about the cost of one indirect call |
| Table in another translation unit, no LTO | a load of the function pointer and a NULL test; nothing folds |
| The same with `-flto` | a direct jump; the NULL test is gone |
| Table known only at run time (a plugin) | a NULL test and an indirect call |

- **The choice between transports is made at run time, per peer, so it never disappears.** Compile-time resolution removes the table indirection and folds the derivations, not the choice.
- **How to call.** `include/shmemcore_dispatch.h` offers three forms. `SHMEMC_CALL(shm, put_nbi, ...)` calls a transport known at compile time. `shmemc_put_nbi_by_id(id, ...)`, and the same for `get_nbi`, `atomic_nbi`, `flush_global`, `flush_peer`, `fence_global`, `fence_peer` and `progress`, is a switch with one arm per listed transport, each arm the first form. `shmemc_operations_of(id)` returns the table, for the set-up calls. Checked with gcc 7.5 -O2 on these headers: with only `flush_global`, `SHMEMC_CALL(alpha, flush_peer, ...)` compiles to a direct jump to it, and a put to a transport that needs no record is a direct call with no marking. `tests/derive_check.c` runs all of it against fake transports.
- **Dispatch coarsely.** shmemlight picks, per heap or route at wiring time, a per-transport instance of its entry points (generated from the `SHMEMC_TRANSPORTS` list in `include/shmemcore_dispatch.h`, with the table as a constant; a transport never includes that header). Inside it, staging, the put and the derived functions are direct calls: one indirect call per OpenSHMEM call, or none when a heap uses a single transport.
- **Derived defaults need no generator and no weak symbols.** The inline derivation tests `ops->function != NULL`, which is a compile-time constant when the table is constant. State a derivation needs (the active-peer bits behind a global flush made from peer flushes) lives in the active-peers record and compiles away when the transport has the native function.
- **A closed-world build needs the tables visible**: link with `-flto`, or compile the transports into one translation unit. A plugin build keeps the run-time table and its NULL tests.

## 6. Contract (memory ordering and visibility)
Clause numbers are test IDs for `shmemvv-core`. Vocabulary follows the formal API memory model (section 6.2) and OpenSHMEM's three obligations: initiation and progress, local completion, remote completion.

1. **Initiation order.** Calls on one interface are initiated in program order. Nothing else is ordered by default.
2. **Default disorder.** Delivery of two operations to one peer may happen in any order; bytes within one put in any order. Delivered means visible in target memory, that is, to the target CPU's loads (clause 15 for the one exception): an `order` other than `NONE` promises the visibility order, not only the completion order.
3. **Fence.** `fence_global(interface)` covers every peer; `fence_peer(interface, peer)` covers that peer only. For each covered peer: every put and atomic issued on the interface to that peer before the fence is delivered before any put or atomic issued after it. Does not order get results or complete anything. It also orders the caller's earlier memory accesses (loads, stores, and stores through pointer mappings) before every operation issued after the fence to a covered peer.
4. **Flush (remote completion).** `flush_global(interface, callback, argument)` covers every peer; `flush_peer(interface, peer, callback, argument)` covers that peer only. Flush is complete when it returns `DONE`, or when the callback it returned `WILL_CALL_BACK` for has run (section 5.4). At that point every operation previously issued to a covered peer is remotely complete (delivered and visible at the target, to the target CPU's loads or, for an atomic's result on a transport with `load`, through `load`; blocking forms included) and every get and atomic result is written. It is also a full ordering point for the caller's own accesses: earlier accesses are ordered before later ones (peer-scoped: before later operations and result reads involving that peer). A callback runs exactly once, after completion, and only if `WILL_CALL_BACK` was returned. **Completion is final**: once a flush is complete, no operation it covers has any further effect at the target or on its local buffers. A late duplicate, retransmission or replay of a covered put or atomic is a conformance failure, so a network that retransmits must discard stale copies before reporting completion.
5. **Local completion.** The buffers named by an nbi operation (put source, get destination, atomic result) are in use until a flush covering that peer is complete. Writing a source or touching a destination or result in that time is undefined behavior (reading a source is fine). A transport may copy at the call, making the source reusable earlier.
6. **Whole-value puts.** An aligned put of 1, 2, 4 or 8 bytes is not torn with respect to an atomic load of that width at the target (flags polled by `wait_until`), by the CPU or through `load`.
7. **Atomics.** Atomics of one width on one location issued through the **same transport**, by any PE, are mutually atomic (self-targeted ones too). Atomics through **two different transports** are not mutually atomic: mixing them concurrently on one location is undefined behavior for the caller (shmemlight avoids it, duty 3). Atomic results are visible to, and not torn with respect to, the target CPU's aligned atomic loads, or, on a transport with `load`, `load`.
8. **Progress.** Initiation happens during the call. A transport without `progress` needs nothing further from anyone; if it returns `WILL_CALL_BACK` it owns whatever thread it needs to call back. For a transport with `progress`, shmemlight calls it regularly on every PE, including inside any wait loop and while waiting for a flush callback; every flush call also makes progress.
9. **Errors.** Control functions return a result. Data calls return nothing and never fail with "try again": shmemlight respects `max_outstanding_operations`, and a transport that declares no limit progresses internally. Unrecoverable errors go to `on_fatal_error`, a function shmemlight passes to `open`; it ends the job (as `shmem_global_exit` does), so the transport needs no recovery path after calling it. Invalid peer, key, offset or misaligned atomic is undefined behavior (debug builds trap).
10. **Threading.** Calls on one interface are serialized: one at a time, and each ordered after the one before (shmemlight's lock provides both). Any thread may make a call, so a transport must not depend on which thread. Calls on different interfaces may overlap, so a transport shares no unprotected state between its interfaces. Concurrent calls on one interface are an extension.
11. **Bounds.** `offset + bytes` lies within the memory the key describes; atomic targets are naturally aligned; `bytes` is at most `max_transfer_bytes`; at most `max_outstanding_operations` operations are outstanding (when not zero); local buffers obey operand check 3.
12. **Local visibility at issue.** When a put, get or atomic call returns, every memory access of the caller that happens before the call is visible to the transport's reads of the operation's source and writes of its local result. The transport does whatever its path needs (drain write-combining buffers, and so on). It is free on coherent CPU paths.
13. **Release by atomics.** An atomic is ordered after every memory access of the caller that happens before the call: any peer that observes the atomic's write also observes those earlier accesses. A put is not a synchronizing operation and carries no release. (EXTENSIONS.md has the option to relax this for GPU memory.)
14. **Lifetimes.** A memory handle and the memory behind it stay valid until `memory_release` or `close`. A key stays valid until `key_release` or `close`.
15. **Reading words that atomics write.** Visibility at the target (clauses 2, 4, 6, 7) is visibility to the target CPU's loads, a duty of the transport like clause 12. Puts have no exception: an application reads delivered data with plain loads. A transport whose atomic results the CPU's aligned atomic loads may not see (a device-side atomic unit that caches values, an atomic path the CPU does not snoop) provides `load` instead, and shmemlight then reads every word of a heap whose atomics go through that transport (duty 3) with it: `wait_until`, `test`, lock waits. `load` returns the word's current value, never waits for the network, and is an acquire: once it returns a value written by an operation, the caller's later accesses observe every write ordered before that operation by a fence, a flush or `order`. A plain CPU load of such a word may be stale on that transport; a program reads atomically updated words through atomic routines or waits.

### 6.1 Operand checks: who guarantees what
A transport never routes, stages or falls back to another transport. It may assume every operation satisfies:
1. **Peer**: `peer_connect(peer)` succeeded on this interface.
2. **Key**: it describes memory the peer obtained through the same transport, and was prepared with `key_prepare` if the transport has one; for atomics, this transport carries the heap's atomics (duty 3).
3. **Local buffer** (section 5.7): `NONE` or `LOCAL_ANY`: any CPU-accessible memory, handle NULL (or a handle, with `LOCAL_ANY`, when it lies in a registered region). Otherwise: the whole range lies inside memory obtained through `memory_register` on this interface and its handle is passed, or the buffer is a put source of at most `max_inline_bytes` with a NULL handle.

Checks 1 and 2 hold by construction of shmemlight's route table. Check 3 depends on the caller's buffer, so shmemlight tests it per operation (one range test against its region table) and **stages** through a bounce buffer when the test fails (section 5.6). A mismatch of check 1 or 2 means the peer is not addressable through that transport, which staging cannot fix.

### 6.2 Conformance to the formal API memory model
The model gives each operation *observable accesses* (a put: loads of the source on the issuing PE, stores to the target; an atomic: a read and a write at the target, plus a local store of the fetched value). Nothing orders a caller's thread with them except five API relations that join the C11 happens-before. A data race (normal vs observable access, or two observable accesses from non-atomic operations, without happens-before) is undefined behavior.

| Model relation (established by) | What it requires | shmemcore mechanism | Cost / note |
|---|---|---|---|
| **implicit local visibility** (every operation) | the caller's earlier accesses are visible to the operation's local reads | clause 12 | free on coherent CPU paths; a flush for write-combining or device caches |
| **local completion order** (blocking operations) | source reusable / result readable on return | blocking forms (shmemlight: nbi + flush); clause 5 | a transport with fast local completion can add blocking forms (EXTENSIONS.md) |
| **local release order** (follow-on branch; atomics, signals, waits, locks) | earlier accesses ordered before the operation's write | clause 13 | free on x86; a flush on software-managed caches |
| **remote delivery order** (fence) | per target PE: earlier puts / atomics delivered before later ones; gets not ordered; **also** earlier memory accesses ordered before later operations to any PE | clause 3, `fence_global` / `fence_peer`, the `order` enum | with `ORDER_GLOBAL` (or `ORDER_PER_PEER` for peer fences) a missing fence is only the local part |
| **remote completion order** (quiet, barrier) | all earlier accesses and operations ordered before all later ones; nbi gets complete | clause 4, `flush_global` / `flush_peer`; barrier = duty 5 | |
| **API synchronizes-with** (atomics, signals, waits, locks) | an atomic write read by a wait / test / fetch / atomic creates happens-before | atomics through one transport per heap (duty 3) plus wait / test in shmemlight | the flag pattern: put, fence, atomic set, wait |
| **read-modify-write atomicity axiom** | all atomics on one location form one modification order, whatever performed them | duty 3 is a **conformance requirement**; clause 7 | mixing NIC and CPU atomics on one location is a conformance bug |
| **API data race** | undefined behavior | not enforced; debug runs of the chaos transport can detect | a plain local load of a location remote atomics write is a race: use wait / test / atomic fetch |

**Verdict: shmemcore has the building blocks to comply efficiently** with the strict baseline: clauses 3, 4, 12 and 13 carry the model's local-ordering parts, and a transport on a coherent CPU path pays nothing for them. Mismatches to take to the model's authors: the model has **no relation for a per-peer quiet** (the 1.6 `shmem_pe_quiet` text says "same semantics as quiet, for the target PEs"), so `flush_peer` and `fence_peer` are defined here by restriction to operations targeting that peer; and the model's follow-on branch may rename its relax options.

### Contract cards
Every function has a card in [API.md](API.md): when it is present, what the caller guarantees, its effect, completion, errors, the default when it is absent, and the `shmemvv-core` tests. The clauses above are what the cards cite.

## 7. shmemlight duties (tested by `shmemvv-light`, shmemlight's own suite)
1. **Bootstrap and wiring.** Section 5.3: open, exchange, connect, memory, key preparation, barrier.
2. **Routing.** For each peer walk the preference list and take the first transport where `peer_connect` and `key_prepare` succeeded. The route is fixed for the heap's life. No qualifying transport: the peer is not addressable.
3. **Atomics through one transport.** Choose the first transport in preference order that lists atomics and reaches every other PE (it accepts atomics aimed at its own PE by definition, section 5.5); every atomic on the heap goes through it, same-node and self-targeted ones included. None qualifies: no atomics. (Letting two transports share atomics is an extension.) Each width gets its tier from that transport's description (section 5.5), the same at every PE. When the chosen transport has `load`, every read shmemlight makes of a word on that heap goes through it (clause 15).
4. **Staging.** Operand check 3, by the rule table of section 5.6: nothing for `NONE` and `LOCAL_ANY` transports; a handle when the whole local range lies in one registered region; the bare address for a put source of at most `max_inline_bytes`; otherwise a bounce slot (copy in at the call for a put, copy out at flush completion for a get or atomic result).
5. **Fence and flush across transports.** shmemlight tracks, per issuing thread, which transports have unfinished operations. A heap has *split routes* when some peer's puts and gets use one transport but its atomics another. `flush` = `flush_global` on each such transport, waited for together (section 5.4), then the pending copy-outs of staged gets and atomic results. `fence`: for each transport with unfinished operations, `flush` it if the heap has split routes, else `fence_global`. Transports never learn about each other. shmemlight also counts outstanding operations per interface and flushes before issuing one beyond `max_outstanding_operations`.
6. **The heap and the bounce pool.** Get the heap region(s) (section 5.6), sub-allocate with identical offsets at every PE, keep the region table (base, length, one handle per transport), and reserve the bounce pool (a fixed tail of the heap registration, or its own region). Registering transports only; for `NONE` there is nothing to register and nothing to reserve.

## 8. OpenSHMEM 1.4 -> shmemlight + shmemcore (composability check)
| 1.4 feature | Built from | Owner |
|---|---|---|
| init / finalize / my_pe / n_pes / global_exit / info | bootstrap + wiring (section 5.3); finalize = barrier + `close` | shmemlight |
| shmem_malloc / calloc / align / realloc / free | allocator over the heap region(s) from `memory_register` | shmemlight |
| global / static symmetric data | `memory_register` of data segments (`CAN_REGISTER` or `NONE`) | shmemlight |
| put / get (typed, sized, `mem` forms) and nbi forms | `put_nbi` / `get_nbi` (+ `flush` for blocking forms) on the route's transport | shmemlight (+ staging) |
| shmem_p / shmem_g | `put_nbi` / `get_nbi` from a bounce slot (or inline) + flush | shmemlight |
| iput / iget | loop of put / get | shmemlight |
| atomics (fetch, set, compare-swap, swap, fetch-inc, inc, fetch-add, add, and / or / xor and fetch forms, all types) | `atomic_nbi` + flush, result in a bounce slot; inc = ADD 1; floats by bit-cast; one transport per heap (duty 3); per width native, derived or gated (section 5.5) | shmemlight |
| shmem_fence / shmem_quiet | `fence_global` / `flush_global` fan-out (duty 5) | shmemlight |
| wait_until / test | aligned atomic loads at the target, or the atomics transport's `load` (clause 15) | shmemlight |
| locks (set / test / clear) | test-and-set from compare-swap or swap, or a ticket lock from fetch-add, + wait; clear = flush then release | shmemlight |
| shmem_ptr, pe_accessible, addr_accessible | shmem_ptr only where a transport maps memory (extension); route tables | shmemlight |
| barrier_all / barrier / sync_all / sync | bring-up algorithms in shmemlight (dissemination over puts / atomics + wait, `fence_peer` per partner); not core | shmemlight |
| broadcast / collect / alltoall / reductions | out of scope; optional bring-up algorithms; collective libraries later | later |
| thread levels (init_thread) | an interface's calls are serialized (clause 10); shmemlight serializes | shmemlight |

## 9. Worked examples

### A. The smallest transport: cma (five functions)
Put and get between processes on one node through the kernel's cross-process copy calls. `memory_support` none (the key is a `shmemc_default_key_t`, the memory handle always NULL, no bounce buffers); `address_bytes` 8 (node id and process id); `order` global (each copy finishes before the call returns); `flush_global` returns `DONE` at once; no atomics. `peer_connect` compares node ids. See [examples/cma_transport.c](examples/cma_transport.c).

### B. 15 FPGAs on an isolated network (use case A, seven functions)
`open` opens the board (or a UDP socket to it) and returns the board address; `peer_connect` records the peer address; `memory_register` pins pages and programs translation entry number `region` with this PE's base and length, returning the entry as the memory handle and the entry number + the job's key as the key, the same on every board, so shmemlight keeps one copy (section 5.2); `put_nbi` / `get_nbi` post descriptors (DMA straight from or into a registered buffer; a put source of up to `max_inline_bytes` is copied into the descriptor; shmemlight stages everything else); `atomic_nbi` posts a 64-bit atomic (or implements compare-and-swap in firmware), and shmemlight gates 32-bit atomics (section 5.5); `flush_global` polls the completion count: `DONE` when it equals the issue count, otherwise `CALL_AGAIN`. Fences derive from it. shmemlight provides the TCP bootstrap, heap, bounce buffers, routing and bring-up barrier. A network offering only put and get cannot carry atomics. See [examples/fpga_transport.c](examples/fpga_transport.c).

### C. Many CPU nodes, N PEs per node, transports shm + X
| Transport | Memory | Completion | Atomics | Reaches |
|---|---|---|---|---|
| shm | `NONE` or `CAN_REGISTER` + `key_prepare` (XPMEM attach) | `order` global; flush returns `DONE` at once | CPU instructions on mapped memory | same node |
| X | `CAN_REGISTER` | `order` per peer or none | NIC | all peers |

Routes: same-node peers shm, others X. Atomics (duty 3): shm does not reach every PE, X does, so **every atomic goes through X**, same-node and self included. The heap has split routes for same-node peers (puts via shm, atomics via X); shm's flush is free, so a fence costs X's fence plus a no-op. If X is connected and implements only `flush_peer`, shmemlight's flush becomes `flush_peer` over active peers. Staging applies on X only (and on shm only if it registers).

### D. A software transport over UDP (the likely first reference beside cma)
The transport has `progress`: puts, gets and atomics are served by a target-side handler that runs inside `progress`, so shmemlight calls `progress` inside every wait. Flush returns `CALL_AGAIN` until every acknowledgement has arrived (or `WILL_CALL_BACK`, calling back from inside `progress`). Atomics are native because the handler performs them. Memory `NONE`; address = IP + port.

## 10. Justifications

### Justification 1. Is the core a well-defined, composable base for the full 1.4 spec?
**Verdict: yes for every non-collective 1.4 routine by derivation; not yet demonstrated by running code.**
- Section 8 maps each 1.4 feature class to transport calls plus shmemlight work. What is not a network operation (heap, routes, staging, wait/test, locks, barrier algorithms) is shmemlight by design.
- Three data calls plus one flush suffice because every derivation is stronger than the primitive it replaces (flush over fence; compare-and-swap over any read-modify-write of its width, a lock gate over any width; peer flushes over a global flush).
- Proof obligation: run the OpenSHMEM test suites (SOS tests, shmemvv) on shmemlight over **`shmemc-chaos`**, a transport implementing the weakest legal behavior (reorders delivery, defers completion to flush, skips local ordering unless asked, tears non-atomic accesses, answers flush with `CALL_AGAIN` and with callbacks from other threads). A shmemlight that passes depends only on the contract.
- Residual risks: staging for registering transports (one copy for unregistered buffers; sizing the bounce pool); a heap whose atomics must go through a slower transport (duty 3); software-progress networks need regular `progress` calls; collectives are not covered, so barrier speed is whatever put / atomic / wait gives.

### Justification 2. Minimum function surface with well-defined contracts for a network implementer?
**Verdict: yes on surface; contract precision is the main work remaining.**
- Required: **five functions** and four description fields for a put/get transport (checked by `make check`); seven functions with registration and atomics. UCT for comparison: about 33 endpoint operations, 40 interface flags, a 3.8k-line header (measured earlier in a local UCX checkout).
- Everything optional has a specified default, so a transport "invents" nothing: the choice is between implementing a function for speed or accepting the derivation.
- Contracts: clauses 1-15 are the single source of truth; each function has a card with test IDs; `shmemvv-core` is generated from the cards and attributes failures to transport vs shmemlight.
- Weak points: the description is a second artifact an implementer must get right (four required fields); key formats need a spec per transport; a put/get-only network cannot carry atomics; the default key layout is a guess; clauses 12-13 put work in the transport that a CPU-only implementer may find surprising (it is empty on coherent CPU paths).

### Justification 3. Do the semantics fit the established memory model?
**Verdict: yes for the strict baseline.** Section 6.2 maps each relation of the formal API model to a clause. The cost of the model's local-ordering parts is zero on coherent CPU paths. Where the model is silent (per-peer scope) shmemcore is defined by restriction, flagged for the authors. GPU memory is where the local-ordering parts cost something; the relax options and kinds that address that are in EXTENSIONS.md.

## 11. How extensions attach without changing this layer
- Per-operation behavior is added as new optional functions (a variant of a data call with the extra argument); the minimal signatures never change.
- New description fields are appended with zero meaning "not used"; `abi_version` guards layout.
- New behaviors are new optional functions at the end of the operations table.
- There is no station in the minimal layer: every call acts on the interface. More than one issuing scope per interface (a station per thread or per GPU stream) is an extension (EXTENSIONS.md section 4). It adds functions to create and release stations, and either a variant of each data call that takes a station or a station parameter on every call; that choice is open.
- Memory kinds, lanes, relax options, cross-transport atomics, blocking and value forms and the rest are specified in EXTENSIONS.md.

## 12. Open decisions
1. Default key layout when there is no registration: `shmemc_default_key_t` (base, length) in host byte order; mixed-endian clusters unsupported.
2. Addresses and keys are byte arrays of a size the transport declares, stored 8-byte aligned. Open: a maximum, if shmemlight wants fixed-size route-table entries; whether `key_bytes` may differ between regions of one transport.
3. The active-peers record is shmemcore's (`shmemc_active_peers_t`), with storage from shmemlight. Open: whether shmemlight could supply the same information itself, since it already tracks unfinished operations per thread.
4. `progress` stays in the minimal layer because a software transport (UDP) needs it.
5. Per-peer flush and fence against the memory model: take to the model's authors; approval status of both branches.
6. First reference transports: cma, an FPGA-style transport, then a UDP software transport; cxi later.
7. Static and global data on a `CAN_ALLOCATE`-only transport: unsupported.
8. Chained operations: define with the advisor later; only "submitted to one interface" is fixed now.
9. Flush callbacks: any number may be outstanding per interface (a transport that cannot track one returns `CALL_AGAIN`). Open: whether the callback may also run inside any later call on the interface.

Decisions that belong to shmemlight (preference order, bring-up collectives, the bounce pool, splitting a heap into regions) are noted in [SHMEMLIGHT.md](SHMEMLIGHT.md); they do not change this contract.

## 13. Roadmap
1. **shmemlight v0** over `shmemcore.h` alone, with no extensions: bootstrap, heap, bounce pool, routes, and a 1.4 shim sufficient for the SOS tests.
2. **Minimal transports** to test the contract: cma, an FPGA-style transport, then a UDP software transport.
3. **Extensions and shmemlight behavior, co-designed** from what those transports show, starting with the highest-value extensions.

Done: the header-only derivations and dispatch (`include/shmemcore_derive.h`, `include/shmemcore_dispatch.h`, tested by `tests/derive_check.c`). Alongside, shmemcore's own work: the `shmemc-chaos` transport and `shmemvv-core` conformance tests; a prior-art note (GASNet-EX, SOS transport, UCT, libfabric).
