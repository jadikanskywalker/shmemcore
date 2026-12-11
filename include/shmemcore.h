/*
 * shmemcore.h -- the minimal contract between a network and an OpenSHMEM 1.4 implementation.
 *
 * A network implementer writes a "transport": a description (answers to a few questions) and an
 * operations table (a few functions). Everything above it (symmetric heap, routing, bootstrap,
 * staging, barriers) is the layer above, shmemlight. DESIGN.md defines the contract; a "clause"
 * below refers to it. What is not needed for 1.4 put, get, atomics, fence and flush is in
 * EXTENSIONS.md.
 *
 *   peer       dense number naming a PE that can be the target of an operation
 *   transport  one network implementation (shm, cxi, fpga)
 *   interface  one PE's running instance of a transport
 *   address    opaque bytes telling peers how to reach an interface
 *   key        opaque bytes telling peers how to access registered memory
 *   memory     the transport's handle for registered memory (the local half of a registration)
 */
#ifndef SHMEMCORE_H
#define SHMEMCORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHMEMC_ABI_VERSION 2

/* ---- Results ------------------------------------------------------------------------------- */
typedef enum {
  SHMEMC_OK = 0,
  SHMEMC_ERR_UNREACHABLE,   /* this transport cannot reach that peer (try another) */
  SHMEMC_ERR_UNSUPPORTED,   /* not supported by this transport */
  SHMEMC_ERR_NO_RESOURCES,  /* out of registrations or memory; free something and retry */
  SHMEMC_ERR_INVALID        /* bad argument */
} shmemc_result_t;

/* ---- Peers, addresses, keys ---------------------------------------------------------------- */
typedef uint32_t shmemc_peer_t;    /* dense index 0..peer_count-1 */

/* Opaque bytes whose sizes the transport declares (address_bytes, key_bytes). shmemlight stores
   them 8-byte aligned and never looks inside. */
typedef uint8_t shmemc_address_t;  /* address_bytes bytes */
typedef uint8_t shmemc_key_t;      /* key_bytes bytes */

/* The key of a transport with no memory_register; shmemlight fills it in. Host byte order. */
typedef struct {
  uint64_t base;                   /* start of the region at its owner */
  uint64_t length;                 /* size of the region in bytes */
} shmemc_default_key_t;

/* ---- Handles ------------------------------------------------------------------------------- */
typedef struct shmemc_interface *shmemc_interface_t;
typedef struct shmemc_memory    *shmemc_memory_t;   /* registered memory; made by memory_register */

/* ---- Operation arguments ------------------------------------------------------------------- */
typedef enum {
  SHMEMC_ATOMIC_FETCH,         /* result = *target */
  SHMEMC_ATOMIC_SET,           /* *target = operand */
  SHMEMC_ATOMIC_SWAP,          /* result = *target; *target = operand */
  SHMEMC_ATOMIC_COMPARE_SWAP,  /* result = *target; if (*target == compare) *target = operand */
  SHMEMC_ATOMIC_ADD,           /* *target += operand (result = old value, if wanted) */
  SHMEMC_ATOMIC_AND,           /* *target &= operand */
  SHMEMC_ATOMIC_OR,            /* *target |= operand */
  SHMEMC_ATOMIC_XOR            /* *target ^= operand */
} shmemc_atomic_op_t;

typedef uint32_t shmemc_atomic_op_set_t;   /* a set of atomic operations; combine with | */
#define SHMEMC_ATOMIC_OPS_NONE          0u
#define SHMEMC_ATOMIC_OPS_FETCH         (1u << SHMEMC_ATOMIC_FETCH)
#define SHMEMC_ATOMIC_OPS_SET           (1u << SHMEMC_ATOMIC_SET)
#define SHMEMC_ATOMIC_OPS_SWAP          (1u << SHMEMC_ATOMIC_SWAP)
#define SHMEMC_ATOMIC_OPS_COMPARE_SWAP  (1u << SHMEMC_ATOMIC_COMPARE_SWAP)
#define SHMEMC_ATOMIC_OPS_ADD           (1u << SHMEMC_ATOMIC_ADD)
#define SHMEMC_ATOMIC_OPS_AND           (1u << SHMEMC_ATOMIC_AND)
#define SHMEMC_ATOMIC_OPS_OR            (1u << SHMEMC_ATOMIC_OR)
#define SHMEMC_ATOMIC_OPS_XOR           (1u << SHMEMC_ATOMIC_XOR)

/* ---- Flush results ------------------------------------------------------------------------- */
typedef enum {
  SHMEMC_FLUSH_DONE = 0,        /* complete; the callback is not used */
  SHMEMC_FLUSH_WILL_CALL_BACK,  /* pending; the transport calls the callback when complete */
  SHMEMC_FLUSH_CALL_AGAIN       /* pending; call flush again until DONE */
} shmemc_flush_status_t;

/* May run on any thread, even before flush returns. It only sets a flag; it never calls the
   transport. */
typedef void (*shmemc_callback_t)(void *argument);

/* ---- Description: the questions a transport answers ---------------------------------------- */

/* 1. Memory: what the transport can do. A set; combine with |. */
typedef uint32_t shmemc_memory_support_t;
#define SHMEMC_MEMORY_NONE          0u    /* neither: any CPU memory is used as it is */
#define SHMEMC_MEMORY_CAN_REGISTER  0x1u  /* registers memory the caller already has (e.g. a NIC) */
#define SHMEMC_MEMORY_CAN_ALLOCATE  0x2u  /* allocates memory itself, where it likes (e.g. device-
                                             attached coherent memory) */
#define SHMEMC_MEMORY_LOCAL_ANY     0x4u  /* with CAN_REGISTER or CAN_ALLOCATE: only remote targets
                                             need registering; any CPU address is a valid local
                                             buffer with a NULL handle (e.g. XPMEM, implicit ODP) */

/* 2. Addressing is answered by the operations table: one address for every peer, from open,
   unless the transport has peer_address (one address per peer, for connected transports). */

/* 3. Delivery order of puts and atomics issued on one interface. "In order" means visibility in
   target memory: every byte of an earlier put or atomic is visible at the target before any byte
   of a later one. It is the promise a fence makes, and a missing fence relies on it. In-order
   completion with out-of-order placement (packet spraying, direct data placement) is NONE. */
typedef enum {
  SHMEMC_ORDER_NONE = 0,  /* unordered; fences do real work */
  SHMEMC_ORDER_PER_PEER,  /* visible in issue order at each peer; missing fence_peer is a no-op */
  SHMEMC_ORDER_GLOBAL     /* visible in issue order at all peers; every missing fence is a no-op */
} shmemc_order_t;

/* 4. Progress is answered by the operations table: the transport advances its own operations,
   unless it has progress, which shmemlight then calls regularly, inside every wait included. */

typedef struct {
  uint32_t    abi_version;          /* SHMEMC_ABI_VERSION */
  const char *name;                 /* REQUIRED, e.g. "cxi" */
  size_t      max_transfer_bytes;   /* REQUIRED: largest put or get in one call */

  /* memory */
  shmemc_memory_support_t memory_support;  /* zero: NONE */
  size_t key_bytes;                 /* size of shmemc_key_t; REQUIRED if memory_support != NONE */
  size_t memory_alignment;          /* alignment of registered memory (0 = none) */
  size_t max_inline_bytes;          /* largest put source read from unregistered memory */

  /* addressing */
  size_t address_bytes;             /* size of shmemc_address_t; REQUIRED */

  shmemc_order_t    order;          /* zero: NONE */

  /* Most puts, gets and atomics outstanding on one interface between flushes (zero = no limit).
     shmemlight flushes before it would issue one more, so a transport with a fixed queue never
     waits inside a data call. Each piece of a split operation counts as one. */
  size_t max_outstanding_operations;

  /* atomics; a transport that lists any also accepts atomics aimed at its own PE.
     A width is listed only if its atomics touch exactly width_bytes at the target (native, or
     masked). A 32-bit operation done as a 64-bit compare-and-swap on the containing word is not
     atomic against plain stores to the neighbouring bytes, so it is never listed or derived. */
  /* A width listed at all includes COMPARE_SWAP, SWAP or ADD: one step that reads and writes, from
     which shmemlight builds the lock of its gated fallback (DESIGN.md 5.5). */
  shmemc_atomic_op_set_t atomic_ops_32;    /* native operations; zero = none */
  shmemc_atomic_op_set_t atomic_ops_64;    /* native operations; zero = none */
} shmemc_transport_description_t;
/* Every field not marked REQUIRED defaults to zero. */

/* ---- Operations table ---------------------------------------------------------------------- */
typedef struct {
  shmemc_peer_t my_peer;            /* this PE's peer number */
  uint32_t      peer_count;         /* number of peers, this PE included */
  /* Supplied by caller. The transport calls it on an unrecoverable error that its void calls
     cannot report (e.g. dead network). It ends the job. */
  void (*on_fatal_error)(shmemc_interface_t, const char *message);
} shmemc_open_options_t;

/* Local buffers (put source, get destination, atomic result) are an address plus a memory handle,
   depending on the memory support:
     NONE                 the handle is always NULL; any CPU address works
     REGISTER/ALLOCATE
        handle non-NULL   the whole buffer lies in memory registered with this interface
        handle NULL       for a put source of at most max_inline_bytes; read it during the call
        handle NULL       with LOCAL_ANY: any CPU address, any size, in use until the flush (a put
                          source of at most max_inline_bytes is still read during the call)
   Without LOCAL_ANY, a REGISTER/ALLOCATE transport never receives a non-registered local buffer
   other than an inline put source. No transport ever receives a non-registered remote target. */

/* A transport named <name> exports `const shmemc_transport_description_t
   shmemc_<name>_description` and `const shmemc_operations_t shmemc_<name>_operations`.
   One line per function says what it is for; API.md has each function's contract. */
typedef struct shmemc_operations {
  /* ---- Required ---- */

  /* Open the device; make the interface; return this PE's address. */
  shmemc_result_t (*open)(const shmemc_open_options_t *options, shmemc_interface_t *interface_out,
                          shmemc_address_t *my_address);

  /* Record how to reach a peer. Local only. */
  shmemc_result_t (*peer_connect)(shmemc_interface_t, shmemc_peer_t peer,
                                  const shmemc_address_t *address);

  /* Start a put or a get; it completes at a flush. */
  void (*put_nbi)(shmemc_interface_t, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
                  const void *source, shmemc_memory_t source_memory, size_t bytes);
  void (*get_nbi)(shmemc_interface_t, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
                  void *destination, shmemc_memory_t destination_memory, size_t bytes);

  /* Complete every earlier operation (all peers, or one peer). At least one is required. Once a
     flush is complete, no operation it covers has any further effect at the target or on its
     local buffers (no late duplicate or replay). */
  shmemc_flush_status_t (*flush_global)(shmemc_interface_t, shmemc_callback_t callback,
                                        void *callback_argument);
  shmemc_flush_status_t (*flush_peer)(shmemc_interface_t, shmemc_peer_t peer,
                                      shmemc_callback_t callback, void *callback_argument);

  /* ---- Required when the description indicates so ---- */

  /* memory_support not NONE: register or allocate memory; return its handle and key. region is
     shmemlight's number for it, the same at every PE: a key built from it, and from nothing that
     differs between PEs, is the same bytes everywhere, and shmemlight then stores it once. */
  shmemc_result_t (*memory_register)(shmemc_interface_t, uint32_t region, size_t bytes,
                                     void **address, shmemc_memory_t *memory_out,
                                     shmemc_key_t *key_out);

  /* An atomic_ops set not NONE: start an atomic; it completes at a flush. */
  void (*atomic_nbi)(shmemc_interface_t, shmemc_peer_t peer, const shmemc_key_t *key,
                     uint64_t offset, shmemc_atomic_op_t op, uint32_t width_bytes,
                     uint64_t operand, uint64_t compare, void *result,
                     shmemc_memory_t result_memory);

  /* ---- Optional: NULL means the specified default (API.md, DESIGN.md 5) ---- */

  /* Present: addresses are per peer, and this makes the one this PE gives to `peer`; open's
     my_address is then unused. NULL: open returns one address for every peer. */
  shmemc_result_t (*peer_address)(shmemc_interface_t, shmemc_peer_t peer,
                                  shmemc_address_t *address_out);

  /* Present: operations advance only inside calls, and shmemlight calls this regularly, inside
     every wait included. NULL: the transport advances its own operations. */
  void (*progress)(shmemc_interface_t);

  /* Release everything this interface holds. */
  void (*close)(shmemc_interface_t);

  /* Undo one memory_register. */
  void (*memory_release)(shmemc_interface_t, shmemc_memory_t memory);

  /* Make a peer's key usable (attach, open, load). */
  shmemc_result_t (*key_prepare)(shmemc_interface_t, shmemc_peer_t peer, shmemc_key_t *key);

  /* Undo key_prepare. */
  void (*key_release)(shmemc_interface_t, shmemc_peer_t peer, shmemc_key_t *key);

  /* Order earlier puts and atomics before later ones (all peers, or one peer). */
  void (*fence_global)(shmemc_interface_t);
  void (*fence_peer)(shmemc_interface_t, shmemc_peer_t peer);

  /* Read a word of this PE's own memory that this transport's atomics may write, coherently
     with them (clause 15). Local only; never waits for the network. For a transport whose
     atomic results are not visible to the CPU's aligned atomic loads (an atomic unit that
     caches values in the device, say). NULL: they are, and shmemlight reads with CPU loads. */
  uint64_t (*load)(shmemc_interface_t, shmemc_memory_t memory, const void *address,
                   uint32_t width_bytes);
} shmemc_operations_t;

/* ---- Is a transport complete? -------------------------------------------------------------- */
/* 1 if the table provides everything the description promises, else 0. Run once per transport at
   start-up and in the conformance tests. */
static inline int shmemc_transport_is_complete(const shmemc_transport_description_t *description,
                                               const shmemc_operations_t *operations) {
  if (description == NULL || operations == NULL) return 0;
  if (description->abi_version != SHMEMC_ABI_VERSION) return 0;
  if (description->name == NULL || description->max_transfer_bytes == 0) return 0;
  if (description->address_bytes == 0) return 0;
  if (operations->open == NULL || operations->peer_connect == NULL) return 0;
  if (operations->put_nbi == NULL || operations->get_nbi == NULL) return 0;
  if (operations->flush_global == NULL && operations->flush_peer == NULL) return 0;
  if (description->memory_support != SHMEMC_MEMORY_NONE &&
      (operations->memory_register == NULL || description->key_bytes == 0)) {
    return 0;
  }
  if ((description->memory_support & SHMEMC_MEMORY_LOCAL_ANY) != 0 &&
      (description->memory_support &
       (SHMEMC_MEMORY_CAN_REGISTER | SHMEMC_MEMORY_CAN_ALLOCATE)) == 0) {
    return 0;   /* LOCAL_ANY alone says nothing: with no registration every buffer is local-any */
  }
  if (description->atomic_ops_32 != SHMEMC_ATOMIC_OPS_NONE ||
      description->atomic_ops_64 != SHMEMC_ATOMIC_OPS_NONE) {
    if (operations->atomic_nbi == NULL) return 0;
    const shmemc_atomic_op_set_t read_write =
        SHMEMC_ATOMIC_OPS_COMPARE_SWAP | SHMEMC_ATOMIC_OPS_SWAP | SHMEMC_ATOMIC_OPS_ADD;
    if (description->atomic_ops_32 != SHMEMC_ATOMIC_OPS_NONE &&
        (description->atomic_ops_32 & read_write) == 0) return 0;
    if (description->atomic_ops_64 != SHMEMC_ATOMIC_OPS_NONE &&
        (description->atomic_ops_64 & read_write) == 0) return 0;
  }
  return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* SHMEMCORE_H */
