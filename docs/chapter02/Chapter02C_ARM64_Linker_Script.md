# Chapter 02-C：Linker Script 链接脚本详解

> ARM64 嵌入式 Linux 工业边缘数据采集与异常监测网关 · 第二章第三节
>
> 环境：Ubuntu 24.04，GNU AArch64 交叉工具链，QEMU 8.2.2 virt，Cortex-A57，单核，128 MiB RAM。
> 本节实验验收清单 18/18 已由学习者勾选；未收到原始运行日志。讲义中的 Clang/LLD 构建结果与 GNU/QEMU 预期结果分别标注。

## 1. 学习目标与前后联系

上一节使用 `ld -Ttext=0x40080000 -e _start` 启动纯汇编程序。本节将入口、代码、常量、可写数据、零初始化数据以及栈统一交给自定义链接脚本管理。暂不设置 SP、不调用 C 函数、不初始化 BSS；下一节才真正建立栈。

学习目标：理解输入节与输出节，掌握 ENTRY、MEMORY、SECTIONS、位置计数器、ALIGN、KEEP、NOLOAD、链接器符号、VMA/LMA、PHDRS、ASSERT；能够使用 Map、ELF 工具和 GDB 验证地址布局。

## 2. 为什么需要链接脚本

```text
start.S ──汇编──► start.o ──┐
                           ├──► ld ──► boot.elf ──► QEMU Loader
layout.c ─编译──► layout.o ─┘     ▲          │
                                 │          └──► objcopy ─► boot.bin
                              linker.ld
```

汇编器和编译器生成可重定位目标文件，链接器解析外部符号、分配地址、执行重定位并生成 ELF。链接脚本描述如何组织这些地址，而不是由 CPU 执行的代码。即使未指定脚本，GNU ld 也会采用默认脚本。

```bash
aarch64-linux-gnu-ld --verbose > default_linker.txt
less default_linker.txt
```

默认脚本通常面向常规 ELF 程序。本实验需要保证程序位于 virt RAM 内，预留低端 RAM，启动代码在前，栈与数据不重叠。

## 3. 输入节与输出节

```text
start.o         layout.o           uart.o（举例）
.text.boot      .text              .text
.text           .rodata            .bss
                .data
                .bss
    │               │                 │
    └───────────────┴─────────────────┘
                    ▼ linker.ld
       ┌─────────┬─────────┬─────────┬─────────┐
       │ .text   │ .rodata │ .data   │ .bss    │  输出节
       └─────────┴─────────┴─────────┴─────────┘
```

输入节来自 `.o`，输出节是最终 ELF 中的组织单位。如下规则将所有文件的 `.text` 输入节收集为 `.text` 输出节：

```ld
.text : { *(.text) }
```

`*` 在括号外匹配文件名；括号内匹配输入节名。`start.o(.text.boot)` 仅选择指定目标文件中的启动节。`*(.text .text.*)` 同时匹配普通代码和函数子节，比 `*(.text*)` 的匹配范围更明确。`-ffunction-sections` 常生成 `.text.add_value` 等节，`-fdata-sections` 类似。

| 节 | 典型内容 | 类型（本实验） |
|---|---|---|
| .text | 指令 | PROGBITS |
| .rodata | 常量、字符串 | PROGBITS |
| .data | 非零初始化可写全局/静态对象 | PROGBITS |
| .bss | 零初始化或未显式初始化对象 | NOBITS |
| .stack | 链接脚本预留的栈 | NOBITS |

`int x=0;` 通常也会进入 BSS。优化、属性和编译参数可能改变节归属。局部自动变量不等于 BSS，通常由栈或寄存器承载。

## 4. ENTRY：入口与排列顺序

```ld
ENTRY(_start)
```

ENTRY 设置 ELF 的 e_entry，不会自动调整启动代码的排列，也不会直接改变 CPU PC。加载器读取入口后才可能设置 PC。

```text
例：若 function_a = 0x40080000
       function_b = 0x40080020
       _start     = 0x40080040
则 ENTRY(_start) 使 e_entry = 0x40080040。
```

通过 `KEEP(*(.text.boot))` 放在普通 `.text` 匹配前，使本实验启动代码先被收集；若多个启动输入节，则还须保证其顺序符合要求。汇编中 `.section .text.boot,"ax"` 表示可分配且可执行的输入节。

## 5. MEMORY：内存区域

```ld
MEMORY {
    RAM (rwx) : ORIGIN = 0x40080000, LENGTH = 0x07F80000
}
```

QEMU RAM 起点 `0x40000000`，结束边界 `0x48000000`，容量 128 MiB。低端预留 `0x80000`（512 KiB），供可能存在的 DTB 等数据使用；实际 DTB 范围需要检查。

```text
高地址 0x48000000 ────────────────── RAM 结束边界（不包含）
                 │                 │
                 │ 127.5 MiB       │  链接器可用区域
                 │                 │  LENGTH = 0x07F80000
       0x40080000 ├─────────────────┤  ORIGIN(RAM)
                 │ 512 KiB 预留     │
低地址 0x40000000 └─────────────────┘
```

`ORIGIN(RAM)` 和 `LENGTH(RAM)` 可在表达式中使用。`rwx` 是链接器的区域选择属性，不会配置 MMU 或真实硬件权限，也不会改变 QEMU 内存大小。`> RAM` 将输出节分配给该区域。区域容量不足会在链接时报错。

## 6. SECTIONS、位置计数器与 ALIGN

```ld
SECTIONS {
    . = ORIGIN(RAM);
    .text : { *(.text.boot) *(.text .text.*) } > RAM
    .rodata : { *(.rodata .rodata.*) } > RAM
}
```

`.` 是 location counter。输出节外可用它描述当前地址；输出节内还涉及相对节的位置，不能把所有表达式当普通 C 指针。向前移动可形成间隔或扩大节，通常不可在节内向后移动。

示例：假设不需要额外对齐，按下列顺序放置各节。

| 操作 | 放置前 | 大小 | 放置后 |
|---|---|---|---|
| .text | 0x40080000 | 0x100 | 0x40080100 |
| .rodata | 0x40080100 | 0x40 | 0x40080140 |
| .data | 0x40080140 | 0x20 | 0x40080160 |
| .bss | 0x40080160 | 0x80 | 0x400801E0 |

```text
0x400801E0 ─┐ ← 最终 .
            │ .bss    0x80
0x40080160 ─┤
            │ .data   0x20
0x40080140 ─┤
            │ .rodata 0x40
0x40080100 ─┤
            │ .text   0x100
0x40080000 ─┘ ← 初始 .
```

`ALIGN(16)` 计算向上对齐值；单独求值不会自动推进位置计数器，需赋值或用于输出节地址。

```ld
. = ALIGN(16);
/* 或直接指定输出节起点 */
.data ALIGN(16) : { *(.data .data.*) } > RAM
```

对于 2 的幂 A，`aligned = (address + A - 1) & ~(A - 1)`。如 `0x40080103` 对齐到 16 字节变为 `0x40080110`，填充 13 字节；对齐到 64 字节为 `0x40080140`，填充 61 字节。

```text
0x40080103      0x40080110
     │ 13B padding │
─────┼─────────────┼──────► 高地址
     未对齐         16B 边界
```

注意当使用 MEMORY 多区域时，节地址安排与外部位置计数器的交互要结合实际脚本，不能假定所有写法在所有上下文完全等价。本实验用 `.data ALIGN(0x1000)` 明确起点。

## 7. KEEP 与垃圾回收

```ld
.text : {
    KEEP(*(.text.boot))
    *(.text .text.*)
} > RAM
```

编译 `-ffunction-sections -fdata-sections` 配合链接 `--gc-sections` 可删除不可达输入节。KEEP 保留匹配的节，即使普通调用关系无法发现它，例如向量表或初始化表。入口所在节通常本身是 GC 根；KEEP 并非入口存活的唯一原因。本实验不启用 GC，避免用于观察的未引用 C 数据被删除。

## 8. 链接器符号：地址不是变量内容

```ld
.bss (NOLOAD) : {
    __bss_start = .;
    *(.bss .bss.*)
    *(COMMON)
    . = ALIGN(8);
    __bss_end = .;
} > RAM
```

示例 `__bss_start=0x40080300`、`__bss_end=0x40080400`，表示左闭右开的 256 字节范围。

```text
高地址 0x40080400 ─────── __bss_end（不属于 BSS）
                  │     │
                  │ BSS │ 256 B
                  │     │
低地址 0x40080300 ─────── __bss_start
```

汇编取符号地址：

```asm
ldr x0, =__bss_start
ldr x1, =__bss_end
```

这通常是文字池加载伪指令，不是读取 BSS 第一个字节。`ldr x2,[x0]` 才访问该地址的内容。

```c
#include <stdint.h>
extern unsigned char __bss_start[];
extern unsigned char __bss_end[];
extern unsigned char __stack_top;
uintptr_t begin = (uintptr_t)__bss_start;  // 在函数中计算
uintptr_t end = (uintptr_t)__bss_end;
uintptr_t top = (uintptr_t)&__stack_top;
```

链接器定义 `__stack_top = 0x40090000;` 并不创建一个保存该值的 8 字节 C 对象。普通变量 `uint64_t stack_top=0x40090000;` 则有自己的存储地址。读取 `__stack_top` 而不是取地址可能访问错误位置。

`nm` 的 A/T/D/B 等字母表示符号所属类型或节类别，链接器符号也可能显示为节关联符号，而非全是 A。

## 9. NOLOAD 与栈空间

```ld
.stack ALIGN(16) (NOLOAD) : {
    __stack_bottom = .;
    . += 64K;
    __stack_top = .;
} > RAM :data
```

NOLOAD 在本实验产生 NOBITS 输出节，预留运行地址空间但没有对应的文件初始数据。它仍然可以处于 PT_LOAD 的内存范围内。不能把 NOLOAD 理解为不占 RAM 或加载器绝不会对区域写入。

```text
高地址 0x40091000 ─────── __stack_top / 初始 SP
                  │     │
                  │ ↓   │ 栈向低地址增长
                  │     │ 64 KiB = 0x10000
                  │     │
       0x40081000 ─────── __stack_bottom
                  │ BSS │
低地址            └─────┘
```

假设首次执行 `stp x29,x30,[sp,#-16]!`，SP 从 `0x40091000` 变成 `0x40090ff0`，旧 FP 写入 `[SP]`，LR 写入 `[SP+8]`。执行 `ldp x29,x30,[sp],#16` 恢复 SP。

链接脚本不会自动修改 SP，下一节才执行 `ldr x0,=__stack_top; mov sp,x0`。预留也不会自动阻止栈溢出，运行时需要栈水位或保护机制。

## 10. VMA、LMA、AT 与 LOADADDR

VMA 是运行地址，LMA 是加载地址；这些是链接器概念，不意味着必须有 MMU。当前 Generic Loader 直接加载到 RAM，VMA=LMA，初始化数据无须从 Flash 复制。

教学用 Flash/RAM 分离示例（不是当前 virt 地址配置）：

```ld
MEMORY {
    FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 1M
    RAM (rwx) : ORIGIN = 0x20000000, LENGTH = 128K
}
SECTIONS {
    .text : { *(.text .text.*) } > FLASH
    .rodata : { *(.rodata .rodata.*) } > FLASH
    .data : {
        __data_start = .;
        *(.data .data.*)
        __data_end = .;
    } > RAM AT> FLASH
    __data_load_start = LOADADDR(.data);
}
```

`AT(address)` 显式指定 LMA，`AT> FLASH` 从 FLASH 区域安排 LMA。链接器不会执行复制。若真实启动环境将初始数据放在 LMA，则启动代码须复制到 VMA（若加载器已经完成则不应重复依赖错误来源）。

```text
FLASH LMA                  RAM VMA
0x08001000 [100] ─────────► 0x20000000 [100]
0x08001004 [ 20] ─────────► 0x20000004 [ 20]
0x08001008 [ 35] ─────────► 0x20000008 [ 35]
0x0800100C [ 80] ─────────► 0x2000000C [ 80]
          复制 16 字节，由启动代码执行
```

| 表达式 | 意义 |
|---|---|
| ADDR(.data) | VMA |
| LOADADDR(.data) | LMA |
| SIZEOF(.data) | 节大小 |
| ORIGIN(RAM) | 区域起点 |
| LENGTH(RAM) | 区域容量 |
| ALIGN(16) | 计算对齐地址 |

## 11. PHDRS：Section 与 Segment

```ld
PHDRS {
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}
```

PF_R=4、PF_W=2、PF_X=1，因此 5=RX、6=RW。`> RAM :text` 指定内存区域与加载段。`.rodata` 与 `.text` 同属 RX 段是本次简化设计；更严格的权限隔离可以额外创建 R 段。

```text
ELF 输出节                Program Header
.text    ────┐
.rodata  ────┴──────────► PT_LOAD text (R E)
.data    ────┐
.bss     ────┼──────────► PT_LOAD data (RW)
.stack   ────┘
```

ELF 的 p_flags 描述权限，并不自动配置裸机 MMU。4 KiB 的 `.data` 地址对齐也不一定等于 p_align（AArch64 链接器可能采用 64 KiB）。本节不启用 MMU，后续建立页表时需要结合实际页粒度规划。

`p_offset` 是文件偏移，`p_vaddr` 是段运行地址，`p_paddr` 是物理地址字段（裸机加载器可能使用它作为加载位置），`p_filesz` 与 `p_memsz` 分别描述文件与运行空间大小。PT_LOAD 的内存大小通常大于等于文件大小，额外部分按 ELF 加载约定零初始化；不能把所有加载器行为等同于 Linux。

```text
文件中 data segment       运行 RAM 中 data segment
┌────────────┐           ┌────────────┐
│ .data 8B   │ ────────► │ .data 8B   │
└────────────┘           ├────────────┤
                         │ 对齐间隙    │
                         │ .bss       │
                         │ .stack     │
                         └────────────┘
FileSiz                  MemSiz
```

## 12. ASSERT 与 DISCARD

`ASSERT(__image_end <= __ram_end, "Error: image exceeds RAM")` 检查内存边界；`ASSERT((__stack_top & 15)==0, ...)` 检查栈顶对齐。链接时检查比运行时才发现布局冲突更容易定位。

`/DISCARD/` 丢弃匹配输入节。本实验不需要 `.comment`、`.note.GNU-stack` 和 `.eh_frame*`，所以将它们排除。保留 `.debug_*` 便于调试；复杂系统中展开信息可能是必需的，不能无条件丢弃。

## 13. 完整实验工程

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/02_baremetal/03_linker_script
cd labs/02_baremetal/03_linker_script
```

```text
03_linker_script/
├── start.S
├── layout.c
├── linker.ld
└── Makefile
```

以下四个文件可以直接复制。启动代码只取地址和已初始化数据，不使用 SP、不调用 C。保留未引用的 C 对象是为了观察布局。

### 13.1 layout.c

```c
#include <stdint.h>
const char boot_message[] = "Hello ARM64";
uint32_t initialized_value = 100;
uint32_t zero_value = 0;
uint32_t sample_buffer[16];
uint64_t global_sum;
uint32_t add_value(uint32_t a, uint32_t b)
{
    return a + b;
}
```

### 13.2 start.S

```asm
.section .text.boot, "ax"
.balign 4
.global _start
.type _start, %function
_start:
    ldr x0, =__text_start
    ldr x1, =__rodata_start
    ldr x2, =__data_start
    ldr x3, =__bss_start
    ldr x4, =__stack_bottom
    ldr x5, =__stack_top
    ldr x6, =__image_end
    ldr x7, =__bss_end
    sub x7, x7, x3
    sub x8, x5, x4
    ldr x9, =initialized_value
    ldr w10, [x9]
.global layout_done
layout_done:
    b layout_done
.ltorg
.size _start, . - _start
.section .note.GNU-stack,"",%progbits
```

### 13.3 linker.ld

```ld
OUTPUT_ARCH(aarch64)
ENTRY(_start)
MEMORY
{
    RAM (rwx) : ORIGIN = 0x40080000, LENGTH = 0x07F80000
}
PHDRS
{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}
SECTIONS
{
    . = ORIGIN(RAM);
    __image_start = .;
    .text ALIGN(16) :
    {
        __text_start = .;
        KEEP(*(.text.boot))
        *(.text)
        *(.text.*)
        __text_end = .;
    } > RAM :text
    .rodata ALIGN(16) :
    {
        __rodata_start = .;
        *(.rodata)
        *(.rodata.*)
        __rodata_end = .;
    } > RAM :text
    .data ALIGN(0x1000) :
    {
        __data_start = .;
        *(.data)
        *(.data.*)
        . = ALIGN(8);
        __data_end = .;
    } > RAM :data
    __data_load_start = LOADADDR(.data);
    .bss ALIGN(16) (NOLOAD) :
    {
        __bss_start = .;
        *(.bss)
        *(.bss.*)
        *(COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } > RAM :data
    .stack ALIGN(16) (NOLOAD) :
    {
        __stack_bottom = .;
        . += 64K;
        __stack_top = .;
    } > RAM :data
    __image_end = .;
    __ram_end = ORIGIN(RAM) + LENGTH(RAM);
    __image_size = __image_end - __image_start;
    /DISCARD/ :
    {
        *(.comment)
        *(.note.GNU-stack)
        *(.eh_frame*)
    }
    ASSERT(__image_end <= __ram_end, "Error: image exceeds RAM")
    ASSERT((__stack_top & 15) == 0, "Error: stack is not 16-byte aligned")
}
```

### 13.4 Makefile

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
CFLAGS := -Wall -Wextra -g -O0 -ffreestanding -fno-pie \
          -fno-stack-protector -fno-unwind-tables \
          -fno-asynchronous-unwind-tables -fno-common -mgeneral-regs-only
ASFLAGS := -g
LDFLAGS := -T linker.ld -Map=boot.map
OBJS := start.o layout.o
QEMU_FLAGS := -machine virt,gic-version=2,secure=off,virtualization=off \
              -cpu cortex-a57 -smp 1 -m 128M \
              -display none -serial none -monitor stdio
.PHONY: all clean debug run elf symbols size disasm
all: boot.elf boot.bin boot.dis
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@
%.o: %.S
	$(CC) $(ASFLAGS) -c $< -o $@
boot.elf: $(OBJS) linker.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@
boot.bin: boot.elf
	$(OBJCOPY) -O binary $< $@
boot.dis: boot.elf
	$(OBJDUMP) -d $< > $@
run: boot.elf
	$(QEMU) $(QEMU_FLAGS) -device loader,file=boot.elf,cpu-num=0
debug: boot.elf
	$(QEMU) $(QEMU_FLAGS) -device loader,file=boot.elf,cpu-num=0 \
	    -S -gdb tcp:127.0.0.1:1234
elf: boot.elf
	$(READELF) -h -SW -lW $<
symbols: boot.elf
	$(NM) -n $<
size: boot.elf
	$(SIZE) $<
	$(SIZE) -A $<
disasm: boot.dis
	cat boot.dis
clean:
	rm -f $(OBJS) boot.elf boot.bin boot.dis boot.map
```

### 13.5 链接脚本逐段阅读

- `OUTPUT_ARCH(aarch64)` 指定目标架构，`ENTRY` 指定入口。
- MEMORY 限定可用 RAM；PHDRS 建立两个 PT_LOAD。
- `__image_start` 记录起始地址，`.text` 优先收集 `.text.boot`，再收集普通函数。
- `.rodata` 16B 对齐，`boot_message` 共 12 字节（含 NUL）。
- `.data` 起始按 4 KiB 对齐，尾部按 8B 对齐，`initialized_value` 为 4B，其余可能是填充。
- `.bss` 起始按 16B 对齐，收集 COMMON 兼容旧式暂定定义，尾部对齐至 8B。
- `.stack` 16B 对齐，预留 64 KiB，栈顶是独占上界。
- `__image_end` 包含栈空间，`__image_size` 是地址跨度，包含节间空隙，不等于文件大小。
- ASSERT 检查 RAM 容量和 SP 对齐。

### 13.6 汇编执行过程

| 指令/阶段 | 寄存器 | 含义 |
|---|---|---|
| ldr x0, =__text_start | X0 | 代码起始 |
| ldr x1, =__rodata_start | X1 | 只读数据起始 |
| ldr x2, =__data_start | X2 | 可写数据起始 |
| ldr x3, =__bss_start | X3 | BSS 起始 |
| ldr x4, =__stack_bottom | X4 | 栈底 |
| ldr x5, =__stack_top | X5 | 栈顶（尚未写 SP） |
| ldr x6, =__image_end | X6 | 镜像内存结束 |
| ldr x7, =__bss_end; sub x7,x7,x3 | X7 | BSS 地址跨度 |
| sub x8,x5,x4 | X8 | 65536 |
| ldr x9, =initialized_value | X9 | 变量地址 |
| ldr w10,[x9] | X10 | 100（W 写入清零高位） |
| b layout_done | PC | 保留在无限循环 |

`.ltorg` 将文字池放在循环之后，CPU 不会顺序执行这些数据。文字池包含链接时解析的地址，因此本程序不应任意平移 BIN 后仍假定地址引用正确。

## 14. 编译、链接与 Map 文件

Makefile 的命令必须用 Tab 缩进。`boot.elf: $(OBJS) linker.ld` 确保改动脚本后重新链接。

```bash
make
make elf
make symbols
make size
make disasm
```

手动命令等价于：

```bash
aarch64-linux-gnu-gcc -g -c start.S -o start.o
aarch64-linux-gnu-gcc -Wall -Wextra -g -O0 -ffreestanding \
    -fno-pie -fno-stack-protector -fno-unwind-tables \
    -fno-asynchronous-unwind-tables -fno-common -mgeneral-regs-only \
    -c layout.c -o layout.o
aarch64-linux-gnu-ld -T linker.ld -Map=boot.map start.o layout.o -o boot.elf
aarch64-linux-gnu-objcopy -O binary boot.elf boot.bin
aarch64-linux-gnu-objdump -d boot.elf > boot.dis
```

| 编译参数 | 作用 |
|---|---|
| -ffreestanding | 独立运行环境语义，不保证没有库调用 |
| -fno-pie | 不生成 PIE 形式代码 |
| -fno-stack-protector | 避免尚未提供的栈保护运行时 |
| -fno-unwind-tables / -fno-asynchronous-unwind-tables | 禁用相应展开表 |
| -fno-common | 暂定定义不生成 COMMON |
| -mgeneral-regs-only | 限制通用寄存器，避免尚未配置的 FP/SIMD |
| -g -O0 | 保留调试信息、降低优化便于教学 |

本次直接用 ld，不引入 libc 和 Linux CRT。未来编译器仍可能生成 memcpy、memset 等辅助调用，需要提供实现。

BIN 不再只提取 `.text`，必须包括 `.rodata` 和 `.data` 以及必要的 LMA 间隔。BSS 和末尾 NOLOAD 栈通常没有对应初始字节。

Map 是链接过程的记录，包含内存区域、输入输出节、符号和填充。

```bash
less boot.map
grep -n 'initialized_value' boot.map
grep -n '__stack_top' boot.map
grep -E '__image_|__stack_|__bss_|__data_' boot.map
```

典型层次：

```text
Memory Configuration
  RAM 0x40080000 0x07f80000
Linker script and memory map
  .text
    .text.boot start.o
    .text      layout.o
      add_value
  .rodata      layout.o
      boot_message
  .data        layout.o
      initialized_value
  .bss         layout.o
      zero_value, sample_buffer, global_sum
  .stack
      __stack_bottom, __stack_top
```

## 15. ELF 分析与实际交叉构建检查

```bash
aarch64-linux-gnu-readelf -h boot.elf
aarch64-linux-gnu-readelf -SW boot.elf
aarch64-linux-gnu-readelf -lW boot.elf
aarch64-linux-gnu-objdump -h boot.elf
aarch64-linux-gnu-nm -n boot.elf
aarch64-linux-gnu-size -A boot.elf
```

当前讲义制作环境实际使用 Clang `--target=aarch64-none-elf` 与 LLD 编译并链接上述源码，成功生成 ELF64 AArch64 EXEC。这里记录真实工具输出作为对照，不代表你的 GNU GCC/ld 输出必定相同。

| 输出节 | 地址 | 大小 | 类型 |
|---|---|---|---|
| .text | 0x40080000 | 0xA0 | PROGBITS |
| .rodata | 0x400800A0 | 0xC | PROGBITS |
| .data | 0x40081000 | 0x8 | PROGBITS |
| .bss | 0x40081010 | 0x50 | NOBITS |
| .stack | 0x40081060 | 0x10000 | NOBITS |

```text
高地址 0x40091060 ─────── __image_end / __stack_top
                  │      │
                  │ Stack│ 0x10000
       0x40081060 ├──────┤ __stack_bottom = __bss_end
                  │ BSS  │ 0x50
       0x40081010 ├──────┤ __bss_start
                  │ gap  │ 8B
       0x40081008 ├──────┤ __data_end
                  │ data │ 8B
       0x40081000 ├──────┤ __data_start = __data_load_start
                  │ gap  │ 0xF54
       0x400800AC ├──────┤ __rodata_end
                  │rodata│ 12B
       0x400800A0 ├──────┤ __rodata_start / __text_end
                  │ text │ 160B
低地址 0x40080000 └──────┘ _start / __image_start
```

图不按比例。实际 LLD 的两个 Program Headers：

```text
Type Offset   VirtAddr   PhysAddr   FileSiz  MemSiz   Flags Align
LOAD 0x010000 0x40080000 0x40080000 0x0000ac 0x0000ac R E   0x10000
LOAD 0x011000 0x40081000 0x40081000 0x000008 0x010060 RW    0x10000
```

入口 0x40080000，`layout_done=0x40080030`，`initialized_value=0x40081000`，`__image_size=0x11060`。注意文件偏移 0x10000 与运行地址 0x40080000 完全不同。`size -A` 的节大小相加不等于 image_size，因为后者包含对齐间隔。

## 16. GDB 实验（QEMU 运行预期）

终端一：

```bash
make debug
```

等价命令：

```bash
qemu-system-aarch64 \
    -machine virt,gic-version=2,secure=off,virtualization=off \
    -cpu cortex-a57 -smp 1 -m 128M \
    -display none -serial none -monitor stdio \
    -device loader,file=boot.elf,cpu-num=0 \
    -S -gdb tcp:127.0.0.1:1234
```

终端二：

```bash
gdb-multiarch boot.elf
```

```gdb
set architecture aarch64
target remote localhost:1234
info registers pc sp
p/x &_start
p/x &__image_start
info files
maintenance info sections
disassemble /r _start
```

预期 PC 与入口一致。本实验 SP 尚未初始化，不能把当前 SP 当有效 C 栈。

### 16.1 逐条执行并检查文字池

```gdb
display/i $pc
display/x $x0
si
p/x $x0
p/x &__text_start
```

第一条 LDR 读取文字池中的链接地址；两者应一致。可根据反汇编中的文字池地址用 `x/gx 地址` 检查实际保存的 64 位值。继续执行或直接在结束位置断点：

```gdb
break *layout_done
continue
info registers x0 x1 x2 x3 x4 x5 x6 x7 x8 x9 x10
```

| 寄存器 | LLD 构建对应的预期值（非运行实测） |
|---|---|
| X0 | 0x40080000 |
| X1 | 0x400800A0 |
| X2 | 0x40081000 |
| X3 | 0x40081010 |
| X4 | 0x40081060 |
| X5 | 0x40091060 |
| X6 | 0x40091060 |
| X7 | 0x50 |
| X8 | 0x10000 |
| X9 | 0x40081000 |
| X10 | 100 |

你的 GNU 版本可能产生不同的节大小和地址，因此使用符号独立验证，而不是硬编码上表：

```gdb
p $x0 == (unsigned long)&__text_start
p $x1 == (unsigned long)&__rodata_start
p $x2 == (unsigned long)&__data_start
p $x3 == (unsigned long)&__bss_start
p $x4 == (unsigned long)&__stack_bottom
p $x5 == (unsigned long)&__stack_top
p/d $x8
p/d (unsigned long)&__stack_top - (unsigned long)&__stack_bottom
p/x $x5 & 0xf
```

栈大小应为 65536，对齐检查为 0。`p __stack_top` 可能缺少类型信息，改用 `p/x &__stack_top` 或 `info address __stack_top`。

### 16.2 验证初始化数据、常量及 BSS

```gdb
p initialized_value
p/x &initialized_value
x/1wd &initialized_value
p/d (unsigned int)$x10
x/s &boot_message
x/12bx &boot_message
p zero_value
p sample_buffer
p global_sum
x/16wx &sample_buffer
```

预期 `.data` 为 100，字符串为 `Hello ARM64`，字节为 `48 65 6c 6c 6f 20 41 52 4d 36 34 00`。当前 ELF 加载条件下 BSS 预期为零，但未来使用 BIN 或其他启动方式不能直接依赖这一结果。

```gdb
monitor info mtree
monitor xp /1wx 0x40081000
```

第二条地址以实际 data 地址替换。Monitor 的 xp 读物理内存；GDB x 通过调试接口访问目标地址。退出时 `disconnect`、`quit`，再在 Monitor 输入 `quit`。

## 17. 对照实验：改变栈大小

修改 `. += 64K;` 分别为 16K、128K，每次执行 make，保存 `make symbols`、`make elf` 与 `ls -l boot.bin` 的结果。栈底通常不变，栈顶与 MemSiz 增减，末尾 NOLOAD 区域不增加对应 BIN 数据。

以本次 LLD 构建的栈底 0x40081060 为例：

| 栈容量 | 栈顶 | 数据段 MemSiz | 末尾栈新增文件字节 |
|---|---|---|---|
| 16 KiB | 0x40085060 | 0x4060 | 0 |
| 64 KiB | 0x40091060 | 0x10060 | 0 |
| 128 KiB | 0x400A1060 | 0x20060 | 0 |

这些为根据实际基准布局计算的预期值，实验后记得恢复 64K。可额外把栈改成 128M，观察链接器区域溢出或 ASSERT 报错，再恢复正常。

## 18. 常用工具命令速查

| 命令 | 作用 |
|---|---|
| make / make clean | 构建 / 清理 |
| make elf / symbols / size | 查看 ELF、符号、节大小 |
| make debug / run | 启动暂停调试 / 直接运行 |
| ld --verbose | 查看默认脚本 |
| ld -T linker.ld -Map=boot.map | 指定脚本与 Map |
| readelf -h | ELF Header、入口 |
| readelf -SW | 节头、地址、大小、类型 |
| readelf -lW | 加载段、文件与内存大小 |
| readelf -r start.o | 查看符号重定位 |
| objdump -h | 节 VMA/LMA、大小 |
| objdump -dr start.o | 指令与重定位 |
| nm -n | 地址排序符号 |
| size -A | 各节大小 |
| objcopy -O binary | 原始镜像 |
| info files | GDB 文件及节地址 |
| maintenance info sections | GDB 节详细信息 |
| info address 符号 | 查询符号 |
| p/x &符号 | 读取符号地址 |
| p/d 表达式 | 十进制计算 |
| x/1gx 地址 | 读取一个 64 位整数 |
| x/16wx 地址 | 读取 16 个 32 位十六进制数 |
| x/12bx 地址 | 读取 12 字节 |
| x/s 地址 | 读取 NUL 结尾字符串 |
| x/i $pc / display/i $pc | 查看 / 自动显示当前指令 |
| si / ni | 指令级进入 / 跨过 |
| break *layout_done | 精确地址断点 |
| info breakpoints / delete | 查看 / 删除断点 |
| info registers | 查看寄存器 |
| monitor info mtree | 查看 QEMU 地址映射 |
| monitor xp /1wx 地址 | 物理内存读取 |

交叉工具需使用 `aarch64-linux-gnu-` 前缀。GDB 中无需再执行 load，因为本实验由 Generic Loader 下载镜像。

## 19. 常见问题与排错

| 现象 | 原因或处理 |
|---|---|
| undefined reference to __stack_top | 检查符号拼写、-T linker.ld |
| region RAM overflowed | 检查 MEMORY 长度、栈大小和 Map |
| cannot move location counter backwards | 检查固定地址与节实际长度 |
| section overlaps section | 检查 VMA/LMA 及对齐 |
| LOAD segment with RWX permissions | 检查 PHDRS 与节归属 |
| p __stack_top 报错 | 不是普通变量，使用 & 或 info address |
| 修改脚本未重新链接 | 检查 Makefile 依赖 |
| 栈变大 BIN 未变大 | 末尾 NOBITS，检查 MemSiz |
| QEMU 没有打印 | 本节没有 UART，正常 |
| SP 不是预期栈顶 | 本节故意不初始化 SP |
| data 不为 100 | 检查加载地址、镜像、符号匹配 |
| 地址与讲义不同 | 先看实际 readelf / nm；不同工具链布局可不同 |
| GDB 连接失败 | 检查旧 QEMU 进程及 1234 端口 |
| make missing separator | 命令使用 Tab |

## 20. 验收记录与知识总结

以下 18 项均已由学习者勾选（非独立运行日志验证）：

- [x] 创建实验工程
- [x] 查看默认链接脚本
- [x] 理解输入输出节
- [x] 完成 layout.c 与 start.S
- [x] 完成 linker.ld
- [x] MEMORY 规划 RAM
- [x] ALIGN 与 KEEP
- [x] DATA/BSS/Stack 边界符号
- [x] NOLOAD 64 KiB 栈
- [x] PHDRS RX/RW
- [x] 生成并阅读 Map
- [x] readelf 节类型及地址
- [x] objdump VMA/LMA
- [x] GDB 验证符号寄存器
- [x] 验证 initialized_value=100
- [x] 验证栈大小及对齐
- [x] 栈大小对照实验
- [x] 理解链接器符号与 C 变量区别

链接器确定地址、排列、容量和符号；启动代码建立 CPU 运行状态。下一节 02-D 将真正初始化 SP，观察裸机 STP/LDP、BL/RET 与嵌套调用。随后 02-E 初始化数据与 BSS，02-F 进入 C 环境，02-G UART，02-H 基础库，02-I 调试，02-J 综合实验。第二章理论和讲义进度 3/10。

参考阅读（GNU ld 官方文档）：

- https://sourceware.org/binutils/docs/ld/Scripts.html
- https://sourceware.org/binutils/docs/ld/MEMORY.html
- https://sourceware.org/binutils/docs/ld/Output-Section-LMA.html
- https://sourceware.org/binutils/docs/ld/PHDRS.html
- https://sourceware.org/binutils/docs/ld/Source-Code-Reference.html

## 21. 思考题与面试题

先独立回答，再查看最后一节答案。

1. 为什么裸机需要自定义链接脚本？
2. 输入节和输出节有什么区别？
3. 不指定脚本是否仍使用链接脚本？
4. ENTRY 有什么作用？
5. ENTRY 是否自动把 _start 放在最前面？
6. MEMORY 与 SECTIONS 的区别？
7. ORIGIN 和 LENGTH 是什么？
8. rwx 会修改 MMU 权限吗？
9. *(.text*) 的含义？
10. 位置计数器是什么？
11. ALIGN(16) 的作用？
12. KEEP 有什么作用？
13. 为什么零初始化变量在 BSS？
14. 链接器符号为何不是普通变量？
15. C 中如何访问链接器符号？
16. NOLOAD 的作用？
17. BSS 占用 RAM 为何不等量占文件？
18. SP 为何 16 字节对齐？
19. 为何使用 __stack_top 初始化 SP？
20. 链接器是否自动初始化 SP？
21. VMA 和 LMA 区别？
22. > RAM AT> FLASH 是什么？
23. LOADADDR 与 ADDR 区别？
24. Map 文件有什么用？
25. PHDRS 有何作用？
26. FileSiz 与 MemSiz 为何不同？
27. 如何在链接阶段检查内存布局？
28. 为何 Makefile 依赖 linker.ld？
29. ffreestanding 保证无库调用吗？
30. NOLOAD 栈增加为何 BIN 不变？
31. 为什么本次不使用 --gc-sections？
32. GDB 读取 &__stack_top 与读取 __stack_top 有何区别？
33. p_align 是否等于 .data 的 4 KiB 对齐？
34. 为什么不能随意平移本实验 BIN？
35. 链接脚本能否阻止运行时栈溢出？

## 22. 参考答案

1. **为什么裸机需要自定义链接脚本？**

   根据硬件地址布局安排入口、代码、数据、栈及边界。

2. **输入节和输出节有什么区别？**

   前者来自目标文件，后者由链接器组织到最终 ELF。

3. **不指定脚本是否仍使用链接脚本？**

   是，GNU ld 使用默认脚本。

4. **ENTRY 有什么作用？**

   设置 ELF 入口。

5. **ENTRY 是否自动把 _start 放在最前面？**

   不会，需要节排序规则。

6. **MEMORY 与 SECTIONS 的区别？**

   前者定义区域，后者安排输出节。

7. **ORIGIN 和 LENGTH 是什么？**

   起点与容量。

8. **rwx 会修改 MMU 权限吗？**

   不会，仅用于链接器区域分配。

9. ***(.text*) 的含义？**

   匹配各目标文件中名称以 .text 开头的输入节。

10. **位置计数器是什么？**

   链接过程中的当前位置。

11. **ALIGN(16) 的作用？**

   计算向上对齐的地址，结合赋值或节地址使用。

12. **KEEP 有什么作用？**

   防止匹配的输入节被 --gc-sections 删除。

13. **为什么零初始化变量在 BSS？**

   可用零初始化约定表示，无需等量文件数据。

14. **链接器符号为何不是普通变量？**

   它表示地址或数值，不一定分配实际存储。

15. **C 中如何访问链接器符号？**

   extern 声明后取地址或使用数组名转换为 uintptr_t。

16. **NOLOAD 的作用？**

   描述不需从镜像加载初始内容的区域，本例为 NOBITS。

17. **BSS 占用 RAM 为何不等量占文件？**

   NOBITS 仅记录大小和地址，零初始化由加载/启动环境完成。

18. **SP 为何 16 字节对齐？**

   满足 AAPCS64 相关要求。

19. **为何使用 __stack_top 初始化 SP？**

   栈向低地址增长，空栈从上界开始。

20. **链接器是否自动初始化 SP？**

   不会，启动指令负责。

21. **VMA 和 LMA 区别？**

   运行地址与加载地址。

22. **> RAM AT> FLASH 是什么？**

   运行位置在 RAM，初始加载位置在 FLASH。

23. **LOADADDR 与 ADDR 区别？**

   前者获取 LMA，后者获取 VMA。

24. **Map 文件有什么用？**

   检查符号、输入输出节、填充和地址分配。

25. **PHDRS 有何作用？**

   定义 Program Header 和输出节的段归属。

26. **FileSiz 与 MemSiz 为何不同？**

   BSS、栈等区域不需要对应文件初始字节。

27. **如何在链接阶段检查内存布局？**

   使用 MEMORY 和 ASSERT，并查看 Map/ELF。

28. **为何 Makefile 依赖 linker.ld？**

   修改脚本后触发重新链接。

29. **ffreestanding 保证无库调用吗？**

   不保证，编译器可能生成 memcpy 等辅助调用。

30. **NOLOAD 栈增加为何 BIN 不变？**

   末尾栈只增加运行空间，无对应初始字节。

31. **为什么本次不使用 --gc-sections？**

   保留未引用的实验数据和函数，方便观察。

32. **GDB 读取 &__stack_top 与读取 __stack_top 有何区别？**

   前者获取符号地址，后者可能尝试读取对象值或提示缺少类型。

33. **p_align 是否等于 .data 的 4 KiB 对齐？**

   不一定，段对齐由链接器和目标配置决定。

34. **为什么不能随意平移本实验 BIN？**

   文字池含绝对链接地址，移动镜像不会自动修复引用。

35. **链接脚本能否阻止运行时栈溢出？**

   不能，仅能检查静态预留范围，需运行时保护或检测。
