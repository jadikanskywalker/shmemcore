/*
 * shmemcore_derive.h -- each operation as if the transport had it. Header-only.
 *
 * A transport may leave out flush_global, flush_peer, fence_global, fence_peer and progress. The
 * functions here call the transport's own when it has one and derive it when it does not
 * (DESIGN.md 5.4). Every function takes the transport's table and description first. When those
 * are compile-time constants, the compiler picks native or derived (DESIGN.md 5.8).
 *
 * `active` records the peers that have had an operation since their last flush. It is needed only
 * when shmemc_needs_active_peers() is true for the transport; pass NULL otherwise.
 */
#ifndef SHMEMCORE_DERIVE_H
#define SHMEMCORE_DERIVE_H

#include <stddef.h>
#include <stdint.h>
#include "shmemcore.h"

#ifndef __GNUC__
#error "shmemcore_derive.h needs the GCC or Clang __atomic builtins"
#endif

/* ---- Active peers -------------------------------------------------------------------------- */
typedef struct {
  uint64_t     *bits;         /* one bit per peer; the storage belongs to the creator */
  shmemc_peer_t peer_count;
} shmemc_active_peers_t;

/* Words of storage that shmemc_active_peers_init needs. */
static inline size_t shmemc_active_peers_words(shmemc_peer_t peer_count) {
  return ((size_t) peer_count + 63u) / 64u;
}

static inline void shmemc_active_peers_init(shmemc_active_peers_t *active,
                                            shmemc_peer_t peer_count, uint64_t *storage) {
  size_t word;
  active->bits = storage;
  active->peer_count = peer_count;
  for (word = 0; word < shmemc_active_peers_words(peer_count); word++) storage[word] = 0;
}

static inline void shmemc_active_peers_mark(shmemc_active_peers_t *active, shmemc_peer_t peer) {
  active->bits[peer / 64u] |= (uint64_t) 1 << (peer % 64u);
}

static inline void shmemc_active_peers_clear(shmemc_active_peers_t *active, shmemc_peer_t peer) {
  active->bits[peer / 64u] &= ~((uint64_t) 1 << (peer % 64u));
}

static inline int shmemc_active_peers_test(const shmemc_active_peers_t *active,
                                           shmemc_peer_t peer) {
  return (int) ((active->bits[peer / 64u] >> (peer % 64u)) & 1u);
}

static inline void shmemc_active_peers_clear_all(shmemc_active_peers_t *active) {
  size_t word;
  for (word = 0; word < shmemc_active_peers_words(active->peer_count); word++) {
    active->bits[word] = 0;
  }
}

/* True when a derivation walks the active peers: a global flush made from peer flushes, or a
   global fence made from peer fences. */
static inline int shmemc_needs_active_peers(const shmemc_operations_t *ops,
                                            const shmemc_transport_description_t *description) {
  return ops->flush_global == NULL ||
         (ops->fence_global == NULL && ops->fence_peer != NULL &&
          description->order != SHMEMC_ORDER_GLOBAL);
}

/* The local part of a fence (clause 3): the caller's earlier accesses before later operations. */
static inline void shmemc_local_memory_barrier(void) {
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

/* ---- Flush --------------------------------------------------------------------------------- */
/* Flush one peer; with no flush_peer, flush everything. A bit stays set after WILL_CALL_BACK
   (the callback may not touch the record); that only makes a later fence or flush do extra
   work. */
static inline shmemc_flush_status_t shmemc_flush_peer(
    const shmemc_operations_t *ops, const shmemc_transport_description_t *description,
    shmemc_interface_t interface_handle, shmemc_active_peers_t *active, shmemc_peer_t peer,
    shmemc_callback_t callback, void *callback_argument) {
  shmemc_flush_status_t status;
  if (ops->flush_peer != NULL) {
    status = ops->flush_peer(interface_handle, peer, callback, callback_argument);
    if (status == SHMEMC_FLUSH_DONE && shmemc_needs_active_peers(ops, description)) {
      shmemc_active_peers_clear(active, peer);
    }
  } else {
    status = ops->flush_global(interface_handle, callback, callback_argument);
    if (status == SHMEMC_FLUSH_DONE && shmemc_needs_active_peers(ops, description)) {
      shmemc_active_peers_clear_all(active);
    }
  }
  return status;
}

/* Flush every peer; with no flush_global, poll flush_peer on each active peer. The polling form
   passes no callback, so it returns DONE or CALL_AGAIN and never WILL_CALL_BACK. */
static inline shmemc_flush_status_t shmemc_flush_global(
    const shmemc_operations_t *ops, const shmemc_transport_description_t *description,
    shmemc_interface_t interface_handle, shmemc_active_peers_t *active,
    shmemc_callback_t callback, void *callback_argument) {
  shmemc_flush_status_t status = SHMEMC_FLUSH_DONE;
  size_t word;
  if (ops->flush_global != NULL) {
    status = ops->flush_global(interface_handle, callback, callback_argument);
    if (status == SHMEMC_FLUSH_DONE && shmemc_needs_active_peers(ops, description)) {
      shmemc_active_peers_clear_all(active);
    }
    return status;
  }
  for (word = 0; word < shmemc_active_peers_words(active->peer_count); word++) {
    uint64_t pending = active->bits[word];
    unsigned bit;
    for (bit = 0; pending != 0; bit++, pending >>= 1) {
      shmemc_peer_t peer;
      if ((pending & 1u) == 0) continue;
      peer = (shmemc_peer_t) (word * 64u + bit);
      if (ops->flush_peer(interface_handle, peer, NULL, NULL) == SHMEMC_FLUSH_DONE) {
        shmemc_active_peers_clear(active, peer);
      } else {
        status = SHMEMC_FLUSH_CALL_AGAIN;
      }
    }
  }
  return status;
}

/* A flush callback that records completion in the int its argument points to. */
static inline void shmemc_flush_flag_callback(void *argument) {
  __atomic_store_n((int *) argument, 1, __ATOMIC_RELEASE);
}

/* Wait for the flag to be set, calling progress meanwhile if the transport needs it. */
static inline void shmemc_wait_for_flush_flag(const shmemc_operations_t *ops,
                                              const shmemc_transport_description_t *description,
                                              shmemc_interface_t interface_handle, int *flag) {
  while (!__atomic_load_n(flag, __ATOMIC_ACQUIRE)) {
    if (description->progress == SHMEMC_PROGRESS_CALLER && ops->progress != NULL) {
      ops->progress(interface_handle);
    }
  }
}

/* Blocking forms: flush, then return only when it is complete. Used by derived fences. */
static inline void shmemc_flush_peer_blocking(
    const shmemc_operations_t *ops, const shmemc_transport_description_t *description,
    shmemc_interface_t interface_handle, shmemc_active_peers_t *active, shmemc_peer_t peer) {
  int flag = 0;
  for (;;) {
    shmemc_flush_status_t status = shmemc_flush_peer(ops, description, interface_handle, active,
                                                     peer, shmemc_flush_flag_callback, &flag);
    if (status == SHMEMC_FLUSH_DONE) return;
    if (status == SHMEMC_FLUSH_WILL_CALL_BACK) {
      shmemc_wait_for_flush_flag(ops, description, interface_handle, &flag);
      return;
    }
  }
}

static inline void shmemc_flush_global_blocking(
    const shmemc_operations_t *ops, const shmemc_transport_description_t *description,
    shmemc_interface_t interface_handle, shmemc_active_peers_t *active) {
  int flag = 0;
  for (;;) {
    shmemc_flush_status_t status = shmemc_flush_global(ops, description, interface_handle, active,
                                                       shmemc_flush_flag_callback, &flag);
    if (status == SHMEMC_FLUSH_DONE) return;
    if (status == SHMEMC_FLUSH_WILL_CALL_BACK) {
      shmemc_wait_for_flush_flag(ops, description, interface_handle, &flag);
      return;
    }
  }
}

/* ---- Fence --------------------------------------------------------------------------------- */
/* Without a native fence_peer: ORDER_NONE flushes the peer; ORDER_PER_PEER and ORDER_GLOBAL have
   nothing to do on the network. The local memory barrier always remains. */
static inline void shmemc_fence_peer(
    const shmemc_operations_t *ops, const shmemc_transport_description_t *description,
    shmemc_interface_t interface_handle, shmemc_active_peers_t *active, shmemc_peer_t peer) {
  if (ops->fence_peer != NULL) {
    ops->fence_peer(interface_handle, peer);      /* a native fence orders the caller's accesses */
    return;
  }
  if (description->order == SHMEMC_ORDER_NONE) {
    shmemc_flush_peer_blocking(ops, description, interface_handle, active, peer);
  }
  shmemc_local_memory_barrier();
}

/* Without a native fence_global: ORDER_GLOBAL has nothing to do; otherwise fence every active
   peer with the native fence_peer; with none, ORDER_NONE flushes everything, and ORDER_PER_PEER
   has nothing to do. The local memory barrier always remains. */
static inline void shmemc_fence_global(
    const shmemc_operations_t *ops, const shmemc_transport_description_t *description,
    shmemc_interface_t interface_handle, shmemc_active_peers_t *active) {
  size_t word;
  if (ops->fence_global != NULL) {
    ops->fence_global(interface_handle);
    return;
  }
  if (description->order != SHMEMC_ORDER_GLOBAL) {
    if (ops->fence_peer != NULL) {
      for (word = 0; word < shmemc_active_peers_words(active->peer_count); word++) {
        uint64_t pending = active->bits[word];
        unsigned bit;
        for (bit = 0; pending != 0; bit++, pending >>= 1) {
          if ((pending & 1u) == 0) continue;
          ops->fence_peer(interface_handle, (shmemc_peer_t) (word * 64u + bit));
        }
      }
    } else if (description->order == SHMEMC_ORDER_NONE) {
      shmemc_flush_global_blocking(ops, description, interface_handle, active);
    }
  }
  shmemc_local_memory_barrier();
}

/* ---- Data calls and progress --------------------------------------------------------------- */
/* The transport's own call, after recording the peer when a derivation will need it. */
static inline void shmemc_put_nbi(
    const shmemc_operations_t *ops, const shmemc_transport_description_t *description,
    shmemc_interface_t interface_handle, shmemc_active_peers_t *active, shmemc_peer_t peer,
    const shmemc_key_t *key, uint64_t offset, const void *source, shmemc_memory_t source_memory,
    size_t bytes) {
  if (shmemc_needs_active_peers(ops, description)) shmemc_active_peers_mark(active, peer);
  ops->put_nbi(interface_handle, peer, key, offset, source, source_memory, bytes);
}

static inline void shmemc_get_nbi(
    const shmemc_operations_t *ops, const shmemc_transport_description_t *description,
    shmemc_interface_t interface_handle, shmemc_active_peers_t *active, shmemc_peer_t peer,
    const shmemc_key_t *key, uint64_t offset, void *destination,
    shmemc_memory_t destination_memory, size_t bytes) {
  if (shmemc_needs_active_peers(ops, description)) shmemc_active_peers_mark(active, peer);
  ops->get_nbi(interface_handle, peer, key, offset, destination, destination_memory, bytes);
}

static inline void shmemc_atomic_nbi(
    const shmemc_operations_t *ops, const shmemc_transport_description_t *description,
    shmemc_interface_t interface_handle, shmemc_active_peers_t *active, shmemc_peer_t peer,
    const shmemc_key_t *key, uint64_t offset, shmemc_atomic_op_t op, uint32_t width_bytes,
    uint64_t operand, uint64_t compare, void *result, shmemc_memory_t result_memory) {
  if (shmemc_needs_active_peers(ops, description)) shmemc_active_peers_mark(active, peer);
  ops->atomic_nbi(interface_handle, peer, key, offset, op, width_bytes, operand, compare, result,
                  result_memory);
}

/* Read a word of this PE's own memory that the transport's atomics may write (clause 15): the
   transport's load when it has one, else an aligned CPU atomic load with acquire ordering.
   width_bytes is 1, 2, 4 or 8, and address is naturally aligned. */
static inline uint64_t shmemc_load(const shmemc_operations_t *ops,
                                   shmemc_interface_t interface_handle, shmemc_memory_t memory,
                                   const void *address, uint32_t width_bytes) {
  if (ops->load != NULL) return ops->load(interface_handle, memory, address, width_bytes);
  switch (width_bytes) {
    case 1: return __atomic_load_n((const uint8_t *) address, __ATOMIC_ACQUIRE);
    case 2: return __atomic_load_n((const uint16_t *) address, __ATOMIC_ACQUIRE);
    case 4: return __atomic_load_n((const uint32_t *) address, __ATOMIC_ACQUIRE);
    default: return __atomic_load_n((const uint64_t *) address, __ATOMIC_ACQUIRE);
  }
}

/* A no-op for a transport whose hardware makes progress. */
static inline void shmemc_progress(const shmemc_operations_t *ops,
                                   const shmemc_transport_description_t *description,
                                   shmemc_interface_t interface_handle) {
  (void) description;
  if (ops->progress != NULL) ops->progress(interface_handle);
}

#endif /* SHMEMCORE_DERIVE_H */
