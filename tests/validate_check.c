/*
 * validate_check.c -- runs shmemc_transport_is_complete against the two example transports and against
 * deliberately broken copies, and counts the functions each example implements (the numbers DESIGN.md quotes).
 */
#include <stdio.h>
#include <string.h>
#include "shmemcore.h"

extern const shmemc_transport_description_t shmemc_fpga_description, shmemc_cma_description;
extern const shmemc_operations_t shmemc_fpga_operations, shmemc_cma_operations;

static int failures;
#define EXPECT(cond) do { if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); failures++; } } while (0)

typedef void (*any_function)(void);
#define FUNCTION_SLOTS (sizeof(shmemc_operations_t) / sizeof(any_function))
_Static_assert(sizeof(shmemc_operations_t) == FUNCTION_SLOTS * sizeof(any_function),
               "the operations table holds only function pointers");

static int count_functions(const shmemc_operations_t *operations) {
  any_function slots[FUNCTION_SLOTS];
  int count = 0;
  memcpy(slots, operations, sizeof slots);
  for (size_t i = 0; i < FUNCTION_SLOTS; i++) if (slots[i] != NULL) count++;
  return count;
}

static void stub_progress(shmemc_interface_t interface_handle) { (void) interface_handle; }
static shmemc_result_t stub_peer_address(shmemc_interface_t i, shmemc_peer_t p, shmemc_address_t *a) {
  (void) i; (void) p; (void) a; return SHMEMC_OK;
}
static shmemc_result_t stub_memory_register(shmemc_interface_t i, uint32_t r, size_t b, void **a,
                                            shmemc_memory_t *m, shmemc_key_t *k) {
  (void) i; (void) r; (void) b; (void) a; (void) m; (void) k; return SHMEMC_OK;
}
static shmemc_flush_status_t stub_flush_peer(shmemc_interface_t s, shmemc_peer_t p, shmemc_callback_t c, void *a) {
  (void) s; (void) p; (void) c; (void) a; return SHMEMC_FLUSH_DONE;
}

int main(void) {
  shmemc_transport_description_t d;
  shmemc_operations_t o;

  /* The two examples are complete, and have the advertised sizes. */
  EXPECT(shmemc_transport_is_complete(&shmemc_cma_description, &shmemc_cma_operations) == 1);
  EXPECT(shmemc_transport_is_complete(&shmemc_fpga_description, &shmemc_fpga_operations) == 1);
  EXPECT(count_functions(&shmemc_cma_operations) == 5);    /* the smallest legal transport */
  EXPECT(count_functions(&shmemc_fpga_operations) == 7);   /* with registration and atomics */

  /* A flush that never waits for anything returns DONE and keeps no callback. */
  EXPECT(shmemc_cma_operations.flush_global(NULL, NULL, NULL) == SHMEMC_FLUSH_DONE);

  /* Missing required functions. */
  memcpy(&d, &shmemc_cma_description, sizeof d);
  memcpy(&o, &shmemc_cma_operations, sizeof o);  o.open = NULL;          EXPECT(!shmemc_transport_is_complete(&d, &o));
  memcpy(&o, &shmemc_cma_operations, sizeof o);  o.peer_connect = NULL;  EXPECT(!shmemc_transport_is_complete(&d, &o));
  memcpy(&o, &shmemc_cma_operations, sizeof o);  o.put_nbi = NULL;       EXPECT(!shmemc_transport_is_complete(&d, &o));
  memcpy(&o, &shmemc_cma_operations, sizeof o);  o.get_nbi = NULL;       EXPECT(!shmemc_transport_is_complete(&d, &o));

  /* At least one flush: none fails, either one alone is enough. */
  memcpy(&o, &shmemc_cma_operations, sizeof o);  o.flush_global = NULL;  EXPECT(!shmemc_transport_is_complete(&d, &o));
  o.flush_peer = stub_flush_peer;                                         EXPECT(shmemc_transport_is_complete(&d, &o));

  /* Required description fields. */
  memcpy(&o, &shmemc_cma_operations, sizeof o);
  d.name = NULL;                                                          EXPECT(!shmemc_transport_is_complete(&d, &o));
  memcpy(&d, &shmemc_cma_description, sizeof d);  d.max_transfer_bytes = 0;
                                                                          EXPECT(!shmemc_transport_is_complete(&d, &o));
  memcpy(&d, &shmemc_cma_description, sizeof d);  d.abi_version = SHMEMC_ABI_VERSION + 1;
                                                                          EXPECT(!shmemc_transport_is_complete(&d, &o));
  EXPECT(!shmemc_transport_is_complete(NULL, &o));
  memcpy(&d, &shmemc_cma_description, sizeof d);
  EXPECT(!shmemc_transport_is_complete(&d, NULL));

  /* The address size is required: a transport must say how big its address is. */
  memcpy(&d, &shmemc_cma_description, sizeof d);  d.address_bytes = 0;    EXPECT(!shmemc_transport_is_complete(&d, &o));
  memcpy(&d, &shmemc_cma_description, sizeof d);

  /* Per-peer addresses and caller-driven progress are declared by the function alone. */
  o.peer_address = stub_peer_address;                                     EXPECT(shmemc_transport_is_complete(&d, &o));
  o.progress = stub_progress;                                             EXPECT(shmemc_transport_is_complete(&d, &o));

  /* Registration promised, function missing, then present. */
  memcpy(&d, &shmemc_cma_description, sizeof d);
  memcpy(&o, &shmemc_cma_operations, sizeof o);
  d.memory_support = SHMEMC_MEMORY_CAN_REGISTER; d.key_bytes = 16;        EXPECT(!shmemc_transport_is_complete(&d, &o));
  o.memory_register = stub_memory_register;                               EXPECT(shmemc_transport_is_complete(&d, &o));
  d.memory_support = SHMEMC_MEMORY_CAN_ALLOCATE;                          EXPECT(shmemc_transport_is_complete(&d, &o));
  d.key_bytes = 0;                                                        EXPECT(!shmemc_transport_is_complete(&d, &o));
  d.key_bytes = 16;

  /* LOCAL_ANY is valid only beside an ability to register or allocate. */
  d.memory_support = SHMEMC_MEMORY_CAN_REGISTER | SHMEMC_MEMORY_LOCAL_ANY; EXPECT(shmemc_transport_is_complete(&d, &o));
  d.memory_support = SHMEMC_MEMORY_LOCAL_ANY;                             EXPECT(!shmemc_transport_is_complete(&d, &o));

  /* An outstanding-operation limit needs no function. */
  memcpy(&d, &shmemc_fpga_description, sizeof d);
  memcpy(&o, &shmemc_fpga_operations, sizeof o);
  d.max_outstanding_operations = 256;                                     EXPECT(shmemc_transport_is_complete(&d, &o));


  /* Atomics promised without the function; and a width with no step that reads and writes. */
  memcpy(&d, &shmemc_cma_description, sizeof d);
  memcpy(&o, &shmemc_cma_operations, sizeof o);
  d.atomic_ops_64 = SHMEMC_ATOMIC_OPS_COMPARE_SWAP;                       EXPECT(!shmemc_transport_is_complete(&d, &o));
  memcpy(&d, &shmemc_fpga_description, sizeof d);
  memcpy(&o, &shmemc_fpga_operations, sizeof o);
  d.atomic_ops_64 = SHMEMC_ATOMIC_OPS_ADD;                                EXPECT(shmemc_transport_is_complete(&d, &o));   /* fetch-add only (Ultra Ethernet AI Full) */
  d.atomic_ops_64 = SHMEMC_ATOMIC_OPS_SWAP;                               EXPECT(shmemc_transport_is_complete(&d, &o));
  d.atomic_ops_64 = SHMEMC_ATOMIC_OPS_FETCH | SHMEMC_ATOMIC_OPS_SET;      EXPECT(!shmemc_transport_is_complete(&d, &o));
  d.atomic_ops_64 = SHMEMC_ATOMIC_OPS_AND | SHMEMC_ATOMIC_OPS_XOR;        EXPECT(!shmemc_transport_is_complete(&d, &o));
  d.atomic_ops_64 = SHMEMC_ATOMIC_OPS_ADD | SHMEMC_ATOMIC_OPS_COMPARE_SWAP; EXPECT(shmemc_transport_is_complete(&d, &o));
  d.atomic_ops_32 = SHMEMC_ATOMIC_OPS_FETCH;                              EXPECT(!shmemc_transport_is_complete(&d, &o));
  d.atomic_ops_32 = SHMEMC_ATOMIC_OPS_ADD;                                EXPECT(shmemc_transport_is_complete(&d, &o));

  if (failures == 0) printf("validate_check: all checks passed\n");
  return failures == 0 ? 0 : 1;
}
