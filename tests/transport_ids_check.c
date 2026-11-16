/*
 * transport_ids_check.c -- compile-time check of the build-time transport list.
 */
#define SHMEMC_TRANSPORTS(X) X(shm) X(nvl) X(cxi)
#include "shmemcore_dispatch.h"

_Static_assert(SHMEMC_TRANSPORT_shm == 0, "first listed transport has id 0 (highest preference)");
_Static_assert(SHMEMC_TRANSPORT_nvl == 1, "ids follow the list order");
_Static_assert(SHMEMC_TRANSPORT_cxi == 2, "ids follow the list order");
_Static_assert(SHMEMC_TRANSPORT_COUNT == 3, "count equals the number of listed transports");
int shmemc_transport_ids_anchor(void) { return (int) SHMEMC_TRANSPORT_COUNT; }
