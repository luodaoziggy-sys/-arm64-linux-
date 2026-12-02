# Chapter 01-H：C 与 ARM64 汇编混合编程

> 工业边缘数据采集与异常监测网关 · ARM64 基础课程
>
> 环境：Ubuntu、aarch64-linux-gnu-gcc、QEMU User Mode、GDB multiarch。本文使用 GNU AArch64 汇编及 Linux LP64 ABI。实验结果为理论预期；用户已勾选本节全部实验项目，但未提供原始运行日志。

## 1. 学习目标

- 理解 C 与汇编通过 ELF 符号、链接器和 AAPCS64 连接的原理。
- 掌握 `.S` 文件、汇编伪指令、双向函数调用与栈帧保护。
- 掌握 GCC Extended ASM 的输入、输出、约束与 Clobber。
- 使用 MRS/MSR 读写 NZCV，理解用户态权限限制。
- 使用 Makefile 混合编译，通过 GDB 验证寄存器和栈空间。
- 为第二章裸机启动文件 `start.S` 做准备。

## 2. C 与汇编如何连接

```text
main.c                         asm_func.S
   │                                │
   ▼                                ▼
预处理 .i                       CPP 预处理
   │                                │
编译 .s                             │
   │                                │
   ▼                                ▼
汇编器                           汇编器
   │                                │
main.o                           asm_func.o
 U asm_add                        T asm_add
   └───────────────┬────────────────┘
                   ▼
           链接器：符号解析、重定位
                   │
                   ▼
            main（ARM64 ELF）
```

CPU 只执行机器指令，不区分 C 和手写汇编。跨语言调用成立的条件是：函数符号能够正确链接，参数和返回值类型匹配，双方遵循同一个 ABI。

例如 `int asm_add(int a, int b)` 的 a、b 分别在 W0、W1，返回值在 W0。调用者在 BL 之前准备参数；BL 只负责跳转及设置 X30，不会自动传参、保存旧 LR 或创建栈帧。

| 方式 | 典型用途 | 参数管理 |
|---|---|---|
| 独立 `.S` | 启动、异常入口、上下文切换、完整函数 | AAPCS64 |
| GCC 内联汇编 | 特殊指令、系统寄存器、屏障 | 编译器按操作数约束分配 |

## 3. `.s` 与 `.S`

| 文件 | GCC 默认处理流程 |
|---|---|
| `.c` | 预处理→编译→汇编 |
| `.s` | 直接汇编 |
| `.S` | 预处理→汇编 |

```asm
#define UART_BASE 0x09000000
.text
.global get_uart_base
get_uart_base:
    mov x0, #UART_BASE
    ret
```

```bash
aarch64-linux-gnu-gcc -E asm_func.S -o asm_func.preprocessed.s
aarch64-linux-gnu-gcc -g -c asm_func.S -o asm_func.o
```

`.S` 可以使用 `#define`、`#include`、`#ifdef`，但共享头文件应通过条件编译避免把 C 类型声明传给汇编器。注意宏的常量后缀也应兼容汇编语法。

## 4. 汇编伪指令

| 指令 | 用途 |
|---|---|
| `.text` | 代码节 |
| `.data` | 已初始化可写数据节 |
| `.bss` | 零初始化数据节 |
| `.section` | 自定义节及属性 |
| `.global` / `.globl` | 全局符号绑定 |
| `.type foo, %function` | 标记 ELF 函数符号 |
| `.size foo, . - foo` | 记录函数长度 |
| `.balign 4` | 对齐到 4 字节边界 |
| `.p2align 2` | 对齐到 2² 字节边界 |
| `.align 2` | GNU AArch64 下为 4 字节对齐，其他架构可能不同 |
| `.byte` / `.hword` / `.word` / `.quad` | 1/2/4/8 字节数据 |
| `.ascii` / `.asciz` | 字符串，不带/带 NUL |
| `.space` | 预留空间 |
| `.equ` | 定义符号常量 |
| `.ltorg` | 输出当前文字池 |
| `.cfi_*` | 调用帧展开信息 |
| `.note.GNU-stack` | 声明不要求可执行栈（本例空属性） |

### 4.1 函数标签与大小

```asm
.text
.balign 4
.global asm_add
.type asm_add, %function
asm_add:
    add w0, w0, w1
    ret
.size asm_add, . - asm_add
```

```text
0x1000  asm_add: ADD W0,W0,W1  4B
0x1004           RET           4B
0x1008  .（当前位置）
函数大小 = 0x1008 - 0x1000 = 8B
```

标签是地址符号，`.global` 使其他目标文件可引用它；`.type` 和 `.size` 主要提供 ELF 元数据，不会增加 CPU 执行指令。

### 4.2 数据和对齐

```asm
.data
my_byte: .byte 0x12
.balign 4
my_int:  .word 0x12345678
.balign 8
my_long: .quad 0x1122334455667788
.section .rodata
message: .asciz "Hello ARM64"
.bss
.balign 16
buffer: .space 1024
```

```text
低地址 → 高地址
0x1000  1001  1002  1003  1004  1005  1006  1007
+-----+-----+-----+-----+-----+-----+-----+-----+
| 12  | pad | pad | pad | 78  | 56  | 34  | 12  |
+-----+-----+-----+-----+-----+-----+-----+-----+
  byte                    word（小端）
```

`.bss` 通常为 NOBITS 节，不在 ELF 中保存同样大小的全零数据；Linux 加载程序时负责零初始化，裸机则应依据加载约定自行处理。

## 5. C 调用汇编

C 头文件声明 `int asm_add(int a, int b);`，汇编实现如第 4 节。调用 `asm_add(10,20)` 的典型过程：

```asm
// main 中的示意代码
mov w0, #10
mov w1, #20
bl asm_add
// 返回后 W0 = 30
```

```text
main               asm_add
 W0=10 ──────────► ADD W0,W0,W1
 W1=20 ──────────►       │
 BL 写 X30              W0=30
 返回位置 ◄──────────── RET
```

叶子函数未调用其他函数、无需栈上局部变量且不修改被调用者保存寄存器，因此无需建立栈帧。-O0/-O2 不会自动重新优化手写 ADD/RET 算法。

## 6. ELF 符号与重定位验证

```bash
aarch64-linux-gnu-nm main.o
aarch64-linux-gnu-nm asm_func.o
aarch64-linux-gnu-objdump -dr main.o
aarch64-linux-gnu-readelf -r main.o
aarch64-linux-gnu-readelf -s asm_func.o
aarch64-linux-gnu-objdump -d --disassemble=asm_add main
```

典型符号：`main.o` 中 `U asm_add`，`asm_func.o` 中 `T asm_add`。

| nm 标记 | 含义 |
|---|---|
| U | 未定义符号 |
| T / t | 代码节全局/局部符号 |
| D | 已初始化数据 |
| B | BSS 数据 |
| R | 只读数据 |

目标文件中的 BL 可能带 `R_AARCH64_CALL26 asm_add` 重定位。链接器确定地址后计算 PC 相对偏移，必要时插入跳转辅助代码。BL 的 imm26 以 4 字节为单位，直接跳转范围约 ±128 MiB。

## 7. 汇编调用 C：LR 与栈帧

C 实现：

```c
int c_multiply(int a, int b) { return a * b; }
```

汇编包装：

```asm
asm_call_c:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    bl c_multiply
    ldp x29, x30, [sp], #16
    ret
```

### 7.1 嵌套调用的 PC、LR

假设 main 中 BL 在 0x1000，asm_call_c 在 0x2000，c_multiply 在 0x3000。

```text
main: 0x1000 BL asm_call_c ────┐ LR=0x1004
      0x1004 返回位置 ◄───┐    │
                          │    ▼
asm_call_c: 0x2000 STP（保存 LR=0x1004）
            0x2004 MOV FP,SP
            0x2008 BL c_multiply ──┐ LR=0x200C
            0x200C LDP ◄────────┐   │
            0x2010 RET ───┘     │   ▼
c_multiply: 0x3000 ...          │  MUL 等
                   RET ─────────┘
```

### 7.2 七阶段栈空间图

以下全部为教学假设地址，图中高地址在上，低地址在下；每个槽的地址标记为其低地址。入口 SP=0x1000，FP=0x1100，LR=0x1004。

**阶段一：进入 asm_call_c，尚未分配栈帧。**

```text
高地址
+---------------------+
| main 的栈帧         |
+---------------------+ 0x1000 ← SP
| 未分配              |
低地址
```

**阶段二：STP 前变址分配 16 字节并保存 FP/LR。**

```text
高地址
+---------------------+ 0x1000（旧 SP）
| 旧 LR = 0x1004  8B  | 0x0FF8
+---------------------+
| 旧 FP = 0x1100  8B  | 0x0FF0 ← SP
+---------------------+
低地址
```

**阶段三：MOV X29,SP。** SP 与内存不变，FP=0x0FF0。

**阶段四：BL c_multiply。** X30=0x200C，SP 不变，旧 LR 仍在 0x0FF8。

**阶段五：C 函数建立自己的栈帧。** 假设 GCC -O0 使用和此前 add 类似的布局（实际偏移须反汇编确认）。

```text
高地址
+--------------------------+ 0x1000
| 旧 LR=0x1004             | 0x0FF8
+--------------------------+
| 旧 FP=0x1100             | 0x0FF0 ← FP（包装函数）
+--------------------------+
| a=6（4B）                | 0x0FEC
+--------------------------+
| b=7（4B）                | 0x0FE8
+--------------------------+
| 未使用/填充（8B）        | 0x0FE0 ← SP
+--------------------------+
低地址
```

两个新增栈帧共 32B。C 函数若为优化后的叶子函数，则可能不分配下面的 16B。

**阶段六：C 函数返回。** W0=42，PC=0x200C，SP=0x0FF0，C 栈帧释放。包装函数不能假设此时 X30 保持某个特定值。

**阶段七：LDP 和 RET。** 从 0x0FF0 恢复 X29、从 0x0FF8 恢复 X30，SP 增加 16，RET 跳转 0x1004。

```text
高地址
+---------------------+
| main 的栈帧         |
+---------------------+ 0x1000 ← SP
| 旧栈数据（已释放）  |
| 不保证被清零        |
低地址
```

| 阶段 | SP | FP | LR | W0 |
|---|---|---|---|---|
| 入口 | 1000 | 1100 | 1004 | 6 |
| STP | 0FF0 | 1100 | 1004 | 6 |
| MOV | 0FF0 | 0FF0 | 1004 | 6 |
| BL | 0FF0 | 0FF0 | 200C | 6 |
| C 建栈 | 0FE0 | 0FF0 | 200C | 6 |
| C 返回 | 0FF0 | 0FF0 | 不依赖 | 42 |
| LDP/RET | 1000 | 1100 | 1004 | 42 |

地址均为十六进制。函数返回时恢复 SP 并不意味着擦除内存。

## 8. AAPCS64 与跨调用保存数据

| 寄存器 | 约定 |
|---|---|
| X0–X7 | 参数/结果，调用者保存 |
| X8 | 间接结果地址等，调用者保存 |
| X9–X15 | 临时，调用者保存 |
| X16–X17 | IP0/IP1，链接器可能使用 |
| X18 | 平台相关，避免随意使用 |
| X19–X29 | 被调用者保存，完整 64 位 |
| X30 | LR，嵌套调用需保护原返回地址 |
| SP | 恢复原值，公共接口 16B 对齐 |

本节仅讨论整数寄存器，SIMD/浮点另有规则。

错误示意：`mov w2,w0; bl c_multiply; add w0,w0,w2`，W2 可能被 C 函数覆盖，且嵌套调用还需保护 LR。

正确方案：使用 X19 跨调用保存原 a，同时保存并恢复调用者的旧 X19。

```asm
asm_multiply_add:
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    str x19, [sp, #16]
    mov w19, w0
    bl c_multiply
    add w0, w0, w19
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
```

```text
高地址
+-----------------------+ CFA = 入口 SP = 当前 SP+32
| 未使用 8B             | SP+24 = CFA-8
+-----------------------+
| 旧 X19（完整64位）    | SP+16 = CFA-16
+-----------------------+
| 旧 X30                | SP+8  = CFA-24
+-----------------------+
| 旧 X29                | SP+0  = CFA-32 ← SP、FP
+-----------------------+
低地址
```

保存 3 个 64 位寄存器需要 24B，为保持 16B 对齐分配 32B。写 W19 会清零 X19 高 32 位，因此必须保存恢复整个 X19，而不是仅 W19。

```text
调用入口     X19=0x1122334455667788   栈未保存
STR X19     X19=0x1122334455667788   栈=0x1122334455667788
MOV W19,W0  X19=0x0000000000000006   栈=0x1122334455667788
BL          W0=42，X19=6（ABI 保证）
ADD         W0=48
LDR X19     X19=0x1122334455667788   栈仍存旧数据
```

## 9. GCC 内联汇编基础

Basic ASM：`__asm__ volatile("nop");`

Extended ASM：

```c
__asm__ volatile(
    "汇编模板"
    : 输出操作数
    : 输入操作数
    : Clobber List
);
```

示例：

```c
int inline_add(int a, int b)
{
    int result;
    __asm__("add %w0, %w1, %w2"
            : "=r"(result)
            : "r"(a), "r"(b));
    return result;
}
```

```text
C 变量       操作数编号        一种寄存器分配
result ─────► %0 / %w0 ───────► W3
 a     ─────► %1 / %w1 ───────► W0
 b     ─────► %2 / %w2 ───────► W1
                         ADD W3,W0,W1
```

`%w0` 不等于固定 W0，它表示第 0 个操作数对应寄存器的 32 位形式；`%x0` 表示 64 位形式。编号先输出后输入。与独立汇编函数的 ABI 参数寄存器不同，内联汇编由 GCC 决定寄存器。如果参数已在合适寄存器中，不必额外 LDR/MOV；否则由编译器准备。

## 10. 操作数约束

| 约束 | 含义 |
|---|---|
| `r` | 通用寄存器 |
| `=r` | 只写输出 |
| `+r` | 读写操作数 |
| `=&r` | 提前写入输出（early clobber） |
| `i` | 编译时立即数，仍需满足指令编码范围 |
| `m` | 内存操作数，模板须适配寻址形式 |
| `0` | 与第 0 个输出绑定 |

### 10.1 读写约束与 BFI

```c
uint32_t inline_set_mode(uint32_t reg, uint32_t mode)
{
    __asm__("bfi %w0, %w1, #4, #2"
            : "+r"(reg) : "r"(mode));
    return reg;
}
```

```text
reg 原始  1010 1101 = AD
mode      0000 0001
               ││
               └┴──► 插入 bit 5:4
reg 结果  1001 1101 = 9D
```

BFI 需要保留目标寄存器其他位，因此不能使用只写 `=r`。

### 10.2 Early Clobber

```c
uint32_t result;
__asm__("mov %w0, #0\n\t"
        "add %w0, %w0, %w1\n\t"
        "add %w0, %w0, %w2"
        : "=&r"(result) : "r"(a), "r"(b));
```

```text
错误 =r：允许 result 与 a 重叠   正确 =&r：避免提前覆盖输入
W0=a=10                        W0=a=10
W1=b=20                        W1=b=20
MOV W0,#0 → a 丢失             MOV W2,#0 → 输入不变
ADD W0,W0,W0                   ADD W2,W2,W0
ADD W0,W0,W1 → 20              ADD W2,W2,W1 → 30
```

普通单条 ADD 允许目标和源重叠；多指令模板必须检查输出是否在输入使用完之前被覆盖。

### 10.3 立即数、内存、命名操作数

```c
// 立即数
__asm__("add %w0, %w1, %2" : "=r"(result) : "r"(a), "i"(5));
// 内存输入（AArch64 GNU GCC）
__asm__("ldr %w0, %1" : "=r"(result) : "m"(*p));
// 命名操作数
__asm__("add %w[out], %w[left], %w[right]"
        : [out] "=r"(result)
        : [left] "r"(a), [right] "r"(b));
```

`"r"(p)` 只说明指针数值是输入，不自动描述 `*p` 的访问；`"m"(*p)` 则描述对应内存依赖。若需要严格限定 LDR 可用的寻址形式，应采用适合目标指令的约束。

## 11. Clobber List 与 volatile

```c
// 固定临时寄存器
__asm__("add w9, %w1, %w1\n\tmov %w0, w9"
        : "=r"(result) : "r"(value) : "x9");
// 条件标志
__asm__("adds %w0, %w1, %w2"
        : "=r"(result) : "r"(a), "r"(b) : "cc");
// 未显式描述的内存写入
__asm__ volatile("str %w0, [%x1]"
                 : : "r"(value), "r"(p) : "memory");
```

| 机制 | 作用 | 不保证 |
|---|---|---|
| C volatile | 保留对应对象的必要访问 | 原子性、线程同步 |
| asm volatile | 保留具有执行意义的汇编 | 完全禁止重排 |
| memory clobber | 编译器层面的未知内存访问约束 | CPU 硬件排序 |
| cc clobber | 条件状态被改变 | 自动保存 NZCV |
| DMB | 硬件相关访存排序 | 通用锁语义 |
| DSB | 等待规定的操作完成 | 任意设备操作均完成 |
| ISB | 同步指令执行上下文 | 普通共享内存原子性 |

```c
static inline void memory_barrier(void)
{
    __asm__ volatile("dmb ish" : : : "memory");
}
```

```text
C 源码
   │ volatile + memory：编译器约束
   ▼
机器指令
   │ DMB ISH：相应作用域的硬件排序
   ▼
处理器执行
```

不应在内联汇编中随意修改 SP、RET 或执行编译器未知的 BL；复杂调用和异常入口优先使用独立 `.S`。

## 12. MRS/MSR 与系统寄存器

```text
通用寄存器 Xn ◄──── MRS ──── 系统寄存器
通用寄存器 Xn ───── MSR ───► 系统寄存器
```

| 寄存器 | 用途 |
|---|---|
| NZCV | 条件标志，bit31:28 |
| CurrentEL | 当前异常级别 |
| DAIF | 异常屏蔽 |
| SCTLR_EL1 | EL1 系统控制 |
| TTBR0_EL1 | 页表基址 |
| TCR_EL1 | 地址转换控制 |
| VBAR_EL1 | 异常向量基址 |
| ESR_EL1 | 异常原因 |
| ELR_EL1 | 异常返回地址 |

```c
static inline uint64_t read_nzcv(void)
{
    uint64_t v;
    __asm__ volatile("mrs %x0, nzcv" : "=r"(v));
    return v;
}
```

独立读取的是执行 MRS 当时的状态，不一定对应之前某条 C 比较。若需观察指定 CMP，应该把 CMP 和 MRS 放入同一个模板，声明 `cc`。

```text
CMP 10,20 → NZCV=1000 → MRS → 0x80000000
                              右移28并掩码 → 8
CMP 20,10 → NZCV=0010 → 2
CMP 10,10 → NZCV=0110 → 6
```

写入验证：先 MRS 保存旧 NZCV，再 MSR 写入新值，MRS 读取，最后 MSR 恢复旧值。完整实现见实验。使用 early clobber 防止旧状态、结果和输入发生不安全重叠。

### 12.1 异常级别与权限

```text
EL3  安全监控固件（若支持）
EL2  Hypervisor（若支持）
EL1  操作系统内核
EL0  普通用户程序 ← 当前 QEMU User Mode
```

当前可以实验 NZCV 的 MRS/MSR；不要在用户态直接访问 SCTLR_EL1、VBAR_EL1、TTBR0_EL1 等特权寄存器。指令能成功汇编并不意味着当前异常级别允许执行。

## 13. Lab 01-H：完整实验工程

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/01_arm64/mixed_assembly
cd labs/01_arm64/mixed_assembly
```

```text
mixed_assembly/
├── main.c
├── asm_func.S
├── asm_func.h
├── c_func.c
├── inline_asm.h
└── Makefile
```

### 13.1 asm_func.h

```c
#ifndef ASM_FUNC_H
#define ASM_FUNC_H
int asm_add(int a, int b);
int asm_call_c(int a, int b);
int asm_multiply_add(int a, int b);
int c_multiply(int a, int b);
#endif
```

### 13.2 asm_func.S

```asm
.text
.balign 4
.global asm_add
.type asm_add, %function
asm_add:
    .cfi_startproc
    add w0, w0, w1
    ret
    .cfi_endproc
.size asm_add, . - asm_add

.balign 4
.global asm_call_c
.type asm_call_c, %function
asm_call_c:
    .cfi_startproc
    stp x29, x30, [sp, #-16]!
    .cfi_def_cfa_offset 16
    .cfi_offset 29, -16
    .cfi_offset 30, -8
    mov x29, sp
    bl c_multiply
    ldp x29, x30, [sp], #16
    .cfi_restore 29
    .cfi_restore 30
    .cfi_def_cfa_offset 0
    ret
    .cfi_endproc
.size asm_call_c, . - asm_call_c

.balign 4
.global asm_multiply_add
.type asm_multiply_add, %function
asm_multiply_add:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset 29, -32
    .cfi_offset 30, -24
    mov x29, sp
    str x19, [sp, #16]
    .cfi_offset 19, -16
    mov w19, w0
    bl c_multiply
    add w0, w0, w19
    ldr x19, [sp, #16]
    .cfi_restore 19
    ldp x29, x30, [sp], #32
    .cfi_restore 29
    .cfi_restore 30
    .cfi_def_cfa_offset 0
    ret
    .cfi_endproc
.size asm_multiply_add, . - asm_multiply_add

.section .note.GNU-stack,"",%progbits
```

### 13.3 CFI 与 CFA

CFI（Call Frame Information）用于记录展开规则，使调试器能够从当前栈帧恢复调用者的寄存器。CFA（Canonical Frame Address）在本例等于函数入口 SP。

| 伪指令 | 意义 |
|---|---|
| `.cfi_startproc` | 开始函数的展开信息 |
| `.cfi_def_cfa_offset 32` | CFA = 当前 SP + 32（本例基址仍是 SP） |
| `.cfi_offset 30, -24` | 旧 LR 位于 CFA-24 |
| `.cfi_restore 19` | 恢复 X19 的初始展开规则 |
| `.cfi_endproc` | 结束函数的展开信息 |

CFI 不会替程序执行保存操作，必须与实际 STP、STR、LDR、LDP 一致。可用 `aarch64-linux-gnu-readelf --debug-dump=frames asm_func.o` 检查生成的展开记录。

### 13.4 c_func.c

```c
#include "asm_func.h"
int c_multiply(int a, int b)
{
    return a * b;
}
```

### 13.5 inline_asm.h

```c
#ifndef INLINE_ASM_H
#define INLINE_ASM_H
#include <stdint.h>

static inline int inline_add(int a, int b)
{
    int result;
    __asm__("add %w0, %w1, %w2"
            : "=r"(result) : "r"(a), "r"(b));
    return result;
}

static inline uint32_t inline_set_mode(uint32_t reg, uint32_t mode)
{
    __asm__("bfi %w0, %w1, #4, #2"
            : "+r"(reg) : "r"(mode));
    return reg;
}

static inline uint32_t inline_extract_mode(uint32_t reg)
{
    uint32_t result;
    __asm__("ubfx %w0, %w1, #4, #2"
            : "=r"(result) : "r"(reg));
    return result;
}

static inline uint32_t compare_flags(uint32_t a, uint32_t b)
{
    uint64_t flags;
    __asm__("cmp %w1, %w2\n\t"
            "mrs %x0, nzcv"
            : "=r"(flags) : "r"(a), "r"(b) : "cc");
    return (uint32_t)((flags >> 28) & 0x0FU);
}

static inline uint64_t write_read_nzcv(uint64_t value)
{
    uint64_t result, old;
    __asm__ volatile("mrs %x1, nzcv\n\t"
                     "msr nzcv, %x2\n\t"
                     "mrs %x0, nzcv\n\t"
                     "msr nzcv, %x1"
                     : "=&r"(result), "=&r"(old)
                     : "r"(value) : "cc");
    return result;
}

static inline void cpu_nop(void)
{
    __asm__ volatile("nop");
}

static inline void memory_barrier(void)
{
    __asm__ volatile("dmb ish" : : : "memory");
}
#endif
```

`static` 赋予头文件中的函数内部链接，避免多个翻译单元产生重复的外部定义。`inline` 允许但不强制展开；-O0 仍可能生成独立函数。内联汇编不是普通 C 有符号算术，本实验使用不溢出的参数以便与 C 结果比较。

### 13.6 main.c

```c
#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>
#include "asm_func.h"
#include "inline_asm.h"

static void print_flags(uint32_t flags)
{
    printf("N=%u Z=%u C=%u V=%u\n",
           (unsigned)((flags >> 3) & 1U),
           (unsigned)((flags >> 2) & 1U),
           (unsigned)((flags >> 1) & 1U),
           (unsigned)(flags & 1U));
}

int main(void)
{
    printf("asm_add = %d\n", asm_add(10, 20));
    printf("asm_call_c = %d\n", asm_call_c(6, 7));
    printf("asm_multiply_add = %d\n", asm_multiply_add(6, 7));
    printf("inline_add = %d\n", inline_add(100, 200));

    uint32_t ctrl = 0xAD;
    printf("Initial CTRL = 0x%02" PRIX32 "\n", ctrl);
    ctrl = inline_set_mode(ctrl, 1);
    printf("Modified CTRL = 0x%02" PRIX32 "\n", ctrl);
    printf("MODE = %" PRIu32 "\n", inline_extract_mode(ctrl));

    printf("Compare 10 and 20: ");
    print_flags(compare_flags(10, 20));
    printf("Compare 20 and 10: ");
    print_flags(compare_flags(20, 10));
    printf("Compare 10 and 10: ");
    print_flags(compare_flags(10, 10));

    uint64_t nzcv = write_read_nzcv(UINT64_C(0x60000000));
    printf("MSR/MRS NZCV = 0x%08" PRIX64 "\n", nzcv);
    cpu_nop();
    memory_barrier();
    return 0;
}
```

### 13.7 Makefile

命令行前使用 Tab，不是空格。

```makefile
CC := aarch64-linux-gnu-gcc
CFLAGS := -std=gnu11 -Wall -Wextra -g -O0
ASFLAGS := -g
LDFLAGS := -static
TARGET := main
C_SRCS := main.c c_func.c
ASM_SRCS := asm_func.S
OBJS := $(C_SRCS:.c=.o)
OBJS += $(ASM_SRCS:.S=.o)

.PHONY: all clean run disasm
all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@

%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

%.o: %.S
	$(CC) $(ASFLAGS) -MMD -MP -c $< -o $@

-include $(OBJS:.o=.d)

run: $(TARGET)
	qemu-aarch64 ./$(TARGET)

disasm: $(TARGET)
	aarch64-linux-gnu-objdump -d $(TARGET) > main.dis

clean:
	rm -f $(TARGET) $(OBJS) $(OBJS:.o=.d) main_O2 main.dis
```

| Makefile 语法 | 功能 |
|---|---|
| `$(C_SRCS:.c=.o)` | 后缀替换 |
| `+=` | 追加变量值 |
| `%.o: %.c` | C 文件模式规则 |
| `%.o: %.S` | 汇编文件模式规则 |
| `$<` | 第一个依赖 |
| `$@` | 当前目标 |
| `$^` | 全部普通依赖，去重 |
| `-MMD` | 生成用户头文件依赖 |
| `-MP` | 为依赖头文件生成空目标 |
| `-include` | 包含依赖文件，缺失时不报错 |
| `.PHONY` | 声明非文件目标 |

```text
main.c ────────► main.o ─────┐
c_func.c ──────► c_func.o ───┼─► GCC 链接 ─► main
asm_func.S ────► asm_func.o ─┘
头文件依赖 ────► .d 文件 ────► make 判断是否重新编译
```

## 14. 编译、运行、反汇编

```bash
make
make run
make disasm
```

理论输出：

```text
asm_add = 30
asm_call_c = 42
asm_multiply_add = 48
inline_add = 300
Initial CTRL = 0xAD
Modified CTRL = 0x9D
MODE = 1
Compare 10 and 20: N=1 Z=0 C=0 V=0
Compare 20 and 10: N=0 Z=0 C=1 V=0
Compare 10 and 10: N=0 Z=1 C=1 V=0
MSR/MRS NZCV = 0x60000000
```

```bash
aarch64-linux-gnu-gcc -Wall -Wextra -g -O2 -static \
    main.c c_func.c asm_func.S -o main_O2
for f in asm_add asm_call_c asm_multiply_add c_multiply; do
    aarch64-linux-gnu-objdump -d --disassemble="$f" main
    aarch64-linux-gnu-objdump -d --disassemble="$f" main_O2
done
```

| 对比 | -O0 | -O2 |
|---|---|---|
| asm_add | 手写 ADD/RET | 相同算法 |
| asm_call_c | 手写栈帧 | 相同算法 |
| c_multiply | 通常分配栈帧 | 可能 MUL/RET |
| inline_add | 可能为独立函数 | 可能内联到 main |

实际链接地址、寄存器分配和 C 函数指令以本机输出为准。

## 15. GDB 完整调试实验

终端一：`qemu-aarch64 -g 1234 ./main`；终端二：`gdb-multiarch ./main`。

```gdb
set architecture aarch64
target remote localhost:1234
break *asm_add
continue
info registers x0 x1 x30 sp pc
disassemble asm_add
display/i $pc
si
p/d (int)$x0
si
```

断点在第一条指令之前；入口低 32 位参数为 10 和 20，ADD 后 W0=30，RET 后回到调用者。BL 已经由调用者执行。

### 15.1 验证嵌套调用的栈帧

```gdb
break *asm_call_c
continue
set $old_sp = $sp
set $old_lr = $x30
set $old_fp = $x29
info registers sp x29 x30 x0 x1 pc
si
p/d $old_sp - $sp
x/2gx $sp
p *(unsigned long *)$sp == $old_fp
p *(unsigned long *)($sp + 8) == $old_lr
si
x/i $pc
p/x $x30
si
info registers x30 sp pc
x/gx $old_sp - 8
p/x $old_lr
bt
frame 1
info frame
frame 0
finish
p/d (int)$x0
x/i $pc
si
p $sp == $old_sp
p $x29 == $old_fp
p $x30 == $old_lr
si
```

预期：STP 后 SP 减少 16；栈中前两个 64 位数分别是旧 FP 和 LR；BL 后 LR 变化而旧值仍在栈上；C 返回 W0=42；LDP 后三个寄存器恢复。若 `finish` 因断点或调试信息而停在其他位置，先用 `x/i $pc` 确认，再执行相应指令。

### 15.2 验证 X19 的完整保存与恢复

```gdb
break *asm_multiply_add
continue
set $old_sp = $sp
set $old_x19 = $x19
# 可选测试：人为修改 X19；记住调用者真正的值
set $real_x19 = $x19
set $x19 = 0x1122334455667788
set $old_x19 = $x19
si
si
si
x/gx $sp+16
si
p/x $x19
finish
p/x $x19
p $x19 == $old_x19
p $sp == $old_sp
p/d (int)$x0
# 若使用了可选测试，在继续执行调用者之前恢复原值
set $x19 = $real_x19
```

如果不希望修改目标状态，跳过可选测试的三条 `set` 和最后恢复指令，直接验证进入函数时的原值。人为修改调用者保存数据可能导致后续程序异常；更稳妥的做法是仅观察或另启一次测试。理论结果 W0=48，X19 保存值与返回值相等，SP 恢复。

### 15.3 查看内联汇编

```gdb
disassemble inline_add
break *inline_add
continue
```

以上适用于仍有独立符号的 -O0 版本。若已经执行完该调用，需要重新启动 QEMU 与 GDB；-O2 若无独立符号，使用 `disassemble /s main` 找出 ADD、BFI、UBFX、CMP、MRS 等指令，在实际地址设置断点。不要复用其他程序的地址。

### 15.4 常用 GDB 命令速查

| 命令 | 用途 |
|---|---|
| `break *asm_add` | 在函数机器指令入口暂停 |
| `break main.c:20` | 源码行断点 |
| `tbreak *地址` | 一次性断点 |
| `info breakpoints` | 断点列表 |
| `delete 1` | 删除编号为 1 的断点 |
| `continue` / `c` | 继续运行 |
| `si` / `stepi` | 机器指令级单步进入 |
| `ni` / `nexti` | 机器指令级单步跨过调用 |
| `s` / `step` | 源码级单步进入 |
| `n` / `next` | 源码级单步跨过 |
| `finish` | 执行至当前选中栈帧返回 |
| `info registers sp x29 x30` | 查看指定寄存器 |
| `info address asm_add` | 查看符号地址 |
| `info functions asm_` | 按正则查找函数 |
| `disassemble /r asm_add` | 反汇编与机器码 |
| `disassemble /s main` | 源码与汇编对照 |
| `x/i $pc` | 当前待执行指令 |
| `x/5i $pc` | 连续五条指令 |
| `x/2gx $sp` | 两个 64 位十六进制内存值 |
| `p/x $x30` | 十六进制 LR |
| `p/d (int)$x0` | 有符号 32 位返回值 |
| `set $old_lr = $x30` | 保存至 GDB 便利变量 |
| `set $x19 = 6` | 修改目标寄存器 |
| `bt` | 调用栈回溯 |
| `frame 1` | 选择上一层栈帧 |
| `info frame` | 所选栈帧详细信息 |
| `info args` / `info locals` | 参数/局部变量 |
| `display/i $pc` | 自动显示当前指令 |
| `info display` / `undisplay 1` | 查看/取消自动显示 |

`x/nfu address` 参数拆解：

```text
x / 2 g x  $sp
│   │ │ │   └─ 起始地址
│   │ │ └───── 十六进制格式
│   │ └─────── 8 字节单位（giant word）
│   └───────── 读取两个单位
└───────────── examine 内存
总计读取 16 字节
```

格式：x 十六进制、d 有符号十进制、u 无符号十进制、t 二进制、i 指令、s 字符串；大小：b=1、h=2、w=4、g=8 字节。`x/2gx` 和 `x/2xg` 都可使用。`p/x $x30` 查看寄存器数值，`x/gx $x30` 则将它作为地址读取内存，二者不同。

## 16. 裸机 start.S 预习

```text
Linux 用户程序：加载 ELF → _start → C runtime → main → exit
裸机程序：启动环境 → 自定义 _start → 初始化 SP/数据 → kernel_main → UART
```

以下是教学框架，不是已适配完整 QEMU virt 的可运行程序：

```asm
.section .text.boot, "ax"
.global _start
_start:
    ldr x0, =__stack_top
    mov sp, x0
    ldr x0, =__bss_start
    ldr x1, =__bss_end
.Lclear_bss:
    cmp x0, x1
    b.hs .Lbss_done
    strb wzr, [x0], #1
    b .Lclear_bss
.Lbss_done:
    bl kernel_main
.Lhang:
    wfe
    b .Lhang
.ltorg
```

```c
void kernel_main(void)
{
    for (;;) { }
}
```

```text
__bss_start                              __bss_end
     │                                       │
     ▼                                       ▼
     [ byte ][ byte ][ byte ] ... [ byte ]   尾后地址
       X0 ────► 每次 STRB 写零并增加 1
     X0 >= X1 时停止，不越界写入
```

`ldr x0, =__stack_top` 是 GNU 汇编器加载地址/常量的伪指令，不是解引用该地址；链接脚本负责提供符号。`b.hs` 是无符号大于等于。进入 C 之前必须满足 ABI 栈对齐要求，并依据加载环境处理数据段、BSS、异常级别、多核及其他初始化。下一章正式使用 QEMU System Mode。

## 17. 常见问题与排查

| 问题 | 排查方向 |
|---|---|
| undefined reference to asm_add | 检查 `.global`、拼写和链接命令是否包含 asm_func.o |
| 返回地址错误或循环在 RET 附近 | 检查嵌套 BL 前是否保存原 LR |
| 调用后变量异常 | 检查 X19–X29 保存恢复，以及是否依赖调用者保存寄存器 |
| SP 不对齐 | 栈帧分配是否符合 16B 对齐要求 |
| 内联汇编结果在 -O2 错误 | 检查输入输出、early clobber、cc、memory |
| C++ 调用时符号找不到 | C++ 名字修饰；共享头文件需适当使用 extern "C" |
| GDB bt 不能回溯 | 检查调试信息、CFI 与实际栈操作是否一致 |
| 找不到 inline_add | 可能已经内联，检查 main 的反汇编 |
| 用户态执行系统寄存器指令失败 | 检查 EL0 权限，而不是只检查汇编语法 |
| make 修改头文件后不重新编译 | 检查 .d 文件生成与 -include |

## 18. 实验验收与知识总结

- [x] 创建多文件工程
- [x] C 调用 asm_add
- [x] nm 符号检查
- [x] readelf/objdump 重定位检查
- [x] 汇编调用 c_multiply
- [x] SP/FP/LR 保存恢复
- [x] X19 保存恢复
- [x] =r、+r、=&r 理解
- [x] BFI/UBFX 内联汇编
- [x] CMP/MRS NZCV
- [x] MSR 写入恢复 NZCV
- [x] -O0/-O2 对比
- [x] start.S 启动流程

以上勾选状态来自上一节用户完成的实验清单，不代表本文作者已独立复现所有结果。第一章下一节为 01-I 综合实验与面试题总结。

核心结论：独立汇编函数遵循 ABI，内联汇编遵循编译器约束；手写汇编需要对调用链和栈帧负责；特权系统寄存器的访问取决于异常级别；编译器屏障与硬件屏障不可混淆。

## 19. 思考题与面试题

1. 为什么 C 能够调用汇编函数？
2. `.s` 与 `.S` 的区别是什么？
3. 汇编伪指令和机器指令有什么区别？
4. `.global` 有什么作用？
5. `.type` 与 `.size` 有什么作用？
6. 为什么汇编调用 C 时需要考虑保护 X30？
7. 为什么 asm_add 可以不建立栈帧？
8. 为什么不能依赖 W2 保存跨调用的数据？
9. 为什么使用 W19 也需要保存完整 X19？
10. 为什么 24 字节有效保存空间通常要分配 32 字节栈帧？
11. CFI、CFA 是什么？
12. `%w0` 是否固定指 W0？
13. `r`、`=r`、`+r` 有什么区别？
14. 什么情况下使用 `=&r`？
15. 为什么 BFI 目标需要读写约束？
16. Clobber List 有什么作用？
17. 为什么 ADDS 需要描述 `cc`？
18. `memory` 是否自动生成硬件屏障？
19. 两种 volatile 有什么区别？
20. MRS 和 MSR 方向如何区分？
21. 为什么 CMP 和 MRS 放在同一模板？
22. 为什么用户态不能随意访问 SCTLR_EL1？
23. 为什么 -O2 可能没有 inline_add 符号？
24. 裸机为什么先初始化 SP 再调用 C？
25. Makefile 如何分别编译 C 和汇编？
26. `ldr x0, =symbol` 与 `ldr x0, [x1]` 有什么区别？
27. 为什么 GDB 的 `p/x $x30` 和 `x/gx $x30` 不一样？

## 20. 参考答案

1. 两者最终均为机器代码，通过符号链接和共同 ABI 进行调用。
2. `.S` 默认经过 CPP，`.s` 默认直接汇编。
3. 前者指导汇编器组织代码数据与元信息，后者由处理器执行。
4. 将符号设为全局绑定，使其他目标文件可以通过链接引用。
5. 指定 ELF 符号类型与大小。
6. BL 会覆盖 LR，必须保护自己的原返回地址以便正确返回。
7. 它是无需栈上数据且不修改被调用者保存寄存器的叶子函数。
8. W2 属于调用者保存寄存器，被调用函数有权覆盖它。
9. 写 W19 会改变整个 X19，ABI 要求保留完整 64 位。
10. 公共调用接口 SP 需满足 16 字节对齐。
11. CFI 是调用帧展开规则，CFA 是规范帧地址；本例 CFA 等于入口 SP。
12. 不是，它是第 0 个内联汇编操作数对应的 32 位寄存器形式。
13. 分别是通用寄存器约束、只写输出和读写约束。
14. 输出在其他输入使用完之前可能被修改时，防止不安全重叠。
15. BFI 保留目标的其他位，因此需要读取旧值。
16. 描述未通过显式输出操作数说明的额外寄存器、状态、内存影响。
17. ADDS 改变 NZCV，编译器需要知道条件状态变化。
18. 不会，硬件排序需要适当 CPU 指令或平台接口。
19. C volatile 约束对象访问，asm volatile 约束汇编语句的保留，两者都不是线程同步机制。
20. MRS：系统寄存器到通用寄存器；MSR：反方向。
21. 避免中间编译生成的指令覆盖 CMP 产生的标志。
22. 访问系统寄存器受当前异常级别与控制配置限制。
23. 编译器可以将其函数体展开到调用点，不必保留独立实现。
24. C 函数可能需要栈保存 LR、参数、局部变量以及被调用者保存寄存器。
25. 通过不同模式规则生成 .o，再统一链接所有目标文件。
26. 前者是加载常量或符号地址的汇编伪指令，后者从 X1 指向的内存读取 8 字节。
27. p 直接打印寄存器数值，x 将表达式解释为内存地址后读取数据。
