/*
 * header_check.c -- compile-time checks of shmemcore.h. Nothing runs; a failed check is a compile error.
 */
#include "shmemcore.h"
#include "shmemcore.h"   /* including twice must be harmless */
#include "shmemcore_dispatch.h"

#define IS_ONE_BIT(x) ((x) != 0u && (((x) & ((x) - 1u)) == 0u))
#define CHECK(cond, msg) _Static_assert((cond), msg)

/* Every enum starts at zero, and zero is the conservative default. */
CHECK(SHMEMC_OK == 0, "result");
CHECK(SHMEMC_ADDRESS_SAME_FOR_ALL == 0, "address scope 0 is same for all");
CHECK(SHMEMC_ORDER_NONE == 0, "order 0 is none");
CHECK(SHMEMC_PROGRESS_HARDWARE == 0, "progress 0 is hardware");
CHECK(sizeof(shmemc_memory_t) == sizeof(void *), "memory handle is a pointer, NULL means unregistered");

/* Order has three values in increasing strength. */
CHECK(SHMEMC_ORDER_NONE < SHMEMC_ORDER_PER_PEER && SHMEMC_ORDER_PER_PEER < SHMEMC_ORDER_GLOBAL, "order strength");

/* Each set constant is one distinct bit; NONE / NEITHER is zero. */
CHECK(SHMEMC_MEMORY_NONE == 0u, "memory none");
CHECK(IS_ONE_BIT(SHMEMC_MEMORY_CAN_REGISTER) && IS_ONE_BIT(SHMEMC_MEMORY_CAN_ALLOCATE) &&
      (SHMEMC_MEMORY_CAN_REGISTER & SHMEMC_MEMORY_CAN_ALLOCATE) == 0u, "memory support bits");
CHECK(IS_ONE_BIT(SHMEMC_MEMORY_LOCAL_ANY) &&
      (SHMEMC_MEMORY_LOCAL_ANY & (SHMEMC_MEMORY_CAN_REGISTER | SHMEMC_MEMORY_CAN_ALLOCATE)) == 0u,
      "local-any is its own bit");

CHECK(SHMEMC_ATOMIC_OPS_NONE == 0u, "atomic ops none");
CHECK((SHMEMC_ATOMIC_OPS_FETCH | SHMEMC_ATOMIC_OPS_SET | SHMEMC_ATOMIC_OPS_SWAP | SHMEMC_ATOMIC_OPS_COMPARE_SWAP |
       SHMEMC_ATOMIC_OPS_ADD | SHMEMC_ATOMIC_OPS_AND | SHMEMC_ATOMIC_OPS_OR | SHMEMC_ATOMIC_OPS_XOR) == 0xFFu,
      "eight atomic operation bits, all distinct");
CHECK(IS_ONE_BIT(SHMEMC_ATOMIC_OPS_COMPARE_SWAP), "compare-swap bit");


/* Flush status: DONE is the zero value, so a transport that never waits can return zero. */
CHECK(SHMEMC_FLUSH_DONE == 0, "flush status 0 is done");
CHECK(SHMEMC_FLUSH_DONE != SHMEMC_FLUSH_WILL_CALL_BACK && SHMEMC_FLUSH_WILL_CALL_BACK != SHMEMC_FLUSH_CALL_AGAIN &&
      SHMEMC_FLUSH_DONE != SHMEMC_FLUSH_CALL_AGAIN, "three distinct flush statuses");

/* Sizes of the value types: addresses and keys are single bytes (arrays of declared size); the default key is two
   64-bit words with no padding, and fits any transport's key_bytes rules. */
CHECK(sizeof(shmemc_address_t) == 1 && sizeof(shmemc_key_t) == 1, "address and key are bytes");
CHECK(sizeof(shmemc_default_key_t) == 16, "default key is 16 bytes");

/* With no transports listed, the build has none. */
CHECK(SHMEMC_TRANSPORT_COUNT == 0, "default build lists no transports");

int shmemc_header_check_anchor(void) { return 0; }
