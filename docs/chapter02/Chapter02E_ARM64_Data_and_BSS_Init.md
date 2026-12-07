# Chapter 02-E：ARM64 `.data` 与 `.bss` 初始化

> ARM64 嵌入式 Linux 工业边缘网关课程 · 第二章第五节
>
> 前置：02-C 链接脚本、02-D 栈初始化。平台：QEMU virt / Cortex-A57 / 单核 EL1 / 128 MiB RAM。

## 1. 学习目标与启动流程

本节建立 C 静态存储期对象所需的初始状态。上一节已经设置 SP，但栈可用并不等于完整 C 运行环境可用。

```mermaid
flowchart TD
    A[QEMU Loader] --> B[_start]
    B --> C[检查 EL1 / 屏蔽 DAIF]
    C --> D[选择 SPSel / 初始化 SP]
    D --> E{DATA LMA 等于 VMA?}
    E -->|是| G[清零 BSS]
    E -->|否| F[复制 DATA]
    F --> G
    G --> H[BL kernel_main]
    H --> I{错误位图为零?}
    I -->|是| J[boot_success]
    I -->|否| K[boot_error]
```

目标：区分存储期与 ELF 节；理解初始数据从哪里来；编写无需运行库的初始化循环；用 GDB 主动污染内存验证效果；比较普通和分离布局；掌握错误位图、ELF 和 Map 文件分析。

## 2. C 变量与 ELF 节

```c
const char message[] = "Hello ARM64";
uint32_t global_a = 100;
uint32_t global_b = 0;
uint32_t global_c;
static uint32_t global_d = 200;
void test(void) {
    uint32_t local_a = 10;
    static uint32_t local_b = 20;
    static uint32_t local_c;
    volatile uint32_t local_d = 30;
}
```

| 对象 | 典型节 | 初始值 | 存储期 |
|---|---|---|---|
| message | .rodata | 字符串 | 静态 |
| global_a/global_d/local_b | .data | 100/200/20 | 静态 |
| global_b/global_c/local_c | .bss | 0 | 静态 |
| local_a/local_d | 寄存器或栈 | 10/30 | 自动 |

这是典型工具链布局，不是 C 标准强制的节名；未用对象可能被优化掉。静态局部变量与全局变量都有静态存储期，只是作用域不同。普通未初始化局部整数不能当作零读取。

```text
高地址
+----------------------+ <- __stack_top
| Stack                | 局部变量、保存寄存器
|          ↓           |
+----------------------+ <- __stack_bottom
| .bss                 | 零初始化对象
+----------------------+
| .data                | 非零初始值的可写对象
+----------------------+
| .rodata              | 只读常量
+----------------------+
| .text                | 指令
+----------------------+ <- _start
低地址
```

例如函数中 `static int count=0; count++;` 连续调用三次得到 1、2、3；普通局部 `int count=0;` 每次重新初始化，三次均为 1。BSS 清零不等于清空所有栈内存。

## 3. DATA 初始字节与 LMA/VMA

```c
uint32_t counter = 100;
uint32_t threshold = 350;
```

小端内存布局：

```text
地址递增 →  +0 +1 +2 +3
counter      64 00 00 00     (0x00000064)
threshold    5e 01 00 00     (0x0000015e)
```

初始字节真实保存在目标文件。`objdump -s -j .data kernel.o` 可以查看。真实 Flash 启动时，初始数据往往保存在不可直接普通写入的存储器中，因此需要复制到 RAM。

```text
镜像 LMA                           RAM VMA
+-------------------+             +-------------------+
| counter = 100     | -- copy --> | counter = 100     |
+-------------------+             +-------------------+
          |                                  | counter++
          v                                  v
   初始值仍为 100                        运行值为 101
```

LMA 是加载地址，VMA 是运行地址；VMA 这一术语不意味着 MMU 必须开启。若两者相等且加载器已正确放置初始数据，就无需再复制。注意：若 RAM 中的 DATA 已被修改，原地重跑 `_start` 并不能恢复初始值；必须重新加载镜像或提供独立初始数据副本。

## 4. BSS 与 ELF 加载语义

静态存储期整数未显式初始化时初始值为 0。BSS 通常采用 SHT_NOBITS，只记录内存大小，不保存同等数量的全零字节。例如 1 MiB 全局零数组需要 1 MiB RAM，却不必增加 1 MiB 固件文件内容。

```text
ELF 文件                 PT_LOAD 对应内存
+--------------+         +--------------+
| .data bytes  | ------> | .data        | p_filesz
+--------------+         +--------------+
                         | 零填充尾部    | p_memsz - p_filesz
                         | .bss / stack |
                         +--------------+
```

`readelf -lW boot.elf` 查看 FileSiz、MemSiz。常规 ELF PT_LOAD 语义要求超出文件字节的内存尾部为零。QEMU ELF 加载以及新建 RAM 都可能让 BSS 一开始就是零。原始 BIN 没有 ELF 段元数据；不同 Bootloader 或软件重启也有不同约定。因此必须验证自己的清零代码，而不是只看初始内存为零。

| 启动环境 | 初始化责任 |
|---|---|
| Linux 用户态 ELF | OS 加载器和运行时 |
| QEMU ELF | ELF 加载机制及启动代码 |
| QEMU BIN | 自定义启动代码和加载约定 |
| Flash 固件 | 启动程序按链接布局初始化 |

## 5. BSS 清零汇编详解

```asm
ldr x0, =__bss_start
ldr x1, =__bss_end
.Lclear_bss:
    cmp x0, x1
    b.hs .Lbss_done
    strb wzr, [x0], #1
    b .Lclear_bss
.Lbss_done:
```

X0 是当前位置，X1 是结束边界。链接器符号表示地址，不是普通 C 变量。`b.hs` 是无符号大于等于（也叫 CS），适用于地址比较；GE 是有符号比较。`strb wzr,[x0],#1` 写入一个零字节，再更新 X0。WZR 永远读出零。先判断再写入可以正确处理空区间。

```text
示例：BSS = [0x40081010, 0x40081018)
偏移      +0 +1 +2 +3 +4 +5 +6 +7
开始      A5 23 FF 18 92 7B CC 41  X0=start
第1轮     00 23 FF 18 92 7B CC 41  X0=start+1
第2轮     00 00 FF 18 92 7B CC 41  X0=start+2
第4轮     00 00 00 00 92 7B CC 41  X0=start+4
第8轮     00 00 00 00 00 00 00 00  X0=end
下一轮 CMP: X0==X1, NZCV=0110, B.HS 跳出
```

等价教学 C 代码（目标平台整数地址语义）：

```c
#include <stdint.h>
extern unsigned char __bss_start[], __bss_end[];
void clear_bss(void) {
    uintptr_t p = (uintptr_t)__bss_start;
    uintptr_t end = (uintptr_t)__bss_end;
    while (p < end) {
        *(volatile uint8_t *)p = 0;
        ++p;
    }
}
```

正式启动阶段使用汇编，避免依赖尚未初始化的 C 环境或编译器生成的运行库调用。

## 6. 清零优化与边界约束

| 指令 | 每次写入 | 64 KiB 循环次数 |
|---|---:|---:|
| STRB WZR | 1 B | 65536 |
| STRH WZR | 2 B | 32768 |
| STR WZR | 4 B | 16384 |
| STR XZR | 8 B | 8192 |
| STP XZR,XZR | 16 B | 4096 |

本节正式版本使用字节循环。现有链接脚本 BSS 起始地址 16 字节对齐，结束地址 8 字节对齐，因此可尝试 `str xzr,[x0],#8`。使用 16 字节版本时须将 BSS 结束也对齐至 16 字节或处理余数。

```ld
ASSERT(((__bss_end - __bss_start) & 15) == 0,
       "BSS size is not 16-byte aligned")
```

```text
错误例：区域长度 10B，使用无尾部处理的8B循环
第1轮写 [0,8)  正常
第2轮写 [8,16) 越界6B
```

循环数不等于真实耗时比例。访问宽度还应符合目标内存属性与对齐要求。

## 7. DATA 复制循环

```asm
ldr x0, =__data_load_start
ldr x1, =__data_start
ldr x2, =__data_end
cmp x0, x1
b.eq .Ldata_done
.Lcopy_data:
    cmp x1, x2
    b.hs .Ldata_done
    ldrb w3, [x0], #1
    strb w3, [x1], #1
    b .Lcopy_data
.Ldata_done:
```

| 寄存器 | 用途 |
|---|---|
| X0 | 源地址 LMA |
| X1 | 目标地址 VMA |
| X2 | 目标结束边界 |
| W3 | 临时字节 |

```text
LMA 0x40090000           VMA 0x40100000
64 00 00 00 5E 01 00 00   CC CC CC CC CC CC CC CC
       LDRB -> W3 -> STRB
64 00 00 00 5E 01 00 00   64 CC CC CC CC CC CC CC
       ... 8轮后 ...
64 00 00 00 5E 01 00 00   64 00 00 00 5E 01 00 00
```

LDRB 零扩展到 W3，写 W3 清除 X3 高32位；STRB 只取低8位。两个指针每轮增加1。源和目标应完全分离或相同，不处理部分重叠；部分重叠需要 memmove 语义。DATA 长度是 `__data_end - __data_start`，不是 LMA 与 VMA 的差。

某变量的初始镜像地址：

```text
variable_LMA = DATA_LMA + (variable_VMA - DATA_VMA)
```

## 8. 两组实验内存规划

实验 A：RAM 0x40080000 至 0x48000000（左闭右开），DATA LMA=VMA，ELF Loader 建立初始值，软件主动清零 BSS。

实验 B：用同一块虚拟 RAM 的不同区域模拟镜像和工作内存。

```text
0x48000000 +----------------------+
           | 剩余 WORK_RAM        |
           | Stack 64 KiB         |
           | BSS                  |
0x40100000 | DATA VMA             | <---+
           +----------------------+     |
           | IMAGE 空闲区         |     | copy
           | DATA LMA             | ----+
           | .rodata / .text      |
0x40080000 +----------------------+
           | 预留低端 RAM 512 KiB |
0x40000000 +----------------------+
```

IMAGE 512 KiB；WORK_RAM 127 MiB。两者不是不同物理存储器，所谓镜像区域只是一项软件约定。默认实验 B 用 BIN 保证按 LMA 布局加载，GDB 使用对应 ELF 符号。`AT> IMAGE` 指定加载区域，`> WORK_RAM` 指定运行区域。`:NONE` 使 BSS/stack 不归属任何 Program Header，避免将这些区域附加到 LMA 不同的 DATA 段。

## 9. 完整工程

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/02_baremetal/05_data_bss_init
cd labs/02_baremetal/05_data_bss_init
```

```text
05_data_bss_init/
├── start.S
├── kernel.c
├── linker.ld
├── linker_split.ld
└── Makefile
```

### 9.1 start.S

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

### 9.2 kernel.c

```c
#include <stdint.h>

const char boot_message[] = "ARM64 Init Test";
volatile uint32_t initialized_value = 100;
volatile uint32_t threshold = 350;
volatile uint32_t initialized_array[4] = {10,20,30,40};
volatile uint32_t zero_value;
volatile uint32_t explicit_zero = 0;
volatile uint32_t sample_buffer[8];
volatile uint64_t global_sum;
volatile uint32_t boot_result;

__attribute__((noinline))
uint32_t static_test(void)
{
    static volatile uint32_t count = 5;
    static volatile uint32_t zero_count;
    count++;
    zero_count++;
    return count + zero_count;
}

uint32_t kernel_main(void)
{
    uint32_t errors = 0;
    if (initialized_value != 100) errors |= 1U << 0;
    if (threshold != 350) errors |= 1U << 1;
    for (uint32_t i = 0; i < 4; i++) {
        if (initialized_array[i] != (i+1U)*10U) errors |= 1U << 2;
    }
    if (zero_value != 0 || explicit_zero != 0) errors |= 1U << 3;
    for (uint32_t i = 0; i < 8; i++) {
        if (sample_buffer[i] != 0) errors |= 1U << 4;
    }
    if (global_sum != 0) errors |= 1U << 5;
    if (static_test() != 7) errors |= 1U << 6;
    if (static_test() != 9) errors |= 1U << 7;
    boot_result = errors;
    initialized_value++;
    zero_value++;
    for (uint32_t i = 0; i < 8; i++) {
        sample_buffer[i] = i+1U;
        global_sum += sample_buffer[i];
    }
    return errors;
}
```

### 9.3 linker.ld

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

### 9.4 linker_split.ld

```ld
OUTPUT_ARCH(aarch64)
ENTRY(_start)
MEMORY {
    IMAGE (rx) : ORIGIN = 0x40080000, LENGTH = 512K
    WORK_RAM (rw) : ORIGIN = 0x40100000, LENGTH = 127M
}
PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }
SECTIONS
{
    . = ORIGIN(IMAGE);
    __image_start = .;
    .text ALIGN(16) : {
        __text_start = .;
        KEEP(*(.text.boot))
        *(.text) *(.text.*)
        __text_end = .;
    } > IMAGE :text
    .rodata ALIGN(16) : {
        __rodata_start = .;
        *(.rodata) *(.rodata.*)
        __rodata_end = .;
    } > IMAGE :text
    .data ORIGIN(WORK_RAM) : {
        __data_start = .;
        *(.data) *(.data.*)
        . = ALIGN(8);
        __data_end = .;
    } > WORK_RAM AT> IMAGE :data
    __data_load_start = LOADADDR(.data);
    .bss ALIGN(16) (NOLOAD) : {
        __bss_start = .;
        *(.bss) *(.bss.*) *(COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } > WORK_RAM :NONE
    .stack ALIGN(16) (NOLOAD) : {
        __stack_bottom = .;
        . += 64K;
        __stack_top = .;
    } > WORK_RAM :NONE
    __data_load_end = LOADADDR(.data) + SIZEOF(.data);
    __image_end = __data_load_end;
    __runtime_end = __stack_top;
    /DISCARD/ : { *(.comment) *(.note.GNU-stack) *(.eh_frame*) }
    ASSERT(__data_load_end <= ORIGIN(IMAGE) + LENGTH(IMAGE), "Image exceeds IMAGE")
    ASSERT(__runtime_end <= ORIGIN(WORK_RAM) + LENGTH(WORK_RAM), "Runtime exceeds RAM")
    ASSERT((__stack_top & 15) == 0, "Stack top is not aligned")
    ASSERT(__data_load_start != __data_start, "Expected split DATA address")
}
```

### 9.5 Makefile

```makefile
CROSS_COMPILE := aarch64-linux-gnu-
CC := $(CROSS_COMPILE)gcc
LD := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy
OBJDUMP := $(CROSS_COMPILE)objdump
READELF := $(CROSS_COMPILE)readelf
NM := $(CROSS_COMPILE)nm
QEMU := qemu-system-aarch64
CFLAGS := -Wall -Wextra -g -O0 -ffreestanding -fno-pie \
 -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables \
 -fno-common -fno-omit-frame-pointer -mgeneral-regs-only
ASFLAGS := -g
OBJS := start.o kernel.o
QEMU_FLAGS := -machine virt,gic-version=2,secure=off,virtualization=off \
 -cpu cortex-a57 -smp 1 -m 128M -display none -serial none -monitor stdio
DEBUG_FLAGS := -S -gdb tcp:127.0.0.1:1234
.PHONY: all clean debug debug-split debug-split-elf elf symbols disasm
all: boot.elf boot.bin boot_split.elf boot_split.bin
%.o: %.S
	$(CC) $(ASFLAGS) -c $< -o $@
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@
boot.elf: $(OBJS) linker.ld
	$(LD) -T linker.ld -Map=boot.map $(OBJS) -o $@
boot_split.elf: $(OBJS) linker_split.ld
	$(LD) -T linker_split.ld -Map=boot_split.map $(OBJS) -o $@
%.bin: %.elf
	$(OBJCOPY) -O binary $< $@
debug: boot.elf
	$(QEMU) $(QEMU_FLAGS) -device loader,file=boot.elf,cpu-num=0 $(DEBUG_FLAGS)
debug-split: boot_split.bin
	$(QEMU) $(QEMU_FLAGS) -device loader,file=boot_split.bin,addr=0x40080000,cpu-num=0,force-raw=on $(DEBUG_FLAGS)
debug-split-elf: boot_split.elf
	$(QEMU) $(QEMU_FLAGS) -device loader,file=boot_split.elf,cpu-num=0 $(DEBUG_FLAGS)
elf: boot.elf boot_split.elf
	$(READELF) -lW boot.elf
	$(OBJDUMP) -h boot.elf
	$(READELF) -lW boot_split.elf
	$(OBJDUMP) -h boot_split.elf
symbols: boot.elf boot_split.elf
	$(NM) -n boot.elf
	$(NM) -n boot_split.elf
disasm: boot.elf boot_split.elf
	$(OBJDUMP) -d boot.elf > boot.dis
	$(OBJDUMP) -d boot_split.elf > boot_split.dis
clean:
	rm -f $(OBJS) boot.elf boot.bin boot.map boot.dis boot_split.elf boot_split.bin boot_split.map boot_split.dis
```

## 10. 源码逐段分析

`start.S` 首先读取 CurrentEL 并限制为 EL1，屏蔽 DAIF 对应异常（不能屏蔽所有同步异常），选择 SPSel=1，设置 SP，随后才建立静态数据。`ldr x0, =symbol` 获取符号地址，不是解引用该地址。各阶段全局标签方便 GDB 精确停在对应指令前。

`kernel.c` 使用 volatile 保留观察所需的内存访问，不表示所有普通全局变量都需要 volatile，也不表示原子操作。`static_test` 两次调用分别将 count/zero_count 从 5/0 变为 6/1、7/2，返回 7、9。`boot_result` 保存错误位图；W20 保存 C 返回值，X22 为成功标志。若在 EL 检查处失败，尚未调用 C，不能依赖 boot_result 已初始化。

| Bit | Mask | 错误含义 |
|---:|---:|---|
| 0 | 0x01 | initialized_value |
| 1 | 0x02 | threshold |
| 2 | 0x04 | initialized_array |
| 3 | 0x08 | zero_value 或 explicit_zero |
| 4 | 0x10 | sample_buffer |
| 5 | 0x20 | global_sum |
| 6 | 0x40 | static_test 第一次 |
| 7 | 0x80 | static_test 第二次 |

例如 0x18 表示 bit3 和 bit4 均置位。成功时为 0。`errors |= 1U << n` 设置独立错误位。

链接脚本中 `PHDRS` 定义 RX 和 RW 段，`NOLOAD` 预留无初始文件数据的区域；`LOADADDR` 获取 LMA，`ADDR` 获取 VMA，`SIZEOF` 获取输出节大小。实验 A 将 BSS 和栈归入 data PT_LOAD；实验 B 则显式使用 :NONE。`ASSERT` 检查内存区域和栈顶对齐。本节不使用手写 CFI，丢弃 .eh_frame，和上一节保留 CFI 的实验目的不同。

Makefile 中链接脚本为 ELF 的依赖；修改它将触发重新链接。`-ffreestanding` 指定独立运行环境，`-fno-pie` 避免 PIE，`-fno-stack-protector` 暂不依赖栈保护支持，`-mgeneral-regs-only` 避免 SIMD/浮点寄存器，`-fno-common` 使暂定定义进入普通 BSS。直接 ld 不自动链接 libc；后续仍需实现必要的运行库函数。命令行必须以 Tab 缩进。

## 11. 编译与 ELF 静态分析

```bash
make
make elf
make symbols
make disasm
ls -lh boot* 
aarch64-linux-gnu-objdump -s -j .data kernel.o
aarch64-linux-gnu-readelf -SW boot.elf
aarch64-linux-gnu-readelf -lW boot_split.elf
aarch64-linux-gnu-objdump -h boot_split.elf
aarch64-linux-gnu-nm -n boot_split.elf | grep -E '__data_|__bss_|__stack_'
```

检查 .data 的 100、350、10、20、30、40、5 的小端字节；顺序和填充以编译器为准。`boot.map` 和 `boot_split.map` 可以查找符号所属输入节及对齐空间。

### 11.1 实际交叉构建验证（Clang/LLD）

本讲义中的两个链接脚本和源码已用 `clang --target=aarch64-none-elf`、`ld.lld` 和 `llvm-objcopy` 实际构建。GNU GCC/ld 和 QEMU 未安装于当前讲义生成环境，所以以下是实际静态链接结果，不是 QEMU 运行日志；用户本机地址可能不同。

| 符号或属性 | 实验 A | 实验 B |
|---|---|---|
| ELF entry | 0x40080000 | 0x40080000 |
| boot_success | 0x40080078 | 0x40080078 |
| __data_load_start | 0x40081000 | 0x40080360 |
| __data_start | 0x40081000 | 0x40100000 |
| __data_end | 0x40081020 | 0x40100020 |
| __bss_start | 0x40081020 | 0x40100020 |
| __bss_end | 0x40081060 | 0x40100060 |
| __stack_bottom | 0x40081060 | 0x40100060 |
| __stack_top | 0x40091060 | 0x40110060 |
| DATA 大小 | 32 B | 32 B |
| BSS 大小 | 64 B | 64 B |
| BIN 大小 | 4128 B | 896 B |

实际 Program Header 摘录：

```text
A: LOAD VAddr=0x40080000 PAddr=0x40080000 FileSiz=0x360 MemSiz=0x360 R E
   LOAD VAddr=0x40081000 PAddr=0x40081000 FileSiz=0x20  MemSiz=0x10060 RW
B: LOAD VAddr=0x40080000 PAddr=0x40080000 FileSiz=0x360 MemSiz=0x360 R E
   LOAD VAddr=0x40100000 PAddr=0x40080360 FileSiz=0x20  MemSiz=0x20 RW
```

实验 B 的 BSS/stack 不在 PT_LOAD 内。BIN 采用 LMA 排列，所以实验 B 的 BIN 不需要填充至 0x40100000。实验 A 有约 4 KiB DATA 对齐间隔，因此 BIN 反而更大。

```text
实验 B 静态链接结果（高地址在上）
0x40110060 +----------------------+ <- SP 初值
           | Stack 65536 B        |
0x40100060 +----------------------+
           | BSS 64 B             |
0x40100020 +----------------------+
           | DATA VMA 32 B        | <---+
0x40100000 +----------------------+     |
           | 地址间隔             |     |
0x40080380 +----------------------+     |
           | DATA LMA 32 B        | ----+
0x40080360 +----------------------+
           | .text / .rodata      |
0x40080000 +----------------------+ <- _start
```

## 12. GDB 实验 A：正常加载与 DATA 跳过

终端一：`make debug`。终端二：`gdb-multiarch boot.elf`。

```gdb
set architecture aarch64
target remote localhost:1234
break *boot_error
tbreak *stack_initialized
continue
p/x $sp
p/x &__stack_top
p $sp == (unsigned long)&__stack_top
p/x $sp & 0xf
tbreak *data_init_begin
continue
info registers x0 x1 x2
p $x0 == $x1
display/i $pc
si
p/x ($cpsr >> 28) & 0xf
si
p initialized_value
p threshold
p initialized_array
```

预期 SP 正确且对齐；X0=X1，CMP 后 NZCV=6，B.EQ 跳到 data_init_done。变量为 100、350、{10,20,30,40}。此时不是启动循环复制成功，而是加载器已经提供正确数据。

## 13. GDB 实验 A：主动污染整个 BSS

```gdb
tbreak *bss_init_begin
continue
set $bss_start = (unsigned long)&__bss_start
set $bss_end = (unsigned long)&__bss_end
p/d $bss_end - $bss_start
set variable zero_value = 123
set variable explicit_zero = 456
set variable sample_buffer[0] = 999
set variable sample_buffer[7] = 888
set variable global_sum = 10000
p zero_value
p explicit_zero
p sample_buffer
p global_sum
set $ptr = $bss_start
while $ptr < $bss_end
    set *(unsigned char *)$ptr = 0xa5
    set $ptr = $ptr + 1
end
x/32bx $bss_start
```

只有在当前 GDB 已暂停、且地址范围确认无误时执行填充。实验中 BSS 包含静态局部变量 zero_count 和 boot_result，所以整段填充可以同时验证这些对象。不要修改栈或初始 DATA 镜像。

```gdb
info registers x0 x1
si
si
set $old_addr = $x0
x/4bx $old_addr
si
x/4bx $old_addr
p/d $x0 - $old_addr
```

预期从 A5 A5 A5 A5 变为 00 A5 A5 A5，X0 增加1。这里假定 PC 位于 bss_init_begin 对应 CMP，实际先用 `x/i $pc` 确认。随后：

```gdb
tbreak *bss_init_done
continue
p $x0 == $x1
p zero_value
p explicit_zero
p sample_buffer
p global_sum
set $ptr = $bss_start
set $nonzero = 0
while $ptr < $bss_end
    if *(unsigned char *)$ptr != 0
        set $nonzero = $nonzero + 1
    end
    set $ptr = $ptr + 1
end
p/d $nonzero
```

预期 nonzero=0。与单纯查看变量初始值不同，这证明了软件清零循环确实覆盖整个区间。

## 14. GDB 实验 A：进入 C 与静态局部变量

```gdb
tbreak *kernel_main
continue
p initialized_value
p zero_value
p global_sum
p boot_result
break static_test
continue
info locals
p count
p zero_count
finish
p/d (unsigned int)$x0
continue
p count
p zero_count
finish
p/d (unsigned int)$x0
tbreak *boot_success
continue
info registers x20 x22 sp
p initialized_value
p zero_value
p sample_buffer
p global_sum
p boot_result
```

`break static_test` 使用源码断点，通常越过函数序言；如果显示变量不可见，先检查 PC 与当前作用域。两次返回预期 7、9。

| 对象 | C 入口 | C 返回后 |
|---|---|---|
| initialized_value | 100 | 101 |
| threshold | 350 | 350 |
| initialized_array | 10,20,30,40 | 不变 |
| zero_value | 0 | 1 |
| explicit_zero | 0 | 0 |
| sample_buffer | 全零 | 1,2,3,4,5,6,7,8 |
| global_sum | 0 | 36 |
| boot_result | 0 | 0 |
| X20/X22 | 尚未设置 | 0/1 |

## 15. GDB 实验 B：真实 DATA 复制

退出上一个 QEMU，终端一 `make debug-split`，终端二 `gdb-multiarch boot_split.elf`。不要混用两个 ELF 的符号。

```gdb
target remote localhost:1234
break *boot_error
tbreak *data_init_begin
continue
info registers x0 x1 x2
p $x0 == $x1
set $data_src = $x0
set $data_dst = $x1
set $data_end = $x2
p/d $data_end - $data_dst
x/24bx $data_src
x/24bx $data_dst
set $ptr = $data_dst
while $ptr < $data_end
    set *(unsigned char *)$ptr = 0xcc
    set $ptr = $ptr + 1
end
x/24bx $data_dst
x/24bx $data_src
set $offset = (unsigned long)&initialized_value - $data_dst
set $value_src = $data_src + $offset
x/1uw $value_src
p/x initialized_value
```

预期源中的 initialized_value=100，目标为 0xcccccccc。X0 与 X1 不同。

```gdb
tbreak *data_copy_loop
continue
x/i $pc
si
si
set $old_src = $x0
set $old_dst = $x1
x/1bx $old_src
si
p/x $x3
p/d $x0 - $old_src
si
x/1bx $old_dst
p/d $x1 - $old_dst
```

第一条 LDRB 读取字节并将源指针加1，第二条 STRB 写入目标并将目标指针加1。两个指针变化相互独立。

```gdb
tbreak *data_init_done
continue
p initialized_value
p threshold
p initialized_array
set $i = 0
set $mismatch = 0
while $i < ($data_end - $data_dst)
    if *(unsigned char *)($data_src + $i) != *(unsigned char *)($data_dst + $i)
        set $mismatch = $mismatch + 1
    end
    set $i = $i + 1
end
p/d $mismatch
```

预期 mismatch=0，务必在 C 修改运行变量之前比较。还可以在实验 B 中重复 BSS 污染实验，验证没有被 PT_LOAD 覆盖的区域。

```gdb
tbreak *boot_success
continue
p initialized_value
x/1uw $value_src
p boot_result
info registers x20 x22 sp
```

预期 VMA 值101，LMA 值100。实验 B 可在满足启动条件的情况下再次执行初始化来恢复初始值，但这不是完整硬件复位。

## 16. 反向对照：跳过初始化

每个对照实验重新启动独立 QEMU 实例，不修改真实硬件或源文件。

### 16.1 跳过 BSS

实验 A 在 bss_init_begin 暂停：

```gdb
set variable zero_value = 123
set $pc = (unsigned long)&bss_init_done
tbreak *kernel_returned
continue
p/x $x0
p/x boot_result
```

若其他变量均已正确初始化，则预期 0x08。继续会进入 boot_error。

### 16.2 跳过 DATA

实验 B 在 data_init_begin 暂停：

```gdb
set variable initialized_value = 999
set $pc = (unsigned long)&data_init_done
tbreak *kernel_returned
continue
p/x boot_result
p (boot_result & 1) != 0
```

预期 bit0 置位；其他未初始化 DATA 也可能导致更多错误位，不能预设最终一定是 0x01。结束后重新启动恢复正常实验。

## 17. GDB / ELF / Monitor 命令速查

| 命令 | 作用 |
|---|---|
| make debug | 普通 ELF 加载与调试 |
| make debug-split | 分离 BIN 加载 |
| make debug-split-elf | 可选分离 ELF 加载 |
| make elf | 比较两个 ELF 的段和节 |
| make symbols | 两套符号地址 |
| make disasm | 生成反汇编文件 |
| readelf -SW | 节类型、大小、地址 |
| readelf -lW | PT_LOAD、FileSiz/MemSiz |
| objdump -h | VMA、LMA、大小 |
| objdump -s -j .data | 查看初始化字节 |
| nm -n | 按地址排序符号 |
| p/x &__data_load_start | LMA 地址 |
| p/x &__data_start | VMA 地址 |
| p/x &__bss_end | BSS 结束边界 |
| p/d $x1-$x0 | 计算地址差（须确认寄存器含义） |
| x/32bx 地址 | 查看32个字节 |
| x/8wx 地址 | 查看8个32位十六进制值 |
| x/4gx 地址 | 查看4个64位十六进制值 |
| x/1uw 地址 | 以无符号十进制显示32位值 |
| x/i $pc | 下一条待执行指令 |
| display/i $pc | 每次停止自动显示指令 |
| set $ptr = 地址 | GDB 便利变量 |
| set variable zero_value = 123 | 修改 C 对象 |
| set *(unsigned char *)$ptr = 0xa5 | 修改单字节内存 |
| set $pc = 地址 | 修改当前虚拟 CPU PC |
| while ... end | GDB 命令循环 |
| if ... end | GDB 条件语句 |
| si | 执行一条机器指令 |
| tbreak *符号 | 一次性地址断点 |
| break *boot_error | 错误入口断点 |
| finish | 运行至当前函数返回 |
| info locals | 查看当前局部变量 |
| p initialized_array | 查看数组 |
| monitor info mtree | Guest 物理内存映射 |
| disconnect | 断开远程调试 |

手动使用 ELF 工具请加 `aarch64-linux-gnu-` 前缀。GDB 的 p 用于计算表达式，x 用于读取指定地址的内存；两者不要混淆。`&initialized_value` 是变量地址，`initialized_value` 是变量内容。

## 18. 常见问题与排查

| 现象 | 原因及处理 |
|---|---|
| BSS 未清零也为零 | 加载器或 RAM 初值导致，使用 GDB 污染 |
| 普通布局 DATA 不执行复制 | LMA=VMA，正常 |
| 原地重跑后 DATA 未恢复 | 普通布局没有独立初始副本，重新加载镜像 |
| DATA 值错误 | 对照 LMA/VMA、Map、BIN 以及 ELF 符号 |
| BSS 清零覆盖 DATA | 检查起止地址及写入宽度 |
| 8B/16B 清零末尾越界 | 增加对齐断言或尾部处理 |
| BIN 很大 | 检查不同可加载节 LMA 间隔 |
| GDB 符号错误 | 不要混用 boot.elf 和 boot_split.elf |
| 静态局部值异常 | 检查其所属 DATA/BSS |
| boot_error | 在 kernel_returned 查看返回位图；早期 EL 错误另查 |
| 链接 undefined reference | 检查编译器生成的运行库调用 |
| 源与目标最终不同 | C 已修改运行值，应在 C 入口前比较 |
| 修改 linker.ld 未生效 | 检查 Makefile 依赖及实际运行镜像 |
| 没有终端输出 | 本节未实现 UART，使用 GDB 或 Monitor |

## 19. 与 xv6、U-Boot、Linux 的联系

xv6 的 proc 数组、锁、缓冲区等内核全局对象都依赖正确的初始化约定。不同加载器与启动协议可能承担部分初始化。U-Boot 的重定位和 Linux 内核的早期启动更加复杂，但同样需要明确链接、加载、运行地址以及静态对象的初始状态。

工业网关后续的设备状态、接收缓冲区、统计计数器和配置默认值都依赖这些基础机制。当前裸机阶段不应将尚未初始化的变量误认为有效硬件状态。

## 20. 实验验收与本节总结

根据用户勾选记录，本节 20/20 项任务完成（含可选实验）；未收到原始 QEMU/GDB 日志，讲义中的运行结果是预期值而非独立运行证据。

- [x] 创建工程
- [x] 完成 start.S 与 kernel.c
- [x] 完成两份链接脚本及 Makefile
- [x] 生成两种 ELF/BIN
- [x] 查看 DATA 初始字节
- [x] 验证普通布局 LMA=VMA
- [x] 验证分离布局 LMA!=VMA
- [x] 验证 SP
- [x] 验证 DATA 跳过
- [x] 主动污染 BSS
- [x] 单步 STRB
- [x] 扫描 BSS
- [x] 静态局部变量验证
- [x] boot_result=0、X22=1
- [x] 污染 DATA VMA
- [x] 单步 LDRB/STRB
- [x] 比较 LMA/VMA 数据
- [x] 验证运行变量101与初始镜像100
- [x] 跳过初始化的错误位图
- [x] 8字节清零优化

| 区域 | 启动要求 | 机制 |
|---|---|---|
| Stack | 有效且对齐的 SP | MOV SP |
| DATA | 正确初始值 | 加载或复制 |
| BSS | 全零初始状态 | 清零 |

第二章讲义进度 5/10。下一节 02-F：裸机 C 语言运行环境，学习 hosted/freestanding、-nostdlib/-nostartfiles/-nodefaultlibs、编译器隐式运行库调用，并实现 memcpy、memset、memmove、strlen。

参考资料（用于继续查阅）：GNU ld 文档 https://sourceware.org/binutils/docs/ld/ ；QEMU Generic Loader https://www.qemu.org/docs/master/system/generic-loader.html 。

## 21. 思考题与面试题

1. DATA 与 BSS 的区别？
2. 未显式初始化的全局整数为何为零？
3. 显式零初始化为何也可能位于 BSS？
4. 普通和静态局部变量区别？
5. BSS 为什么不需要等量文件字节？
6. SHT_NOBITS 含义？
7. FileSiz 与 MemSiz 区别？
8. QEMU 中不清零为何也可能为零？
9. 为何主动清零？
10. BSS 边界符号是普通变量吗？
11. 为什么使用左闭右开区间？
12. 为什么先判断边界？
13. WZR 和 XZR 区别？
14. STRB WZR,[X0],#1 执行过程？
15. 为什么用 HS 而不是 GE？
16. 8B 清零需要什么约束？
17. VMA 与 LMA 区别？
18. Flash 启动为何复制 DATA？
19. AT> IMAGE 的作用？
20. LOADADDR 与 ADDR 区别？
21. 何时可以跳过 DATA 复制？
22. DATA 复制需要哪些地址？
23. GDB 中变量地址是 LMA 还是 VMA？
24. 如何计算变量初始镜像地址？
25. 主动污染内存有什么意义？
26. 为什么检查静态局部变量？
27. 栈空间为何不需要全部清零？
28. 为什么依赖全局对象的 C 代码应在初始化之后调用？
29. 如何通过位图记录错误？
30. 建立完整 C 环境还需要什么？
31. 实验 B 为何使用 :NONE？
32. 为什么实验 B 的 BIN 反而更小？
33. LMA=VMA 时重跑 _start 能恢复已修改 DATA 吗？
34. memcpy 风格正向复制能处理任意重叠区域吗？
35. 为什么应在 kernel_main 前比较整个 DATA 源和目标？

## 22. 参考答案

1. DATA 通常保存非零初始化可写静态对象；BSS 通常保存零初始化对象。
2. C 静态存储期整数默认零初始化。
3. 零初始化可以通过 NOBITS 和清零实现。
4. 普通局部变量通常具有自动存储期，静态局部变量的生命周期覆盖整个程序。
5. 只需记录大小并保证运行时初始化为零。
6. 有节大小但不占对应文件内容。
7. 文件段字节数与运行内存段字节数。
8. ELF 加载或虚拟 RAM 初始状态已提供零值。
9. 保证在不同加载约定下建立正确初始状态。
10. 不是，是链接器定义的地址符号。
11. end-start 就是长度，并可表示空区间。
12. 避免空区间错误写入及越界。
13. 32位与64位零寄存器视图。
14. 写入一个零字节，随后 X0 加1。
15. HS 使用无符号大于等于，适合地址比较。
16. 区域长度为8的整数倍或处理尾部，满足访问对齐与内存属性。
17. VMA 是运行地址，LMA 是初始加载地址。
18. 初始镜像通常在 Flash，可写变量需要在 RAM 中运行。
19. 指定初始内容的加载区域。
20. 分别获取 LMA 与 VMA。
21. LMA=VMA 且初始内容已由加载环境正确建立时。
22. 源起点、目标起点和目标结束边界。
23. 通常为 VMA。
24. DATA LMA + (变量VMA - DATA VMA)。
25. 建立可控的非零/错误状态，排除加载器预先初始化的干扰。
26. 它们同样具有静态存储期，依赖 DATA/BSS 初始化。
27. 有效且正确对齐的 SP 就可以分配栈帧，未使用空间不必为零。
28. 否则变量不符合 C 语言的初始状态约定。
29. 为每类错误分配独立位，使用 OR 设置。
30. 基础运行库、处理器必要状态、异常处理和设备支持等，按需求建立。
31. 避免 BSS/stack 被归入具有不同 LMA 的 DATA 加载段，并由启动程序保证初始化。
32. BIN 按 LMA 排列，分离布局初始数据紧邻代码与只读数据，省去普通布局的4KiB对齐间隔。
33. 不能，原始初始值已被覆盖，需要重新加载或独立副本。
34. 不能，需要非重叠约束或按重叠方向选择复制方向。
35. C 执行后正常修改变量会导致两者不再相等，不能据此判断初始化失败。
