# Chapter 02-F：ARM64 裸机 C 语言运行环境

> Embedded-Edge-Gateway 正式课程讲义 | 前置：02-D 栈初始化、02-E DATA/BSS 初始化 | 平台：QEMU virt / Cortex-A57 / 单核 EL1 / 128 MiB RAM

## 1. 学习目标与知识路线

本节从能执行 C 函数推进到能够自主提供基础运行库。目标不是实现完整 libc，而是理解编译器、启动文件、链接器和运行库之间的责任边界，并实现五个可复用函数。

```text
02-C 链接脚本 → 02-D SP → 02-E DATA/BSS
                               ↓
                   02-F 基础运行库（当前）
                               ↓
                   02-G PL011 UART → 02-H printf
```

完成后应能解释 freestanding、定位 undefined reference、分析重叠复制、阅读 O0/O2 汇编、通过 GDB 验证缓冲区和返回值。当前无 UART 输出，结果依靠 GDB 和错误位图。实验完成情况尚未收到本节用户实际运行日志，不预先标记通过。

## 2. Hosted 与 Freestanding

| 项目 | Hosted | Freestanding |
|---|---|---|
| 入口 | 通常 main | 实现自定，如 kernel_main |
| 启动 | 工具链与加载器 | 自己或固件提供 |
| 标准库 | 完整宿主标准库支持 | 不要求完整宿主库 |
| 系统调用 | 通常可用 | 不一定存在 |
| 例子 | Ubuntu 应用 | xv6 内核、Bootloader、裸机 |

```text
Linux 应用                  裸机应用
    main()                   kernel_main()
      ↓                          ↓
 libc / CRT                 自建基础运行库
      ↓ (部分函数)               ↓
 系统调用                    start.S / 驱动
      ↓                          ↓
 Linux kernel                QEMU virt 硬件
      ↓
 硬件
```

memcpy、memset、strlen 不需要系统调用；printf 需要格式化和输出后端，UART 可作为裸机后端；malloc 需要内存分配器，并非一定需要操作系统。Freestanding 仍可使用 stdint.h、stddef.h、stdbool.h、limits.h 等基础头文件。

### 2.1 libc、CRT、libgcc

libc 是 C 库；CRT 在本章指启动和运行支持（如 crt1.o）；libgcc 提供编译器辅助函数，例如某些 128 位整数除法使用 __divti3/__udivti3。ARM64 普通整数除法有 UDIV/SDIV。不能把 libc 和系统调用画等号，也不能把 -nostdlib 理解为禁止使用任何库。

```text
QEMU Loader
  ↓ _start
  ├─ 检查 EL1、屏蔽 DAIF
  ├─ SPSel=1，SP=__stack_top
  ├─ DATA 复制（LMA=VMA 时跳过）
  ├─ BSS 清零
  └─ BL kernel_main
         ├─ 调用自建运行库
         └─ 返回错误位图
             ↓
       boot_success / boot_error
```

## 3. 编译与链接参数

| 参数 | 用途 |
|---|---|
| -ffreestanding | 独立环境语义，GCC 隐含 -fno-builtin |
| -fno-builtin | 关闭普通库函数名的 builtin 识别，不保证无辅助调用 |
| -fno-pie | 编译阶段不生成 PIE |
| -no-pie | GCC 驱动链接阶段不生成 PIE |
| -fno-stack-protector | 不插入依赖 __stack_chk_fail 等的检查 |
| -mgeneral-regs-only | 避免依赖尚未配置的 FP/SIMD 寄存器 |
| -fno-common | 暂定定义不生成 COMMON 符号 |
| -fno-unwind-tables / -fno-asynchronous-unwind-tables | 禁用相应展开表 |
| -fno-omit-frame-pointer | 尽量保留 FP，不保证每个叶子函数有 FP |
| -ffunction-sections / -fdata-sections | 每函数、对象可独立成节 |
| -O0 / -O2 | 调试优先 / 优化 |

```bash
echo | aarch64-linux-gnu-gcc -dM -E - | grep __STDC_HOSTED__
echo | aarch64-linux-gnu-gcc -ffreestanding -dM -E - | grep __STDC_HOSTED__
aarch64-linux-gnu-gcc -print-libgcc-file-name
```

预期宏分别为 1 和 0。

| GCC 驱动选项 | 默认启动文件 | 默认库 |
|---|---|---|
| 普通链接 | 加入 | 加入 |
| -nostartfiles | 不加入 | 加入 |
| -nodefaultlibs | 加入 | 不加入 |
| -nostdlib | 不加入 | 不加入 |

```text
main.o + 默认 CRT + 默认 libc/libgcc → GCC 驱动 → ld → 用户态 ELF
start.o + main.o + memory.o + string.o → ld -T linker.ld → 裸机 ELF
```

如果用 GCC 驱动链接：

```bash
aarch64-linux-gnu-gcc -nostdlib -static -no-pie -T linker.ld \
  build/O0/boot/start.o build/O0/kernel/main.o \
  build/O0/lib/memory.o build/O0/lib/string.o -o /tmp/boot.elf
```

需要 libgcc 时显式在对象文件后加入 -lgcc，先确认库的目标环境与依赖。当前使用 ld 直接链接，不自动引入 CRT 或默认库。

参考：GCC 13.3 [C dialect options](https://gcc.gnu.org/onlinedocs/gcc-13.3.0/gcc/C-Dialect-Options.html)、[Link options](https://gcc.gnu.org/onlinedocs/gcc-13.3.0/gcc/Link-Options.html)、[Standards](https://gcc.gnu.org/onlinedocs/gcc-13.3.0/gcc/Standards.html)。

## 4. 编译器隐式生成运行库调用

```c
struct Packet { unsigned char payload[1024]; };
void copy_packet(struct Packet *dst, const struct Packet *src) {
    *dst = *src;
}
```

```text
结构体赋值 → 编译器降低为复制操作 → 可能 BL/B memcpy
                                          ↓
                                  R_AARCH64_CALL26/JUMP26
                                          ↓
                             链接器解析 memory.o 中的定义
```

GCC freestanding 环境仍需提供 memcpy、memmove、memset、memcmp。具体是否生成调用取决于编译器与优化。O2 也可能尾调用 B memcpy，而不是 BL。

```bash
aarch64-linux-gnu-nm -u build/O0/kernel/main.o
aarch64-linux-gnu-objdump -dr --disassemble=copy_packet build/O0/kernel/main.o
```

U 为未定义，T 为代码节全局定义。头文件仅声明接口，不提供机器代码。最终 ELF 应无未解析符号。仅检查 nm -u 不足以发现同一目标文件内部递归自调用，还需看反汇编。

## 5. memset：字节填充

函数 `void *memset(void *dst, int value, size_t n)` 将 value 转为 unsigned char，填充 n 个字节，并返回原始 dst。unsigned char 可以访问对象字节表示。

```text
地址偏移    +0 +1 +2 +3 +4 +5 +6 +7
初始内容    12 34 FF 00 89 C1 55 23
第1次写入   A5 34 FF 00 89 C1 55 23
第2次写入   A5 A5 FF 00 89 C1 55 23
完成        A5 A5 A5 A5 A5 A5 A5 A5
```

`memset(array, 1, sizeof(array))` 对 uint32_t 数组的每个元素产生 0x01010101，即 16843009，不是 1。对每个整数赋值应使用循环。value=-1 对应 FF；0x1A5 对应 A5。

AAPCS64：X0=dst，W1=value，X2=n，返回 X0=dst。STRB 仅保存低8位。零长度不访问数据，测试使用有效指针，不把 NULL 零长度调用视作普遍可移植行为。

## 6. memcpy：不重叠复制

`void *memcpy(void *restrict dst, const void *restrict src, size_t n)` 要求有效且不重叠的内存范围。restrict 表达接口的非重叠访问约束；它不是运行时检测。

```text
SRC: 11 22 33 44 55 66 77 88
       ↓ LDRB
       W4
       ↓ STRB
DST: 11 00 00 00 00 00 00 00  第一次
DST: 11 22 00 00 00 00 00 00  第二次
DST: 11 22 33 44 55 66 77 88  完成
```

教学用汇编（不加入本节工程）：

```asm
.global asm_memcpy
asm_memcpy:
    mov x3, x0
    cbz x2, .Ldone
.Lloop:
    ldrb w4, [x1], #1
    strb w4, [x3], #1
    subs x2, x2, #1
    b.ne .Lloop
.Ldone:
    ret
```

| 寄存器 | 入口 | 循环结束 |
|---|---|---|
| X0 | dst | 原始 dst |
| X1 | src | src+n |
| X2 | n | 0 |
| X3 | 临时 | dst+n |
| W4 | 临时 | 最后复制的字节（n>0） |

不能使用标准 memcpy 复制重叠区域，否则属于未定义行为。

## 7. memmove：重叠复制的核心

假设 buffer="ABCDEFGH"，含第9字节 NUL。`memmove(buffer+2, buffer, 6)` 源区间 [0,6)，目标 [2,8)。

```text
偏移     0 1 2 3 4 5 6 7 8
内存     A B C D E F G H 0
源       ├─────────┤
目标         ├─────────┤
重叠         C D E F
```

错误的手写正向循环：

| 步骤 | 赋值 | 内存 |
|---|---|---|
| 0 | 初始 | ABCDEFGH |
| 1 | [2]=[0] | ABADEFGH |
| 2 | [3]=[1] | ABABEFGH |
| 3 | [4]=[2] | ABABAFGH |
| 4 | [5]=[3] | ABABABGH |
| 5 | [6]=[4] | ABABABAH |
| 6 | [7]=[5] | ABABABAB |

正确的反向循环：

| 步骤 | 赋值 | 内存 |
|---|---|---|
| 0 | 初始 | ABCDEFGH |
| 1 | [7]=[5] | ABCDEFGF |
| 2 | [6]=[4] | ABCDEFEF |
| 3 | [5]=[3] | ABCDEDEF |
| 4 | [4]=[2] | ABCDCDEF |
| 5 | [3]=[1] | ABCBCDEF |
| 6 | [2]=[0] | ABABCDEF |

左移 `memmove(buffer,buffer+2,6)` 正向复制，最终 CDEFGHGH；最后两个字节未移动，NUL 仍在索引8。

```text
                 dst == src 或 n == 0?
                    /            \
                  是             否
                 return      dst 地址 < src?
                              /         \
                            是          否
                         正向复制     反向复制
                              \         /
                               return dst
```

本实现对 dst>src 的不重叠区域也采用反向复制，正确但不一定最快。uintptr_t 地址数值比较适用于本平台平坦地址空间；不同对象指针直接关系比较不具有通用可移植性。

错误：`for(size_t i=n-1;i>=0;i--)`，无符号 i>=0 恒真，n=0 时初值已回绕。正确：`while(n!=0){ --n; d[n]=s[n]; }`。不要给 memmove 添加 restrict，因为它允许重叠。

## 8. memcmp 与 strlen

memcmp 按 unsigned char 比较第一处不同字节。返回符号，不保证特定差值。

```text
A: 10 20 30 40
B: 10 20 35 10
    =  =  <  不再比较
本实现返回 30-35=-5
```

注意不能使用有符号 char 进行字节大小比较。memcmp 也不等同于比较整数大小、结构体成员语义或恒定时间密码比较。

strlen 统计 NUL 前字节数：

```text
字符   A  R  M  6  4  \0
十六进制41 52 4D 36 34 00
索引   0  1  2  3  4  5
       └── strlen=5 ──┘
sizeof(char message[]="ARM64") 对该数组为6；sizeof 指针不是字符串长度。
```

二进制数据 11 22 00 33 44 长度为5，但作为字符串 strlen=2。串口、Modbus、网络数据必须保存实际长度；没有 NUL 的数据不能调用 strlen。

## 9. 优化陷阱与安全边界

编译器可能识别内存循环并生成 memset/memcpy 调用，若发生在自身实现中会形成自递归。GCC 对 memory.c/string.c 单独使用 -fno-tree-loop-distribute-patterns，仍需检查反汇编，不保证所有编译器均如此。Clang 静态检查不使用该 GCC 专用选项。

```text
错误: memset → 编译器生成 memset → memset → ...
正确: memset → STRB 循环 → RET
```

本节先用字节循环，不做未经对齐和对象访问规则验证的 uint64_t 指针强转优化。普通 memcpy/memset 不替代 MMIO 专用访问接口，不能假定访问宽度、顺序及副作用符合设备要求。

## 10. 完整实验工程

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/02_baremetal/06_c_runtime
cd labs/02_baremetal/06_c_runtime
mkdir -p boot kernel lib include
```

```text
06_c_runtime/
├── boot/start.S
├── kernel/main.c
├── lib/memory.c
├── lib/string.c
├── include/runtime.h
├── linker.ld
└── Makefile
```

本节复用 02-E 普通 RAM 启动和链接脚本，保留 DATA/BSS 调试标签；为 memcpy 声明和定义统一补上 restrict，其余功能与授课版一致。以下七个文件可直接复制使用。


### 10.1 `boot/start.S`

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


### 10.2 `linker.ld`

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


### 10.3 `include/runtime.h`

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


### 10.4 `lib/memory.c`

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


### 10.5 `lib/string.c`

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


### 10.6 `kernel/main.c`

```c
#include "runtime.h"
#define ERR_MEMSET       (1U << 0)
#define ERR_MEMCPY       (1U << 1)
#define ERR_MOVE_RIGHT   (1U << 2)
#define ERR_MOVE_LEFT    (1U << 3)
#define ERR_MEMCMP       (1U << 4)
#define ERR_STRLEN       (1U << 5)
#define ERR_ZERO_LENGTH  (1U << 6)
#define ERR_RETURN_VALUE (1U << 7)
#define ERR_STRUCT_COPY  (1U << 8)
unsigned char source_buffer[8] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88
};
unsigned char fill_buffer[8], destination_buffer[8];
char move_right[9], move_left[9];
volatile uint32_t boot_result;
struct Packet { unsigned char payload[1024]; };
struct Packet packet_src, packet_dst;
__attribute__((noinline))
void copy_packet(struct Packet *dst, const struct Packet *src)
{
    *dst = *src;
}
uint32_t kernel_main(void)
{
    uint32_t errors = 0;
    void *result = memset(fill_buffer, 0xA5, sizeof(fill_buffer));
    for (size_t i = 0; i < sizeof(fill_buffer); i++)
        if (fill_buffer[i] != 0xA5) errors |= ERR_MEMSET;
    if (result != fill_buffer) errors |= ERR_RETURN_VALUE;

    result = memcpy(destination_buffer, source_buffer, sizeof(source_buffer));
    for (size_t i = 0; i < sizeof(source_buffer); i++)
        if (destination_buffer[i] != source_buffer[i]) errors |= ERR_MEMCPY;
    if (result != destination_buffer) errors |= ERR_RETURN_VALUE;

    memcpy(move_right, "ABCDEFGH", 9);
    result = memmove(move_right + 2, move_right, 6);
    if (memcmp(move_right, "ABABCDEF", 9) != 0) errors |= ERR_MOVE_RIGHT;
    if (result != move_right + 2) errors |= ERR_RETURN_VALUE;

    memcpy(move_left, "ABCDEFGH", 9);
    result = memmove(move_left, move_left + 2, 6);
    if (memcmp(move_left, "CDEFGHGH", 9) != 0) errors |= ERR_MOVE_LEFT;
    if (result != move_left) errors |= ERR_RETURN_VALUE;

    if (memcmp("ABC", "ABC", 3) != 0 ||
        memcmp("ABC", "ABD", 3) >= 0 ||
        memcmp("ABD", "ABC", 3) <= 0) errors |= ERR_MEMCMP;
    if (strlen("ARM64") != 5 || strlen("") != 0) errors |= ERR_STRLEN;

    unsigned char old = fill_buffer[0];
    memset(fill_buffer, 0, 0);
    memcpy(fill_buffer, source_buffer, 0);
    memmove(fill_buffer + 1, fill_buffer, 0);
    if (fill_buffer[0] != old || fill_buffer[1] != 0xA5 ||
        memcmp("A", "B", 0) != 0) errors |= ERR_ZERO_LENGTH;

    for (size_t i = 0; i < sizeof(packet_src.payload); i++)
        packet_src.payload[i] = (unsigned char)(i & 0xFF);
    copy_packet(&packet_dst, &packet_src);
    if (memcmp(packet_dst.payload, packet_src.payload,
               sizeof(packet_src.payload)) != 0) errors |= ERR_STRUCT_COPY;
    boot_result = errors;
    return errors;
}
```


### 10.7 `Makefile`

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
C_SRCS := kernel/main.c lib/memory.c lib/string.c
ASM_SRCS := boot/start.S
OBJS := $(addprefix $(BUILD)/,$(C_SRCS:.c=.o) $(ASM_SRCS:.S=.o))
DEPS := $(OBJS:.o=.d)
LDFLAGS := -T linker.ld -Map=$(TARGET).map
QEMU_FLAGS := -machine virt,gic-version=2,secure=off,virtualization=off \
    -cpu cortex-a57 -smp 1 -m 128M -display none -serial none -monitor stdio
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


## 11. 工程与测试逻辑解析

启动代码使用 02-E 的完整初始化逻辑，不在 BSS 未清零前调用 C 运行库。若确认 SP 已初始化且 memset 无其他运行时依赖，也可用 `ldr x0,=__bss_start; mov w1,#0; ldr x2,=__bss_end; sub x2,x2,x0; bl memset` 替代，但本节暂不修改。

链接脚本保留 64 KiB 栈、RX/RW 两段、DATA 4 KiB 对齐和 LMA=VMA 断言。两个 Packet 对象增加 2048 B BSS，但并不要求 BIN 增加同样大小。`.bss` 不包含栈，size 命令的 bss 统计可能包含 `.stack` 等 NOBITS 节。

Makefile：`OPT ?= -O0` 设置可覆盖默认值，`$(subst -,,$(OPT))` 将 -O0 变成 O0，`$(dir $@)` 获得目标目录，`-MMD -MP` 生成头文件依赖和辅助规则，`-include` 在首次构建没有 .d 时仍能工作。改变 linker.ld 触发重新链接。改变同一 OPT 下的其他编译参数需 clean 或主动重建。

| Bit | 掩码 | 检查 |
|---|---|---|
| 0 | 0x001 | memset |
| 1 | 0x002 | memcpy |
| 2 | 0x004 | memmove 右移 |
| 3 | 0x008 | memmove 左移 |
| 4 | 0x010 | memcmp |
| 5 | 0x020 | strlen |
| 6 | 0x040 | 零长度 |
| 7 | 0x080 | 返回地址 |
| 8 | 0x100 | 结构体复制 |

例如 boot_result=0x104 表示右移和结构体复制测试失败。注意当前测试主要验证常见路径，不是完整 libc 一致性测试；多个测试共用 memcmp 判定，进一步测试应独立逐字节检查，避免错误实现掩盖其他错误。

## 12. 编译、符号与 ELF 分析

```bash
make
make OPT=-O2
make elf
make symbols
make size
make size OPT=-O2
make undefined
make undefined OPT=-O2
aarch64-linux-gnu-nm -u build/O0/kernel/main.o
aarch64-linux-gnu-nm build/O0/lib/memory.o
aarch64-linux-gnu-nm build/O0/lib/string.o
```

```text
main.o: U memset    → memory.o: T memset
        U memcpy    →           T memcpy
        U memmove   →           T memmove
        U memcmp    →           T memcmp
        U strlen    → string.o: T strlen
```

故意缺少 memory.o：

```bash
aarch64-linux-gnu-ld -T linker.ld build/O0/boot/start.o \
  build/O0/kernel/main.o build/O0/lib/string.o \
  -o /tmp/boot_missing_memory.elf
```

预期链接失败，说明声明不能代替实现。正常工程用 make 构建。

### 12.1 本次实际静态构建检查

使用 Clang `--target=aarch64-none-elf`、LLD、LLVM objcopy 对上述七个文件中的源码和脚本分别进行 O0/O2 构建（非 GNU Makefile 原样运行；Clang 不使用 GCC 专用循环优化参数）。两个版本均生成 ARM64 ELF/BIN，最终 ELF 的 `nm -u` 无输出，memory.o 也无未定义符号。

| size 统计 | O0 | O2 |
|---|---:|---:|
| text（含只读数据） | 2170 | 1462 |
| data | 8 | 8 |
| bss（含栈） | 67624 | 67624 |
| 合计 | 69802 | 69094 |
| BIN 文件字节数 | 4104 | 4104 |

text 下降约 32.6%，BIN 大小因 DATA 固定对齐至 0x40081000 而保持不变。实际 GCC 结果可能不同。

| 符号 | O0 | O2 |
|---|---|---|
| _start | 0x40080000 | 0x40080000 |
| boot_success | 0x40080078 | 0x40080078 |
| kernel_main | 0x400800EC | 0x400800C0 |
| memset | 0x4008057C | 0x40080448 |
| memcpy | 0x400805EC | 0x40080498 |
| memmove | 0x40080660 | 0x400804FC |
| memcmp | 0x4008075C | 0x40080548 |
| strlen | 0x40080808 | 0x40080570 |
| __bss_start | 0x40081010 | 0x40081010 |
| __bss_end | 0x40081838 | 0x40081838 |
| __stack_bottom | 0x40081840 | 0x40081840 |
| __stack_top | 0x40091840 | 0x40091840 |

```text
高地址
0x40091840  ┌────────────────────┐ ← 初始 SP
            │ Stack 64 KiB       │
0x40081840  ├────────────────────┤
            │ 对齐间隔 8 B       │
0x40081838  ├────────────────────┤
            │ .bss 2088 B        │
            │ packet_dst/src 等  │
0x40081010  ├────────────────────┤
            │ 对齐间隔 8 B       │
0x40081008  ├────────────────────┤
            │ .data 8 B          │
0x40081000  ├────────────────────┤
            │ 对齐间隔           │
            │ .rodata / .text    │
0x40080000  └────────────────────┘ ← _start
低地址（不按比例）
```

当前环境没有 GNU ARM64 GCC 与 QEMU System，以上为静态构建结果，不代表 QEMU 已运行通过。下面 GDB 输出为理论预期，地址应以自己的 ELF 为准。

## 13. GDB 实验：memset

终端一 `make debug`；终端二 `gdb-multiarch build/O0/boot.elf`。

```gdb
set architecture aarch64
target remote localhost:1234
break *boot_error
tbreak *memset
continue
info registers x0 x1 x2 sp pc
set $fill_addr = $x0
set $entry_sp = $sp
x/8bx $fill_addr
disassemble /r memset
display/i $pc
```

预期 X0=&fill_buffer，W1=0xA5，X2=8，目标原为全0。根据反汇编找到实际 STRB 地址，使用 `tbreak *0x实际地址`（替换为自己的地址），continue 到该指令前，再 si 执行，`x/8bx $fill_addr` 查看第一个字节。若有其他断点先通过 info breakpoints 确认并禁用。

```gdb
finish
x/8bx $fill_addr
p $x0 == $fill_addr
p $sp == $entry_sp
```

预期八个 A5、返回地址相等、SP 恢复。若 finish 无法正确展开，使用 disassemble 查看调用者 BL 的下一条指令或保存入口 LR 并设一次性断点。

## 14. GDB 实验：memcpy

```gdb
tbreak *memcpy
continue
info registers x0 x1 x2
set $copy_dst = $x0
set $copy_src = $x1
set $copy_len = $x2
x/8bx $copy_src
x/8bx $copy_dst
disassemble /r memcpy
finish
x/8bx $copy_dst
p $x0 == $copy_dst
```

第一次显式调用预期 n=8，src=source_buffer，dst=destination_buffer。源字节 11 22 33 44 55 66 77 88，目标由全零变为相同序列。若先命中隐式调用，使用 bt 和参数确认，不能直接假定来源。

## 15. GDB 实验：memmove

使用一次性断点避免先前 memset/memcpy 的持久断点干扰。若已设置普通断点，用 `info breakpoints`、`disable 编号` 清理，只保留 boot_error。

```gdb
tbreak *memmove
continue
info registers x0 x1 x2
p/d (long)$x0 - (long)$x1
x/s &move_right
disassemble /r memmove
finish
x/s &move_right
```

预期差2，调用前 ABCDEFGH，调用后 ABABCDEF。反向循环从索引5至0。再进行左移：

```gdb
tbreak *memmove
continue
p/d (long)$x0 - (long)$x1
x/s &move_left
finish
x/s &move_left
```

预期差-2，结果 CDEFGHGH。长度为6，未修改终止符和末尾两个字符。

## 16. GDB 实验：隐式结构体复制

```bash
aarch64-linux-gnu-objdump -dr --disassemble=copy_packet build/O0/kernel/main.o
aarch64-linux-gnu-objdump -dr --disassemble=copy_packet build/O2/kernel/main.o
```

```gdb
tbreak *copy_packet
continue
info registers x0 x1
disassemble /r copy_packet
```

如果内部有 BL/B memcpy，则 `tbreak *memcpy` 后 continue，检查 X0、X1、X2=1024。O2 尾调用可能不保留 copy_packet 的独立栈帧，bt 不保证出现所有函数。若编译器展开复制，观察 LDR/STR 序列即可。

## 17. O0/O2 对照与最终验收

```bash
aarch64-linux-gnu-objdump -d --disassemble=memset build/O0/boot.elf
aarch64-linux-gnu-objdump -d --disassemble=memset build/O2/boot.elf
aarch64-linux-gnu-objdump -dr build/O2/lib/memory.o
aarch64-linux-gnu-nm -u build/O2/lib/memory.o
```

```text
O0 常见：X0/W1/X2 → 保存到栈 → LDR → STRB → 恢复 SP
O2 常见：X0/W1/X2 → 直接使用寄存器 → STRB → RET
```

调用 ABI 不变，优化后不一定有栈帧。检查运行库内是否存在跳转回自身的指令；nm -u 空不代表不存在已解析的递归调用。

重新启动 QEMU 并连接对应 ELF，清除旧断点后：

```gdb
break *boot_error
break *boot_success
continue
p/x boot_result
info registers x20 x22 sp
p $sp == (unsigned long)&__stack_top
x/8bx &fill_buffer
x/8bx &source_buffer
x/8bx &destination_buffer
x/s &move_right
x/s &move_left
x/32bx &packet_src
x/32bx &packet_dst
```

| 项目 | O0/O2 共同预期 |
|---|---|
| boot_result / X20 | 0 |
| X22 | 1（成功断点） |
| SP | __stack_top |
| fill_buffer | A5 重复8次 |
| source_buffer/destination_buffer | 11 22 33 44 55 66 77 88 |
| move_right | ABABCDEF |
| move_left | CDEFGHGH |
| packet_src/dst | 00～FF 循环4次 |

O2：先退出旧 QEMU，再 `make debug OPT=-O2`，使用 `gdb-multiarch build/O2/boot.elf` 重复验证。失败时在 kernel_returned 读取 W0；boot_error 入口的 X22 尚未被清零，需 si 后再查看。若早期 EL 检查失败，boot_result 尚不能作为有效诊断。

### 17.1 扩展测试建议

- memset 值 0x1A5、-1，验证低8位；在目标前后放哨兵，确认不越界。
- memmove 同地址、左右重叠、完全不重叠、n=0；每个字节独立与预期比较。
- memcmp 比较 0x80 与 0x7f，应为正；验证第一个不同字节决定结果。
- strlen 空字符串、内嵌 NUL，确保测试传入合法终止字符串。
- 不要用重叠 memcpy 作为正确性测试，它属于未定义行为。

## 18. GDB 与构建工具速查

| 指令 | 用途 |
|---|---|
| gcc -dM -E - | 查看宏 |
| gcc -### | 查看计划执行的工具链命令 |
| gcc -print-libgcc-file-name | 查 libgcc |
| nm -u | 未定义符号 |
| nm -n | 按地址排序 |
| objdump -dr | 反汇编与重定位 |
| objdump -d --disassemble=memcpy | 单函数反汇编 |
| readelf -SW/-lW | 节与加载段 |
| make undefined OPT=-O2 | 最终 ELF 符号检查 |
| break *memcpy | 机器指令入口断点 |
| tbreak *memcpy | 一次性断点 |
| info breakpoints | 查看断点编号 |
| disable 编号 / delete 编号 | 禁用/删除断点 |
| info registers x0 x1 x2 | 查看参数 |
| set $dst=$x0 | 保存便利变量 |
| x/8bx $dst | 查看8字节 |
| x/s &move_right | 查看 NUL 终止字符串 |
| si / ni | 指令单步进入/跨过调用 |
| finish / bt | 返回当前函数/回溯 |
| display/i $pc | 自动显示下一条指令 |
| disassemble /r 函数 | 显示机器编码 |
| p/x boot_result | 查看错误位图 |

交叉工具命令应加 aarch64-linux-gnu- 前缀。

## 19. 常见错误

| 现象 | 排查 |
|---|---|
| undefined reference to memcpy | 检查 memory.o 是否参与链接 |
| multiple definition of _start | 检查默认 CRT 是否加入 |
| __stack_chk_fail 未定义 | 检查栈保护选项或提供运行时 |
| __divti3 未定义 | 检查 libgcc 辅助函数 |
| memset 递归 | 检查优化与反汇编 |
| memmove 结果错误 | 检查方向、长度、无符号回绕 |
| 整数数组填充值错误 | memset 是字节填充 |
| strlen 越界 | 检查终止符 |
| O2 变量 optimized out | 查看寄存器与汇编，或 O0 调试 |
| 断点反复命中无关调用 | 用 tbreak 或 disable 持久断点 |
| 修改头文件未重新编译 | 检查 .d 依赖 |
| O0 正常 O2 异常 | 排查未定义行为、优化生成调用、ABI |
| 无串口输出 | 本节未实现 UART，使用 GDB |

## 20. 与 xv6、网关项目的联系

xv6 的 kernel/string.c 同样提供基础内存与字符串操作；物理页分配时使用 memset 填充内存。它不依赖 Ubuntu 用户态 glibc。当前工程沿用相同思想。网关后续会用 memcpy 复制采集帧、memmove 整理线性接收缓存（环形缓冲区也可以通过索引避免移动）、memcmp 比较协议字段、strlen 处理文本日志。二进制协议应始终携带长度。

```text
应用：kernel_main / 数据处理
库：  memory.c / string.c
驱动：下一节 UART
启动：start.S / SP / DATA / BSS
链接：linker.ld / ELF
硬件：QEMU virt / Cortex-A57
```

## 21. 实验验收清单（待实际确认）

- [ ] 理解 Hosted/Freestanding
- [ ] 理解 libc/CRT/libgcc
- [ ] 理解三个链接参数
- [ ] 理解隐式 memcpy 调用
- [ ] 创建模块目录
- [ ] 完成 runtime.h
- [ ] 完成 memory.c
- [ ] 完成 string.c
- [ ] 完成 start.S 和 linker.ld
- [ ] 完成 Makefile
- [ ] 生成 O0 ELF/BIN
- [ ] 生成 O2 ELF/BIN
- [ ] 检查符号
- [ ] 缺失 memory.o 反向实验
- [ ] GDB 验证 memset
- [ ] GDB 验证 memcpy
- [ ] 验证 memmove 右移
- [ ] 验证 memmove 左移
- [ ] 分析 copy_packet
- [ ] 检查 O2 自调用
- [ ] O0 boot_result=0
- [ ] O2 boot_result=0


第二章理论教学 6/10（60%）。下一节 02-G：PL011 UART 串口驱动，学习波特率、FIFO、MMIO、轮询及 uart_init/putc/getc/puts。

## 22. 思考题与面试题

1. Hosted 与 Freestanding 有何区别？
2. 能否使用 stdint.h？
3. libc 和系统调用有何区别？
4. CRT 是什么？
5. libgcc 是什么？
6. -ffreestanding 的作用？
7. -fno-builtin 能否禁止一切隐式调用？
8. 三个 nostd 参数如何区分？
9. 为什么无需默认 CRT？
10. 为什么结构体赋值可能调用 memcpy？
11. GCC freestanding 需要哪些内存函数？
12. 为什么使用 unsigned char？
13. memset 整数数组为1结果？
14. memset 返回什么？
15. memcpy 与 memmove 区别？
16. 右移重叠为何反向复制？
17. 左移6字节为何 CDEFGHGH？
18. size_t i>=0 有何问题？
19. 为何用 uintptr_t 比较地址？
20. memcmp 如何决定符号？
21. memcmp 必须返回精确差值吗？
22. strlen 与 sizeof 区别？
23. 二进制协议为何不用 strlen？
24. 为何运行库可能自递归？
25. nm -u 能检测所有自调用吗？
26. U/T 符号含义？
27. O0/O2 参数寄存器有何区别？
28. 为何独立构建目录？
29. MMD/MP 有何作用？
30. 为什么保留汇编 BSS 清零？
31. 可用 memcpy 直接访问 MMIO 吗？
32. 为什么 BIN 不一定随 text 缩小？
33. 为什么 GDB 用 tbreak？
34. boot_result=0x104 表示什么？
35. 为什么尚不能直接 printf？


## 23. 参考答案

1. **Hosted 与 Freestanding 有何区别？** 后者不要求完整宿主运行环境，入口由实现定义。
2. **能否使用 stdint.h？** 可以，基础类型定义不必链接完整 libc。
3. **libc 和系统调用有何区别？** 库是函数接口，系统调用请求内核服务，许多库函数无需系统调用。
4. **CRT 是什么？** 本章指启动文件及运行支持。
5. **libgcc 是什么？** 编译器辅助运行库，例如部分宽整数运算。
6. **-ffreestanding 的作用？** 采用独立环境语义，GCC 隐含 -fno-builtin。
7. **-fno-builtin 能否禁止一切隐式调用？** 不能。
8. **三个 nostd 参数如何区分？** nostdlib 禁止默认启动文件与库；nostartfiles 仅禁止启动文件；nodefaultlibs 仅禁止默认库。
9. **为什么无需默认 CRT？** 已自主实现 _start 和内存初始化。
10. **为什么结构体赋值可能调用 memcpy？** 编译器可能将复制降低成库函数调用。
11. **GCC freestanding 需要哪些内存函数？** memcpy、memmove、memset、memcmp。
12. **为什么使用 unsigned char？** 可访问对象字节表示，并避免有符号字节比较问题。
13. **memset 整数数组为1结果？** 每字节01，uint32_t 元素0x01010101。
14. **memset 返回什么？** 原始目标地址。
15. **memcpy 与 memmove 区别？** 前者要求不重叠，后者支持重叠。
16. **右移重叠为何反向复制？** 避免提前覆盖还未读取的源。
17. **左移6字节为何 CDEFGHGH？** 最后两个字节没有被修改。
18. **size_t i>=0 有何问题？** 无符号数恒满足，递减可能回绕。
19. **为何用 uintptr_t 比较地址？** 在本平坦地址平台可按数值排序，避免不相关对象指针直接关系比较的限制。
20. **memcmp 如何决定符号？** 第一对不同的无符号字节。
21. **memcmp 必须返回精确差值吗？** 否，只保证符号。
22. **strlen 与 sizeof 区别？** 前者是 NUL 前字节数，后者是对象或类型大小。
23. **二进制协议为何不用 strlen？** 可能含零字节或没有终止符。
24. **为何运行库可能自递归？** 优化器将循环重新识别为库调用。
25. **nm -u 能检测所有自调用吗？** 不能，还需反汇编。
26. **U/T 符号含义？** 未定义/代码节全局定义。
27. **O0/O2 参数寄存器有何区别？** ABI 不变，函数内部可能采用不同寄存器或栈分配。
28. **为何独立构建目录？** 避免不同优化版本目标文件混用。
29. **MMD/MP 有何作用？** 生成头文件依赖及辅助规则。
30. **为什么保留汇编 BSS 清零？** 避免最早期启动依赖未验证的 C 运行库。
31. **可用 memcpy 直接访问 MMIO 吗？** 通常不应，需设备专用访问宽度、顺序和副作用处理。
32. **为什么 BIN 不一定随 text 缩小？** 固定 LMA 对齐间隔可能抵消代码大小变化。
33. **为什么 GDB 用 tbreak？** 命中一次后自动删除，避免后续重复调用干扰。
34. **boot_result=0x104 表示什么？** Bit2 与 Bit8，右移及结构体复制错误。
35. **为什么尚不能直接 printf？** 未提供格式化函数及字符输出后端。
