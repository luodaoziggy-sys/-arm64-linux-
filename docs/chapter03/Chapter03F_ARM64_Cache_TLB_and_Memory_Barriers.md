# Chapter 03-F：Cache、TLB 与内存屏障

> 第三章最后一节。面向嵌入式 Linux、C/C++ 并发和驱动开发。沿用 03-D 的 V0.2 网关，本节不修改裸机工程。

## 1. 学习目标

掌握缓存层次、缓存行、局部性、组相联、写策略、缓存一致性、伪共享、TLB、ASID、volatile、atomic、acquire/release、DMB/DSB/ISB、DMA 缓存维护。重点是理解机制与接口选择，不要求实现缓存控制器。

## 2. Cache 基本原理

CPU 与 DRAM 存在访问延迟差距。Cache 保存部分指令和数据，命中时可以避免访问较慢的下一级存储；缺失时由硬件获取相应数据。典型层次如下（具体组织因 CPU 而异）：

```text
              Registers         小、快
                  |
            +-----+-----+
            |           |
         L1 I$       L1 D$
         指令         数据
            |           |
            +-----+-----+
                  |
             Unified L2
                  |
              L3 (可选)
                  |
                 DRAM           大、慢
```

SCTLR_EL1.M（bit 0）控制 MMU；C（bit 2）控制数据访问缓存行为；I（bit 12）控制指令访问缓存行为。不能仅凭 C/I 位断定所有地址均可缓存，还需要考虑内存属性和架构配置。不要在 V0.2 工程中随意开启 Cache/MMU。

## 3. Cache Line 与局部性

假设缓存行 64 B、int 4 B、数组起点按 64 B 对齐：每行包含 16 个 int。64 B 是常见值，不是所有 ARM64 的固定大小。

```text
低地址                                               高地址
| a[0] | a[1] | a[2] | a[3] | ... | a[15] |  Line 0
| a[16]| a[17]| a[18]| a[19]| ... | a[31] |  Line 1
                        ^
读取 a[3] 时，可能将整个 Line 0 载入缓存
```

- 时间局部性：最近访问的数据可能再次访问。
- 空间局部性：相邻地址可能很快被访问。

C/C++ 二维数组按行存放，地址为 base + (i*N+j)*sizeof(element)。行优先遍历通常比列优先更适合缓存、预取和 TLB。

```text
行优先： 0 → 1 → 2 → 3     列优先： 0   1   2   3
        4 → 5 → 6 → 7               ↓   ↓   ↓   ↓
        8 → 9 →10 →11               4   5   6   7
                                   ↓   ↓   ↓   ↓
                                   8   9  10  11
```

std::vector 连续存储，std::list 节点不保证连续，因此顺序遍历 vector 通常具有更好的局部性，但实际性能仍取决于工作负载。

## 4. Cache 映射方式与缺失

| 映射方式 | 特点 |
|---|---|
| Direct Mapped | 每块只能映射到一个指定缓存行 |
| Fully Associative | 可放在任意缓存行 |
| Set Associative | 映射到一组，组内任意一路 |

32 KiB、64 B/line、4-way 的示例：总行数 = 32768/64=512；组数=512/4=128。简化地址划分为 offset 6 位、set index 7 位、其余为 tag。真实硬件可能使用虚拟索引、物理标签或更复杂的索引函数。

```text
         Way0   Way1   Way2   Way3
Set 0   [64B]  [64B]  [64B]  [64B]
Set 1   [64B]  [64B]  [64B]  [64B]
 ...
Set127  [64B]  [64B]  [64B]  [64B]
```

三类典型缺失：Compulsory（首次访问）、Capacity（工作集超容量）、Conflict（组内竞争）。多核一致性失效也可能引起缺失。

## 5. Write-back 与 Write-through

| 特点 | Write-back | Write-through |
|---|---|---|
| 写入 | 可先修改缓存 | 写入向下一级传递 |
| 脏行 | 需要追踪 | 通常无需延迟写回的脏行 |
| 流量 | 通常较低 | 通常较高 |

```text
初始：Cache=10，Memory=10
WB 写 20：Cache=20 (Dirty)，Memory=10
Clean 后：Cache=20 (Clean)，Memory=20  （简化单级示意）
WT 写 20：Cache=20，写入向下一级传递（可能有写缓冲）
```

Write-back 的最新数据不一定已进入 DRAM，但一致性域内其他 CPU 可通过协议获取最新副本。Clean 的实际目标是架构定义的点，不一定是 DRAM。

## 6. Cache 一致性与 MESI

不同 CPU 缓存同一位置时，硬件一致性协议协调副本和写权限。MESI 是教学模型，实际 ARM SoC 可能使用其他协议。

| 状态 | 含义 |
|---|---|
| M | Modified：已修改、有效的独占副本 |
| E | Exclusive：干净的独占副本 |
| S | Shared：可共享的有效副本 |
| I | Invalid：无效 |

| 步骤 | CPU0 | CPU1 | 简化共享存储 |
|---|---|---|---|
| 初始 | I | I | 10 |
| CPU0 读取 | E:10 | I | 10 |
| CPU1 读取 | S:10 | S:10 | 10 |
| CPU0 写入 | M:20 | I | 10 |
| CPU1 再读 | S:20 | S:20 | 20 |

最后一步是简化 MESI 模型，不保证真实 DRAM 在该时刻已经更新。

**一致性不等于内存顺序。** 同一地址的更新协调不等于不同地址的访问按源代码顺序被其他核心观察。发布 data 后设置 ready 仍需要适当同步。

## 7. False Sharing（伪共享）

```text
CPU0 修改 a       CPU1 修改 b
     |                  |
     +---[ a | b | padding ]---+
          同一缓存行反复转移所有权

优化： [ a | padding ]   [ b | padding ]
           CPU0              CPU1
```

```cpp
struct Counters {
    alignas(64) std::atomic<uint64_t> a{0};
    alignas(64) std::atomic<uint64_t> b{0};
};
```

不同变量没有逻辑上的同一对象竞争，但共享缓存行会增加一致性流量。伪共享主要影响性能，不必然导致错误。C++17 的 `std::hardware_destructive_interference_size`（<new>）提供实现定义的布局建议，不是运行时硬件探测。对齐增加空间成本，应针对高频跨核写入数据。

03-D Ring Buffer 的 head/tail 在单核 IRQ 保护下不涉及跨核伪共享。以后实现多核 SPSC 时，可分开对齐，但对齐本身不能保证线程安全。

## 8. TLB 与 ASID

```text
VA → TLB lookup ─ hit ───────────┐
          |                      |
         miss                    |
          ↓                      ↓
    硬件页表查询 → 填充 TLB → PA + 权限/属性
          |
     无效映射等 → 异常
```

Cache 缓存指令/数据；TLB 缓存地址转换及属性。TLB Miss 不等于 Page Fault：有效页表可通过硬件查询恢复。

ASID 用于区分地址空间的非全局条目，例如进程 A、B 都使用 VA 0x10000，却分别映射到不同 PA。ASID 复用时也需要正确维护旧条目。

页表修改后可能需要 TLBI 防止使用陈旧转换。xv6 使用 `sfence.vma`，ARM64 常见维护序列示意：

```asm
dsb ishst
tlbi vmalle1is
dsb ish
isb
```

前置 DSB 使相关页表写入满足顺序要求；TLBI 无效化相应转换；后置 DSB 等待维护完成；ISB 同步本地指令上下文。实际更新可能要求 Break-Before-Make、特定 ASID/VA 范围、多核同步，不能把这个序列当作任意 PTE 修改的完整实现。Linux 提供 flush_tlb_page/range 等接口。

## 9. volatile 与原子性

裸机 MMIO 使用 `*(volatile uint32_t *)addr` 保留规定的访问，例如等待 UART_FR 改变。volatile 不建立 Device Memory 属性，不保证跨核顺序，也不保证复合操作原子性。

```text
count++ 的读改写交错示意
CPU0                  CPU1                 count
读取 0                读取 0                 0
寄存器 +1             寄存器 +1              0
写回 1                                       1
                      写回 1                 1
```

实际 C++ 中并发访问普通/volatile 对象，至少一方写入且没有同步，会构成数据竞争并产生未定义行为；上图只是硬件层直观示意，不是语言保证的结果。

```cpp
std::atomic<int> count{0};
count.fetch_add(1, std::memory_order_relaxed);
```

| 机制 | 原子读改写 | 线程同步 | MMIO |
|---|---|---|---|
| 普通变量 | 不保证 | 不保证 | 不直接使用 |
| volatile | 不保证 | 不保证 | 裸机常用，需正确硬件属性 |
| atomic | 支持 | 取决于内存顺序 | 通常不适用 |

## 10. 内存顺序

编译器优化、乱序执行、Store Buffer 等可能影响访问的可观察顺序。ARM64 是弱内存顺序架构。原子性与顺序是不同问题。

| C++ 内存顺序 | 用途 |
|---|---|
| relaxed | 原子性及该原子对象的修改顺序，不发布其他数据 |
| acquire | 获取发布的数据 |
| release | 发布之前准备的数据 |
| acq_rel | 兼具获取/发布的读改写 |
| seq_cst | 额外提供 seq_cst 操作的单一总序约束（默认） |

## 11. Acquire/Release 数据发布

```cpp
int data = 0;
std::atomic<bool> ready{false};
// Producer
data = 100;
ready.store(true, std::memory_order_release);
// Consumer
while (!ready.load(std::memory_order_acquire)) {}
std::cout << data;
```

```text
Producer data=100
       | sequenced-before
release store ready=true
       | synchronizes-with（读取到对应发布值）
acquire load ready=true
       | sequenced-before
Consumer 读取 data=100
```

通过 happens-before，普通 data 的一次写和一次读得到同步。反复复用需要额外的所有权交接或锁。不要用 relaxed flag 替代上述同步。

ARM64 常见实现：relaxed load/store 对应 LDR/STR；acquire load 对应 LDAR；release store 对应 STLR。具体实现取决于编译器及目标特性。

xv6 自旋锁的 `__sync_lock_test_and_set` 不仅需要原子获取，也需要适当同步语义。普通 C++ 项目优先采用 std::mutex、std::lock_guard，而非手写汇编锁。

## 12. ARM64 屏障

| 指令 | 作用 | 典型场景 |
|---|---|---|
| DMB | 约束指定内存访问的可观察顺序 | 多核数据同步 |
| DSB | 等待相关操作达到规定完成条件，再继续执行 | TLB/Cache 维护、特定设备操作 |
| ISB | 同步后续指令执行上下文 | 修改 VBAR 等系统寄存器 |

```asm
str w0, [x1]
dmb ish
str w2, [x3]
```

```asm
dsb sy
```

```asm
msr VBAR_EL1, x0
isb
```

DMB 不要求把所有脏数据写入 DRAM；DSB 完成条件也不是通用的外设内部工作完成保证；ISB 不刷新数据缓存。三者都不是自动清空整个 Cache 的指令。

| 后缀 | 含义 |
|---|---|
| SY | Full System |
| ISH | Inner Shareable |
| OSH | Outer Shareable |
| NSH | Non-shareable |
| ST | 存储访问相关屏障类型 |
| LD | 加载访问相关屏障类型 |

例如 DMB ISHST 是 inner-shareable store 屏障。按实际共享域与访问类型选择，而不是所有场景都使用 DSB SY。

## 13. 编译器屏障与硬件屏障

```c
__asm__ volatile("" ::: "memory"); // 编译器屏障
__asm__ volatile("dmb ish" ::: "memory"); // 编译器 + CPU 屏障
```

memory clobber 告诉编译器汇编可能访问未知内存，限制相关访问跨越该位置；空汇编通常不产生硬件指令。03-A/03-D 中 `msr daifset,#2` 配合 memory clobber 用于单核临界区，关闭本地 IRQ 不等于多核锁，也不是通用硬件内存屏障。

插入硬件 DMB 不能自动修复 ISO C++ 数据竞争。优先使用语言或内核提供的同步接口。

## 14. DMA 与缓存维护

```text
CPU 写入 20 → Cache (Dirty:20)
                       | 尚未写回
                    DRAM:10 ← 非一致性 DMA 读取旧值
```

CPU→Device：在交接前需要平台规定的同步，使设备能观察数据。Device→CPU：需要在正确的所有权边界处理缓存，使 CPU 不再读旧副本。不能在设备拥有缓冲区时随意访问。DMA 方向、缓存行共享、对齐和映射生命周期都很重要。

| 操作 | 指令示例 | 含义 |
|---|---|---|
| Clean | dc cvac, x0 | 按 VA 清理到 PoC |
| Invalidate | dc ivac, x0 | 按 VA 失效到 PoC |
| Clean+Invalidate | dc civac, x0 | 清理并失效到 PoC |

不正确失效包含其他脏数据的缓存行可能丢失数据。实际维护需要遍历范围及合适屏障，不应直接复制单条指令作为完整 DMA 同步。

Linux API 示例（省略设备初始化）：

```c
dma_addr_t handle;
void *buf = dma_alloc_coherent(dev, size, &handle, GFP_KERNEL);
if (!buf) return -ENOMEM;
/* 使用后，在设备停止访问时释放 */
dma_free_coherent(dev, size, buf, handle);
```

```c
dma_addr_t addr = dma_map_single(dev, buffer, size, DMA_TO_DEVICE);
if (dma_mapping_error(dev, addr)) return -EIO;
/* 提交设备并等待完成，期间遵守所有权约定 */
dma_unmap_single(dev, addr, size, DMA_TO_DEVICE);
```

长期 streaming 映射需要按 API 使用 dma_sync_single_for_cpu/device 等。DMA 地址不一定等于 CPU 物理地址。即使 coherent DMA 也仍可能需要 dma_wmb/rmb 等顺序约束。

## 15. Lab 环境与缓存参数

```bash
cd ~/Embedded-Edge-Gateway/labs/03_system
mkdir -p 06_cache_barrier
cd 06_cache_barrier
lscpu
lscpu -C
for d in /sys/devices/system/cpu/cpu0/cache/index*; do
    echo "===== $d ====="
    for f in level type size coherency_line_size ways_of_associativity number_of_sets; do
        printf '%s: ' "$f"; cat "$d/$f"
    done
done
```

在真实宿主机上观察性能；QEMU TCG 时间不能代表真实 Cortex-A57 缓存性能。

## 16. 实验一：行优先与列优先

64 MiB 数组；四轮交替测试，输出和断言避免结果被忽略。列访问跨 16 KiB，差异包含 Cache、TLB、预取、编译优化等多种因素。

文件：`cache_locality.cpp`

```cpp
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
```

```bash
g++ -std=c++17 -Wall -Wextra -O2 cache_locality.cpp -o cache_locality
./cache_locality
# 可选：需要 perf 及权限，统计为整个程序合计
perf stat -e cycles,instructions,cache-references,cache-misses ./cache_locality
perf list | grep -i tlb
```

## 17. 实验二：False Sharing

两个线程分别进行 500 万次 relaxed 原子增量；起跑标志减少启动先后差异。64 B 对齐仅适用于对应硬件，未绑定 CPU，测量包含调度和 join 开销。atomic RMW 避免循环被简化为一次普通赋值。

文件：`false_sharing.cpp`

```cpp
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
```

```bash
g++ -std=c++17 -Wall -Wextra -O2 -pthread false_sharing.cpp -o false_sharing
./false_sharing
```

## 18. 实验三：Acquire/Release

一次性发布普通 SensorData，通过原子 ready 建立同步；不是可重复使用的无锁队列。

文件：`atomic_publish.cpp`

```cpp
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
```

```bash
g++ -std=c++17 -Wall -Wextra -O2 -pthread atomic_publish.cpp -o atomic_publish
./atomic_publish
```

## 19. 实验四：ARM64 原子汇编

在用户的 GNU ARM64 C++ 环境中执行。典型输出为 publish: STLR；acquire: LDAR；relaxed_load: LDR；relaxed_store: STR。

文件：`atomic_asm.cpp`

```cpp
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
```

```bash
aarch64-linux-gnu-g++ -std=c++17 -mcpu=cortex-a57 -O2 -S atomic_asm.cpp -o atomic_asm.s
cat atomic_asm.s
```

### 19.1 无 C++ sysroot 的替代汇编实验

当前环境无 GNU ARM64 C++ 交叉编译器，额外使用 Clang 的 __atomic 内建函数验证相同类别的操作。它不是原 C++ 文件的 ARM64 构建结果。

```c
/* Freestanding alternative for inspecting ARM64 instructions without a C++ sysroot. */
void publish(unsigned *flag) { __atomic_store_n(flag,1,__ATOMIC_RELEASE); }
unsigned acquire(unsigned *flag) { return __atomic_load_n(flag,__ATOMIC_ACQUIRE); }
unsigned relaxed_load(unsigned *flag) { return __atomic_load_n(flag,__ATOMIC_RELAXED); }
void relaxed_store(unsigned *flag) { __atomic_store_n(flag,1,__ATOMIC_RELAXED); }
```

```bash
clang --target=aarch64-none-elf -mcpu=cortex-a57 -O2 -S atomic_builtin.c -o atomic_builtin_aarch64.s
```

实际汇编关键指令：

```asm
publish:       // mov w8, #1
    stlr w8, [x0]
acquire:
    ldar w0, [x0]
relaxed_load:
    ldr w0, [x0]
relaxed_store: // mov w8, #1
    str w8, [x0]
```

## 20. Linux 驱动对应接口

| 接口 | 作用 |
|---|---|
| barrier() | 编译器屏障 |
| smp_mb/rmb/wmb() | SMP 内存顺序 |
| smp_load_acquire/store_release() | 获取/发布 |
| spin_lock/mutex_lock() | 互斥与同步 |
| READ_ONCE/WRITE_ONCE() | 约束指定访问，不是完整同步 |
| dma_rmb/dma_wmb() | DMA 共享内存顺序 |
| readl/writel() | MMIO 访问 |

```c
spin_lock_irqsave(&dev->lock, flags);
/* 操作共享 Ring Buffer */
spin_unlock_irqrestore(&dev->lock, flags);
```

同时提供本地 IRQ 保护和锁的跨核互斥及同步。注意锁类型及上下文限制，不能在自旋锁临界区执行可能睡眠的操作；具体 Linux PREEMPT_RT 配置也可能影响锁实现。

## 21. 实际测试记录

环境：x86_64 KVM 虚拟化宿主，AMD EPYC 9V74（系统报告），缓存行 64 B，GCC。三个宿主机程序使用 `-std=c++17 -Wall -Wextra -Werror -pthread -fsanitize=undefined` 分别以 O0/O2 编译并运行。增加了扫描求和和两个计数器的断言。未报告 UBSan 异常；UBSan 不是数据竞争检测器。

```text
=== cache_locality O0 (UBSan) ===

Round 1
Row scan: 64.293 ms, sum = 830471520
Column scan: 91.245 ms, sum = 830471520
Ratio: 1.419x

Round 2
Column scan: 88.911 ms, sum = 830471520
Row scan: 56.521 ms, sum = 830471520
Ratio: 1.573x

Round 3
Row scan: 55.729 ms, sum = 830471520
Column scan: 91.275 ms, sum = 830471520
Ratio: 1.638x

Round 4
Column scan: 91.526 ms, sum = 830471520
Row scan: 57.854 ms, sum = 830471520
Ratio: 1.582x
=== false_sharing O0 (UBSan) ===
Shared cache line
  a address: 0x7fff1cd93980
  b address: 0x7fff1cd93988
  sizeof: 64
  a = 5000000, b = 5000000
  Time: 68.1395 ms
Separate cache lines
  a address: 0x7fff1cd93940
  b address: 0x7fff1cd93980
  sizeof: 128
  a = 5000000, b = 5000000
  Time: 12.4672 ms
=== atomic_publish O0 (UBSan) ===
Temperature: 253
Pressure: 1024
Publish test: PASS
=== cache_locality O2 (UBSan) ===

Round 1
Row scan: 23.263 ms, sum = 830471520
Column scan: 65.711 ms, sum = 830471520
Ratio: 2.825x

Round 2
Column scan: 66.716 ms, sum = 830471520
Row scan: 23.235 ms, sum = 830471520
Ratio: 2.871x

Round 3
Row scan: 28.163 ms, sum = 830471520
Column scan: 75.934 ms, sum = 830471520
Ratio: 2.696x

Round 4
Column scan: 77.302 ms, sum = 830471520
Row scan: 26.487 ms, sum = 830471520
Ratio: 2.919x
=== false_sharing O2 (UBSan) ===
Shared cache line
  a address: 0x7ffc74de9880
  b address: 0x7ffc74de9888
  sizeof: 64
  a = 5000000, b = 5000000
  Time: 36.404 ms
Separate cache lines
  a address: 0x7ffc74de9840
  b address: 0x7ffc74de9880
  sizeof: 128
  a = 5000000, b = 5000000
  Time: 10.7023 ms
=== atomic_publish O2 (UBSan) ===
Temperature: 253
Pressure: 1024
Publish test: PASS
```

O2（含 UBSan）四轮行优先约 23.235–28.163 ms，列优先约 65.711–77.302 ms，每轮比值 2.696–2.919。伪共享单次对比 36.404 ms / 10.7023 ms，约 3.40 倍。两次计数结果均正确。数据发布测试通过。以上是当前虚拟化环境的观测值，不是用户机器的结果，也不能作为 ARM64 性能指标。未固定 CPU affinity、未隔离负载、未用硬件性能计数器，因此不能严格将全部耗时差异归因于缓存。

原 atomic_asm.cpp 已通过宿主机 GCC 编译生成 x86 汇编；ARM64 C++ 交叉编译待在用户环境运行。替代 C 内建函数已生成 ARM64 汇编，无需 QEMU。perf 未安装/未执行，GDB 不属于本节必需实验。

## 22. 验收清单

- [ ] 理解缓存行和局部性、组相联计算
- [ ] 理解 WB/WT、MESI、一致性与内存顺序区别
- [ ] 理解伪共享与 Ring Buffer 布局
- [ ] 理解 TLB、ASID 与 TLBI
- [ ] 区分 volatile、atomic、锁
- [ ] 理解 acquire/release 数据发布
- [ ] 区分 DMB、DSB、ISB 与编译器屏障
- [ ] 理解 DMA 缓存一致性和所有权
- [ ] 在自己的 Ubuntu 完成三个宿主机实验
- [ ] 使用 GNU ARM64 C++ 编译器检查 LDAR/STLR

## 23. 第三章结课与后续路线

03-A 异常级别；03-B TrapFrame/ERET；03-C GIC/Timer；03-D UART/Ring Buffer/V0.2；03-E MMU；03-F Cache/TLB/屏障。六节理论与讲义整理完成，目标机验收不能由此推定完成。

第四章建议四节：04-A Bootloader 与 ARM64 Linux 启动流程；04-B U-Boot 获取、编译、QEMU 运行；04-C 命令、环境变量、设备树；04-D 引导 Linux 内核。随后进入 Linux 内核、根文件系统、设备驱动，不再扩展裸机应用。

## 24. 参考资料

- Linux kernel documentation: https://docs.kernel.org/kernel-hacking/false-sharing.html
- Linux cache/TLB flushing: https://docs.kernel.org/core-api/cachetlb.html
- Linux memory barriers: https://docs.kernel.org/core-api/wrappers/memory-barriers.html
- Linux DMA API HOWTO: https://docs.kernel.org/core-api/dma-api-howto.html
- C++ memory order: https://en.cppreference.com/w/cpp/atomic/memory_order.html

## 25. 思考题与面试题

1. CPU 为什么需要 Cache？
2. 什么是 Cache Line？
3. 时间局部性与空间局部性？
4. 顺序遍历通常为什么更快？
5. 32 KiB、64 B、4-way 有多少组？
6. WB 与 WT 区别？
7. MESI 四状态？
8. 一致性保证所有内存顺序吗？
9. 什么是 False Sharing？
10. 为何不同变量也会伪共享？
11. 怎样缓解伪共享？
12. TLB 与 Cache 区别？
13. TLB Miss 等于 Page Fault 吗？
14. ASID 作用？
15. 为何修改页表要维护 TLB？
16. volatile 保证 count++ 原子性吗？
17. relaxed 有什么作用？
18. acquire/release 如何发布数据？
19. 原子性与内存顺序区别？
20. DMB、DSB、ISB 区别？
21. 编译器屏障与硬件屏障区别？
22. Clean 与 Invalidate 区别？
23. 非一致性 DMA 为何可能读取旧数据？
24. 关闭本地 IRQ 能代替多核锁吗？
25. Linux 为何优先使用 DMA API？
26. 一次性发布可以直接循环复用吗？
27. coherent DMA 是否不需要任何屏障？

## 26. 参考答案

1. 缓解处理器与主存的速度差距，减少下一级访问。
2. 缓存管理的基本块，常见 64 B。
3. 重复访问与相邻地址访问。
4. 缓存行利用率和预取更好，也可能降低 TLB 开销。
5. 32768/64/4=128。
6. WB 可延迟写回；WT 将每次写入向下传递。
7. Modified、Exclusive、Shared、Invalid。
8. 不能，同一位置的协调不同于跨地址访问顺序。
9. 不同变量共享缓存行产生额外一致性流量。
10. 一致性通常以缓存行为粒度。
11. 调整布局、对齐、填充、每核数据。
12. TLB 缓存转换；Cache 缓存指令和数据。
13. 不等于，页表查询可能成功。
14. 区分地址空间非全局条目，减少刷新。
15. 避免使用陈旧转换。
16. 不能，复合读改写不具备原子保证。
17. 提供原子性及该对象修改顺序，不建立普通数据发布同步。
18. acquire 读取对应 release 的值建立同步与 happens-before。
19. 单次操作的不可分割性与多次操作的可观察顺序。
20. 顺序、规定完成条件、指令上下文同步。
21. 限制编译优化与约束处理器行为。
22. 写回到指定点与使缓存行失效。
23. 最新数据可能还在 CPU 脏缓存行。
24. 不能，其他核心仍可访问。
25. 由平台实现处理 DMA 地址、映射、缓存与同步要求。
26. 不可以，需要额外所有权交接或同步。
27. 不是，描述符发布等仍需顺序保证。
