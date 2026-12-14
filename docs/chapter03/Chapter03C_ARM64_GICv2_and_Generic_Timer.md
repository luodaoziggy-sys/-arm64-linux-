# Chapter 03-C：GICv2 中断控制器与 ARM Generic Timer

> 工程：`~/Embedded-Edge-Gateway/labs/03_system/03_gic_timer`  
> 平台：QEMU virt，Cortex-A57，单核，128 MiB RAM，GICv2，secure=off，virtualization=off，EL1h。  
> 目标：在串口阻塞轮询期间响应周期性 Timer IRQ，为 03-D 的中断驱动网关打基础。

## 1. 学习目标与范围

本节是第三章重点。掌握 GICD/GICC、SGI/PPI/SPI、Pending/Active、IAR/EOIR、电平与边沿触发、Generic Timer，以及从外设到 CPU 再返回主程序的完整流程。复用 03-B 的 288 字节 TrapFrame，不重复启动汇编、UART 和 printf 的实现。暂不展开 GICv3、安全分组、多核路由、嵌套 IRQ、精确周期调度。

## 2. 轮询、中断与 DMA

```text
Polling：CPU ──读 FR──读 FR──读 FR──读数据──继续
                         ↑ 数据到达
IRQ：    CPU ──原程序──┬──ISR──┬──原程序──
                      ↑ IRQ    └ ERET
DMA：    CPU ──配置 DMA──────────其他任务──
                DMA ───搬运数据──────完成通知
```

| 方式 | 事件检查 | 数据搬运 | 典型应用 |
|---|---|---|---|
| Polling | CPU 主动查询 | CPU | 启动、短时等待 |
| IRQ | 硬件通知 | 通常 CPU | UART、Timer、GPIO |
| DMA | 设备/DMA 控制器 | DMA | 大块数据、音视频、网卡 |

中断不一定比轮询更快：高频中断也有上下文保存、应答、返回开销。单核主程序和 ISR 是交替执行，不是并行。本节仍使用阻塞 UART，只有定时中断计数，未实现周期性实际采样。

## 3. GICv2 硬件结构

```text
UART SPI33   RTC SPI34   Generic Timer PPI27
      \          |          /
       +--------------------+
       | Distributor (GICD)| 0x08000000
       | enable/priority/   |
       | pending/route      |
       +---------+----------+
                 |
       +---------v----------+
       | CPU Interface GICC | 0x08010000
       | PMR/IAR/EOIR       |
       +---------+----------+
                 | IRQ
       +---------v----------+
       | CPU0 / DAIF.I      |
       | VBAR_EL1 + 0x280   |
       +--------------------+
```

GIC 管理、过滤和分发请求，而不是产生 Timer 到期或 UART 接收事件。GICD 负责中断使能、优先级、触发方式及 SPI 路由；GICC 负责当前 CPU 的优先级过滤、应答和结束。地址仅适用于当前虚拟平台。

## 4. 中断编号与设备树

| 类型 | INTID | 用途 |
|---|---|---|
| SGI | 0–15 | 软件生成中断，IPI |
| PPI | 16–31 | 每核私有外设，例如 Timer |
| SPI | 32–1019 | 共享外设，例如 UART |
| 特殊 | 1020–1023 | 特殊或伪中断编号 |

实际实现不一定提供全部编号。PPI 每核独立，不通过 ITARGETSR 设置路由；SPI 可配置目标 CPU。本节 Virtual Timer=27，Non-secure EL1 Physical Timer=30，UART0=33，RTC=34。

设备树三单元描述 `<0 1 4>`：0 表示 SPI，1 是 SPI 内部编号，4 表示高电平触发，所以 INTID=32+1=33。PPI 27 的类型内部编号为 11。Linux IRQ domain 分配的逻辑 IRQ 不必等于硬件 INTID。

可在主机验证当前机器配置：

```bash
qemu-system-aarch64 -machine virt,gic-version=2,secure=off,virtualization=off,dumpdtb=virt.dtb -cpu cortex-a57 -smp 1 -m 128M
dtc -I dtb -O dts virt.dtb > virt.dts
grep -A12 -E 'timer \{|pl011@|intc@' virt.dts
```

## 5. 中断生命周期

```text
Inactive --请求--> Pending --读 IAR--> Active
   ^                   ^                 |
   |                   |                 | 新请求/持续有效条件
   |                   |                 v
   +--EOI (无待处理)---+--------- Active + Pending
                       ^                 |
                       +----EOI----------+
```

图为简化模型，实际变化依赖触发类型、有效电平及 EOI 模式。当前配置采用合并的 priority drop/deactivation，不使用独立 DIR。IAR 读取有效中断会应答，EOIR 使用完整 IAR 返回值；特殊 INTID 不执行普通 EOI。

外设中断源处理与 GIC EOI 是不同操作。对于电平触发，必须消除当前设备中断条件，再结束中断，否则可能反复进入 ISR。清除 GIC Pending 不能替代处理持续有效的外设中断线。

## 6. 边沿触发与电平触发

```text
Edge:  ____|‾‾|________|‾‾|____
           ↑           ↑   关注跳变
Level: ____|‾‾‾‾‾‾‾‾‾‾|_______
           <持续有效>       关注电平
```

Generic Timer 达到比较值时持续产生到期条件，直到比较值被推进、定时器被屏蔽或关闭。UART 接收中断也应处理 FIFO 和对应状态。边沿事件也不意味着任意数量的事件均可被无损计数，GIC Pending 不是无限事件队列。

## 7. GIC Distributor 寄存器与位域计算

基址 0x08000000。

| 寄存器 | 偏移 | 功能 |
|---|---:|---|
| CTLR | 0x000 | Distributor 控制 |
| TYPER | 0x004 | 中断编号空间规模 |
| ISENABLERn | 0x100 | 写 1 使能 |
| ICENABLERn | 0x180 | 写 1 禁用 |
| ISPENDRn | 0x200 | 设置 Pending |
| ICPENDRn | 0x280 | 清除 Pending |
| ISACTIVERn | 0x300 | 查询/设置 Active |
| ICACTIVERn | 0x380 | 清除 Active |
| IPRIORITYRn | 0x400 | 每 INTID 一字节优先级 |
| ITARGETSRn | 0x800 | SPI 目标 CPU |
| ICFGRn | 0xC00 | 每 INTID 两位触发配置 |
| SGIR | 0xF00 | 软件生成中断 |

计算 ISENABLER：`index = id / 32; bit = id % 32; address = base + 0x100 + index*4; mask = 1U << bit`。

| INTID | index | bit | enable 地址 | mask | 优先级字节地址 |
|---:|---:|---:|---|---|---|
| 27 | 0 | 27 | 0x08000100 | 0x08000000 | 0x0800041B |
| 30 | 0 | 30 | 0x08000100 | 0x40000000 | 0x0800041E |
| 33 | 1 | 1 | 0x08000104 | 0x00000002 | 0x08000421 |

ISENABLER 写 0 不改变其他位，因此不用普通读改写。ICENABLER 类似，写 1 禁用对应位。SGI 的使能有特殊规则。

ICFGR：每 16 个 INTID 一个 32 位寄存器，`index=id/16; shift=(id%16)*2`，高位控制边沿/电平。UART33 对应 0x08000C08 的 Bit3，清零配置电平触发；修改 SPI 配置前应禁用该中断。本节不改变 PPI 的触发配置。

TYPER 的 ITLinesNumber 是低 5 位：`32*((typer & 31)+1)`，例如 8 对应 288 个编号。限制普通编号小于 1020，最后不足 32 位的寄存器掩码应排除特殊编号。

## 8. GIC CPU Interface 与优先级

基址 0x08010000。

| 寄存器 | 偏移 | 功能 |
|---|---:|---|
| CTLR | 0x00 | CPU Interface 控制 |
| PMR | 0x04 | 优先级屏蔽 |
| BPR | 0x08 | 优先级分组 |
| IAR | 0x0C | 应答，获取 INTID |
| EOIR | 0x10 | 中断结束 |
| RPR | 0x14 | 当前运行优先级 |
| HPPIR | 0x18 | 查询最高优先级 Pending |

`iar = mmio_read32(0x0801000C); intid = iar & 0x3ff;`。有效普通中断处理完后 `mmio_write32(0x08010010, iar)`。不要只写 intid，因为 SGI 等可能包含额外应答信息。特殊编号 1020–1023 不进行普通 EOI。

优先级数值越小越高：UART 0x40、Timer 0x80、默认 0xA0。PMR 设 0xFF，Timer 0x80 可通过过滤；硬件可能只实现部分高位。当前 DAIF.I 默认屏蔽 ISR 内嵌套 IRQ，即便 UART 优先级更高也不会自动抢占当前 ISR。

## 9. ARM Generic Timer

```text
CNTFRQ_EL0 ----> 计数参考频率（不是 CPU 主频）
CNTVCT_EL0 ----> 当前虚拟计数值 ------+
                                      | 比较到期条件
CNTV_CVAL_EL0 -> 绝对比较值 ----------+
CNTV_TVAL_EL0 -> 相对时间，写入时更新比较值
                                      |
CNTV_CTL_EL0 --> ENABLE/IMASK --------+--> PPI27
```

| 寄存器 | 含义 |
|---|---|
| CNTFRQ_EL0 | 参考频率 |
| CNTVCT_EL0 | 当前虚拟计数 |
| CNTV_TVAL_EL0 | 32 位有符号相对计数 |
| CNTV_CVAL_EL0 | 绝对比较值 |
| CNTV_CTL_EL0 | 控制与到期状态 |

CTL Bit0 ENABLE，Bit1 IMASK（1 屏蔽），Bit2 ISTATUS（开启时的到期状态，只读）。关闭时不依赖 ISTATUS。`CTL=1` 开启且允许输出，`CTL=0` 关闭。后缀 EL0 不意味着只能在 EL0 访问；访问权限依赖执行级别和系统配置。

TVAL 与 CVAL 示例：当前 CNTVCT=1000，TVAL=500 相当于 CVAL=1500（忽略读取和写入之间经过的计数）。TVAL 为有符号 32 位，正数间隔不得超过 INT32_MAX。

## 10. 定时参数与周期策略

`interval = CNTFRQ / hz`。若参考频率 62,500,000 Hz，目标 10 Hz，则 interval=6,250,000=0x5F5E10，名义周期 100 ms。实际使用 CNTFRQ 读取值。整数除法向下截断；频率为零、目标为零或结果越界均拒绝。

```text
理想时间轴： |----100ms----|----100ms----|----100ms----|
相对重装载： |----100ms----| ISR延迟 |----100ms----| ...
绝对重装载： deadline += interval，尽量保持固定时间基准
```

本节每次 ISR 写 TVAL 重装载，不是硬件自动周期重装载。相对重装载会累计延迟；绝对 CVAL 方案需要处理错过截止时间的问题。软件 ticks 是实际处理次数，不是精确时间，不能假定屏蔽 IRQ 时每一个理论周期都会排队。精确经过时间应使用计数器差值与参考频率。

## 11. 工程准备

```bash
cd ~/Embedded-Edge-Gateway/labs/03_system
cp -r 02_exception_handler 03_gic_timer
cd 03_gic_timer
rm -rf build
```

新增五个文件：`include/irq.h`、`include/gic.h`、`include/timer.h`、`drivers/gic.c`、`drivers/timer.c`。修改 `include/mmio.h`、`kernel/exception.c`、`kernel/main.c`、`app/command.c`、`Makefile`。复用 03-B vectors.S 和 exception.h，启动代码、链接脚本、UART、运行库、传感器与 Shell 不变。以下代码采用等价紧凑格式，保留课程逻辑；补充了最后一组有效掩码、EOI 后 DSB，以及保留 03-A 的 cpu_show_state 调用。其输出发生在 IRQ 开启之后，因此 DAIF.I 应为 0，而不是 03-A 的 1。

## 12. DAIF 控制接口：`include/irq.h`

```c
#ifndef IRQ_H
#define IRQ_H
#include <stdint.h>
static inline void irq_enable(void) { __asm__ volatile("msr daifclr, #2" ::: "memory"); }
static inline void irq_disable(void) { __asm__ volatile("msr daifset, #2" ::: "memory"); }
static inline uint64_t irq_save(void)
{
    uint64_t flags;
    __asm__ volatile("mrs %0, daif\nmsr daifset, #2" : "=r"(flags) :: "memory");
    return flags;
}
static inline void irq_restore(uint64_t flags)
{
    __asm__ volatile("msr daif, %0" :: "r"(flags) : "memory");
}
#endif
```

`irq_save()` 保存 DAIF 并屏蔽 IRQ；`irq_restore()` 恢复进入前状态。不能无条件开启 IRQ；`memory` clobber 不是硬件屏障，单核关中断不能代替多核锁。

## 13. MMIO 接口（含新增 8 位访问）：`include/mmio.h`

```c
#ifndef MMIO_H
#define MMIO_H
#include <stdint.h>
static inline uint32_t mmio_read32(uintptr_t addr)
{
    return *(volatile uint32_t *)addr;
}
static inline void mmio_write32(uintptr_t addr, uint32_t value)
{
    *(volatile uint32_t *)addr = value;
}
static inline uint8_t mmio_read8(uintptr_t addr) { return *(volatile uint8_t *)addr; }
static inline void mmio_write8(uintptr_t addr, uint8_t value) { *(volatile uint8_t *)addr = value; }
#endif
```

## 14. GIC 驱动头文件：`include/gic.h`

```c
#ifndef GIC_H
#define GIC_H
#include <stdint.h>
#define GIC_TIMER_IRQ 27U
#define GIC_UART_IRQ 33U
#define GIC_INTID_MASK 0x3FFU
#define GIC_SPECIAL_IRQ 1020U
void gic_init(void);
void gic_enable_irq(uint32_t intid);
void gic_disable_irq(uint32_t intid);
void gic_clear_pending(uint32_t intid);
void gic_set_priority(uint32_t intid, uint8_t priority);
void gic_set_target(uint32_t intid, uint8_t cpu_mask);
void gic_set_level_trigger(uint32_t intid);
uint32_t gic_acknowledge(void);
void gic_end_interrupt(uint32_t iar);
uint32_t gic_get_irq_count(void);
#endif
```

## 15. GICv2 完整驱动：`drivers/gic.c`

```c
#include <stdint.h>
#include "mmio.h"
#include "gic.h"
#define GICD_BASE 0x08000000UL
#define GICC_BASE 0x08010000UL
#define GICD_CTLR       0x000
#define GICD_TYPER      0x004
#define GICD_ISENABLER  0x100
#define GICD_ICENABLER  0x180
#define GICD_ICPENDR    0x280
#define GICD_ICACTIVER  0x380
#define GICD_IPRIORITYR 0x400
#define GICD_ITARGETSR  0x800
#define GICD_ICFGR      0xC00
#define GICC_CTLR       0x000
#define GICC_PMR        0x004
#define GICC_BPR        0x008
#define GICC_IAR        0x00C
#define GICC_EOIR       0x010
static uint32_t irq_count;
static inline void gic_barrier(void)
{
    __asm__ volatile("dsb sy\nisb" ::: "memory");
}
static int gic_valid_irq(uint32_t intid)
{
    return intid < irq_count && intid < GIC_SPECIAL_IRQ;
}
uint32_t gic_get_irq_count(void) { return irq_count; }
void gic_enable_irq(uint32_t intid)
{
    if (!gic_valid_irq(intid)) return;
    mmio_write32(GICD_BASE + GICD_ISENABLER + (intid / 32U)*4U,
                 1U << (intid % 32U));
}
void gic_disable_irq(uint32_t intid)
{
    if (!gic_valid_irq(intid)) return;
    mmio_write32(GICD_BASE + GICD_ICENABLER + (intid / 32U)*4U,
                 1U << (intid % 32U));
}
void gic_clear_pending(uint32_t intid)
{
    if (!gic_valid_irq(intid)) return;
    mmio_write32(GICD_BASE + GICD_ICPENDR + (intid / 32U)*4U,
                 1U << (intid % 32U));
}
void gic_set_priority(uint32_t intid, uint8_t priority)
{
    if (!gic_valid_irq(intid)) return;
    mmio_write8(GICD_BASE + GICD_IPRIORITYR + intid, priority);
}
void gic_set_target(uint32_t intid, uint8_t cpu_mask)
{
    if (intid < 32U || !gic_valid_irq(intid)) return;
    mmio_write8(GICD_BASE + GICD_ITARGETSR + intid, cpu_mask);
}
/* Call with SPI disabled; single-core configuration only. */
void gic_set_level_trigger(uint32_t intid)
{
    if (intid < 32U || !gic_valid_irq(intid)) return;
    uintptr_t addr = GICD_BASE + GICD_ICFGR + (intid / 16U)*4U;
    uint32_t shift = (intid % 16U)*2U;
    mmio_write32(addr, mmio_read32(addr) & ~(2U << shift));
}
uint32_t gic_acknowledge(void)
{
    return mmio_read32(GICC_BASE + GICC_IAR);
}
void gic_end_interrupt(uint32_t iar)
{
    __asm__ volatile("dsb sy" ::: "memory");
    mmio_write32(GICC_BASE + GICC_EOIR, iar);
    __asm__ volatile("dsb sy" ::: "memory");
}
/* QEMU virt, GICv2 without security extensions, CPU0, cold boot. */
void gic_init(void)
{
    mmio_write32(GICC_BASE + GICC_CTLR, 0);
    mmio_write32(GICD_BASE + GICD_CTLR, 0);
    gic_barrier();
    uint32_t typer = mmio_read32(GICD_BASE + GICD_TYPER);
    irq_count = 32U * ((typer & 0x1FU) + 1U);
    if (irq_count > GIC_SPECIAL_IRQ) irq_count = GIC_SPECIAL_IRQ;
    for (uint32_t i = 0; i < irq_count; i += 32U) {
        uint32_t mask = i == 0 ? 0xFFFF0000U : 0xFFFFFFFFU;
        if (irq_count - i < 32U) mask &= (1U << (irq_count-i))-1U;
        mmio_write32(GICD_BASE + GICD_ICENABLER + (i/32U)*4U, mask);
        mmio_write32(GICD_BASE + GICD_ICPENDR + (i/32U)*4U, mask);
        mmio_write32(GICD_BASE + GICD_ICACTIVER + (i/32U)*4U, mask);
    }
    for (uint32_t id = 16U; id < irq_count; id++) {
        gic_set_priority(id, 0xA0U);
        if (id >= 32U) gic_set_target(id, 0x01U);
    }
    mmio_write32(GICC_BASE + GICC_PMR, 0xFFU);
    mmio_write32(GICC_BASE + GICC_BPR, 0);
    mmio_write32(GICD_BASE + GICD_CTLR, 1);
    mmio_write32(GICC_BASE + GICC_CTLR, 1);
    gic_barrier();
}
```

初始化前必须屏蔽 CPU IRQ。先关闭 GICC/GICD，再禁用 PPI/SPI、清除旧状态、设置默认优先级与 CPU0 路由，最后开启接口。仅适用当前冷启动无安全扩展配置。DSB 等待规定范围内访问完成，ISB 同步指令执行上下文；不是任意场景下通用的屏障配方。

## 16. Timer 接口：`include/timer.h`

```c
#ifndef TIMER_H
#define TIMER_H
#include <stdint.h>
#define TIMER_DEFAULT_HZ 10U
int timer_init(uint32_t hz);
void timer_stop(void);
void timer_interrupt(void);
uint64_t timer_get_ticks(void);
uint64_t timer_get_frequency(void);
uint32_t timer_get_hz(void);
uint64_t timer_get_counter(void);
#endif
```

## 17. Generic Timer 完整驱动：`drivers/timer.c`

```c
#include <stdint.h>
#include <limits.h>
#include "gic.h"
#include "timer.h"
#include "irq.h"
static volatile uint64_t timer_ticks;
static uint64_t timer_frequency;
static uint32_t timer_hz;
static uint32_t timer_interval;
static uint64_t read_counter_frequency(void)
{
    uint64_t value;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(value));
    return value;
}
uint64_t timer_get_counter(void)
{
    uint64_t value;
    __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(value) :: "memory");
    return value;
}
static void timer_set_tval(uint32_t value)
{
    __asm__ volatile("msr cntv_tval_el0, %0\nisb" :: "r"((uint64_t)value) : "memory");
}
static void timer_set_control(uint64_t value)
{
    __asm__ volatile("msr cntv_ctl_el0, %0\nisb" :: "r"(value) : "memory");
}
/* Requires CPU IRQ masked and GIC initialized. */
int timer_init(uint32_t hz)
{
    timer_stop();
    if (hz == 0 || gic_get_irq_count() <= GIC_TIMER_IRQ) return -1;
    timer_frequency = read_counter_frequency();
    uint64_t interval = timer_frequency / hz;
    if (interval == 0 || interval > INT32_MAX) return -1;
    timer_interval = (uint32_t)interval;
    timer_hz = hz;
    timer_ticks = 0;
    gic_disable_irq(GIC_TIMER_IRQ);
    gic_clear_pending(GIC_TIMER_IRQ);
    gic_set_priority(GIC_TIMER_IRQ, 0x80U);
    timer_set_tval(timer_interval);
    gic_enable_irq(GIC_TIMER_IRQ);
    timer_set_control(1);
    __asm__ volatile("dsb sy\nisb" ::: "memory");
    return 0;
}
void timer_interrupt(void)
{
    timer_set_tval(timer_interval);
    timer_ticks++;
}
void timer_stop(void)
{
    uint64_t flags = irq_save();
    timer_set_control(0);
    gic_disable_irq(GIC_TIMER_IRQ);
    gic_clear_pending(GIC_TIMER_IRQ);
    __asm__ volatile("dsb sy" ::: "memory");
    irq_restore(flags);
}
uint64_t timer_get_ticks(void)
{
    uint64_t flags = irq_save();
    uint64_t value = timer_ticks;
    irq_restore(flags);
    return value;
}
uint64_t timer_get_frequency(void) { return timer_frequency; }
uint32_t timer_get_hz(void) { return timer_hz; }
```

ISR 先重新装载 TVAL，再增加 ticks。volatile 避免对异步更新的访问被省略，不提供原子性或线程同步。单核、非嵌套 IRQ 下读取使用 irq_save/restore。普通 ISR 不打印，避免串口阻塞及重入。timer_stop 保留历史计数和配置；timer_init 的契约是 IRQ 已屏蔽、GIC 已初始化。

## 18. 同步异常与 IRQ 完整分发：`kernel/exception.c`

```c
#include "gic.h"
#include "timer.h"
#include <stdint.h>
#include "exception.h"
#include "kprintf.h"
#include "uart.h"
#define EC_SVC64 0x15U
#define TEST_SVC 0x42U
volatile uint64_t exception_count;
static void exception_panic(const char *reason, const struct TrapFrame *tf)
    __attribute__((noreturn));
static void exception_panic(const char *reason, const struct TrapFrame *tf)
{
    kprintf("\n[PANIC] %s\n", reason);
    kprintf("ESR  = 0x%016llX\n", (unsigned long long)tf->esr);
    kprintf("ELR  = 0x%016llX\n", (unsigned long long)tf->elr);
    kprintf("SPSR = 0x%016llX\n", (unsigned long long)tf->spsr);
    kprintf("FAR(raw) = 0x%016llX\n", (unsigned long long)tf->far);
    kprintf("SP   = 0x%016llX\n", (unsigned long long)tf->sp);
    uart_flush();
    for (;;) __asm__ volatile("wfe");
}
void sync_handler(struct TrapFrame *tf)
{
    uint32_t ec = (uint32_t)((tf->esr >> 26) & 0x3F);
    uint32_t iss = (uint32_t)(tf->esr & 0x1FFFFFF);
    if (ec == EC_SVC64 && (iss & 0xFFFFU) == TEST_SVC) {
        exception_count++;
        return;
    }
    exception_panic("Unhandled synchronous exception", tf);
}
volatile uint32_t last_irq_id = 1023U;
volatile uint64_t irq_total;
volatile uint64_t spurious_irq_count;
volatile uint64_t unexpected_irq_count;
void irq_handler(struct TrapFrame *tf)
{
    (void)tf;
    uint32_t iar = gic_acknowledge();
    uint32_t intid = iar & GIC_INTID_MASK;
    last_irq_id = intid;
    if (intid >= GIC_SPECIAL_IRQ) {
        spurious_irq_count++;
        return;
    }
    irq_total++;
    switch (intid) {
    case GIC_TIMER_IRQ:
        timer_interrupt();
        break;
    default:
        gic_disable_irq(intid);
        unexpected_irq_count++;
        break;
    }
    gic_end_interrupt(iar);
}
```

读取 IAR 后按 INTID 分发；Timer 27 正常处理；未知普通 IRQ 禁用转发并计数；特殊编号只计数，不 EOI。未知 SGI 的禁用行为有限，本实验不产生 SGI。下一节在 switch 中加入 UART 33。

## 19. 系统启动、自测与 IRQ 初始化：`kernel/main.c`

```c
#include "gic.h"
#include "timer.h"
#include "irq.h"
#include "cpu.h"
#include <stddef.h>
#include <stdint.h>
#include "runtime.h"
#include "uart.h"
#include "kprintf.h"
#include "log.h"
#include "exception.h"
#include "sensor.h"
#include "shell.h"
#define ERR_DATA (1U << 0)
#define ERR_BSS (1U << 1)
#define ERR_MEMORY (1U << 2)
#define ERR_PRINTF (1U << 3)
#define ERR_SENSOR (1U << 4)
enum GatewayState { GATEWAY_BOOTING = 0, GATEWAY_READY = 1, GATEWAY_ERROR = 2 };
volatile uint32_t boot_magic = 0x47575431U;
volatile uint32_t bss_probe, boot_result, gateway_state;
static int bytes_equal(const unsigned char *a, const unsigned char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}
static int memory_self_test(void)
{
    unsigned char src[4] = {0x11, 0x22, 0x33, 0x44}, dst[4];
    memset(dst, 0xA5, sizeof(dst));
    for (size_t i = 0; i < sizeof(dst); i++) if (dst[i] != 0xA5) return -1;
    memcpy(dst, src, sizeof(src));
    if (!bytes_equal(dst, src, sizeof(src))) return -1;
    unsigned char overlap[] = "ABCDE";
    memmove(overlap + 1, overlap, 4);
    if (!bytes_equal(overlap, (const unsigned char *)"AABCD", 6)) return -1;
    if (memcmp(src, dst, sizeof(src)) != 0 || memcmp("A", "B", 1) >= 0) return -1;
    if (strlen("ARM64") != 5) return -1;
    return 0;
}
static int printf_self_test(void)
{
    char buffer[32];
    int n = ksnprintf(buffer, sizeof(buffer), "%d/%02X/%04b", -25, 13U, 5U);
    static const unsigned char expected[] = "-25/0D/0101";
    if (n != 11 || !bytes_equal((const unsigned char *)buffer, expected, sizeof(expected))) return -1;
    char small[4];
    n = ksnprintf(small, sizeof(small), "%s", "ARM64");
    if (n != 5 || !bytes_equal((const unsigned char *)small, (const unsigned char *)"ARM", 4)) return -1;
    return 0;
}
static int sensor_self_test(void)
{
    const struct SensorStats *s = sensor_get_stats();
    if (s->count != 8 || s->sum != 2350 || s->average != 293 || s->min != 248 || s->max != 412 || s->alarm_count != 2 || s->alarm_bitmap != 0x48) return -1;
    if (sensor_get(3)->status != 0x07 || sensor_get(6)->status != 0x07) return -1;
    return 0;
}
__attribute__((noinline)) void gateway_ready_checkpoint(void)
{
    __asm__ volatile("nop" ::: "memory");
}
uint32_t kernel_main(void)
{
    uint32_t errors = 0;
    if (boot_magic != 0x47575431U) errors |= ERR_DATA;
    if (bss_probe != 0 || boot_result != 0 || gateway_state != 0) errors |= ERR_BSS;
    gateway_state = GATEWAY_BOOTING;
    exception_init();
    uart_init();
    uart_puts("\n========================================\n"
              "       ARM64 Edge Gateway V0.1\n"
              "========================================\n");
    uart_puts("[INFO] Stack initialized\n");
    if (!(errors & (ERR_DATA | ERR_BSS))) uart_puts("[INFO] DATA/BSS initialized\n");
    uart_puts("[INFO] Exception vectors initialized\n");
    uart_puts("[INFO] PL011 UART initialized\n");
    if (memory_self_test() != 0) errors |= ERR_MEMORY;
    if (printf_self_test() != 0) errors |= ERR_PRINTF;
    if (!(errors & (ERR_MEMORY | ERR_PRINTF))) uart_puts("[INFO] Runtime self-test passed\n");
    sensor_init();
    if (sensor_self_test() != 0) errors |= ERR_SENSOR;
    else uart_puts("[INFO] Sensor module initialized\n");
    boot_result = errors;
    if (errors != 0) {
        gateway_state = GATEWAY_ERROR;
        uart_puts("[ERROR] Boot self-test failed\n");
        if (!(errors & ERR_PRINTF)) kprintf("Boot error: 0x%08X\n", (unsigned int)errors);
        uart_flush();
        return errors;
    }
    uint64_t count_before = exception_count;
    uint64_t result = exception_self_test();
    kprintf("Exception test result: %llu\n", (unsigned long long)result);
    kprintf("Exception count: %llu\n", (unsigned long long)exception_count);
    if (result != 60 || exception_count != count_before + 1) {
        LOG_ERROR("Exception self-test failed");
        boot_result |= 1U << 5;
        gateway_state = GATEWAY_ERROR;
        uart_flush();
        return boot_result;
    }
    LOG_INFO("Exception self-test passed");
    irq_disable();
    gic_init();
    LOG_INFO("GICv2 initialized, IRQ count: %u", (unsigned int)gic_get_irq_count());
    if (timer_init(TIMER_DEFAULT_HZ) != 0) {
        LOG_ERROR("Timer initialization failed");
        boot_result |= 1U << 6;
        gateway_state = GATEWAY_ERROR;
        uart_flush();
        return boot_result;
    }
    LOG_INFO("Timer frequency: %llu Hz", (unsigned long long)timer_get_frequency());
    LOG_INFO("Timer interrupt rate: %u Hz", (unsigned int)timer_get_hz());
    gateway_state = GATEWAY_READY;
    irq_enable();
    LOG_INFO("IRQ enabled");
    LOG_INFO("System ready");
    cpu_show_state();
    gateway_ready_checkpoint();
    shell_run();
}
```

错误位 0–4 沿用 02-J，Bit5 为 SVC 自测，Bit6 为 Timer 初始化失败（0x40）。READY 后才解除 CPU IRQ 屏蔽，正常 shell_run 不返回。

## 20. 完整命令模块（新增 ticks）：`app/command.c`

```c
#include "timer.h"
#include <stdint.h>
#include <stddef.h>
#include <limits.h>
#include "command.h"
#include "sensor.h"
#include "kprintf.h"
#include "log.h"
typedef void (*command_fn)(int argc, char *argv[]);
struct Command {
    const char *name, *usage, *description;
    int expected_argc;
    command_fn handler;
};
static void cmd_help(int argc, char *argv[]);
static void cmd_version(int argc, char *argv[]);
static void cmd_status(int argc, char *argv[]);
static void cmd_sensor(int argc, char *argv[]);
static void cmd_stats(int argc, char *argv[]);
static void cmd_threshold(int argc, char *argv[]);
static void cmd_sample(int argc, char *argv[]);
static void cmd_scan(int argc, char *argv[]);
static void cmd_reset(int argc, char *argv[]);
static void cmd_ticks(int argc, char *argv[]);
static const struct Command commands[] = {
    {"ticks", "ticks", "Show timer information", 1, cmd_ticks},
    {"help", "help", "Show commands", 1, cmd_help},
    {"version", "version", "Show version", 1, cmd_version},
    {"status", "status", "Show system status", 1, cmd_status},
    {"sensor", "sensor", "Show sensor data", 1, cmd_sensor},
    {"stats", "stats", "Show statistics", 1, cmd_stats},
    {"threshold", "threshold <n>", "Set alarm threshold", 2, cmd_threshold},
    {"sample", "sample <id> <value>", "Update sensor value", 3, cmd_sample},
    {"scan", "scan", "Scan sensors", 1, cmd_scan},
    {"reset", "reset", "Reset sensor data", 1, cmd_reset}
};
#define COMMAND_COUNT (sizeof(commands) / sizeof(commands[0]))
static int str_equal(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) { a++; b++; }
    return *a == *b;
}
static int parse_magnitude(const char *str, uint32_t limit, uint32_t *result)
{
    uint32_t value = 0;
    if (*str == '\0') return -1;
    while (*str != '\0') {
        if (*str < '0' || *str > '9') return -1;
        uint32_t digit = (uint32_t)(*str - '0');
        if (digit > limit || value > (limit - digit) / 10U) return -1;
        value = value * 10U + digit;
        str++;
    }
    *result = value;
    return 0;
}
static int parse_i32(const char *str, int32_t *result)
{
    int negative = 0;
    if (*str == '-' || *str == '+') { negative = (*str == '-'); str++; }
    uint32_t limit = negative ? (uint32_t)INT32_MAX + 1U : (uint32_t)INT32_MAX;
    uint32_t magnitude;
    if (parse_magnitude(str, limit, &magnitude) != 0) return -1;
    if (negative) {
        if (magnitude == (uint32_t)INT32_MAX + 1U) *result = INT32_MIN;
        else *result = -(int32_t)magnitude;
    } else *result = (int32_t)magnitude;
    return 0;
}
static void cmd_help(int argc, char *argv[])
{
    (void)argc; (void)argv;
    kprintf("\nAvailable commands:\n");
    for (size_t i = 0; i < COMMAND_COUNT; i++)
        kprintf("  %s\n      %s\n", commands[i].usage, commands[i].description);
    kprintf("\n");
}
static void cmd_version(int argc, char *argv[])
{
    (void)argc; (void)argv;
    kprintf("Edge Gateway Bare-Metal V0.1\n");
    kprintf("Architecture: AArch64\n");
    kprintf("Platform: QEMU virt / Cortex-A57\n");
}
static void cmd_status(int argc, char *argv[])
{
    (void)argc; (void)argv;
    const struct SensorStats *s = sensor_get_stats();
    kprintf("System    : READY\nMode      : Bare Metal\nUART      : PL011\n");
    kprintf("Threshold : %u\n", (unsigned int)sensor_get_threshold());
    kprintf("Sensors   : %u\n", (unsigned int)s->count);
    kprintf("Alarms    : %u\n", (unsigned int)s->alarm_count);
}
static void cmd_sensor(int argc, char *argv[])
{
    (void)argc; (void)argv;
    kprintf("ID   Value         Status\n");
    for (uint32_t i = 0; i < SENSOR_COUNT; i++) {
        const struct Sensor *s = sensor_get(i);
        kprintf("%2u   %11d   0x%02X %s\n", (unsigned int)s->id,
                (int)s->value, (unsigned int)s->status,
                (s->status & SENSOR_ALARM) ? "ALARM" : "NORMAL");
    }
}
static void cmd_stats(int argc, char *argv[])
{
    (void)argc; (void)argv;
    const struct SensorStats *s = sensor_get_stats();
    int64_t range = (int64_t)s->max - (int64_t)s->min;
    kprintf("Count   : %u\n", (unsigned int)s->count);
    kprintf("Sum     : %lld\n", (long long)s->sum);
    kprintf("Average : %d\n", (int)s->average);
    kprintf("Min     : %d\n", (int)s->min);
    kprintf("Max     : %d\n", (int)s->max);
    kprintf("Range   : %lld\n", (long long)range);
    kprintf("Alarms  : %u\n", (unsigned int)s->alarm_count);
    kprintf("Bitmap  : %08b (0x%02X)\n", (unsigned int)s->alarm_bitmap,
            (unsigned int)s->alarm_bitmap);
}
static void cmd_threshold(int argc, char *argv[])
{
    (void)argc;
    uint32_t value;
    if (parse_magnitude(argv[1], (uint32_t)INT32_MAX, &value) != 0) {
        kprintf("Error: invalid threshold\n"); return;
    }
    if (sensor_set_threshold(value) != 0) {
        kprintf("Error: threshold rejected\n"); return;
    }
    LOG_INFO("Threshold updated: %u", (unsigned int)value);
    LOG_INFO("Alarms: %u", (unsigned int)sensor_get_stats()->alarm_count);
}
static void cmd_sample(int argc, char *argv[])
{
    (void)argc;
    uint32_t id;
    int32_t value;
    if (parse_magnitude(argv[1], SENSOR_COUNT - 1U, &id) != 0) {
        kprintf("Error: invalid sensor ID\n"); return;
    }
    if (parse_i32(argv[2], &value) != 0) {
        kprintf("Error: invalid sample value\n"); return;
    }
    if (sensor_set_value(id, value) != 0) {
        kprintf("Error: sample rejected\n"); return;
    }
    LOG_INFO("Sensor %u updated: %d", (unsigned int)id, (int)value);
    if (sensor_get(id)->status & SENSOR_ALARM)
        LOG_WARN("Sensor %u exceeds threshold", (unsigned int)id);
}
static void cmd_scan(int argc, char *argv[])
{
    (void)argc; (void)argv;
    sensor_scan();
    LOG_INFO("Sensor scan completed");
    LOG_INFO("Alarms: %u", (unsigned int)sensor_get_stats()->alarm_count);
}
static void cmd_reset(int argc, char *argv[])
{
    (void)argc; (void)argv;
    sensor_init();
    LOG_INFO("Sensor data reset");
    LOG_INFO("Threshold: %u", (unsigned int)sensor_get_threshold());
}
void command_execute(int argc, char *argv[])
{
    if (argc <= 0 || argv == NULL) return;
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        const struct Command *cmd = &commands[i];
        if (!str_equal(argv[0], cmd->name)) continue;
        if (argc != cmd->expected_argc) {
            kprintf("Usage: %s\n", cmd->usage); return;
        }
        cmd->handler(argc, argv);
        return;
    }
    kprintf("Unknown command: %s\n", argv[0]);
    kprintf("Type 'help' for commands.\n");
}

static void cmd_ticks(int argc, char *argv[])
{
    (void)argc; (void)argv;
    uint64_t ticks = timer_get_ticks();
    uint32_t hz = timer_get_hz();
    uint64_t counter = timer_get_counter();
    kprintf("Timer frequency : %llu Hz\n", (unsigned long long)timer_get_frequency());
    kprintf("Interrupt rate  : %u Hz\n", (unsigned int)hz);
    kprintf("Ticks           : %llu\n", (unsigned long long)ticks);
    kprintf("Virtual counter : %llu\n", (unsigned long long)counter);
    if (hz != 0) kprintf("Nominal seconds : %llu\n", (unsigned long long)(ticks / hz));
}
```

`ticks` 是第十条命令，输出软件计数、硬件 counter、目标频率和名义秒数；这些读数不是同一瞬间的原子快照。

## 21. 完整构建文件：`Makefile`

```makefile
CROSS_COMPILE := aarch64-linux-gnu-
CC := $(CROSS_COMPILE)gcc
LD := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy
OBJDUMP := $(CROSS_COMPILE)objdump
READELF := $(CROSS_COMPILE)readelf
NM := $(CROSS_COMPILE)nm
SIZE := $(CROSS_COMPILE)size
QEMU := qemu-system-aarch64
OPT ?= -O0
BUILD := build/$(subst -,,$(OPT))
TARGET := $(BUILD)/boot
CFLAGS := -std=gnu11 -Wall -Wextra -g $(OPT) -ffreestanding \
    -fno-pie -fno-stack-protector -fno-common -fno-unwind-tables \
    -fno-asynchronous-unwind-tables -fno-omit-frame-pointer \
    -mgeneral-regs-only -Iinclude -MMD -MP
ASFLAGS := -g -MMD -MP -Iinclude
C_SRCS := kernel/main.c kernel/cpu.c kernel/exception.c drivers/gic.c drivers/timer.c drivers/uart.c lib/memory.c lib/string.c lib/printf.c \
    services/sensor.c app/shell.c app/command.c
ASM_SRCS := boot/start.S boot/vectors.S
OBJS := $(addprefix $(BUILD)/,$(C_SRCS:.c=.o) $(ASM_SRCS:.S=.o))
DEPS := $(OBJS:.o=.d)
LDFLAGS := -T linker.ld -Map=$(TARGET).map
QEMU_FLAGS := -machine virt,gic-version=2,secure=off,virtualization=off \
    -cpu cortex-a57 -smp 1 -m 128M -display none -serial stdio -monitor none
.PHONY: all clean run debug elf symbols disasm size undefined
all: $(TARGET).elf $(TARGET).bin $(TARGET).dis
$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/lib/memory.o $(BUILD)/lib/string.o: CFLAGS += -fno-tree-loop-distribute-patterns
$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -c $< -o $@
$(TARGET).elf: $(OBJS) linker.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@
$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@
$(TARGET).dis: $(TARGET).elf
	$(OBJDUMP) -d $< > $@
run: $(TARGET).elf
	$(QEMU) $(QEMU_FLAGS) -device loader,file=$<,cpu-num=0
debug: $(TARGET).elf
	$(QEMU) $(QEMU_FLAGS) -device loader,file=$<,cpu-num=0 -S -gdb tcp:127.0.0.1:1234
elf: $(TARGET).elf
	$(READELF) -h -SW -lW $<
symbols: $(TARGET).elf
	$(NM) -n $<
size: $(TARGET).elf
	$(SIZE) $<
	$(SIZE) -A $<
undefined: $(TARGET).elf
	$(NM) -u $<
disasm: $(TARGET).dis
	cat $<
clean:
	rm -rf build
-include $(DEPS)
```

## 22. 启动与运行验证

```bash
make clean
make OPT=-O0
make undefined
make run
```

预期启动（示例，实际频率和编号空间以读回值为准）：

```text
Exception test result: 60
Exception count: 1
[INFO] Exception self-test passed
[INFO] GICv2 initialized, IRQ count: 288
[INFO] Timer frequency: 62500000 Hz
[INFO] Timer interrupt rate: 10 Hz
[INFO] IRQ enabled
[INFO] System ready
===== CPU State =====
CurrentEL : EL1
SPSel     : 1
IRQ mask  : 0
...
gateway> ticks
Timer frequency : 62500000 Hz
Interrupt rate  : 10 Hz
Ticks           : 36
Virtual counter : 241862000
Nominal seconds : 3
```

等待几秒，再输入 ticks，计数应增长。继续执行 help、sensor、stats、threshold、sample、reset 等命令，验证原功能未被破坏。不要要求每次相隔一秒恰好增加 10：主机调度、相对重装载及调试暂停均可能影响结果。当前没有真正的后台采样任务，只有 ISR 计数。

完整调用链：

```text
Timer 到期 → GIC PPI27 → CPU IRQ
    → VBAR_EL1+0x280 → irq_entry
    → SAVE_CONTEXT (288 B)
    → irq_handler(tf)
        → gic_acknowledge() / IAR
        → timer_interrupt() / TVAL reload / ticks++
        → gic_end_interrupt(iar) / EOIR
    → RESTORE_CONTEXT → ERET → 原程序
```

IRQ 通路必须满足：定时器开启且未屏蔽、到期、对应 INTID 使能、Distributor 开启、CPU Interface 开启、优先级允许、CPU DAIF.I=0（以及当前平台正确路由）。

## 23. GDB 实验一：异常入口及 TrapFrame

每个独立实验建议重新启动 QEMU，避免旧断点和修改状态干扰。以下以 O0 为主。

终端一 `make debug`；终端二 `gdb-multiarch build/O0/boot.elf`。

```gdb
set architecture aarch64
target remote localhost:1234
tbreak *irq_entry
continue
info registers pc sp x0 x1 x29 x30
p/x $cpsr
p/d ($cpsr >> 7) & 1
tbreak *irq_handler
continue
set $tf = (struct TrapFrame *)$x0
p/x $tf->elr
p/x $tf->spsr
p/d ($tf->spsr >> 7) & 1
info symbol $tf->elr
x/i $tf->elr
```

当前 CPSR.I 预期为 1，保存的 SPSR.I 为 0。ELR 指向被打断程序的继续执行位置，不一定在 uart_getc（第一次 IRQ 可能发生在启动输出）。ESR/FAR 不用于确定 IRQ 来源。若要验证恢复，可在当前 irq_entry 反汇编中定位最后的 ERET，设临时断点，检查 SP 与保存的 tf->sp 一致；注意 tf 地址在释放后不再是活跃上下文，应提前记录旧 SP/ELR。然后在保存的 ELR 处设临时断点并继续，检查 CPSR.I 恢复为 0。避免直接假定 GDB bt 可跨越手写异常栈帧。

## 24. GDB 实验二：IAR、Timer 重装载与 EOIR

承接上一实验，停在 irq_handler 机器入口：

```gdb
tbreak *gic_acknowledge
continue
finish
p/x $x0
p/d ((unsigned int)$x0 & 0x3ff)
set $iar = (unsigned int)$x0
tbreak *timer_interrupt
continue
p 'timer.c'::timer_ticks
p 'timer.c'::timer_interval
finish
p 'timer.c'::timer_ticks
tbreak *gic_end_interrupt
continue
p/x $x0
p (unsigned int)$x0 == $iar
```

预期 INTID=27，ticks 增加 1，EOI 参数等于原 IAR。不要直接 `x/1wx 0x0801000c`，读取 IAR 可能应答中断、改变状态。用 HPPIR `x/1wx 0x08010018` 观察最高优先级 Pending（不应答）。同理不要直接读取 UARTDR，可能弹出 FIFO 数据。

## 25. GDB 实验三：Watchpoint 与硬件状态

新实例：

```gdb
tbreak *gateway_ready_checkpoint
continue
p 'timer.c'::timer_ticks
watch -l 'timer.c'::timer_ticks
continue
bt
info registers pc sp
p last_irq_id
continue
```

每次触发预期计数递增 1，初值不保证是 0，因为 IRQ 已经开启。Watchpoint 停止点可能位于存储指令之后。O2 可能内联，源码变量和断点不一定可用，优先 O0。

| 地址 | 寄存器 | 检查 |
|---|---|---|
| 0x08000000 | GICD_CTLR | 开启 |
| 0x08000004 | GICD_TYPER | 编号空间 |
| 0x08000100 | ISENABLER0 | Timer Bit27 |
| 0x08000200 | ISPENDR0 | Pending |
| 0x08000300 | ISACTIVER0 | Active |
| 0x08010000 | GICC_CTLR | 开启 |
| 0x08010004 | GICC_PMR | 优先级屏蔽 |
| 0x08010018 | GICC_HPPIR | 最高 Pending |

```gdb
x/1wx 0x08000000
x/1wx 0x08000004
set $enable = *(unsigned int *)0x08000100
p/d ($enable >> 27) & 1
```

Timer 使能位预期 1。在 `gic_end_interrupt` 入口（已应答，未 EOI）读取：

```gdb
set $active = *(unsigned int *)0x08000300
p/d ($active >> 27) & 1
finish
set $active = *(unsigned int *)0x08000300
p/d ($active >> 27) & 1
```

预期从 1 到 0。若 GDB 停顿时设备状态与预期不同，需要结合实际 QEMU 行为、当前 PC 和 IAR 确认。可使用 `monitor info mtree` 检查物理映射；`monitor xp` 同样可能有 MMIO 副作用。

## 26. O0/O2 静态构建验证（实际执行）

本次从 02-J 源码 ZIP 提取基础工程，应用 03-A 和 03-B 讲义中的代码，再加入本节新增/修改文件，实际使用 Clang `--target=aarch64-none-elf` 和 LLD 交叉编译链接。每个 C/S 文件均编译，包含 `-ffreestanding -mgeneral-regs-only -fno-pie -fno-stack-protector -fno-common -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-omit-frame-pointer -Wall -Wextra -Iinclude -g`。没有使用 GCC 特有的循环模式优化禁用选项；链接顺序也可能不同于 Makefile。`nm -u` 两个版本均无未解析外部符号。

| 项目 | O0 | O2 |
|---|---:|---:|
| text（含只读数据） | 22974 | 19084 |
| data | 16 | 16 |
| bss（含 64 KiB 栈） | 65752 | 65752 |
| _start | 0x40080000 | 0x40080000 |
| exception_vectors | 0x40080800 | 0x40080800 |
| exception_vectors_end | 0x40081000 | 0x40081000 |
| gateway_ready_checkpoint | 0x40082384 | 0x40081D70 |
| timer_interrupt | 0x40084954 | 0x40083C98 |
| irq_entry | 0x40084DE0 | 0x40083EE8 |
| DATA 起始 | 0x40086000 | 0x40085000 |

向量表大小 0x800=2048 字节，基址满足 2 KiB 对齐；TrapFrame 编译期断言通过。text 减少约 16.9%。实际地址以本次静态构建为准，不能写死到用户的 GDB 命令中。

**限制：** 当前环境没有 QEMU、GNU ARM64 GCC、GDB multiarch，未执行裸机动态测试、实际 MMIO 访问或真实 IRQ/ERET 验证。前文运行结果均为预期。静态链接成功并不保证中断硬件配置正确。

用户环境可对照：

```bash
make OPT=-O0
make OPT=-O2
make size OPT=-O0
make size OPT=-O2
aarch64-linux-gnu-objdump -d --disassemble=timer_interrupt build/O2/boot.elf
make run OPT=-O2
```

## 27. 故障排查与工程联系

| 现象 | 首要检查 |
|---|---|
| ticks 始终为 0 | Timer CTL/TVAL、GIC 使能、DAIF.I |
| 初始化失败 | CNTFRQ、hz、TVAL 范围、编号空间 |
| IRQ 不断触发 | 设备条件未解除、EOI 配置错误 |
| 第一次成功后不触发 | TVAL 重装载、EOIR |
| IAR=1023 | 无有效待应答中断或竞争 |
| IRQ 后无法返回 | TrapFrame、SP、ELR、SPSR |
| 串口输出交错 | ISR 中不应普通打印 |
| ticks 与时间不一致 | 延迟、屏蔽、相对重装载漂移 |
| O2 异常 | volatile、MMIO、汇编约束、未定义行为 |

先检查是否进入 irq_entry；若没有，沿硬件通路排查；若进入后卡住，检查 IAR、设备处理、EOI、RESTORE_CONTEXT。

| xv6 RISC-V | 当前 ARM64 |
|---|---|
| PLIC | GICv2 |
| plic_claim | gic_acknowledge |
| plic_complete | gic_end_interrupt |
| kernelvec | irq_entry |
| kerneltrap | irq_handler |
| SRET | ERET |

Linux 驱动通常通过 `request_irq()` 注册 ISR，由 IRQ 子系统和 irqchip 管理 GIC。驱动主要负责识别并处理设备中断源、保护共享状态、减少 ISR 延迟以及延后耗时操作。下一节复用 GIC 驱动，将 UART SPI33、RX FIFO、环形缓冲区与非阻塞 Shell 连接起来。

## 28. 实验验收清单

- [ ] 理解 GICD/GICC 职责、SGI/PPI/SPI 分类。
- [ ] 理解 Pending/Active、边沿和电平触发。
- [ ] 掌握 IAR/EOIR 及 MMIO 访问副作用。
- [ ] 掌握 CNTFRQ/TVAL/CVAL/CTL 和周期计算。
- [ ] 完成 GIC、Timer、IRQ 分发、ticks 命令。
- [ ] GNU GCC 编译及 QEMU 正常启动。
- [ ] 等待 UART 输入期间 ticks 持续增加。
- [ ] GDB 验证 INTID 27、IAR/EOIR 匹配、Active 状态。
- [ ] 验证 TrapFrame 与 ERET 恢复。
- [ ] 验证 O0/O2 功能一致且原九条命令正常。

第三章理论进度：3/6（50%）。验收状态由实际运行确定，不预先标记完成。

## 29. 思考题与面试题

1. 轮询、中断与 DMA 的区别？
2. 为什么需要 GIC？
3. GICD 与 GICC 的职责？
4. SGI/PPI/SPI 的区别？
5. 为什么 Generic Timer 使用 PPI？
6. Pending 和 Active 的区别？
7. 边沿与电平触发的区别？
8. 为什么 IAR 读取有副作用？
9. 为什么 EOIR 写入完整 IAR？
10. 如何计算 ISENABLER 地址与掩码？
11. 为什么不需要读改写 ISENABLER？
12. 为什么 EOI 前需要处理外设中断源？
13. CNTFRQ 和 CPU 主频有什么区别？
14. TVAL 与 CVAL 有什么区别？
15. 如何配置 100 ms 定时？
16. Generic Timer 是否自动周期重装载？
17. 为什么不建议 ISR 大量打印？
18. volatile 是否保证原子性？
19. 为什么 IRQ 入口 DAIF.I 通常是 1？
20. 为什么单核在串口轮询时仍可响应 IRQ？
21. 为什么 ticks 不是精确运行时间？
22. Linux 设备驱动是否直接访问 IAR/EOIR？
23. 为什么不直接 GDB 读取 IAR？
24. 设备树 SPI1 与 INTID33 的关系？
25. IRQ 无法触发时，应该检查哪些条件？
26. 相对与绝对重装载的差异？

## 30. 参考答案

| 题号 | 答案 |
|---|---|
| 1 | 轮询由 CPU 主动检查，IRQ 由硬件通知，DMA 可独立搬运数据。 |
| 2 | 统一管理多中断源、优先级、使能、路由和应答。 |
| 3 | GICD 管理中断源及分发，GICC 负责当前 CPU 的过滤、应答与结束。 |
| 4 | 软件生成、每核私有、共享外设。 |
| 5 | 每核定时器事件与对应 CPU 关联。 |
| 6 | Pending 等待处理，Active 已应答正在处理。 |
| 7 | 边沿看跳变，电平看持续有效状态。 |
| 8 | 读取有效 IAR 完成应答，改变中断状态。 |
| 9 | 保留完整应答信息，例如 SGI 来源字段。 |
| 10 | base+0x100+4*(id/32)，mask=1U<<(id%32)。 |
| 11 | 写 1 使能，写 0 不改变其他位。 |
| 12 | 否则持续有效的设备请求可能再次触发。 |
| 13 | CNTFRQ 是系统计数器参考频率，不是 CPU 主频。 |
| 14 | TVAL 是相对 32 位有符号间隔，CVAL 是绝对比较值。 |
| 15 | interval=CNTFRQ/10，检查正数且不超过 INT32_MAX。 |
| 16 | 不会，软件需要更新 TVAL 或 CVAL。 |
| 17 | 串口输出耗时、可能阻塞或重入，增加 IRQ 延迟。 |
| 18 | 不保证；也不等于硬件内存屏障。 |
| 19 | 异常进入更新屏蔽状态，默认不嵌套普通 IRQ。 |
| 20 | ISR 暂停主程序，ERET 后继续原执行流。 |
| 21 | 中断延迟、屏蔽和相对重装载造成漂移及计数偏差。 |
| 22 | 通常由 Linux IRQ 子系统与 irqchip 负责。 |
| 23 | 调试读取也可能产生应答副作用，应观察程序正常读取的返回值。 |
| 24 | SPI 编号从 32 开始，32+1=33。 |
| 25 | Timer ENABLE/IMASK/到期条件、GIC 使能与路由、PMR、DAIF.I。 |
| 26 | 相对方案以当前重装载时刻为基准；绝对方案基于固定时间轴，需要处理错过截止时间。 |

## 31. 参考资料与下一节

- Arm GIC Architecture Specification v2：<https://developer.arm.com/documentation/ihi0048/latest/>
- Arm Generic Timer：<https://developer.arm.com/documentation/102379/latest/>
- QEMU v8.2.2 virt 平台源码：<https://github.com/qemu/qemu/blob/v8.2.2/hw/arm/virt.c>
- QEMU v8.2.2 GIC 模型：<https://github.com/qemu/qemu/blob/v8.2.2/hw/intc/arm_gic.c>
- QEMU GDB 调试：<https://www.qemu.org/docs/master/system/gdb.html>

下一节 03-D：UART 中断与环形缓冲区。重点完成 UART RX IRQ → ISR → Ring Buffer → 非阻塞 Shell → 周期性后台任务，将网关升级为 V0.2。
