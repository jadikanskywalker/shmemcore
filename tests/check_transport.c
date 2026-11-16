/*
 * check_transport.c -- runs shmemc_transport_is_complete on one transport, with no shmemlight.
 *
 *     make check-transport TRANSPORT=cma SOURCES=examples/cma_transport.c
 *
 * TRANSPORT is the transport's <name>. SOURCES must define shmemc_<name>_description and
 * shmemc_<name>_operations. Only shmemcore.h is needed.
 */
#include <stdio.h>
#include "shmemcore.h"

#define CAT3_(a, b, c) a##b##c
#define CAT3(a, b, c) CAT3_(a, b, c)
#define STR_(x) #x
#define STR(x) STR_(x)

#define DESCRIPTION CAT3(shmemc_, TRANSPORT, _description)
#define OPERATIONS  CAT3(shmemc_, TRANSPORT, _operations)

extern const shmemc_transport_description_t DESCRIPTION;
extern const shmemc_operations_t OPERATIONS;

int main(void) {
  int complete = shmemc_transport_is_complete(&DESCRIPTION, &OPERATIONS);
  printf("%s: %s\n", STR(TRANSPORT), complete ? "complete" : "INCOMPLETE");
  return complete ? 0 : 1;
}
