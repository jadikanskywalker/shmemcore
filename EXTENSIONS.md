# shmemcore extensions (not part of the minimal layer)

Status: **draft; none of this is in [include/shmemcore.h](include/shmemcore.h).** [DESIGN.md](DESIGN.md) defines the minimal layer a network implementer must write. This document keeps everything that was designed beyond it (GPU memory, execution lanes, OpenSHMEM 2.0 realms, relaxed ordering for GPUs, cross-transport atomics) so that none of it is lost, and states exactly where each piece attaches to the minimal layer without changing it.

Sources and limits: the OpenSHMEM 2.0 realm / worker / executor and `_ap` `_lc` `_hr` text is one paragraph plus slides supplied by the project owner (not seen in any document); the CUG '26 paper "Toward a Unified GPU-Aware OpenSHMEM Specification" was read in full; the GPU auxiliary-specification draft is known only second-hand; the memory-model relax options come from the follow-on branch described in DESIGN.md. Nothing here has been measured.

## 1. Attachment rules (how the minimal layer stays untouched)
- New description fields are appended to `shmemc_transport_description_t`; **zero means "not used"** (HOST memory, IMMEDIATE lane, strict ordering).
- New behaviors are new optional functions appended to `shmemc_operations_t`; NULL means a stated default.
- New per-operation behavior is a new optional function (a variant of a data call with the extra argument); the minimal calls never change.
- **Stations** (section 4) are not in the minimal layer: every minimal call acts on the interface, which is the one default station. More stations are an extension: functions to create and release them, and either a variant of each data call that takes a station (as OpenSHMEM duplicates its routines with a context argument) or a station parameter on every call. That choice is open (section 11).
- Contract additions are **extension clauses**, numbered separately from DESIGN.md's clauses 1-15, and each states which minimal clause it refines.

## 2. The extensions at a glance
| Extension | What it adds | Attach point | Default when absent |
|---|---|---|---|
| Memory kinds | GPU memory as a kind besides CPU memory, with traits; `acquire` | description: `local_kinds`, `remote_kinds`; new function `memory_register_kind`; new function `acquire` | everything is HOST |
| Lanes and stations | stream-ordered and kernel-issued execution; several stations per interface | description: `lanes_by_kind`, `max_stations`, `max_outstanding_ops`, `threading`; new functions `station_create`, `station_destroy` and a way to pass a station to a data call (section 4) | IMMEDIATE lane; the interface is the only station |
| Relax options | switch off the caller-memory ordering of fence / flush and the release of atomics | station options (with `station_create`) | strict |
| Local completion and batching | `flush_local`; more-follows variants of the data calls | new functions | derived from flush; the plain call |
| Fenced operations and put with signal | `put_nbi_fenced`, `atomic_nbi_fenced`, `put_signal_nbi` | new optional functions | `fence_peer` then the plain call; put, fence, then the signal as an atomic |
| Blocking and value forms | `put`, `get`, `put_value`, `get_value`, `atomic` | new optional functions | nbi + flush from a bounce buffer |
| Completion and fence scope | `completion` (on flush / on return), `fence_scope` (per kind / all kinds) | description fields | on flush; per kind |
| Cross-transport atomics | a build-file list of transports whose atomics are mutually atomic | build-time list `SHMEMC_COHERENT_ATOMICS` | each transport alone |
| Usage hints | remote-atomic-target usage, so a transport can place such memory where its atomics are fast | field in `memory_register_kind` options | none |
| Strided, pointer access, chained operations, multi-device, device-side API, collective offload, per-operation completion objects, active messages | see section 7 | optional functions, later | built by shmemlight or absent |

## 3. Memory kinds
A **memory kind** says what memory is: `KIND_HOST` (ordinary CPU memory) or `KIND_DEVICE` (GPU memory; one GPU vendor per build; add an enum value for another kind). Sets of kinds are bit sets with named constants a transport ORs together: `SHMEMC_KINDS_HOST | SHMEMC_KINDS_DEVICE`.
- **Description fields.** `local_kinds`: kinds usable as the local buffer of an operation. `remote_kinds`: kinds usable as the remote target. Zero means HOST only. A local kind outside `local_kinds` means shmemlight stages; a remote kind outside `remote_kinds` means the peer is not addressable through that transport for that heap.
- **Registering.** `memory_register_kind(bytes, &address, options, &key)` where options carry `kind`, `device_index` and `usage` bits (`REMOTE_ATOMIC`, `LOCAL_ONLY`). `memory_register` of the minimal layer is the same with kind HOST. Placement: a transport that can allocate decides where a region lives; separate heaps per kind are how an application gets per-allocation placement (the 2.0 kind realm).
- **Traits** (a build table per kind): `CPU_LOAD_STORE` (CPU loads and stores are legal), `CPU_COHERENT` (and coherent with CPU caches, as on Grace-Hopper), `NEEDS_ACQUIRE` (a reader must call `acquire`). Memory that is CPU-visible but slow (uncached, board-attached) belongs in its own kind so shmemlight can keep polled flags elsewhere.
- **Per-kind fence.** `fence_scope`: `PER_KIND` (a fence orders only operations that target the same kind) or `ALL_KINDS`. The memory model's fence is per target PE and knows no kinds, so `PER_KIND` is weaker than the model; shmemlight compensates: if a transport is `PER_KIND` and a heap's unfinished operations target more than one kind at one peer, a fence becomes a flush.

**Extension clause 1. Visibility by kind** (refines clause 4). Remote completion is relative to the registered kind. If the kind has `NEEDS_ACQUIRE`, a consumer that saw a flag or atomic result written remotely calls `acquire(kind, consumer)` before reading data the writer ordered before it; `consumer` is the calling thread, a stream (the acquire is then stream-ordered) or a device scope. `acquire` is a no-op on host-only networks.

## 4. Execution lanes and stations
- **Lane** (how an operation executes): `LANE_IMMEDIATE` (the calling CPU thread runs it now), `LANE_STREAM` (queued on a GPU stream, runs in stream order), `LANE_DEVICE` (issued by a GPU kernel). `lanes_by_kind` lists the lanes a transport supports per local kind; GPU runtime (CUDA / HIP / SYCL) is part of the executor.
- **Station** = ordering and completion scope for one executor on one interface (the queue-pair analogue). The minimal layer has none: its interface is the default station, and every minimal call acts on it. `station_create(interface, options, &station)` makes another and `station_destroy` releases one; creation fails with a station-limit error at `max_stations` for that lane, and a transport **never multiplexes silently**. How a station reaches a data call is open (section 11). `max_outstanding_ops` bounds in-flight operations per lane, refining the minimal `max_outstanding_operations` (which covers the IMMEDIATE lane); `threading` says whether calls may be concurrent on one station (serialized, the minimal rule, or concurrent).
- **Slingshot triggered operations are a native STREAM lane**, not a user-visible mechanism: enqueue is on the host, so all parameters are known when the operation is pre-staged; the stream bumps a counter to trigger it.

**Extension clause 2. Lane semantics** (refines clauses 1, 4, 5). On a STREAM station, *initiation* is enqueue and the operation runs at its place in stream order; every "on return" clause reads "when the lane reaches the call". Parameters are captured at enqueue; buffers stay valid until a lane-ordered flush. Blocking forms are undefined on STREAM stations.

**Extension clause 3. Stream source and result visibility.** All work earlier on the stream that writes an operation's source is visible to that operation's source read (the transport inserts the needed flush). A stream-ordered flush, followed by `acquire(kind, stream)` where required, makes delivered data visible to later work on that stream.

**Extension clause 4. Station independence.** Stations on one interface are independent for ordering and completion; they relate only by a flush on the first plus an outside happens-before (thread join, stream event, barrier) before issue on the second. A key stays valid across stations.

## 5. Relaxed ordering, local completion, batching, fenced operations and signals
- **Relax options** (a station is strict by default; options OR together). They match the memory model's relax-fence and relax-sync options.
  - `RELAX_FENCE`: fence and flush order only network operations, not the caller's own loads and stores. (Turns off the full local barrier that is expensive on GPU memory.)
  - `RELAX_SYNC`: atomics are not ordered after the caller's earlier memory accesses (no implicit release; clause 13 off).
  - shmemlight may create stations with `RELAX_FENCE` and perform the local memory ordering itself once per memory kind, instead of paying it in every transport's fence.
- **`flush_local(interface, callback, argument)`**: all earlier local buffers are safe to reuse; no delivery claim (the OpenSHMEM 2.0 `quiet_local`). It returns a flush status like `flush_global`. Default: `flush_global`.
- **More-follows**: a data-call variant (a new optional function) telling the transport that more operations follow at once; it may delay starting until an operation without the hint, `progress`, or a flush (2.0 `_hr`). Default: the plain call.
- **`completion`** (description): `ON_FLUSH` (an operation is delivered and visible only once a flush returns) or `ON_RETURN` (every IMMEDIATE operation is delivered and visible before it returns, as with a shared-memory copy). With `ON_RETURN` shmemlight's cross-transport fence does only the local part for that transport.
- **Blocking and value forms** (all optional): `put` (returns when the source is reusable), `get`, `put_value` / `get_value` (a value of 1, 2, 4 or 8 bytes passed by value), `atomic` (blocking; returns the old value). Default: the nbi form from a bounce buffer, then flush. A transport with fast local completion implements `put` to avoid waiting for the remote acknowledgement.

### 5.1 Fenced operations and put with signal
Two native NIC features worth measuring against their compositions: a fence carried on the operation itself (a descriptor's fence bit) instead of a separate fence, and data plus a flag delivered as one operation. Both are optional functions; their presence is the declaration (no description field), and each has a default built from minimal calls, so shmemcore-bench can run the same program native and composed on one network.

```c
/* Like put_nbi / atomic_nbi, delivered after every put and atomic issued earlier on this interface
   to the same peer. */
void put_nbi_fenced(shmemc_interface_t, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
                    const void *source, shmemc_memory_t source_memory, size_t bytes);
void atomic_nbi_fenced(shmemc_interface_t, shmemc_peer_t peer, const shmemc_key_t *key,
                       uint64_t offset, shmemc_atomic_op_t op, uint32_t width_bytes,
                       uint64_t operand, uint64_t compare, void *result,
                       shmemc_memory_t result_memory);

/* Put bytes, then update a 64-bit signal word at the same peer (signal_op SET or ADD); the update
   is visible only after the data is. */
void put_signal_nbi(shmemc_interface_t, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
                    const void *source, shmemc_memory_t source_memory, size_t bytes,
                    const shmemc_key_t *signal_key, uint64_t signal_offset,
                    shmemc_atomic_op_t signal_op, uint64_t signal_value);
```

| Function | Default when NULL | Admission test (native means cheaper than the default, measured) | How shmemlight uses it |
|---|---|---|---|
| `put_nbi_fenced`, `atomic_nbi_fenced` | the derived `fence_peer` (DESIGN.md 5.4), then the plain call; with `order` `PER_PEER` or `GLOBAL`, the plain call alone | a per-operation fence (libfabric `FI_FENCE`, a descriptor fence bit on the FPGA or Slingshot) that does not drain the queue the way a separate fence or flush does | `shmem_fence` becomes a fence-pending bit per peer, and the next put or atomic to that peer is the fenced form (a lazy fence); the flag of put-with-signal's default |
| `put_signal_nbi` | `put_nbi`, then `atomic_nbi_fenced` with `signal_op` on the signal word, through shmemlight's atomic path (native, derived or gated, DESIGN.md 5.5) | data and signal in one descriptor or one chained submission, with the order enforced by the NIC (a completion write after the data on an FPGA, Slingshot triggered operations, a software transport's handler applying both) | `shmem_put_signal` and `_nbi` (1.5), when the peer's put route is the heap's atomics transport; otherwise the default, across the two transports with shmemlight's cross-transport fence (duty 5) |

The caller's requirements are those of the plain calls: the local-buffer rule, the outstanding-operation limit (a put with signal counts as two operations), the range rules. A transport with `put_signal_nbi` supports both `SET` and `ADD` on 64-bit signal words, whatever its `atomic_ops_64` lists, as a listed atomic supports both its fetching and non-fetching forms; with only one, it does not provide the function. The signal word must be on a heap whose atomics go through this transport (duty 3), which is why shmemlight uses the native form only when the peer's put route and the heap's atomics transport are the same. A put whose source or signal word does not qualify uses the default.

**Extension clause 5. Fenced operations** (refines clause 3). A fenced put or atomic to a peer is delivered after every put and atomic issued earlier on the interface to that peer, and is ordered after the caller's earlier memory accesses, exactly as `fence_peer` followed by the plain call. It orders nothing to other peers and no get results, and it completes nothing.

**Extension clause 6. Put with signal** (refines clauses 2, 7, 13 and 15). The signal update is an atomic of this transport on the signal word: atomic against its other atomics there (clause 7), ordered after the caller's earlier memory accesses (clause 13), and read at the target as clause 15 says. Every byte of the put is visible at the target before the signal update is, whatever `order` says: a PE that observes the update through a wait, a test, `load` or an atomic then observes the data with plain loads. Both are remotely complete at a flush covering the peer; the source is reusable only then.

## 6. Cross-transport atomics (atomicity domains)
In the minimal layer a heap sends all its atomics through one transport (duty 3). To let two transports share a heap's atomics (for example shm carrying same-node atomics next to a NIC carrying the rest), the build file lists transport pairs whose atomics are mutually atomic on a memory kind:

`SHMEMC_COHERENT_ATOMICS(X)` with entries `X(kind, transport_a, transport_b)`, empty by default, written by whoever **measured** it. The name `cpu` stands for shmemlight's own CPU atomic instructions. Transports never set or see ids.

An **atomicity domain** is a connected group of listed transports (a transport alone by default). A domain is **usable** for a heap if for every ordered pair of images in it, **self included**, some transport in the domain that lists the kind in `atomic_kinds` is connected to the target; for a self-targeted pair, either the transport accepts atomics aimed at its own PE (the minimal rule for every transport that lists atomics) or the domain contains `cpu` for HOST memory, whose atomic instructions then serve self-targeted atomics. The second case needs a description field, added with this extension, that lets a transport say it cannot target its own PE. shmemlight picks the first usable domain in preference order, collectively; every atomic on the heap goes through a transport of that domain. None usable: no atomics.

**Extension clause 7. Atomics across transports** (refines clause 7). Atomics through two different transports are mutually atomic only if the build file lists the pair for that kind.

Why this matters: the memory model puts all atomics on one location in a single modification order, whatever mechanism performed them, so mixing mechanisms without declared coherence is a conformance bug. Measuring coherence on target hardware (shm vs NIC atomics on CXI host memory; NVLink vs NIC on GH-class nodes) is the open item that gates any entry.

## 7. Later extensions (reserved, not designed)
| Extension | Fallback | Admission test |
|---|---|---|
| strided put / get (1.4 iput / iget) | loop of put / get | hardware gather/scatter or descriptor chains |
| pointer access (1.4 shmem_ptr) | NULL | peer's memory is load/store-mapped (XPMEM, NVLink) |
| **chained operations** (an advisor's interest) | issue the operations with the fenced forms (section 5.1) or a flush between steps | a short dependent list (put then atomic, get then put) submitted to one interface and run without initiator involvement; Slingshot triggered operations and FPGA offload fit; put-with-signal is the length-2 case |
| **multi-device (multi-rail)** | one interface per PE; the transport picks its device, or stripes internally | at least a `device_list` function (devices and their locality) and an open input naming the device, so shmemlight can open one interface per device and stripe or pick by GPU affinity. All atomics aimed at one target PE go through one designated interface at that target, or striping breaks atomicity |
| device-side API | none | a path exists for a kernel to issue operations; contract after SC |
| per-operation completion objects, active messages, collective offload | flush / n/a / shmemlight builds | later |

Admission rule for any extension: fully specified over `(interface, peer, key, offset, ...)` with no shmemlight state; a stated fallback built from required operations; at least one transport measurably better; a contract card, with native and fallback passing the same card.

## 8. OpenSHMEM 2.0 -> shmemlight + shmemcore (from the slides and paragraph supplied by the project owner)
**The three-way split lands on three owners.** Communication groups (images) = shmemlight rank maps. Distinct symmetric heaps with their ordering and atomicity domains = shmemlight **spaces**, each with a heap, a route table and one atomicity domain. Execution paradigms and executor instances = **stations**, an extension of shmemcore (section 4). *Routes belong to a space (S, K, I); stations belong to an execution (E).*

| 2.0 slide complaint about the old scoping object | Station answer |
|---|---|
| borrows a CPU thread, cannot bind a GPU stream or enqueue an asynchronous timeline | a station is created with an explicit executor (lane + stream) |
| local, not collective, so cannot scope symmetric memory or participant groups | a station scopes neither; heaps and groups are realm state in shmemlight, created collectively there, while shmemcore calls stay local |
| hides resource limits (how many queue pairs?) | `max_stations` and `max_outstanding_ops` advertised; creation fails explicitly |

| 2.0 concept | Landing |
|---|---|
| Image | `my_peer` of an interface set plus the image-to-peer map in shmemlight |
| Realm S | space: heap `{kind, base, size, per-transport memory, per-peer (transport, key)}` + route table + atomicity domain |
| Realm K | memory kind of the space; also selects the candidate transports |
| Realm I | ordered image list in shmemlight; shmemcore never sees it |
| Executor, immediate / delegate | lane IMMEDIATE / STREAM (+ DEVICE later) |
| Station pool | N `station_create` calls per used transport under one executor |
| Worker | one thread's (or stream's) station set in a realm |
| **Partition realm** (change I, inherit E and K, new S) | new space: heap registered only on transports its routes use, **new route table and a new atomicity-domain choice**; reuses the parent's stations. A node-local partition under a world realm moves atomics from the NIC domain to the shm domain, with no coherence claim against the world space |
| **Kind realm** (change K, new S, keep I) | new space of the new kind: registration on transports serving that kind, new routes, new domain |
| **Execution realm** (change E, inherit S, K, I) | new executor, new stations per used transport; routes unchanged (they live in the space); independent ordering and completion (extension clause 4) |
| `_ap` (asynchronous progress) / `_lc` (local completion) / `_hr` (high rate) | nbi op without more-follows / blocking put or nbi + `flush_local` / nbi op with more-follows + `progress` |
| `quiet(realm, worker)`, `quiet_local`, `progress`, same-worker fence | flush fan-out over the worker's stations / `flush_local` / `progress` / fence |
| barrier completes the default worker only; sync does not complete data | flush on the default worker's stations + control synchronization; sync = control only |

## 9. Worked example: GH200-class nodes with NVLink domains and Slingshot
4 images per node (one per Grace + Hopper superchip), 4 nodes per NVLink domain (16 GPUs), Slingshot between racks.

| Transport | Memory kinds (local = remote) | Lanes | Completion | Atomics on | Reaches |
|---|---|---|---|---|---|
| shm | HOST | IMMEDIATE | ON_RETURN | HOST | same node |
| nvl | DEVICE | IMMEDIATE, STREAM (stream memcpy), DEVICE (load/store) | ON_FLUSH | DEVICE | same NVLink domain |
| cxi | HOST, DEVICE | IMMEDIATE (host DMA), STREAM (pre-staged triggered operations) | ON_FLUSH | HOST, DEVICE | everyone |

Preference: shm, nvl, cxi. Coherence list empty (nothing measured), so the domains are {shm}, {nvl}, {cxi}. Assumed, unverified: nvl atomics are coherent only among GPUs of one domain; cxi can register and DMA device memory; every transport accepts self-targeted atomics. With two or more racks:

| Space | Definition | Routes | Atomicity domain | Split routes? | Fence | Registered on |
|---|---|---|---|---|---|---|
| S0 | world realm, HOST | same node shm, else cxi | {cxi} ({shm} cannot reach all) | yes, but shm is ON_RETURN | cxi's own | shm + cxi |
| S1 | kind realm of S0, DEVICE | same domain nvl, else cxi | {cxi} ({nvl} cannot reach other racks) | yes: in-domain peers put via nvl, atomics via cxi | flush on nvl stations with unfinished operations | nvl + cxi |
| S2 (per rack) | partition of S1 by NVLink domain | nvl only | **{nvl}** (all pairs inside the rack, self included) | no | nvl's own | nvl only (no NIC registration); monomorphic, inlines |
| S1 / S2 stream | execution realms, STREAM lane | stations: nvl STREAM + cxi STREAM; nvl STREAM | as parent | as parent | as parent | n/a |

- With a single rack, {nvl} becomes usable for S1 and is selected automatically, so S2 equals S1: partitions matter exactly when a realm spans domains.
- A put followed by a flag atomic to an in-domain peer in S1 costs an nvl flush plus a NIC-loopback atomic on GPU memory; in S2 it costs a native NVLink fence plus an NVLink atomic. That gap is the argument for partition realms.
- In S1 and S2 the release at every atomic (clause 13) and the local part of fence and flush (clauses 3, 4) are GPU-cache flushes on DEVICE memory: the costs `RELAX_SYNC` and `RELAX_FENCE` exist to remove for users who order their own accesses. Unmeasured.
- Every STREAM operation on cxi consumes a pre-staged slot, so `max_outstanding_ops[STREAM]` bounds in-flight stream operations (the 256 figure is unverified; so is the assumption that a GPU cannot enqueue Slingshot descriptors).

## 10. Justification: forward compatibility with OpenSHMEM 2.0 and later auxiliary tiers
**Verdict: yes at the level of axes.**
- **Orthogonality.** The realm axes land on independent owners (section 8). Partition, kind and execution derivation use existing calls (register + key exchange for new spaces, `station_create` for new executors). Because shmemcore never sees realms, changes to inheritance or collective-creation rules do not touch it.
- **The split matches the slides' motivation.** The old scoping object conflated executor binding, participant scope and resource hiding; stations take only the first and make the third explicit; the second moved to realms.
- **Completion model.** Initiation + progress / local / remote = clauses 8 / 5 / 4; `_ap`, `_lc`, `_hr`, `flush_local`, `progress` map without residue. The relax options correspond to relaxations the follow-on branch already names.
- **Atomicity per space** (section 6) is what 2.0 partition realms need: a new space chooses its own domain with no coherence claim against world.
- **CUG '26 paper** (read directly): two spaces; fence / quiet MUST restore ordering and completion for GPU operations; "atomicity does not imply ordering"; host quiet gives completion and remote visibility but GPU visibility needs device synchronization (= extension clause 1); no GPU-initiated networking or GPU-only progress required (= lane sets, clause 8); stream-triggered host APIs and scoped quiet are Tier-2 (= STREAM lane, extension clauses 2-3).
- **Not covered:** collective matching rules, messages, per-operation completion objects, a richer error model, scoped quiet and GPU-driven progress (attach at the device-side API).
- **Risks:** the realm text is one paragraph plus slides; the follow-on branch may change names or semantics; if 2.0 needs hardware ordering between sibling realms, the core offers only flush + happens-before (a later station-ordering extension); STREAM blocking forms are undefined; DEVICE-lane contracts are unwritten; the flush costs (extension clause 3, clauses 12-13) are unmeasured.
- **Test of the claim:** extend the chaos transport with a STREAM lane; realm-derivation tests in `shmemvv-light` should pass without a core change.

## 11. Open decisions for the extensions
1. Coherence list: file format and location; measure on hardware before adding any entry.
2. DEVICE-lane contract: after SC (UCX BoF + GIC talks).
3. Whether `flush_local` also gets global / peer variants.
4. Whether to ship an optional stream-lane adapter (a host callback on the stream) for transports without a native stream lane.
5. Memory kinds beyond HOST and DEVICE (a build with both CUDA and HIP memory adds an enum value).
6. How to confirm the relax-option names if the follow-on branch changes.
7. When the 2.0 draft is available, re-derive section 8 from the text.
8. How a data call names a station: a variant of each data call that takes a station (as OpenSHMEM duplicates routines with a context argument), or a station parameter on every call (which changes the minimal signatures: an ABI bump). Decide when an extension needs more than one station per interface.
