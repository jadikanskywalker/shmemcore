# Developer checks for the shmemcore header and the example transports.
#   make check            compile everything strictly, run the validator and the derivation and
#                         dispatch tests, check that API.md has a card
#                         for every function in the operations table, and check C++ compatibility
#   make check BUILD=dir  put build products somewhere else
#   make check-transport TRANSPORT=name SOURCES=files   check one transport, no shmemlight needed
CC      ?= gcc
CXX     ?= g++
CFLAGS  := -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude
BUILD   ?= build

.PHONY: check check-transport clean
check:
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -c tests/header_check.c -o $(BUILD)/header_check.o
	$(CC) $(CFLAGS) -c tests/transport_ids_check.c -o $(BUILD)/transport_ids_check.o
	$(CC) $(CFLAGS) tests/validate_check.c examples/fpga_transport.c examples/cma_transport.c -o $(BUILD)/validate_check
	$(BUILD)/validate_check
	$(CC) $(CFLAGS) tests/derive_check.c -o $(BUILD)/derive_check
	$(BUILD)/derive_check
	@for f in $$(awk '/typedef struct shmemc_operations \{/,/\} shmemc_operations_t;/' include/shmemcore.h | grep -o '(\*[a-z_]*)' | tr -d '(*)'); do \
	  grep -q "^### .$$f.$$" API.md || { echo "API.md has no card for $$f"; exit 1; }; done
	printf '#include "shmemcore.h"\n#include "shmemcore_dispatch.h"\nint main(){ shmemc_operations_t o = {}; return shmemc_transport_is_complete(0, &o); }\n' > $(BUILD)/cxx_check.cpp
	$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude -D'SHMEMC_TRANSPORTS(X)=X(demo)' -fsyntax-only $(BUILD)/cxx_check.cpp
	$(MAKE) --no-print-directory check-transport TRANSPORT=cma SOURCES=examples/cma_transport.c
	$(MAKE) --no-print-directory check-transport TRANSPORT=fpga SOURCES=examples/fpga_transport.c
	@echo "make check: ok"

# Check one transport with no shmemlight:
#   make check-transport TRANSPORT=cma SOURCES=examples/cma_transport.c
check-transport:
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -DTRANSPORT=$(TRANSPORT) tests/check_transport.c $(SOURCES) -o $(BUILD)/check_$(TRANSPORT)
	$(BUILD)/check_$(TRANSPORT)

clean:
	rm -rf build
