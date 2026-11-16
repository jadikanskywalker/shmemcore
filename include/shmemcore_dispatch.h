/*
 * shmemcore_dispatch.h -- the transports built into one program, and calls that reach them.
 * shmemlight includes this header; a transport never does (see shmemcore.h).
 *
 * The build defines the list once, in preference order, as X-macro entries:
 *     -D'SHMEMC_TRANSPORTS(X)=X(shm) X(cxi)'
 * From it this header makes the id enum, the extern declarations of each transport's two
 * constants, and three ways to call a transport (DESIGN.md 5.8):
 *   SHMEMC_CALL(shm, put_nbi, ...)        transport known at compile time
 *   shmemc_put_nbi_by_id(id, ...)         transport chosen at run time: a switch, one arm per
 *                                         transport, each arm a call of the first kind
 *   shmemc_operations_of(id)              the table itself, for set-up calls
 * Every call goes through shmemcore_derive.h, so a missing flush, fence or progress is derived.
 */
#ifndef SHMEMCORE_DISPATCH_H
#define SHMEMCORE_DISPATCH_H

#include <assert.h>
#include "shmemcore.h"
#include "shmemcore_derive.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Empty by default: a program with no transports listed has none. */
#ifndef SHMEMC_TRANSPORTS
#define SHMEMC_TRANSPORTS(X)
#endif

#define SHMEMC_TRANSPORT_ID_ENTRY_(name) SHMEMC_TRANSPORT_##name,
typedef enum {
  SHMEMC_TRANSPORTS(SHMEMC_TRANSPORT_ID_ENTRY_)
  SHMEMC_TRANSPORT_COUNT    /* number of transports in this program; not a transport */
} shmemc_transport_id_t;
#undef SHMEMC_TRANSPORT_ID_ENTRY_

/* Each listed transport exports these two constants. */
#define SHMEMC_DECLARE_TRANSPORT_(name)                                                      \
  extern const shmemc_transport_description_t shmemc_##name##_description;                   \
  extern const shmemc_operations_t shmemc_##name##_operations;
SHMEMC_TRANSPORTS(SHMEMC_DECLARE_TRANSPORT_)
#undef SHMEMC_DECLARE_TRANSPORT_

/* Call `operation` (a shmemcore_derive.h function without its shmemc_ prefix) on the transport
   named `transport`. With the table visible to the compiler this is a direct call. */
#define SHMEMC_CALL(transport, operation, ...)                                               \
  shmemc_##operation(&shmemc_##transport##_operations, &shmemc_##transport##_description,    \
                     __VA_ARGS__)

/* A transport id that is not in the list is a bug in the caller. */
#define SHMEMC_INVALID_TRANSPORT_() assert(!"transport id is not in SHMEMC_TRANSPORTS")

/* ---- Tables by id -------------------------------------------------------------------------- */
#define SHMEMC_ARM_OPERATIONS_(name) \
  case SHMEMC_TRANSPORT_##name: return &shmemc_##name##_operations;
static inline const shmemc_operations_t *shmemc_operations_of(shmemc_transport_id_t id) {
  switch (id) {
    SHMEMC_TRANSPORTS(SHMEMC_ARM_OPERATIONS_)
    case SHMEMC_TRANSPORT_COUNT: break;
  }
  SHMEMC_INVALID_TRANSPORT_();
  return NULL;
}
#undef SHMEMC_ARM_OPERATIONS_

#define SHMEMC_ARM_DESCRIPTION_(name) \
  case SHMEMC_TRANSPORT_##name: return &shmemc_##name##_description;
static inline const shmemc_transport_description_t *shmemc_description_of(
    shmemc_transport_id_t id) {
  switch (id) {
    SHMEMC_TRANSPORTS(SHMEMC_ARM_DESCRIPTION_)
    case SHMEMC_TRANSPORT_COUNT: break;
  }
  SHMEMC_INVALID_TRANSPORT_();
  return NULL;
}
#undef SHMEMC_ARM_DESCRIPTION_

/* ---- Calls by id --------------------------------------------------------------------------- */
#define SHMEMC_ARM_PUT_NBI_(name)                                                            \
  case SHMEMC_TRANSPORT_##name:                                                              \
    SHMEMC_CALL(name, put_nbi, interface_handle, active, peer, key, offset, source,          \
                source_memory, bytes);                                                       \
    return;
static inline void shmemc_put_nbi_by_id(
    shmemc_transport_id_t id, shmemc_interface_t interface_handle, shmemc_active_peers_t *active,
    shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset, const void *source,
    shmemc_memory_t source_memory, size_t bytes) {
  switch (id) {
    SHMEMC_TRANSPORTS(SHMEMC_ARM_PUT_NBI_)
    case SHMEMC_TRANSPORT_COUNT: break;
  }
  SHMEMC_INVALID_TRANSPORT_();
  (void) interface_handle; (void) active; (void) peer; (void) key; (void) offset; (void) source;
  (void) source_memory; (void) bytes;
}
#undef SHMEMC_ARM_PUT_NBI_

#define SHMEMC_ARM_GET_NBI_(name)                                                            \
  case SHMEMC_TRANSPORT_##name:                                                              \
    SHMEMC_CALL(name, get_nbi, interface_handle, active, peer, key, offset, destination,     \
                destination_memory, bytes);                                                  \
    return;
static inline void shmemc_get_nbi_by_id(
    shmemc_transport_id_t id, shmemc_interface_t interface_handle, shmemc_active_peers_t *active,
    shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset, void *destination,
    shmemc_memory_t destination_memory, size_t bytes) {
  switch (id) {
    SHMEMC_TRANSPORTS(SHMEMC_ARM_GET_NBI_)
    case SHMEMC_TRANSPORT_COUNT: break;
  }
  SHMEMC_INVALID_TRANSPORT_();
  (void) interface_handle; (void) active; (void) peer; (void) key; (void) offset;
  (void) destination; (void) destination_memory; (void) bytes;
}
#undef SHMEMC_ARM_GET_NBI_

#define SHMEMC_ARM_ATOMIC_NBI_(name)                                                         \
  case SHMEMC_TRANSPORT_##name:                                                              \
    SHMEMC_CALL(name, atomic_nbi, interface_handle, active, peer, key, offset, op,           \
                width_bytes, operand, compare, result, result_memory);                       \
    return;
static inline void shmemc_atomic_nbi_by_id(
    shmemc_transport_id_t id, shmemc_interface_t interface_handle, shmemc_active_peers_t *active,
    shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset, shmemc_atomic_op_t op,
    uint32_t width_bytes, uint64_t operand, uint64_t compare, void *result,
    shmemc_memory_t result_memory) {
  switch (id) {
    SHMEMC_TRANSPORTS(SHMEMC_ARM_ATOMIC_NBI_)
    case SHMEMC_TRANSPORT_COUNT: break;
  }
  SHMEMC_INVALID_TRANSPORT_();
  (void) interface_handle; (void) active; (void) peer; (void) key; (void) offset; (void) op;
  (void) width_bytes; (void) operand; (void) compare; (void) result; (void) result_memory;
}
#undef SHMEMC_ARM_ATOMIC_NBI_

#define SHMEMC_ARM_FLUSH_GLOBAL_(name)                                                       \
  case SHMEMC_TRANSPORT_##name:                                                              \
    return SHMEMC_CALL(name, flush_global, interface_handle, active, callback,               \
                       callback_argument);
static inline shmemc_flush_status_t shmemc_flush_global_by_id(
    shmemc_transport_id_t id, shmemc_interface_t interface_handle, shmemc_active_peers_t *active,
    shmemc_callback_t callback, void *callback_argument) {
  switch (id) {
    SHMEMC_TRANSPORTS(SHMEMC_ARM_FLUSH_GLOBAL_)
    case SHMEMC_TRANSPORT_COUNT: break;
  }
  SHMEMC_INVALID_TRANSPORT_();
  (void) interface_handle; (void) active; (void) callback; (void) callback_argument;
  return SHMEMC_FLUSH_DONE;
}
#undef SHMEMC_ARM_FLUSH_GLOBAL_

#define SHMEMC_ARM_FLUSH_PEER_(name)                                                         \
  case SHMEMC_TRANSPORT_##name:                                                              \
    return SHMEMC_CALL(name, flush_peer, interface_handle, active, peer, callback,           \
                       callback_argument);
static inline shmemc_flush_status_t shmemc_flush_peer_by_id(
    shmemc_transport_id_t id, shmemc_interface_t interface_handle, shmemc_active_peers_t *active,
    shmemc_peer_t peer, shmemc_callback_t callback, void *callback_argument) {
  switch (id) {
    SHMEMC_TRANSPORTS(SHMEMC_ARM_FLUSH_PEER_)
    case SHMEMC_TRANSPORT_COUNT: break;
  }
  SHMEMC_INVALID_TRANSPORT_();
  (void) interface_handle; (void) active; (void) peer; (void) callback; (void) callback_argument;
  return SHMEMC_FLUSH_DONE;
}
#undef SHMEMC_ARM_FLUSH_PEER_

#define SHMEMC_ARM_FENCE_GLOBAL_(name)                                                       \
  case SHMEMC_TRANSPORT_##name:                                                              \
    SHMEMC_CALL(name, fence_global, interface_handle, active);                               \
    return;
static inline void shmemc_fence_global_by_id(
    shmemc_transport_id_t id, shmemc_interface_t interface_handle,
    shmemc_active_peers_t *active) {
  switch (id) {
    SHMEMC_TRANSPORTS(SHMEMC_ARM_FENCE_GLOBAL_)
    case SHMEMC_TRANSPORT_COUNT: break;
  }
  SHMEMC_INVALID_TRANSPORT_();
  (void) interface_handle; (void) active;
}
#undef SHMEMC_ARM_FENCE_GLOBAL_

#define SHMEMC_ARM_FENCE_PEER_(name)                                                         \
  case SHMEMC_TRANSPORT_##name:                                                              \
    SHMEMC_CALL(name, fence_peer, interface_handle, active, peer);                           \
    return;
static inline void shmemc_fence_peer_by_id(
    shmemc_transport_id_t id, shmemc_interface_t interface_handle, shmemc_active_peers_t *active,
    shmemc_peer_t peer) {
  switch (id) {
    SHMEMC_TRANSPORTS(SHMEMC_ARM_FENCE_PEER_)
    case SHMEMC_TRANSPORT_COUNT: break;
  }
  SHMEMC_INVALID_TRANSPORT_();
  (void) interface_handle; (void) active; (void) peer;
}
#undef SHMEMC_ARM_FENCE_PEER_

#define SHMEMC_ARM_PROGRESS_(name)                                                           \
  case SHMEMC_TRANSPORT_##name:                                                              \
    SHMEMC_CALL(name, progress, interface_handle);                                           \
    return;
static inline void shmemc_progress_by_id(shmemc_transport_id_t id,
                                         shmemc_interface_t interface_handle) {
  switch (id) {
    SHMEMC_TRANSPORTS(SHMEMC_ARM_PROGRESS_)
    case SHMEMC_TRANSPORT_COUNT: break;
  }
  SHMEMC_INVALID_TRANSPORT_();
  (void) interface_handle;
}
#undef SHMEMC_ARM_PROGRESS_

#ifdef __cplusplus
}
#endif

#endif /* SHMEMCORE_DISPATCH_H */
