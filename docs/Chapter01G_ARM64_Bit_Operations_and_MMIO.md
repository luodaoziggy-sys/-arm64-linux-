# Chapter 01-G：ARM64 位运算与硬件寄存器操作

> 项目：基于 ARM64 嵌入式 Linux 的工业边缘数据采集与异常监测网关
>
> 环境：Ubuntu 24.04、AArch64 GCC、QEMU User Mode、GDB Multiarch。前置知识：01-C/D 函数调用与调试、01-E NZCV、01-F 内存寻址。
>
> 本节使用 RAM 模拟普通 RW 寄存器；所有实验输出、汇编和地址示意均为教学预期，非本机实测记录。真正的 PL011 MMIO 实验将在 Chapter 02 使用 QEMU System Mode 完成。

## 目录

1. CPU 与外设寄存器
2. 基础逻辑指令与 NZCV
3. 移位指令
4. 位掩码与单个位操作
5. 多位位域操作
6. ARM64 位域指令
7. Read-Modify-Write 完整图解
8. MMIO 地址映射
9. PL011 UART 轮询发送
10. volatile
11. 寄存器访问类型与 W1C
12. 并发、原子性与内存屏障
13. 完整实验工程
14. 反汇编与优化对比
15. GDB 单步调试与命令速查
16. 工程应用、常见错误与总结
17. 验收清单
18. 思考题
19. 参考答案

---

## 1. CPU 与外设寄存器

CPU 通用寄存器 X0–X30（以及低 32 位 W0–W30）用于运算、参数传递、地址保存。CPU 系统寄存器如 NZCV、SCTLR_EL1 则用于描述或控制处理器状态，通常用 MRS/MSR 访问，并受权限限制。外设寄存器是 UART、GPIO、定时器内部的硬件接口，常通过 MMIO 访问。

### 图 1：硬件访问体系

```text
                 CPU
     +---------------------------+
     | X0..X30 / ALU / PSTATE    |
     | Load / Store 单元         |
     +-------------+-------------+
                   | 地址 + 数据 + 读写请求
             [ MMU（若开启） ]
                   |
     ==============+================== 系统互连
          |          |          |          |
        RAM         UART       GPIO       Timer
     普通变量       DR/FR      DATA/DIR   COUNT/CTRL
```

| 属性 | 通用寄存器 | 系统寄存器 | MMIO 寄存器 |
|---|---|---|---|
| 位置 | CPU 内部 | CPU 内部 | 外设内部 |
| 访问 | MOV/ADD 等 | MRS/MSR 等 | LDR/STR 或 OS I/O 接口 |
| 用途 | 运算 | 处理器状态及控制 | 设备控制及状态 |
| 副作用 | 普通运算 | 可能改变处理器行为 | 取决于设备手册 |

### 图 2：教学用 CTRL 寄存器

以下用低 8 位展示一个假想的 32 位普通 RW 控制寄存器，不是真实 PL011 布局。

```text
bit       7       6       5       4       3       2       1       0
       +-------+-------+-------+-------+-------+-------+-------+-------+
字段   | RSV   | RSV   |    MODE       |  TX   |  RX   |  IRQ  |  EN   |
       +-------+-------+-------+-------+-------+-------+-------+-------+
0x0D   |   0   |   0   |   0   |   0   |   1   |   1   |   0   |   1   |
       +-------+-------+-------+-------+-------+-------+-------+-------+
```

EN=设备使能，IRQ=中断使能，RX/TX=接收/发送使能，MODE=两位工作模式。若只开启 IRQ，应得到 0x0F，而不是直接覆盖为 0x02。保留位实际如何写入取决于手册，不能一概认为必须保留或必须写零。

## 2. 基础逻辑指令与 NZCV

### 2.1 指令与 C 语言对照

| 指令 | 示例 | 等价操作 |
|---|---|---|
| AND | `and w0,w1,w2` | `w0 = w1 & w2` |
| ORR | `orr w0,w1,w2` | `w0 = w1 \| w2` |
| EOR | `eor w0,w1,w2` | `w0 = w1 ^ w2` |
| MVN | `mvn w0,w1` | `w0 = ~w1` |
| BIC | `bic w0,w1,w2` | `w0 = w1 & ~w2` |

W 操作宽度为 32 位，X 操作为 64 位。写 W 寄存器会清除对应 X 寄存器高 32 位。MVN 是 `orn w0,wzr,w1` 的别名。BIC 常使用寄存器操作数；常量清零可以使用 AND 立即数形式。A64 逻辑立即数并非任意常量都能直接编码，复杂掩码可能需要先装载到寄存器。

### 图 3：逐位运算（低 8 位）

```text
 A = 10101100 (0xAC)       A = 10101100
 B = 00001111 (0x0F)       B = 00001111
     -------- AND             -------- ORR
     00001100 (0x0C)           10101111 (0xAF)

 A = 10101100              A = 10101100
 B = 00001111             ~B = 11110000
     -------- EOR             -------- BIC
     10100011 (0xA3)           10100000 (0xA0)

~A = 01010011（仅展示低 8 位；32 位 MVN 结果为 0xFFFFFF53）
```

| A | B | AND | OR | XOR | A & ~B |
|---|---|---|---|---|---|
| 0 | 0 | 0 | 0 | 0 | 0 |
| 0 | 1 | 0 | 1 | 1 | 0 |
| 1 | 0 | 0 | 1 | 1 | 1 |
| 1 | 1 | 1 | 1 | 0 | 0 |

### 2.2 ANDS、TST 与 TBZ/TBNZ

普通 AND、ORR、EOR、BIC、MVN 不修改 NZCV。ANDS 保存逻辑与结果，并令 N=结果最高位、Z=结果是否为零、C=V=0。TST 是 ANDS 写入零寄存器的别名：

```asm
tst w0, #8             // ands wzr, w0, #8
b.eq .Lnot_ready       // Z=1 时跳转
```

```text
W0 = 0x05  AND 0x08 = 0  -> Z=1 -> B.EQ 跳转
W0 = 0x0D  AND 0x08 = 8  -> Z=0 -> 顺序执行
```

也可以使用 `tbz w0,#3,.Lnot_ready`，它直接检查 bit 3，不改变 NZCV；TBNZ 在目标位为 1 时跳转。多个位的任意置位判断可使用 TST，单个位判断可使用 TBZ/TBNZ。

## 3. 移位指令

| 指令 | 含义 | 移入位 |
|---|---|---|
| LSL | 逻辑左移 | 低位补零 |
| LSR | 逻辑右移 | 高位补零 |
| ASR | 算术右移 | 高位复制符号位 |
| ROR | 循环右移 | 低位移出的位回到高位 |

### 图 4：左移与掩码生成

```text
bit       7 6 5 4 3 2 1 0
原始      0 0 0 0 1 1 0 1     13
LSL #2    0 0 1 1 0 1 0 0     52
                        ^ ^  低位补零

1U << 3   0 0 0 0 1 0 0 0     0x08
                  ^ bit 3
```

### 图 5：逻辑右移与算术右移

```text
8 位教学模型：
原始      1 1 1 1 0 0 0 0    unsigned 240 / signed -16
LSR #2    0 0 1 1 1 1 0 0    60
          ^ ^ 高位补零
ASR #2    1 1 1 1 1 1 0 0    -4
          ^ ^ 复制原符号位
```

真实 W 寄存器示例：`0xFFFFFFF0` 执行 LSR #2 得 0x3FFFFFFC；执行 ASR #2 得 0xFFFFFFFC。ASR 对负数向负无穷方向取整，例如 -7 算术右移一位为 -4，而 C 的 -7/2 为 -3。

### 图 6：循环右移

```text
原始  101100 | 01
             +-----> 回到高位
ROR2  01 | 101100 = 01101100 (8 位模型)
```

```asm
lsl w0,w1,#2
lsr w0,w1,#2
asr w0,w1,#2
ror w0,w1,#2
```

C 位操作建议使用无符号类型。32 位值的移位数量必须在 0..31；64 位掩码使用 `UINT64_C(1)`。C 的非法移位不能依靠硬件行为补救；负有符号数右移的可移植性取决于语言版本及实现。

## 4. 位掩码与单个位操作

```c
#include <stdint.h>
#define BIT(n) (UINT32_C(1) << (n))  // n 必须小于 32
```

### 图 7：置位、清零、翻转与检测

```text
bit           7 6 5 4 3 2 1 0
置位前        0 0 0 0 0 1 0 1  = 0x05
mask          0 0 0 0 1 0 0 0  = 0x08
OR            0 0 0 0 1 1 0 1  = 0x0D
                      ^
清零前        0 0 0 0 1 1 0 1  = 0x0D
~mask(低8位)  1 1 1 1 0 1 1 1  = 0xF7
AND           0 0 0 0 0 1 0 1  = 0x05
                      ^
翻转前        0 0 0 0 0 1 0 1  = 0x05
mask          0 0 0 0 1 0 0 0  = 0x08
XOR           0 0 0 0 1 1 0 1  = 0x0D
                      ^
检测值        0 0 0 0 1 1 0 1  = 0x0D
mask          0 0 0 0 1 0 0 0  = 0x08
AND           0 0 0 0 1 0 0 0  = 0x08 (非零)
检测不修改原始值。
```

| 操作 | C 表达式 | 典型指令 |
|---|---|---|
| 置位 | `reg \|= mask` | ORR |
| 清零 | `reg &= ~mask` | BIC/AND |
| 翻转 | `reg ^= mask` | EOR |
| 判断任意目标位为 1 | `(reg & mask) != 0` | TST/CSET |
| 判断全部目标位为 1 | `(reg & mask) == mask` | AND/CMP |
| 提取单个位 | `(reg >> n) & 1U` | UBFX 等 |

注意 `reg & mask == mask` 缺少括号时会因为 C 运算符优先级而产生错误。

## 5. 多位位域操作

MODE 位于 bit 5:4，宽度 2，最低位编号 4。未移位掩码为 3，移位后掩码为 0x30。

```c
#define MODE_SHIFT 4U
#define MODE_MASK  (3U << MODE_SHIFT)
uint32_t mode = (reg & MODE_MASK) >> MODE_SHIFT;
reg = (reg & ~MODE_MASK) | ((mode << MODE_SHIFT) & MODE_MASK);
```

### 图 8：提取 MODE（reg=0xAD）

```text
bit       7 6 5 4 3 2 1 0
原始      1 0[1 0]1 1 0 1  = 0xAD
右移4位   0 0 0 0 1 0 1 0  = 0x0A
AND 3     0 0 0 0 0 0 1 1
结果      0 0 0 0 0 0 1 0  = 2
```

### 图 9：将 MODE 从 2 改为 1

```text
原始      1 0[1 0]1 1 0 1  = 0xAD
清除掩码  1 1[0 0]1 1 1 1  = ~0x30 的低8位
AND       1 0[0 0]1 1 0 1  = 0x8D
新字段    0 0[0 1]0 0 0 0  = 0x10
OR        1 0[0 1]1 1 0 1  = 0x9D
             ^^^ 仅替换目标字段
```

如果直接 OR 0x10，原 bit5 不会清除，MODE 将变成 3。对真实 MMIO，不要用两条独立的 `*reg &= ...; *reg |= ...;` 来实现上述两步；应该在局部变量中完成计算后一次写回（且需满足寄存器规范及同步要求）。

一般宽度 w 的低位掩码为 `(1U << w)-1U`，要求 1<=w<32；w=32 使用 UINT32_MAX。还要保证 shift+w<=32。掩码会截断超范围输入，真实设备配置通常应先验证值是否合法。

## 6. ARM64 位域指令

| 指令 | 格式 | 作用 |
|---|---|---|
| UBFX | `ubfx w0,w1,#4,#2` | 提取 bit5:4，零扩展 |
| SBFX | `sbfx w0,w1,#4,#2` | 提取 bit5:4，符号扩展 |
| BFI | `bfi w0,w1,#4,#2` | W1 低2位替换 W0 bit5:4 |
| BFXIL | `bfxil w0,w1,#4,#2` | W1 bit5:4 替换 W0 低2位 |

它们分别是 UBFM、SBFM、BFM 等指令的别名。

### 图 10：UBFX / SBFX

```text
W1 = 0x000000AD           ... 10101101
                               [10]   bit5:4
                                 |
                  +--------------+--------------+
                  |                             |
              UBFX 零扩展                   SBFX 符号扩展
         W0 = 0x00000002              W0 = 0xFFFFFFFE
                  2                          -2 (int32)
```

### 图 11：BFI / BFXIL

```text
BFI: W0=0xAD, W1=0x01
源 W1: 000000[01] ----+
                     v
旧 W0: 10[10]1101 -> 10[01]1101 = 0x9D

BFXIL: W0=0xA0, W1=0xAD
源 W1: 10[10]1101 ----+
                     v
旧 W0: 101000[00] -> 101000[10] = 0xA2
```

注意 BFI 读取原目标寄存器的内容并保留其余位；UBFX 则清零其余位。上述指令不修改 NZCV。

## 7. Read-Modify-Write 完整图解

`*reg |= mask` 是 C 的复合赋值，但通常不是单条原子机器指令。假设 X0 保存地址 A，W1 保存掩码 8，内存原值为 5。

```asm
ldr w2,[x0]       // Read
orr w2,w2,w1      // Modify
str w2,[x0]       // Write
ret
```

### 图 12：执行前及每条指令执行后的 CPU/内存状态

```text
阶段0：尚未执行 LDR
CPU                       内存（地址 A）
X0 = A                    +-----------+
W1 = 0x08                 | 0x00000005|
W2 = 旧值                 +-----------+

阶段1：LDR W2,[X0]
CPU                       内存（地址 A）
W2 = 0x05  <------------- | 0x00000005|
          READ

阶段2：ORR W2,W2,W1
W2 = 00000101             内存（地址 A）
   | 00001000             | 0x00000005|  未改变！
   = 00001101
W2 = 0x0D

阶段3：STR W2,[X0]
CPU                       内存（地址 A）
W2 = 0x0D  -------------> | 0x0000000D|
          WRITE

阶段4：RET 返回调用者；此函数无需建立栈帧。
```

| 执行完毕 | W2 | 内存 A | X0 | W1 |
|---|---|---|---|---|
| 尚未执行 | 未指定 | 5 | A | 8 |
| LDR | 5 | 5 | A | 8 |
| ORR | 13 | 5 | A | 8 |
| STR | 13 | 13 | A | 8 |

上述四条指令是教学用典型优化实现，不代表编译器必须选择 W2。对 MMIO 来说，STR 发起设备写访问；设备实际完成动作的时刻还取决于总线、内存属性和设备协议。

### 图 13：RMW 流程

```mermaid
flowchart TD
    A[设备或 RAM 中的旧值] -->|LDR| B[CPU 通用寄存器]
    B --> C[ORR / BIC / EOR / BFI]
    C -->|STR| D[写回新值]
```

## 8. MMIO 地址映射

### 图 14：从访存指令到设备

```text
LDR/STR -> 有效虚拟地址 -> MMU（若开启） -> 物理地址
                                               |
                                        互连地址译码
                                         /        \
                                      RAM         UART
                                    保存数据       控制/状态
```

| 比较项 | 普通 RAM | MMIO |
|---|---|---|
| 读取 | 获取数据 | 可能读取并清除状态或弹出 FIFO |
| 写入 | 保存数据 | 可能启动传输或确认中断 |
| 属性 | 通常 Normal、可缓存 | 通常 Device |
| 地址 | 进程虚拟地址映射 | 设备物理地址经正确映射访问 |
| 宽度 | 依语言对象与平台 | 必须满足设备规定 |

MMIO 不等于普通 RAM，不能仅凭地址和数据宽度决定访问方式。当前 `qemu-aarch64` 是用户态模拟，不提供 virt 板的外设物理地址空间。后面使用 `qemu-system-aarch64 -machine virt` 才能建立虚拟硬件平台。

## 9. PL011 UART 轮询发送

以常见 QEMU virt 的 PL011 基址 0x09000000 为例，实际地址应从生成的设备树确认。

### 图 15：寄存器地址布局（地址间隙省略）

```text
高地址
0x09000044  +------------------+ ICR   中断清除
0x09000038  | IMSC             | 中断屏蔽控制
0x09000030  | CR               | 控制
0x0900002C  | LCRH             | 线路控制
0x09000028  | FBRD             | 小数波特率分频
0x09000024  | IBRD             | 整数波特率分频
0x09000018  | FR               | 标志寄存器
0x09000000  +------------------+ DR    数据寄存器
低地址
```

| FR bit | 名称 | 意义 |
|---|---|---|
| 7 | TXFE | 发送 FIFO 空 |
| 6 | RXFF | 接收 FIFO 满 |
| 5 | TXFF | 发送 FIFO 满 |
| 4 | RXFE | 接收 FIFO 空 |
| 3 | BUSY | UART 忙 |
| 2..0 | DCD/DSR/CTS | 调制解调器状态 |

```text
FR bit  7     6     5     4     3     2    1    0
       TXFE  RXFF [TXFF] RXFE  BUSY  DCD  DSR  CTS
                   |
          mask = 1U << 5 = 0x20
```

### 裸机教学示例（本节不直接运行）

```c
#include <stdint.h>
#define UART_BASE 0x09000000UL
#define UART_DR 0x00
#define UART_FR 0x18
#define UART_FR_TXFF (1U << 5)

void uart_putc(char c)
{
    volatile uint32_t * const fr =
        (volatile uint32_t *)(UART_BASE + UART_FR);
    volatile uint32_t * const dr =
        (volatile uint32_t *)(UART_BASE + UART_DR);
    while ((*fr & UART_FR_TXFF) != 0) {
        // wait
    }
    *dr = (uint32_t)(unsigned char)c;
}
```

```asm
uart_putc:
    mov x1,#0x09000000
.Lwait:
    ldr w2,[x1,#0x18]
    tbnz w2,#5,.Lwait
    and w0,w0,#0xff
    str w0,[x1]
    ret
```

### 图 16：发送流程

```mermaid
flowchart TD
    A[uart_putc] --> B[读取 UART_FR]
    B --> C{TXFF 是否为 1}
    C -->|是| B
    C -->|否| D[写字符到 UART_DR]
    D --> E[设备发送]
```

前提是设备初始化、地址映射及内存属性正确。真实工程需要考虑超时与设备访问顺序；TXFF=0 仅代表允许继续写入，不代表字符已经发送完成。

## 10. volatile

```c
void wait_plain(const uint32_t *status)
{
    while ((*status & 8U) == 0) {}
}
void wait_volatile(const volatile uint32_t *status)
{
    while ((*status & 8U) == 0) {}
}
```

### 图 17：可能的优化结果

```text
普通指针                       volatile 指针
ldr w1,[x0]                   .Lloop:
.Lloop:                         ldr w1,[x0] <----+
  tbz w1,#3,.Lloop <---+         tbz w1,#3,.Lloop |
        |             |              |          |
        +-------------+              +----------+
只读取一次（可能）              每轮重新读取
```

此图只说明一种可能的编译结果；无副作用循环也可能被其他方式优化。普通 C 变量被其他线程无同步地修改会产生数据竞争，不能用 volatile 替代原子或锁。

| 声明 | 含义 |
|---|---|
| `volatile uint32_t *p` | 指向 volatile 对象 |
| `uint32_t * volatile p` | 指针自身是 volatile |
| `volatile uint32_t * const p` | 固定指针，指向 volatile 对象 |
| `const volatile uint32_t *p` | 通过 p 只读，但每次访问须保留 |

volatile 约束编译器保留相应访问，不保证原子性、线程安全、硬件内存顺序，也不会自动改变 Cache 属性。Linux 内核 MMIO 使用 I/O accessor，而不是自行用 volatile 代替。

## 11. 寄存器访问类型与 W1C

| 类型 | 说明 |
|---|---|
| RO | 只读 |
| RW | 普通读写 |
| WO | 只写 |
| W1C | 写 1 清零，写 0 不改变相应位 |
| W1S | 写 1 置位，写 0 不改变相应位 |
| RC | 读取可能清除状态 |
| Reserved | 依设备手册处理 |

### 图 18：W1C 正确与错误操作对照

假设整个低 8 位是 W1C，且期间硬件不改变状态，目标是清除 bit2。

```text
原始状态       00001101 (0x0D)
正确写入       00000100 (0x04)  写1清除 bit2
硬件新状态     00001001 (0x09)

错误 RMW：*reg &= ~(1U << 2)
软件读出       00001101
软件计算       00001001
实际写入       00001001
硬件新状态     00000100 (0x04)  反而保留 bit2！
```

正确操作：`*int_status = 1U << 2;`（前提是该字段及其他位允许这种写法）。W1C 的硬件动作可用 `new_state = old_state & ~written_value` 模拟，但真实写寄存器时不要写这个表达式。

对于提供独立 SET/CLEAR 寄存器的设备，可以直接向相应地址写掩码，从而避免普通 DATA 寄存器的软件 RMW。不能假定所有外设都有该接口。混合 RW/W1C 寄存器尤其需要仔细遵循手册。

## 12. 并发、原子性与内存屏障

### 图 19：两个 CPU 的更新丢失

```text
时间       CPU0               共享 REG             CPU1
 t0                             0x00
 t1        READ 0x00
 t2                                                READ 0x00
 t3        ORR #1 -> 0x01
 t4                                                ORR #2 -> 0x02
 t5        WRITE 0x01           0x01
 t6                             0x02               WRITE 0x02
最终 0x02，正确期望 0x03；CPU0 的置位被覆盖。
```

```mermaid
sequenceDiagram
    participant A as CPU0
    participant R as REG
    participant B as CPU1
    A->>R: 读取 0
    B->>R: 读取 0
    A->>A: OR 1
    B->>B: OR 2
    A->>R: 写 1
    B->>R: 写 2
    Note over R: 更新丢失
```

可以使用锁保护整个 RMW，针对本地中断并发还需相应中断保护；仅关闭本地中断不能阻止其他 CPU。设备提供 SET/CLEAR 接口时优先考虑其规定用法。对普通共享内存，C11 `_Atomic` 与 `atomic_fetch_or` 是更合适的方式。

### 独占访问教学示例（普通共享 RAM）

```asm
.Lretry:
    ldxr w1,[x0]
    orr w1,w1,#8
    stxr w2,w1,[x0]
    cbnz w2,.Lretry
    ret
```

STXR 状态为 0 表示成功，非零需要重试。LDXR/STXR 示例仅说明原子读改写机制，不构成完整的 acquire/release 同步；LDAXR/STLXR 可用于相应的排序语义。不能直接把独占访问套用到任意 MMIO 地址。

### 内存屏障

| 指令 | 作用 |
|---|---|
| DMB | 保证指定范围内相关内存访问的排序 |
| DSB | 除排序外，等待指定范围内相关操作达到规定完成条件 |
| ISB | 同步后续指令执行与处理器上下文变化 |

```text
DMB: 访问 A ---- [排序约束] ---- 访问 B
DSB: 操作 A ---- [等待规定完成] -- 后续指令
ISB: 上下文修改 - [指令同步] ---- 后续指令使用新上下文
```

`dmb sy`、`dsb sy`、`isb` 是示例，不是所有 MMIO 操作都需要这些屏障。屏障不提供互斥，也不保证设备内部异步动作已经结束。具体 scope、内存属性及访问器在 Chapter 03/09 深入学习。

## 13. 完整实验工程

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/01_arm64/bit_operation
cd labs/01_arm64/bit_operation
```

```text
bit_operation/
├── main.c
├── bitops.c
├── bitops.h
└── Makefile
```

### 13.1 bitops.h

```c
#ifndef BITOPS_H
#define BITOPS_H
#include <stdint.h>
#define BIT(n)          (UINT32_C(1) << (n))
#define CTRL_EN         BIT(0)
#define CTRL_IRQ_EN     BIT(1)
#define CTRL_RX_EN      BIT(2)
#define CTRL_TX_EN      BIT(3)
#define CTRL_MODE_SHIFT 4U
#define CTRL_MODE_MASK  (0x03U << CTRL_MODE_SHIFT)
void set_bits(volatile uint32_t *reg, uint32_t mask);
void clear_bits(volatile uint32_t *reg, uint32_t mask);
void toggle_bits(volatile uint32_t *reg, uint32_t mask);
int test_bits(volatile const uint32_t *reg, uint32_t mask);
uint32_t extract_mode(uint32_t reg);
uint32_t insert_mode(uint32_t reg, uint32_t mode);
void set_mode(volatile uint32_t *reg, uint32_t mode);
#endif
```

### 13.2 bitops.c

```c
#include "bitops.h"

void set_bits(volatile uint32_t *reg, uint32_t mask)
{
    *reg |= mask;
}
void clear_bits(volatile uint32_t *reg, uint32_t mask)
{
    *reg &= ~mask;
}
void toggle_bits(volatile uint32_t *reg, uint32_t mask)
{
    *reg ^= mask;
}
int test_bits(volatile const uint32_t *reg, uint32_t mask)
{
    return (*reg & mask) != 0;
}
uint32_t extract_mode(uint32_t reg)
{
    return (reg >> CTRL_MODE_SHIFT) & 0x03U;
}
uint32_t insert_mode(uint32_t reg, uint32_t mode)
{
    return (reg & ~CTRL_MODE_MASK)
         | ((mode << CTRL_MODE_SHIFT) & CTRL_MODE_MASK);
}
void set_mode(volatile uint32_t *reg, uint32_t mode)
{
    uint32_t value = *reg;             // READ
    value = insert_mode(value, mode);  // MODIFY
    *reg = value;                      // WRITE
}
```

### 13.3 main.c

```c
#include <stdio.h>
#include <inttypes.h>
#include "bitops.h"

volatile uint32_t ctrl = 0;

static void print_register(const char *name, uint32_t value)
{
    printf("%-15s = 0x%08" PRIX32 "  ", name, value);
    for (int i = 7; i >= 0; i--) {
        printf("%u", (unsigned)((value >> i) & 1U));
    }
    printf("\n");
}

int main(void)
{
    print_register("Initial", ctrl);
    set_bits(&ctrl, CTRL_EN);
    print_register("Enable", ctrl);
    set_bits(&ctrl, CTRL_TX_EN | CTRL_RX_EN);
    print_register("Enable TX/RX", ctrl);
    set_bits(&ctrl, CTRL_IRQ_EN);
    print_register("Enable IRQ", ctrl);
    clear_bits(&ctrl, CTRL_RX_EN);
    print_register("Disable RX", ctrl);
    toggle_bits(&ctrl, CTRL_TX_EN);
    print_register("Toggle TX", ctrl);
    set_mode(&ctrl, 2U);
    print_register("Set MODE=2", ctrl);
    printf("MODE = %" PRIu32 "\n", extract_mode(ctrl));
    printf("IRQ = %d\n", test_bits(&ctrl, CTRL_IRQ_EN));
    printf("TX  = %d\n", test_bits(&ctrl, CTRL_TX_EN));
    return 0;
}
```

### 13.4 Makefile

命令行前使用 Tab。

```makefile
CC := aarch64-linux-gnu-gcc
CFLAGS := -Wall -Wextra -g -O0
LDFLAGS := -static
TARGET := main
OBJS := main.o bitops.o
.PHONY: all clean
all: $(TARGET)
$(TARGET): $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@
%.o: %.c bitops.h
	$(CC) $(CFLAGS) -c $< -o $@
clean:
	rm -f $(TARGET) $(OBJS) main_O2
```

### 13.5 编译与预期输出

```bash
make
qemu-aarch64 ./main
```

```text
Initial         = 0x00000000  00000000
Enable          = 0x00000001  00000001
Enable TX/RX    = 0x0000000D  00001101
Enable IRQ      = 0x0000000F  00001111
Disable RX      = 0x0000000B  00001011
Toggle TX       = 0x00000003  00000011
Set MODE=2      = 0x00000023  00100011
MODE = 2
IRQ = 1
TX  = 0
```

### 图 20：CTRL 全过程变化（* 标注本次改变的位）

```text
bit         7  6  5  4  3  2  1  0      HEX
初始        0  0  0  0  0  0  0  0      00
使能        0  0  0  0  0  0  0  1*     01
TX/RX       0  0  0  0  1* 1* 0  1      0D
IRQ         0  0  0  0  1  1  1* 1      0F
关闭RX      0  0  0  0  1  0* 1  1      0B
翻转TX      0  0  0  0  0* 0  1  1      03
MODE=2      0  0  1* 0  0  0  1  1      23
```

## 14. 反汇编与优化对比

```bash
aarch64-linux-gnu-objdump -d --disassemble=set_bits main
aarch64-linux-gnu-gcc -Wall -Wextra -g -O2 -static main.c bitops.c -o main_O2
for f in set_bits clear_bits toggle_bits test_bits extract_mode insert_mode set_mode; do
    aarch64-linux-gnu-objdump -d --disassemble="$f" main_O2
done
```

以下为典型汇编示例，实际寄存器分配和指令需以本机输出为准。

```asm
set_bits:
    ldr w2,[x0]     // X0=reg，W1=mask
    orr w2,w2,w1
    str w2,[x0]
    ret
clear_bits:
    ldr w2,[x0]
    bic w2,w2,w1
    str w2,[x0]
    ret
toggle_bits:
    ldr w2,[x0]
    eor w2,w2,w1
    str w2,[x0]
    ret
test_bits:
    ldr w0,[x0]
    tst w0,w1       // Z=1 代表没有任何目标位置位
    cset w0,ne      // Z=0 时返回 1，否则返回 0
    ret
extract_mode:
    ubfx w0,w0,#4,#2
    ret
insert_mode:
    bfi w0,w1,#4,#2
    ret
set_mode:
    ldr w2,[x0]
    bfi w2,w1,#4,#2
    str w2,[x0]
    ret
```

按 AAPCS64，指针通过 X0 传入，第二个 32 位整数参数使用 W1，返回普通整数使用 W0。`-O0` 常将参数和临时变量保存到栈；`-O2` 可以直接使用寄存器并内联 insert_mode。优化不能随意消除 volatile 访问。编译器可能采用等价的 AND/ORR/LSL 组合替代 BFI/UBFX。

## 15. GDB 单步调试与命令速查

### 15.1 连接 QEMU

终端一：

```bash
qemu-aarch64 -g 1234 ./main_O2
```

终端二：

```bash
gdb-multiarch ./main_O2
```

```gdb
set architecture aarch64
target remote localhost:1234
break *set_bits
continue
```

`break *set_bits` 在函数第一条指令前停止；不使用上节的固定地址。先查看 `disassemble set_bits`，确认真实指令。

### 15.2 函数入口与 RMW 单步

```gdb
info registers x0 x1 pc
p/x &ctrl
p/x ctrl
p/t ctrl
x/1wx $x0
set $regaddr = $x0
display/i $pc
display/x ctrl
```

假设真实代码使用 W2 作临时寄存器，则执行：

```gdb
display/x $x2
display/t $x2
si
si
si
```

### 图 21：第一次 set_bits(&ctrl, 1) 的预期调试状态

```text
当前待执行指令       W2（低32位）     内存 ctrl
LDR                  未指定           0
  | si
ORR                  0                0
  | si
STR                  1                0   <-- 此时只改变了CPU寄存器
  | si
RET                  1                1   <-- 已写回内存
```

每次暂停显示的是**下一条待执行指令**。如果实际代码不同，就按真实的 LDR、ORR、STR 设置临时断点，或逐条执行。`x/1wx $regaddr` 不受 X0 后续改写影响。这里是 RAM 模拟，不代表真实外设写操作已完成。

### 15.3 验证位域和状态判断

完成首次 RMW 后，可在后续函数设置断点。先删除不再需要的断点（用 `info breakpoints` 查编号，再用 `delete 编号`）。

```gdb
break *insert_mode
break *extract_mode
break *test_bits
continue
```

优化可能使 `set_mode` 内联 `insert_mode`，导致该断点不命中；可改在 `set_mode` 的 BFI 或等价指令前断下。对于 extract_mode，观察 W0 从 0x23 变为 2。对于 test_bits，观察 TST 前后标志：

```gdb
info registers cpsr
p/x ($cpsr >> 28) & 0xf
p/d ($cpsr >> 30) & 1
```

若调试目标不提供 cpsr，先 `info all-registers` 查找实际状态寄存器。CSET NE 使用 Z=0 条件。

### 15.4 修改变量与观察点

```gdb
set variable ctrl = 0xad
p/x ctrl
p/t ctrl
p/d (ctrl >> 4) & 3
set {unsigned int}&ctrl = 0x0f
```

MODE 的预期值为 2。修改会改变正常实验状态，建议重新启动程序进行其他验证。`watch ctrl` 可在支持的目标上监视值变化；`rwatch`/`awatch` 需要相应支持。QEMU 用户态远程调试可能不支持硬件观察点，可使用 STR 前断点再 `si` 替代。不要随意用 GDB 读写真实 MMIO，读写本身可能有副作用。

### 15.5 常用命令速查（含基础命令）

| 命令 | 功能与用法 |
|---|---|
| `break *set_bits` | 在机器指令入口设置断点 |
| `tbreak *地址` | 一次性断点，命中后删除 |
| `info breakpoints` | 列出断点、观察点及编号 |
| `delete 1` | 删除编号为 1 的断点 |
| `continue` / `c` | 运行到下一个停止事件 |
| `si` / `ni` | 指令级单步进入 / 跨过函数调用 |
| `s` / `n` | 源码级单步进入 / 跨过 |
| `finish` | 运行到当前函数返回 |
| `info registers x0 x1 pc` | 查看指定 CPU 寄存器 |
| `p/x $x2` | 十六进制显示寄存器值 |
| `p/t ctrl` | 二进制显示变量值 |
| `p/d (ctrl >> 4) & 3` | 十进制显示位域提取结果 |
| `p/x &ctrl` | 查看变量的地址 |
| `x/1wx $x0` | 从 X0 指向地址读取一个 32 位值 |
| `x/1wt &ctrl` | 二进制显示一个 32 位内存值 |
| `x/4bx &ctrl` | 逐字节观察内存布局 |
| `x/4gx $sp` | 查看四个 8 字节栈数据 |
| `x/i $pc` | 查看当前待执行指令 |
| `disassemble /s set_bits` | 源码与汇编对照 |
| `set $regaddr = $x0` | 保存 GDB 便利变量（不是 CPU 寄存器） |
| `set $x1 = 8` | 修改 CPU 寄存器 |
| `set variable ctrl = 0xad` | 修改程序变量 |
| `display/i $pc` | 每次暂停自动显示当前指令 |
| `display/t $x2` | 每次暂停自动显示寄存器二进制值 |
| `info display` | 列出自动显示项 |
| `undisplay 1` | 删除编号 1 的自动显示项 |
| `watch ctrl` | 监视变量值变化 |
| `rwatch ctrl` / `awatch ctrl` | 观察读 / 读写（需目标支持） |
| `bt` / `frame 0` | 查看调用栈 / 选择栈帧 |
| `info args` / `info locals` | 查看参数 / 局部变量 |

### 图 22：x 命令参数拆解

```text
x / 1 w x   &ctrl
|   | | |     |
|   | | |     +-- 起始地址
|   | | +-------- 显示格式 x：十六进制
|   | +---------- 单位 w：4字节
|   +------------ 数量：1个单位
+---------------- examine：查看内存
```

标准形式 `x/nfu address`，n=数量、f=格式、u=单位；格式与单位在 GDB 中可以交换顺序。b=1B、h=2B、w=4B、g=8B；x=十六进制、d=有符号十进制、u=无符号十进制、t=二进制。`print` 计算表达式，`x` 将表达式解释为地址读取内存。比如 `p/x $x0` 显示地址本身，`x/1wx $x0` 显示该地址中的数据。

## 16. 工程应用、常见错误与总结

### Linux 内核中的设备访问

```c
/* 教学片段：base 已正确映射，且 CTRL 是普通 RW 寄存器 */
u32 val = readl(base + CTRL_OFFSET);
val |= BIT(3);
writel(val, base + CTRL_OFFSET);
```

真实驱动需要通过 `ioremap` 或设备管理资源映射接口获取 `__iomem` 地址，并使用 readl/writel 等访问器。映射、字节序、内存属性、设备顺序、并发和写入完成要求均应依据设备及内核接口确定。

| 知识 | 后续用途 |
|---|---|
| LSL、掩码 | GPIO、UART、GIC 中断配置 |
| TST、TBZ/TBNZ | UART 状态轮询 |
| UBFX、BFI | 提取/修改工作模式 |
| MMIO | Chapter 02 裸机与 Chapter 09 驱动 |
| W1C | 中断确认和清除 |
| volatile | 裸机设备访问 |
| RMW、锁、屏障 | 多核驱动与 Chapter 03 内存模型 |

### 常见错误

- 把 `1 << 31` 当作通用安全掩码：优先使用无符号定宽常量，并检查移位范围。
- 用 OR 直接覆盖多位字段：先清除再插入。
- 对 W1C 寄存器执行普通 RMW：会意外清除其他状态。
- 把 volatile 当作线程安全保证：仍需要原子操作或锁。
- 把 ORR 执行完毕当作设备已经修改：还需要存储访问及必要的设备完成确认。
- 在 QEMU User Mode 直接访问 UART 物理地址：当前实验只模拟 RAM。
- 把 8 位图中的取反/移位结果当作完整 32 位结果：必须明确操作宽度。
- 对任意外设使用 LDXR/STXR：设备是否支持需要明确保证。

## 17. 验收清单

- [ ] 创建四文件工程并编译运行。
- [ ] 验证 CTRL 从 0x00 到 0x23 的每一步变化。
- [ ] 反汇编 set_bits、clear_bits、toggle_bits。
- [ ] 对比 -O0 和 -O2 的栈及寄存器使用。
- [ ] 检查 extract_mode 和 insert_mode 的 UBFX/BFI 或等价指令。
- [ ] GDB 单步区分 LDR、ORR、STR 前后状态。
- [ ] 使用 p/t、x/1wt、display、断点或观察点。
- [ ] 理解 W1C、volatile、并发 RMW 与屏障的限制。

下一节：Chapter 01-H，C 与 ARM64 汇编混合编程（独立 .S 文件、汇编伪指令、AAPCS64、内联汇编约束、MRS/MSR 与 Makefile）。

## 18. 思考题

1. CPU 通用寄存器、系统寄存器与 MMIO 寄存器有什么区别？
2. AND、ORR、EOR、BIC 的作用是什么？
3. 如何置位、清除与翻转 bit5？
4. MVN W0,W1 中 W1=0x0D 时 W0 是多少？
5. TST 与普通 AND 有什么区别？
6. TBZ 会更新 NZCV 吗？
7. LSR 与 ASR 的区别是什么？
8. ASR 是否总是等价于 C 有符号除法？
9. ROR 与 LSR 有什么区别？
10. 为什么应使用无符号常量构造掩码？
11. 0xAD 的 bit5:4 是多少？
12. 如何将 0xAD 的 MODE 改成 1？为什么不能直接 OR？
13. UBFX 和 SBFX 提取两位 10 的结果分别是什么？
14. BFI 和 BFXIL 的区别是什么？
15. RMW 有哪三个阶段？ORR 执行完内存是否改变？
16. MMIO 与 RAM 有什么区别？
17. PL011 的 TXFF 为 1 时应如何处理？
18. 为什么当前 QEMU 用户态不能访问 UART 物理地址？
19. volatile uint32_t *p 与 uint32_t * volatile p 有何区别？
20. volatile 能否保证原子性与线程安全？
21. W1C 如何清除指定状态位？为什么不使用 &= ~mask？
22. 两个 CPU 同时修改 RW 寄存器为什么可能丢失更新？
23. STXR 返回非零表示什么？能否用于任意 MMIO？
24. DMB、DSB、ISB 的主要区别是什么？
25. GDB 中 p/x $x0 和 x/1wx $x0 有何区别？
26. Linux 驱动为什么使用 readl/writel？

---

## 19. 参考答案

1. 通用寄存器用于 CPU 运算；系统寄存器控制或描述处理器状态；MMIO 是外设通过地址映射提供的控制和状态接口。
2. 分别为按位与、按位或、异或、按位清除（A & ~B）。
3. `reg |= 1U<<5`、`reg &= ~(1U<<5)`、`reg ^= 1U<<5`，仅适用于普通 RW 等允许该操作的场景。
4. 0xFFFFFFF2，32 位全部取反。
5. TST 丢弃结果并更新 NZCV（N/Z 根据结果、C/V 清零），普通 AND 保存结果但不更新标志。
6. 不会，它直接检测某一位并决定跳转。
7. LSR 高位补零，ASR 高位复制符号位。
8. 不是，例如 ASR(-7,1)=-4，而 C 的 -7/2=-3。
9. ROR 将移出的低位循环填入高位，LSR 丢弃它们并在高位补零。
10. 可避免有符号位操作的表示与溢出问题，但仍需确保移位量小于类型宽度。
11. 二进制 10，即 2。
12. `(0xAD & ~0x30U) | 0x10U` 得到 0x9D。OR 不能清除旧 bit5。
13. UBFX 为 0x00000002，SBFX 为 0xFFFFFFFE（32 位有符号值 -2）。
14. BFI 将源低位放到目标指定字段；BFXIL 将源指定字段放到目标低位，均保留目标其他位。
15. Read、Modify、Write；ORR 仅改变 CPU 寄存器，STR 才写回。
16. MMIO 可能有副作用及特定宽度、排序、内存属性要求，不能当普通 RAM 随意访问。
17. FIFO 满，需要轮询等待或使用合适的中断机制，实际工程考虑超时。
18. QEMU User Mode 模拟用户进程指令与系统调用，不提供 virt 的完整物理外设空间。
19. 前者修饰指向的对象，后者修饰指针变量自身。
20. 不能，它主要约束编译器保留相应访问。
21. 向目标 W1C 位写 1，其他无关 W1C 位写 0；普通 RMW 会把其他已置位状态写回为 1 并意外清除它们。混合寄存器必须遵循手册。
22. 两个 CPU 可能读取同一旧值并独立计算，后写入者覆盖先写入者。
23. 独占存储失败，需要重试。不能假定任意 MMIO 支持独占访问。
24. DMB 约束访存排序，DSB 还等待指定操作达到规定完成条件，ISB 同步后续指令与处理器上下文。
25. p/x 显示 X0 自身的数值，x/1wx 读取该数值指向的 4 字节内存。
26. 访问器提供体系结构相关的设备访问语义，包括适当的 I/O 排序和字节序处理，仍需根据设备要求处理同步及完成确认。
