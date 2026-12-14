#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <thread>
#include <cassert>
constexpr uint64_t N=5000000;
constexpr std::size_t CACHE_LINE=64;
struct alignas(CACHE_LINE) SharedLine {
    std::atomic<uint64_t> a{0};
    std::atomic<uint64_t> b{0};
};
struct SeparateLine {
    alignas(CACHE_LINE) std::atomic<uint64_t> a{0};
    alignas(CACHE_LINE) std::atomic<uint64_t> b{0};
};
template<typename T>
void benchmark(const char* name) {
    T counters;
    std::atomic<int> ready{0};
    std::atomic<bool> start{false};
    auto worker=[&](std::atomic<uint64_t>& value) {
        ready.fetch_add(1,std::memory_order_release);
        while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        for (uint64_t i=0; i<N; ++i) value.fetch_add(1,std::memory_order_relaxed);
    };
    std::thread t1([&]{worker(counters.a);});
    std::thread t2([&]{worker(counters.b);});
    while (ready.load(std::memory_order_acquire)!=2) std::this_thread::yield();
    auto begin=std::chrono::steady_clock::now();
    start.store(true,std::memory_order_release);
    t1.join(); t2.join();
    auto end=std::chrono::steady_clock::now();
    double ms=std::chrono::duration<double,std::milli>(end-begin).count();
    std::cout << name << '\n' << "  a address: " << static_cast<void*>(&counters.a)
              << '\n' << "  b address: " << static_cast<void*>(&counters.b)
              << '\n' << "  sizeof: " << sizeof(T)
              << '\n' << "  a = " << counters.a.load() << ", b = " << counters.b.load()
              << '\n' << "  Time: " << ms << " ms\n";
    assert(counters.a.load()==N && counters.b.load()==N);
}
int main() {
    benchmark<SharedLine>("Shared cache line");
    benchmark<SeparateLine>("Separate cache lines");
}
