# Chapter 03-A：ARM64 异常级别与特权寄存器

> 工业边缘网关学习路线 · Chapter 03（ARM64 系统架构）· 第 1/6 节
>
> 实验平台：Ubuntu x86_64，QEMU ARM64 virt，Cortex-A57，单核，128 MiB RAM，GNU AArch64 交叉工具链。
>
> 本节基于 02-J Edge Gateway Bare-Metal V0.1，只新增 CPU 状态读取模块。不重复实现启动、UART、Shell 和运行库。

## 1. 学习目标与范围

- 理解 EL0～EL3 的典型用途，重点掌握 EL0/EL1。
- 掌握 MRS/MSR、CurrentEL、SPSel、PSTATE、DAIF 的基本用法。
- 理解 IRQ 屏蔽和临界区中断状态保存、恢复。
- 认识 SCTLR_EL1、VBAR_EL1、MPIDR_EL1、CNTFRQ_EL0。
- 通过串口和 GDB 验证当前执行环境。

本节以理论和轻量实验为主。EL2 虚拟化、EL3 安全固件以及完整异常级别切换不展开。

第三章后续安排：03-B 异常向量表、Trap Frame 与 ERET；03-C GICv2 与 Generic Timer；03-D UART 中断与环形缓冲区（整合网关）；03-E MMU 与页表；03-F Cache、TLB 与内存屏障。

## 2. ARM64 异常级别

```text
高特权（典型模型）
+---------------------------------------+
| EL3  Secure Monitor / TF-A BL31       |
+---------------------------------------+
| EL2  Hypervisor / KVM                  |
+---------------------------------------+
| EL1  Linux Kernel / 当前裸机网关       |
+---------------------------------------+
| EL0  用户态 C/C++ 应用                 |
+---------------------------------------+
低特权
```

| 级别 | 典型职责 | 学习重点 |
|---|---|---|
| EL0 | 用户程序 | 重点 |
| EL1 | OS 内核、驱动及本项目裸机环境 | 重点 |
| EL2 | 虚拟机管理 | 了解 |
| EL3 | 安全监控固件 | 了解 |

并不是所有 CPU 或启动配置都提供全部异常级别；安全状态和异常级别也不能简单画等号。Linux 在部分虚拟化配置下可运行于 EL2。

与 xv6 RISC-V 对照：U-mode 类似 EL0，S-mode 类似 EL1；M-mode 与 EL3 并无一一对应关系，RISC-V H 扩展也不能直接等同于整个 EL2 模型。

## 3. 异常进入和返回

以 Linux 用户程序调用 write 为例：

```text
EL0: write() -> SVC #0                         返回用户代码
                    |                              ^
                    v                              | ERET
EL1:          异常向量 -> 保存通用寄存器 -> 处理 -> 恢复上下文
```

在典型的 EL0 到 EL1 异常路由中，CPU 保存返回地址到 ELR_EL1，保存原 PSTATE 到 SPSR_EL1，并选择异常向量入口。同步异常还提供 ESR_EL1 等诊断信息。硬件不会自动将 X0～X30 全部压栈，完整上下文由异常入口软件保存。

BL/BLR 普通函数调用只改变控制流并保存返回地址，不提升异常级别。ERET 使用 ELR_EL1、SPSR_EL1 恢复执行状态；RET 则通常使用 X30 作为返回目标。

| xv6 RISC-V | ARM64 对应概念 |
|---|---|
| ECALL | SVC |
| stvec | VBAR_EL1 |
| sepc | ELR_EL1 |
| scause | ESR_EL1 |
| stval | FAR_EL1（仅在相应异常有效） |
| trapframe | 异常上下文 / Linux pt_regs |
| SRET | ERET |

## 4. 系统寄存器与 MRS / MSR

```asm
mrs x0, CurrentEL       // 系统寄存器 -> 通用寄存器
msr VBAR_EL1, x0        // 通用寄存器 -> 系统寄存器
isb                    // 同步后续指令执行环境
```

LDR/STR 访问内存或 MMIO，而 MRS/MSR 访问处理器系统寄存器（或特定 PSTATE 字段）。并非所有系统寄存器都允许写入，也并非所有 EL 都可访问它们。

| 寄存器 | 功能 |
|---|---|
| CurrentEL | 当前异常级别 |
| SPSel | 当前 SP 选择 |
| DAIF | Debug、SError、IRQ、FIQ 屏蔽 |
| VBAR_EL1 | EL1 异常向量表基地址 |
| ESR_EL1 | 异常综合信息 |
| ELR_EL1 | 异常返回地址 |
| SPSR_EL1 | 异常前状态 |
| FAR_EL1 | 某些地址相关异常的故障地址 |
| SCTLR_EL1 | EL1 地址转换及 Cache 等控制 |
| TTBR0_EL1 / TTBR1_EL1 | 地址转换表基址及相关信息 |
| TCR_EL1 | 地址转换配置 |
| MAIR_EL1 | 内存属性编码 |
| MPIDR_EL1 | CPU 亲和性标识等信息 |
| CNTFRQ_EL0 | Generic Timer 系统计数频率 |
| CNTV_CTL_EL0 / CNTV_TVAL_EL0 | 虚拟定时器控制 / 相对计数值 |

寄存器名称中的 EL0 并不保证用户态无条件可访问：例如定时器访问还受其他控制寄存器约束。

## 5. CurrentEL 与启动代码

```text
CurrentEL[63:4] = RES0
CurrentEL[3:2]  = EL
CurrentEL[1:0]  = RES0
```

| 原始值 | EL |
|---|---|
| 0x04 | EL1 |
| 0x08 | EL2 |
| 0x0C | EL3 |

普通 EL0 代码不能直接读取 CurrentEL。当前 start.S 已经包含：

```asm
mrs x0, CurrentEL
lsr x0, x0, #2
cmp x0, #1
b.ne boot_error
```

C 中可以使用 `(value >> 2) & 3` 提取字段。当前 QEMU 参数为 `-machine virt,gic-version=2,secure=off,virtualization=off`，以 ELF Loader 方式启动，预期 EL1；如果改变固件、CPU 或虚拟化配置，必须重新检查。

## 6. SP_EL0、SP_EL1 与 SPSel

```text
EL1 执行指令中的 SP
        |
        +--- SPSel.SP = 0 ---> SP_EL0 (EL1t)
        |
        +--- SPSel.SP = 1 ---> SP_EL1 (EL1h)
```

各实现的异常级别具有对应的栈指针寄存器（SP_EL0～SP_EL3）。EL0 使用 SP_EL0。EL1 可以选择 SP_EL0 或 SP_EL1。

当前启动代码：

```asm
msr SPSel, #1
ldr x0, =__stack_top
mov sp, x0
```

切换 SPSel 只是选择寄存器，不会复制旧 SP 或栈数据。切换到未初始化的 SP 后执行 C 函数可能破坏内存。

## 7. PSTATE 与 DAIF

PSTATE 是处理器状态的集合，包括 NZCV、DAIF、异常级别、SP 选择等，不是可以通过一条 MRS 读取全部字段的普通系统寄存器。GDB 的 `$cpsr` 是 AArch64 状态的调试器表示。

```text
DAIF 位域：        [9] [8] [7] [6]
                   D   A   I   F
屏蔽类型：         DBG SError IRQ FIQ
DAIFSet/Clr 立即数： 3   2   1   0
```

1 表示设置相应屏蔽位，0 表示解除；实际异常路由还取决于 EL 和其他控制设置。

```asm
msr DAIFSet, #0xf    // 设置 D A I F
msr DAIFSet, #2      // 设置 I，屏蔽 IRQ
msr DAIFClr, #2      // 清除 I，解除 IRQ 屏蔽
```

DAIF 寄存器中的 I 是 bit 7，但 DAIFSet/Clr 的立即数 I 是 bit 1，因此用 `#2` 而不是 `#128`。

| 操作 | DAIF（假设初始 0x3C0） |
|---|---|
| 全部屏蔽 | 0x3C0 |
| 仅解除 IRQ 屏蔽 | 0x340 |
| 再次屏蔽 IRQ | 0x3C0 |

屏蔽 DAIF 不会阻止所有同步异常（例如 SVC）。解除 IRQ 屏蔽也不会自动启用 GIC 或 UART 中断源。当前实验尚未建立可恢复 IRQ handler，因此不要在本节实际解除 IRQ 屏蔽。

### 7.1 临界区保存与恢复

与 xv6 的 push_off/pop_off 类似，需要保存进入临界区之前的中断状态，而非退出时无条件开启 IRQ。

```c
#include <stdint.h>

static inline void irq_disable(void)
{
    __asm__ volatile("msr daifset, #2" ::: "memory");
}

static inline void irq_enable(void)
{
    __asm__ volatile("msr daifclr, #2" ::: "memory");
}

static inline uint64_t irq_save(void)
{
    uint64_t flags;
    __asm__ volatile("mrs %0, daif\n"
                     "msr daifset, #2"
                     : "=r"(flags) : : "memory");
    return flags;
}

static inline void irq_restore(uint64_t flags)
{
    __asm__ volatile("msr daif, %0" : : "r"(flags) : "memory");
}
```

```c
uint64_t flags = irq_save();
/* 临界区 */
irq_restore(flags);
```

这里恢复的是整个 DAIF，要求临界区中没有需要保留的独立 DAIF 变更。嵌套使用时，每层保存自己的 flags，并按逆序恢复。以上为后续实验预备知识，本节不调用这些接口。

`"memory"` 是编译器屏障，不等于 DMB/DSB 硬件屏障。关闭当前 CPU 的 IRQ 不能阻止其他 CPU 访问共享资源，也不能代替多核锁。

## 8. SCTLR_EL1 与其他寄存器

| 位 | 名称 | 基本作用 |
|---|---|---|
| 0 | M | EL1&0 地址转换使能 |
| 2 | C | 数据访问 Cache 控制 |
| 12 | I | 指令 Cache 控制 |

```c
uint64_t sctlr;
__asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
int mmu_enabled = (sctlr >> 0) & 1;
int dcache_enabled = (sctlr >> 2) & 1;
int icache_enabled = (sctlr >> 12) & 1;
```

这些位用于观察控制状态，而不是证明某次访问实际命中 Cache。具体访问属性还受内存类型、地址转换与其他架构控制影响。开启 MMU 需要先建立正确的页表及配置，本节只读不写。

VBAR_EL1 需 2 KiB 对齐；02-J 已实现异常向量表和链接断言。MPIDR_EL1 包含 Aff0～Aff3 等亲和性信息，不能把整个寄存器当成 CPU 数量。CNTFRQ_EL0 是系统计数器频率，不是 CPU 主频，后续用于定时器周期计算。

## 9. Lab 03-A：建立 CPU 状态读取模块

前提：已存在 02-J 工程 `10_edge_gateway`，使用上一节讲义或源码 ZIP 重建均可。

```bash
cd ~/Embedded-Edge-Gateway/labs
mkdir -p 03_system
cp -r 02_baremetal/10_edge_gateway 03_system/01_exception_level
cd 03_system/01_exception_level
rm -rf build
```

以上命令假设目标目录尚不存在；若已存在，直接进入现有目录，避免重复复制形成嵌套目录。

```text
01_exception_level/
├── boot/                  # 复用 start.S、vectors.S
├── drivers/               # 复用 uart.c
├── kernel/
│   ├── main.c             # 新增 cpu_show_state 调用
│   └── cpu.c              # 新增
├── include/
│   ├── sysreg.h           # 新增
│   ├── cpu.h              # 新增
│   └── ...                # 复用其他头文件
├── services/              # 复用 sensor.c
├── app/                   # 复用 shell.c、command.c
├── lib/                   # 复用 memory/string/printf
├── debug/                 # 复用 gateway.gdb
├── linker.ld              # 不变
└── Makefile               # 加入 kernel/cpu.c
```

只新增三个文件、修改两个文件。其余代码保持 02-J 版本不变。

### 9.1 `include/sysreg.h` 完整代码

```c
#ifndef SYSREG_H
#define SYSREG_H

#include <stdint.h>

#define DEFINE_SYSREG_READER(name, reg) \
    static inline uint64_t name(void)  \
    {                                 \
        uint64_t value;               \
        __asm__ volatile("mrs %0, " #reg : "=r"(value)); \
        return value;                 \
    }

DEFINE_SYSREG_READER(read_currentel, CurrentEL)
DEFINE_SYSREG_READER(read_spsel, SPSel)
DEFINE_SYSREG_READER(read_daif, DAIF)
DEFINE_SYSREG_READER(read_sctlr, SCTLR_EL1)
DEFINE_SYSREG_READER(read_vbar, VBAR_EL1)
DEFINE_SYSREG_READER(read_mpidr, MPIDR_EL1)
DEFINE_SYSREG_READER(read_cntfrq, CNTFRQ_EL0)

#endif
```

### 9.2 `include/cpu.h` 完整代码

```c
#ifndef CPU_H
#define CPU_H

void cpu_show_state(void);

#endif
```

### 9.3 `kernel/cpu.c` 完整代码

```c
#include <stdint.h>
#include "sysreg.h"
#include "kprintf.h"
#include "cpu.h"

void cpu_show_state(void)
{
    uint64_t el = read_currentel();
    uint64_t spsel = read_spsel();
    uint64_t daif = read_daif();
    uint64_t sctlr = read_sctlr();
    uint64_t vbar = read_vbar();
    uint64_t mpidr = read_mpidr();
    uint64_t cntfrq = read_cntfrq();

    kprintf("\n===== CPU State =====\n");
    kprintf("CurrentEL : EL%u\n", (unsigned int)((el >> 2) & 3));
    kprintf("SPSel     : %u\n", (unsigned int)(spsel & 1));
    kprintf("DAIF      : 0x%llX\n", (unsigned long long)daif);
    kprintf("IRQ mask  : %u\n", (unsigned int)((daif >> 7) & 1));
    kprintf("SCTLR_EL1 : 0x%016llX\n", (unsigned long long)sctlr);
    kprintf("MMU       : %u\n", (unsigned int)(sctlr & 1));
    kprintf("DCache    : %u\n", (unsigned int)((sctlr >> 2) & 1));
    kprintf("ICache    : %u\n", (unsigned int)((sctlr >> 12) & 1));
    kprintf("VBAR_EL1  : %p\n", (void *)(uintptr_t)vbar);
    kprintf("MPIDR_EL1 : 0x%llX\n", (unsigned long long)mpidr);
    kprintf("CNTFRQ    : %llu Hz\n", (unsigned long long)cntfrq);
    kprintf("=====================\n\n");
}
```

### 9.4 宏展开和格式化参数

`#reg` 是预处理器字符串化运算符。`DEFINE_SYSREG_READER(read_currentel, CurrentEL)` 展开后相当于：

```c
static inline uint64_t read_currentel(void)
{
    uint64_t value;
    __asm__ volatile("mrs %0, " "CurrentEL" : "=r"(value));
    return value;
}
```

`%0` 对应第一个输出操作数，`=r` 让编译器分配通用寄存器并将结果作为输出。`volatile` 防止该汇编被当作无用计算消除，但它不是通用内存屏障。这些读取函数不需要访问 MMIO。

`kprintf` 使用上一章实现的格式化函数，`%llu`、`%llX` 显式传入 unsigned long long，`%p` 传入 void *，避免可变参数类型错误。`%016llX` 表示至少 16 位十六进制字符并补零。

### 9.5 修改 kernel/main.c

头文件区新增：

```c
#include "cpu.h"
```

在成功路径末尾修改为（保留之前的启动自检与错误处理）：

```c
    gateway_state = GATEWAY_READY;
    LOG_INFO("System ready");
    uart_puts("\n");
    cpu_show_state();
    gateway_ready_checkpoint();
    shell_run();
```

启动汇编不变，异常向量初始化仍在 UART 与状态读取之前完成。正常运行进入永久 Shell，不会返回 boot_success。

### 9.6 修改 Makefile

```makefile
C_SRCS := kernel/main.c kernel/cpu.c drivers/uart.c lib/memory.c lib/string.c lib/printf.c \
    services/sensor.c app/shell.c app/command.c
ASM_SRCS := boot/start.S boot/vectors.S
```

其他规则保持 02-J 原样。链接脚本、RAM 基址、64 KiB 栈和向量表对齐断言不变。

```bash
make clean
make OPT=-O0
make undefined
make run
```

### 9.7 预期串口输出

```text
[INFO] System ready

===== CPU State =====
CurrentEL : EL1
SPSel     : 1
DAIF      : 0x3C0
IRQ mask  : 1
SCTLR_EL1 : <实际寄存器值>
MMU       : 0
DCache    : <实际状态>
ICache    : <实际状态>
VBAR_EL1  : <实际向量表地址>
MPIDR_EL1 : <实际寄存器值>
CNTFRQ    : <实际计数器频率> Hz
=====================

gateway>
```

这些是当前启动路径的预期，不是目标机日志。SCTLR_EL1、MPIDR_EL1、CNTFRQ 的完整数值以实际运行结果为准。仍可输入 `stats`，检查原网关默认统计 sum=2350、average=293、alarm_bitmap=0x48。

## 10. GDB 验证

终端一：

```bash
make debug OPT=-O0
```

终端二：

```bash
gdb-multiarch build/O0/boot.elf
```

```gdb
set architecture aarch64
target remote 127.0.0.1:1234
break *boot_error
tbreak *cpu_show_state
continue
```

如果停在 boot_error，先定位启动错误；不要直接假定已经到达 cpu_show_state。

### 10.1 执行级别和栈状态

```gdb
p/x $cpsr
p/d ($cpsr >> 2) & 3
p/x $cpsr & 0xf
p/x $sp
p/x $sp & 0xf
p $sp >= (unsigned long)&__stack_bottom && $sp <= (unsigned long)&__stack_top
```

预期 EL=1、模式=5（EL1h）、SP 16 字节对齐且位于栈区。`$cpsr` 的 NZCV 可能随此前指令变化，不要求完整寄存器值固定。

### 10.2 DAIF

```gdb
p/x $cpsr & 0x3c0
p/d ($cpsr >> 7) & 1
```

预期 0x3C0、IRQ mask=1。

### 10.3 向量表

```gdb
p/x &exception_vectors
p/x (unsigned long)&exception_vectors & 0x7ff
p/d (unsigned long)&exception_vectors_end - (unsigned long)&exception_vectors
```

预期对齐余数=0，长度=2048。与随后串口显示的 VBAR_EL1 对照。不要将本讲义的 Clang 链接地址硬编码到自己的 GNU GCC 调试命令中。

### 10.4 MRS 指令

```gdb
disassemble /r cpu_show_state
```

O0 可能调用独立的 read_* 函数，可执行：

```gdb
disassemble /r read_currentel
```

找到 MRS 的实际地址后设置临时断点，用 `si` 执行该指令并查看其目标寄存器。`finish` 返回时可检查 X0（uint64_t 返回值）。O2 版本通常直接内联 MRS。不要假定所有 MRS 都写 X0。

```gdb
continue
```

返回串口终端观察输出，并执行 `stats` 确认原功能未受影响。如果 GDB 暂停 CPU，UART 不会继续处理输入，需要先 continue。

## 11. 实际静态构建检查

本次从 02-J 完整源码 ZIP 解压后应用上述三个新增文件、main.c 和 Makefile 修改。使用 Clang `--target=aarch64-none-elf` 与 LLD，分别编译所有目标端 C/汇编文件并链接，保留 freestanding、`-mgeneral-regs-only` 等配置；未使用 GNU GCC 专属的循环模式优化选项。

| 检查项 | O0 | O2 |
|---|---:|---:|
| AArch64 ELF 入口 | 0x40080000 | 0x40080000 |
| exception_vectors | 0x40080800 | 0x40080800 |
| exception_vectors_end | 0x40081000 | 0x40081000 |
| cpu_show_state | 0x40081648 | 0x40081460 |
| __stack_top | 0x400950B0 | 0x400950B0 |
| text（size 统计） | 18701 B | 16703 B |
| data | 8 B | 8 B |
| bss（含预留栈） | 65696 B | 65696 B |
| nm -u 未定义符号 | 无 | 无 |

两种构建均通过链接脚本的向量表长度、对齐及内存边界断言。

实际 Clang O2 编译器输出中的 MRS 指令（摘录，省略其他指令，不是完整函数）：

```asm
mrs x24, CurrentEL
mrs x25, SPSel
mrs x22, DAIF
mrs x23, SCTLR_EL1
mrs x21, VBAR_EL1
mrs x20, MPIDR_EL1
mrs x19, CNTFRQ_EL0
```

说明编译器将读取函数内联，并选择不同寄存器保存结果，以便后续格式化输出。寄存器值本身尚未在 QEMU 中读取验证。

**验证限制：** 当前检查环境没有 GNU AArch64 GCC、QEMU System 和 GDB multiarch，未实际运行裸机或执行 GDB 命令。上述静态构建是真实检查结果，串口和系统寄存器运行状态仍需在目标环境验证。没有修改上一章网关业务逻辑，也没有额外实现 EL 切换实验。

## 12. 验收清单与常见问题

- [ ] 理解 EL0～EL3 典型职责和 xv6 对照。
- [ ] 掌握 MRS/MSR 与 LDR/STR 区别。
- [ ] 理解 SPSel 与 SP_EL0/SP_EL1。
- [ ] 理解 DAIF 立即数与寄存器位的对应关系。
- [ ] 能解释 irq_save/irq_restore 和多核锁的区别。
- [ ] 完成三个新文件及两个修改文件。
- [ ] 在目标环境验证 CPU State 与 GDB 状态一致。
- [ ] 验证 `stats` 等原网关功能正常。

常见问题：

| 现象 | 排查 |
|---|---|
| undefined reference to cpu_show_state | 检查 Makefile 是否添加 kernel/cpu.c |
| cpu.h 或 sysreg.h 找不到 | 检查 include 路径及文件名 |
| 没有输出 | 检查 GDB 是否暂停、是否命中 boot_error、UART 配置 |
| CurrentEL 不符合预期 | 检查 QEMU 启动方式及虚拟化配置 |
| VBAR 与符号地址不一致 | 检查 ELF 是否与运行镜像一致，exception_init 是否执行 |
| O2 找不到 read_currentel 函数 | 可能已内联，反汇编 cpu_show_state |

## 13. 本节总结与项目联系

本节需要重点记住：EL0 是典型用户态，EL1 是典型内核态；MRS/MSR 访问系统寄存器；SPSel 决定当前 SP；DAIF 控制异常屏蔽；SCTLR_EL1 管理 MMU/Cache 相关控制；异常上下文并非全部由硬件保存。

与后续网关开发最相关的是 IRQ 屏蔽、保存与恢复以及正确配置异常入口。下一节 03-B 将在 02-I 最小异常捕获基础上构建可恢复的异常上下文，不重复完整系统启动流程。

参考资料（供后续查阅）：Arm Architecture Reference Manual for A-profile architecture：https://developer.arm.com/documentation/ddi0487/latest/ ；QEMU GDB 调试文档：https://www.qemu.org/docs/master/system/gdb.html 。

## 14. 思考题

1. ARM64 为什么需要不同的异常级别？
2. Linux 用户程序、内核通常运行在哪个 EL？
3. MRS 与 MSR 有何区别？
4. 普通 BL 能否切换异常级别？
5. CurrentEL 为 0x04 表示什么？
6. EL1t 与 EL1h 区别是什么？
7. DAIFSet #2 与 DAIFClr #2 分别做什么？
8. 为什么立即数是 2，而 DAIF 的 I 位却是 bit 7？
9. 为什么关闭 IRQ 不能代替多核锁？
10. 为什么临界区退出时应该恢复旧状态？
11. SCTLR_EL1 的 M、C、I 位各是什么？
12. CPU 进入异常时是否自动保存所有 X 寄存器？
13. CNTFRQ_EL0 是否代表 CPU 主频？
14. `"memory"` clobber 能否代替 DMB？
15. 为什么 GDB 的 VBAR 地址需要与本次 ELF 对照？

## 15. 参考答案

1. 硬件权限隔离、防止低特权程序破坏系统，并支持虚拟化与安全监控。
2. 通常分别为 EL0、EL1；某些 Linux 虚拟化配置存在例外。
3. MRS 读取系统寄存器，MSR 写入系统寄存器或设置相关 PSTATE 字段。
4. 不能。BL 是普通函数调用。
5. EL1，提取 bits[3:2] 得到 1。
6. EL1t 使用 SP_EL0，EL1h 使用 SP_EL1。
7. 分别设置、清除 IRQ 屏蔽位 I。
8. DAIFSet/Clr 的四位立即数按 D/A/I/F 映射，I 对应立即数 bit 1；DAIF 实际字段位于 bit 7。
9. 它只影响当前 CPU 的相关中断接收，其他 CPU 仍可能访问共享资源。
10. 原 IRQ 状态可能已经是屏蔽，直接开启会破坏嵌套临界区等原有状态。
11. 分别是地址转换使能、数据 Cache 控制、指令 Cache 控制。
12. 不会。异常入口软件需要保存通用寄存器上下文。
13. 不是，它是 Generic Timer 系统计数器频率。
14. 不能。它约束编译器，不提供硬件内存顺序保证。
15. 不同编译器、优化级别和代码布局可能产生不同链接地址；运行镜像必须与调试 ELF 匹配。
