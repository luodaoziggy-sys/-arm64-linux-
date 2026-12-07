# Chapter 02-H：ARM64 裸机 printf 与基础运行库

> 工程：Embedded-Edge-Gateway / labs/02_baremetal/08_printf  
> 平台：QEMU virt，Cortex-A57，AArch64 EL1，单核，128 MiB RAM  
> 前置：02-F freestanding C、02-G PL011 UART。本文保留本节格式化核心的行为，整合上一节完整工程。自测主程序和错误位表为本次整理重建版本，不能视为此前实验原始记录。

## 1. 学习目标

掌握整数与字符的区别、进制转换、C 可变参数及默认提升、AAPCS64 寄存器/栈传参、格式解析、字段宽度、负数边界、回调解耦、缓冲区截断、编译期日志等级，以及 GDB 验证方法。最终使裸机具备可观察的启动和传感器日志，而不依赖 Linux 或 glibc。

## 2. 软件结构与数据流

```text
kernel_main / sensor processing
           ↓
LOG_INFO / LOG_WARN / LOG_ERROR
           ↓
kprintf → kvprintf → kvformat → out_number / out_string
                          ↓
                     emit(c, ctx)
                    /           \
               uart_emit      buffer_emit
                   ↓              ↓
               uart_putc       char buffer[]
                   ↓
             MMIO write32 → PL011 DR → QEMU terminal
```

格式化层只负责生成字符；UART 负责设备收发。`ksnprintf` 复用相同的解析器，不访问硬件，便于测试。Linux printk 也具有格式化和控制台输出分离的思想，但实际还有环形日志缓冲、并发等机制。

## 3. 数值与字符编码

小端 ARM64 下，`int value=253` 的四个字节为 `FD 00 00 00`，而 `char s[]="253"` 为 `32 35 33 00`。直接将整数低八位写入 UART 只发送 FD，不会自动转换为三位十进制。

| 字符 | ASCII 十六进制 |
|---|---|
| 0 | 30 |
| 1 | 31 |
| 2 | 32 |
| 3 | 33 |
| 9 | 39 |
| A | 41 |
| F | 46 |
| a | 61 |
| f | 66 |

数字 0～9 使用 `'0'+digit`；十六进制使用查表 `"0123456789abcdef"`。

## 4. 整数转换与栈缓冲区

以 253 为例：

| 当前值 | 商（/10） | 余数（%10） | 写入 |
|---:|---:|---:|---|
| 253 | 25 | 3 | buffer[0]='3' |
| 25 | 2 | 5 | buffer[1]='5' |
| 2 | 0 | 2 | buffer[2]='2' |

```c
void print_uint(unsigned int value)
{
    char buffer[10];
    unsigned int i = 0;
    do {
        buffer[i++] = '0' + value % 10;
        value /= 10;
    } while (value != 0);
    while (i > 0) uart_putc(buffer[--i]);
}
```

使用 do-while 保证 0 也输出一个字符。uint32_t 最大值 4294967295，需要 10 位；uint64_t 最大值 18446744073709551615，需要 20 位十进制、16 位十六进制、64 位二进制。直接逐字符输出，不需要 NUL，因此 64 字节足够。

```text
高地址
+----------------------------+
| 保存的 FP/LR（若需要）      |
| 局部变量、对齐空间          |
| buffer[63..3] 未使用        |
| buffer[2] = 0x32 '2'       | ← 先输出
| buffer[1] = 0x35 '5'       |
| buffer[0] = 0x33 '3'       | ← 最后输出
+----------------------------+
低地址 / SP 方向
```

图为概念布局，真实栈帧以反汇编为准。数组内部地址随索引递增，栈整体向低地址增长，两者不矛盾。

## 5. 通用进制转换与 ARM64 指令

253 / 16 = 15 余 13，15 / 16 = 0 余 15，逆序得到 fd；二进制为 11111101。

```c
void print_number(uint64_t value, unsigned int base)
{
    const char *digits = "0123456789abcdef";
    char buffer[64];
    unsigned int i = 0;
    if (base < 2 || base > 16) return;
    do {
        buffer[i++] = digits[value % base];
        value /= base;
    } while (value != 0);
    while (i > 0) uart_putc(buffer[--i]);
}
```

可能的机器指令（教学示例）：

```asm
// x0=253, x1=10
udiv x2, x0, x1      // x2=25
msub x3, x2, x1, x0  // x3=253-25*10=3
```

MSUB 的第四个操作数是被减数。无符号除以 16 可优化为右移 4 位，取余可优化为 AND 0xF。编译器也可能对常数除法使用乘法和移位，不应假定一定生成 UDIV。

## 6. 有符号整数与最小值

32 位 INT_MIN=-2147483648，直接 `-INT_MIN` 超过 INT_MAX，是未定义行为。INT64_MIN 同理。先转换到 uint64_t，再做无符号减法：

```c
uint64_t magnitude = value < 0 ? 0ULL - (uint64_t)value : (uint64_t)value;
```

例如 -253 转换为 uint64_t 后为 2^64-253，再从 0 减去该值，按模 2^64 得到 253。先输出负号再输出绝对值。不能写 `(uint64_t)(-value)`，因为溢出已在转换之前发生。

## 7. 可变参数

```c
#include <stdarg.h>
int sum(int count, ...)
{
    va_list args;
    va_start(args, count);
    int result = 0;
    for (int i = 0; i < count; i++) result += va_arg(args, int);
    va_end(args);
    return result;
}
```

`sum(3,10,20,30)` 返回 60。`va_start` 初始化，`va_arg` 读取并推进，`va_end` 清理，`va_copy` 复制独立遍历状态。stdarg.h 是 freestanding C 可用的标准头文件，不依赖 glibc 的 printf。

格式字符串决定读取的数量和类型；不存在自动类型检测。缺少参数或类型不匹配可能产生未定义行为。不要把外部输入直接作为格式字符串，使用 `kprintf("%s", (const char *)input)`。

## 8. 默认参数提升与 LP64

| 原始类型 | 通过 ... 后 |
|---|---|
| char、unsigned char、short、unsigned short | int（本平台） |
| float | double |
| int、unsigned int | 不变 |
| long、long long | 不变 |
| 指针 | 不自动转换为 void* 或 const char* |

`%c` 必须使用 va_arg(ap,int)。本节不支持浮点数，-mgeneral-regs-only 不允许依赖浮点/SIMD 参数。`long` 与 `long long` 在 LP64 都为 8 字节，但类型不同。`%llu` 对应 unsigned long long，不能仅凭宽度混用。`%p` 调用时显式转换为 void*；本实现 `%s` 读取 const char*，严格遵守本自定义接口时显式传入 const char*（包括 NULL）。

## 9. AAPCS64 参数传递与 va_list

`kprintf("ID=%d Value=%d Status=%x",1,253,13U)`：X0 是格式字符串地址，W1=1，W2=253，W3=13。BL 将返回地址写入 X30。超过八个整数/指针参数时，剩余参数进入调用者栈。

```text
kprintf(format,1,2,3,4,5,6,7,8,9)
X0=format  W1=1 W2=2 W3=3 W4=4 W5=5 W6=6 W7=7

高地址
+-----------------------+
| 参数9 (8字节槽)       | entry SP+8
| 参数8 (8字节槽)       | entry SP+0
+-----------------------+ ← entry SP (16字节对齐)
| 被调用者寄存器保存区  |
| X7 ... X1             |
| va_list / 局部变量    |
| 保存的 FP/LR          |
+-----------------------+ ← 当前 SP（示意）
低地址
```

整数本身 4 字节，栈槽 8 字节，槽的其他字节不应假定为零。典型 AArch64 GNU ABI 的 va_list 结构包含 `__stack`, `__gr_top`, `__vr_top`, `__gr_offs`, `__vr_offs`。只有一个固定通用寄存器参数时，典型 `__gr_offs=-56`，每读取一个 int 增加 8，直到 0，再从 `__stack` 取参数。当前不使用浮点保存区。编译器可以优化保存位置和字段，不应自行硬编码。`va_copy` 后对副本调用 va_end，原始参数状态由调用者清理。

## 10. 格式解析器与支持范围

```mermaid
flowchart TD
 A[读取字符] --> B{结束符?}
 B -->|是| Z[返回计数或错误]
 B -->|否| C{百分号?}
 C -->|否| D[直接输出]
 D --> A
 C -->|是| E[解析百分号或补零 宽度 l ll]
 E --> F{格式有效?}
 F -->|否| Z
 F -->|是| G[读取对应参数并转换]
 G --> A
```

| 格式 | va_arg 类型 | 示例 |
|---|---|---|
| %d %i | int | -253 |
| %u | unsigned int | 253 |
| %x %X | unsigned int | fd / FD |
| %b | unsigned int | 11111101 |
| %c | int | A |
| %s | const char* | Sensor |
| %p | void* | 0x0000000009000000 |
| %% | 不消耗参数 | % |
| %ld %li | long | -25 |
| %lu %lx %lX %lb | unsigned long | 10000 |
| %lld %lli | long long | -9223372036854775808 |
| %llu %llx %llX %llb | unsigned long long | 64 位输出 |

支持数字最小宽度和补零，字符串/字符只支持空格宽度；指针固定 0x 加 16 位十六进制，不接受宽度或长度修饰。宽度最大 1024；不支持浮点、精度、动态宽度、左对齐、%n。遇到错误立即返回 -1，已经输出的内容不会撤回。`%b` 是本教学实现的扩展，不以宿主标准库支持情况为前提。

例如 `kprintf("Temp=%d S=%02X\n",253,13U)`：先输出 Temp=，读取 int 253，输出空格 S=，读取 unsigned int 13，补零为 0D，最后 LF 经 UART 适配器变为 CRLF。

## 11. 字段宽度与符号

`%06d` 与 -253：总长度 4（符号1+数字3），补零2，结果 `-00253`。普通空格填充放在符号之前，补零放在符号和前缀之后。`%4d` 输出 123456 不截断。`%08x` 输出 000000fd。

```text
宽度6： | - | 0 | 0 | 2 | 5 | 3 |
          符号  补零     有效数字
```

宽度解析在乘 10 前检查 `width > (1024U-digit)/10U`，防止溢出和异常长的填充。

## 12. 函数指针、输出状态与返回值

`typedef void (*putchar_fn)(char c, void *ctx);` 声明回调类型。`struct output` 保存 emit、ctx、count、error。`out_char` 统一计数，达到 INT_MAX 后若还需输出则报错。`uart_emit` 将 LF 转为 CRLF，`buffer_emit` 仅保存字符。`kprintf("Value=%d\n",253)` 返回 10 个逻辑字符，实际 UART 发送 11 字节。回调为 void，因此无法报告设备 I/O 错误；阻塞 UART 也可能无限等待。

## 13. ksnprintf 与截断

```c
char buffer[5];
int n = ksnprintf(buffer, sizeof(buffer), "%s", (const char *)"ARM64");
```

```text
索引     0   1   2   3   4
内存    'A' 'R' 'M' '6' NUL
返回值 5（完整逻辑长度，不含 NUL）
```

`n<0` 表示格式错误；否则 `(size_t)n>=size` 表示容量不足（size=0 用于长度查询）。size=0 允许 NULL，不访问缓冲区；size=1 只写 NUL。size>0 时始终终止字符串，包括部分输出后报错。调用者仍须提供真实容量、有效指针和 NUL 结尾输入；不支持重叠输入输出。`ksnprintf` 不分配堆内存。

## 14. 日志宏与编译期过滤

ERROR=0、WARN=1、INFO=2、DEBUG=3，LOG_LEVEL 默认 DEBUG。`__VA_ARGS__` 在预处理阶段替换宏参数；`va_arg` 在运行时读取参数。`do {...} while(0)` 使多语句宏在 if/else 中表现为单语句。禁用的宏不求值参数，所以不要把必要的副作用放入日志参数，例如 `LOG_DEBUG("%d", ++i)`。

当前每条日志分三次 kprintf 输出前缀、正文和换行；单核同步实验可用，但不是原子日志，未来需要锁或队列、时间戳、限流。格式错误也不会由宏向上传递。

## 15. 建立完整工程

```bash
cd ~/Embedded-Edge-Gateway/labs/02_baremetal
cp -r 07_uart_driver 08_printf
cd 08_printf
rm -rf build
```

以下给出 13 个完整文件，可以独立重建，不需要从旧讲义逐段查找。Makefile 沿用 02-G 的 O0/O2 分目录，并新增 lib/printf.c。主程序由本次整理重建，错误位定义以本讲义为准。

```text
08_printf/
├── boot/start.S
├── drivers/uart.c
├── kernel/main.c
├── lib/{memory.c,string.c,printf.c}
├── include/{runtime.h,mmio.h,uart.h,kprintf.h,log.h}
├── linker.ld
└── Makefile
```

## 16. 完整工程代码

### 16.1 `boot/start.S`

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

### 16.2 `linker.ld`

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

### 16.3 `include/runtime.h`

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

### 16.4 `lib/memory.c`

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

### 16.5 `lib/string.c`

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

### 16.6 `include/mmio.h`

```c
#ifndef MMIO_H
#define MMIO_H
#include <stdint.h>
static inline uint32_t mmio_read32(uintptr_t addr)
{
    return *(volatile uint32_t *)addr;
}
static inline void mmio_write32(uintptr_t addr, uint32_t value)
{
    *(volatile uint32_t *)addr = value;
}
#endif
```

### 16.7 `include/uart.h`

```c
#ifndef UART_H
#define UART_H
void uart_init(void);
void uart_putc(char c);
char uart_getc(void);
int uart_try_getc(void);
void uart_puts(const char *str);
void uart_flush(void);
#endif
```

### 16.8 `drivers/uart.c`

```c
#include <stdint.h>
#include "mmio.h"
#include "uart.h"

#define UART_BASE       0x09000000UL
#define UART_DR         (UART_BASE + 0x00)
#define UART_ECR        (UART_BASE + 0x04)
#define UART_FR         (UART_BASE + 0x18)
#define UART_IBRD       (UART_BASE + 0x24)
#define UART_FBRD       (UART_BASE + 0x28)
#define UART_LCRH       (UART_BASE + 0x2C)
#define UART_CR         (UART_BASE + 0x30)
#define UART_IFLS       (UART_BASE + 0x34)
#define UART_IMSC       (UART_BASE + 0x38)
#define UART_RIS        (UART_BASE + 0x3C)
#define UART_MIS        (UART_BASE + 0x40)
#define UART_ICR        (UART_BASE + 0x44)
#define UART_DMACR      (UART_BASE + 0x48)

#define UART_FR_BUSY    (1U << 3)
#define UART_FR_RXFE    (1U << 4)
#define UART_FR_TXFF    (1U << 5)
#define UART_FR_RXFF    (1U << 6)
#define UART_FR_TXFE    (1U << 7)
#define UART_LCRH_FEN       (1U << 4)
#define UART_LCRH_WLEN_8    (3U << 5)
#define UART_CR_UARTEN      (1U << 0)
#define UART_CR_TXE         (1U << 8)
#define UART_CR_RXE         (1U << 9)
#define UART_DR_DATA_MASK   0xFFU
#define UART_DR_ERROR_MASK  (0xFU << 8)

void uart_init(void)
{
    // 冷启动教学场景；不是通用运行时重配置流程。
    while (mmio_read32(UART_FR) & UART_FR_BUSY) {}
    mmio_write32(UART_CR, 0);
    mmio_write32(UART_LCRH, 0);
    mmio_write32(UART_IMSC, 0);
    mmio_write32(UART_DMACR, 0);
    mmio_write32(UART_ECR, 0);
    mmio_write32(UART_ICR, 0x7FFU);
    // 24 MHz / 115200 baud
    mmio_write32(UART_IBRD, 13);
    mmio_write32(UART_FBRD, 1);
    mmio_write32(UART_LCRH, UART_LCRH_WLEN_8 | UART_LCRH_FEN);
    mmio_write32(UART_CR, UART_CR_UARTEN | UART_CR_TXE | UART_CR_RXE);
}

void uart_putc(char c)
{
    while (mmio_read32(UART_FR) & UART_FR_TXFF) {}
    mmio_write32(UART_DR, (uint8_t)c);
}

char uart_getc(void)
{
    for (;;) {
        while (mmio_read32(UART_FR) & UART_FR_RXFE) {}
        uint32_t data = mmio_read32(UART_DR);
        if (data & UART_DR_ERROR_MASK) {
            mmio_write32(UART_ECR, 0);
            continue;
        }
        return (char)(data & UART_DR_DATA_MASK);
    }
}

int uart_try_getc(void)
{
    if (mmio_read32(UART_FR) & UART_FR_RXFE)
        return -1;
    uint32_t data = mmio_read32(UART_DR);
    if (data & UART_DR_ERROR_MASK) {
        mmio_write32(UART_ECR, 0);
        return -2;
    }
    return (int)(data & UART_DR_DATA_MASK);
}

void uart_puts(const char *str)
{
    while (*str != '\0') {
        if (*str == '\n')
            uart_putc('\r');
        uart_putc(*str++);
    }
}

void uart_flush(void)
{
    while (mmio_read32(UART_FR) & UART_FR_BUSY) {}
}
```

### 16.9 `include/kprintf.h`

```c
#ifndef KPRINTF_H
#define KPRINTF_H
#include <stdarg.h>
#include <stddef.h>
typedef void (*putchar_fn)(char c, void *ctx);
int kvformat(putchar_fn emit, void *ctx, const char *fmt, va_list args);
int kvprintf(const char *fmt, va_list args);
int kprintf(const char *fmt, ...);
int ksnprintf(char *buffer, size_t size, const char *fmt, ...);
#endif
```

### 16.10 `lib/printf.c`

```c
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <limits.h>
#include "kprintf.h"
#include "uart.h"

struct output {
    putchar_fn emit;
    void *ctx;
    int count;
    int error;
};

static void out_char(struct output *out, char c)
{
    if (out->error) return;
    if (out->count == INT_MAX) {
        out->error = 1;
        return;
    }
    out->emit(c, out->ctx);
    out->count++;
}

static void out_repeat(struct output *out, char c, unsigned int count)
{
    while (count > 0 && !out->error) {
        out_char(out, c);
        count--;
    }
}

static void out_string(struct output *out, const char *str, unsigned int width)
{
    if (str == NULL) str = "(null)";
    size_t len = 0;
    while (str[len] != '\0') len++;
    if (width > len) out_repeat(out, ' ', width - (unsigned int)len);
    while (*str != '\0' && !out->error) out_char(out, *str++);
}

static void out_number(struct output *out, uint64_t value,
                       unsigned int base, unsigned int width,
                       int zero_pad, int negative, int uppercase,
                       int pointer_prefix)
{
    const char *digits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
    char buffer[64];
    unsigned int len = 0;
    /* Internal callers only use base 2, 10, 16. */
    do {
        buffer[len++] = digits[value % base];
        value /= base;
    } while (value != 0);
    unsigned int total = len + (negative ? 1U : 0U) + (pointer_prefix ? 2U : 0U);
    unsigned int padding = width > total ? width - total : 0;
    if (!zero_pad) out_repeat(out, ' ', padding);
    if (negative) out_char(out, '-');
    if (pointer_prefix) {
        out_char(out, '0');
        out_char(out, 'x');
    }
    if (zero_pad) out_repeat(out, '0', padding);
    while (len > 0 && !out->error) out_char(out, buffer[--len]);
}

static void out_signed(struct output *out, int64_t value,
                       unsigned int width, int zero_pad)
{
    int negative = value < 0;
    uint64_t magnitude = negative ? 0ULL - (uint64_t)value : (uint64_t)value;
    out_number(out, magnitude, 10, width, zero_pad, negative, 0, 0);
}

enum length_modifier { LEN_DEFAULT, LEN_LONG, LEN_LONG_LONG };

int kvformat(putchar_fn emit, void *ctx, const char *fmt, va_list args)
{
    if (emit == NULL || fmt == NULL) return -1;
    struct output out = { .emit = emit, .ctx = ctx, .count = 0, .error = 0 };
    va_list ap;
    va_copy(ap, args);
    while (*fmt != '\0' && !out.error) {
        if (*fmt != '%') {
            out_char(&out, *fmt++);
            continue;
        }
        fmt++;
        if (*fmt == '%') {
            out_char(&out, '%');
            fmt++;
            continue;
        }
        int zero_pad = 0;
        if (*fmt == '0') { zero_pad = 1; fmt++; }
        unsigned int width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            unsigned int digit = (unsigned int)(*fmt - '0');
            if (width > (1024U - digit) / 10U) {
                out.error = 1;
                break;
            }
            width = width * 10U + digit;
            fmt++;
        }
        if (out.error) break;
        enum length_modifier length = LEN_DEFAULT;
        if (*fmt == 'l') {
            fmt++;
            length = LEN_LONG;
            if (*fmt == 'l') { fmt++; length = LEN_LONG_LONG; }
        }
        if (*fmt == '\0') { out.error = 1; break; }
        char spec = *fmt++;
        switch (spec) {
        case 'd': case 'i': {
            int64_t value;
            if (length == LEN_LONG_LONG) value = va_arg(ap, long long);
            else if (length == LEN_LONG) value = va_arg(ap, long);
            else value = va_arg(ap, int);
            out_signed(&out, value, width, zero_pad);
            break;
        }
        case 'u': case 'x': case 'X': case 'b': {
            uint64_t value;
            if (length == LEN_LONG_LONG) value = va_arg(ap, unsigned long long);
            else if (length == LEN_LONG) value = va_arg(ap, unsigned long);
            else value = va_arg(ap, unsigned int);
            unsigned int base = spec == 'b' ? 2 : (spec == 'u' ? 10 : 16);
            out_number(&out, value, base, width, zero_pad, 0, spec == 'X', 0);
            break;
        }
        case 'c': {
            if (length != LEN_DEFAULT || zero_pad) { out.error = 1; break; }
            int value = va_arg(ap, int);
            if (width > 1) out_repeat(&out, ' ', width - 1);
            out_char(&out, (unsigned char)value);
            break;
        }
        case 's': {
            if (length != LEN_DEFAULT || zero_pad) { out.error = 1; break; }
            const char *str = va_arg(ap, const char *);
            out_string(&out, str, width);
            break;
        }
        case 'p': {
            if (length != LEN_DEFAULT || zero_pad || width != 0) {
                out.error = 1; break;
            }
            void *ptr = va_arg(ap, void *);
            out_number(&out, (uintptr_t)ptr, 16, 2 + sizeof(uintptr_t) * 2,
                       1, 0, 0, 1);
            break;
        }
        default:
            out.error = 1;
            break;
        }
    }
    va_end(ap);
    return out.error ? -1 : out.count;
}

static void uart_emit(char c, void *ctx)
{
    (void)ctx;
    if (c == '\n') uart_putc('\r');
    uart_putc(c);
}

int kvprintf(const char *fmt, va_list args)
{
    return kvformat(uart_emit, NULL, fmt, args);
}

int kprintf(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int result = kvprintf(fmt, args);
    va_end(args);
    return result;
}

struct buffer_context { char *buffer; size_t size; size_t used; };

static void buffer_emit(char c, void *ctx)
{
    struct buffer_context *b = ctx;
    if (b->size > 0 && b->used < b->size - 1)
        b->buffer[b->used++] = c;
}

int ksnprintf(char *buffer, size_t size, const char *fmt, ...)
{
    if (buffer == NULL && size != 0) return -1;
    struct buffer_context ctx = { .buffer = buffer, .size = size, .used = 0 };
    va_list args;
    va_start(args, fmt);
    int result = kvformat(buffer_emit, &ctx, fmt, args);
    va_end(args);
    if (size > 0) buffer[ctx.used] = '\0';
    return result;
}
```

### 16.11 `include/log.h`

```c
#ifndef LOG_H
#define LOG_H
#include "kprintf.h"
#define LOG_LEVEL_ERROR 0
#define LOG_LEVEL_WARN 1
#define LOG_LEVEL_INFO 2
#define LOG_LEVEL_DEBUG 3
#ifndef LOG_LEVEL
#define LOG_LEVEL LOG_LEVEL_DEBUG
#endif
#if LOG_LEVEL >= LOG_LEVEL_ERROR
#define LOG_ERROR(...) do { \
    kprintf("[ERROR] "); \
    kprintf(__VA_ARGS__); \
    kprintf("\n"); \
} while (0)
#else
#define LOG_ERROR(...) ((void)0)
#endif
#if LOG_LEVEL >= LOG_LEVEL_WARN
#define LOG_WARN(...) do { \
    kprintf("[WARN] "); \
    kprintf(__VA_ARGS__); \
    kprintf("\n"); \
} while (0)
#else
#define LOG_WARN(...) ((void)0)
#endif
#if LOG_LEVEL >= LOG_LEVEL_INFO
#define LOG_INFO(...) do { \
    kprintf("[INFO] "); \
    kprintf(__VA_ARGS__); \
    kprintf("\n"); \
} while (0)
#else
#define LOG_INFO(...) ((void)0)
#endif
#if LOG_LEVEL >= LOG_LEVEL_DEBUG
#define LOG_DEBUG(...) do { \
    kprintf("[DEBUG] "); \
    kprintf(__VA_ARGS__); \
    kprintf("\n"); \
} while (0)
#else
#define LOG_DEBUG(...) ((void)0)
#endif
#endif
```

### 16.12 `kernel/main.c`

```c
#include <stdint.h>
#include <limits.h>
#include "runtime.h"
#include "uart.h"
#include "kprintf.h"
#include "log.h"

volatile uint32_t initialized_value = 100;
volatile uint32_t zero_value;
volatile uint32_t boot_result;
char test_buffer[128];
volatile int test_length;

static int equal(const char *a, const char *b)
{
    size_t n = strlen(b);
    return strlen(a) == n && memcmp(a, b, n) == 0;
}

static int runtime_self_test(void)
{
    unsigned char src[4] = {0x11, 0x22, 0x33, 0x44}, dst[4];
    memset(dst, 0, sizeof(dst));
    memcpy(dst, src, sizeof(src));
    return memcmp(src, dst, sizeof(src)) == 0 && strlen("ARM64") == 5;
}

__attribute__((noinline))
uint32_t printf_self_test(void)
{
    uint32_t errors = 0;
    char b[128];
    int n = ksnprintf(b, sizeof(b), "%d %u %x %X %b %c %s %%",
                      -253, 253U, 253U, 253U, 13U, 'A', (const char *)"Sensor");
    if (!equal(b, "-253 253 fd FD 1101 A Sensor %") || n != (int)strlen(b)) errors |= 1U << 3;
    n = ksnprintf(b, sizeof(b), "%d %lld %llu", INT_MIN, LLONG_MIN, ULLONG_MAX);
    if (!equal(b, "-2147483648 -9223372036854775808 18446744073709551615")) errors |= 1U << 4;
    n = ksnprintf(b, sizeof(b), "%06d %08x %8s %4d", -253, 253U, (const char *)"ARM", 123456);
    if (!equal(b, "-00253 000000fd      ARM 123456")) errors |= 1U << 5;
    char small[6] = {'?', '?', '?', '?', '?', 'Z'};
    n = ksnprintf(small, 5, "%s", (const char *)"ARM64");
    if (n != 5 || !equal(small, "ARM6") || small[5] != 'Z' ||
        ksnprintf(NULL, 0, "%d", 253) != 3) errors |= 1U << 6;
    if (ksnprintf(b, sizeof(b), "abc%") != -1 || !equal(b, "abc") ||
        ksnprintf(b, sizeof(b), "%f") != -1 ||
        ksnprintf(b, sizeof(b), "%1025d", 1) != -1) errors |= 1U << 7;
    n = ksnprintf(b, sizeof(b), "%p %ld %lu %llx", (void *)(uintptr_t)0x09000000,
                  -25L, 10000UL, 0x123456789abcdef0ULL);
    if (!equal(b, "0x0000000009000000 -25 10000 123456789abcdef0")) errors |= 1U << 8;
    n = ksnprintf(b, sizeof(b), "%d %d %d %d %d %d %d %d %d", 1,2,3,4,5,6,7,8,9);
    if (n != 17 || !equal(b, "1 2 3 4 5 6 7 8 9")) errors |= 1U << 9;
    n = ksnprintf(b, sizeof(b), "%d %b %s", 0, 0U, (const char *)NULL);
    if (!equal(b, "0 0 (null)")) errors |= 1U << 10;
    return errors;
}

uint32_t kernel_main(void)
{
    uart_init();
    kprintf("\n================================\n ARM64 Edge Gateway Boot\n================================\n\n");
    LOG_INFO("CPU initialized");
    LOG_INFO("Stack initialized");
    LOG_INFO("UART initialized");
    uint32_t errors = 0;
    if (initialized_value != 100) errors |= 1U << 0;
    if (zero_value != 0) errors |= 1U << 1;
    if (!runtime_self_test()) errors |= 1U << 2;
    errors |= printf_self_test();
    boot_result = errors;
    test_length = ksnprintf(test_buffer, sizeof(test_buffer), "Temp=%d S=%02X", 253, 13U);
    if (errors) {
        LOG_ERROR("Self-test failed: 0x%08x", (unsigned int)errors);
        return errors;
    }
    LOG_INFO("Self-test passed");
    kprintf("UART Base: %p\n", (void *)(uintptr_t)0x09000000);
    kprintf("Temperature: %d\n", 253);
    kprintf("Temperature Offset: %d\n", -25);
    kprintf("Sensor Status: 0x%02X\n", 13U);
    kprintf("Sensor Bitmap: %08b\n", 0x48U);
    kprintf("Sample Count: %lu\n", 10000UL);
    LOG_DEBUG("ABI: %d %d %d %d %d %d %d %d %d", 1,2,3,4,5,6,7,8,9);
    if (385 > 350) LOG_WARN("Temperature exceeds threshold: %d > %d", 385, 350);
    LOG_INFO("System ready");
    uart_flush();
    return 0;
}
```

### 16.13 `Makefile`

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
C_SRCS := kernel/main.c lib/memory.c lib/string.c drivers/uart.c lib/printf.c
ASM_SRCS := boot/start.S
OBJS := $(addprefix $(BUILD)/,$(C_SRCS:.c=.o) $(ASM_SRCS:.S=.o))
DEPS := $(OBJS:.o=.d)
LDFLAGS := -T linker.ld -Map=$(TARGET).map
QEMU_FLAGS := -machine virt,gic-version=2,secure=off,virtualization=off \
    -cpu cortex-a57 -smp 1 -m 128M -display none -serial stdio -monitor none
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

## 17. 编译运行与预期结果

```bash
make clean
make -j$(nproc)
make undefined
make elf
make run
```

默认 O0，ELF 在 build/O0/boot.elf，入口 0x40080000。`make undefined` 正常应无未定义符号。QEMU 使用 generic loader 装载 ELF 并设置 CPU0 PC。串口输出预期如下（不是实际 QEMU 日志）：

```text
================================
 ARM64 Edge Gateway Boot
================================

[INFO] CPU initialized
[INFO] Stack initialized
[INFO] UART initialized
[INFO] Self-test passed
UART Base: 0x0000000009000000
Temperature: 253
Temperature Offset: -25
Sensor Status: 0x0D
Sensor Bitmap: 01001000
Sample Count: 10000
[DEBUG] ABI: 1 2 3 4 5 6 7 8 9
[WARN] Temperature exceeds threshold: 385 > 350
[INFO] System ready
```

成功时 kernel_main 返回 0，start.S 进入 boot_success 自旋，不再执行上一节的回显循环。`uart_flush()` 等待发送结束。退出 QEMU 可在终端 Ctrl+C（当前 monitor none，serial stdio）。

## 18. 自测与错误位表

| bit | mask | 检查项 |
|---:|---|---|
| 0 | 0x001 | DATA 初值 |
| 1 | 0x002 | BSS 清零 |
| 2 | 0x004 | memcpy/memset/memcmp/strlen |
| 3 | 0x008 | 基础格式符与计数 |
| 4 | 0x010 | INT_MIN、LLONG_MIN、ULLONG_MAX |
| 5 | 0x020 | 宽度、补零、非截断 |
| 6 | 0x040 | 截断、哨兵、size=0 |
| 7 | 0x080 | 不完整/非法格式及宽度上限 |
| 8 | 0x100 | 指针、long/long long |
| 9 | 0x200 | 跨寄存器与栈参数 |
| 10 | 0x400 | 零、NULL 字符串 |

例如 bit3 和 bit6 同时失败，结果为 0x48。错误位通过 `errors |= 1U << bit` 累积。`boot_result` 仅在主程序完成自测赋值后有意义。`test_buffer` 应为 `Temp=253 S=0D`，`test_length=13`。错误路径返回非零，汇编进入 boot_error；注意断在 boot_error 第一条指令时 X22 尚未清零，需 si 一次。

## 19. GDB 实验一：函数入口与寄存器

终端1：

```bash
make debug
```

终端2：

```bash
gdb-multiarch build/O0/boot.elf
```

```gdb
set architecture aarch64
target remote localhost:1234
break *boot_error
break *kprintf
continue
x/s $x0
info registers x0 x1 x2 x3 x4 x5 x6 x7 sp x29 x30
disassemble /r kprintf
```

`break *kprintf` 停在机器指令入口，尚未执行函数序言。第一次为启动横幅，只有 X0 有定义的参数意义；其他寄存器可能是旧值。用 `continue` 逐次查看格式字符串。可在 main.c 中包含 Temperature 的调用行设置源代码断点，再进入函数：

```gdb
# list kernel_main 后查找具体行号，替换 N
break kernel/main.c:N
continue
# 如果仍有 kprintf 断点，继续至目标调用入口
x/s $x0
p/d (int)$x1
p/x $sp & 15
```

预期 Temperature 的 X1 低32位为253，SP低4位为0。负数用 `(int)$x1` 查看，不要直接把整个 X1 当作有符号64位。`x/s` 只能用于有效字符串地址。

## 20. GDB 实验二：寄存器与栈的九个参数

为了观察恰好 1 个固定参数加 9 个整数，在 DEBUG 日志中的正文调用处停止（先删除其他 kprintf 断点或逐次 continue）。`x/s $x0` 应为 `ABI: %d ...`。也可以在该源代码行使用 `disassemble /m kernel_main` 找到对应 BL，断在 BL 后进入函数。

```gdb
info registers x0 x1 x2 x3 x4 x5 x6 x7 sp
set $entry_sp = $sp
x/2gx $entry_sp
x/wd $entry_sp
x/wd $entry_sp+8
p/x $entry_sp & 15
disassemble /r kprintf
```

预期 W1..W7 为1..7，入口 SP+0 的低32位为8，SP+8 为9。`x/2gx` 显示整个8字节槽，未使用高位不保证为零。注意 `ksnprintf` 有三个固定参数，因此它的九整数自测只有 X3..X7 五个整数走寄存器，剩余四个走栈；不要混淆两个函数。

在 O0 下可 `list kprintf`，找到 va_start 后的行设置断点：

```gdb
# break lib/printf.c:N  （N 为 va_start 之后的实际行号）
ptype args
p args
p sizeof(args)
info locals
```

典型 GNU AArch64 va_list 为 32 字节；字段名称和实际可见性依赖编译器及调试信息。进入 kvformat 后在 va_copy 之后观察 ap，再在 va_arg 前后比较。若 GDB 无法显示字段，使用反汇编及内存读取，不强行套用固定偏移。

## 21. GDB 实验三：整数转换与栈数组

```gdb
# 删除之前的频繁断点，保留 boot_error
break out_number if value == 253 && base == 10
continue
info args
info locals
disassemble /r out_number
list out_number
```

此处用源代码函数断点，使参数通常已可访问。找到 `buffer[len++]` 对应行，使用 `next` 观察循环。完成三次取余后：

```gdb
p len
p/x &buffer[0]
x/3bx &buffer[0]
x/3cb &buffer[0]
info registers sp x29 x30
p/x (unsigned long)&buffer[0] - $sp
```

预期 33 35 32，即字符 3、5、2。`x/s buffer` 不适用，因为该数组没有 NUL。使用 `disassemble /r out_number` 找到 UDIV/MSUB 或其他编译器实现，`break *地址`、`si` 并检查实际操作数寄存器。O2 可能内联、重排或消除局部变量。

## 22. GDB 实验四：内存输出、返回值与截断

```gdb
break printf_self_test
continue
list printf_self_test
# 在 small[6] 的 ksnprintf 调用后设置源代码断点
# break kernel/main.c:N
continue
p n
x/6bx small
x/s small
```

预期 n=5，small 字节为 41 52 4d 36 00 5a，哨兵 Z 未被覆盖。`finish` 从当前函数运行至返回；如果当前已经在 printf_self_test 内，可用它取得该函数返回值（0）。

```gdb
tbreak *boot_success
continue
p/x boot_result
p test_length
x/s test_buffer
info registers x20 x22 sp
p/x &__stack_top
```

预期 boot_result=0，X20=0，X22=1，SP 回到栈顶。若先到 boot_error，查看错误位并回溯；不要把未执行的 boot_success 当作成功。

## 23. 负向实验、日志等级与 O2 对照

重新启动 QEMU 后，断在 `bss_init_done`（尚未调用 C），执行 `set variable initialized_value=999`，继续至 `kernel_returned`，预期 W0=1，boot_result bit0=1。恢复初值后重新启动。也可暂时改变自测期望字符串制造 bit3/bit6 错误；不要保留故意损坏的代码。

日志等级实验：在 Makefile CFLAGS 中追加 `-DLOG_LEVEL=LOG_LEVEL_INFO`，执行 `make clean && make run`，预期 DEBUG 行消失，INFO/WARN/ERROR 仍可输出。恢复默认值后再构建。

```bash
make OPT=-O2 -j$(nproc)
make OPT=-O2 undefined
make OPT=-O2 size
aarch64-linux-gnu-objdump -d build/O0/boot.elf > /tmp/printf-O0.dis
aarch64-linux-gnu-objdump -d build/O2/boot.elf > /tmp/printf-O2.dis
make OPT=-O2 run
```

比较栈帧、指令数、内联、常数除法、ELF text 大小。两种优化级别应具有相同逻辑输出，不保证相同指令或调试体验。

## 24. 命令速查与故障排查

| 命令 | 含义 |
|---|---|
| break *symbol | 在机器指令入口停下 |
| break function if expression | 条件源级断点 |
| tbreak *symbol | 一次性断点 |
| info breakpoints / delete N | 查看/删除断点 |
| c / si / ni | 继续/单指令进入/跨过调用 |
| next / step / finish | 源级跨过/进入/运行至返回 |
| info args / info locals | 查看参数/局部变量 |
| x/s addr | NUL 结尾字符串 |
| x/3bx addr | 3 个字节十六进制 |
| x/2gx addr | 2 个8字节十六进制值 |
| x/wd addr | 4 字节有符号十进制 |
| disassemble /r symbol | 机器码及汇编 |
| ptype ap | 类型信息 |
| set $entry_sp=$sp | 保存调试器便利变量 |
| p/x boot_result | 查看错误位 |

常见问题：undefined reference to kprintf → 检查 C_SRCS；输出乱码 → 检查 UART 与 CRLF 是否重复转换；负数错误 → 检查无符号幅值；%c 读取错误 → 检查默认提升；%p 地址错误 → 传 void*；宽度异常 → 检查解析上限；GDB optimized out → 使用 O0；QEMU 卡在 uart_putc → 检查 FR.TXFF、UART 初始化；无 boot_success → 查看 boot_error、EL 和自测错误位。不要对 MMIO 数据寄存器随意执行 GDB 读取，以免消耗 RX FIFO。

## 25. 与后续项目的联系及局限

xv6 的 printf/printk 类接口也使用可变参数与字符输出；Linux 内核 printk 更复杂。网关应用层可以复用接口抽象思想，将传感器日志输出至终端、文件、Socket，但 Linux C++ 应优先使用成熟日志库，而非直接移植裸机 UART。当前无浮点、动态内存、并发、异步缓冲、设备错误传播，也没有完整格式兼容性。用户输入不能作为格式字符串。

## 26. 实验验收清单

- [ ] 复制工程
- [ ] 新增 kprintf.h
- [ ] 新增 printf.c
- [ ] 新增 log.h
- [ ] 更新 main.c
- [ ] 更新 Makefile
- [ ] O0 构建
- [ ] 检查 ELF 入口
- [ ] 检查未定义符号
- [ ] QEMU 启动横幅
- [ ] 基础格式符
- [ ] INT_MIN
- [ ] 64 位边界
- [ ] 字段宽度
- [ ] 二进制状态
- [ ] 指针输出
- [ ] ksnprintf 截断
- [ ] 哨兵未覆盖
- [ ] size=0
- [ ] 非法格式
- [ ] 寄存器传参
- [ ] 栈传参
- [ ] GDB 检查逆序缓冲区
- [ ] boot_result=0
- [ ] 日志等级过滤
- [ ] O2 对照

本节交互清单曾显示 26/26 已勾选；勾选属于学习进度反馈，并不等同于已取得真实 QEMU/GDB 日志。本文件不代替本地验收。

## 27. 实际检查记录与下一节

本次整理使用 Clang `--target=aarch64-none-elf` 与 LLD 在 O0/O2 下编译链接完整工程，readelf 确认 AArch64、入口 0x40080000，nm -u 无未定义符号。另在 x86_64 宿主使用 GCC 和模拟 UART 回调执行自测，两种优化级别均返回 0，CRLF 和逻辑字符计数检查通过。宿主测试不能验证 ARM64 va_list 或真实 UART。当前环境无 GNU AArch64 GCC、QEMU，因此 GNU Makefile 构建及 QEMU/GDB 输出仍待本地实测。

下一节 02-I：QEMU System Mode 与 GDB 调试，系统梳理 CPU 状态、内存、寄存器、断点、异常定位和设备调试。第二章理论与讲义进度 8/10。

## 28. 思考题与面试题

1. 整数253与字符串253有什么区别？
2. 为什么取余后需要逆序？
3. 为什么用 do-while？
4. 64字节缓冲区为什么足够？
5. ARM64如何计算余数？
6. INT_MIN直接取负有什么问题？
7. 如何安全得到负数幅值？
8. 什么是可变参数？
9. va_start的作用？
10. va_arg为什么需要类型？
11. va_copy有什么作用？
12. char通过...后是什么类型？
13. float通过...后是什么类型？
14. printf怎么知道参数数量？
15. ARM64前八个整数参数放在哪里？
16. kprintf九个整数参数如何分配？
17. 为什么需要寄存器保存区？
18. va_list能当作int指针吗？
19. long和long long同为8字节为何区分？
20. %p应该传什么？
21. %%消耗参数吗？
22. 字段宽度会截断数字吗？
23. 负数补零为何在符号后？
24. 为何限制最大宽度？
25. 不支持的格式如何处理？
26. 函数指针解耦的意义？
27. kprintf返回值与UART字节数一定相同吗？
28. ksnprintf如何防止越界？
29. 如何判断截断？
30. size=0允许NULL吗？
31. 为什么日志宏使用do-while(0)？
32. 禁用日志时参数还执行吗？
33. 日志宏线程安全吗？
34. bit3和bit6失败时错误值？
35. 为什么不能用x/s查看数字逆序数组？
36. O2为何可能无法查看局部变量？
37. 宿主自测通过是否代表QEMU通过？
38. 为什么外部输入不能直接当格式字符串？

## 29. 参考答案

1. 整数小端字节 FD 00 00 00；字符串为32 35 33 00。UART 不自动转换。
2. 每次取余先得到最低位，显示必须从最高位开始。
3. 保证输入0时至少生成一个字符。
4. uint64_t 最长二进制64位，逐字符输出无需NUL。
5. UDIV 求商，MSUB 计算原值减商乘除数；常数除法可优化。
6. 有符号溢出，未定义行为。
7. 先转换 uint64_t，再做 0ULL 减法。
8. 函数固定参数之后可接受额外参数，使用 stdarg 遍历。
9. 初始化可变参数遍历状态。
10. ABI 依赖类型决定参数位置、大小和推进方式。
11. 建立独立遍历状态，必须配对 va_end。
12. 当前平台提升为 int。
13. double；本节不支持浮点。
14. 由格式字符串决定，不会自动检测。
15. X0-X7；32位值看对应W寄存器。
16. X0为format，W1-W7为1..7，入口SP及SP+8为8和9。
17. 参数寄存器可被覆盖，保存区支持后续遍历。
18. 不能；其表示依赖 ABI 和编译器。
19. 不同C类型，va_arg必须匹配。
20. void*，本实现固定0x加16位十六进制。
21. 不消耗。
22. 不会，是最小宽度。
23. 符号是前缀，填充属于数字显示区域。
24. 防止异常长输出并避免解析整数溢出。
25. 返回-1并停止，已经输出的内容保留。
26. 格式化核心可复用不同输出后端。
27. 不一定，LF转换CRLF增加物理字节。
28. 最多保存size-1字符，预留NUL。
29. 先检查负返回值，再比较返回值与容量。
30. 允许，不访问缓冲区，只计算长度。
31. 使多语句宏可安全用于if/else。
32. 不会，因此不能依赖日志参数的副作用。
33. 不是；三次输出可能交错，当前单核实验。
34. 0x08 或 0x40 按位或，得到0x48。
35. 数组未以NUL终止，应按长度读取字节。
36. 内联、寄存器分配及消除变量等优化。
37. 不代表；ARM64 ABI、启动和MMIO仍需目标环境验证。
38. 可能触发错误格式或读取不存在的参数，应通过%s输出。

参考资料：AAPCS64（https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst）；QEMU generic loader（https://www.qemu.org/docs/master/system/generic-loader.html）；GNU GCC freestanding 选项（https://gcc.gnu.org/onlinedocs/gcc/C-Dialect-Options.html）。
