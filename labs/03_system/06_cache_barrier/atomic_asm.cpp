#include <atomic>
extern "C" void publish(std::atomic<unsigned int>* flag) {
    flag->store(1,std::memory_order_release);
}
extern "C" unsigned int acquire(std::atomic<unsigned int>* flag) {
    return flag->load(std::memory_order_acquire);
}
extern "C" unsigned int relaxed_load(std::atomic<unsigned int>* flag) {
    return flag->load(std::memory_order_relaxed);
}
extern "C" void relaxed_store(std::atomic<unsigned int>* flag) {
    flag->store(1,std::memory_order_relaxed);
}
