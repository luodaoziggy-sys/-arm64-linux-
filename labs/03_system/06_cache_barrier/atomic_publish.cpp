#include <atomic>
#include <iostream>
#include <thread>
#include <cassert>
struct SensorData { int temperature; int pressure; };
SensorData sensor{0,0};
std::atomic<bool> ready{false};
void producer() {
    sensor.temperature=253;
    sensor.pressure=1024;
    ready.store(true,std::memory_order_release);
}
void consumer() {
    while (!ready.load(std::memory_order_acquire)) std::this_thread::yield();
    std::cout << "Temperature: " << sensor.temperature << '\n';
    std::cout << "Pressure: " << sensor.pressure << '\n';
    assert(sensor.temperature==253);
    assert(sensor.pressure==1024);
}
int main() {
    std::thread t1(producer), t2(consumer);
    t1.join(); t2.join();
    std::cout << "Publish test: PASS\n";
}
