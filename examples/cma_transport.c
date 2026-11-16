/*
 * cma_transport.c -- the smallest legal transport: five functions. Put and get between processes on one node
 * through the kernel's cross-process copy calls (process_vm_writev / process_vm_readv). No registration, no atomics.
 *
 * Stubs only: a real version copies in put_nbi and get_nbi and fills the address with {node id, process id}.
 * Compile check only.
 */
#include "shmemcore.h"

#define UNUSED(x) ((void)(x))

/* The description: four required fields; the rest is the zero default (no registration, one address for all,
   hardware progress, no atomics) except the one promise it makes (its delivery order). */
const shmemc_transport_description_t shmemc_cma_description = {
  .abi_version        = SHMEMC_ABI_VERSION,
  .name               = "cma",
  .max_transfer_bytes = 1u << 30,
  .address_bytes      = 8,                                         /* node id (4 bytes) + process id (4 bytes)     */
  .order              = SHMEMC_ORDER_GLOBAL,                       /* each copy finishes before the call returns   */
};

static shmemc_result_t cma_open(const shmemc_open_options_t *options, shmemc_interface_t *interface_out,
                                shmemc_address_t *my_address) {
  /* Fill my_address with {node id, process id}. Nothing to open. */
  UNUSED(options); UNUSED(interface_out); UNUSED(my_address);
  return SHMEMC_OK;
}

static shmemc_result_t cma_peer_connect(shmemc_interface_t interface_handle, shmemc_peer_t peer,
                                        const shmemc_address_t *address) {
  /* Record the peer's process id. SHMEMC_ERR_UNREACHABLE if its node id differs from ours. */
  UNUSED(interface_handle); UNUSED(peer); UNUSED(address);
  return SHMEMC_OK;
}

static void cma_put_nbi(shmemc_interface_t interface_handle, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
                        const void *source, shmemc_memory_t source_memory, size_t bytes) {
  /* No registration, so the key is a shmemc_default_key_t {base, length} and the memory handle is always NULL.
     Copy to base + offset with process_vm_writev. */
  UNUSED(interface_handle); UNUSED(peer); UNUSED(key); UNUSED(offset); UNUSED(source); UNUSED(source_memory); UNUSED(bytes);
}

static void cma_get_nbi(shmemc_interface_t interface_handle, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
                        void *destination, shmemc_memory_t destination_memory, size_t bytes) {
  /* Copy from base + offset with process_vm_readv. */
  UNUSED(interface_handle); UNUSED(peer); UNUSED(key); UNUSED(offset); UNUSED(destination); UNUSED(destination_memory);
  UNUSED(bytes);
}

static shmemc_flush_status_t cma_flush_global(shmemc_interface_t interface_handle, shmemc_callback_t callback,
                                              void *callback_argument) {
  UNUSED(interface_handle); UNUSED(callback); UNUSED(callback_argument);
  return SHMEMC_FLUSH_DONE;           /* every copy already finished: nothing to wait for, no callback needed */
}

const shmemc_operations_t shmemc_cma_operations = {
  .open         = cma_open,
  .peer_connect = cma_peer_connect,
  .put_nbi      = cma_put_nbi,
  .get_nbi      = cma_get_nbi,
  .flush_global = cma_flush_global,
};
