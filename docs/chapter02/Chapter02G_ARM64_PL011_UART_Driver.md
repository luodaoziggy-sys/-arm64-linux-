# Chapter 02-G：PL011 UART 串口驱动

> ARM64 嵌入式 Linux 与工业边缘网关开发课程 · 第二章第七节 · 正式课程讲义
>
> 前置：02-A～02-F（QEMU virt、启动、链接脚本、栈、DATA/BSS、裸机 C 运行库）。
> 平台：Ubuntu 24.04 / QEMU 8.2.2 virt / Cortex-A57 / AArch64 / 单核 / 128 MiB RAM。
> 本节目标：不依赖 Linux、glibc 或半主机调用，使用 MMIO 驱动 PL011，实现启动日志与串口回显。

## 1. 学习目标与整体路线

- 理解异步串行通信、115200 8N1、FIFO 和移位寄存器。
- 掌握 PL011 寄存器地址、位域、分频计算和初始化顺序。
- 将第一章的 LDR/STR、位运算、volatile、条件跳转用于真实的设备访问模型。
- 完成模块化 UART 驱动、阻塞/非阻塞接收、字符串输出和回显实验。
- 使用 GDB 检查寄存器、参数、汇编与设备访问副作用。
- 区分 QEMU 模拟行为与真实硬件，理解后续中断、环形缓冲区和 Linux TTY 的学习方向。

```text
02-D start.S：设置 SP
        ↓
02-E 初始化 .data / .bss
        ↓
02-F 进入 C 环境，提供 memcpy / memset / strlen 等
        ↓
02-G uart_init → uart_putc → uart_puts → 串口回显
        ↓
02-H 自主实现 printf → 格式化启动日志
```

此前只能通过 GDB 检查变量，原因是裸机没有 Linux 的 write 系统调用、终端驱动和标准输出运行环境。本节直接建立输出通路。

```text
Linux 应用                         当前裸机
printf                             uart_puts
  ↓ libc                             ↓ uart_putc
write 系统调用                     检查 UARTFR
  ↓ 内核 TTY / UART 驱动             ↓ 写 UARTDR
UART 控制器                        PL011 控制器
  ↓                                  ↓
物理串口或终端                     QEMU 字符后端 → Ubuntu 终端
```

## 2. UART 通信基础

UART（Universal Asynchronous Receiver/Transmitter）是通用异步收发器。串行表示数据按位传输；异步表示通信双方没有共享的独立时钟线，双方各自使用时钟，事先约定波特率、数据位、校验和停止位，通过起始位同步接收。

```text
设备 A                         设备 B
TX  ────────────────────────→ RX
RX  ←──────────────────────── TX
GND ───────────────────────── GND
```

真实硬件必须确认电平兼容，例如 3.3 V CMOS UART 不能直接连接 RS-232 电平接口；RS-485 通常需要额外的差分收发器。UART 控制器和物理电气标准不是同一个概念。QEMU 实验无需实际接线。

| 接口 | 时钟 | 常见用途 |
|---|---|---|
| UART | 无共享时钟线 | 调试日志、串口传感器 |
| SPI | SCLK | 高速板内外设 |
| I2C | SCL | 多设备低速板内通信 |
| CAN | 无独立共享时钟线，协议同步 | 工业、汽车总线 |

### 2.1 115200 8N1

| 字段 | 含义 |
|---|---|
| 115200 | 波特率，普通二进制 UART 中等于线路 bit/s |
| 8 | 数据位数 |
| N | 无校验 |
| 1 | 一个停止位 |

普通非反相 UART 空闲为高，起始位为低，停止位为高。数据位通常低位先发。

字符 A = ASCII 65 = 0x41 = 0100 0001（按高位到低位书写）。线路发送顺序为 D0～D7：1 0 0 0 0 0 1 0。

```text
时间 →
         Idle Start D0  D1  D2  D3  D4  D5  D6  D7  Stop Idle
位值       1    0    1   0   0   0   0   0   1   0    1    1
高电平  ─────┐    ┌───┐                   ┌───┐    ┌────────
             │    │   │                   │   │    │
低电平       └────┘   └───────────────────┘   └────┘
              起始     数据位（LSB first）          停止
```

接收端检测起始位下降沿后，利用自身时钟在适当位置采样各数据位，检查停止位及可选校验位。波特率误差过大可能造成接收错误。

### 2.2 实际有效传输率

- 单位时间：1 / 115200 ≈ 8.68 μs/bit。
- 一帧 1 + 8 + 0 + 1 = 10 bit，约 86.81 μs。
- 理想字符传输率 115200 / 10 = 11520 Byte/s，数据位效率 80%。
- 9600 8N1 理想为 960 Byte/s；115200 8E1 则为约 10472.7 Byte/s。

实际还要考虑帧间空闲、协议头、CRC、处理开销。工业网关若接收速度高于软件处理速度，缓冲区最终会溢出。

## 3. UART 控制器、FIFO 与移位寄存器

CPU 执行 STR 的速度与 UART 线路发送速度不匹配。FIFO（First In First Out）提供暂存空间；移位寄存器负责串并转换。

```text
                     CPU / APB 总线
                     ↓ 写      ↑ 读
                     UARTDR 数据寄存器
                     ↓          ↑
              ┌───────────┐ ┌───────────┐
              │ TX FIFO   │ │ RX FIFO   │
              │ A B C ... │ │ X Y ...   │
              └─────┬─────┘ └─────┬─────┘
                    ↓             ↑
              发送移位寄存器    接收移位寄存器
                    ↓             ↑
                   TX             RX
```

经典 PL011 提供独立的发送和接收 FIFO（典型 16 项，具体以实现为准）。接收项还包含错误状态。以下用四项 FIFO 教学示意，不代表实际容量。

```text
队首（最先发送）                   队尾
初始        [ A ][ B ][   ][   ]   TXFF=0 TXFE=0
CPU 写 C    [ A ][ B ][ C ][   ]   TXFF=0
CPU 写 D    [ A ][ B ][ C ][ D ]   TXFF=1
硬件取 A    [ B ][ C ][ D ][   ]   TXFF=0
CPU 写 E    [ B ][ C ][ D ][ E ]   TXFF=1
```

TX FIFO 满时必须等待；RX FIFO 空时没有有效数据可读。FIFO 空并不等于线路已经发送完毕：最后一个字符可能仍在移位寄存器中。

## 4. QEMU virt 地址布局与设备树

```text
高地址
0x48000000 ─────────── RAM 结束（不包含）
             128 MiB RAM：代码、数据、栈
0x40080000             本工程 ELF 入口
0x40000000 ─────────── RAM 起点
             ... 其他区域 ...
0x0A000000 ─────────── VirtIO MMIO 区域起点
             ...
0x09010000 ─────────── RTC（当前典型布局）
0x09001000 ─────────── UART0 区域结束（不包含）
0x09000000 ─────────── PL011 UART0，4 KiB MMIO
             ...
0x08010000 ─────────── GIC CPU interface
0x08000000 ─────────── GIC distributor
             ...
0x00000000 ─────────── Flash 起点
低地址（非比例图）
```

UART0 基地址 0x09000000，范围 [0x09000000, 0x09001000)。不能把外设区域当普通 RAM 使用。除 QEMU 文档保证的固定区域外，外设地址应从设备树确认。

```bash
qemu-system-aarch64 \
    -machine virt,gic-version=2,secure=off,virtualization=off,dumpdtb=virt.dtb \
    -cpu cortex-a57 -smp 1 -m 128M -nographic

dtc -I dtb -O dts -o virt.dts virt.dtb
grep -A 12 'pl011@9000000' virt.dts
grep -B 5 -A 5 'clock-frequency' virt.dts
```

预期设备树片段（省略 phandle 等实际值）：

```dts
pl011@9000000 {
    compatible = "arm,pl011", "arm,primecell";
    reg = <0x00 0x09000000 0x00 0x1000>;
    interrupts = <0x00 0x01 0x04>;
    clock-names = "uartclk", "apb_pclk";
    // clocks 属性引用实际时钟节点
};
```

根节点通常使用两个地址 cell、两个大小 cell。reg 前两项组成 64 位地址，后两项组成 64 位长度。interrupts 在 GIC 绑定下表示 SPI 1（INTID 33）、高电平触发。本节不启用 IRQ。参考时钟为 24 MHz（0x016e3600），应通过 clocks 的 phandle 找到对应 clock-frequency，而不是随意选取某个时钟节点。

## 5. MMIO、volatile 与 ARM64 访存

```text
STR W0,[X1]
     ↓ CPU 地址访问（当前 MMU 关闭）
系统互连 / 地址译码
     ├── X1=0x40081000 → RAM，保存普通数据
     └── X1=0x09000000 → UARTDR，触发设备写操作
```

```c
*(uint32_t *)0x40081000 = 65;          // 仅作地址访问示意
*(volatile uint32_t *)0x09000000 = 65; // UART 已配置时发送 A
```

第一行只是概念示例，不要在当前工程中任意写入该 RAM 地址，它可能属于代码或数据段。第二行是实际设备寄存器访问。

`uintptr_t` 能容纳指针转换后的整数地址；`uint32_t` 指定 32 位访问；`volatile` 使编译器按 volatile 语义保留必要的读写。`static inline` 使头文件函数具有内部链接，并允许编译器内联，但不保证一定内联。

```text
无 volatile：可能读取一次 → 重复判断旧值 → 无法感知变化
有 volatile：读取 UARTFR → 判断 TXFF ─┐
                  ↑                    │ 满
                  └────────────────────┘
                             未满 → 写 UARTDR
```

volatile 不是原子操作、锁或 CPU 内存屏障，也不能替代 MMU Device Memory 属性。真实系统还需要按设备要求处理内存顺序和屏障。本节假设单核、MMU 关闭、无其他 UART 使用者。Linux 驱动将使用 ioremap、readl/writel 等接口，而非直接解引用物理地址。

## 6. PL011 寄存器总表

实际地址 = UART_BASE + offset。

| 寄存器 | 偏移 | 实际地址 | 功能 |
|---|---:|---:|---|
| UARTDR | 0x00 | 0x09000000 | 数据收发 |
| UARTRSR/ECR | 0x04 | 0x09000004 | 接收错误状态/清除 |
| UARTFR | 0x18 | 0x09000018 | FIFO 与忙状态 |
| UARTIBRD | 0x24 | 0x09000024 | 整数分频 |
| UARTFBRD | 0x28 | 0x09000028 | 小数分频 |
| UARTLCR_H | 0x2C | 0x0900002C | 数据帧配置 |
| UARTCR | 0x30 | 0x09000030 | UART 控制 |
| UARTIFLS | 0x34 | 0x09000034 | FIFO 中断阈值 |
| UARTIMSC | 0x38 | 0x09000038 | 中断屏蔽/使能 |
| UARTRIS | 0x3C | 0x0900003C | 原始中断状态 |
| UARTMIS | 0x40 | 0x09000040 | 屏蔽后中断状态 |
| UARTICR | 0x44 | 0x09000044 | 写 1 清除对应中断 |
| UARTDMACR | 0x48 | 0x09000048 | DMA 控制 |

### 6.1 UARTDR 数据寄存器

```text
31           12  11  10   9   8  7                 0
+--------------+---+---+---+---+--------------------+
| Reserved     |OE |BE |PE |FE | DATA[7:0]          |
+--------------+---+---+---+---+--------------------+
                 接收错误状态        字节数据
```

OE：接收溢出；BE：Break；PE：校验错误；FE：帧格式错误。发送时写低 8 位，接收时读取低 8 位并检查错误位。ECR 写入任意值可清除接收错误状态。ICR 与 ECR 不同，ICR 用写 1 清除对应中断。

读取 DR 可能弹出 RX FIFO 队首，改变硬件状态。因此不能像普通内存那样随意重复读取。

### 6.2 UARTFR 状态寄存器

```text
bit   8     7     6     5     4     3     2     1     0
    +-----+-----+-----+-----+-----+-----+-----+-----+-----+
    | RI  |TXFE |RXFF |TXFF |RXFE |BUSY | DCD | DSR | CTS |
    +-----+-----+-----+-----+-----+-----+-----+-----+-----+
                        ↑     ↑     ↑
                     发送满 接收空 正忙
```

| Bit | 名称 | 掩码 | 置 1 含义 |
|---:|---|---:|---|
| 7 | TXFE | 0x80 | TX FIFO 空 |
| 6 | RXFF | 0x40 | RX FIFO 满 |
| 5 | TXFF | 0x20 | TX FIFO 满 |
| 4 | RXFE | 0x10 | RX FIFO 空 |
| 3 | BUSY | 0x08 | UART 忙于发送 |

假设 FR=0x90，则 TXFE=1、RXFE=1、TXFF=0、BUSY=0。其他状态位可能使实际值不同，应该用掩码判断而不是比较整个寄存器。

```c
if (flags & (1U << 5)) { /* TX FIFO 满 */ }
if (flags & (1U << 4)) { /* RX FIFO 空 */ }
```

```text
TX FIFO [ ][ ][ ][ ] → 移位寄存器 [A] → TX 正在发送
TXFE=1                  BUSY=1
```

判断能否写：TXFF；判断 FIFO 是否空：TXFE；判断线路发送完成：BUSY（真实 PL011）。RS-485 半双工切换方向尤其需要关注发送完成，而不只是 FIFO 空。

## 7. 波特率与线路配置

### 7.1 IBRD / FBRD 分频计算

PL011 标准 16 倍采样分频：

$$BRD=\frac{UARTCLK}{16\times BaudRate}$$

24 MHz、115200：BRD = 13.0208333。

- IBRD = 13。
- FBRD = round(0.0208333 × 64) = 1。
- 实际理论波特率 = 24000000 / [16 × (13 + 1/64)] ≈ 115246.10 baud。
- 相对误差约 +0.0400%。

整数计算可先算分频值的 64 倍，避免小数舍入进位问题：

```c
// 假设 baud 非零，输入时钟与目标波特率均合法。
uint64_t divisor64 = ((uint64_t)4 * uart_clock + baud / 2) / baud;
uint32_t ibrd = divisor64 / 64;
uint32_t fbrd = divisor64 % 64;
```

动态配置时还要检查 PL011 合法分频范围（包括最大整数分频时小数部分的限制）及实际波特率误差。本节固定 13 和 1。QEMU 字符后端不等于物理线路时序，不能用终端打印速度验证实际波特率。

### 7.2 UARTLCR_H：8N1 与 FIFO

```text
bit     7    6    5    4    3    2    1    0
       SPS  WLEN[1:0] FEN STP2 EPS  PEN  BRK
value   0    1    1    1    0    0    0    0
        └──────────── 0x70 ───────────────┘
```

WLEN=11：8 数据位；FEN=1：启用 FIFO；STP2=0：1 停止位；PEN=0：无校验；BRK=0：正常发送；SPS=0：无 stick parity。

```c
#define UART_LCRH_WLEN_8 (3U << 5) // 0x60
#define UART_LCRH_FEN    (1U << 4) // 0x10
// OR = 0x70
```

先写 IBRD/FBRD，再写 LCR_H，符合 PL011 分频更新机制。

### 7.3 UARTCR：开启收发

```text
bit    9    8    7    6    5    4    3    2    1    0
       RXE  TXE                                    UARTEN
value   1    1    0    0    0    0    0    0    0    1
        └────────────── 0x301 ─────────────────────┘
```

RXE=0x200，TXE=0x100，UARTEN=0x001，组合 0x301。其余位本实验置零，不启用硬件流控等功能。

## 8. 初始化流程与寄存器变化

```mermaid
flowchart TD
 A[检查 BUSY] --> B{发送忙?}
 B -->|是| A
 B -->|否| C[UARTCR=0 禁用 UART]
 C --> D[LCR_H=0 禁用 FIFO]
 D --> E[IMSC=0 DMACR=0]
 E --> F[ECR=0 ICR=0x7FF]
 F --> G[IBRD=13 FBRD=1]
 G --> H[LCR_H=0x70]
 H --> I[CR=0x301 开启 UART]
```

| 阶段 | 写入寄存器 | 值 |
|---|---|---|
| 禁用 | CR / LCR_H | 0 / 0 |
| 禁止中断与 DMA | IMSC / DMACR | 0 / 0 |
| 清除状态 | ECR / ICR | 0 / 0x7FF |
| 分频 | IBRD / FBRD | 0x0D / 0x01 |
| 帧格式 | LCR_H | 0x70 |
| 开启 | CR | 0x301 |

这是冷启动、无其他使用者的教学流程，不是运行中任意修改波特率的通用流程。真实硬件需要遵循手册的停机、发送完成、FIFO 清理和重配置要求。本节忙等待没有超时，若硬件异常可能无限等待。

## 9. 发送驱动 uart_putc 与汇编

```mermaid
flowchart TD
 A[uart_putc c] --> B[读取 UARTFR]
 B --> C{TXFF 为 1?}
 C -->|是| B
 C -->|否| D[写 UARTDR 低8位]
 D --> E[返回]
```

```c
void uart_putc(char c)
{
    while (mmio_read32(UART_FR) & UART_FR_TXFF) {}
    mmio_write32(UART_DR, (uint8_t)c);
}
```

O2 下可能生成以下汇编（寄存器分配及指令形式以实际编译为准）：

```asm
uart_putc:
    mov x1, #0x09000000
.Lwait:
    ldr w2, [x1, #24]
    tbnz w2, #5, .Lwait
    and w0, w0, #0xff
    str w0, [x1]
    ret
```

假设调用 uart_putc('A')，AAPCS64 参数位于 W0 低位，ASCII 0x41。`ldr w2,[x1,#24]` 读取 0x09000018（24 是十进制）。TBNZ 测试 bit5，不修改 NZCV。假设先读到 0x20，则跳回；下一次读到 0x90，则继续。AND 保留低 8 位，STR 写到 0x09000000，触发发送。

| 步骤 | W0 | X1 | W2 | 行为 |
|---|---|---|---|---|
| 函数入口 | 低8位 0x41 | 未定 | 未定 | 接收参数 |
| MOV | 0x41（示例） | 0x09000000 | 未定 | 生成基地址 |
| LDR | 不变 | 不变 | 0x20（假设） | TXFF=1 |
| TBNZ | 不变 | 不变 | 0x20 | 跳回 |
| 再次 LDR | 不变 | 不变 | 0x90（假设） | TXFF=0 |
| AND / STR | 0x41 | 不变 | 0x90 | 写 DR |

O0 可能调用 mmio_read32/mmio_write32，使用栈保存参数；O2 通常内联。两者遵循相同 ABI 和设备访问语义。QEMU 不一定能实际观察到 TXFF=1。

## 10. 接收驱动：阻塞与非阻塞

```mermaid
flowchart TD
 A[uart_getc] --> B[读取 UARTFR]
 B --> C{RXFE 为 1?}
 C -->|是| B
 C -->|否| D[读取 UARTDR 一次]
 D --> E{错误位非零?}
 E -->|是| F[清除 ECR 丢弃字节]
 F --> B
 E -->|否| G[返回低8位]
```

阻塞式 uart_getc 在没有有效字符时一直轮询；非阻塞 uart_try_getc 检查一次后立即返回。返回 int 可区分全部 256 种字节值和负数状态码。

| uart_try_getc 返回值 | 意义 |
|---|---|
| 0～255 | 有效字节 |
| -1 | 当前没有数据 |
| -2 | 读取到有错误状态的字节，已丢弃 |

```text
阻塞：  调用 → 等待 → 等待 → 收到数据 → 返回 → 其他任务
非阻塞：调用 → 无数据返回 → 其他任务 → 再检查 → 收到数据
```

裸机忙等待不等于 Linux 阻塞 I/O：Linux 可以让进程睡眠、调度其他进程。非阻塞接口也不自动降低 CPU 占用；若主循环持续轮询仍会消耗 CPU。

## 11. 字符串输出、CR/LF 与 flush

`uart_puts` 遍历 NUL 结尾字符串，每次调用 uart_putc。对 LF 自动插入 CR；`uart_putc` 不转换任何字节。

```text
uart_puts("A\nB") → 41 0D 0A 42
uart_putc('\n')   → 0A
```

CR (0x0D) 回到行首；LF (0x0A) 换行。终端模式可能自动转换换行；本项目在文本输出层转换，避免二进制协议的字节被修改。不要向 uart_puts 传入已包含 CRLF 的字符串，否则会重复 CR。二进制数据应按长度调用原始字节发送接口，而不是依赖 NUL 结尾。

`uart_flush()` 等待 BUSY 清零，在真实 PL011 中用于等待发送结束；QEMU 的 BUSY 模型有限，不能用于验证物理线路最后一位的时序。

## 12. 完整实验工程

在 02-F 的工程基础上继续开发，不破坏原有目录：

```bash
cd ~/Embedded-Edge-Gateway/labs/02_baremetal
cp -r 06_c_runtime 07_uart_driver
cd 07_uart_driver
rm -rf build
mkdir -p drivers
```

如果 07_uart_driver 已存在，请先检查内容，不要重复复制或覆盖已有修改。

```text
07_uart_driver/
├── boot/start.S
├── drivers/uart.c
├── kernel/main.c
├── lib/memory.c
├── lib/string.c
├── include/runtime.h
├── include/mmio.h
├── include/uart.h
├── linker.ld
└── Makefile
```

```text
kernel/main.c    应用层：启动日志 / 自检 / 回显
       ↓
include/uart.h   驱动公共接口
       ↓
drivers/uart.c   PL011 专用寄存器与逻辑
       ↓
include/mmio.h   通用 32 位 MMIO 访问
       ↓
PL011 UART       硬件设备模型
```

以下给出全部十个文件，启动汇编、链接脚本及运行库沿用 02-F，避免需要来回翻阅旧讲义。保留上节 GNU 工具链 Makefile，仅增加驱动源码及修改串口后端。

### 12.1 `boot/start.S`

```asm
.section .text.boot,"ax"
.balign 4
.global _start
.type _start,%function
_start:
    mrs x0, CurrentEL
    lsr x0, x0, #2
    cmp x0, #1
    b.ne boot_error
    msr DAIFSet, #0xf
    msr SPSel, #1
    ldr x0, =__stack_top
    mov sp, x0
    mov x29, #0
    mov x30, #0
.global stack_initialized
stack_initialized:
    ldr x0, =__data_load_start
    ldr x1, =__data_start
    ldr x2, =__data_end
.global data_init_begin
data_init_begin:
    cmp x0, x1
    b.eq data_init_done
.global data_copy_loop
data_copy_loop:
    cmp x1, x2
    b.hs data_init_done
    ldrb w3, [x0], #1
    strb w3, [x1], #1
    b data_copy_loop
.global data_init_done
data_init_done:
    ldr x0, =__bss_start
    ldr x1, =__bss_end
.global bss_init_begin,bss_clear_loop
bss_init_begin:
bss_clear_loop:
    cmp x0, x1
    b.hs bss_init_done
    strb wzr, [x0], #1
    b bss_clear_loop
.global bss_init_done
bss_init_done:
    bl kernel_main
.global kernel_returned
kernel_returned:
    mov w20, w0
    cbnz w20, boot_error
    mov x22, #1
.global boot_success
boot_success:
    b boot_success
.global boot_error
boot_error:
    mov x22, #0
.Lerror_loop:
    b .Lerror_loop
.ltorg
.size _start, .-_start
.section .note.GNU-stack,"",%progbits
```

### 12.2 `linker.ld`

```ld
OUTPUT_ARCH(aarch64)
ENTRY(_start)
MEMORY { RAM (rwx) : ORIGIN = 0x40080000, LENGTH = 0x07F80000 }
PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }
SECTIONS
{
    . = ORIGIN(RAM);
    __image_start = .;
    .text ALIGN(16) : {
        __text_start = .;
        KEEP(*(.text.boot))
        *(.text) *(.text.*)
        __text_end = .;
    } > RAM :text
    .rodata ALIGN(16) : {
        __rodata_start = .;
        *(.rodata) *(.rodata.*)
        __rodata_end = .;
    } > RAM :text
    .data ALIGN(0x1000) : {
        __data_start = .;
        *(.data) *(.data.*)
        . = ALIGN(8);
        __data_end = .;
    } > RAM :data
    __data_load_start = LOADADDR(.data);
    .bss ALIGN(16) (NOLOAD) : {
        __bss_start = .;
        *(.bss) *(.bss.*) *(COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } > RAM :data
    .stack ALIGN(16) (NOLOAD) : {
        __stack_bottom = .;
        . += 64K;
        __stack_top = .;
    } > RAM :data
    __image_end = .;
    __ram_end = ORIGIN(RAM) + LENGTH(RAM);
    /DISCARD/ : { *(.comment) *(.note.GNU-stack) *(.eh_frame*) }
    ASSERT(__image_end <= __ram_end, "Image exceeds RAM")
    ASSERT((__stack_top & 15) == 0, "Stack top is not aligned")
    ASSERT(__data_load_start == __data_start, "Unexpected split DATA address")
}
```

### 12.3 `include/runtime.h`

```c
#ifndef RUNTIME_H
#define RUNTIME_H
#include <stddef.h>
#include <stdint.h>
void *memset(void *dst, int value, size_t n);
void *memcpy(void *restrict dst, const void *restrict src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *str);
#endif
```

### 12.4 `lib/memory.c`

```c
#include "runtime.h"

void *memset(void *dst, int value, size_t n)
{
    unsigned char *d = dst;
    unsigned char byte = (unsigned char)value;
    for (size_t i = 0; i < n; i++)
        d[i] = byte;
    return dst;
}

void *memcpy(void *restrict dst, const void *restrict src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    for (size_t i = 0; i < n; i++)
        d[i] = s[i];
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (d == s || n == 0)
        return dst;
    if ((uintptr_t)d < (uintptr_t)s) {
        for (size_t i = 0; i < n; i++)
            d[i] = s[i];
    } else {
        while (n != 0) {
            n--;
            d[n] = s[n];
        }
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = a;
    const unsigned char *q = b;
    for (size_t i = 0; i < n; i++) {
        if (p[i] != q[i])
            return (int)p[i] - (int)q[i];
    }
    return 0;
}
```

### 12.5 `lib/string.c`

```c
#include "runtime.h"
size_t strlen(const char *str)
{
    size_t len = 0;
    while (str[len] != '\0')
        len++;
    return len;
}
```

### 12.6 `include/mmio.h`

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
#endif
```

### 12.7 `include/uart.h`

```c
#ifndef UART_H
#define UART_H
void uart_init(void);
void uart_putc(char c);
char uart_getc(void);
int uart_try_getc(void);
void uart_puts(const char *str);
void uart_flush(void);
#endif
```

### 12.8 `drivers/uart.c`

```c
#include <stdint.h>
#include "mmio.h"
#include "uart.h"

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
}

void uart_putc(char c)
{
    while (mmio_read32(UART_FR) & UART_FR_TXFF) {}
    mmio_write32(UART_DR, (uint8_t)c);
}

char uart_getc(void)
{
    for (;;) {
        while (mmio_read32(UART_FR) & UART_FR_RXFE) {}
        uint32_t data = mmio_read32(UART_DR);
        if (data & UART_DR_ERROR_MASK) {
            mmio_write32(UART_ECR, 0);
            continue;
        }
        return (char)(data & UART_DR_DATA_MASK);
    }
}

int uart_try_getc(void)
{
    if (mmio_read32(UART_FR) & UART_FR_RXFE)
        return -1;
    uint32_t data = mmio_read32(UART_DR);
    if (data & UART_DR_ERROR_MASK) {
        mmio_write32(UART_ECR, 0);
        return -2;
    }
    return (int)(data & UART_DR_DATA_MASK);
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
```

### 12.9 `kernel/main.c`

```c
#include "runtime.h"
#include "uart.h"

volatile uint32_t initialized_value = 100;
volatile uint32_t zero_value;
volatile uint32_t boot_result;

static int runtime_self_test(void)
{
    unsigned char src[4] = {0x11, 0x22, 0x33, 0x44};
    unsigned char dst[4];
    memset(dst, 0, sizeof(dst));
    memcpy(dst, src, sizeof(src));
    if (memcmp(src, dst, sizeof(src)) != 0)
        return -1;
    if (strlen("ARM64") != 5)
        return -2;
    return 0;
}

uint32_t kernel_main(void)
{
    uart_init();
    uart_puts("\n================================\n");
    uart_puts(" ARM64 Edge Gateway Boot\n");
    uart_puts("================================\n\n");
    uart_puts("Stack initialized.\n");
    if (initialized_value != 100) {
        uart_puts("DATA initialization failed!\n");
        boot_result = 1;
        return 1;
    }
    uart_puts("DATA initialized.\n");
    if (zero_value != 0) {
        uart_puts("BSS initialization failed!\n");
        boot_result = 2;
        return 2;
    }
    uart_puts("BSS initialized.\n");
    if (runtime_self_test() != 0) {
        uart_puts("Runtime self-test failed!\n");
        boot_result = 3;
        return 3;
    }
    uart_puts("Runtime initialized.\n");
    uart_puts("UART initialized.\n\n");
    uart_puts("Hello ARM64!\n\n");
    boot_result = 0;
    uart_puts("UART echo test started.\n");
    uart_puts("Type any character:\n\n");
    while (1) {
        char c = uart_getc();
        if (c == '\r' || c == '\n')
            uart_puts("\n");
        else
            uart_putc(c);
    }
}
```

### 12.10 `Makefile`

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
ASFLAGS := -g -MMD -MP
C_SRCS := kernel/main.c lib/memory.c lib/string.c drivers/uart.c
ASM_SRCS := boot/start.S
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

## 13. 启动流程与编译运行

```text
_start → 检查 EL1 → 屏蔽异常 → 设置 SP_EL1
       → DATA 初始化 → BSS 清零 → BL kernel_main
                                     ↓
                               uart_init
                                     ↓
                               启动日志 / 自检
                                     ↓
                            成功？ ──否──→ return 非零 → boot_error
                               │是
                               ↓
                            uart_getc ←─────┐
                               ↓            │
                            uart_putc ──────┘
```

成功路径不会返回 `_start`，所以不会执行 `boot_success` 或设置 X22=1。失败才返回错误码。boot_result=0 本身不能证明成功（BSS 初始就是零），必须结合启动日志和进入回显循环的断点判断。Stack initialized 是启动路径的状态提示，并非独立的栈完整性测试。运行库自检是简化的冒烟测试，完整边界测试见 02-F。

```bash
make clean
make
make undefined
make elf
make symbols
make run
```

预期 `make undefined` 无输出（不计 make 自身打印的命令）。ELF 入口 0x40080000，AArch64，PT_LOAD 地址位于 RAM 内。QEMU 使用 generic loader 加载 ELF 并设置 CPU0 PC。`-serial stdio` 将虚拟串口接到主机终端，`-monitor none` 避免 stdio 冲突。

预期输出：

```text
================================
 ARM64 Edge Gateway Boot
================================

Stack initialized.
DATA initialized.
BSS initialized.
Runtime initialized.
UART initialized.

Hello ARM64!

UART echo test started.
Type any character:
```

依次输入 abc、123456、Hello World，观察回显。回车/换行由主循环统一输出 CRLF；若终端同时发送 CR 和 LF，可能出现两次换行。本实验不实现行编辑或退格处理。

```text
主机键盘 → QEMU 字符后端 → PL011 RX FIFO
                                     ↓
                              uart_getc()
                                     ↓
                              uart_putc()
                                     ↓
主机终端 ← QEMU 字符后端 ← PL011 TX 数据寄存器
```

默认 `-serial stdio -monitor none` 通常 Ctrl+C 退出。如果终端设置或 QEMU 选项导致不能退出，可在另一终端用 `pgrep -af qemu-system-aarch64` 确认对应进程后执行 `kill PID`。若使用 `-serial mon:stdio` 或 `-nographic` 复用终端，则 Ctrl+A 后按 X 退出。不要同时启动两个占用 1234 端口的调试实例。

### 13.1 本次实际静态检查

讲义中的十个文件已提取为独立工程，使用容器内 Clang `--target=aarch64-none-elf` 和 LLD 分别完成 O0、O2 的编译链接（使用 `-ffreestanding -fno-builtin -mgeneral-regs-only` 等参数）。两版 ELF 的 `readelf -h` 均显示 Machine=AArch64、Entry point=0x40080000；`nm -u` 均无未定义符号。

这只是替代工具链的静态构建验证。容器没有 GNU AArch64 交叉 GCC 或 QEMU System，因此没有实际执行讲义中的 GNU Makefile、串口回显、设备树导出或 GDB 调试。以下所有运行结果和寄存器值均为预期，需在 Ubuntu 主机实测。

## 14. GDB 实验一：验证 UART 初始化

终端一：

```bash
make debug
```

终端二：

```bash
gdb-multiarch build/O0/boot.elf
```

```gdb
set architecture aarch64
target remote localhost:1234
info registers pc sp
tbreak *uart_init
continue
set $uart = 0x09000000
x/1wx $uart+0x18
x/1wx $uart+0x24
x/1wx $uart+0x28
x/1wx $uart+0x2c
x/1wx $uart+0x30
```

记录初始化前的寄存器值，不假定复位时所有寄存器为零。`tbreak *uart_init` 在第一条机器指令暂停；若 `finish` 在函数序言处无法正确回溯，可使用 `disassemble kernel_main` 找到调用 uart_init 的 BL 下一条指令并设置临时断点。

```gdb
finish
x/1wx $uart+0x24
x/1wx $uart+0x28
x/1wx $uart+0x2c
x/1wx $uart+0x30
x/1wx $uart+0x38
x/1wx $uart+0x48
```

| 地址 | 寄存器 | 初始化前（实测填写） | 初始化后预期 |
|---|---|---|---|
| 0x09000024 | IBRD | — | 0x0000000d |
| 0x09000028 | FBRD | — | 0x00000001 |
| 0x0900002c | LCR_H | — | 0x00000070 |
| 0x09000030 | CR | — | 0x00000301 |
| 0x09000038 | IMSC | — | 0x00000000 |
| 0x09000048 | DMACR | — | 0x00000000 |

通过 QEMU Monitor 命令验证地址：

```gdb
monitor info mtree
monitor info qtree
monitor xp /1wx 0x09000018
```

`x` 通过 GDB 的目标内存访问机制读取；`monitor xp` 查看物理地址。当前 MMU 关闭，两者通常访问相同映射位置。`-monitor none` 禁用独立终端 Monitor，GDB 远程 monitor 命令通常仍可使用；若版本不支持，可另设 Monitor socket 或单独运行上一节的 Monitor 实验。

## 15. GDB 实验二：发送字符 A

```gdb
break *uart_putc if ($x0 & 0xff) == 0x41
continue
info registers x0 x1 x2 pc sp
p/c (unsigned char)$x0
set $fr = *(unsigned int *)0x09000018
p/x $fr
p/d ($fr >> 5) & 1
disassemble /r uart_putc
display/i $pc
```

预期 W0 低 8 位为 0x41（65 'A'），TXFF 通常为 0。O0 可能调用 MMIO 辅助函数，使用 `si` 进入；`ni` 跨过 BL。使用 `disassemble /r mmio_write32`（若该符号存在）定位实际 STR 指令，在执行前检查其地址寄存器与数据寄存器。预期有效地址 0x09000000，写入 0x41。执行 STR 后观察终端一。

```text
断点在 STR 前：目标地址=0x09000000，数据=0x41
        ↓ si
STR 执行 → QEMU 字符后端收到 A → 终端显示 A
```

不要将示例汇编中的寄存器名或地址硬套到实际编译结果。使用 `info registers` 检查真实操作数。若需要退出 display，可使用 `info display` 和 `undisplay 编号`。

## 16. GDB 实验三：接收字符 Z

```gdb
delete breakpoints
tbreak *uart_getc
continue
p boot_result
x/1wx 0x09000018
p/d ((*(unsigned int *)0x09000018) >> 4) & 1
disassemble /r uart_getc
```

没有输入时预期 RXFE=1，启动日志已输出，boot_result=0。定位读取 DR 的实际 LDR，或 O0 下传入 DR 地址的 mmio_read32 调用点。设置 `tbreak *实际地址`（将占位文字替换为反汇编中的十六进制地址），然后 continue。终端一输入 Z，CPU 应离开等待循环并在读取 DR 前暂停。

```text
输入前：RX FIFO 空 → RXFE=1
输入 Z：RX FIFO [0x5A] → RXFE=0
执行 LDR：CPU 得到 0x5A → FIFO 出队（若无其他字节则 RXFE=1）
返回：W0 低8位 = 0x5A
```

如果断在 BL 处，可 `ni` 跨过辅助函数；若断在 LDR 前，`si` 执行并查看实际目的寄存器。若当前仍在辅助函数内，先 `finish` 回 uart_getc，再 `finish` 回 kernel_main。若已经在 uart_getc 内，则只需一次 finish。

```gdb
p/c (unsigned char)$x0
continue
```

预期返回 90 'Z'，终端一显示回显 Z。

### 16.1 调试器访问副作用

**不要为了查看接收字符而直接执行 `x/1wx 0x09000000` 或 `monitor xp /1wx 0x09000000`。** 读取 DR 可能消耗 FIFO 数据，使驱动读不到原来的字符。

```text
RX FIFO [Z] ── GDB 先读 DR ──→ Z 被取走
           └── 驱动随后读 DR ─→ 可能已无有效数据
正确方法：在驱动执行 LDR 后检查 CPU 目的寄存器。
```

Read-to-clear、FIFO pop、W1C 都是设备寄存器的典型副作用。不要用大范围内存 dump 扫描未知 MMIO 寄存器。

## 17. 进阶实验：O0/O2 与非阻塞主循环

停止旧 QEMU 后：

```bash
make OPT=-O2
aarch64-linux-gnu-objdump -d --disassemble=uart_putc build/O0/boot.elf
aarch64-linux-gnu-objdump -d --disassemble=uart_putc build/O2/boot.elf
make OPT=-O2 run
```

对比是否存在栈帧、BL 辅助函数、LDR/STR、TBNZ 或其他等价分支。两版都应实现相同的回显。调试 O2 时应连接 `build/O2/boot.elf` 对应实例，不要混用 O0 符号。

非阻塞实验：在 kernel/main.c 的全局区增加 `volatile uint64_t loop_count;`，将主循环替换为：

```c
while (1) {
    loop_count++;
    int c = uart_try_getc();
    if (c >= 0) {
        if (c == '\r' || c == '\n')
            uart_puts("\n");
        else
            uart_putc((char)c);
    }
    // 后续可加入其他任务；本实验暂不统计 -2 错误。
}
```

重新编译运行 debug，进入主循环后在 GDB 终端按 Ctrl+C 暂停，执行 `p loop_count`；continue 后再次暂停，预期无输入时计数也在增加。注意发送接口仍是阻塞式，非阻塞接收不等于整个系统完全非阻塞。此实验也不意味着降低 CPU 占用。

## 18. 轮询、中断与 DMA

```text
轮询：CPU ──反复读状态──→ UART
中断：UART ──IRQ──→ GIC ──→ CPU → 中断处理程序 → 软件缓冲区
DMA： UART ←──数据搬运──→ DMA ←──→ RAM；CPU 配置并处理完成事件
```

| 对比 | 轮询 | 中断 | DMA |
|---|---|---|---|
| CPU 参与 | 持续检查 | 按事件处理 | 配置与完成处理 |
| 复杂度 | 低 | 中 | 高 |
| 优点 | 简单、适合早期启动 | 可减少无效等待 | 减少批量搬运开销 |
| 局限 | 忙等待、可能丢数据 | 中断开销、并发问题 | 硬件支持、缓存一致性等 |

后续第三章学习异常向量、GIC 和 IRQ；进一步使用软件环形缓冲区，将硬件接收与上层协议解析解耦。DMA 需要硬件和平台支持，本节 QEMU PL011 不用于验证 DMA。

## 19. QEMU 与真实硬件的差异

QEMU 8.2.2 的 PL011 模型将 UARTDR 写入交给主机字符后端，部分 TX FIFO、BUSY、UARTEN 与线路时序行为没有完整建模。不能用 QEMU 输出速度证明真实 115200 波特率，也不应为了制造 TXFF=1 而随意写状态寄存器。

| 项目 | QEMU virt | 真实开发板 |
|---|---|---|
| TX | 主机字符后端 | 物理引脚波形 |
| 波特率 | 不保证按线路速率限制 | 由参考时钟和分频决定 |
| TXFF/BUSY | 模拟有限 | 硬件状态 |
| 时钟/复位/引脚 | 虚拟平台提供 | 可能需要 Clock、Reset、Pinmux |
| 地址与控制器 | 当前 PL011 固定实验配置 | 以 SoC 手册、设备树为准 |

移植 RK3576/RK3588 时应先确认 UART IP 类型，不能直接套用 PL011 寄存器地址。真实硬件还应验证电平、时钟误差、超时、错误恢复及并发访问。

## 20. 与 xv6、Linux 驱动和工业网关的联系

```text
xv6 RISC-V (16550)          本节 ARM64 (PL011)
printf                     uart_puts（下一节 printf）
  ↓                           ↓
uartputc_sync              uart_putc
  ↓                           ↓
检查 LSR                   检查 UARTFR.TXFF
  ↓                           ↓
写 THR                     写 UARTDR
```

xv6 的具体接口名称以所用版本为准。两种 UART 寄存器不同，但均遵循“检查状态 → 访问数据寄存器”的模式。后续 Linux TTY 驱动负责串口硬件和缓冲区，上层 C++ 网关通常通过 `/dev/tty*`、termios、read/write、poll/epoll 访问，不直接操作物理寄存器。

```text
工业传感器 → UART/RS-485 → 驱动 → 软件缓冲区
           → Modbus RTU 帧解析 → 数据校验 → 异常监测
           → 缓存 / 网络上报
```

本节仅完成裸机 UART 基础收发，不代表已实现 Modbus、RS-485、Linux 驱动或工业网关完整功能。

## 21. GDB 与构建命令速查

| 命令 | 用途 |
|---|---|
| make run / make debug | 正常运行 / 启动 GDB Server |
| make OPT=-O2 | 构建优化版 |
| make undefined | 检查未定义符号 |
| make elf / make symbols | ELF 与符号检查 |
| dtc -I dtb -O dts | 反编译设备树 |
| target remote localhost:1234 | 连接 QEMU |
| tbreak *uart_init | 函数入口临时断点 |
| break *uart_putc if ($x0 & 0xff)==0x41 | 仅发送 A 时暂停 |
| finish | 运行到当前函数返回 |
| si / ni | 单步机器指令 / 跨过调用 |
| info registers x0 x1 x2 pc sp | 检查参数、地址、PC、SP |
| disassemble /r uart_putc | 反汇编及机器码 |
| display/i $pc | 自动显示当前指令 |
| set $uart = 0x09000000 | 保存调试便利变量 |
| x/1wx $uart+0x18 | 读取 UARTFR |
| p/x $fr | 十六进制显示状态 |
| p/d ($fr >> 5) & 1 | 提取 TXFF |
| p/d ($fr >> 4) & 1 | 提取 RXFE |
| p/c (unsigned char)$x0 | 查看字符参数/返回值 |
| monitor info mtree | 物理地址映射 |
| monitor info qtree | 设备树形结构 |
| monitor xp /1wx 地址 | 物理地址读取（注意副作用） |
| delete breakpoints | 清理断点 |
| info display / undisplay 编号 | 管理自动显示 |
| Ctrl+C（GDB 终端） | 暂停正在运行的目标 |

## 22. 常见问题与排查

| 现象 | 可能原因 / 处理 |
|---|---|
| 无输出 | 检查 -serial stdio、是否处于 -S 暂停状态、入口与初始化路径 |
| stdio 冲突 | UART 和 Monitor 同时占用，使用 -monitor none |
| uart_putc 卡住 | 检查 FR.TXFF、基地址、时钟及设备配置 |
| uart_getc 不返回 | 没有有效数据，检查输入后端、RXFE 与错误位 |
| 真实板卡乱码 | 波特率、时钟、数据位、校验或电平不匹配 |
| 换行异常 | 检查 CR/LF 与终端转换 |
| 字符消失 | 检查是否被 GDB 读取 DR 消耗、FIFO 溢出 |
| O0 正常 O2 异常 | 检查 volatile、未定义行为、反汇编、运行库实现 |
| 未进入 boot_success | 正常回显路径不返回 kernel_main |
| undefined reference | 确认 drivers/uart.c 已加入 C_SRCS |
| UARTCR 值不符 | 检查断点是否在初始化结束后、MMIO 地址 |
| GDB 断点错位 | 检查 ELF 与运行实例优化等级一致 |
| GDB 无法连接 | 检查端口 1234、QEMU 是否已启动、旧实例冲突 |

## 23. 实验验收清单（待实测）

- [ ] 理解 UART 异步通信及 8N1 波形。
- [ ] 理解 FIFO、移位寄存器与 TXFF/TXFE/RXFE/BUSY。
- [ ] 独立计算 IBRD=13、FBRD=1。
- [ ] 创建 07_uart_driver，完成十个文件。
- [ ] 通过设备树验证基地址和时钟。
- [ ] 完成 MMIO 访问、UART 初始化和六个驱动接口。
- [ ] GNU 工具链编译成功，make undefined 无未定义符号。
- [ ] 启动日志与 Hello ARM64 正常输出。
- [ ] 输入 abc、123456、Hello World 均正常回显。
- [ ] GDB 检查初始化后 IBRD/FBRD/LCR_H/CR。
- [ ] GDB 观察发送 A 的 STR 和接收 Z 的 LDR。
- [ ] O0/O2 均能运行并对比反汇编。
- [ ] 非阻塞实验中无输入时 loop_count 仍增加。
- [ ] 理解 QEMU 模拟限制与真实硬件差异。

实际实验记录：QEMU 版本 ____；GNU GCC 版本 ____；启动日志 ____；UART 寄存器 ____；回显 ____；O2 ____。本节未收到实际运行日志，故不预先勾选。

## 24. 本节总结与下一节

核心流程：读取硬件状态 → 判断操作条件 → 访问数据寄存器。UART 初始化关键值为 IBRD=13、FBRD=1、LCR_H=0x70、CR=0x301。发送等待 TXFF=0，接收等待 RXFE=0。volatile 保证必要的编译器访问语义，不能替代内存屏障或并发保护。

第二章理论教学已进行至 02-G（7/10），后续 02-H 裸机 printf 与基础运行库、02-I QEMU System Mode 与 GDB 调试、02-J 综合实验。下一节将基于 uart_putc 自主实现可变参数、整数格式化和 printf 解析器。

参考资料：

- ARM PrimeCell UART (PL011) Technical Reference Manual：https://developer.arm.com/documentation/ddi0183/latest/
- QEMU 8.2 virt 平台：https://www.qemu.org/docs/master/system/arm/virt.html （在线文档可能随版本更新）
- QEMU 8.2.2 virt 源码：https://github.com/qemu/qemu/blob/v8.2.2/hw/arm/virt.c
- QEMU 8.2.2 PL011 源码：https://github.com/qemu/qemu/blob/v8.2.2/hw/char/pl011.c
- Devicetree Specification：https://devicetree-specification.readthedocs.io/

## 25. 思考题与面试题

1. UART 为什么属于异步通信？
2. UART 最基本的物理连接需要哪些信号？
3. 115200 8N1 分别代表什么？
4. UART 空闲时为什么通常为高电平？
5. 发送一个字节为什么需要超过 8 个线路位？
6. 115200 8N1 理论有效传输速度是多少？
7. UART 为什么需要 FIFO？
8. FIFO 与移位寄存器有什么区别？
9. MMIO 是什么？
10. 为什么可以使用 LDR/STR 访问 UART 寄存器？
11. 为什么 MMIO 指针需要 volatile？
12. volatile 能否代替内存屏障？
13. UARTDR 和 UARTFR 有何区别？
14. TXFF、TXFE、BUSY 有何区别？
15. RXFE=1 时能否直接读取有效字符？
16. 如何计算 PL011 波特率分频？
17. 24 MHz / 115200 时 IBRD、FBRD 分别是多少？
18. LCR_H=0x70 表示什么？
19. CR=0x301 表示什么？
20. 为什么修改波特率需要考虑 UART 当前状态？
21. uart_getc 为什么属于阻塞接口？
22. uart_try_getc 为什么返回 int？
23. 轮询与中断有何区别？
24. DMA 与 CPU 搬运有何区别？
25. 读取 UARTDR 为什么有副作用？
26. GDB 为什么不能随意读取所有设备寄存器？
27. CR 与 LF 有何区别？
28. 为什么 CRLF 转换放在文本输出层？
29. 为什么 QEMU 输出正常不代表真实硬件正确？
30. 如何改进 UART 驱动以支持工业网关？
31. 为什么正常运行不进入 boot_success？
32. O0 与 O2 下 MMIO 访问的区别是什么？
33. `uart_try_getc` 是否一定降低 CPU 占用？
34. 如何在 GDB 中不消耗 FIFO 地观察收到的字符？

## 26. 参考答案

1. 无共享独立时钟线，双方约定参数并利用起始位同步采样。
2. TX、RX、GND，并保证电平兼容；真实接口可能需要收发器。
3. 115200 波特、8 数据位、无校验、1 停止位。
4. 普通非反相 UART 协议规定空闲为高，起始位为低。
5. 还包含起始位、停止位及可选校验位。
6. 115200/10=11520 Byte/s，不计帧间空闲等开销。
7. 缓解 CPU 与线路速度差异，暂存等待收发的数据。
8. FIFO 保存待处理字节；移位寄存器完成串并转换。
9. 将设备寄存器映射到 CPU 地址空间。
10. CPU 访存经过地址译码，目标为对应设备而非 RAM。
11. 硬件状态可独立变化，volatile 使编译器保留必要访问。
12. 不能，还需要正确内存属性及设备所需屏障。
13. DR 收发数据；FR 提供硬件状态。
14. TXFF 表示发送 FIFO 满，TXFE 表示发送 FIFO 空，BUSY 表示发送仍忙。
15. 不应读取有效字符，RXFE=1 表示 FIFO 空。
16. BRD=UARTCLK/(16×baud)，整数部分为 IBRD，小数部分乘64后舍入为 FBRD，处理进位及合法范围。
17. 13、1。
18. 8N1，启用 FIFO。
19. UARTEN、TXE、RXE 置位，开启 UART 收发。
20. 防止破坏在途数据，需遵循设备规定的重配置流程。
21. 无有效数据时持续等待，不返回。
22. 同时表示 0～255 有效字节及负数状态码。
23. 轮询主动读取状态；中断由外设通知 CPU。
24. DMA 由硬件搬运数据，减少 CPU 逐字节参与。
25. 读取 DR 可能弹出 RX FIFO 数据。
26. 某些寄存器读取清除或出队，调试访问也可能改变状态。
27. CR 回行首，LF 换行，具体显示受终端模式影响。
28. 保持原始字节接口透明，避免破坏二进制协议。
29. QEMU 简化线路时序、TX FIFO、控制位及电气行为。
30. 加入超时、IRQ、软件环形缓冲区、错误统计、并发保护与协议解析。
31. kernel_main 成功后进入无限回显循环，只有错误路径返回非零。
32. O0 可能调用辅助函数并使用栈，O2 常内联；volatile 访问仍需保留。
33. 不一定，持续非阻塞轮询仍可能占满 CPU，需要事件或休眠机制。
34. 在驱动读取 DR 的 LDR 后暂停，查看 CPU 目的寄存器或函数返回值，不直接读取 DR。
