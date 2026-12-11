/*
 * fpga_transport.c -- use case A: 15 FPGAs on an isolated network, with atomics. Seven functions.
 *
 * Shows the shape of a transport: one description (constants) and one operations table. Every function is a stub
 * with a comment saying what a real FPGA transport does there. Compile check only.
 */
#include "shmemcore.h"

#define UNUSED(x) ((void)(x))

/* ---- description: the required fields, plus the answers that differ from the zero defaults ---------------- */
const shmemc_transport_description_t shmemc_fpga_description = {
  .abi_version        = SHMEMC_ABI_VERSION,
  .name               = "fpga",
  .max_transfer_bytes = 1u << 20,
  .address_bytes      = 8,                                     /* IPv4 address + UDP port of the board, padded     */
  .memory_support     = SHMEMC_MEMORY_CAN_REGISTER,            /* the board DMAs pinned host memory                */
  .memory_alignment   = 4096,
  .max_inline_bytes   = 128,                                   /* what fits in a descriptor next to its header     */
  .key_bytes         = 16,                                    /* translation entry (the region) + the job's key   */
  .atomic_ops_64      = SHMEMC_ATOMIC_OPS_COMPARE_SWAP,        /* 64-bit: the rest by CAS loops; 32-bit: gated     */
};

/* ---- required: set-up -------------------------------------------------------------------------------------- */
static shmemc_result_t fpga_open(const shmemc_open_options_t *options, shmemc_interface_t *interface_out,
                                 shmemc_address_t *my_address) {
  /* Open the board or driver (or a UDP socket to it); fill my_address with the board's. */
  UNUSED(options); UNUSED(interface_out); UNUSED(my_address);
  return SHMEMC_OK;
}

static shmemc_result_t fpga_peer_connect(shmemc_interface_t interface_handle, shmemc_peer_t peer,
                                         const shmemc_address_t *address) {
  /* Record the peer's board address. Talks to nobody. SHMEMC_ERR_UNREACHABLE if it is not on this network. */
  UNUSED(interface_handle); UNUSED(peer); UNUSED(address);
  return SHMEMC_OK;
}

/* ---- required because memory_support is not NONE -------------------------------------------------------- */
static shmemc_result_t fpga_memory_register(shmemc_interface_t interface_handle, uint32_t region, size_t bytes,
                                            void **address, shmemc_memory_t *memory_out, shmemc_key_t *key_out) {
  /* Pin the pages and program translation entry number `region` with this PE's base and length. memory_out = the
     entry (so later puts can DMA from this memory directly); key_out = the entry number + the job's key, which
     are the same on every board, so shmemlight keeps one copy for all peers. The board adds the offset. */
  UNUSED(interface_handle); UNUSED(region); UNUSED(bytes); UNUSED(address); UNUSED(memory_out); UNUSED(key_out);
  return SHMEMC_OK;
}

/* ---- required: data movement ----------------------------------------------------------------------------- */
static void fpga_put_nbi(shmemc_interface_t interface_handle, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
                         const void *source, shmemc_memory_t source_memory, size_t bytes) {
  /* Post a write descriptor: source -> (peer, key, offset). With a memory handle, DMA straight from the source.
     With a NULL handle the source is at most max_inline_bytes: copy it into the descriptor now. Return without
     waiting. */
  UNUSED(interface_handle); UNUSED(peer); UNUSED(key); UNUSED(offset); UNUSED(source); UNUSED(source_memory); UNUSED(bytes);
}

static void fpga_get_nbi(shmemc_interface_t interface_handle, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
                         void *destination, shmemc_memory_t destination_memory, size_t bytes) {
  /* Post a read descriptor: (peer, key, offset) -> destination. The destination always has a memory handle:
     the board DMAs straight into it. Return without waiting. */
  UNUSED(interface_handle); UNUSED(peer); UNUSED(key); UNUSED(offset); UNUSED(destination); UNUSED(destination_memory);
  UNUSED(bytes);
}

/* ---- required because atomic_ops_64 is not NONE ------------------------------------------------------------ */
static void fpga_atomic_nbi(shmemc_interface_t interface_handle, shmemc_peer_t peer, const shmemc_key_t *key, uint64_t offset,
                            shmemc_atomic_op_t op, uint32_t width_bytes, uint64_t operand, uint64_t compare,
                            void *result, shmemc_memory_t result_memory) {
  /* Post an atomic descriptor (compare-and-swap in firmware); the old value lands in `result` when it completes. */
  UNUSED(interface_handle); UNUSED(peer); UNUSED(key); UNUSED(offset); UNUSED(op); UNUSED(width_bytes);
  UNUSED(operand); UNUSED(compare); UNUSED(result); UNUSED(result_memory);
}

/* ---- required: completion (one of the two flush functions is enough) --------------------------------------- */
static shmemc_flush_status_t fpga_flush_global(shmemc_interface_t interface_handle, shmemc_callback_t callback,
                                               void *callback_argument) {
  /* Poll the completion queue once. If the completion count equals the issue count, return DONE; otherwise
     CALL_AGAIN (this transport never keeps the callback). A stub has nothing outstanding, so it returns DONE. */
  UNUSED(interface_handle); UNUSED(callback); UNUSED(callback_argument);
  return SHMEMC_FLUSH_DONE;
}

/* ---- the operations table: 7 entries; everything else NULL (defaults apply) ------------------------------- */
const shmemc_operations_t shmemc_fpga_operations = {
  .open            = fpga_open,
  .peer_connect    = fpga_peer_connect,
  .memory_register = fpga_memory_register,
  .put_nbi         = fpga_put_nbi,
  .get_nbi         = fpga_get_nbi,
  .atomic_nbi      = fpga_atomic_nbi,
  .flush_global    = fpga_flush_global,     /* flush_peer is derived from it; fences derive from flush */
};
