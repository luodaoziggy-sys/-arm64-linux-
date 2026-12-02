# Chapter 01 — ARM64 体系结构与指令集入门

> Embedded-Edge-Gateway：基于 ARM64 嵌入式 Linux 的工业边缘数据采集与异常监测网关
>
> 本章目标：能够阅读简单 ARM64 汇编，理解函数调用、栈和寄存器，并通过 QEMU 和 GDB 验证执行过程。为后续 U-Boot、Linux 内核及驱动开发打基础。

## 0. 学习导航

- [1. 为什么学习 ARM64](#1-为什么学习-arm64)
- [2. ARM 架构与 QEMU](#2-arm-架构与-qemu)
- [3. 寄存器](#3-寄存器)
- [4. 基础指令](#4-基础指令)
- [5. 内存与寻址](#5-内存与寻址)
- [6. 条件判断与循环](#6-条件判断与循环)
- [7. 函数调用与栈](#7-函数调用与栈)
- [8. 异常级别与系统寄存器](#8-异常级别与系统寄存器)
- [9. 动手实验](#9-动手实验)
- [10. GDB 调试](#10-gdb-调试)
- [11. 与 xv6 及工业网关的联系](#11-与-xv6-及工业网关的联系)
- [12. 练习题与面试题](#12-练习题与面试题)
- [13. 参考答案](#13-参考答案)

建议第一次阅读先掌握第 2～7 节，并完成实验 A、B；异常级别先建立概念，不必立即深入 MMU 和中断控制器。

## 1. 为什么学习 ARM64

工业网关最终需要在资源有限的 ARM Linux 系统上运行。应用层主要用 C++，内核驱动主要用 C，为什么还要学习汇编？因为启动、异常、上下文切换以及底层调试都绕不开 CPU 的执行机制。

| 项目模块 | ARM 知识的作用 |
|---|---|
| U-Boot | 读懂启动汇编、栈初始化、异常级别切换 |
| Linux 内核 | 理解系统调用、页表、上下文切换 |
| 设备驱动 | 理解 MMIO、寄存器访问、内存屏障 |
| Socket 应用 | 理解 ABI、交叉编译、系统调用与性能分析 |

```text
C/C++ 源码 → 编译器 → ARM64 汇编 → 汇编器 → 目标文件
                                            ↓ 链接器
                                         ELF 程序
                                            ↓
                                  ARM64 CPU / QEMU
```

本章不要求背诵所有指令，而是训练从 C 代码推导汇编行为的能力。

## 2. ARM 架构与 QEMU

### 2.1 四个容易混淆的概念

| 名称 | 含义 |
|---|---|
| Arm | 处理器架构体系 |
| Armv8-A | 面向应用处理器的架构规范 |
| AArch64 | 64 位执行状态，使用 A64 指令集 |
| Cortex-A57 | 实现 Armv8-A 的具体 CPU 核设计 |

Cortex-A 面向应用处理器，通常具备 MMU，适合完整 Linux；Cortex-M 常用于 MCU 和 RTOS；Cortex-R 面向实时系统。我们的目标是 Cortex-A 系列。

### 2.2 当前环境

| 工具 | 已确认版本 |
|---|---|
| Ubuntu x86_64 | 24.04.4 LTS |
| QEMU System/User | 8.2.2 |
| ARM64 GCC/G++ | 13.3.0 |
| GDB Multiarch | 15.1 |
| CMake | 3.28.3 |

初始系统平台选用 `virt` + `cortex-a57`，后续系统实验计划使用 4 核、512 MiB RAM；裸机实验可先用单核。模拟 A76 不等于模拟 RK3588 的全部硬件。

```text
Ubuntu x86_64 主机
├── aarch64-linux-gnu-gcc：生成 ARM64 程序
├── qemu-aarch64：执行 ARM64 Linux 用户程序
└── qemu-system-aarch64：模拟整个 ARM64 机器
    ├── CPU Cortex-A57
    ├── RAM
    ├── GIC 中断控制器
    ├── PL011 UART
    └── 按配置接入 VirtIO 等设备
```

`qemu-aarch64` 是用户态模拟器，使用宿主 Linux 提供的系统调用服务，不会启动独立 ARM Linux 内核。`qemu-system-aarch64` 则可以运行裸机代码、U-Boot 和完整 Linux。本章主要用前者验证指令。

## 3. 寄存器

### 3.1 X 与 W

AArch64 有 31 个 64 位通用寄存器 X0～X30。W0～W30 是相应寄存器低 32 位的访问形式，不是另一组独立寄存器。

```text
       bit63                  bit32 bit31                    bit0
X0     +---------------------------+----------------------------+
       |         高 32 位           |         低 32 位            |
       +---------------------------+----------------------------+
                                     <---------- W0 ----------->
```

假设 X0 = `0xFFFFFFFF12345678`，执行 `mov w0, #10` 后，X0 = `0x000000000000000A`。**写 W 寄存器会清零对应 X 寄存器的高 32 位。** 读取 W 寄存器不会改变 X 寄存器。

### 3.2 寄存器分工（AAPCS64）

| 寄存器 | 常见用途 |
|---|---|
| X0～X7 | 整数和指针参数；X0 通常保存标量返回值 |
| X8 | 间接结果地址等用途 |
| X9～X15 | 临时寄存器，调用者保存 |
| X16～X17 | 过程调用临时寄存器 |
| X18 | 平台专用或临时寄存器，初学时避免使用 |
| X19～X28 | 被调用者保存 |
| X29 | 常用帧指针 FP，被调用者保存 |
| X30 | 链接寄存器 LR |
| SP | 栈指针 |
| PC | 当前指令地址（不是普通通用寄存器） |
| XZR/WZR | 读取为零，写入被丢弃 |
| PSTATE | 处理器状态，包含 NZCV 等 |

SP 与 XZR 在某些指令编码中共用编号 31，但含义由指令决定，不能随意互换。ARM64 还有 SIMD/浮点寄存器 V0～V31，本章先不展开。

## 4. 基础指令

A64 指令通常采用 `指令 目的操作数, 源操作数...`，每条指令编码为 32 位。

| 指令 | 示例 | 含义 |
|---|---|---|
| mov | `mov x0, #10` | 写入立即数 |
| add | `add x2, x0, x1` | x2 = x0 + x1 |
| sub | `sub x2, x0, #1` | x2 = x0 - 1 |
| mul | `mul x2, x0, x1` | 乘法，保留低 64 位 |
| and | `and x0, x0, #0xff` | 按位与 |
| orr | `orr x0, x0, #1` | 按位或 |
| eor | `eor x0, x0, x0` | 按位异或，此例清零 |
| lsl | `lsl x0, x0, #2` | 左移两位 |
| lsr | `lsr x0, x0, #2` | 逻辑右移 |
| asr | `asr x0, x0, #2` | 算术右移，保留符号 |
| nop | `nop` | 空操作 |

`#` 表示立即数；并非任意 64 位常量都能由一条 mov 指令编码。可以使用 `movz`、`movk` 组合构造常量。

```asm
movz x0, #0x5678
movk x0, #0x1234, lsl #16
// x0 = 0x0000000012345678
```

对应 C：

```c
unsigned int a = 10, b = 20;
unsigned int c = a + b;
```

可能的教学汇编（实际编译器可能直接常量折叠）：

```asm
mov w0, #10
mov w1, #20
add w2, w0, w1
```

## 5. 内存与寻址

### 5.1 Load/Store 架构

算术指令通常操作寄存器，而不是直接对内存做加法。读取内存用 LDR，写入用 STR。

```text
内存 [地址 x0] -- ldr w1,[x0] --> W1
                                   |
                             add w1,w1,#1
                                   |
内存 [地址 x0] <-- str w1,[x0] --- W1
```

对应 C：`(*p)++;`（假设 p 指向普通 uint32_t 对象）。这不是原子操作，多线程共享时需要同步。

| 指令 | 访问大小 |
|---|---|
| `ldr x0, [x1]` | 8 字节 |
| `ldr w0, [x1]` | 4 字节 |
| `ldrb w0, [x1]` | 1 字节，零扩展 |
| `ldrh w0, [x1]` | 2 字节，零扩展 |
| `ldrsw x0, [x1]` | 4 字节，符号扩展到 64 位 |
| `strb w0, [x1]` | 写入低 8 位 |
| `strh w0, [x1]` | 写入低 16 位 |

### 5.2 三种地址更新形式

假设执行每条指令前 X1 = 0x1000：

| 指令 | 访问地址 | 执行后 X1 |
|---|---|---|
| `ldr x0, [x1, #8]` | 0x1008 | 0x1000 |
| `ldr x0, [x1, #8]!` | 0x1008 | 0x1008 |
| `ldr x0, [x1], #8` | 0x1000 | 0x1008 |

第二种是预索引（先更新地址），第三种是后索引（先访问，再更新地址）。实际程序中地址必须有效，不能直接访问上述任意地址。

### 5.3 数组与字节序

假设 `int a[3] = {10,20,30};`，X0 指向 a，X1 是下标：

```asm
ldr w2, [x0, x1, lsl #2] // 地址 = x0 + x1 * 4
```

常见 AArch64 Linux 使用小端字节序：若 32 位值 `0x12345678` 从地址 0x1000 开始存储：

```text
地址      1000  1001  1002  1003
字节       78    56    34    12
```

工业网关将来解析 Modbus、TCP 数据时，必须明确协议规定的字节序，不能直接将网络数据强制转换为结构体。

## 6. 条件判断与循环

### 6.1 NZCV 状态标志

| 标志 | 含义 |
|---|---|
| N | 结果最高位为 1 |
| Z | 结果为零 |
| C | 加法进位；减法时表示无借位 |
| V | 有符号溢出 |

`cmp x0, x1` 相当于 `subs xzr, x0, x1`，计算差值、更新标志但不保存结果。普通 `add`/`sub` 不更新这些标志，`adds`/`subs` 会更新。

| 跳转 | 条件 |
|---|---|
| `b label` | 无条件跳转 |
| `b.eq label` | 相等（Z=1） |
| `b.ne label` | 不相等 |
| `b.gt` / `b.lt` | 有符号大于 / 小于 |
| `b.hi` / `b.lo` | 无符号大于 / 小于 |
| `cbz x0, label` | x0 为零时跳转，不更新 NZCV |
| `cbnz x0, label` | x0 非零时跳转 |

### 6.2 if 语句

```c
int max2(int a, int b) { return a > b ? a : b; }
```

```asm
max2:
    cmp w0, w1
    b.ge done
    mov w0, w1
done:
    ret
```

优化后的编译器也可能使用 `csel w0, w0, w1, ge`，避免分支。

### 6.3 循环示例

求 1+2+...+5：

```asm
mov w0, #0      // sum
mov w1, #5      // i
loop:
    add w0, w0, w1
    subs w1, w1, #1
    b.ne loop
// w0 = 15
```

| 迭代 | sum (w0) | i (w1) | Z |
|---|---:|---:|---:|
| 1 | 5 | 4 | 0 |
| 2 | 9 | 3 | 0 |
| 3 | 12 | 2 | 0 |
| 4 | 14 | 1 | 0 |
| 5 | 15 | 0 | 1 |

## 7. 函数调用与栈

### 7.1 BL 与 RET

`bl target` 将下一条指令地址写入 X30（LR），然后跳转；`ret` 默认跳转到 X30 保存的地址。

```text
main:  mov w0,#10
       mov w1,#20
       bl add ---------→ add: add w0,w0,w1
       下一条指令 ←----------- ret
```

参数通常通过 X0～X7 传递，普通整数返回值放 X0（32 位 int 使用 W0）。更多参数可能通过栈传递；浮点和聚合类型另有 ABI 规则。

### 7.2 栈帧与 SP

栈通常向低地址增长。AAPCS64 要求公共函数接口及通过 SP 访问内存时 SP 保持 16 字节对齐。

```asm
sub sp, sp, #16
str w0, [sp, #12]
str w1, [sp, #8]
ldr w0, [sp, #12]
ldr w1, [sp, #8]
add w0, w0, w1
add sp, sp, #16
ret
```

假设旧 SP=0x2000：

```text
高地址
0x2000  ───────────── 旧 SP（边界）
0x1ffc  | a (4 B) |  SP+12
0x1ff8  | b (4 B) |  SP+8
0x1ff4  | unused  |  SP+4
0x1ff0  | unused  |  SP+0 ← 新 SP
低地址
```

以上是常见 -O0 风格的教学示例，编译器不保证采用相同的槽位布局。

### 7.3 为什么非叶子函数要保存 LR

如果函数 f 调用 g，`bl g` 会覆盖 f 原本的返回地址。因此 f 需要保留原 LR。典型栈帧如下：

```asm
f:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    bl g
    ldp x29, x30, [sp], #16
    ret
```

STP/LDP 分别写入/读取两个寄存器。该例在低地址保存 X29，紧邻的高地址保存 X30。函数退出时恢复栈指针和返回地址。叶子函数通常不必保存 LR。

### 7.4 Caller-saved 与 Callee-saved

调用者若还需要 X0～X17 中的值，通常应在调用其他函数前自行保存；被调用者若修改 X19～X29，应恢复原值。X18 有平台限制，SP 也必须满足 ABI 约束。

这与 xv6 中 `swtch.S` 保存 callee-saved 寄存器的思想相通，但函数调用约定与完整异常上下文保存不是一回事。

## 8. 异常级别与系统寄存器

```text
EL3    Secure Monitor（若平台实现）
EL2    Hypervisor（若平台实现）
EL1    OS Kernel（典型 Linux 内核）
EL0    User Application
```

| 寄存器 | 用途 |
|---|---|
| CurrentEL | 当前异常级别 |
| VBAR_EL1 | EL1 异常向量表基址 |
| ELR_EL1 | 异常返回地址 |
| SPSR_EL1 | 异常前处理器状态 |
| ESR_EL1 | 异常原因 |
| FAR_EL1 | 某些异常相关的故障地址 |
| SCTLR_EL1 | 系统控制，例如 MMU、Cache 控制 |
| TTBR0_EL1 / TTBR1_EL1 | 地址转换表基址 |

典型 Linux 系统调用流程：

```text
EL0: 用户代码执行 svc #0
       ↓ 硬件保存返回地址和状态、进入异常向量
EL1: Linux 保存必要的通用寄存器并处理系统调用
       ↓ 恢复寄存器，执行 eret
EL0: 用户程序继续运行
```

硬件不会自动把全部通用寄存器写入内存，这部分由异常入口软件负责。Linux AArch64 系统调用通常用 X8 放系统调用号、X0～X5 放参数、X0 返回结果。

`mrs` / `msr` 用于读取/写入系统寄存器，例如 `mrs x0, CurrentEL`。注意：许多系统寄存器只允许特权级访问，不能在本章的普通用户态程序中直接执行。下一章裸机开发再实验。

MMU 将虚拟地址转换为物理地址；TLB 缓存转换结果；Cache 缓存数据或指令。设备驱动还需考虑设备内存属性与访问顺序，后续介绍 DMB、DSB、ISB 及 Linux 的 MMIO API，而不是直接用裸汇编代替驱动 API。

## 9. 动手实验

### 实验 A：交叉编译与反汇编

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/01_arm64
cd labs/01_arm64
```

新建 `main.c`：

```c
#include <stdio.h>

__attribute__((noinline))
int add(int a, int b)
{
    return a + b;
}

int main(void)
{
    int result = add(10, 20);
    printf("result = %d\n", result);
    return 0;
}
```

```bash
aarch64-linux-gnu-gcc -Wall -Wextra -O0 -g -static main.c -o main
file main
qemu-aarch64 ./main
aarch64-linux-gnu-objdump -d --disassemble=add main
```

预期输出 `result = 30`，`file` 应显示 ELF 64-bit、ARM aarch64。

再对比优化：

```bash
aarch64-linux-gnu-gcc -O0 -S main.c -o main_O0.s
aarch64-linux-gnu-gcc -O2 -S main.c -o main_O2.s
less main_O0.s
less main_O2.s
```

典型优化后 add 函数：

```asm
add:
    add w0, w0, w1
    ret
```

退出 less 按 q。注意 `-O0` 仍不保证每条 C 语句与一条汇编一一对应。

### 实验 B：自己编写 ARM64 汇编函数

新建 `calc.S`（大写 S 表示可经 C 预处理器处理的汇编文件）：

```asm
.text
.global sum_array
.type sum_array, %function
sum_array:
    mov w2, #0             // sum
    cbz x1, 2f             // n=0 时跳过循环
1:
    ldr w3, [x0], #4       // 读取 int 并移动指针
    add w2, w2, w3
    subs x1, x1, #1
    b.ne 1b
2:
    mov w0, w2
    ret
.size sum_array, .-sum_array
.section .note.GNU-stack,"",%progbits
```

新建 `array.c`：

```c
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>

extern uint32_t sum_array(const uint32_t *data, size_t n);

int main(void)
{
    uint32_t data[] = {10, 20, 30, 40, 50};
    printf("sum = %u\n", (unsigned)sum_array(data, 5));
    printf("empty = %u\n", (unsigned)sum_array(data, 0));
    return 0;
}
```

```bash
aarch64-linux-gnu-gcc -Wall -Wextra -O0 -g -static array.c calc.S -o array
qemu-aarch64 ./array
```

预期：`sum = 150` 和 `empty = 0`。本实验使用无符号 32 位累加，溢出时按模 2^32 回绕；实际网关处理大量采样时需要选择足够宽的累加器。

`1b` 表示向后寻找最近的标签 1，`2f` 表示向前寻找最近的标签 2。X0 是数组地址，X1 是元素个数；每次循环 X0 增加 4 字节，X1 减少 1。

### 实验 C（选做）：观察 W 写入清零

新建 `width.S`：

```asm
.text
.global width_test
.type width_test, %function
width_test:
    mov x0, #-1
    mov w0, #0x1234
    ret
.size width_test, .-width_test
.section .note.GNU-stack,"",%progbits
```

新建 `width.c`：

```c
#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>
extern uint64_t width_test(void);
int main(void)
{
    printf("X0 = 0x%016" PRIx64 "\n", width_test());
    return 0;
}
```

```bash
aarch64-linux-gnu-gcc -g -static width.c width.S -o width
qemu-aarch64 ./width
```

预期 `X0 = 0x0000000000001234`。

## 10. GDB 调试

打开两个终端，均位于 `labs/01_arm64`。终端 A：

```bash
qemu-aarch64 -g 1234 ./array
```

此时程序等待调试器连接，不是卡死。终端 B：

```bash
gdb-multiarch ./array
```

在 GDB 内输入：

```gdb
set architecture aarch64
target remote localhost:1234
break sum_array
continue
disassemble sum_array
info registers x0 x1 x2 x3 sp x30 pc
x/5uw $x0
x/i $pc
si
info registers x0 x1 x2 x3
```

反复执行 `si` 观察 X0 每次读取后增加 4、X1 递减、W2 累加。不要在 X0 已移动之后再将它当作数组起始地址。`continue` 可运行到下一次断点（空数组调用），再继续至退出。

| GDB 命令 | 功能 |
|---|---|
| `si` | 执行一条机器指令 |
| `ni` | 指令级单步，通常越过函数调用 |
| `info registers` | 查看寄存器 |
| `x/i $pc` | 查看当前指令 |
| `x/5uw $x0` | 查看从 X0 地址起的 5 个无符号 32 位值 |
| `x/2gx $sp` | 以 64 位十六进制观察栈 |
| `bt` | 查看调用栈（依赖可用展开信息） |
| `quit` | 退出 GDB |

若端口占用，两个终端统一换成其他空闲端口。仅在可信本机环境使用调试接口。

## 11. 与 xv6 及工业网关的联系

| xv6 RISC-V | ARM64 近似对应 |
|---|---|
| a0～a7 | X0～X7（函数参数） |
| ra | X30（LR） |
| sp | SP |
| lw / ld | ldr w / ldr x（注意符号扩展差异） |
| sw / sd | str w / str x |
| jal | bl（典型调用） |
| ecall | svc（典型用户系统调用） |
| sret | eret |
| stvec | VBAR_EL1 |
| sepc | ELR_EL1 |
| satp | TTBR、TCR、SCTLR 等共同控制地址转换 |

RISC-V 的 M/S/U 与 ARM 的 EL3/EL2/EL1/EL0 不存在严格的一一对应。不要把 xv6 的具体实现直接搬到 Linux。

对工业网关的一个直接应用：温度传感器数据是数组，驱动或应用需要访问缓冲区、计算平均值、判断异常；实验 B 已经展示了这类处理最基础的指令行为。实际业务优先用 C/C++，由编译器优化，汇编用于理解与调试。

### 本章验收清单

- [ ] 能解释 AArch64、A64 与 Cortex-A57 的区别。
- [ ] 能解释 W0 写入时 X0 高位变化。
- [ ] 能根据 LDR/STR 推导内存访问地址。
- [ ] 能解释 BL、LR、RET 和栈帧。
- [ ] 能区分调用者保存和被调用者保存。
- [ ] 完成实验 A、B，并保存实际终端输出。
- [ ] 使用 GDB 跟踪一次数组循环。
- [ ] 能解释 QEMU User 和 System 的区别。

建议把源码、实验记录提交到本地 Git（不要提交大型可执行文件）。例如在仓库根目录执行：

```bash
git add labs/01_arm64/main.c labs/01_arm64/array.c labs/01_arm64/calc.S
git commit -m "lab01: learn AArch64 instructions and ABI"
```

## 12. 练习题与面试题

先自己推导，答案统一在下一节。

1. X0 初值为 0xFFFFFFFFFFFFFFFF，执行 `mov w0, #1` 后 X0 是多少？
2. X1=0x1000，执行 `ldr x0,[x1],#8`，访问哪个地址？X1 最终是多少？
3. `cmp w0,w1` 与 `sub w2,w0,w1` 有何区别？
4. 有符号 -1 和 1 比较，分别使用 b.lt 与 b.lo，结果是否相同？
5. 为什么函数 f 执行 bl g 前通常要保存自己的 LR？
6. 为什么栈通常按 16 字节对齐？
7. X19 被函数修改后，谁负责恢复？X9 呢？
8. QEMU User 和 QEMU System 有什么区别？
9. 执行 svc 后，CPU 是否自动保存所有通用寄存器到栈？
10. MMU、TLB、Cache 有什么区别？
11. 修改实验 B，使其累计 uint64_t 数组，应该修改哪些指令和 C 类型？
12. 为什么用 Cortex-A76 模型不能证明已经完成 RK3588 板级移植？

## 13. 参考答案

1. `0x0000000000000001`，写 W0 清零高 32 位。
2. 访问 0x1000，之后 X1=0x1008。这是后索引寻址。
3. CMP 更新 NZCV，不保存差值；普通 SUB 保存差值但不更新 NZCV。
4. 不同。有符号 -1 小于 1，b.lt 成立；同样位模式按无符号解释为 0xFFFFFFFF，大于 1，因此 b.lo 不成立。
5. BL 会覆盖 X30，若不保存原 LR，f 可能无法返回自己的调用者。尾调用等情况可以例外。
6. AAPCS64 的栈对齐约定保障不同编译单元兼容，并符合 SP 访问的架构约束。不是因为每个局部变量都占 16 字节。
7. X19 由被调用者在修改时保存恢复；X9 若调用后仍需使用，由调用者自行保护。
8. User 只运行目标架构用户程序，并转接系统调用；System 模拟整台机器，可以运行独立操作系统和裸机代码。
9. 不会。硬件保存异常返回所需的部分状态，通用寄存器上下文通常由异常入口软件保存。
10. MMU 负责地址转换与权限检查，TLB 缓存地址转换，Cache 缓存内存内容。
11. 将 C 参数及返回值改成 uint64_t，使用 `ldr x3,[x0],#8`、`add x2,x2,x3`、`mov x0,x2`，累加器初始化改用 `mov x2,#0`，输出使用 PRIu64。计数逻辑可保持不变。
12. CPU 只是 SoC 的一部分；RK3588 的时钟、DDR、引脚、外设、NPU 等并不是 QEMU virt 板上的硬件。真实板级适配仍需实际验证。

---

## 参考资料与下一章

- Arm A64 Instruction Set Guide：https://developer.arm.com/documentation/102374/latest/
- Arm AAPCS64：https://github.com/ARM-software/abi-aa
- QEMU ARM virt：https://www.qemu.org/docs/master/system/arm/virt.html
- GNU GDB：https://sourceware.org/gdb/current/onlinedocs/gdb.html

下一章：ARM64 裸机开发。将从 `start.S`、链接脚本、栈初始化和 PL011 UART 输出入手，使用 `qemu-system-aarch64` 运行不依赖 Linux 和 libc 的程序，逐步过渡到 U-Boot。

> 说明：本文按已确认的 Ubuntu/QEMU/GCC 环境设计；示例输出是预期结果，未在你的电脑上实际执行。具体反汇编地址、寄存器分配及编译器生成指令可能不同。
