# Chapter 01-I：ARM64 综合实验与面试题总结

> Embedded-Edge-Gateway · 第一章综合讲义
>
> 环境：Ubuntu、AArch64 GNU 交叉工具链、QEMU User Mode、GDB multiarch。本文使用普通 RAM 模拟设备状态，不直接访问真实 MMIO。实验输出均为预期值，用户实际运行日志尚不完整。

## 1. 学习目标与项目架构

将编译链接、AAPCS64、栈帧、NZCV、数组寻址、位运算、内联汇编和 GDB 串联起来，实现温度采样统计模块。温度以实际值乘 10 的有符号整数表示，例如 -1.0 ℃ 表示 -10。异常定义为严格大于阈值（不是大于等于）。

```mermaid
flowchart TD
    A[main: 采样数组] --> B[sensor_process: 参数检查和状态控制]
    B --> C[asm_sum]
    B --> D[asm_min]
    B --> E[asm_max]
    B --> F[asm_abnormal_bitmap]
    F --> G[count_bits]
    C --> H[SensorResult]
    D --> H
    E --> H
    G --> H
    B --> I[bitops: RMW 状态更新]
    I --> H
    H --> J[main: 输出报告]
    A --> K[asm_range: 嵌套调用实验]
    K --> E
    K --> D
```

| 已学知识 | 本实验应用 |
|---|---|
| 编译与 ELF | 多文件编译、符号解析与重定位 |
| AAPCS64 | C 与汇编之间传参、返回值 |
| 栈帧 | asm_range 保存 FP、LR、X19–21 |
| NZCV | CMP、CSEL、SUBS、条件跳转 |
| 内存寻址 | LDRSW 后变址遍历数组 |
| 位运算 | 异常位图、状态掩码 |
| 内联汇编 | ORR、BIC 与 +r 约束 |
| GDB | 验证内存、参数、栈和寄存器 |

## 2. 实验目录与数据设计

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/01_arm64/sensor_demo
cd labs/01_arm64/sensor_demo
```

```text
sensor_demo/
├── main.c          # 输入与报告
├── sensor.c        # 参数校验和流程控制
├── sensor.h        # 数据结构及公共接口
├── sensor_asm.S    # 五个完整汇编函数
├── sensor_asm.h    # 汇编函数声明
├── bitops.h        # 内联汇编与 RMW
└── Makefile        # 混合编译规则
```

原始数据：`{253,261,248,385,270,264,412,257}`，阈值 350。

```text
地址增长方向 ──────────────────────────────────────────────────────►
地址  1000  1004  1008  100C  1010  1014  1018  101C  1020
      ┌─────┬─────┬─────┬─────┬─────┬─────┬─────┬─────┐
数据  │ 253 │ 261 │ 248 │ 385 │ 270 │ 264 │ 412 │ 257 │ 尾后地址
      └─────┴─────┴─────┴─────┴─────┴─────┴─────┴─────┘
下标     0     1     2     3     4     5     6     7
                          ↑                 ↑
                        异常              异常
```

地址仅用于教学，实际地址由 GDB 确认。每个 int32_t 占 4 字节；数组占 32 字节。

### 2.1 异常位图

```text
bit       7 6 5 4 3 2 1 0
异常      0 1 0 0 1 0 0 0
            ↑     ↑
          412   385
bitmap = (1U << 6) | (1U << 3) = 0x48
```

32 位位图最多容纳 32 个采样点。下标必须在 0–31 范围内。异常位图记录异常位置，设备状态寄存器记录处理状态，二者不是同一变量。

### 2.2 状态寄存器

| 位 | 名称 | 含义 |
|---|---|---|
| 0 | READY | 准备完成 |
| 1 | RUNNING | 处理中 |
| 2 | DATA_VALID | 结果有效 |
| 3 | ALARM | 有异常采样 |
| 4 | ERROR | 参数错误或处理失败 |
| 31:5 | Reserved | 本实验未使用 |

```text
READY           RUNNING        DATA_VALID     ALARM
00000001 ─────► 00000011 ─────► 00000101 ─────► 00001101
 0x01             0x03            0x05           0x0D

非法参数：READY + ERROR = 00010001 = 0x11
```

ALARM 不等于 ERROR：数据异常仍可正常完成统计。由于本例为单线程 RAM 模型，中间状态允许短暂出现；真实并发设备需另行设计同步协议。

## 3. 完整头文件

### 3.1 sensor.h

```c
#ifndef SENSOR_H
#define SENSOR_H
#include <stdint.h>
#include <stddef.h>
#define SENSOR_READY       (1U << 0)
#define SENSOR_RUNNING     (1U << 1)
#define SENSOR_DATA_VALID  (1U << 2)
#define SENSOR_ALARM       (1U << 3)
#define SENSOR_ERROR       (1U << 4)
#define SENSOR_MAX_SAMPLES 32U

typedef struct {
    int64_t sum;
    int32_t average;
    int32_t min;
    int32_t max;
    uint32_t count;
    uint32_t abnormal_count;
    uint32_t abnormal_bitmap;
    uint32_t status;
} SensorResult;

extern volatile uint32_t sensor_status;
int sensor_process(const int32_t *samples, size_t count,
                   int32_t threshold, SensorResult *result);
#endif
```

`extern` 声明全局变量，定义只在 sensor.c 中出现一次；const 限制通过 samples 修改采样对象；size_t 在当前 LP64 ABI 中为 64 位；result 传递地址，允许函数写回结果。

### 3.2 sensor_asm.h（已修正 signedness）

```c
#ifndef SENSOR_ASM_H
#define SENSOR_ASM_H
#include <stdint.h>
#include <stddef.h>
int64_t asm_sum(const int32_t *samples, size_t count);
int32_t asm_min(const int32_t *samples, size_t count);
int32_t asm_max(const int32_t *samples, size_t count);
uint32_t asm_abnormal_bitmap(const int32_t *samples, size_t count,
                             int32_t threshold);
int64_t asm_range(const int32_t *samples, size_t count);
#endif
```

接口前置条件：min/max/range 要求 count>0；bitmap 要求 count<=32；非空输入必须指向至少 count 个有效元素。统一由 sensor_process 校验，直接调用这些汇编函数时调用者也要满足条件。本项目 count<=32，64 位累加不会溢出。

## 4. 结构体内存布局

```text
低地址  Base
        ┌────────────────────────────┐
 +0     │ sum             int64_t  8B │
        ├────────────────────────────┤
 +8     │ average         int32_t  4B │
 +12    │ min             int32_t  4B │
 +16    │ max             int32_t  4B │
 +20    │ count          uint32_t  4B │
 +24    │ abnormal_count uint32_t  4B │
 +28    │ abnormal_bitmap uint32_t 4B │
 +32    │ status         uint32_t  4B │
 +36    │ padding                  4B │
        └────────────────────────────┘
高地址  Base+40（尾后）
```

有效成员共 36 字节，结构体对齐要求为 8 字节，因此尾部填充 4 字节，预期 sizeof=40。不能把填充字节当作协议数据。GDB `ptype /o SensorResult`、C `offsetof(SensorResult, status)` 可验证。

C 表达式 `result->abnormal_bitmap` 对应首地址加 28 字节，假设 X19 保存 result，返回值在 W0，则 `str w0,[x19,#28]`。sum 为 64 位，使用 `str x0,[x19]`。

## 5. 完整 sensor_asm.S

以下代码可以直接保存为一个文件，无需分段拼接。为便于 GDB 回溯，所有函数都提供 CFI 边界。

```asm
.text
.balign 4
.global asm_sum
.type asm_sum, %function
asm_sum:
    .cfi_startproc
    mov x2, #0
    cbz x1, .Lsum_done
.Lsum_loop:
    ldrsw x3, [x0], #4
    add x2, x2, x3
    subs x1, x1, #1
    b.ne .Lsum_loop
.Lsum_done:
    mov x0, x2
    ret
    .cfi_endproc
.size asm_sum, . - asm_sum

.balign 4
.global asm_max
.type asm_max, %function
asm_max:
    .cfi_startproc
    ldr w2, [x0], #4
    subs x1, x1, #1
    b.eq .Lmax_done
.Lmax_loop:
    ldr w3, [x0], #4
    cmp w3, w2
    csel w2, w3, w2, gt
    subs x1, x1, #1
    b.ne .Lmax_loop
.Lmax_done:
    mov w0, w2
    ret
    .cfi_endproc
.size asm_max, . - asm_max

.balign 4
.global asm_min
.type asm_min, %function
asm_min:
    .cfi_startproc
    ldr w2, [x0], #4
    subs x1, x1, #1
    b.eq .Lmin_done
.Lmin_loop:
    ldr w3, [x0], #4
    cmp w3, w2
    csel w2, w3, w2, lt
    subs x1, x1, #1
    b.ne .Lmin_loop
.Lmin_done:
    mov w0, w2
    ret
    .cfi_endproc
.size asm_min, . - asm_min

.balign 4
.global asm_abnormal_bitmap
.type asm_abnormal_bitmap, %function
asm_abnormal_bitmap:
    .cfi_startproc
    mov w3, #0
    mov w4, #0
    cbz x1, .Lbitmap_done
.Lbitmap_loop:
    ldr w5, [x0], #4
    cmp w5, w2
    b.le .Lbitmap_next
    mov w6, #1
    lsl w6, w6, w4
    orr w3, w3, w6
.Lbitmap_next:
    add w4, w4, #1
    subs x1, x1, #1
    b.ne .Lbitmap_loop
.Lbitmap_done:
    mov w0, w3
    ret
    .cfi_endproc
.size asm_abnormal_bitmap, . - asm_abnormal_bitmap

.balign 4
.global asm_range
.type asm_range, %function
asm_range:
    .cfi_startproc
    stp x29, x30, [sp, #-48]!
    .cfi_def_cfa_offset 48
    .cfi_offset 29, -48
    .cfi_offset 30, -40
    mov x29, sp
    stp x19, x20, [sp, #16]
    .cfi_offset 19, -32
    .cfi_offset 20, -24
    str x21, [sp, #32]
    .cfi_offset 21, -16
    mov x19, x0
    mov x20, x1
    bl asm_max
    sxtw x21, w0
    mov x0, x19
    mov x1, x20
    bl asm_min
    sxtw x0, w0
    sub x0, x21, x0
    ldr x21, [sp, #32]
    .cfi_restore 21
    ldp x19, x20, [sp, #16]
    .cfi_restore 19
    .cfi_restore 20
    ldp x29, x30, [sp], #48
    .cfi_restore 29
    .cfi_restore 30
    .cfi_def_cfa_offset 0
    ret
    .cfi_endproc
.size asm_range, . - asm_range

.section .note.GNU-stack,"",%progbits
```

## 6. asm_sum：指针推进与符号扩展

对应 C 语言：

```c
int64_t sum_array(const int32_t *samples, size_t count)
{
    int64_t sum = 0;
    for (size_t i = 0; i < count; ++i)
        sum += samples[i];
    return sum;
}
```

| 寄存器 | 用途 |
|---|---|
| X0 | 数组指针，最后保存返回值 |
| X1 | 剩余元素数量 |
| X2 | 64 位累加器 |
| X3 | 符号扩展后的元素 |

逐条指令：`mov x2,#0` 初始化；`cbz x1` 处理零元素；`ldrsw` 读取四字节、符号扩展并推进指针；`add` 累加不改 NZCV；`subs` 更新剩余数量及 NZCV；`b.ne` 在 Z=0 时继续；`mov x0,x2` 返回总和。

```text
初始: X0=1000 X1=8 X2=0 X3=未知

LDRSW X3,[X0],#4
  RAM[1000..1003] ──► X3=253
  X0=1004（后变址）
  X1=8，X2=0

ADD X2,X2,X3
  X2=253，X0=1004，X1=8

SUBS X1,X1,#1
  X1=7，NZCV=0010（Z=0）

B.NE .Lsum_loop
  PC 回到 LDRSW，X0 已指向下一个元素
```

| 下标 | 读地址 | X3 | X0 更新后 | X2 累计 | X1 剩余 |
|---:|---|---:|---|---:|---:|
| 0 | 1000 | 253 | 1004 | 253 | 7 |
| 1 | 1004 | 261 | 1008 | 514 | 6 |
| 2 | 1008 | 248 | 100C | 762 | 5 |
| 3 | 100C | 385 | 1010 | 1147 | 4 |
| 4 | 1010 | 270 | 1014 | 1417 | 3 |
| 5 | 1014 | 264 | 1018 | 1681 | 2 |
| 6 | 1018 | 412 | 101C | 2093 | 1 |
| 7 | 101C | 257 | 1020 | 2350 | 0 |

最后一次 SUBS 得到 NZCV=0110，B.NE 不跳转。指针到达尾后地址，但不会再解引用。

### 6.1 LDR 与 LDRSW 的区别

```text
内存 int32_t -10 = FFFFFFF6
小端字节顺序：F6 FF FF FF
              ┌───────────────┴───────────────┐
LDR W3       ▼                               ▼ LDRSW X3
X3 = 00000000 FFFFFFF6           X3 = FFFFFFFF FFFFFFF6
     高32位清零                       符号扩展
     4294967286                       -10 (int64_t)
```

也可用 `ldr w3,[x0],#4` 后接 `sxtw x3,w3`。在本例中 LDRSW 更直接。

### 6.2 实际遇到的编译警告：-Wpointer-sign

用户日志：

```text
sensor.c:69:17: warning: pointer targets in passing argument 1 of ‘asm_sum’ differ in signedness [-Wpointer-sign]
expected ‘const uint32_t *’ but argument is of type ‘const int32_t *’
```

错误声明与修正：

```diff
- uint64_t asm_sum(const uint32_t *samples, size_t count);
+ int64_t asm_sum(const int32_t *samples, size_t count);
```

指针位宽相同不代表指向的类型相同。温度可能为负，输入、返回值、结构体字段和汇编扩展语义必须一致。不能仅用强制转换掩盖问题。若汇编已经使用 LDRSW，不必修改其实现。

```bash
make clean
make
make run
```

负数测试 `{-30,-10,-20}` 应得到 sum=-60，average=-20，min=-30，max=-10，range=20。该警告来自用户实际编译日志；修复后的运行结果尚未收到。

## 7. asm_max 与 asm_min：条件选择

```c
int32_t max_array(const int32_t *p, size_t n)
{
    int32_t max = p[0];
    for (size_t i = 1; i < n; ++i)
        if (p[i] > max) max = p[i];
    return max;
}
```

不能用 0 初始化最大值，否则全负数输入会错误；最小值同理。首元素初始化后只需处理 n-1 个元素，count=1 时直接返回。

```text
W3=385（新元素）       W2=261（旧最大值）
            └────────┬────────┘
                CMP W3,W2
                NZCV=0010
                     │
          CSEL W2,W3,W2,GT
        GT: Z=0 且 N=V → 选择 W3
                     ▼
                  W2=385
```

CSEL 不更新 NZCV，不需要为每次最大值更新单独跳转。min 使用 LT（N!=V）。HI/LO 是无符号条件，不适合温度。循环末尾 SUBS 覆盖比较标志，使 B.NE 根据剩余数量决定是否循环。

| 元素 | 当前最小 | 当前最大 |
|---:|---:|---:|
| 253 | 253 | 253 |
| 261 | 253 | 261 |
| 248 | 248 | 261 |
| 385 | 248 | 385 |
| 270 | 248 | 385 |
| 264 | 248 | 385 |
| 412 | 248 | 412 |
| 257 | 248 | 412 |

## 8. asm_abnormal_bitmap：动态位移与条件跳转

对应 C：

```c
uint32_t abnormal_bitmap(const int32_t *p, size_t n, int32_t threshold)
{
    uint32_t bitmap = 0;
    for (size_t i = 0; i < n; ++i)
        if (p[i] > threshold) bitmap |= UINT32_C(1) << i;
    return bitmap;
}
```

| 寄存器 | 含义 |
|---|---|
| X0 | 当前指针 |
| X1 | 剩余数量 |
| W2 | 有符号阈值 |
| W3 | 异常位图 |
| W4 | 下标 |
| W5 | 当前采样 |
| W6 | 位掩码 |

```mermaid
flowchart TD
    A[初始化 bitmap=0 i=0] --> B{count 为零?}
    B -- 是 --> H[返回 bitmap]
    B -- 否 --> C[LDR 读取元素并推进指针]
    C --> D{CMP: 元素大于阈值?}
    D -- 是 --> E[LSL 生成 1 左移 i 的掩码]
    E --> F[ORR 更新 bitmap]
    D -- 否 --> G[下标加一 剩余数量减一]
    F --> G
    G --> B
```

动态移位 `lsl w6,w6,w4` 是 LSLV 的别名，32 位移位数量取低 5 位；而 C 中移位 32 位属于未定义行为。因此必须限制 count<=32。

```text
i=3: CMP 385,350 -> NZCV=0010 -> B.LE 不跳转
MOV W6,#1       00000001
LSL W6,W6,W4    00001000
ORR W3,W3,W6    00001000

i=6: 掩码       01000000
旧 bitmap        00001000
ORR              01001000 = 0x48
```

| 下标 | 数据 | bitmap |
|---:|---:|---|
| 0 | 253 | 0x00 |
| 1 | 261 | 0x00 |
| 2 | 248 | 0x00 |
| 3 | 385 | 0x08 |
| 4 | 270 | 0x08 |
| 5 | 264 | 0x08 |
| 6 | 412 | 0x48 |
| 7 | 257 | 0x48 |

## 9. asm_range：嵌套调用与 48 字节栈帧

C 等价逻辑：先调用 max，再调用 min，最后以 int64_t 计算差。原始参数 X0/X1 和最大值必须跨调用保存；X19/X20/X21 属于 callee-saved，当前函数修改它们之前也必须保存原值。

假设入口 SP=0x1000、FP=0x1100、LR=0x2004，以下地址仅为教学示例。

```text
阶段 A：刚进入，尚未分配
高地址
┌──────────────────────┐
│ caller 栈帧          │
└──────────────────────┘ 0x1000 ← SP
低地址

阶段 B：STP FP,LR,[SP,#-48]!
高地址
0x1000 ─────────────────── 旧 SP / CFA
0x0FF8 │ 未使用           │
0x0FF0 │ 尚未保存 X21     │
0x0FE8 │ 尚未保存 X20     │
0x0FE0 │ 尚未保存 X19     │
0x0FD8 │ 旧 LR=0x2004     │
0x0FD0 │ 旧 FP=0x1100     │ ← SP
       └──────────────────┘
低地址

阶段 C：MOV FP,SP；STP X19,X20；STR X21
高地址
0x1000 ─────────────────── CFA = SP+48
0x0FF8 │ 填充 8B          │ +40
0x0FF0 │ 旧 X21           │ +32
0x0FE8 │ 旧 X20           │ +24
0x0FE0 │ 旧 X19           │ +16
0x0FD8 │ 旧 LR            │ +8
0x0FD0 │ 旧 FP            │ +0 ← SP/FP
       └──────────────────┘
低地址
```

保存 5 个 64 位寄存器需要 40 字节；分配 48 字节保证 16 字节对齐。栈中的旧 X19–21 与 CPU 中随后写入的新值不是同一份数据。

```text
阶段 D：第一次 BL asm_max
CPU: X19=原数组地址 X20=8 X30=第一次 BL 的下一条地址
栈: 旧 LR=0x2004 仍在 0x0FD8
asm_max 是叶子函数，不新增栈帧。
返回后 W0=412；SXTW X21,W0 -> X21=412

阶段 E：恢复参数，第二次 BL asm_min
MOV X0,X19 / MOV X1,X20
CPU: X0=原数组地址 X1=8 X21=412
BL 更新 X30，但栈中旧 LR 不变。
返回后 W0=248；SXTW X0,W0 -> X0=248
SUB X0,X21,X0 -> X0=164

阶段 F：恢复
LDR X21,[SP,#32]      恢复旧 X21
LDP X19,X20,[SP,#16]  恢复旧 X19/X20
LDP X29,X30,[SP],#48  恢复旧 FP/LR，SP=0x1000
RET                   返回原调用者，X0=164
```

| 阶段 | SP | X19 | X20 | X21 | X0 |
|---|---|---|---|---|---|
| 入口 | 1000 | 旧值 | 旧值 | 旧值 | 数组地址 |
| 保存完成 | 0FD0 | 旧值 | 旧值 | 旧值 | 数组地址 |
| 参数复制 | 0FD0 | 数组地址 | 8 | 旧值 | 数组地址 |
| max 返回且扩展 | 0FD0 | 数组地址 | 8 | 412 | 412 |
| min 调用前 | 0FD0 | 数组地址 | 8 | 412 | 数组地址 |
| min 返回 | 0FD0 | 数组地址 | 8 | 412 | 248 |
| SUB 后 | 0FD0 | 数组地址 | 8 | 412 | 164 |
| 恢复并返回 | 1000 | 旧值 | 旧值 | 旧值 | 164 |

为什么使用 SXTW？最大值与最小值可能为负；差值可能超过 INT32_MAX，例如 INT32_MAX - INT32_MIN = 4294967295，所以必须先扩展再做 64 位减法。

### 9.1 CFI 与 CFA

CFA 在本函数中为入口 SP，即分配后 SP+48。`.cfi_offset 30,-40` 表示旧 LR 位于 CFA-40，也就是 SP+8。`.cfi_restore` 描述恢复后的展开规则，而不是实际执行加载。CFI 供 GDB 和展开器使用，不替代 STP/LDP。

| 保存寄存器 | 相对 SP | 相对 CFA |
|---|---:|---:|
| X29 | 0 | -48 |
| X30 | 8 | -40 |
| X19 | 16 | -32 |
| X20 | 24 | -24 |
| X21 | 32 | -16 |

## 10. bitops.h：内联汇编及 RMW

```c
#ifndef BITOPS_H
#define BITOPS_H
#include <stdint.h>
static inline uint32_t bit_set(uint32_t value, uint32_t mask)
{
    __asm__("orr %w0, %w0, %w1" : "+r"(value) : "r"(mask));
    return value;
}
static inline uint32_t bit_clear(uint32_t value, uint32_t mask)
{
    __asm__("bic %w0, %w0, %w1" : "+r"(value) : "r"(mask));
    return value;
}
static inline void reg_set_bits(volatile uint32_t *reg, uint32_t mask)
{
    uint32_t value = *reg;
    value = bit_set(value, mask);
    *reg = value;
}
static inline void reg_clear_bits(volatile uint32_t *reg, uint32_t mask)
{
    uint32_t value = *reg;
    value = bit_clear(value, mask);
    *reg = value;
}
#endif
```

```text
RAM 状态 0x01 ──LDR──► CPU value=0x01
                            │ ORR mask=0x02
RAM 仍为 0x01               ▼ CPU value=0x03
RAM 状态 0x03 ◄──STR────────┘
```

`+r` 表示 value 既输入又输出。`%w0` 是操作数编号 0 的 W 寄存器形式，不固定为 W0。ORR/BIC 不改 NZCV，且只访问显式寄存器，因此无需 cc 或 memory clobber；外层 C 负责 volatile 内存访问。RMW 不自动具有原子性，真实设备还要遵循寄存器访问类型及同步要求。

## 11. sensor.c：控制流程与位计数

```c
#include "sensor.h"
#include "sensor_asm.h"
#include "bitops.h"
volatile uint32_t sensor_status = SENSOR_READY;

static uint32_t count_bits(uint32_t bitmap)
{
    uint32_t count = 0;
    while (bitmap != 0) {
        bitmap &= bitmap - 1U;
        count++;
    }
    return count;
}

int sensor_process(const int32_t *samples, size_t count,
                   int32_t threshold, SensorResult *result)
{
    reg_clear_bits(&sensor_status, SENSOR_RUNNING | SENSOR_DATA_VALID |
                   SENSOR_ALARM | SENSOR_ERROR);
    if (samples == NULL || result == NULL || count == 0 ||
        count > SENSOR_MAX_SAMPLES) {
        reg_set_bits(&sensor_status, SENSOR_ERROR);
        if (result != NULL) {
            *result = (SensorResult){0};
            result->status = sensor_status;
        }
        return -1;
    }
    *result = (SensorResult){0};
    reg_set_bits(&sensor_status, SENSOR_RUNNING);
    result->sum = asm_sum(samples, count);
    result->min = asm_min(samples, count);
    result->max = asm_max(samples, count);
    result->average = (int32_t)(result->sum / (int64_t)count);
    result->count = (uint32_t)count;
    result->abnormal_bitmap = asm_abnormal_bitmap(samples, count, threshold);
    result->abnormal_count = count_bits(result->abnormal_bitmap);
    reg_clear_bits(&sensor_status, SENSOR_RUNNING);
    reg_set_bits(&sensor_status, SENSOR_DATA_VALID);
    if (result->abnormal_count != 0)
        reg_set_bits(&sensor_status, SENSOR_ALARM);
    result->status = sensor_status;
    return 0;
}
```

`count_bits` 使用 Brian Kernighan 算法，每次清除最低置位，循环次数等于置位数量：

```text
  01001000          01000000
& 01000111        & 00111111
----------        ----------
  01000000          00000000
 count=1            count=2
```

平均值计算必须将 count 转换为 int64_t；否则 signed sum 与无符号 size_t 的混合除法可能把负数转换为很大的无符号数。当前除法向零截断。

## 12. main.c：完整报告

```c
#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>
#include "sensor.h"
#include "sensor_asm.h"

static void print_binary(uint32_t value)
{
    for (int i = 7; i >= 0; i--)
        printf("%u", (unsigned)((value >> i) & 1U));
}

int main(void)
{
    int32_t samples[] = {253, 261, 248, 385, 270, 264, 412, 257};
    size_t count = sizeof(samples) / sizeof(samples[0]);
    int32_t threshold = 350;
    SensorResult result = {0};
    if (sensor_process(samples, count, threshold, &result) != 0) {
        printf("Sensor process failed\n");
        return 1;
    }
    printf("===== SENSOR REPORT =====\n");
    printf("Samples       : %" PRIu32 "\n", result.count);
    printf("Sum           : %" PRId64 "\n", result.sum);
    printf("Average (x10) : %" PRId32 "\n", result.average);
    printf("Min (x10)     : %" PRId32 "\n", result.min);
    printf("Max (x10)     : %" PRId32 "\n", result.max);
    printf("Range (x10)   : %" PRId64 "\n", asm_range(samples, count));
    printf("Threshold     : %" PRId32 "\n", threshold);
    printf("Abnormal count: %" PRIu32 "\n", result.abnormal_count);
    printf("Bitmap        : 0x%08" PRIX32 " (", result.abnormal_bitmap);
    print_binary(result.abnormal_bitmap);
    printf(")\n");
    printf("Status        : 0x%08" PRIX32 " (", result.status);
    print_binary(result.status);
    printf(")\nAbnormal indices: ");
    for (size_t i = 0; i < count; i++)
        if (result.abnormal_bitmap & (UINT32_C(1) << i))
            printf("%zu ", i);
    printf("\nsizeof(SensorResult) = %zu\n", sizeof(SensorResult));
    return 0;
}
```

print_binary 只展示低八位，与原始八采样示例一致；测试 32 点时十六进制仍显示完整位图，也可以把循环起点改为 31 以显示全部 32 位。asm_range 为练习嵌套调用而再次遍历；实际项目可直接用结果结构体中已有的 max/min。

## 13. Makefile 与编译

```makefile
CC := aarch64-linux-gnu-gcc
OBJDUMP := aarch64-linux-gnu-objdump
READELF := aarch64-linux-gnu-readelf
CFLAGS := -std=gnu11 -Wall -Wextra -g -O0
ASFLAGS := -g
LDFLAGS := -static
TARGET := main
C_SRCS := main.c sensor.c
ASM_SRCS := sensor_asm.S
HEADERS := sensor.h sensor_asm.h bitops.h
OBJS := $(C_SRCS:.c=.o)
OBJS += $(ASM_SRCS:.S=.o)
.PHONY: all run clean disasm elf
all: $(TARGET)
$(TARGET): $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@
%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@
%.o: %.S
	$(CC) $(ASFLAGS) -MMD -MP -c $< -o $@
-include $(OBJS:.o=.d)
main_O2: $(C_SRCS) $(ASM_SRCS) $(HEADERS)
	$(CC) -std=gnu11 -Wall -Wextra -g -O2 $(C_SRCS) $(ASM_SRCS) $(LDFLAGS) -o $@
run: $(TARGET)
	qemu-aarch64 ./$(TARGET)
disasm: $(TARGET)
	$(OBJDUMP) -d $(TARGET) > main.dis
elf: $(TARGET)
	$(READELF) -h -S -l $(TARGET)
clean:
	rm -f $(TARGET) main_O2 $(OBJS) $(OBJS:.o=.d) main.dis
```

命令前必须使用 Tab。`$<` 是第一个依赖，`$@` 是目标名，`-MMD -MP` 生成用户头文件依赖；`-include` 允许初次编译时依赖文件尚不存在。默认目标 all 先于依赖包含。-static 避免用户态模拟依赖目标动态加载器，-g 提供调试信息，-O0 保持较直观的 C 汇编。

```bash
make
make run
make main_O2
make elf
make disasm
```

预期结果：

```text
===== SENSOR REPORT =====
Samples       : 8
Sum           : 2350
Average (x10) : 293
Min (x10)     : 248
Max (x10)     : 412
Range (x10)   : 164
Threshold     : 350
Abnormal count: 2
Bitmap        : 0x00000048 (01001000)
Status        : 0x0000000D (00001101)
Abnormal indices: 3 6
sizeof(SensorResult) = 40
```

2350/8=293.75，整数截断为 293，即 29.3 ℃，数学平均温度为 29.375 ℃。最高 41.2 ℃，最低 24.8 ℃，异常比例 25%。

## 14. ELF、符号与反汇编

```bash
file main
aarch64-linux-gnu-readelf -h main
aarch64-linux-gnu-readelf -S main
aarch64-linux-gnu-readelf -l main
aarch64-linux-gnu-nm sensor.o
aarch64-linux-gnu-nm sensor_asm.o
aarch64-linux-gnu-readelf -r sensor.o
aarch64-linux-gnu-objdump -dr sensor.o
aarch64-linux-gnu-readelf --debug-dump=frames-interp sensor_asm.o
```

| 工具/选项 | 含义 |
|---|---|
| file | 文件类型、体系结构、链接方式 |
| readelf -h | ELF header：入口、字节序、机器类型 |
| readelf -S | Section header：链接视角 |
| readelf -l | Program header：加载视角 |
| readelf -r | 重定位记录 |
| nm | 符号表：U 未定义，T 全局代码，D 已初始化数据，B 零初始化数据 |
| objdump -dr | 反汇编并显示重定位 |
| frames-interp | 解释 CFI 展开规则 |

```text
sensor.o                       sensor_asm.o
U asm_sum ──────────────────► T asm_sum
U asm_min ──────────────────► T asm_min
U asm_max ──────────────────► T asm_max
U asm_abnormal_bitmap ──────► T asm_abnormal_bitmap
         └─────── 链接器解析符号及 R_AARCH64_CALL26 ──────┘
```

BL 使用 PC 相对偏移，链接器根据实际位置进行重定位，必要时插入辅助跳转。ELF 入口通常是 C runtime 的 _start，而非 main。

```bash
for f in asm_sum asm_min asm_max asm_abnormal_bitmap asm_range; do
    aarch64-linux-gnu-objdump -d --disassemble="$f" main
done
```

## 15. GDB 综合调试（逐步操作）

### 15.1 启动并记录参数

终端一：

```bash
qemu-aarch64 -g 1234 ./main
```

终端二：

```bash
gdb-multiarch ./main
```

```gdb
set architecture aarch64
target remote localhost:1234
break *sensor_process
continue
info registers x0 x1 x2 x3 sp pc
set $samples_base = $x0
set $result_base = $x3
x/8wd $samples_base
ptype /o SensorResult
p *(SensorResult *)$result_base
```

```text
X0 → samples[0]   X1=8    W2=350    X3 → SensorResult
       │                                 │
       └─ x/8wd 查看数组                 └─ p *(SensorResult *) 查看字段
```

便利变量只记录当前值，不改变目标寄存器。入口处 result 尚未被处理，不能当作最终结果。`break *函数名` 停在第一条机器指令，普通源码断点可能跳过序言。

### 15.2 验证 LDRSW 与循环

```gdb
tbreak *asm_sum
continue
disassemble asm_sum
display/i $pc
display/x $x0
display/d $x1
display/d $x2
si
si
x/i $pc
```

上面两次 si 分别执行 MOV、CBZ；当前应为 LDRSW（count=8）。确认 PC 后再继续，不要盲目按照固定次数执行。

```gdb
x/wd $x0
set $old_ptr = $x0
si
p/d (long)$x3
p/d $x0 - $old_ptr
si
p/d $x2
si
p/d $x1
p/x ($cpsr >> 28) & 0xf
si
x/i $pc
```

预期读取 253、指针增加 4、累加值 253、剩余 7、NZCV=2，B.NE 返回循环。使用 `finish` 返回调用者；如果目标对汇编函数回溯支持有限，可在入口记录 LR 后设置该地址的临时断点。

```gdb
finish
p/d (long)$x0
```

返回值预期为 2350。注意 X0 此时不再是数组指针，查看原始数组应使用 `$samples_base`。

### 15.3 验证条件断点与动态位移

```gdb
tbreak *asm_abnormal_bitmap
continue
disassemble asm_abnormal_bitmap
info registers x0 x1 x2
```

从实际反汇编中找到 CMP W5,W2 的地址，将下文 ADDRESS 替换为实际地址（如 0x400abc，仅示例）。

```gdb
break *ADDRESS if $x4 == 3
continue
p/d (int)$x5
p/d (int)$x2
p/d $x4
p/t $x3
si
p/x ($cpsr >> 28) & 0xf
x/i $pc
```

预期 W5=385、W2=350、W4=3、W3=0；CMP 后 NZCV=2。当前 PC 指向 B.LE，接下来执行 B.LE、MOV、LSL、ORR 共四次 si。逐次确认当前指令。

```gdb
si
si
si
p/x $x6
si
p/x $x3
```

预期掩码 0x08，位图 0x08。通过 `info breakpoints` 确认编号，再用 `condition N $x4 == 6` 修改同一断点条件（N 替换为实际编号），continue 到下标 6，再执行 CMP、B.LE、MOV、LSL、ORR；预期掩码 0x40，位图 0x48。

### 15.4 验证结构体

禁用或删除前面设置的条件断点，使用 finish 从汇编返回 sensor_process，再 finish 返回 main。若已停在 main，不要多执行一次 finish。

```gdb
p *(SensorResult *)$result_base
x/1gd $result_base
x/1wd $result_base+8
x/1wd $result_base+12
x/1wd $result_base+16
x/1wu $result_base+20
x/1wu $result_base+24
x/1wx $result_base+28
x/1wx $result_base+32
```

预期按顺序为 2350、293、248、412、8、2、0x48、0x0D。`x/40bx $result_base` 可以观察完整对象表示，末尾填充内容不作为有效字段。

### 15.5 验证嵌套函数调用与寄存器恢复

```gdb
tbreak *asm_range
continue
set $old_sp = $sp
set $old_fp = $x29
set $old_lr = $x30
set $old_x19 = $x19
set $old_x20 = $x20
set $old_x21 = $x21
disassemble asm_range
si
p/d $old_sp - $sp
si
si
si
x/6gx $sp
p *(unsigned long *)($sp+8) == $old_lr
p *(unsigned long *)($sp+16) == $old_x19
p *(unsigned long *)($sp+24) == $old_x20
p *(unsigned long *)($sp+32) == $old_x21
```

第一条 STP 后 SP 减少 48 字节；后续 MOV、STP、STR 完成寄存器保存。栈中最后 8 字节未使用，不要求其值为零。

继续两次 si 完成参数复制，确认 PC 指向 BL asm_max，然后 si 进入：

```gdb
bt
finish
p/d (int)$x0
si
p/d (long)$x21
```

预期调用栈为 asm_max → asm_range → main，返回 412，SXTW 后 X21=412。继续观察 MOV 恢复参数，BL asm_min 返回 248，SXTW 后 SUB 计算差值。使用 finish 执行 asm_range 返回，验证：

```gdb
p $sp == $old_sp
p $x29 == $old_fp
p $x19 == $old_x19
p $x20 == $old_x20
p $x21 == $old_x21
p/d (long)$x0
```

五个比较应为真，返回 164。LR 的保存用于正确返回，不要把 X30 当作通用 callee-saved 寄存器。检查 SP 恢复时应确保尚未执行调用者后续修改 SP 的指令。

### 15.6 常用 GDB 命令与格式

| 命令 | 用途 |
|---|---|
| target remote localhost:1234 | 连接 QEMU GDB stub |
| break *asm_sum | 指令入口断点 |
| tbreak *asm_sum | 一次性断点 |
| break *地址 if 条件 | 条件断点 |
| condition N 表达式 | 修改断点条件 |
| info breakpoints | 查看断点 |
| disable N / enable N | 禁用/启用断点 |
| delete N | 删除断点 |
| c / continue | 继续运行 |
| si / stepi | 执行一条指令，进入 BL |
| ni / nexti | 指令级跨过调用 |
| s / step | 源码级单步进入 |
| n / next | 源码级单步跨过 |
| finish | 执行至当前函数返回 |
| info registers x0 x1 sp pc | 查看指定寄存器 |
| p/x $x0 | 十六进制显示数值 |
| p/d (int)$x0 | 按有符号32位解释 |
| p/d (long)$x0 | 当前 LP64 环境按有符号64位解释 |
| p/t $x3 | 二进制显示数值 |
| x/8wd $x0 | 从 X0 指向地址读取八个32位整数 |
| x/6gx $sp | 查看48字节栈 |
| x/16bx 地址 | 查看16字节 |
| x/i $pc | 当前待执行指令 |
| x/s $x0 | 从 X0 指向地址读取字符串，不是显示整数 |
| disassemble /r 函数名 | 汇编与机器码 |
| disassemble /s 函数名 | 源码汇编混合 |
| display/i $pc | 每次暂停自动显示指令 |
| info display / undisplay N | 查看/删除自动显示 |
| set $base = $x0 | 保存 GDB 便利变量 |
| set $x0 = 10 | 修改实际目标寄存器，可能影响程序 |
| ptype /o SensorResult | 结构体成员偏移与填充 |
| info args / info locals | 参数/局部变量，受优化和调试信息影响 |
| bt / bt full | 调用栈/附带局部变量 |
| frame 1 / info frame | 选择和查看调用帧，不执行代码 |
| watch sensor_status | 观察值变化，QEMU User 可能不支持硬件观察点 |
| quit | 退出调试器 |

```text
x / n f u address
    │ │ │   └─ 地址表达式
    │ │ └───── 单元：b=1B h=2B w=4B g=8B
    │ └─────── 格式：x=十六进制 d=有符号十进制 u=无符号 t=二进制
    └───────── 数量
示例 x/6gx $sp = 6 × 8B，十六进制显示
```

`p` 显示表达式值，`x` 读取地址指向的内存。`$x0+2` 增加两字节，`((int *)$x0)+2` 增加八字节。`$cpsr` 是当前 GDB AArch64 目标常用的状态寄存器名称；若不可用，先执行 info all-registers 确认。

## 16. 边界测试与优化对比

| 输入 | 阈值 | 预期 |
|---|---:|---|
| 原始八个样本 | 350 | sum=2350, bitmap=0x48, status=0x0D |
| 250,260,270 | 350 | 无异常，status=0x05 |
| 400,410,420 | 350 | bitmap=7, abnormal_count=3 |
| 350,351,349 | 350 | bitmap=2；等于阈值不报警 |
| -30,-10,-20 | 350 | sum=-60, avg=-20, min=-30, max=-10, range=20 |
| 385 | 350 | min=max=385, bitmap=1, range=0 |
| INT32_MIN,INT32_MAX | 0 | sum=-1, avg=0, range=4294967295, bitmap=2 |
| 32个元素，仅最后一个异常 | 350 | bitmap=0x80000000 |
| count=0 或 33 | 任意 | -1，status=0x11 |
| samples=NULL 或 result=NULL | 任意 | -1，status=0x11 |

边界测试应通过 sensor_process 验证非法参数，不要直接用空数组调用 asm_min/max/range。result=NULL 时只检查返回码与全局 sensor_status，不能解引用 result。

```bash
make
make main_O2
qemu-aarch64 ./main > result_O0.txt
qemu-aarch64 ./main_O2 > result_O2.txt
diff -u result_O0.txt result_O2.txt
```

无输出意味着这两个文件一致，但不能证明所有输入正确。可在每个边界输入下重复验证。对比 C 函数与独立汇编：

```bash
aarch64-linux-gnu-objdump -d --disassemble=sensor_process main
aarch64-linux-gnu-objdump -d --disassemble=sensor_process main_O2
aarch64-linux-gnu-objdump -d --disassemble=asm_sum main
aarch64-linux-gnu-objdump -d --disassemble=asm_sum main_O2
```

-O2 可减少 C 函数的栈访存、内联 bitops 函数和重新组织分支。AAPCS64 入口参数规则不变；调用者可能用 MOV、LDR 或已有寄存器准备参数。手写 .S 的指令序列通常不因优化级别变化，但链接地址可变。

## 17. 第一章知识速查

| 类别 | 指令 | 功能 |
|---|---|---|
| 数据 | MOV/MOVZ/MOVK | 移动/构造立即数 |
| 地址 | ADR/ADRP | PC 相对地址，ADRP 以4KB页为单位 |
| 算术 | ADD/SUB/MUL/SDIV/UDIV | 加减乘除 |
| 标志 | ADDS/SUBS/CMP/CMN | 更新 NZCV |
| 跳转 | B/BL/RET/B.cond | 跳转、调用、返回、条件分支 |
| 检测 | CBZ/CBNZ/TBZ/TBNZ | 零值/单个位检测，不更新 NZCV |
| 选择 | CSEL/CSET | 根据条件选择/置布尔值 |
| 访存 | LDR/STR/LDRB/STRB/LDRH/STRH | 按宽度访问内存 |
| 扩展 | LDRSB/LDRSH/LDRSW/SXTW/UXTW | 符号或零扩展 |
| 栈 | STP/LDP | 成对存取 |
| 逻辑 | AND/ORR/EOR/MVN/BIC/TST | 位操作与测试 |
| 移位 | LSL/LSR/ASR/ROR | 左移、逻辑右移、算术右移、循环右移 |
| 位域 | UBFX/SBFX/BFI/BFXIL | 位域提取、插入 |
| 系统 | MRS/MSR | 系统寄存器访问，受权限约束 |
| 屏障 | DMB/DSB/ISB | 内存排序、完成、指令上下文同步 |

| 条件码 | 判断 |
|---|---|
| EQ/NE | Z=1 / Z=0 |
| GT/LE | Z=0且N=V / Z=1或N!=V |
| GE/LT | N=V / N!=V |
| HI/LS | C=1且Z=0 / C=0或Z=1 |
| HS/LO | C=1 / C=0 |

AAPCS64：X0–7 整数参数，X0 通常返回标量；X8 有间接返回地址等用途；X9–17 临时，X16–17 可供链接器使用；X18 平台相关；X19–29 callee-saved；X30 是 LR；SP 必须恢复并满足对齐。写 W 寄存器清除对应 X 的高32位。

地址计算：数组 Base+i*sizeof(T)，二维数组 Base+(i*COL+j)*sizeof(T)，结构体 Base+offsetof(member)。RMW 是 LDR → 修改 → STR，不保证原子性。volatile 不等于锁或屏障。W1C 不应直接使用普通 RMW。

## 18. 实验验收清单

- [ ] 创建完整七文件工程，消除 signedness 警告
- [ ] make 与 QEMU 正常运行
- [ ] 验证 LDRSW、指针推进及负数累加
- [ ] 验证 min/max/CSEL 与有符号条件码
- [ ] 验证异常位图及 bit31
- [ ] 验证 asm_range 的嵌套调用
- [ ] 使用 nm/readelf 检查符号与重定位
- [ ] GDB 验证四个参数及返回值
- [ ] GDB 条件断点验证第3、6下标的位图变化
- [ ] GDB 验证结构体偏移及48字节栈帧
- [ ] 完成空数组、全负数、极值和超长输入测试
- [ ] 对比 -O0/-O2

第一章理论内容完成；本节仅收到编译警告日志，修复和运行结果待实际确认。

## 19. 下一章路线：裸机编程

```text
QEMU User                          QEMU System
Linux 用户态 ELF                   裸机程序 ELF/BIN
已有栈、C runtime、系统调用         自己建立栈和运行环境
qemu-aarch64 ./main                qemu-system-aarch64 -machine virt ...
```

Chapter 02-A 裸机原理与 virt 硬件；02-B 启动与地址布局；02-C 链接脚本；02-D start.S 与 SP；02-E data/bss 初始化；02-F C 运行环境；02-G PL011 UART；02-H 裸机 printf；02-I GDB；02-J 综合裸机系统。目标是独立完成启动、栈、BSS 和 UART 输出。实际加载方式及异常级别等在第二章结合环境确认。

## 20. 第一章综合面试题（先自行回答）

### 编译链接

1. C 源文件到 ELF 经历哪些阶段？
2. 头文件在哪个阶段展开？
3. 声明与定义有何区别？
4. 静态与动态链接有何区别？
5. Section 与 Segment 有何区别？
6. 为什么 main 通常不是真正的 ELF 入口？

### ARM64 与函数调用

7. ARMv8-A、AArch64、A64 有何区别？
8. X0 与 W0 的关系？
9. 写 W0 为什么清除高32位？
10. ARM64 整数参数如何传递？
11. B、BL、RET 的区别？
12. 为什么非叶子函数通常保存 LR？
13. Caller-saved 与 Callee-saved 区别？
14. SP 为什么要16字节对齐？
15. FP 与 SP 的区别？

### 条件与内存

16. CMP 的底层实现是什么？
17. NZCV 分别表示什么？
18. 有符号比较为什么需要 N 和 V？
19. B.GT 与 B.HI 的区别？
20. LDRB、LDRSB、LDRSW 的区别？
21. 普通偏移、前变址、后变址的区别？
22. int 指针加一为什么增加4字节？
23. 栈向低地址增长为什么不影响数组下标向高地址增长？
24. 结构体为什么有 Padding？
25. 大端与小端区别？

### 硬件操作

26. MMIO 是什么？
27. 如何置位、清零、翻转？
28. 修改位域为什么先清除旧值？
29. 什么是 RMW？
30. volatile 能保证线程安全吗？
31. W1C 为什么不能直接套用普通 RMW？
32. DMB、DSB、ISB 区别？

### 混合编程与调试

33. C 为什么能调用汇编？
34. .s 与 .S 区别？
35. =r、+r、=&r 区别？
36. 为什么需要 Clobber List？
37. memory Clobber 等于硬件屏障吗？
38. MRS 和 MSR 区别？
39. GDB si 与 ni 区别？
40. 如何验证函数正确恢复 SP 与 callee-saved 寄存器？

## 21. 参考答案

1. 预处理展开头文件和宏，编译生成汇编，汇编生成可重定位目标文件，链接解析符号与重定位生成 ELF。
2. 预处理阶段，处理 #include，头文件保护宏避免同一翻译单元重复展开。
3. 声明描述实体的类型或接口，定义提供实体或实现；extern 声明通常不分配对象存储空间。
4. 静态链接把所需库代码链接进可执行文件；动态链接依赖共享库，通常由动态加载器完成相关加载和符号解析。
5. Section 面向链接与文件组织；Segment 面向加载，PT_LOAD 可以覆盖多个 Section；没有节表的 ELF 仍可能正常加载。
6. ELF e_entry 指定实际入口，通常为 _start，由 C runtime 初始化后调用 main。
7. ARMv8-A 是体系结构规范，AArch64 是64位执行状态，A64 是其指令集。
8. W0 是 X0 的低32位视图，不是独立存储。
9. AArch64 架构定义写 Wn 时对应 Xn 高32位清零；有符号扩展到64位须另行处理。
10. 普通整数参数优先 X0–7 或相应 W 寄存器，更多参数按 ABI 分配到栈等；普通整数标量返回 X0/W0。
11. B 跳转，BL 跳转并把下一条指令地址写入 LR，RET 默认根据 X30 返回。
12. 嵌套 BL 覆盖 LR，必须保护原返回地址（或采用等价的返回机制）。
13. Caller-saved 需要跨调用保持时由调用者保护；callee-saved 由被调用者在修改后恢复。
14. ABI 要求公共调用接口 SP 16 字节对齐，SP 访存还受架构栈约束。
15. SP 是当前栈边界，FP 是可选的稳定帧定位基准；优化时可能省略帧指针。
16. CMP 是 SUBS 写入零寄存器的别名，仅保留标志结果。
17. N=结果最高位，Z=零结果，C=加法进位/减法无借位，V=有符号溢出。
18. 溢出时 N 可能反映截断结果而非数学符号，需要结合 V，例如 LT 为 N!=V。
19. GT 使用有符号条件 Z=0且N=V；HI 使用无符号条件 C=1且Z=0。
20. LDRB 读取8位并零扩展；LDRSB 读取8位并符号扩展到目标宽度；LDRSW 读取32位并扩展到64位。
21. 普通偏移不更新基址；前变址先形成新地址并写回；后变址使用旧地址访问后更新基址。
22. C 指针算术按元素大小缩放，当前 ABI int=4B。
23. 栈增长描述分配方向；数组内元素按下标增加连续放置，两个概念互不冲突。
24. 成员与对象需要满足对齐，编译器可插入内部及尾部填充，以保证数组中后续元素也对齐。
25. 小端低有效字节在低地址，大端高有效字节在低地址。
26. MMIO 将设备寄存器映射到地址空间，通过访存指令访问，注意设备属性、访问宽度和副作用。
27. 置位 reg |= mask；清零 reg &= ~mask；翻转 reg ^= mask。
28. OR 无法清除原本为1的位；正确做法为 (reg & ~FIELD_MASK) | ((value << shift) & FIELD_MASK)。
29. Read-Modify-Write：从内存读旧值，在 CPU 中修改，再写回；不是天然原子操作。
30. 不能，volatile 约束对应访问的编译器处理，不保证原子性或线程同步。
31. W1C 向某位写1将清除它，普通 RMW 可能将其他已置位的状态也清除；应按手册写目标掩码。
32. DMB 约束相关内存访问顺序；DSB 还要求规定范围的操作完成；ISB 同步后续指令执行上下文。
33. 两者最终形成机器指令，遵守相同调用约定并由链接器解析符号即可互调。
34. .S 默认经过 C 预处理，可包含宏；.s 默认直接汇编。
35. =r 是只写输出；+r 是读写；=&r 表示输出在输入全部消费前可能被修改，防止不允许的寄存器重叠。
36. 告诉编译器未由显式操作数描述的寄存器、条件码和内存影响，避免错误寄存器分配或优化。
37. 不等于。memory 描述编译器层面的内存影响，不自动生成 CPU 屏障。
38. MRS 系统寄存器→通用寄存器；MSR 通用寄存器→系统寄存器，访问受异常级别约束。
39. si 执行一条机器指令并进入调用；ni 通常跨过函数调用，停在返回后下一条指令。
40. 入口保存 SP、X19–29 中关心的寄存器到 GDB 便利变量；执行至返回，逐个比较并验证返回值及 PC。不要把 X30 当作通用 callee-saved 寄存器。
