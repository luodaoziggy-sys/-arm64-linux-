# Chapter 03-B：ARM64 异常向量表、Trap Frame 与 ERET

> Embedded-Edge-Gateway · 第三章第二节 · QEMU virt / Cortex-A57 / EL1h
> 重点：异常上下文的保存、处理和恢复。复用 03-A 工程，不重复 UART、运行库和 Shell 的实现。

## 1. 学习目标与范围

- 理解 16 个异常向量入口及 EL1h 的 Sync、IRQ 入口。
- 区分硬件自动保存的状态和软件保存的通用寄存器。
- 实现 288 字节 TrapFrame、汇编保存/恢复宏及 C 同步异常处理函数。
- 通过 SVC #0x42 验证异常返回，使用 GDB 检查寄存器及栈。
- 为 03-C GICv2 和 Generic Timer 建立 IRQ 入口。

前提：02-J 裸机网关及 03-A CPU 状态模块已经建立；单核、EL1h、IRQ 屏蔽、未开启 MMU、使用 `-mgeneral-regs-only`。本节只处理指定 SVC，暂不处理真实 IRQ、EL0 上下文、浮点/SIMD、嵌套异常与任务调度。

## 2. 为什么升级异常捕获程序

02-I 的程序直接用 X19～X23 读取 ESR、ELR、FAR、SPSR、CurrentEL，然后停在 exception_halt。它适合故障诊断，但会覆盖原寄存器，不能返回原程序。定时器和 UART 中断需要能够恢复执行。

```text
旧版：异常 → 读取原因 → 永久停止
新版：异常 → 保存上下文 → C handler → 恢复上下文 → ERET → 原程序
```

普通 BL 调用遵循 ABI，调用者知道何时需要保护 caller-saved 寄存器；中断可以在任意指令边界进入，因此不能依靠被中断程序主动保存寄存器。

## 3. 异常向量表

VBAR_EL1 指向 2 KiB 对齐的向量表。16 个入口，每个 128 字节。表内仅放跳转指令，复杂处理在表外完成。

| 来源 | Sync | IRQ | FIQ | SError |
|---|---:|---:|---:|---:|
| Current EL, SP0 | 0x000 | 0x080 | 0x100 | 0x180 |
| Current EL, SPx | **0x200** | **0x280** | 0x300 | 0x380 |
| Lower EL, AArch64 | 0x400 | 0x480 | 0x500 | 0x580 |
| Lower EL, AArch32 | 0x600 | 0x680 | 0x700 | 0x780 |

当前 EL1h 使用第二行。Sync 进入 sync_entry，IRQ 进入 irq_entry；其他入口进入 exception_capture。后续从 EL0 进入 EL1 将使用第三行，不能简单复用当前原 SP 的计算方式。

```text
VBAR_EL1 + 0x000 ── 不支持的入口 → exception_capture
         + 0x200 ── Sync → sync_entry → sync_handler
         + 0x280 ── IRQ  → irq_entry  → irq_handler
         ...
         + 0x800 ── exception_vectors_end
```

和 xv6 的 stvec 相比，ARM64 向量地址已经提供来源与异常类型的一部分信息；同步异常仍需解析 ESR_EL1。

## 4. 硬件与软件保存的状态

| 内容 | 保存方式 |
|---|---|
| 异常返回地址 | 硬件写 ELR_EL1 |
| 原 PSTATE | 硬件写 SPSR_EL1 |
| 同步异常原因 | 硬件更新 ESR_EL1 |
| 特定地址异常的地址 | FAR_EL1（需判断有效性） |
| X0～X30 | 软件保存到栈 |
| 原 SP | 本实验通过当前 SP + TF_SIZE 计算 |

IRQ 不通过 ESR/FAR 获知中断源；后续由 GIC IAR 获取 INTID。IRQ 时读取的 ESR/FAR 不应解释为本次 IRQ 的原因。硬件也不会自动在内存中建立 TrapFrame。

## 5. TrapFrame 布局

31 个通用寄存器加 5 个 64 位字段，总计 `(31+5)*8=288=0x120` 字节，满足 16 字节对齐。

```text
高地址
old_sp ──────────────────────  TF + 288
        FAR_EL1               + 280 (0x118)
        ESR_EL1               + 272 (0x110)
        SPSR_EL1              + 264 (0x108)
        ELR_EL1               + 256 (0x100)
        original SP           + 248 (0x0F8)
        X30 / LR              + 240 (0x0F0)
        X29 / FP              + 232 (0x0E8)
        ...
        X9                    + 72  (0x048)
        ...
        X2                    + 16  (0x010)
        X1                    + 8   (0x008)
new_sp → X0                   + 0
低地址
```

`x[i]` 的偏移为 `8*i`。例如 old_sp=0x40093000，则 new_sp=0x40092EE0。这里为计算示例，并非本次 ELF 的实际运行 SP。

`stp x0,x1,[sp,#0]` 分别存入 SP+0、SP+8，不改变 SP。必须先保存 X9、X10，再用它们读取系统寄存器。汇编与 C 共享偏移宏，并通过 `_Static_assert` 检查布局。

调用 C handler 之后：

```text
高地址  原程序栈帧
old_sp ──────────────────────
        TrapFrame (288 B)
$tf    ──────────────────────  handler 入口 SP / X0
        C handler 自身栈帧（若建立）
SP     ──────────────────────
低地址
```

`tf->sp` 是诊断记录。本实现恢复 SP 的方式是 `add sp,sp,#288`，不是读取 `tf->sp`，因此修改该字段不会切换栈。也不恢复 ESR/FAR，它们是诊断字段。

## 6. RET 与 ERET

| 比较 | RET | ERET |
|---|---|---|
| PC 来源 | 通常 X30 | ELR_EL1（当前 EL） |
| PSTATE 恢复 | 否 | 根据 SPSR_EL1 |
| 特权级切换 | 否 | 可在合法返回条件下切换 |
| 自动恢复 X0～X30 | 否 | 否 |

恢复顺序：读取 TrapFrame 中的 ELR/SPSR → 写系统寄存器 → 恢复 X0～X30 → 释放 288 B 栈空间 → ERET。保留 IRQ 屏蔽，不在 handler 中重新开启中断。本节不实现嵌套异常安全性。

SVC 的 ELR 指向下一条指令；xv6 的 ECALL 则通常需要 `epc += 4`。不能将 RISC-V 的处理直接复制给 ARM64 SVC，否则会跳过一条指令。Data Abort 等异常的返回地址语义不同，也不能一律加 4。

## 7. 创建实验工程

```bash
cd ~/Embedded-Edge-Gateway/labs/03_system
cp -r 01_exception_level 02_exception_handler
cd 02_exception_handler
rm -rf build
```

```text
02_exception_handler/
├── boot/vectors.S       # 重写
├── include/exception.h  # 修改
├── kernel/exception.c   # 新增
├── kernel/main.c        # 修改
├── Makefile             # 修改
└── 其余文件             # 复用 03-A
```

确保 03-A 已具备 cpu.c、cpu.h 和 sysreg.h；启动汇编、链接脚本、UART、Shell、传感器服务均沿用前一节。

## 8. 完整 include/exception.h

```c
#ifndef EXCEPTION_H
#define EXCEPTION_H
#define TF_SIZE 288
#define TF_SP 248
#define TF_ELR 256
#define TF_SPSR 264
#define TF_ESR 272
#define TF_FAR 280
#ifndef __ASSEMBLER__
#include <stdint.h>
#include <stddef.h>
struct TrapFrame {
    uint64_t x[31];
    uint64_t sp, elr, spsr, esr, far;
};
_Static_assert(sizeof(struct TrapFrame) == TF_SIZE, "Invalid TrapFrame size");
_Static_assert(TF_SIZE % 16 == 0, "Invalid stack alignment");
_Static_assert(offsetof(struct TrapFrame, sp) == TF_SP, "Invalid sp offset");
_Static_assert(offsetof(struct TrapFrame, elr) == TF_ELR, "Invalid elr offset");
_Static_assert(offsetof(struct TrapFrame, spsr) == TF_SPSR, "Invalid spsr offset");
_Static_assert(offsetof(struct TrapFrame, esr) == TF_ESR, "Invalid esr offset");
_Static_assert(offsetof(struct TrapFrame, far) == TF_FAR, "Invalid far offset");
void exception_init(void);
void trigger_sync_exception(void);
void sync_handler(struct TrapFrame *tf);
void irq_handler(struct TrapFrame *tf);
uint64_t exception_self_test(void);
extern volatile uint64_t exception_count;
#endif
#endif
```

`__ASSEMBLER__` 让 .S 预处理时仅使用数值宏，避免汇编器读取 C 结构体。

## 9. 完整 boot/vectors.S

```asm
#include "exception.h"

.macro SAVE_CONTEXT
    sub sp, sp, #TF_SIZE
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    str x30, [sp, #240]
    add x9, sp, #TF_SIZE
    str x9, [sp, #TF_SP]
    mrs x9, ELR_EL1
    mrs x10, SPSR_EL1
    stp x9, x10, [sp, #TF_ELR]
    mrs x9, ESR_EL1
    mrs x10, FAR_EL1
    stp x9, x10, [sp, #TF_ESR]
.endm

.macro RESTORE_CONTEXT
    ldp x9, x10, [sp, #TF_ELR]
    msr ELR_EL1, x9
    msr SPSR_EL1, x10
    ldp x0, x1, [sp, #0]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x16, x17, [sp, #128]
    ldp x18, x19, [sp, #144]
    ldp x20, x21, [sp, #160]
    ldp x22, x23, [sp, #176]
    ldp x24, x25, [sp, #192]
    ldp x26, x27, [sp, #208]
    ldp x28, x29, [sp, #224]
    ldr x30, [sp, #240]
    add sp, sp, #TF_SIZE
.endm

.macro VECTOR target
    b \target
    .balign 128
.endm

.section .text.vectors, "ax"
.balign 2048
.global exception_vectors
exception_vectors:
    /* Current EL with SP0 */
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
    /* Current EL with SPx */
    VECTOR sync_entry
    VECTOR irq_entry
    VECTOR exception_capture
    VECTOR exception_capture
    /* Lower EL AArch64 */
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
    /* Lower EL AArch32 */
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
.global exception_vectors_end
exception_vectors_end:

.section .text, "ax"
.balign 4
.global sync_entry
sync_entry:
    SAVE_CONTEXT
    mov x0, sp
    bl sync_handler
    RESTORE_CONTEXT
.global sync_eret
sync_eret:
    eret

.global irq_entry
irq_entry:
    SAVE_CONTEXT
    mov x0, sp
    bl irq_handler
    RESTORE_CONTEXT
    eret

.global exception_init
.type exception_init, %function
exception_init:
    ldr x0, =exception_vectors
    msr VBAR_EL1, x0
    isb
    ret
.size exception_init, . - exception_init

.global trigger_sync_exception
.type trigger_sync_exception, %function
trigger_sync_exception:
.global exception_trigger_instruction
exception_trigger_instruction:
    svc #0x42
    ret
.size trigger_sync_exception, . - trigger_sync_exception

.global exception_self_test
.type exception_self_test, %function
exception_self_test:
    mov x0, #10
    mov x1, #20
    mov x9, #30
.global exception_test_svc
exception_test_svc:
    svc #0x42
.global exception_test_resume
exception_test_resume:
    add x0, x0, x1
    add x0, x0, x9
    ret
.size exception_self_test, . - exception_self_test

.global exception_capture
exception_capture:
    mrs x19, ESR_EL1
    mrs x20, ELR_EL1
    mrs x21, FAR_EL1
    mrs x22, SPSR_EL1
    mrs x23, CurrentEL
.global exception_halt
exception_halt:
    b exception_halt
.ltorg
.section .note.GNU-stack, "", %progbits
```

汇编 `.macro` 在汇编阶段展开，不产生额外函数调用。`mov x0,sp` 将 TrapFrame 地址作为第一个 C 参数传入；BL 会覆盖 LR，但原 X30 已保存在 TrapFrame。`.balign 128` 使每个入口恰好占一个槽位。

## 10. 完整 kernel/exception.c

```c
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
void irq_handler(struct TrapFrame *tf)
{
    exception_panic("Unexpected IRQ", tf);
}
```

只允许 EC=0x15 且 ISS 低 16 位为 0x42 的 SVC 返回。IRQ 仍为 panic 占位，不能开启 IRQ。panic 依赖栈、UART 和运行库，故障破坏这些条件时输出可能失败；不属于生产级异常恢复。

## 11. 修改 kernel/main.c

保留 `#include "exception.h"` 和 03-A 的 `#include "cpu.h"`。将以下代码插在原有运行库、传感器自测通过的分支之后，`gateway_state = GATEWAY_READY;` 之前：

```c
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
```

完整的主函数（之前的 memory_self_test 等辅助函数不变）：

```c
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
    gateway_state = GATEWAY_READY;
    LOG_INFO("System ready");
    uart_puts("\n");
    cpu_show_state();
    gateway_ready_checkpoint();
    shell_run();
}
```

新增错误位 Bit 5（0x20）。自测要求返回值为 60 且异常次数增加 1。失败则设置 ERROR，不进入 Shell。`exception_count` 是 BSS 全局变量，正常首次测试从 0 增至 1。此测试仅覆盖部分寄存器及正常 SVC 路径，不是对全部上下文、异常类型或嵌套行为的完整证明。

## 12. Makefile 和链接脚本

修改源码列表及汇编头文件路径：

```makefile
ASFLAGS := -g -MMD -MP -Iinclude
C_SRCS := kernel/main.c kernel/cpu.c kernel/exception.c drivers/uart.c lib/memory.c lib/string.c lib/printf.c \
    services/sensor.c app/shell.c app/command.c
ASM_SRCS := boot/start.S boot/vectors.S
```

保留原 Makefile 的其余规则及 `-mgeneral-regs-only`。链接脚本继续使用：

```ld
KEEP(*(.text.boot))
. = ALIGN(2048);
KEEP(*(.text.vectors))
```

以及链接断言：

```ld
ASSERT((exception_vectors & 0x7ff) == 0, "Vector alignment error")
ASSERT(exception_vectors_end - exception_vectors == 2048, "Vector size error")
```

```bash
make clean
make OPT=-O0
make undefined
make symbols | grep -E 'exception_|sync_entry|sync_eret|irq_entry'
make run
```

预期新增串口输出（非实测日志）：

```text
Exception test result: 60
Exception count: 1
[INFO] Exception self-test passed
[INFO] System ready
...
gateway>
```

CPU 状态输出仍保留 03-A 的 CurrentEL、DAIF 等信息，IRQ mask 应为 1。

## 13. SVC 完整执行分析

```asm
mov x0, #10
mov x1, #20
mov x9, #30
svc #0x42
add x0, x0, x1
add x0, x0, x9
ret
```

| 阶段 | X0 | X1 | X9 | SP |
|---|---|---|---|---|
| SVC 前 | 10 | 20 | 30 | old_sp |
| 进入向量入口 | 10 | 20 | 30 | old_sp |
| SAVE_CONTEXT 完成 | 10 | 20 | 临时系统寄存器值 | old_sp-288 |
| 调用 C handler | TF 地址/临时值 | 可变化 | 可变化 | 可能再下降 |
| RESTORE_CONTEXT 完成 | 10 | 20 | 30 | old_sp |
| ERET | 10 | 20 | 30 | old_sp |
| 第一次 ADD | 30 | 20 | 30 | old_sp |
| 第二次 ADD | 60 | 20 | 30 | old_sp |

ESR_EL1 低 32 位预期为 0x56000042：EC=0x15（AArch64 SVC），IL=1，ISS=0x42。SPSR 低四位为 0x5（EL1h）。FAR 对 SVC 没有有效故障地址。

## 14. GDB 三个核心实验

终端一 `make debug`；终端二 `gdb-multiarch build/O0/boot.elf`。以下命令按顺序在同一次正常调试中执行。

### 14.1 异常进入

```gdb
set architecture aarch64
target remote 127.0.0.1:1234
break *boot_error
break *exception_halt
tbreak *exception_test_svc
continue
info registers x0 x1 x9 sp pc
x/i $pc
set $old_sp = $sp
set $svc_pc = $pc
set $old_ps = $cpsr
tbreak *sync_entry
continue
p/x $pc
p/x &exception_vectors
```

预期 X0=10、X1=20、X9=30。sync_entry 是向量表内 B 指令的目标，而非向量槽本身。若想直接观察槽入口，可在 SVC 之前使用 `tbreak *((unsigned long)&exception_vectors + 0x200)`。

### 14.2 检查 TrapFrame

```gdb
tbreak *sync_handler
continue
set $tf = (struct TrapFrame *)$x0
p *$tf
p/d $tf->x[0]
p/d $tf->x[1]
p/d $tf->x[9]
p/x $tf->sp
p/x $tf->elr
p/x $tf->spsr
p/x $tf->esr
p/d $old_sp - (unsigned long)$tf
p $tf->sp == $old_sp
p $tf->elr == $svc_pc + 4
p/x $tf->spsr & 0xf
x/36gx $tf
```

`x/36gx` 显示 36 个 8 字节字段。预期差值为 288、ESR=0x56000042，三个保存的寄存器分别为 10、20、30。使用 `break *` 是为了停在机器指令入口，避免 C 函数序言修改参数寄存器。若先停在错误断点，应检查原因，不要继续照抄后续命令。

### 14.3 检查恢复和 ERET

```gdb
tbreak *sync_eret
continue
info registers x0 x1 x9 sp
p $sp == $old_sp
tbreak *exception_test_resume
continue
p/d $pc - $svc_pc
p/x $cpsr
p $cpsr == $old_ps
x/i $pc
si
p/d $x0
si
p/d $x0
continue
```

ERET 前 SP 已恢复，通用寄存器应为 10、20、30；ERET 后 PC 差值为 4，两次 ADD 后 X0 分别为 30、60。CPSR 比较用于检查本次执行状态恢复；如调试器改变了调试相关状态，应按字段分析而不是直接判定失败。正常执行随后进入 Shell。

## 15. 进阶故障注入：修改 TrapFrame

重新启动 QEMU（避免继续使用前次已经释放的 TrapFrame）。在 `sync_handler` 机器指令入口暂停：

```gdb
tbreak *sync_handler
continue
set $tf = (struct TrapFrame *)$x0
set var $tf->x[0] = 100
break *boot_error
continue
p/x boot_result
p gateway_state
```

恢复宏将栈中的 100 加载到 X0，返回值变为 150，异常次数仍增加 1，原自测失败。预期 boot_result=0x20、gateway_state=2。这里修改的是保存的寄存器，而不是 handler 当前的 X0（后者是指针）。这与 xv6 的 `p->trapframe->a0 = result` 原理相似。

## 16. 实际静态构建检查

本次从 02-J 源码 ZIP 重建工程，提取 03-A 的三个新增文件，再加入本节代码，使用 Clang `--target=aarch64-none-elf` 和 LLD 分别静态编译链接 O0/O2。实际结果如下：

| 项目 | O0 | O2 |
|---|---:|---:|
| text（含只读数据） | 19954 B | 17796 B |
| data | 8 B | 8 B |
| bss（含栈） | 65704 B | 65704 B |
| 未解析外部符号 | 无 | 无 |
| exception_vectors | 0x40080800 | 0x40080800 |
| exception_vectors_end | 0x40081000 | 0x40081000 |
| sync_entry | 0x40084280 | 0x40083a50 |
| sync_eret | 0x4008433c | 0x40083b0c |
| irq_entry | 0x40084340 | 0x40083b10 |
| exception_test_svc | 0x40084424 | 0x40083bf4 |
| exception_test_resume | 0x40084428 | 0x40083bf8 |
| exception_count | 0x40085020 | 0x40085020 |
| __stack_top | 0x400950c0 | 0x400950c0 |

两个版本均通过向量表 2048 字节长度及对齐的链接断言。实际地址随工具链和链接顺序变化，GDB 实验使用符号而非硬编码地址。

实际 O2 自测函数反汇编：

```asm

/tmp/b3/10_edge_gateway/build/O2/boot.elf:	file format elf64-littleaarch64

Disassembly of section .text:

0000000040083be8 <exception_self_test>:
40083be8: d2800140     	mov	x0, #0xa                // =10
40083bec: d2800281     	mov	x1, #0x14               // =20
40083bf0: d28003c9     	mov	x9, #0x1e               // =30

0000000040083bf4 <exception_test_svc>:
40083bf4: d4000841     	svc	#0x42

0000000040083bf8 <exception_test_resume>:
40083bf8: 8b010000     	add	x0, x0, x1
40083bfc: 8b090000     	add	x0, x0, x9
40083c00: d65f03c0     	ret
```

验证限制：环境没有 GNU AArch64 GCC、QEMU System 和 GDB multiarch。以上为实际静态构建，不是目标机实测；未执行 SVC、ERET、GDB 或串口验收。保留课堂逻辑，仅压缩等价代码格式、新增栈对齐断言，并明确自测插入位置。不能据此声称所有通用寄存器都已通过动态测试。

## 17. 常见问题与后续联系

| 问题 | 排查 |
|---|---|
| exception.h 找不到 | 检查 ASFLAGS 的 -Iinclude |
| 向量长度/对齐错误 | 检查 `.balign 2048`、16 个槽位、链接断言 |
| SVC 后停在 exception_halt | 检查 EL1h、VBAR_EL1、向量偏移 |
| panic Unexpected IRQ | 本节 IRQ 尚未实现，保持 DAIF.I=1 |
| SVC 自测不为 60 | 检查保存偏移、X9 是否先保存、ELR 是否被错误增加 |
| SP 恢复不一致 | 检查 SAVE/RESTORE 的 288 字节分配与释放 |
| GDB bt 不完整 | 手写异常入口未提供完整异常栈展开描述，直接检查 TrapFrame |
| O2 局部变量不可见 | 用寄存器和内存地址检查实际状态 |

对应 xv6：kernelvec.S → vectors.S；trapframe/内核栈保存区 → TrapFrame；scause → ESR；sepc → ELR；sstatus 相关字段 → SPSR；SRET → ERET。Linux ARM64 源码后续可关注 `arch/arm64/kernel/entry.S`、`entry-common.c` 和 `arch/arm64/include/asm/ptrace.h`。Linux 实现比本实验复杂得多。

参考资料：Arm Architecture Reference Manual for A-profile architecture（DDI0487，异常模型与 ERET）；[Linux arm64 entry.S](https://github.com/torvalds/linux/blob/v6.12/arch/arm64/kernel/entry.S)；[QEMU GDB usage](https://www.qemu.org/docs/master/system/gdb.html)。

## 18. 实验验收与课程进度

- [ ] 理解 16 个向量入口及 EL1h 的两个主要入口。
- [ ] 区分硬件与软件保存的上下文。
- [ ] 验证 TrapFrame 288 字节及字段偏移。
- [ ] 完成上下文保存和恢复汇编。
- [ ] 完成同步异常 C handler。
- [ ] SVC 自测返回 60、异常次数增加 1。
- [ ] GDB 验证 SP 与通用寄存器恢复。
- [ ] 理解 SVC 与 ECALL 的返回地址差异。
- [ ] 修改保存的 X0 后观察自测失败（0x20）。

第三章理论已覆盖 2/6 节。下一节 03-C：GICv2 与 ARM Generic Timer（重点实验），实现 IAR/EOIR、PPI、周期性定时 IRQ；随后 03-D 将实现 UART 中断和环形缓冲区。

## 19. 思考题

1. 为什么异常向量表有 16 个入口？
2. EL1h 同步异常及 IRQ 的偏移分别是多少？
3. CPU 是否自动保存 X0～X30？
4. 为什么不能仅保存普通 caller-saved 寄存器？
5. TrapFrame 的大小如何计算？
6. 为什么在读取系统寄存器之前必须保存 X9/X10？
7. `mov x0,sp` 的作用是什么？
8. RET 与 ERET 有什么区别？
9. ERET 是否自动恢复通用寄存器？
10. 为什么 SVC 不需要 ELR+4？
11. 如何设置异常返回后的 X0？
12. 为什么 IRQ 不用 ESR 判断中断源？
13. 为什么 IRQ handler 现在不能直接返回？
14. 为什么当前实现不适合 EL0 异常？
15. 修改 tf->sp 能否改变恢复后的 SP？
16. 为什么当前不用保存 SIMD 寄存器？
17. 为什么要在调用 C handler 前保存 ELR/SPSR？
18. 本次 SVC 自测是否证明整个异常框架正确？

## 20. 参考答案

1. 四类异常来源乘以四种异常类型（Sync、IRQ、FIQ、SError）。
2. 0x200 和 0x280，相对于 VBAR_EL1。
3. 不会，需要软件保存。
4. 异步异常可能在任意指令边界进入，被中断程序未主动准备 ABI 调用；本实验统一保存所有通用寄存器。
5. (31+5)*8=288 B，且是 16 的倍数。
6. 因为 MRS 会覆盖目标通用寄存器，必须先保存原值。
7. 传入 TrapFrame 首地址作为 C handler 的第一个参数。
8. RET 通常从 X30 取返回地址；ERET 使用 ELR/SPSR 恢复 PC 和 PSTATE。
9. 不会，必须先使用 LDP/LDR 恢复。
10. SVC 的 ELR 已指向下一条指令，再加 4 会跳过指令。
11. 修改 tf->x[0]，由 RESTORE_CONTEXT 恢复。
12. IRQ 源由 GIC 提供，ESR/FAR 并非 IRQ 原因。
13. 尚未实现中断应答、源处理及结束流程；直接返回可能反复进入中断。
14. 当前 SP 字段假定原程序使用 SP_EL1，没有单独保存 SP_EL0，其他来源也未接入恢复入口。
15. 不能，本版本以固定加 288 的方式释放异常栈帧。
16. 当前整个目标代码按 general-regs-only 编译且没有使用 SIMD/FP 的汇编；扩展到使用 SIMD 的环境需要另行设计上下文保存。
17. 后续异常可能覆盖这些系统寄存器，提前保存使原始返回信息保留在内存中，但仍不意味着已支持安全嵌套异常。
18. 不能，只检查选定 SVC 路径、部分寄存器和返回结果；还需要真实 IRQ、其他异常和更完整的动态测试。
