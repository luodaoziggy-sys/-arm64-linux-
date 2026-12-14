/* Freestanding alternative for inspecting ARM64 instructions without a C++ sysroot. */
void publish(unsigned *flag) { __atomic_store_n(flag,1,__ATOMIC_RELEASE); }
unsigned acquire(unsigned *flag) { return __atomic_load_n(flag,__ATOMIC_ACQUIRE); }
unsigned relaxed_load(unsigned *flag) { return __atomic_load_n(flag,__ATOMIC_RELAXED); }
void relaxed_store(unsigned *flag) { __atomic_store_n(flag,1,__ATOMIC_RELAXED); }
