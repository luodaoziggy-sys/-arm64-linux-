# Chapter 01-E：ARM64 条件判断、NZCV 与跳转指令

> 工业边缘数据采集与异常监测网关 · ARM64 基础课程  
> 环境：Ubuntu 24.04、QEMU 8.2.2、ARM64 GCC 13.3.0、GDB Multiarch  
> 前置知识：通用寄存器、函数调用、栈帧、AAPCS64、GDB 单步调试。

本节从 C 语言的 `if-else` 出发，学习 CPU 如何完成比较、记录运算状态、选择执行路径。本讲义使用纯文本图和 Mermaid 图，便于在 VS Code 中阅读。实验结果为预期值，尚未收到本节的实际运行日志。

## 目录

1. [条件判断的执行机制](#1-条件判断的执行机制)
2. [PSTATE 与 NZCV](#2-pstate-与-nzcv)
3. [四个状态标志位详解](#3-四个状态标志位详解)
4. [算术指令与比较指令](#4-算术指令与比较指令)
5. [条件跳转与条件码](#5-条件跳转与条件码)
6. [有符号与无符号比较](#6-有符号与无符号比较)
7. [零值与位测试跳转](#7-零值与位测试跳转)
8. [条件选择指令](#8-条件选择指令)
9. [if-else 与 switch](#9-if-else-与-switch)
10. [Lab 01-E：多文件编程实验](#10-lab-01-e多文件编程实验)
11. [反汇编与优化对比](#11-反汇编与优化对比)
12. [GDB 单步调试与 NZCV 验证](#12-gdb-单步调试与-nzcv-验证)
13. [补充实验：精确控制指令](#13-补充实验精确控制指令)
14. [工程应用与常见问题](#14-工程应用与常见问题)
15. [知识总结与实验验收](#15-知识总结与实验验收)
16. [思考题](#16-思考题)
17. [参考资料](#17-参考资料)
18. [参考答案](#18-参考答案)

---

# 1. 条件判断的执行机制

上一节中的 `add()` 基本按顺序执行。本节开始研究控制流（Control Flow），即如何根据运行时数据决定下一条指令的位置。

```c
int max_value(int a, int b)
{
    if (a > b)
        return a;
    else
        return b;
}
```

一种手写 ARM64 实现（不是承诺 GCC 的实际输出）：

```asm
max_value:
    cmp w0, w1
    b.le .Lelse
    ret
.Lelse:
    mov w0, w1
    ret
```

根据 AAPCS64，两个 `int` 参数通过 W0、W1 传递，返回值通过 W0 传递。

```mermaid
flowchart TD
    A[W0 = a, W1 = b] --> B[CMP W0, W1]
    B --> C[更新 NZCV]
    C --> D{B.LE 条件成立?}
    D -->|否: a 大于 b| E[保留 W0]
    D -->|是: a 小于或等于 b| F[MOV W0, W1]
    E --> G[RET 返回调用者]
    F --> G
```

纯文本流程：

```text
                CMP W0, W1
                     │
                 更新 NZCV
                     │
             B.LE 检查条件
              ┌──────┴──────┐
          条件不成立       条件成立
              │              │
          顺序执行 RET    跳转 .Lelse
          W0 保持 a       W0 = W1 = b
              │              │
              └──────┬───────┘
                  返回结果
```

CMP 与 B.LE 是两条独立指令，通过 NZCV 传递比较状态。条件不成立时，PC 通常前进 4 字节；条件成立时，PC 被设置为分支目标。

## 1.1 与 xv6 RISC-V 对照

| RISC-V | ARM64 | 功能 |
|---|---|---|
| `beq a0, a1, label` | `cmp w0, w1` + `b.eq label` | 相等跳转（这里按相同 32 位值理解） |
| `bne a0, a1, label` | `cmp w0, w1` + `b.ne label` | 不等跳转 |
| `blt a0, a1, label` | `cmp w0, w1` + `b.lt label` | 有符号小于 |
| `bltu a0, a1, label` | `cmp w0, w1` + `b.lo label` | 无符号小于 |
| `j label` | `b label` | 无条件跳转 |
| `jal ra, func` | `bl func` | 调用函数 |

RISC-V 常见整数分支直接比较寄存器，不依赖类似 NZCV 的全局算术标志；ARM64 常把比较与跳转分离，但也有 CBZ、TBZ 等直接测试分支。RV64 的比较通常针对 64 位寄存器，实际移植时须注意扩展规则与操作数位宽。

---

# 2. PSTATE 与 NZCV

PSTATE（Processor State）是一组处理器状态字段，而不是一个可以像 X0 一样整体读写的普通寄存器。

```text
PSTATE
  ├── NZCV   算术/比较状态（本节重点）
  ├── DAIF   调试、SError、IRQ、FIQ 屏蔽状态
  ├── EL     当前异常级别
  └── SP 等  栈指针选择及其他状态
```

异常级别、中断屏蔽等将在 Chapter 03 继续学习。

## 2.1 NZCV 系统寄存器布局

```text
63                    32 31  30  29  28 27                0
┌───────────────────────┬───┬───┬───┬───┬──────────────────┐
│       RES0            │ N │ Z │ C │ V │      RES0        │
└───────────────────────┴───┴───┴───┴───┴──────────────────┘
                         ↑   ↑   ↑   ↑
                       负号 零值 进位 溢出
```

| 位 | 名称 | 含义 |
|---|---|---|
| 31 | N (Negative) | 运算结果最高位 |
| 30 | Z (Zero) | 截断后的结果是否为零 |
| 29 | C (Carry) | 加法进位、减法无借位 |
| 28 | V (Overflow) | 有符号运算是否溢出 |

读取 NZCV：

```asm
mrs x2, nzcv
```

MRS 将系统寄存器值读取到通用寄存器；本例将 NZCV 放入 X2，不修改原来的条件标志。

GDB 中 AArch64 处理器状态通常显示为 `$cpsr`，其高四位可用于观察 NZCV。不要将该调试器名称与 ARM32 的完整 CPSR 机制混为一谈。

---

# 3. 四个状态标志位详解

为便于画图，下面部分例子采用 8 位补码模型；实际 A64 的普通整数 ADDS/SUBS 使用 32 位或 64 位运算。对于 n 位运算，结果保留低 n 位。

## 3.1 N：Negative

N 等于结果的最高位：32 位运算取 bit 31，64 位取 bit 63。

```asm
mov w0, #10
mov w1, #20
subs w2, w0, w1
```

```text
8 位教学模型：
    0000 1010   10
  - 0001 0100   20
  -----------
    1111 0110   -10（补码）
    ↑
    N = 1

实际 32 位结果：0xFFFFFFF6
NZCV = 1000（二进制）
```

N 反映的是**截断后结果最高位**，并非任何情况下都能直接用于判断两个有符号数的大小。

## 3.2 Z：Zero

```asm
mov w0, #10
subs w2, w0, #10
```

```text
10 - 10 = 0
W2 = 0x00000000
N=0, Z=1, C=1, V=0
```

Z=1 只表示结果为零；它可能来自两个相等操作数的减法，也可能来自加法回绕等情况。用于 CMP 后的 EQ 判断时，Z=1 表示两个操作数相等。

## 3.3 C：Carry

### 加法：最高位产生进位

```text
    1111 1111   255
  + 0000 0001     1
  -----------
  1 0000 0000
  ↑ └──结果──┘
  C = 1
```

实际 ARM64：

```asm
mov w0, #0xffffffff
adds w1, w0, #1
```

W1=0，N=0，Z=1，C=1，V=0。无符号解释为 4294967295+1 回绕到零；有符号解释为 -1+1，没有有符号溢出。

### 减法：C=1 表示没有借位

```text
20 - 10                         10 - 20
  0001 0100                       0000 1010
- 0000 1010                     - 0001 0100
-----------                     -----------
  0000 1010                       1111 0110

C=1（无借位）                   C=0（有借位）
```

ARM 可通过 `A + NOT(B) + 1` 完成减法，最高位进位对应无借位。

```text
20 - 10 = 20 + (~10) + 1
        = 0x14 + 0xF5 + 1
        = 0x10A   （8 位模型）

低 8 位为 0x0A，进位为 1，因此 C=1。
```

记忆规则：对于 `CMP A,B`，无符号 A≥B 时 C=1；A<B 时 C=0。

## 3.4 V：Overflow

32 位有符号整数范围：-2147483648 到 2147483647。

```asm
mov w0, #0x7fffffff
adds w1, w0, #1
```

```text
   01111111 11111111 11111111 11111111   INT_MAX
 + 00000000 00000000 00000000 00000001   1
 ------------------------------------------------
   10000000 00000000 00000000 00000000   INT_MIN 位模式
   ↑
   符号位变化：V=1，N=1；没有无符号进位：C=0
```

加法：两个同号操作数相加，截断结果符号与操作数不同，则 V=1。

减法：两个异号操作数相减，截断结果符号与被减数不同，则 V=1。

注意：这里是**机器指令**的确定行为，C 语言有符号整数溢出属于未定义行为。不要用 `INT_MAX + 1` 的普通 C 表达式来强行验证机器溢出，应使用汇编实验。

## 3.5 C 与 V 的对照

| 32 位运算 | 截断结果 | N | Z | C | V |
|---|---|---:|---:|---:|---:|
| `10 + 20` | `0x0000001E` | 0 | 0 | 0 | 0 |
| `0xFFFFFFFF + 1` | `0x00000000` | 0 | 1 | 1 | 0 |
| `0x7FFFFFFF + 1` | `0x80000000` | 1 | 0 | 0 | 1 |
| `0x80000000 + 0x80000000` | `0x00000000` | 0 | 1 | 1 | 1 |
| `10 - 20` | `0xFFFFFFF6` | 1 | 0 | 0 | 0 |
| `20 - 10` | `0x0000000A` | 0 | 0 | 1 | 0 |
| `10 - 10` | `0x00000000` | 0 | 1 | 1 | 0 |

C 和 V 相互独立，同一串位可同时按有符号与无符号解释。

---

# 4. 算术指令与比较指令

## 4.1 ADD/SUB 与 ADDS/SUBS

| 指令 | 保存计算结果 | 更新 NZCV |
|---|---|---|
| `add w2,w0,w1` | 是 | 否 |
| `adds w2,w0,w1` | 是 | 是 |
| `sub w2,w0,w1` | 是 | 否 |
| `subs w2,w0,w1` | 是 | 是 |

```text
                   ALU 运算
                      │
              ┌───────┴────────┐
              ▼                ▼
           结果寄存器        NZCV 状态
              │                │
ADD/SUB       写入             不更新
ADDS/SUBS     写入             更新
CMP/CMN       丢弃             更新
```

例子：

```asm
mov w0, #10
subs w2, w0, #10  // W2=0，NZCV=0110
add w2, w2, #5    // W2=5，但 NZCV 仍为 0110
```

Z 并不是实时检测 W2 是否为零的传感器，而是上一次更新条件标志的指令留下的状态。

## 4.2 CMP 与零寄存器

```asm
cmp w0, w1
```

等价于：

```asm
subs wzr, w0, w1
```

WZR/XZR 是 32/64 位零寄存器：读取始终为 0，写入结果被丢弃。CMP 不修改参与比较的源寄存器。

```text
 W0 = 10          W1 = 20
     └──────┬─────────┘
            ▼
       ALU: 10 - 20
            │
      ┌─────┴─────┐
      ▼           ▼
  WZR 丢弃结果   NZCV = 1000
                 N=1 Z=0 C=0 V=0
```

## 4.3 CMN

```asm
cmn w0, w1       // 等价于 adds wzr, w0, w1
```

CMN 做加法并设置标志，不保留结果。

```asm
mov w0, #-10
cmn w0, #10      // 结果为 0，NZCV=0110
```

CMN 常用于测试与某个负值的关系，也可用于观察加法状态；具体条件要根据它实际执行的加法理解，不应机械套用所有减法比较条件。

## 4.4 标志位被覆盖的问题

```asm
cmp w0, w1
adds w2, w2, #1  // 覆盖 NZCV！
b.eq .Lequal      // 读取的是 ADDS 的标志，而不是 CMP 的标志
```

若需要在比较与分支之间执行普通加法，可使用不更新标志的 ADD，但也要保证比较结果及程序逻辑仍然有效。函数调用也不能假设 NZCV 会保持原值。

---

# 5. 条件跳转与条件码

## 5.1 B、BL、RET

| 指令 | PC | X30(LR) |
|---|---|---|
| `b label` | 无条件跳到目标 | 不修改 |
| `bl func` | 跳到函数 | 写入返回地址 PC+4 |
| `ret` | 默认跳到 X30 | 不修改 |
| `b.eq label` | 条件成立才跳转 | 不修改 |

```asm
b .Ltarget
mov w0, #10       // 被跳过
.Ltarget:
    mov w0, #20
```

## 5.2 B.cond 条件码速查

以下大小关系针对 `CMP A,B` 的减法状态。

| 条件 | 英文 | NZCV 条件 | 解释 |
|---|---|---|---|
| EQ | Equal | Z=1 | 相等 |
| NE | Not Equal | Z=0 | 不等 |
| GT | Greater Than | Z=0 且 N=V | 有符号大于 |
| GE | Greater or Equal | N=V | 有符号大于等于 |
| LT | Less Than | N≠V | 有符号小于 |
| LE | Less or Equal | Z=1 或 N≠V | 有符号小于等于 |
| HI | Higher | C=1 且 Z=0 | 无符号大于 |
| HS/CS | Higher or Same / Carry Set | C=1 | 无符号大于等于 |
| LO/CC | Lower / Carry Clear | C=0 | 无符号小于 |
| LS | Lower or Same | C=0 或 Z=1 | 无符号小于等于 |
| MI | Minus | N=1 | 结果最高位为 1 |
| PL | Plus | N=0 | 结果最高位为 0 |
| VS | Overflow Set | V=1 | 有符号溢出 |
| VC | Overflow Clear | V=0 | 无有符号溢出 |

优先掌握 EQ/NE、GT/GE/LT/LE、HI/HS/LO/LS 三组。

## 5.3 完整 PC 变化图

假设指令地址如下（教学地址）：

```asm
0x1000: cmp w0, w1
0x1004: b.le 0x100c
0x1008: ret
0x100c: mov w0, w1
0x1010: ret
```

```text
 a=10, b=20                       a=20, b=10
 PC=1000  CMP                     PC=1000  CMP
 NZCV=1000                        NZCV=0010
      ↓                                ↓
 PC=1004  B.LE                    PC=1004  B.LE
 N≠V，成立                        N=V 且 Z=0，不成立
      │                                │
      └──→ PC=100c MOV W0,W1           ↓
               W0=20              PC=1008 RET
                    ↓                  W0=20
           PC=1010 RET                 ↓
                    ↓              返回调用者
               返回调用者
```

| 比较 | CMP 后 NZCV | LE 成立？ | B.LE 执行后 PC | 最终 W0 |
|---|---|---|---|---:|
| 10,20 | 1000 | 是 | 0x100c | 20 |
| 20,10 | 0010 | 否 | 0x1008 | 20 |
| 10,10 | 0110 | 是 | 0x100c | 10 |

本例中的 CMP、B.LE、MOV、RET 都不分配栈空间，整个叶子函数可以不建立栈帧。实际编译出的 -O0 版本可能分配栈空间存放变量。

---

# 6. 有符号与无符号比较

## 6.1 相同位模式为何结果不同？

```text
W0 = 0xFFFFFFFF          W1 = 0x00000001
                 │
             CMP W0,W1
                 │
           NZCV = 1010
                 │
       ┌─────────┴──────────┐
       ▼                    ▼
 有符号解释               无符号解释
 -1 与 1                 4294967295 与 1
 N≠V → LT 成立           C=1,Z=0 → HI 成立
 -1 < 1                  4294967295 > 1
```

CMP 本身不区分有符号或无符号；后面的条件码决定如何解释结果。

```c
int signed_compare(int a, int b) { return a > b; }
int unsigned_compare(unsigned int a, unsigned int b) { return a > b; }
```

可能生成：

```asm
signed_compare:
    cmp w0, w1
    cset w0, gt
    ret
unsigned_compare:
    cmp w0, w1
    cset w0, hi
    ret
```

## 6.2 为什么不能只看 N？

8 位模型：127 与 -1。

```text
数学结果：127 - (-1) = 128（超出 8 位有符号范围）

 A = 0111 1111    127
 B = 1111 1111     -1
 R = 1000 0000   -128（截断解释）
     ↑
     N=1, Z=0, C=0, V=1

N=1 并不能说明 A<B。
由于 N=V 且 Z=0，GT 成立，正确判断 127 > -1。
```

另一种情况：-128 与 1。数学差值为 -129，截断后是 127；N=0，V=1，因此 N≠V，LT 成立。

V 可以修正减法发生有符号溢出时 N 的误导。不要把 MI 与 LT、PL 与 GE 混为一谈。

---

# 7. 零值与位测试跳转

## 7.1 CBZ 与 CBNZ

```asm
cbz x0, .Lnull     // X0==0 时跳转
cbnz w1, .Lloop    // W1!=0 时跳转
```

```text
CMP X0,#0 + B.EQ           CBZ X0,label
       │                         │
       ▼                         ▼
  更新 NZCV                  直接检测 X0
       │                         │
  按 Z 决定跳转              按零值决定跳转
```

CBZ/CBNZ 不修改 NZCV，且不依赖现有 NZCV。检查指针通常使用 X 寄存器，检查 int 通常使用 W 寄存器。

例如：

```c
if (buffer == NULL)
    return -1;
```

可能编译为 `cbz x0, .Lerror`。实际驱动中经常需要检查内存分配或资源获取是否成功。

## 7.2 TBZ 与 TBNZ

```asm
tbz  w0, #3, .Lnot_ready  // bit 3 为 0 时跳转
tbnz w0, #3, .Lready      // bit 3 为 1 时跳转
```

```text
bit:   7 6 5 4 3 2 1 0
       ┌─┬─┬─┬─┬─┬─┬─┬─┐
0x08:  │0│0│0│0│1│0│0│0│
       └─┴─┴─┴─┴─┴─┴─┴─┘
                 ↑
              检查 bit 3

TBZ  → 不跳转
TBNZ → 跳转
```

W 寄存器形式可测试 bit 0～31；X 寄存器形式可测试 bit 0～63。TBZ/TBNZ 不修改 NZCV。

## 7.3 硬件状态寄存器轮询

假设教学用 UART 状态寄存器 bit 3 为发送就绪位（**不是 PL011 的实际寄存器定义**）。

```c
#include <stdint.h>
#define TX_READY (1U << 3)

void wait_ready(volatile const uint32_t *status_reg)
{
    while ((*status_reg & TX_READY) == 0) {
        /* 教学示例：等待硬件就绪 */
    }
}
```

可能的汇编（指针作为第一个参数放在 X0）：

```asm
wait_ready:
.Lwait:
    ldr w1, [x0]
    tbz w1, #3, .Lwait
    ret
```

```mermaid
flowchart TD
    A[读取状态寄存器 LDR] --> B{bit 3 为 1?}
    B -->|否 TBZ 跳回| A
    B -->|是| C[继续发送]
```

后续裸机 UART 开发会使用类似的状态轮询机制。真实驱动要按照芯片文档定义位和地址；Linux 内核使用 `readl()` 等适当 MMIO 接口，并处理超时、内存顺序等问题。这里的无限轮询只用于解释原理，不能直接作为可靠生产驱动。

## 7.4 TST：按位与测试

补充一条在驱动汇编中常见的指令：

```asm
tst w0, #8        // 等价于 ands wzr, w0, #8
b.eq .Lnot_ready  // Z=1 表示掩码选中的所有位为 0
```

TST 更新 N、Z，并将 C、V 清零；它不保存 AND 结果。TBZ 适合检查单个位；TST 可检查多个掩码位（立即数需满足 A64 逻辑立即数编码限制）。

---

# 8. 条件选择指令

## 8.1 CSEL

```asm
csel Rd, Rn, Rm, cond
```

条件成立时 Rd=Rn，否则 Rd=Rm。它读取 NZCV，但不修改 NZCV，也不会因选择不同操作数而改变控制流。

```asm
max_value:
    cmp w0, w1
    csel w0, w0, w1, ge
    ret
```

```text
                NZCV（来自 CMP）
                         │
                         ▼
W0 = a ──────────┐    ┌───────┐
                 ├───→│ CSEL  │───→ W0 = max(a,b)
W1 = b ──────────┘    └───────┘
                       GE 成立选 a
                       否则选 b
```

| a | b | CMP 后 NZCV | GE | 选择 |
|---:|---:|---|---|---:|
| 10 | 20 | 1000 | 否 | 20 |
| 20 | 10 | 0010 | 是 | 20 |
| 10 | 10 | 0110 | 是 | 10 |

## 8.2 CSET 与相关指令

```asm
cmp w0, w1
cset w0, gt     // GT 成立 W0=1，否则 W0=0
```

CSET 是 CSINC 的汇编别名，使用反转的条件码与零寄存器实现布尔值生成。

| 指令 | 条件成立 | 条件不成立 |
|---|---|---|
| CSEL | Rn | Rm |
| CSINC | Rn | Rm+1 |
| CSINV | Rn | 按位取反 Rm |
| CSNEG | Rn | -Rm |
| CSET | 1 | 0 |

简单的 if-else 可能被优化为 CSEL，但带有复杂副作用的分支不能任意替换为无条件计算。无分支并不保证一定更快，性能还取决于分支预测、数据依赖等因素。

---

# 9. if-else 与 switch

## 9.1 if-else：两种实现

```c
int max_value(int a, int b) { return a > b ? a : b; }
```

```text
条件跳转版本                      条件选择版本
CMP                               CMP
 ↓                                 ↓
B.LE ──成立──→ MOV                CSEL（选择数据）
 ↓不成立        ↓                  ↓
RET            RET                RET
```

两者都实现同样的返回值，但执行路径不同。

## 9.2 switch：多路分支

```c
int mode_value(int mode)
{
    switch (mode) {
    case 0: return 10;
    case 1: return 20;
    case 2: return 30;
    default: return -1;
    }
}
```

一种手写实现：

```asm
mode_value:
    cmp w0, #0
    b.eq .Lzero
    cmp w0, #1
    b.eq .Lone
    cmp w0, #2
    b.eq .Ltwo
    mov w0, #-1
    ret
.Lzero:
    mov w0, #10
    ret
.Lone:
    mov w0, #20
    ret
.Ltwo:
    mov w0, #30
    ret
```

```text
mode == 0 ? ──是──→ return 10
     │否
mode == 1 ? ──是──→ return 20
     │否
mode == 2 ? ──是──→ return 30
     │否
  return -1
```

对于密集的 case，编译器也可能使用跳转表（检查索引范围后，查表得到目标地址或相对偏移，再通过 BR 间接跳转），或直接计算结果、查询常量表。实际策略由编译器决定，不必强求本例出现跳转表。

---

# 10. Lab 01-E：多文件编程实验

## 10.1 创建目录

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/01_arm64/condition
cd labs/01_arm64/condition
```

```text
condition/
├── main.c
├── condition.c
├── condition.h
└── Makefile
```

## 10.2 condition.h

```c
#ifndef CONDITION_H
#define CONDITION_H

int max_value(int a, int b);
int signed_compare(int a, int b);
int unsigned_compare(unsigned int a, unsigned int b);
int is_zero(int value);
int is_ready(unsigned int status);

#endif
```

## 10.3 condition.c

```c
#include "condition.h"

int max_value(int a, int b)
{
    if (a > b)
        return a;
    else
        return b;
}

int signed_compare(int a, int b)
{
    return a > b;
}

int unsigned_compare(unsigned int a, unsigned int b)
{
    return a > b;
}

int is_zero(int value)
{
    if (value == 0)
        return 1;
    return 0;
}

int is_ready(unsigned int status)
{
    if (status & (1U << 3))
        return 1;
    return 0;
}
```

## 10.4 main.c

```c
#include <stdio.h>
#include "condition.h"

int main(void)
{
    int a = 10;
    int b = 20;

    printf("max = %d\n", max_value(a, b));
    printf("signed_compare = %d\n", signed_compare(-1, 1));
    printf("unsigned_compare = %d\n", unsigned_compare((unsigned int)-1, 1U));
    printf("is_zero = %d\n", is_zero(0));
    printf("is_ready = %d\n", is_ready(0x08));
    return 0;
}
```

在当前 AArch64 Linux ABI 中，unsigned int 为 32 位，将 -1 转换为 unsigned int 得到 4294967295。这是定义良好的无符号转换。

## 10.5 Makefile

```makefile
CC := aarch64-linux-gnu-gcc
CFLAGS := -Wall -Wextra -g -O0
LDFLAGS := -static
TARGET := main
OBJS := main.o condition.o

.PHONY: all clean
all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@

%.o: %.c condition.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJS) main_O2
```

命令行前必须使用 Tab。`$@` 是目标文件名，`$<` 是第一个依赖文件；`%.o: %.c condition.h` 表示对应 C 源文件或头文件变化时重新编译。

## 10.6 编译运行

```bash
make
file main
qemu-aarch64 ./main
```

预期输出：

```text
max = 20
signed_compare = 0
unsigned_compare = 1
is_zero = 1
is_ready = 1
```

---

# 11. 反汇编与优化对比

```bash
aarch64-linux-gnu-objdump -d --disassemble=max_value main
aarch64-linux-gnu-objdump -d --disassemble=signed_compare main
aarch64-linux-gnu-objdump -d --disassemble=unsigned_compare main
aarch64-linux-gnu-objdump -d --disassemble=is_zero main
aarch64-linux-gnu-objdump -d --disassemble=is_ready main
```

## 11.1 如何阅读反汇编

假设 max_value 的 -O0 实现采用以下形式（教学示例，实际输出以本机为准）：

```asm
sub sp, sp, #16
str w0, [sp, #12]
str w1, [sp, #8]
ldr w1, [sp, #12]
ldr w0, [sp, #8]
cmp w1, w0
b.le .Lelse
ldr w0, [sp, #12]
b .Lend
.Lelse:
ldr w0, [sp, #8]
.Lend:
add sp, sp, #16
ret
```

对应栈帧（设进入函数 SP=S）：

```text
高地址
S           ──────────────── 旧 SP
S-4         │ a=10 (4B)    │ ← 新 SP+12
S-8         │ b=20 (4B)    │ ← 新 SP+8
S-12        │ 未使用 (4B)  │
S-16        │ 未使用 (4B)  │ ← 新 SP
            └──────────────┘
低地址
```

在这份示例中，CMP 的操作数是 W1（a）与 W0（b），不是固定的 W0 与 W1。分析 NZCV 必须先确认寄存器当前实际数值及指令顺序。B.LE 只修改 PC，不移动 SP，最后共同通过函数尾声恢复 SP。

## 11.2 编译 -O2 版本

```bash
aarch64-linux-gnu-gcc -O2 -g -static main.c condition.c -o main_O2
qemu-aarch64 ./main_O2
aarch64-linux-gnu-objdump -d --disassemble=max_value main_O2
aarch64-linux-gnu-objdump -d --disassemble=signed_compare main_O2
aarch64-linux-gnu-objdump -d --disassemble=unsigned_compare main_O2
```

典型优化结果：

```asm
max_value:
    cmp w0, w1
    csel w0, w0, w1, ge
    ret
signed_compare:
    cmp w0, w1
    cset w0, gt
    ret
unsigned_compare:
    cmp w0, w1
    cset w0, hi
    ret
```

`is_zero` 可能用 CMP+CSET，`is_ready` 可能用移位或 UBFX 提取位，而不是 TBZ/TBNZ。即使 -O0，GCC 也可能生成 CSEL 或 CSET；不要把示例当成唯一合法实现。

| 项目 | -O0 | -O2 |
|---|---|---|
| 栈空间 | 常见参数副本 | 可能省略 |
| 分支 | 可能 B.cond | 可能 CSEL/CSET |
| 内存访问 | 通常较多 | 通常减少 |
| 源码变量 | 通常容易观察 | 可能 optimized out |

---

# 12. GDB 单步调试与 NZCV 验证

## 12.1 启动远程调试

终端一（保持运行）：

```bash
qemu-aarch64 -g 1234 ./main
```

终端二：

```bash
gdb-multiarch ./main
```

GDB 中逐条输入：

```gdb
set architecture aarch64
target remote localhost:1234
break *max_value
continue
disassemble max_value
```

```text
GDB（宿主机） <-- localhost:1234 / GDB Remote Protocol --> QEMU User
    │                                                       │
    └─读取本地 ELF 符号、DWARF 信息                          └─执行 ARM64 程序、提供寄存器和内存状态
```

本节重新构建了 ELF 文件，函数地址与上一节不同，不能沿用 `0x4007d0` 等旧地址。

## 12.2 常用 GDB 命令及用法

| 命令 | 含义与使用场景 |
|---|---|
| `break *max_value` | 在函数第一条机器指令处断住 |
| `break max_value` | 源码级函数断点，可能跳过序言 |
| `tbreak *地址` | 在指定指令地址设置一次性断点 |
| `info breakpoints` | 查看断点编号、状态和位置 |
| `delete 1` | 删除编号 1 的断点 |
| `continue` / `c` | 运行到下一断点或其他停止事件 |
| `si` / `stepi` | 执行一条机器指令，遇 BL 进入被调用函数 |
| `ni` / `nexti` | 指令级单步，通常跨过函数调用 |
| `s` / `step` | 源码级单步进入 |
| `n` / `next` | 源码级单步跨过 |
| `finish` | 尝试运行到当前函数返回 |
| `disassemble max_value` | 查看函数汇编 |
| `disassemble /s max_value` | 混合显示源码与汇编 |
| `info registers x0 x1 cpsr pc sp` | 查看指定寄存器 |
| `info all-registers` | 查看目标提供的全部寄存器 |
| `p/x $cpsr` | 以十六进制显示状态寄存器 |
| `p/d (int)$x0` | 将 X0 低 32 位按有符号 int 显示 |
| `p/u (unsigned int)$x0` | 按无符号 32 位整数显示 |
| `x/i $pc` | 反汇编当前待执行指令 |
| `x/5i $pc` | 反汇编接下来五条指令（按地址排列） |
| `x/4gx $sp` | 查看四个 8 字节栈内存单位 |
| `display/i $pc` | 每次暂停时自动显示当前指令 |
| `info display` / `undisplay 1` | 查看/删除自动显示项 |
| `set $x0 = 20` | 修改调试目标的寄存器 |
| `bt` | 查看调用栈 |
| `info args` / `info locals` | 查看参数/局部变量，依赖调试信息 |
| `quit` | 退出 GDB |

### print 与 x 的区别

```text
p/x $x0                 x/4wx $sp
  │                       │
  └─显示寄存器数值         └─将 SP 当作内存起始地址读取数据
```

`x/nfu 地址` 中 n 是数量，f 是格式（x 十六进制、d 有符号十进制、i 指令），u 是单位（b=1B、h=2B、w=4B、g=8B）。`x/4gx` 和 `x/4xg` 均为读取 32 字节内存的常见写法。`x/s` 将参数作为字符串地址，不能拿它直接显示整数。

## 12.3 查看 NZCV

```gdb
info registers cpsr
p/x $cpsr
p/d ($cpsr >> 31) & 1
p/d ($cpsr >> 30) & 1
p/d ($cpsr >> 29) & 1
p/d ($cpsr >> 28) & 1
```

```text
CPSR 低 32 位： [ N Z C V | 其他状态位 ]
                 31      28
                         │
           右移 28 位，再与 0xF 按位与
                         ▼
                0000 0000 ... NZCV
```

提取四位整体：

```gdb
p/x ($cpsr >> 28) & 0xf
p/t ($cpsr >> 28) & 0xf
```

| NZCV | 高四位对应掩码值 | 提取后数值 |
|---|---|---|
| 1000 | 0x80000000 | 0x8 |
| 0010 | 0x20000000 | 0x2 |
| 0110 | 0x60000000 | 0x6 |
| 1001 | 0x90000000 | 0x9 |
| 1010 | 0xA0000000 | 0xA |

CPSR 可能包含其他状态位，不能直接把完整值当 NZCV。若 `$cpsr` 不可用，先通过 `info all-registers` 确认目标实际暴露的寄存器名称。

## 12.4 定义 flags 命令

在 GDB 内逐条输入下面的命令（不要输入提示符）：

```gdb
define flags
    printf "N = %d\n", ($cpsr >> 31) & 1
    printf "Z = %d\n", ($cpsr >> 30) & 1
    printf "C = %d\n", ($cpsr >> 29) & 1
    printf "V = %d\n", ($cpsr >> 28) & 1
end
```

之后直接运行 `flags`。也可自动显示：

```gdb
display/i $pc
display/x (($cpsr >> 28) & 0xf)
```

## 12.5 单步执行 CMP 与 B.cond/CSEL

1. `disassemble max_value` 找到实际 CMP 地址。
2. 输入 `tbreak *实际地址`（将“实际地址”替换为反汇编中的十六进制地址），再 `continue`。
3. 确认待执行指令及两个操作数。

```gdb
x/i $pc
info registers x0 x1 cpsr
flags
si
flags
x/i $pc
```

若实际 CMP 比较 10-20，则预期 N=1、Z=0、C=0、V=0。若比较顺序为 20-10，则 NZCV=0010。

```text
断点停在 CMP 前        si 一次         停在 CMP 后
┌───────────────┐                   ┌────────────────────┐
│ PC → CMP      │ ───────────────→  │ PC → 下一条指令    │
│ NZCV = 旧状态 │                   │ NZCV = 本次比较结果│
└───────────────┘                   └────────────────────┘
```

如果下一条是 B.cond，记录跳转目标及下一条顺序指令地址，再执行 `si` 观察 PC；如果下一条是 CSEL/CSET，则观察目标寄存器的变化。不要假设本机编译结果一定使用条件跳转。

## 12.6 修改寄存器测试三个条件

仅当停在 `cmp w0,w1` 且已确认操作数正是 W0、W1 时：

```gdb
set $x0 = 20
set $x1 = 10
si
flags
```

预期 NZCV=0010。可分别验证 10,20 与 10,10。每次需要重新启动调试程序或重新进入同一比较指令，再修改寄存器。不要在已经执行 CMP 后才改操作数并期望 NZCV 自动变化。也不要忘记此前栈上的参数副本不会同步改变，因此修改寄存器仅用于验证该条比较指令，不保证整个 C 函数输出与新值一致。

## 12.7 实测记录表（待填写）

| 测试 | 实际 CMP 指令 | 实际操作数 | 实测 NZCV | 后续指令及结果 |
|---|---|---|---|---|
| max_value | 待填写 | 待填写 | 待填写 | 待填写 |
| signed_compare | 待填写 | 待填写 | 待填写 | 待填写 |
| unsigned_compare | 待填写 | 待填写 | 待填写 | 待填写 |

---

# 13. 补充实验：精确控制指令

编译器可能优化掉我们想观察的跳转，因此提供一个独立可选汇编实验，确保能够逐条执行 CMP、B.LE、ADDS、SUBS 并读取 NZCV。此实验不会覆盖前面的 main。

## 13.1 flags_demo.S

```asm
.text
.global branch_max
.type branch_max, %function
branch_max:
    cmp w0, w1
    b.le 1f
    ret
1:
    mov w0, w1
    ret
.size branch_max, .-branch_max

.global add_flags
.type add_flags, %function
add_flags:
    adds w2, w0, w1
    mrs x0, nzcv
    lsr x0, x0, #28
    ret
.size add_flags, .-add_flags

.global sub_flags
.type sub_flags, %function
sub_flags:
    subs w2, w0, w1
    mrs x0, nzcv
    lsr x0, x0, #28
    ret
.size sub_flags, .-sub_flags
.section .note.GNU-stack,"",%progbits
```

`1f` 指向后方最近的数字标签 `1:`；`.global` 导出符号；`.type` 标记函数类型；`.size` 标记函数长度。MRS 读 NZCV，LSR 右移 28 位得到四位状态值。三个函数均为叶子函数，只使用允许覆盖的参数/临时寄存器，不需要建立栈帧。

## 13.2 flags_main.c

```c
#include <stdio.h>
#include <stdint.h>

extern int branch_max(int a, int b);
extern unsigned long add_flags(uint32_t a, uint32_t b);
extern unsigned long sub_flags(uint32_t a, uint32_t b);

int main(void)
{
    printf("branch max = %d\n", branch_max(10, 20));
    printf("branch max = %d\n", branch_max(20, 10));
    printf("carry = 0x%lx\n", add_flags(0xffffffffU, 1));
    printf("overflow = 0x%lx\n", add_flags(0x7fffffffU, 1));
    printf("equal = 0x%lx\n", sub_flags(10, 10));
    printf("signed overflow cmp = 0x%lx\n", sub_flags(0x7fffffffU, 0xffffffffU));
    return 0;
}
```

```bash
aarch64-linux-gnu-gcc -g -O0 -static flags_main.c flags_demo.S -o flags_demo
qemu-aarch64 ./flags_demo
```

预期结果：

```text
branch max = 20
branch max = 20
carry = 0x6
overflow = 0x9
equal = 0x6
signed overflow cmp = 0x9
```

可使用 `qemu-aarch64 -g 1234 ./flags_demo` 与 `gdb-multiarch ./flags_demo`，分别在 `branch_max`、`add_flags`、`sub_flags` 第一条指令断点验证。

---

# 14. 工程应用与常见问题

| 知识点 | 后续工业网关中的用途 |
|---|---|
| CBZ/CBNZ | 指针、返回码、计数器检查 |
| TBZ/TBNZ、TST | UART、GPIO、设备状态位判断 |
| B.cond | 状态机、错误处理、超时判断 |
| 有符号比较 | 带符号传感器数据、负值错误码 |
| 无符号比较 | 缓冲区长度、计数器、寄存器值 |
| CSEL/CSET | 阅读编译器优化代码 |
| GDB NZCV | 调试 U-Boot、裸机初始化与驱动 |

常见错误：

- 把 C=1 理解成减法有借位：ARM 的规则正好相反。
- 把 N=1 直接等同于有符号小于：必须结合 V。
- 把 B 与 BL 混用：BL 会覆盖 LR，B 不会。
- 在 CMP 和条件跳转之间插入更新 NZCV 的指令。
- 看到 -O0 就认为必然存在 B.cond：编译器仍可能使用 CSEL/CSET。
- GDB 读取 `$cpsr` 后不提取高四位，误判其他状态位。
- 使用上一个实验的固定地址设置断点：应重新反汇编。
- 将硬件示例 bit 3 当成真实 PL011 定义：实际硬件须查手册。

---

# 15. 知识总结与实验验收

| 指令 | 关键作用 | 是否更新 NZCV |
|---|---|---|
| ADD/SUB | 算术运算 | 否 |
| ADDS/SUBS | 算术运算并设置标志 | 是 |
| CMP/CMN | 减法/加法比较，丢弃结果 | 是 |
| TST | 按位与测试，丢弃结果 | 是 |
| B/BL/RET | 控制流转移 | 否 |
| B.cond | 根据 NZCV 跳转 | 否 |
| CBZ/CBNZ | 零值测试跳转 | 否 |
| TBZ/TBNZ | 位测试跳转 | 否 |
| CSEL/CSET | 条件选择/生成布尔值 | 否 |
| MRS Xn,NZCV | 读取条件标志 | 否 |

实验清单：

- [ ] 创建 condition 多文件项目。
- [ ] 编译并通过 QEMU 得到预期输出。
- [ ] 反汇编 max_value。
- [ ] 比较 signed_compare 与 unsigned_compare。
- [ ] 查看 is_zero 与 is_ready 实现。
- [ ] 比较 -O0 与 -O2。
- [ ] 使用 GDB 读取并提取 NZCV。
- [ ] 验证 CMP 前后状态变化。
- [ ] 验证后续分支或条件选择的实际效果。
- [ ] （可选）执行 flags_demo.S，验证 C 与 V 的独立性。

下一小节：Chapter 01-F 循环、数组、指针与内存寻址。

---

# 16. 思考题

1. PSTATE 与 NZCV 有什么关系？
2. NZCV 的四个标志各表示什么？
3. ADD 与 ADDS 有什么区别？
4. CMP 为什么可以不保存减法结果？
5. CMP 是否改变源寄存器？
6. ARM 减法中 C=1 表示有借位吗？
7. C 与 V 的区别是什么？
8. 为什么 N=1 不能直接判断有符号小于？
9. B.GT 与 B.HI 有什么区别？
10. B 与 BL 有什么区别？
11. CBZ 是否更新 NZCV？
12. TBZ 在硬件驱动中有什么用途？
13. CSEL 与 B.cond 有什么区别？
14. CMP 与 B.EQ 之间插入 ADDS 有什么影响？
15. ARM64 与 RISC-V 常见比较跳转方式有什么差别？
16. `CMP W0,W1` 比较 10 与 10 时 NZCV 为何值？哪些大小关系条件成立？
17. 为什么 `p/x $cpsr` 得到的值不能直接作为 NZCV？
18. 为什么实际 GCC 汇编可能找不到 TBZ 或 B.LE？
19. `x/i $pc` 与 `p/x $pc` 有什么区别？
20. GDB 停在 CMP 指令处时，当前 NZCV 是这条 CMP 的结果吗？

# 17. 参考资料

- Arm A-profile Architecture Reference Manual：https://developer.arm.com/documentation/ddi0487/latest/
- AAPCS64：https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst
- GNU GDB 手册：https://sourceware.org/gdb/current/onlinedocs/gdb.html/
- GCC 优化选项：https://gcc.gnu.org/onlinedocs/gcc/Optimize-Options.html
- QEMU 用户态模拟：https://www.qemu.org/docs/master/user/main.html

以上为官方参考入口；本讲义按当前课程环境编写，未对网页版本进行实时核查。

---

# 18. 参考答案

1. NZCV 是 PSTATE 中的条件标志字段，可通过 NZCV 系统寄存器读取。
2. N 为结果最高位，Z 为零结果，C 为加法进位/减法无借位，V 为有符号溢出。
3. 两者均保存加法结果，但 ADDS 更新 NZCV，ADD 不更新。
4. CMP 等价于 SUBS 写入零寄存器，比较只需要状态标志，不需要保留减法结果。
5. 不改变源寄存器，只更新 NZCV。
6. 不是，C=1 表示无借位，即按无符号解释 A≥B。
7. C 用于无符号进位/借位关系，V 用于有符号范围溢出判断，两者相互独立。
8. 减法溢出时截断结果符号可能与数学差值不一致，需通过 N≠V 判断 LT。
9. GT 为有符号大于（Z=0 且 N=V），HI 为无符号大于（C=1 且 Z=0）。
10. BL 还将 PC+4 保存到 X30，B 不保存返回地址。
11. 不更新，它直接检查寄存器是否为零。
12. 直接检查设备状态的某一位，在未就绪、错误等条件下跳转。
13. CSEL 选择操作数并写入目标寄存器，B.cond 决定下一条执行指令位置。
14. ADDS 覆盖 NZCV，使 B.EQ 依据新的加法状态判断，而不是之前 CMP 的结果。
15. RISC-V 常见分支直接比较寄存器；ARM64 常通过 CMP 设置 NZCV，再以 B.cond 判断，另外也有 CBZ/TBZ 等直接测试分支。
16. NZCV=0110，EQ、GE、LE、HS/CS、LS 成立；GT、LT、HI、LO/CC、NE 不成立。
17. CPSR 调试显示值还可能包含其他处理器状态，应该右移 28 位并用 0xF 掩码提取。
18. 编译器可以使用 CSEL、CSET、UBFX、移位等其他等价实现，具体取决于代码和优化策略。
19. `x/i $pc` 将 PC 作为地址反汇编该处指令，`p/x $pc` 直接显示 PC 的数值。
20. 不是。断点停在待执行指令之前，须执行一次 `si` 才能看到该 CMP 更新后的 NZCV。
