# shmemlight notes (not part of shmemcore)

Status: **notes only.** shmemlight is the layer above shmemcore. Nothing here changes the transport contract; [DESIGN.md](DESIGN.md) sections 5.6 and 7 state what shmemcore assumes of it, and nothing more.

## Decided
- **Bounce pool.** Private to each PE, registered, never visible to the application. A fixed reservation made at start, never borrowed from free symmetric-heap space (every PE's symmetric allocator must decide identically, and a borrowed slot could still be in flight when a collective `shmem_malloc` needs it). If every slot is in flight, flush and recycle; do not allocate.
- **Symmetric heap.** One large registered region where the transport allows it (key exchanged once, one range compare to find a handle); one region per `shmem_malloc` is allowed (key exchange at each malloc, a region-table search per operation).
- **Operations aimed at this PE.** A put or get is a plain copy. Only an atomic goes through the atomics transport.

## Tests to write for shmemlight (`shmemvv-light`, staging)
- A put from a stack variable, from a registered buffer and from an inline-size buffer gives identical results.
- A get into an unregistered destination is filled when the flush completes; so is an atomic result.
- A buffer straddling two registered regions is staged.
- Bounce-pool exhaustion drains by flushing.

## Open
1. Bounce pool: slot size, slot count, and placement (a fixed tail of the single heap registration, or a small region of its own).
2. Registering the application's buffer on the fly (a registration cache) instead of copying through the bounce pool.
3. A heap larger than the transport can register: only the registered part is a remote target through that transport. How the heap is split into several registered regions, and how their keys are exchanged.
4. Where the preference order lives (a shmemlight build config is the recommendation).
5. Bring-up collectives: which minimal subset (barrier, sync, broadcast, reduce) the 1.4 test programs need.
