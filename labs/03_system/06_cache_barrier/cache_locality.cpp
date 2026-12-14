#include <iostream>
#include <vector>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <cassert>
constexpr std::size_t N = 4096;
using Clock = std::chrono::steady_clock;
uint64_t row_scan(const std::vector<uint32_t>& data) {
    uint64_t sum = 0;
    for (std::size_t i=0; i<N; ++i)
        for (std::size_t j=0; j<N; ++j)
            sum += data[i*N+j];
    return sum;
}
uint64_t column_scan(const std::vector<uint32_t>& data) {
    uint64_t sum = 0;
    for (std::size_t j=0; j<N; ++j)
        for (std::size_t i=0; i<N; ++i)
            sum += data[i*N+j];
    return sum;
}
template<typename Func>
double measure(const char* name, Func func, const std::vector<uint32_t>& data) {
    auto start = Clock::now();
    uint64_t result = func(data);
    auto end = Clock::now();
    double ms = std::chrono::duration<double,std::milli>(end-start).count();
    std::cout << name << ": " << ms << " ms, sum = " << result << '\n';
    const uint64_t n = data.size();
    assert(result == (n/100)*4950 + (n%100)*(n%100-1)/2);
    return ms;
}
int main() {
    std::vector<uint32_t> data(N*N);
    for (std::size_t i=0; i<data.size(); ++i) data[i]=static_cast<uint32_t>(i%100);
    std::cout << std::fixed << std::setprecision(3);
    for (int round=0; round<4; ++round) {
        std::cout << "\nRound " << round+1 << '\n';
        double row_ms, col_ms;
        if (round%2==0) {
            row_ms=measure("Row scan",row_scan,data);
            col_ms=measure("Column scan",column_scan,data);
        } else {
            col_ms=measure("Column scan",column_scan,data);
            row_ms=measure("Row scan",row_scan,data);
        }
        if (row_ms>0) std::cout << "Ratio: " << col_ms/row_ms << "x\n";
    }
}
