/*
 * derive_check.c -- runs shmemcore_derive.h and shmemcore_dispatch.h against fake transports that
 * record every call they receive. No network. A trace string such as "FP1;FP3;" reads: flush_peer
 * to peer 1, then flush_peer to peer 3.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define SHMEMC_TRANSPORTS(X) X(alpha) X(beta)
#include "shmemcore_dispatch.h"

static int failures;
#define EXPECT(cond) do { if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); failures++; } } while (0)
#define EXPECT_TRACE(expected) do {                                                              \
    if (strcmp(trace, (expected)) != 0) {                                                        \
      printf("FAIL line %d: trace \"%s\", expected \"%s\"\n", __LINE__, trace, (expected));      \
      failures++;                                                                                \
    }                                                                                            \
    trace[0] = '\0';                                                                             \
  } while (0)

/* ---- The recorder and its knobs ------------------------------------------------------------- */
static char trace[512];
static void note(const char *format, ...) {
  size_t used = strlen(trace);
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(trace + used, sizeof trace - used, format, arguments);
  va_end(arguments);
}

static int flush_again;              /* flushes that still answer CALL_AGAIN before DONE */
static int again_peer = -1;          /* flush_peer answers CALL_AGAIN only for this peer */
static int callback_after_progress;  /* above 0: flush_global answers WILL_CALL_BACK, and the
                                        callback runs on this many progress calls */
static shmemc_callback_t pending_callback;
static void *pending_argument;

/* ---- Fake transport functions --------------------------------------------------------------- */
static shmemc_result_t fake_open(const shmemc_open_options_t *options,
                                 shmemc_interface_t *interface_out, shmemc_address_t *address) {
  (void) options; (void) interface_out; (void) address;
  return SHMEMC_OK;
}

static shmemc_result_t fake_connect(shmemc_interface_t interface_handle, shmemc_peer_t peer,
                                    const shmemc_address_t *address) {
  (void) interface_handle; (void) peer; (void) address;
  return SHMEMC_OK;
}

static shmemc_flush_status_t fake_flush_global(shmemc_interface_t interface_handle,
                                               shmemc_callback_t callback, void *argument) {
  (void) interface_handle;
  note("FG;");
  if (flush_again > 0) { flush_again--; return SHMEMC_FLUSH_CALL_AGAIN; }
  if (callback_after_progress > 0 && callback != NULL) {
    pending_callback = callback;
    pending_argument = argument;
    return SHMEMC_FLUSH_WILL_CALL_BACK;
  }
  return SHMEMC_FLUSH_DONE;
}

static shmemc_flush_status_t fake_flush_peer(shmemc_interface_t interface_handle,
                                             shmemc_peer_t peer, shmemc_callback_t callback,
                                             void *argument) {
  (void) interface_handle;
  note("FP%u;", (unsigned) peer);
  if ((int) peer == again_peer && flush_again > 0) { flush_again--; return SHMEMC_FLUSH_CALL_AGAIN; }
  if (callback_after_progress > 0 && callback != NULL) {
    pending_callback = callback;
    pending_argument = argument;
    return SHMEMC_FLUSH_WILL_CALL_BACK;
  }
  return SHMEMC_FLUSH_DONE;
}

static void fake_fence_global(shmemc_interface_t interface_handle) {
  (void) interface_handle;
  note("NFG;");
}

static void fake_fence_peer(shmemc_interface_t interface_handle, shmemc_peer_t peer) {
  (void) interface_handle;
  note("NFP%u;", (unsigned) peer);
}

static void fake_progress(shmemc_interface_t interface_handle) {
  (void) interface_handle;
  note("PR;");
  if (pending_callback != NULL && --callback_after_progress <= 0) {
    shmemc_callback_t callback = pending_callback;
    pending_callback = NULL;
    callback(pending_argument);
  }
}

/* Data calls record who received them: a tag per transport tells the routes apart. */
#define DEFINE_DATA_FAKES(tag)                                                                   \
  static void tag##_put(shmemc_interface_t i, shmemc_peer_t peer, const shmemc_key_t *key,       \
                        uint64_t offset, const void *source, shmemc_memory_t memory,             \
                        size_t bytes) {                                                          \
    (void) i; (void) key; (void) offset; (void) source; (void) memory; (void) bytes;             \
    note(#tag "P%u;", (unsigned) peer);                                                          \
  }                                                                                              \
  static void tag##_get(shmemc_interface_t i, shmemc_peer_t peer, const shmemc_key_t *key,       \
                        uint64_t offset, void *destination, shmemc_memory_t memory,              \
                        size_t bytes) {                                                          \
    (void) i; (void) key; (void) offset; (void) destination; (void) memory; (void) bytes;        \
    note(#tag "G%u;", (unsigned) peer);                                                          \
  }                                                                                              \
  static void tag##_atomic(shmemc_interface_t i, shmemc_peer_t peer, const shmemc_key_t *key,    \
                           uint64_t offset, shmemc_atomic_op_t op, uint32_t width,               \
                           uint64_t operand, uint64_t compare, void *result,                     \
                           shmemc_memory_t memory) {                                             \
    (void) i; (void) key; (void) offset; (void) op; (void) width; (void) operand;                \
    (void) compare; (void) result; (void) memory;                                                \
    note(#tag "A%u;", (unsigned) peer);                                                          \
  }

DEFINE_DATA_FAKES(x)
DEFINE_DATA_FAKES(alpha)
DEFINE_DATA_FAKES(beta)

/* ---- Descriptions and tables ---------------------------------------------------------------- */
#define DESCRIPTION(order_value, progress_value)                                                 \
  { .abi_version = SHMEMC_ABI_VERSION, .name = "fake", .max_transfer_bytes = 1,                  \
    .address_bytes = 1, .order = (order_value), .progress = (progress_value),                    \
    .atomic_ops_64 = SHMEMC_ATOMIC_OPS_COMPARE_SWAP }

static const shmemc_transport_description_t d_none   = DESCRIPTION(SHMEMC_ORDER_NONE, SHMEMC_PROGRESS_HARDWARE);
static const shmemc_transport_description_t d_peer   = DESCRIPTION(SHMEMC_ORDER_PER_PEER, SHMEMC_PROGRESS_HARDWARE);
static const shmemc_transport_description_t d_global = DESCRIPTION(SHMEMC_ORDER_GLOBAL, SHMEMC_PROGRESS_HARDWARE);
static const shmemc_transport_description_t d_caller = DESCRIPTION(SHMEMC_ORDER_NONE, SHMEMC_PROGRESS_CALLER);

#define BASE .open = fake_open, .peer_connect = fake_connect, .put_nbi = x_put,                  \
             .get_nbi = x_get, .atomic_nbi = x_atomic

static const shmemc_operations_t t_global_only = { BASE, .flush_global = fake_flush_global };
static const shmemc_operations_t t_peer_only   = { BASE, .flush_peer = fake_flush_peer };
static const shmemc_operations_t t_peer_fence  = { BASE, .flush_peer = fake_flush_peer,
                                                   .fence_peer = fake_fence_peer };
static const shmemc_operations_t t_global_fence_peer = { BASE, .flush_global = fake_flush_global,
                                                         .fence_peer = fake_fence_peer };
static const shmemc_operations_t t_all_native  = { BASE, .flush_global = fake_flush_global,
                                                   .flush_peer = fake_flush_peer,
                                                   .fence_global = fake_fence_global,
                                                   .fence_peer = fake_fence_peer };
static const shmemc_operations_t t_caller      = { BASE, .flush_global = fake_flush_global,
                                                   .progress = fake_progress };
static const shmemc_operations_t t_caller_peer = { BASE, .flush_peer = fake_flush_peer,
                                                   .progress = fake_progress };

/* The two transports of the dispatch list. alpha has only flush_global, beta only flush_peer. */
const shmemc_transport_description_t shmemc_alpha_description =
    DESCRIPTION(SHMEMC_ORDER_NONE, SHMEMC_PROGRESS_HARDWARE);
const shmemc_operations_t shmemc_alpha_operations = {
  .open = fake_open, .peer_connect = fake_connect, .put_nbi = alpha_put, .get_nbi = alpha_get,
  .atomic_nbi = alpha_atomic, .flush_global = fake_flush_global };
const shmemc_transport_description_t shmemc_beta_description =
    DESCRIPTION(SHMEMC_ORDER_NONE, SHMEMC_PROGRESS_HARDWARE);
const shmemc_operations_t shmemc_beta_operations = {
  .open = fake_open, .peer_connect = fake_connect, .put_nbi = beta_put, .get_nbi = beta_get,
  .atomic_nbi = beta_atomic, .flush_peer = fake_flush_peer };

/* ---- Helpers -------------------------------------------------------------------------------- */
static const shmemc_interface_t handle = NULL;
static uint64_t storage[2];
static shmemc_active_peers_t active;

static void reset(void) {
  shmemc_active_peers_init(&active, 8, storage);
  trace[0] = '\0';
  flush_again = 0;
  again_peer = -1;
  callback_after_progress = 0;
  pending_callback = NULL;
  pending_argument = NULL;
}

static void put(const shmemc_operations_t *ops, const shmemc_transport_description_t *description,
                shmemc_active_peers_t *record, shmemc_peer_t peer) {
  shmemc_put_nbi(ops, description, handle, record, peer, NULL, 0, NULL, NULL, 1);
}

#define ACTIVE(peer) shmemc_active_peers_test(&active, (peer))

/* ---- Tests ---------------------------------------------------------------------------------- */
static void test_active_peers(void) {
  shmemc_active_peers_t many;
  uint64_t words[2];
  EXPECT(shmemc_active_peers_words(1) == 1 && shmemc_active_peers_words(64) == 1);
  EXPECT(shmemc_active_peers_words(65) == 2 && shmemc_active_peers_words(128) == 2);
  shmemc_active_peers_init(&many, 70, words);
  EXPECT(!shmemc_active_peers_test(&many, 0) && !shmemc_active_peers_test(&many, 69));
  shmemc_active_peers_mark(&many, 69);
  shmemc_active_peers_mark(&many, 3);
  EXPECT(shmemc_active_peers_test(&many, 69) && shmemc_active_peers_test(&many, 3));
  EXPECT(!shmemc_active_peers_test(&many, 4) && !shmemc_active_peers_test(&many, 68));
  shmemc_active_peers_clear(&many, 69);
  EXPECT(!shmemc_active_peers_test(&many, 69) && shmemc_active_peers_test(&many, 3));
  shmemc_active_peers_clear_all(&many);
  EXPECT(!shmemc_active_peers_test(&many, 3));
}

static void test_tables_are_complete(void) {
  EXPECT(shmemc_transport_is_complete(&d_none, &t_global_only));
  EXPECT(shmemc_transport_is_complete(&d_none, &t_peer_only));
  EXPECT(shmemc_transport_is_complete(&d_none, &t_peer_fence));
  EXPECT(shmemc_transport_is_complete(&d_peer, &t_global_fence_peer));
  EXPECT(shmemc_transport_is_complete(&d_none, &t_all_native));
  EXPECT(shmemc_transport_is_complete(&d_caller, &t_caller));
  EXPECT(shmemc_transport_is_complete(&d_caller, &t_caller_peer));
  EXPECT(shmemc_transport_is_complete(&shmemc_alpha_description, &shmemc_alpha_operations));
  EXPECT(shmemc_transport_is_complete(&shmemc_beta_description, &shmemc_beta_operations));
}

/* Only flush_global: flush_peer and every fence become a flush_global; no record is needed. */
static void test_global_only(void) {
  reset();
  EXPECT(!shmemc_needs_active_peers(&t_global_only, &d_none));
  put(&t_global_only, &d_none, NULL, 1);                                  EXPECT_TRACE("xP1;");
  EXPECT(shmemc_flush_peer(&t_global_only, &d_none, handle, NULL, 1, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FG;");
  shmemc_fence_peer(&t_global_only, &d_none, handle, NULL, 1);            EXPECT_TRACE("FG;");
  shmemc_fence_global(&t_global_only, &d_none, handle, NULL);             EXPECT_TRACE("FG;");
  flush_again = 2;
  shmemc_flush_global_blocking(&t_global_only, &d_none, handle, NULL);    EXPECT_TRACE("FG;FG;FG;");
}

/* Only flush_peer: flush_global polls the active peers; fences flush. */
static void test_peer_only(void) {
  reset();
  EXPECT(shmemc_needs_active_peers(&t_peer_only, &d_none));
  put(&t_peer_only, &d_none, &active, 1);
  put(&t_peer_only, &d_none, &active, 3);                                 EXPECT_TRACE("xP1;xP3;");
  EXPECT(ACTIVE(1) && ACTIVE(3) && !ACTIVE(2));
  EXPECT(shmemc_flush_global(&t_peer_only, &d_none, handle, &active, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FP1;FP3;");
  EXPECT(!ACTIVE(1) && !ACTIVE(3));
  EXPECT(shmemc_flush_global(&t_peer_only, &d_none, handle, &active, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("");

  /* A slow peer keeps its bit; the next call polls only that peer. */
  put(&t_peer_only, &d_none, &active, 1);
  put(&t_peer_only, &d_none, &active, 3);                                 EXPECT_TRACE("xP1;xP3;");
  again_peer = 3; flush_again = 1;
  EXPECT(shmemc_flush_global(&t_peer_only, &d_none, handle, &active, NULL, NULL) == SHMEMC_FLUSH_CALL_AGAIN);
                                                                          EXPECT_TRACE("FP1;FP3;");
  EXPECT(!ACTIVE(1) && ACTIVE(3));
  EXPECT(shmemc_flush_global(&t_peer_only, &d_none, handle, &active, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FP3;");

  /* Fences with ORDER_NONE and no native fence: flush_peer, or flush_global (made from peers). */
  shmemc_fence_peer(&t_peer_only, &d_none, handle, &active, 2);           EXPECT_TRACE("FP2;");
  put(&t_peer_only, &d_none, &active, 1);
  put(&t_peer_only, &d_none, &active, 3);                                 EXPECT_TRACE("xP1;xP3;");
  shmemc_fence_global(&t_peer_only, &d_none, handle, &active);            EXPECT_TRACE("FP1;FP3;");

  /* The blocking form keeps calling until the slow peer is done. */
  reset();
  put(&t_peer_only, &d_none, &active, 1);                                 EXPECT_TRACE("xP1;");
  again_peer = 1; flush_again = 2;
  shmemc_flush_global_blocking(&t_peer_only, &d_none, handle, &active);   EXPECT_TRACE("FP1;FP1;FP1;");
}

/* flush_peer and a native fence_peer, ORDER_NONE: fence_global is fence_peer on the active peers. */
static void test_peer_fence(void) {
  reset();
  put(&t_peer_fence, &d_none, &active, 1);
  put(&t_peer_fence, &d_none, &active, 3);                                EXPECT_TRACE("xP1;xP3;");
  shmemc_fence_global(&t_peer_fence, &d_none, handle, &active);           EXPECT_TRACE("NFP1;NFP3;");
  EXPECT(ACTIVE(1) && ACTIVE(3));                      /* a fence completes nothing */
  shmemc_fence_peer(&t_peer_fence, &d_none, handle, &active, 2);          EXPECT_TRACE("NFP2;");
  shmemc_flush_global(&t_peer_fence, &d_none, handle, &active, NULL, NULL);
                                                                          EXPECT_TRACE("FP1;FP3;");
  shmemc_fence_global(&t_peer_fence, &d_none, handle, &active);           EXPECT_TRACE("");
}

/* The advertised order decides what a missing fence does on the network. */
static void test_order(void) {
  reset();
  /* ORDER_GLOBAL: a missing fence does nothing on the network; a native one is still called. */
  EXPECT(!shmemc_needs_active_peers(&t_global_fence_peer, &d_global));
  shmemc_fence_global(&t_global_fence_peer, &d_global, handle, NULL);     EXPECT_TRACE("");
  shmemc_fence_peer(&t_global_fence_peer, &d_global, handle, NULL, 2);    EXPECT_TRACE("NFP2;");
  shmemc_fence_global(&t_global_only, &d_global, handle, NULL);           EXPECT_TRACE("");
  shmemc_fence_peer(&t_global_only, &d_global, handle, NULL, 2);          EXPECT_TRACE("");

  /* ORDER_PER_PEER: a missing fence_global is fence_peer on the active peers; a missing
     fence_peer does nothing. */
  EXPECT(shmemc_needs_active_peers(&t_global_fence_peer, &d_peer));
  EXPECT(!shmemc_needs_active_peers(&t_global_only, &d_peer));
  put(&t_global_fence_peer, &d_peer, &active, 1);
  put(&t_global_fence_peer, &d_peer, &active, 3);                         EXPECT_TRACE("xP1;xP3;");
  shmemc_fence_global(&t_global_fence_peer, &d_peer, handle, &active);    EXPECT_TRACE("NFP1;NFP3;");
  shmemc_fence_peer(&t_global_only, &d_peer, handle, NULL, 2);            EXPECT_TRACE("");
  shmemc_fence_global(&t_global_only, &d_peer, handle, NULL);             EXPECT_TRACE("");

  /* ORDER_NONE with a native fence_peer and flush_global: still fence_peer on the active peers. */
  reset();
  put(&t_global_fence_peer, &d_none, &active, 3);                         EXPECT_TRACE("xP3;");
  shmemc_fence_global(&t_global_fence_peer, &d_none, handle, &active);    EXPECT_TRACE("NFP3;");
  EXPECT(shmemc_flush_global(&t_global_fence_peer, &d_none, handle, &active, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FG;");
  EXPECT(!ACTIVE(3));
}

static void test_native_all(void) {
  reset();
  EXPECT(!shmemc_needs_active_peers(&t_all_native, &d_none));
  shmemc_fence_global(&t_all_native, &d_none, handle, NULL);              EXPECT_TRACE("NFG;");
  shmemc_fence_peer(&t_all_native, &d_none, handle, NULL, 2);             EXPECT_TRACE("NFP2;");
  EXPECT(shmemc_flush_peer(&t_all_native, &d_none, handle, NULL, 2, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FP2;");
  EXPECT(shmemc_flush_global(&t_all_native, &d_none, handle, NULL, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FG;");
}

/* A flush that answers WILL_CALL_BACK: the blocking forms wait, calling progress. */
static void test_callbacks(void) {
  int flag = 0;
  reset();
  callback_after_progress = 2;
  shmemc_flush_global_blocking(&t_caller, &d_caller, handle, NULL);       EXPECT_TRACE("FG;PR;PR;");
  EXPECT(pending_callback == NULL);

  /* A derived fence waits the same way. */
  reset();
  callback_after_progress = 1;
  shmemc_fence_global(&t_caller, &d_caller, handle, NULL);                EXPECT_TRACE("FG;PR;");

  /* The same for one peer, from a transport that only has flush_peer. */
  reset();
  callback_after_progress = 2;
  shmemc_flush_peer_blocking(&t_caller_peer, &d_caller, handle, &active, 2);
                                                                          EXPECT_TRACE("FP2;PR;PR;");
  callback_after_progress = 1;
  shmemc_fence_peer(&t_caller_peer, &d_caller, handle, &active, 4);       EXPECT_TRACE("FP4;PR;");

  /* Without blocking: WILL_CALL_BACK, and the callback has not run until progress does. */
  reset();
  callback_after_progress = 1;
  EXPECT(shmemc_flush_global(&t_caller, &d_caller, handle, NULL, shmemc_flush_flag_callback, &flag)
         == SHMEMC_FLUSH_WILL_CALL_BACK);
  EXPECT(flag == 0);
  shmemc_progress(&t_caller, &d_caller, handle);
  EXPECT(flag == 1);                                                      EXPECT_TRACE("FG;PR;");

  /* With no callback offered the transport answers DONE or CALL_AGAIN. */
  reset();
  callback_after_progress = 1;
  EXPECT(shmemc_flush_global(&t_caller, &d_caller, handle, NULL, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FG;");
}

static void test_progress(void) {
  reset();
  shmemc_progress(&t_global_only, &d_none, handle);                       EXPECT_TRACE("");
  shmemc_progress(&t_caller, &d_caller, handle);                          EXPECT_TRACE("PR;");
}

/* Dispatch: each id reaches its own transport, and each transport's missing functions derive. */
static void test_dispatch(void) {
  reset();
  EXPECT(SHMEMC_TRANSPORT_alpha == 0 && SHMEMC_TRANSPORT_beta == 1 && SHMEMC_TRANSPORT_COUNT == 2);
  EXPECT(shmemc_operations_of(SHMEMC_TRANSPORT_beta) == &shmemc_beta_operations);
  EXPECT(shmemc_description_of(SHMEMC_TRANSPORT_alpha) == &shmemc_alpha_description);

  shmemc_put_nbi_by_id(SHMEMC_TRANSPORT_alpha, handle, NULL, 1, NULL, 0, NULL, NULL, 1);
                                                                          EXPECT_TRACE("alphaP1;");
  shmemc_put_nbi_by_id(SHMEMC_TRANSPORT_beta, handle, &active, 2, NULL, 0, NULL, NULL, 1);
                                                                          EXPECT_TRACE("betaP2;");
  EXPECT(ACTIVE(2));                                   /* beta's flush_global is derived */
  shmemc_get_nbi_by_id(SHMEMC_TRANSPORT_beta, handle, &active, 3, NULL, 0, NULL, NULL, 1);
                                                                          EXPECT_TRACE("betaG3;");
  shmemc_atomic_nbi_by_id(SHMEMC_TRANSPORT_alpha, handle, NULL, 1, NULL, 0, SHMEMC_ATOMIC_FETCH, 8,
                          0, 0, NULL, NULL);                              EXPECT_TRACE("alphaA1;");

  EXPECT(shmemc_flush_peer_by_id(SHMEMC_TRANSPORT_alpha, handle, NULL, 1, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FG;");
  EXPECT(shmemc_flush_peer_by_id(SHMEMC_TRANSPORT_beta, handle, &active, 2, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FP2;");
  EXPECT(shmemc_flush_global_by_id(SHMEMC_TRANSPORT_beta, handle, &active, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FP3;");
  EXPECT(shmemc_flush_global_by_id(SHMEMC_TRANSPORT_alpha, handle, NULL, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FG;");

  shmemc_fence_global_by_id(SHMEMC_TRANSPORT_alpha, handle, NULL);        EXPECT_TRACE("FG;");
  shmemc_fence_peer_by_id(SHMEMC_TRANSPORT_beta, handle, &active, 3);     EXPECT_TRACE("FP3;");
  shmemc_progress_by_id(SHMEMC_TRANSPORT_alpha, handle);                  EXPECT_TRACE("");

  /* A transport known at compile time. */
  EXPECT(SHMEMC_CALL(alpha, flush_global, handle, NULL, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FG;");
  EXPECT(SHMEMC_CALL(beta, flush_peer, handle, &active, 1, NULL, NULL) == SHMEMC_FLUSH_DONE);
                                                                          EXPECT_TRACE("FP1;");
}

/* Without a native load, shmemc_load is a CPU load of each width; with one, it is the
   transport's. */
static uint64_t fake_load(shmemc_interface_t interface_handle, shmemc_memory_t memory,
                          const void *address, uint32_t width_bytes) {
  (void) interface_handle; (void) memory; (void) address;
  return 1000u + width_bytes;
}

static void test_load(void) {
  shmemc_operations_t ops;
  uint64_t word64 = 0x1122334455667788u;
  uint32_t word32 = 0xA1B2C3D4u;
  uint16_t word16 = 0xBEEFu;
  uint8_t word8 = 0x5Au;
  memset(&ops, 0, sizeof ops);
  EXPECT(shmemc_load(&ops, NULL, NULL, &word64, 8) == 0x1122334455667788u);
  EXPECT(shmemc_load(&ops, NULL, NULL, &word32, 4) == 0xA1B2C3D4u);
  EXPECT(shmemc_load(&ops, NULL, NULL, &word16, 2) == 0xBEEFu);
  EXPECT(shmemc_load(&ops, NULL, NULL, &word8, 1) == 0x5Au);
  ops.load = fake_load;
  EXPECT(shmemc_load(&ops, NULL, NULL, &word64, 8) == 1008u);
}

int main(void) {
  test_load();
  test_active_peers();
  test_tables_are_complete();
  test_global_only();
  test_peer_only();
  test_peer_fence();
  test_order();
  test_native_all();
  test_callbacks();
  test_progress();
  test_dispatch();
  if (failures == 0) printf("derive_check: all checks passed\n");
  return failures == 0 ? 0 : 1;
}
