shmemcore is a minimal API for OpenSHMEM 1.4+. It is a minimal set of operations from which the majority of the OpenSHMEM specification can be implemented. This has two parallel purposes: (1) to provide emergent networks a lightweight API surface to implement to enable performance evaluation of core OpenSHMEM behavior, and (2) to surface small, well-defined contracts for agent-oriented development and testing of more complex OpenSHMEM behaviors. 

Key functions:
• shmemc_alloc()
• shmemc_put()
• shmemc_get()
• shmemc_quiet()
• shmemc_fence()
• shmemc_barrier?
Atomics…
