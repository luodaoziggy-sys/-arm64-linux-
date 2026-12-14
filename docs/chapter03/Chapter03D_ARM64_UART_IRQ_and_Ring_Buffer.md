# Chapter 03-D：UART 中断与环形缓冲区

> Edge Gateway Bare-Metal V0.2 | ARM64 / QEMU virt / GICv2 | 重点工程实验

## 1. 学习目标与范围

在 03-C 的 10 Hz Generic Timer 和可恢复 IRQ 入口基础上，实现 UART RX 中断、软件 Ring Buffer、非阻塞 Shell 和周期任务。TX 仍采用轮询；单核、IRQ 不嵌套、MMU 未开启。不实现 DMA、RTOS、精确定时、真实传感器或无锁多核队列。

V0.1 的 shell_run 阻塞在 uart_getc 中，Timer ISR 虽能打断它，却不能让主程序自行扫描传感器。V0.2 将硬件事件记录与业务处理分离：

```text
PL011 RX / RT / error             Generic Timer
        SPI 33                         PPI 27
              \                       /
                  GICv2 → irq_entry
                      SAVE_CONTEXT (288 B)
                      irq_handler / IAR
              /                       \
 uart_interrupt()                 timer_interrupt()
  FIFO → RAM ring                  reload TVAL; ticks++
              \                       /
               EOIR → restore → ERET
                       ↓
               gateway_run() 主循环
           shell_poll() → gateway_task_poll()
           命令解析          周期传感器扫描
```

## 2. PL011 硬件 FIFO 与中断

硬件 FIFO 位于 UART 内部，接收硬件写入、CPU 读取 DR 消费；软件 Ring Buffer 位于 RAM，ISR 写入，Shell 消费。后者容量可控，解耦接收与解析。真实 PL011 FIFO 通常为 16 字节；QEMU 模型的时序及阈值可能不同，不能用其性能推断实物。

| 寄存器 | 偏移（基址 0x09000000） | 用途 |
|---|---|---|
| DR | 0x00 | 数据低 8 位，接收错误 11:8，读取会消费 FIFO |
| ECR | 0x04 | 清除接收错误 |
| FR | 0x18 | BUSY bit3、RXFE bit4、TXFF bit5 |
| IFLS | 0x34 | RXIFLSEL bits5:3，000 表示 1/8 阈值 |
| IMSC | 0x38 | 中断允许位 |
| RIS | 0x3C | 原始中断状态 |
| MIS | 0x40 | 屏蔽后的中断状态，概念上 RIS & IMSC |
| ICR | 0x44 | 写 1 清除对应中断 |

RX bit4：达到接收触发条件；RT bit6：FIFO 非空且接收空闲达到规定时间（真实 PL011 约 32 位周期）；FE/PE/BE/OE bits7–10：帧、奇偶、Break、溢出错误。使能掩码 0x7D0。115200 8N1、24 MHz 示例时钟，IBRD=13、FBRD=1，沿用上一章。

```text
RX： [a][b][c][d] → 达到阈值 → IRQ
RT： [a][ ][ ][ ] → 等待超时 → IRQ
```

GIC UART 为 SPI 33，ISENABLER1 地址 0x08000104、bit1、掩码 0x2，CPU0 target=1，电平触发，优先级 0x40；Timer PPI 27 优先级 0x80。数字越小优先级越高，但当前 ISR 不嵌套，因此仅影响待处理中断的选择。IAR 应答后处理外设，再使用完整 IAR 写 EOIR；不要把特殊 INTID 当普通中断应答。不能在 GDB 直接读 DR 或 IAR，因为有副作用。

## 3. 环形缓冲区原理

head 指向下一次写入位置，tail 指向下一次读取位置。容量 N=256，保留一个空槽，有效容量 255。空：head==tail；满：(head+1)&(N-1)==tail；有效数量：(head-tail)&(N-1)，使用无符号运算。仅 N 为 2 的幂时可用位掩码替代取模。

```text
索引       0  1  2  3  4  5  6  7
数据       -  -  A  B  C  -  -  -
                 ^        ^
               tail=2   head=5

回绕示例：tail=6, head=2
索引       0  1  2  3  4  5  6  7
数据       C  D  -  -  -  -  A  B
                 ^           ^
               head        tail
读取顺序 A B C D；count=(2-6)&7=4
```

先写 data[head] 再更新 head；先读 data[tail] 再更新 tail。注意先更新 head 后写 data[head] 不仅有发布顺序问题，还会写错槽。初始化只重置索引，无需清零数据。满时拒绝新字符（Drop Newest），不覆盖旧数据。Overwrite Oldest 更适用于某些最新状态采样，不适用于未设计恢复机制的命令流。

## 4. SPSC 与并发控制

```text
UART ISR (Producer) → Ring Buffer → Shell (Consumer)
    写 head / data                     读 data / 写 tail
```

单核不等于无并发：IRQ 可打断主程序。当前采用外部串行化：ISR 默认屏蔽 IRQ；主程序读取缓冲区和统计快照时 irq_save()/irq_restore()。临界区只操作缓冲区与少量字段，不包含解析、打印、业务执行。volatile 不是锁、原子操作或硬件内存屏障；memory clobber 是编译器屏障。当前 ringbuf 模块自身不提供锁，多核需额外同步（例如原子 acquire/release 的正确 SPSC 设计）。

## 5. UART ISR 设计

初始化要求 GIC 已就绪且 CPU IRQ 屏蔽：禁用 SPI33、屏蔽 UART、初始化软件队列、有限次清理旧 FIFO、配置 IFLS、GIC 路由/优先级/触发模式，最后使能外设和 GIC。初始化阶段的旧输入被主动丢弃；等提示符后再输入。

ISR 每次最多搬运 64 字节；读取 MIS，检查 DR 错误，正常字节入队，满时记录 dropped 并标记 stream_lost。清 ECR、RT 与错误中断，RX 通过消费 FIFO 解除。持续高速输入时预算不是严格公平保证；真实硬件还要验证余留 FIFO、超时与错误清除时序。TX 仍轮询，ISR 不打印、不解析、不做业务。

进入 IRQ 模式后只有 ISR 可读 DR；主程序只读软件队列。uart_try_getc 返回 0–255、-1 EMPTY、-2 LOST。旧 uart_getc 兼容接口会忽略 LOST，不应再用于命令组帧；IRQ 屏蔽时也不应使用它等待中断接收。

统计：received 是无字符错误的硬件读取字节数，包含因软件满而丢弃的字节；dropped 只计入队失败，不计恢复时主动清空的数据；errors 是诊断事件数，可能重复计数同一硬件错误；irq_count 不一定等于字节数。

## 6. 输入丢失与重新同步

丢一个字符可能将 threshold 500 变为 threshold 50。检测 stream_lost 后，在 IRQ 临界区清空积压队列，返回 LOST；Shell 清除当前行、进入 DISCARD_RX_LOST，等待下一个 CR/LF，报告并恢复。该策略可能多丢弃一条完整命令，属于保守恢复。它不是带校验和的可靠传输协议：若硬件没有报告错误，软件无法保证检测所有损坏；若物理错误位置与行边界不明确，也不能保证精确定位受损行。生产系统需要协议帧、校验、序号等。

## 7. 非阻塞 Shell 状态机

原 shell_readline 等到整行返回；现在 shell_poll 最多处理 32 个字节或错误事件，无数据立即返回。ShellState 保存 line[128]、len、discard、skip_lf。支持 127 字节上限、8 个参数、原地分割、CRLF、Tab、退格 0x08/0x7F、可打印 ASCII；超长输入整行丢弃。

```text
NORMAL --普通字符--> 缓存并回显 --回车--> split/execute → NORMAL
   | 超长                                 ↑
   v                                      |
DISCARD_OVERFLOW --CR/LF--> 报错并复位 ------+
   |
   | LOST（任何状态都可以收到）
   v
DISCARD_RX_LOST --CR/LF--> 报错并复位 → NORMAL
```

CR 后忽略紧随的 LF，避免两次执行。参数指针只在当前命令执行中有效。预算防止连续输入长期占用主循环，但命令执行和 TX 回显仍可能阻塞，因此不是严格实时或完全异步系统。

## 8. 周期性任务及时间基准

Timer ISR 不改动业务状态，只重新装载 TVAL 并增加 ticks。主循环每轮 shell_poll 后 gateway_task_poll。10 Hz 下每 10 个软件 tick 扫描一次（名义 1 s）。使用无符号 elapsed=now-last_tick；periods=elapsed/task_period；last_tick+=periods*task_period，保留相位。若错过多个周期只扫描一次，missed_periods+=periods-1。

例：last_tick=10，now=45，period=10，periods=3，last_tick=40，扫描一次，错过两次，下一次到期 50。last_scan_tick 记录实际执行时刻 45，不是相位基准 40。软件 tick 不是精确时间，受相对重装载和 IRQ 延迟影响；missed_periods 也不包含 Timer 自身未被记录的硬件时间。

传感器扫描和命令处理均由主程序串行完成，Timer ISR 不碰传感器状态。报警变化计数只记录后台扫描观察到的位图变化，可能漏掉两次扫描之间的短暂变化；不代表历史精确报警次数。数据仍为模拟数组，并非真实采集。

## 9. WFI 与 lost wakeup（了解）

```c
if (shell_poll() == 0 && gateway_task_poll() == 0) {
    __asm__ volatile("wfi" ::: "memory");
}
```

上述只是说明竞争窗口的示例，不是本工程实现；而且 C 的 && 短路可能跳过后台任务。正确讨论应先分别调用两个函数，再检查返回值。若 IRQ 在检查之后、WFI 之前已经执行并返回，主程序可能带着待处理数据进入等待。类似 xv6 sleep/wakeup 的 lost wakeup。周期 Timer 可提供后续唤醒机会但增加延迟。正式工程保留忙循环；WFI 只是架构提示，实际低功耗行为依实现而异。

## 10. 工程创建与构建

```bash
cd ~/Embedded-Edge-Gateway/labs/03_system
cp -r 03_gic_timer 04_uart_irq
cd 04_uart_irq
rm -rf build
mkdir -p tests
```

可直接解压配套 ZIP 代替复制，包含所有依赖源码。保留 start.S、vectors.S、linker.ld、GIC、Timer、CPU、传感器及运行库；替换/新增以下完整文件。main 启动顺序：SP/DATA/BSS → exception_init → UART → 运行库/传感器/SVC 自测 → GIC → Timer → UART IRQ → gateway_init → READY → irq_enable → checkpoint → gateway_run。Bit0–4 原自测，5 SVC，6 Timer，7 UART 初始化；UART 初始化失败停止 Timer。UART IRQ 初始化返回成功只表示软件配置路径完成，不代表硬件 IRQ 已验证。

## 11. `include/ringbuf.h` 完整代码

```c
#ifndef RINGBUF_H
#define RINGBUF_H
#include <stdint.h>
#define RING_CAPACITY 256U
#define RING_MASK (RING_CAPACITY - 1U)
struct RingBuffer {
    uint8_t data[RING_CAPACITY];
    volatile uint32_t head, tail;
};
/* Caller serializes access; not a multicore lock-free queue. */
void ring_init(struct RingBuffer *rb);
int ring_push(struct RingBuffer *rb, uint8_t value);
int ring_pop(struct RingBuffer *rb, uint8_t *value);
uint32_t ring_count(const struct RingBuffer *rb);
int ring_empty(const struct RingBuffer *rb);
int ring_full(const struct RingBuffer *rb);
#endif
```

## 12. `lib/ringbuf.c` 完整代码

```c
#include "ringbuf.h"
_Static_assert(RING_CAPACITY >= 2, "Ring capacity too small");
_Static_assert((RING_CAPACITY & RING_MASK) == 0, "Capacity must be power of two");
void ring_init(struct RingBuffer *rb) { rb->head = 0; rb->tail = 0; }
int ring_push(struct RingBuffer *rb, uint8_t value)
{
    uint32_t head = rb->head;
    uint32_t next = (head + 1U) & RING_MASK;
    if (next == rb->tail) return 0;
    rb->data[head] = value;
    rb->head = next;
    return 1;
}
int ring_pop(struct RingBuffer *rb, uint8_t *value)
{
    uint32_t tail = rb->tail;
    if (tail == rb->head) return 0;
    *value = rb->data[tail];
    rb->tail = (tail + 1U) & RING_MASK;
    return 1;
}
uint32_t ring_count(const struct RingBuffer *rb) { return (rb->head - rb->tail) & RING_MASK; }
int ring_empty(const struct RingBuffer *rb) { return rb->head == rb->tail; }
int ring_full(const struct RingBuffer *rb) { return ((rb->head + 1U) & RING_MASK) == rb->tail; }
```

## 13. `include/uart.h` 完整代码

```c
#ifndef UART_H
#define UART_H
#include <stdint.h>
#define UART_RX_EMPTY (-1)
#define UART_RX_LOST (-2)
struct UartRxStats {
    uint64_t irq_count, received, dropped, errors;
    uint32_t buffered;
};
void uart_init(void);
void uart_putc(char c);
void uart_puts(const char *str);
void uart_flush(void);
char uart_getc(void);
int uart_try_getc(void);
int uart_irq_init(void);
void uart_interrupt(void);
void uart_get_rx_stats(struct UartRxStats *out);
#endif
```

## 14. `drivers/uart.c` 完整代码

```c
#include <stdint.h>
#include "mmio.h"
#include "uart.h"
#include "gic.h"
#include "irq.h"
#include "ringbuf.h"

#define UART_BASE       0x09000000UL
#define UART_DR         (UART_BASE + 0x00)
#define UART_ECR        (UART_BASE + 0x04)
#define UART_FR         (UART_BASE + 0x18)
#define UART_IBRD       (UART_BASE + 0x24)
#define UART_FBRD       (UART_BASE + 0x28)
#define UART_LCRH       (UART_BASE + 0x2C)
#define UART_CR         (UART_BASE + 0x30)
#define UART_IFLS       (UART_BASE + 0x34)
#define UART_IMSC       (UART_BASE + 0x38)
#define UART_RIS        (UART_BASE + 0x3C)
#define UART_MIS        (UART_BASE + 0x40)
#define UART_ICR        (UART_BASE + 0x44)
#define UART_DMACR      (UART_BASE + 0x48)

#define UART_FR_BUSY    (1U << 3)
#define UART_FR_RXFE    (1U << 4)
#define UART_FR_TXFF    (1U << 5)
#define UART_FR_RXFF    (1U << 6)
#define UART_FR_TXFE    (1U << 7)
#define UART_LCRH_FEN       (1U << 4)
#define UART_LCRH_WLEN_8    (3U << 5)
#define UART_CR_UARTEN      (1U << 0)
#define UART_CR_TXE         (1U << 8)
#define UART_CR_RXE         (1U << 9)
#define UART_DR_DATA_MASK   0xFFU
#define UART_DR_ERROR_MASK  (0xFU << 8)

#define UART_INT_RX (1U << 4)
#define UART_INT_RT (1U << 6)
#define UART_INT_ERRORS (0xFU << 7)
#define UART_RX_IRQ_MASK (UART_INT_RX | UART_INT_RT | UART_INT_ERRORS)
#define UART_ISR_BUDGET 64U
static struct RingBuffer rx_ring;
static volatile uint64_t rx_irq_count, rx_received, rx_dropped, rx_errors;
static volatile uint32_t rx_stream_lost;
static uint32_t irq_mode;

void uart_init(void)
{
    // 冷启动教学场景；不是通用运行时重配置流程。
    while (mmio_read32(UART_FR) & UART_FR_BUSY) {}
    mmio_write32(UART_CR, 0);
    mmio_write32(UART_LCRH, 0);
    mmio_write32(UART_IMSC, 0);
    mmio_write32(UART_DMACR, 0);
    mmio_write32(UART_ECR, 0);
    mmio_write32(UART_ICR, 0x7FFU);
    // 24 MHz / 115200 baud
    mmio_write32(UART_IBRD, 13);
    mmio_write32(UART_FBRD, 1);
    mmio_write32(UART_LCRH, UART_LCRH_WLEN_8 | UART_LCRH_FEN);
    mmio_write32(UART_CR, UART_CR_UARTEN | UART_CR_TXE | UART_CR_RXE);
    irq_mode = 0;
}

void uart_putc(char c)
{
    while (mmio_read32(UART_FR) & UART_FR_TXFF) {}
    mmio_write32(UART_DR, (uint8_t)c);
}

void uart_puts(const char *str)
{
    while (*str != '\0') {
        if (*str == '\n')
            uart_putc('\r');
        uart_putc(*str++);
    }
}

void uart_flush(void)
{
    while (mmio_read32(UART_FR) & UART_FR_BUSY) {}
}

/* Requires initialized GIC and masked CPU IRQ. */
int uart_irq_init(void)
{
    if (gic_get_irq_count() <= GIC_UART_IRQ) return -1;
    gic_disable_irq(GIC_UART_IRQ);
    mmio_write32(UART_IMSC, 0);
    ring_init(&rx_ring);
    rx_irq_count = rx_received = rx_dropped = rx_errors = 0;
    rx_stream_lost = 0;
    for (uint32_t i = 0; i < UART_ISR_BUDGET; i++) {
        if (mmio_read32(UART_FR) & UART_FR_RXFE) break;
        (void)mmio_read32(UART_DR);
    }
    mmio_write32(UART_ECR, 0);
    mmio_write32(UART_ICR, 0x7FFU);
    uint32_t ifls = mmio_read32(UART_IFLS);
    mmio_write32(UART_IFLS, ifls & ~(7U << 3));
    gic_clear_pending(GIC_UART_IRQ);
    gic_set_priority(GIC_UART_IRQ, 0x40U);
    gic_set_target(GIC_UART_IRQ, 0x01U);
    gic_set_level_trigger(GIC_UART_IRQ);
    irq_mode = 1;
    mmio_write32(UART_IMSC, UART_RX_IRQ_MASK);
    gic_enable_irq(GIC_UART_IRQ);
    __asm__ volatile("dsb sy\nisb" ::: "memory");
    return 0;
}

void uart_interrupt(void)
{
    rx_irq_count++;
    uint32_t mis = mmio_read32(UART_MIS);
    if (mis & UART_INT_ERRORS) {
        rx_errors++;
        rx_stream_lost = 1;
    }
    for (uint32_t i = 0; i < UART_ISR_BUDGET; i++) {
        if (mmio_read32(UART_FR) & UART_FR_RXFE) break;
        uint32_t data = mmio_read32(UART_DR);
        if (data & UART_DR_ERROR_MASK) {
            rx_errors++;
            rx_stream_lost = 1;
            continue;
        }
        rx_received++;
        if (!ring_push(&rx_ring, (uint8_t)(data & UART_DR_DATA_MASK))) {
            rx_dropped++;
            rx_stream_lost = 1;
        }
    }
    mmio_write32(UART_ECR, 0);
    /* Drain RX condition; do not explicitly clear RX while data remain. */
    mmio_write32(UART_ICR, UART_INT_RT | UART_INT_ERRORS);
}

int uart_try_getc(void)
{
    if (!irq_mode) {
        if (mmio_read32(UART_FR) & UART_FR_RXFE) return UART_RX_EMPTY;
        uint32_t data = mmio_read32(UART_DR);
        if (data & UART_DR_ERROR_MASK) {
            mmio_write32(UART_ECR, 0);
            return UART_RX_LOST;
        }
        return (int)(data & UART_DR_DATA_MASK);
    }
    uint64_t flags = irq_save();
    if (rx_stream_lost) {
        rx_stream_lost = 0;
        ring_init(&rx_ring);
        irq_restore(flags);
        return UART_RX_LOST;
    }
    uint8_t value;
    int result = ring_pop(&rx_ring, &value);
    irq_restore(flags);
    return result ? (int)value : UART_RX_EMPTY;
}

/* Compatibility only: do not use for command framing in IRQ mode. */
char uart_getc(void)
{
    for (;;) {
        int value = uart_try_getc();
        if (value >= 0) return (char)value;
    }
}

void uart_get_rx_stats(struct UartRxStats *out)
{
    uint64_t flags = irq_save();
    out->irq_count = rx_irq_count;
    out->received = rx_received;
    out->dropped = rx_dropped;
    out->errors = rx_errors;
    out->buffered = ring_count(&rx_ring);
    irq_restore(flags);
}
```

## 15. `kernel/exception.c` 完整代码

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
    case GIC_UART_IRQ:
        uart_interrupt();
        break;
    default:
        gic_disable_irq(intid);
        unexpected_irq_count++;
        break;
    }
    gic_end_interrupt(iar);
}
```

## 16. `include/shell.h` 完整代码

```c
#ifndef SHELL_H
#define SHELL_H
#include <stddef.h>
#define SHELL_LINE_SIZE 128
#define SHELL_MAX_ARGS 8
#define SHELL_POLL_BUDGET 32U
int shell_split(char *line, char *argv[], size_t capacity);
void shell_init(void);
unsigned int shell_poll(void);
#endif
```

## 17. `app/shell.c` 完整代码

```c
#include <stddef.h>
#include <stdint.h>
#include "shell.h"
#include "command.h"
#include "uart.h"
#include "kprintf.h"
static int is_space(char c) { return c == ' ' || c == '\t'; }
int shell_split(char *line, char *argv[], size_t capacity)
{
    size_t argc = 0;
    char *p = line;
    while (*p != '\0') {
        while (is_space(*p)) p++;
        if (*p == '\0') break;
        if (argc >= capacity) return -1;
        argv[argc++] = p;
        while (*p != '\0' && !is_space(*p)) p++;
        if (*p != '\0') *p++ = '\0';
    }
    return (int)argc;
}

enum DiscardReason { DISCARD_NONE, DISCARD_OVERFLOW, DISCARD_RX_LOST };
struct ShellState {
    char line[SHELL_LINE_SIZE];
    size_t len;
    enum DiscardReason discard;
    int skip_lf;
};
static struct ShellState shell;

void shell_init(void)
{
    shell.len = 0;
    shell.line[0] = '\0';
    shell.discard = DISCARD_NONE;
    shell.skip_lf = 0;
    uart_puts("gateway> ");
}
static void shell_execute_line(void)
{
    char *argv[SHELL_MAX_ARGS];
    shell.line[shell.len] = '\0';
    int argc = shell_split(shell.line, argv, SHELL_MAX_ARGS);
    if (argc < 0) kprintf("Error: too many arguments\n");
    else if (argc > 0) command_execute(argc, argv);
}
static void shell_on_rx_lost(void)
{
    shell.len = 0;
    shell.line[0] = '\0';
    shell.discard = DISCARD_RX_LOST;
    shell.skip_lf = 0;
}
static void shell_process_char(unsigned char c)
{
    if (shell.skip_lf) {
        shell.skip_lf = 0;
        if (c == '\n') return;
    }
    if (c == '\r' || c == '\n') {
        if (c == '\r') shell.skip_lf = 1;
        uart_puts("\n");
        if (shell.discard == DISCARD_OVERFLOW)
            kprintf("Error: input too long\n");
        else if (shell.discard == DISCARD_RX_LOST)
            kprintf("Error: UART RX data lost; line discarded\n");
        else shell_execute_line();
        shell.len = 0;
        shell.line[0] = '\0';
        shell.discard = DISCARD_NONE;
        uart_puts("gateway> ");
        return;
    }
    if (shell.discard != DISCARD_NONE) return;
    if (c == 0x08 || c == 0x7F) {
        if (shell.len > 0) {
            shell.line[--shell.len] = '\0';
            uart_puts("\b \b");
        }
        return;
    }
    if (c == '\t') c = ' ';
    if (c < 0x20 || c > 0x7E) return;
    if (shell.len >= SHELL_LINE_SIZE - 1U) {
        shell.discard = DISCARD_OVERFLOW;
        uart_putc('\a');
        return;
    }
    shell.line[shell.len++] = (char)c;
    shell.line[shell.len] = '\0';
    uart_putc((char)c);
}
unsigned int shell_poll(void)
{
    unsigned int handled = 0;
    while (handled < SHELL_POLL_BUDGET) {
        int value = uart_try_getc();
        if (value == UART_RX_EMPTY) break;
        handled++;
        if (value == UART_RX_LOST) {
            shell_on_rx_lost();
            continue;
        }
        shell_process_char((unsigned char)value);
    }
    return handled;
}
```

## 18. `include/gateway.h` 完整代码

```c
#ifndef GATEWAY_H
#define GATEWAY_H
#include <stdint.h>
struct GatewayStats {
    uint64_t scan_count, missed_periods, last_scan_tick;
    uint32_t alarm_bitmap;
    uint64_t alarm_transitions;
};
void gateway_init(void);
int gateway_task_poll(void);
void gateway_get_stats(struct GatewayStats *out);
void gateway_run(void) __attribute__((noreturn));
#endif
```

## 19. `app/gateway.c` 完整代码

```c
#include <stdint.h>
#include "gateway.h"
#include "timer.h"
#include "sensor.h"
#include "shell.h"
#define SENSOR_PERIOD_SECONDS 1U
static struct GatewayStats task_stats;
static uint64_t task_period, last_tick;
void gateway_init(void)
{
    task_period = (uint64_t)timer_get_hz() * SENSOR_PERIOD_SECONDS;
    last_tick = timer_get_ticks();
    task_stats.scan_count = 0;
    task_stats.missed_periods = 0;
    task_stats.last_scan_tick = last_tick;
    task_stats.alarm_bitmap = sensor_get_stats()->alarm_bitmap;
    task_stats.alarm_transitions = 0;
}
int gateway_task_poll(void)
{
    if (task_period == 0) return 0;
    uint64_t now = timer_get_ticks();
    uint64_t elapsed = now - last_tick;
    if (elapsed < task_period) return 0;
    uint64_t periods = elapsed / task_period;
    last_tick += periods * task_period;
    task_stats.missed_periods += periods - 1U;
    sensor_scan();
    task_stats.scan_count++;
    task_stats.last_scan_tick = now;
    uint32_t bitmap = sensor_get_stats()->alarm_bitmap;
    if (bitmap != task_stats.alarm_bitmap) {
        task_stats.alarm_transitions++;
        task_stats.alarm_bitmap = bitmap;
    }
    return 1;
}
void gateway_get_stats(struct GatewayStats *out) { *out = task_stats; }
void gateway_run(void)
{
    shell_init();
    for (;;) {
        shell_poll();
        gateway_task_poll();
    }
}
```

## 20. `app/command.c` 完整代码

```c
#include "uart.h"
#include "gateway.h"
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
static void cmd_uart(int argc, char *argv[]);
static void cmd_tasks(int argc, char *argv[]);
static const struct Command commands[] = {
    {"uart", "uart", "Show UART RX statistics", 1, cmd_uart},
    {"tasks", "tasks", "Show background task statistics", 1, cmd_tasks},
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
    kprintf("Edge Gateway Bare-Metal V0.2\n");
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

static void cmd_uart(int argc, char *argv[])
{
    (void)argc; (void)argv;
    struct UartRxStats s;
    uart_get_rx_stats(&s);
    kprintf("RX IRQ count : %llu\n", (unsigned long long)s.irq_count);
    kprintf("RX received  : %llu\n", (unsigned long long)s.received);
    kprintf("RX dropped   : %llu\n", (unsigned long long)s.dropped);
    kprintf("RX errors    : %llu\n", (unsigned long long)s.errors);
    kprintf("RX buffered  : %u\n", (unsigned int)s.buffered);
}
static void cmd_tasks(int argc, char *argv[])
{
    (void)argc; (void)argv;
    struct GatewayStats s;
    gateway_get_stats(&s);
    kprintf("Sensor scans      : %llu\n", (unsigned long long)s.scan_count);
    kprintf("Missed periods    : %llu\n", (unsigned long long)s.missed_periods);
    kprintf("Last scan tick    : %llu\n", (unsigned long long)s.last_scan_tick);
    kprintf("Last alarm bitmap : 0x%02X\n", (unsigned int)s.alarm_bitmap);
    kprintf("Alarm transitions : %llu\n", (unsigned long long)s.alarm_transitions);
}
```

## 21. `kernel/main.c` 完整代码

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
#include "gateway.h"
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
              "       ARM64 Edge Gateway V0.2\n"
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
    if (uart_irq_init() != 0) {
        timer_stop();
        LOG_ERROR("UART IRQ initialization failed");
        boot_result |= 1U << 7;
        gateway_state = GATEWAY_ERROR;
        uart_flush();
        return boot_result;
    }
    gateway_init();
    LOG_INFO("UART RX IRQ initialized");
    LOG_INFO("RX Ring Buffer: 256 bytes (255 usable)");
    LOG_INFO("Sensor task period: 1000 ms (nominal)");
    LOG_INFO("Timer frequency: %llu Hz", (unsigned long long)timer_get_frequency());
    LOG_INFO("Timer interrupt rate: %u Hz", (unsigned int)timer_get_hz());
    gateway_state = GATEWAY_READY;
    irq_enable();
    LOG_INFO("IRQ enabled");
    LOG_INFO("System ready");
    cpu_show_state();
    gateway_ready_checkpoint();
    gateway_run();
}
```

## 22. `Makefile` 完整代码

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
    services/sensor.c app/shell.c app/command.c lib/ringbuf.c app/gateway.c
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

## 23. `tests/test_ringbuf.c` 完整代码

```c
#include <stdio.h>
#include <assert.h>
#include "ringbuf.h"
int main(void)
{
    struct RingBuffer rb;
    uint8_t value;
    ring_init(&rb);
    assert(ring_empty(&rb) && ring_count(&rb) == 0);
    assert(!ring_pop(&rb, &value));
    for (uint32_t i = 0; i < 255; i++) assert(ring_push(&rb, (uint8_t)i));
    assert(ring_full(&rb) && ring_count(&rb) == 255);
    assert(!ring_push(&rb, 0));
    for (uint32_t i = 0; i < 100; i++) {
        assert(ring_pop(&rb, &value)); assert(value == (uint8_t)i);
    }
    for (uint32_t i = 255; i < 355; i++) assert(ring_push(&rb, (uint8_t)i));
    assert(ring_full(&rb));
    for (uint32_t i = 100; i < 355; i++) {
        assert(ring_pop(&rb, &value)); assert(value == (uint8_t)i);
    }
    assert(ring_empty(&rb) && ring_count(&rb) == 0);
    puts("Ring Buffer test: PASS");
    return 0;
}
```

## 24. `tests/test_event_loop.c` 完整代码

```c
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "shell.h"
#include "gateway.h"
#include "sensor.h"
#include "uart.h"
#include "timer.h"
static int input[512];
static unsigned rd, wr, commands;
static char last[128];
static uint64_t ticks;
int uart_try_getc(void) { return rd == wr ? UART_RX_EMPTY : input[rd++]; }
void uart_putc(char c) { (void)c; }
void uart_puts(const char *s) { (void)s; }
int kprintf(const char *fmt, ...) { (void)fmt; return 0; }
uint64_t timer_get_ticks(void) { return ticks; }
uint32_t timer_get_hz(void) { return 10; }
void command_execute(int argc, char *argv[]) {
    commands++; last[0] = 0;
    for (int i = 0; i < argc; i++) { if (i) strcat(last, " "); strcat(last, argv[i]); }
}
static void feed(const char *s) { while (*s) input[wr++] = (unsigned char)*s++; }
static void drain(void) { while (shell_poll()) {} rd = wr = 0; }
int main(void) {
    sensor_init(); gateway_init(); shell_init();
    assert(shell_poll() == 0);
    feed("thres"); drain(); assert(commands == 0);
    ticks = 10; assert(gateway_task_poll());
    feed("hold 400\r\n"); drain(); assert(commands == 1 && !strcmp(last, "threshold 400"));
    feed("statx\bs\r"); drain(); assert(commands == 2 && !strcmp(last, "stats"));
    feed("sample 0 "); drain(); input[wr++] = UART_RX_LOST; feed("50\r"); drain(); assert(commands == 2);
    feed("stats\r"); drain(); assert(commands == 3 && !strcmp(last, "stats"));
    for (int i = 0; i < 128; i++) input[wr++] = 'x';
    feed("\r"); assert(shell_poll() == 32); drain(); assert(commands == 3);
    feed("a b c d e f g h i\r"); drain(); assert(commands == 3);
    sensor_set_value(0, 500); ticks = 45; assert(gateway_task_poll());
    struct GatewayStats s; gateway_get_stats(&s);
    assert(s.scan_count == 2 && s.missed_periods == 2 && s.last_scan_tick == 45);
    assert(s.alarm_bitmap == 0x49 && s.alarm_transitions == 1);
    ticks = 49; assert(!gateway_task_poll()); ticks = 50; assert(gateway_task_poll());
    puts("Shell and gateway event-loop test: PASS");
    return 0;
}
```

## 25. 构建与目标机运行

```bash
make clean
make OPT=-O0
make undefined
make run
# 退出 QEMU 后：
make OPT=-O2
make run OPT=-O2
```

预期启动：SVC result=60，count=1，GIC initialized，UART RX IRQ initialized，Ring Buffer 256 bytes (255 usable)，Sensor task period 1000 ms (nominal)，IRQ enabled，System ready，gateway>。保留 03-A CPU 状态输出，此时 IRQ mask 应为 0。实际 GIC 编号空间和 CNTFRQ 以读取结果为准。

| 命令 | 功能 |
|---|---|
| help/version/status | 帮助、版本 V0.2、状态 |
| sensor/stats | 数据及统计 |
| threshold 400 | 设置阈值 |
| sample 0 500 | 模拟采样 |
| scan/reset | 手动扫描、恢复默认 |
| ticks | Timer 统计 |
| uart | RX 统计 |
| tasks | 周期任务统计 |

实验一：输入 uart 加回车，若之前无输入，received 应为 5（CRLF 则 6 或更多，取决于输入），IRQ 次数不固定，正常 dropped/errors 为 0。

实验二：执行 tasks，等待数秒再执行，预期扫描次数持续增加；示例 3→8，last_scan_tick 30→80，missed=0。

实验三：只输入 thres 不回车，等待几秒再输入 hold 400 并回车，命令应成功，tasks 显示扫描次数仍增加。

实验四：reset 后等待扫描，sample 0 500，再等待扫描，报警位图由 0x48 到 0x49，变化次数增加一次。默认数据 253,261,248,385,270,264,412,257，阈值350，默认报警 S3/S6。

实验五：超长行、9 个参数、CRLF、退格、非法参数；验证原 9 条命令以及新增三条。尝试快速粘贴可能触发溢出，但是否触发取决于 QEMU 流控，不能保证。先用宿主测试验证逻辑。

## 26. 宿主机单元测试

```bash
gcc -std=c11 -Wall -Wextra -g -O2 -fsanitize=undefined -Iinclude tests/test_ringbuf.c lib/ringbuf.c -o /tmp/test_ringbuf
/tmp/test_ringbuf
gcc -std=c11 -Wall -Wextra -g -O2 -fsanitize=undefined -Iinclude tests/test_event_loop.c app/shell.c app/gateway.c services/sensor.c -o /tmp/test_event_loop
/tmp/test_event_loop
```

Ring Buffer 测试：空读、255 字节写满、第256次拒绝、读100、写100回绕、按 FIFO 顺序读完。事件循环测试：模拟 UART 字节及 LOST、分段命令、CRLF、退格、超长行、参数过多、32事件预算、后台任务合并、位图变化。测试使用模拟 command_execute，仅验证分发参数和是否拒绝损坏行，不是全部12条实际命令测试；Timer 和 UART MMIO 也未模拟。

## 27. GDB：UART 中断入口

终端1 make debug；终端2 gdb-multiarch build/O0/boot.elf。

```gdb
target remote 127.0.0.1:1234
break *uart_interrupt
continue
# 串口输入字符
p last_irq_id
x/1wx 0x09000040
set $en = *(unsigned int *)0x08000104
p/d ($en >> 1) & 1
```

预期 last_irq_id=33，使能位=1，MIS 可能为0x10或其他有效中断组合。不要读 DR/IAR。若单字节不触发，试多个字符或等待 RT。

## 28. GDB：Producer / Consumer / 临界区

```gdb
tbreak *ring_push
continue
set $rb = (struct RingBuffer *)$x0
p/c (unsigned char)$x1
p $rb->head
p $rb->tail
finish
p $rb->head
p $rb->tail
x/8cb &$rb->data[0]
```

X0 为 RingBuffer 地址，W1 低8位为字符，若初始空且输入 s，head 0→1，tail=0。随后用 info breakpoints 找到 UART ISR 普通断点编号并 disable 对应编号。

```gdb
tbreak *ring_pop
continue
set $rb = (struct RingBuffer *)$x0
set $out = (unsigned char *)$x1
p/d ($cpsr >> 7) & 1
bt
finish
p/d (int)$x0
```

IRQ 屏蔽位应为1。返回1才查看 `p/c *$out` 以及 `p $rb->tail`；返回0表示队列为空，重新测试。注意在消费者可能尚未获得输入时 ring_pop 也会调用，建议使用条件断点 `break *ring_pop if ((struct RingBuffer *)$x0)->head != ((struct RingBuffer *)$x0)->tail`。

调用链：ring_pop←uart_try_getc←shell_poll←gateway_run；生产者 ring_push←uart_interrupt←irq_handler←irq_entry。无专门异常 DWARF 展开信息时 bt 可能无法跨 IRQ 边界。

## 29. GDB：后台任务

重新启动调试实例：

```gdb
tbreak *gateway_ready_checkpoint
continue
watch -l 'gateway.c'::task_stats.scan_count
continue
bt
p 'gateway.c'::task_stats
```

预期 scan_count 0→1，调用链来自主循环 gateway_task_poll，而非 ISR。不要对频繁调用的 gateway_task_poll 设置无条件永久断点。O2 优化后符号与停点行为可能变化，先用 O0。

## 30. 故障排查

| 现象 | 检查 |
|---|---|
| 输入无回显 | UART_IMSC/MIS、SPI33 target、DAIF.I |
| Timer正常 UART无IRQ | GIC SPI使能、路由、触发方式、RX/RT |
| IRQ风暴 | FIFO 未消费、设备条件未解除、EOI |
| 字符缺失 | 是否存在两个 DR 读取者、队列满、硬件错误 |
| 输入损坏后不能恢复 | 是否收到新的 CR/LF；重同步可能多丢一行 |
| 后台任务为0 | Timer ticks、task_period、是否还用 shell_run |
| O2异常 | 越界、共享数据保护、汇编约束、MMIO |

## 31. Linux 与 C++ 的联系

UART ISR → request_irq；Ring Buffer → kfifo/循环队列；irq_save → local_irq_save；延后业务 → workqueue 等；非阻塞 RX → O_NONBLOCK / -EAGAIN；shell_poll → TCP/Modbus 分帧状态机；gateway_run → 事件循环；Timer → 内核定时器或 timerfd。Linux 等待队列可以让线程睡眠与被唤醒，本工程没有调度器。

| 功能 | V0.1 | V0.2 |
|---|---|---|
| RX/TX | 轮询/轮询 | 中断/轮询 |
| Shell | 阻塞 | 非阻塞 RX 状态机 |
| 采样 | 命令扫描 | 名义1秒周期+命令扫描 |
| 并发 | 串行 | ISR与主循环协作 |
| 缓冲 | 行数组 | 255有效字节软件FIFO+行数组 |
| 命令 | 9 | 12 |

## 32. 实际验证记录

使用 Clang --target=aarch64-none-elf、LLD 对完整工程进行 O0/O2 静态构建（不是 GNU Makefile 实际构建）。两个 ELF 链接成功，nm -u 无输出，链接断言通过。size 结果：

| 项目 | O0 | O2 |
|---|---:|---:|
| text（含只读数据） | 26250 | 21584 |
| data | 16 | 16 |
| bss（含栈） | 66256 | 66256 |
| _start | 0x40080000 | 0x40080000 |
| exception_vectors | 0x40080800 | 0x40080800 |
| exception_vectors_end | 0x40081000 | 0x40081000 |
| uart_interrupt | 0x4008543c | 0x40084300 |
| ring_push | 0x40084388 | 0x40083358 |
| gateway_task_poll | 0x40081f4c | 0x40081c1c |

地址依链接顺序与编译器变化。宿主 GCC O2 + UBSan 实测输出：

```text
Ring Buffer test: PASS
Shell and gateway event-loop test: PASS
```

当前容器无 GNU ARM64 GCC、QEMU、GDB multiarch，因此真实 IRQ、FIFO/RT 时序、串口、目标机全部命令和 GDB 验收仍未实测。源码沿用课堂算法，主要压缩排版，保留03-A CPU状态输出、增加测试和统计语义说明；没有声称解决全部硬件接收错误或实现无锁多核队列。

## 33. 验收清单与下一节

- [ ] 理解 head/tail 与空满判断、回绕、容量取舍
- [ ] 本机通过 Ring Buffer 与事件循环单元测试
- [ ] GNU ARM64 O0/O2 构建与实际 QEMU 启动
- [ ] UART RX/RT、ISR 到 Ring Buffer、错误恢复验证
- [ ] 理解 SPSC 与 IRQ 临界区
- [ ] 非阻塞 Shell 与周期任务、12条命令
- [ ] 无输入及部分输入时后台扫描仍持续增加
- [ ] GDB INTID33、push/pop、scan_count 验证
- [ ] O0/O2 目标机功能一致

第三章理论覆盖4/6。下一节03-E：MMU、多级页表与地址转换；结合 xv6 Sv39，重点 TTBR/TCR/MAIR、页表描述符和 MMIO 属性，避免重写复杂内存管理器。随后03-F Cache/TLB/屏障，再进入 U-Boot。

参考资料（进一步阅读）：Arm PL011 TRM https://developer.arm.com/documentation/ddi0183/latest/ ；GICv2 规范 https://developer.arm.com/documentation/ihi0048/latest/ ；QEMU PL011 源码 https://github.com/qemu/qemu/blob/v8.2.2/hw/char/pl011.c 。本次整理未重新联网验证这些资料。

## 34. 思考题与面试题

1. 为什么硬件 FIFO 外还需要软件 Ring Buffer？
2. RX 与 RT 中断的区别？
3. RIS、IMSC、MIS 的关系？
4. head 和 tail 的含义？
5. 如何判断空和满？
6. 为什么256槽只有255有效字节？
7. 为什么容量常选2的幂？
8. 如何计算有效数据数量？
9. 什么是 SPSC？
10. 为什么单核 ISR 与主程序仍需保护？
11. volatile 能否代替锁或屏障？
12. 为什么先写 data 再更新 head？
13. 为什么不能同时读 UART_DR？
14. 为什么 ISR 不解析命令？
15. 为什么 ISR 有处理预算？
16. 为什么溢出后要丢弃命令？
17. 阻塞与非阻塞 Shell 的区别？
18. 为什么需要持久状态？
19. 为什么 Shell 有预算？
20. 为什么 Timer ISR 不执行 sensor_scan？
21. 如何处理错过多个周期？
22. WFI 能否直接解决全部等待问题？
23. 当前 Ring Buffer 能否用于多核？
24. 与 Linux kfifo/poll 的联系？
25. missed_periods 是否等于丢失的硬件定时中断？
26. UART errors 是否等于坏字节数？

## 35. 参考答案

1. 解耦有限硬件 FIFO 与业务处理速度。
2. RX 达到接收触发条件；RT 处理非空 FIFO 的接收超时。
3. MIS 是经过 IMSC 允许的 RIS 状态。
4. 分别是下一次写入、读取索引。
5. head==tail 空；next_head==tail 满。
6. 保留一槽区分空满。
7. 可用位掩码回绕及计算距离。
8. (head-tail)&(capacity-1)，无符号、2幂容量。
9. 单生产者单消费者。
10. IRQ 可以异步打断主程序。
11. 不能，volatile 不提供互斥、原子性或完整同步。
12. 数据准备后才能发布索引；多核还需正确内存顺序。
13. DR 读取消费 FIFO，多个读者破坏字节流。
14. 减少 ISR 延迟及硬件业务耦合。
15. 防止持续输入导致单次 ISR 无法及时结束。
16. 缺字可能变成合法但错误的命令。
17. 前者等完整行，后者处理已有数据并返回。
18. 保存未完成的输入进度。
19. 防止连续输入饿死后台任务，但 TX 仍可能阻塞。
20. 缩短 ISR，业务状态由主程序串行维护。
21. Catch-up 或合并/跳过，本节用后者。
22. 不能，需要解决检查到等待间的竞争窗口。
23. 不能直接使用，当前依赖单核 IRQ 临界区。
24. kfifo 缓冲数据，poll 暴露数据就绪事件。
25. 不等于，仅统计基于已记录软件 tick 的未执行周期。
26. 不等于，MIS 和 DR 错误可能重复记账，恢复丢弃也单独处理。
