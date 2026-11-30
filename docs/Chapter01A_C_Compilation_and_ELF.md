# Chapter 01-A：C 语言完整编译流程与 ELF 文件入门

> 工业边缘数据采集与异常监测网关 · ARM64 基础补充章节
>
> 实验环境：Ubuntu 24.04.4 LTS（x86_64）、ARM64 GCC 13.3.0、QEMU 8.2.2、GDB 15.1。

## 0. 学习目标

- 理解从 `.c` 到 ELF 可执行文件再到 CPU 执行的完整流程。
- 掌握头文件展开、宏替换、条件编译和独立编译。
- 理解汇编、机器指令、符号表、重定位、静态和动态链接。
- 区分 ELF Section 与 Segment，理解 `_start` 和 `main()` 的关系。
- 为后续 U-Boot、Linux 内核构建、链接脚本和驱动开发打基础。

## 1. 完整构建与执行流程

```mermaid
flowchart TD
    A[main.c 源文件] --> P[预处理器]
    H[头文件 .h] --> P
    M[宏定义与条件编译] --> P
    P -->|gcc -E| I[main.i 预处理后的源码]
    I --> C[编译器：语法分析、IR、优化、代码生成]
    C -->|gcc -S| S[main.s ARM64 汇编]
    S --> AS[汇编器：机器指令编码]
    AS -->|gcc -c| O[main.o 可重定位目标文件]
    O --> L[链接器：符号解析、布局、重定位]
    B[add.o 等其他目标文件] --> L
    R[启动目标文件与库文件] --> L
    L --> E[ARM64 ELF 可执行文件]
    E --> LD[Linux ELF 加载器]
    LD --> D{需要动态链接?}
    D -->|是| DL[动态链接器加载共享库]
    D -->|否| ST[_start]
    DL --> ST
    ST --> CRT[C 运行时初始化]
    CRT --> MAIN[main 函数]
    MAIN --> X[exit 与资源回收]
```

纯文本版（无需 Mermaid 插件）：

```text
main.c + 头文件 + 宏
          │  预处理 -E
          ▼
        main.i
          │  编译 -S
          ▼
        main.s
          │  汇编 -c
          ▼
        main.o ──┐
        add.o  ──┼── 链接器（符号解析、地址布局、重定位）
       crt*.o  ──┤                 │
       库文件  ──┘                 ▼
                            ELF 可执行文件
                                   │  加载、必要时动态链接
                                   ▼
                         _start → C 运行时 → main
                                   │
                                   ▼
                           CPU 取指、译码、执行
```

注意：CPU 在执行启动代码时就已经开始取指，并不是等到 `main()` 才开始执行。上图的加载流程针对普通 Linux 用户程序；裸机、U-Boot 和 QEMU 用户态模拟的加载方式有所不同。

| 阶段 | 输入 | 输出 | 关键工具 |
|---|---|---|---|
| 预处理 | `.c`、`.h` | `.i` | GCC 预处理器 |
| 编译 | `.i` | `.s` | cc1 |
| 汇编 | `.s` | `.o` | as |
| 链接 | `.o`、库、启动文件 | ELF | ld（通常由 GCC 驱动调用） |
| 加载 | ELF、必要的共享库 | 进程地址空间 | Linux 内核、动态链接器 |

GCC 不只是狭义的编译器，也是协调上述构建工具的驱动程序。通常不会真的把所有中间文件保留到磁盘，实验中我们主动生成它们。

## 2. 实验工程：三个文件贯穿整个流程

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/01_arm64/compile_process
cd labs/01_arm64/compile_process
```

```text
compile_process/
├── add.h    # 接口声明与宏
├── add.c    # 函数定义
└── main.c   # 调用函数
```

**add.h**

```c
#ifndef ADD_H
#define ADD_H

#define DEFAULT_VALUE 10
int add(int a, int b);

#endif
```

**add.c**

```c
#include "add.h"

int add(int a, int b)
{
    return a + b;
}
```

**main.c**

```c
#include <stdio.h>
#include "add.h"

int main(void)
{
    int a = DEFAULT_VALUE;
    int b = 20;
    int result = add(a, b);
    printf("result = %d\n", result);
    return 0;
}
```

声明告诉编译器函数名称、参数及返回类型；定义提供实现。`main.c` 和 `add.c` 分别形成各自的翻译单元（Translation Unit），并非包含同一个头文件就合并成一个源文件。

## 3. 第一阶段：预处理（Preprocessing）

### 3.1 头文件展开

`#include "add.h"` 可以理解为将头文件内容插入当前源文件，再递归处理其中的预处理指令。它不会自动寻找并展开 `add.c`。

```text
 main.c                 add.h
 #include "add.h" ────→ int add(int a, int b);
 int main(...)          #define DEFAULT_VALUE 10
          │                │
          └───────┬────────┘
                  ▼
              预处理器
                  │
                  ▼
 main.i：函数声明 + 宏展开后的 main 函数
```

预处理后的核心代码如下（省略标准库声明和行号标记）：

```c
int add(int a, int b);

int main(void)
{
    int a = 10;
    int b = 20;
    int result = add(a, b);
    printf("result = %d\n", result);
    return 0;
}
```

`stdio.h` 也会展开，并递归处理它包含的其他头文件，因此 `main.i` 往往远比 `main.c` 长。头文件也可以包含类型定义、内联函数或其他合法内容，不限于声明。

### 3.2 头文件搜索路径

| 形式 | GCC 的典型搜索行为 |
|---|---|
| `#include "add.h"` | 优先搜索包含该指令的文件所在目录，然后搜索配置路径 |
| `#include <stdio.h>` | 搜索配置的包含路径，包括 `-I` 指定路径和系统路径 |

假设头文件存放在 `include/`，源文件在 `src/`：

```bash
aarch64-linux-gnu-gcc -Iinclude src/main.c src/add.c -o main
```

`-I` 指定头文件搜索路径，而 `-L` 指定链接时库搜索路径，`-l` 指定库名。它们不是同一个概念。

查看交叉编译器默认搜索路径：

```bash
printf '' | aarch64-linux-gnu-gcc -E -v -x c -
```

### 3.3 宏替换

```c
#define DEFAULT_VALUE 10
#define SQUARE(x) ((x) * (x))

int a = DEFAULT_VALUE;
int b = SQUARE(3 + 2);
```

展开后：

```c
int a = 10;
int b = ((3 + 2) * (3 + 2));
```

宏是预处理记号替换，而不是有类型和存储期的普通变量。函数式宏也不是函数调用。不要使用 `SQUARE(i++)` 之类的表达式：参数会被展开两次，可能产生未定义行为。

嵌入式寄存器位操作常使用宏：

```c
#define UART_ENABLE (1U << 0)
#define UART_TX_EN  (1U << 8)
#define UART_RX_EN  (1U << 9)
```

这些是示意位掩码，并非用于操作当前平台的完整驱动代码。

### 3.4 条件编译

```c
#ifdef __aarch64__
    printf("ARM64\n");
#else
    printf("Other Architecture\n");
#endif
```

交叉编译器预定义 `__aarch64__`，预处理器只保留对应分支。也可通过 `-DDEBUG` 定义宏：

```c
#ifdef DEBUG
    printf("Debug information\n");
#endif
```

```bash
aarch64-linux-gnu-gcc -DDEBUG main.c add.c -static -o main_debug
```

以上命令用于演示宏定义；需要把 DEBUG 代码加入源文件才能看到对应输出。Linux 内核的 Kconfig、生成的配置宏和 Kbuild 文件选择机制共同决定哪些功能参与构建，并非只依靠 `#ifdef`。

### 3.5 Include Guard：防止头文件重复展开

```text
             main.c
             /    \
       sensor.h  network.h
             \    /
             common.h
```

若两个头文件都包含 `common.h`，就可能重复定义结构体等类型。

```c
#ifndef COMMON_H
#define COMMON_H
struct Sensor {
    int id;
};
#endif
```

第一次包含时 `COMMON_H` 未定义，进入条件块并定义宏；第二次包含时条件不成立，跳过内容。保护范围是**同一个翻译单元**，不是整个工程。它不能解决多个 `.c` 文件各自定义同一个全局符号导致的链接冲突。GCC 等编译器也支持 `#pragma once`。

### 3.6 其他预处理操作

| 指令或操作 | 功能 |
|---|---|
| `#undef` | 取消宏定义 |
| `#if` / `#elif` / `#else` | 根据预处理常量表达式选择代码 |
| `#error` | 主动触发预处理错误 |
| 注释处理 | 通常以空白替换注释，避免记号意外拼接 |

### 3.7 动手观察

```bash
aarch64-linux-gnu-gcc -E main.c -o main.i
aarch64-linux-gnu-gcc -E add.c -o add.i
wc -l main.c main.i
tail -n 30 main.i
# 查看递归包含关系（输出到标准错误）
aarch64-linux-gnu-gcc -E -H main.c -o /dev/null
# 查看预定义宏
printf '' | aarch64-linux-gnu-gcc -dM -E -x c - | grep aarch64
```

## 4. 第二阶段：编译（Compilation）

```text
预处理后的 C 代码
    ↓
词法分析：Token
    ↓
语法分析：AST
    ↓
语义分析：类型、声明、作用域检查
    ↓
中间表示 IR：例如 GCC GIMPLE / RTL（不同阶段）
    ↓
优化、指令选择、寄存器分配
    ↓
ARM64 汇编代码
```

这是逻辑上的简化流程；真实编译器的多个分析、转换和优化阶段会交错进行。

### 4.1 词法、语法与语义分析

`int result = a + b;` 可识别为关键字 `int`、标识符 `result`、运算符 `=`、标识符 `a`、运算符 `+`、标识符 `b`、分隔符 `;`。

表达式 `result = a + b * c;` 的简化 AST：

```text
          =
        /   \
   result    +
            / \
           a   *
              / \
             b   c
```

乘法节点位于加法内部，表示先得到乘积再相加。语义分析检查类型及函数声明，例如 `add(10,20,30)` 与两个参数的函数原型不匹配，会产生诊断。

### 4.2 编译优化示例

```c
int calculate(void)
{
    int a = 10;
    int b = 20;
    return a + b;
}
```

`-O0` 下可能生成：

```asm
sub sp, sp, #16
mov w0, #10
str w0, [sp, #12]
mov w0, #20
str w0, [sp, #8]
ldr w1, [sp, #12]
ldr w0, [sp, #8]
add w0, w1, w0
add sp, sp, #16
ret
```

`-O2` 下可能简化为：

```asm
mov w0, #30
ret
```

这是常量传播与常量折叠的例子。`SP` 是栈指针，`STR` 写内存，`LDR` 读内存。W0、W1 是 32 位寄存器访问形式。后续 ARM64 小节将详细介绍。

| 参数 | 主要用途 |
|---|---|
| `-O0` | 基本不优化，方便初学者分析 |
| `-Og` | 兼顾调试体验和优化 |
| `-O1` | 基础优化 |
| `-O2` | 常用性能优化 |
| `-O3` | 更激进的优化，可能增大代码 |
| `-Os` | 优先减少代码体积 |
| `-g` | 生成调试信息，可与优化参数同时使用 |

### 4.3 实验

```bash
aarch64-linux-gnu-gcc -O0 -g -S main.i -o main.s
aarch64-linux-gnu-gcc -O0 -g -S add.i -o add.s
aarch64-linux-gnu-gcc -O2 -S add.c -o add_O2.s
cat add.s
cat add_O2.s
```

`-O2` 的 `add()` 典型结果为 `add w0,w0,w1` 和 `ret`。真实输出以本机编译器为准。

## 5. 第三阶段：汇编（Assembly）

汇编器将汇编文本编码成机器指令，并生成带符号和重定位信息的 ELF 可重定位目标文件。

| A64 汇编 | 32 位机器指令 |
|---|---|
| `add w0, w0, w1` | `0x0B010000` |
| `ret` | `0xD65F03C0` |

A64 指令固定为 32 位。在小端内存中，第一条指令的字节顺序为 `00 00 01 0b`。CPU 依据指令编码字段确定操作类型、源寄存器和目的寄存器。

```text
ADD (shifted register) 示例：0x0B010000
bit 31 30 29 28..24 23..22 21 20..16 15..10 9..5 4..0
     0  0  0  01011    00    0  00001  000000 00000 00000
    sf op  S  固定编码 shift  固定 Rm      imm6    Rn    Rd
                                    W1             W0    W0
```

不要求记忆编码，理解机器指令不是汇编字符串即可。

### 5.1 生成并查看目标文件

```bash
aarch64-linux-gnu-gcc -c main.s -o main.o
aarch64-linux-gnu-gcc -c add.s -o add.o
file main.o add.o
aarch64-linux-gnu-objdump -d add.o
aarch64-linux-gnu-readelf -S main.o
```

`file` 应显示 ARM aarch64、ELF relocatable。`.o` 尚不是完整可执行程序。

### 5.2 ELF 目标文件中的 Section

```text
ELF Header        文件类型、架构等
.text             机器指令
.rodata           只读数据
.data             已初始化的可写静态数据
.bss              零初始化静态数据需要的空间
.symtab/.strtab   符号表和符号名称
.rela.text        代码相关重定位项（若需要）
Section Headers   描述各个节
```

以上是逻辑示意，非固定文件偏移布局。

```c
int global_value = 100;        // 通常 .data
int counter;                   // 通常 .bss
const char *message = "Hello"; // 字符串通常 .rodata；指针本身在可写数据相关节
int add(int a, int b)           // 通常 .text
{
    return a + b;
}
```

`.bss` 通常为 `SHT_NOBITS` 类型：记录空间大小，但不在文件中存储对应的大量零字节。Linux 加载器或裸机启动代码负责零初始化。实际节名还取决于编译器参数和链接规则。

## 6. 第四阶段：链接（Linking）

### 6.1 符号解析

`main.c` 知道 `add()` 的类型，却不一定知道它的最终地址。编译器和汇编器为外部调用留下符号引用及必要的重定位信息。

```bash
aarch64-linux-gnu-nm main.o
aarch64-linux-gnu-nm add.o
```

典型结果：

```text
main.o                     add.o
 U add ───────────────────→ T add
 T main
 U printf ────────────────→ C 标准库中的实现
```

| nm 标记 | 含义 |
|---|---|
| U | 当前文件未定义的符号 |
| T | 代码节中的全局符号 |
| D | 已初始化数据节中的全局符号 |
| B | BSS 中的全局符号 |
| R | 只读数据节中的全局符号 |

小写符号类型通常表示局部符号。`U` 在目标文件中是正常现象；最终链接无法满足必须解析的符号才会报错。

### 6.2 节合并与地址分配

```text
 main.o              add.o
 .text               .text
 .data               .data
 .bss                .bss
    \                 /
     └── 链接脚本 ───┘
              │
              ▼
       ELF 输出文件
       .text：代码
       .data：数据
       .bss：零初始化空间
```

链接器根据脚本和对齐要求安排输入节、输出节及地址。以后裸机开发会自行编写链接脚本，例如：

```ld
SECTIONS
{
    . = 0x40000000;
    .text : { *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    .bss : { *(.bss*) *(COMMON) }
}
```

这只是语法示例，不是可直接运行的 QEMU 裸机链接脚本；真实脚本还需要考虑入口、设备树占用、栈、对齐和加载位置。

### 6.3 重定位（Relocation）

假设 `BL` 指令最终地址为 `0x1000`，`add()` 最终地址为 `0x2000`。A64 的 `BL` 使用以当前指令地址为基准、按 4 字节缩放的有符号相对偏移。

```text
链接前：bl add             目标地址尚未确定
                 ↓
链接器确定地址并修正编码
                 ↓
链接后：0x1000: bl 0x2000
```

该示例的偏移为 `0x1000` 字节，编码中的 imm26 为 `0x400`（在可直接跳转的情况下）。

```bash
aarch64-linux-gnu-readelf -r main.o
aarch64-linux-gnu-objdump -dr main.o
```

常见重定位类型包括 `R_AARCH64_CALL26`，可对应 `add` 或 `printf` 等调用。实际链接还可能涉及跳板、PLT/GOT 和动态重定位，本节只掌握基本概念。

### 6.4 实验：故意制造链接错误

```bash
# 故意省略 add.o
aarch64-linux-gnu-gcc main.o -static -o main
```

预期：`undefined reference to 'add'`。

```bash
# 补上定义所在的目标文件
aarch64-linux-gnu-gcc main.o add.o -static -o main
qemu-aarch64 ./main
```

预期输出：`result = 30`。

### 6.5 静态链接与动态链接

```text
静态链接                           动态链接
main.o + add.o + libc.a            main.o + add.o + 共享库链接信息
           ↓                                    ↓
ELF（含所需库代码）                ELF（保留共享库依赖）
           ↓                                    ↓ 运行时
直接运行                           动态链接器加载 libc.so 等
```

| 对比 | 静态链接 | 动态链接 |
|---|---|---|
| 库形式 | `.a` | `.so` |
| 可执行文件体积 | 通常较大 | 通常较小 |
| 运行时共享库依赖 | 通常无需动态库 | 需要匹配的共享库和解释器 |
| 库代码共享 | 跨不同程序较不方便 | 可共享只读代码页 |
| 库更新 | 通常重新链接 | ABI 兼容时可单独更新 |

静态链接并不意味着程序不再需要操作系统，也不代表程序不依赖配置、数据文件等运行环境。

```bash
aarch64-linux-gnu-gcc main.c add.c -static -o main_static
aarch64-linux-gnu-gcc main.c add.c -o main_dynamic
ls -lh main_static main_dynamic
aarch64-linux-gnu-readelf -d main_dynamic
aarch64-linux-gnu-readelf -l main_dynamic | grep interpreter
qemu-aarch64 ./main_static
qemu-aarch64 -L /usr/aarch64-linux-gnu ./main_dynamic
```

QEMU 的 `-L` 指定目标 ELF 解释器路径前缀等，不是 GCC 的库搜索参数。如果动态版本无法运行，先检查目标解释器和 ARM64 库是否存在；不要混用宿主 x86_64 的库。

## 7. 第五阶段：Linux 加载与执行

### 7.1 普通 Linux 程序的启动过程

```text
Shell 执行 ./main
    ↓
通常创建子进程（fork/clone 等）
    ↓
execve() 替换进程映像（成功后不返回旧程序）
    ↓
内核解析 ELF Header / Program Header
    ↓
建立虚拟地址空间、映射 PT_LOAD、准备用户栈
    ↓
如有 PT_INTERP：先进入动态链接器，加载共享库并重定位
    ↓
程序入口 _start
    ↓
C 运行时初始化、调用 main()
    ↓
exit() → 内核回收资源
```

这与 xv6 中 `exec()` 解析 ELF、建立页表、加载程序和设置用户入口的思想类似。Linux 支持按需分页，映射程序文件并不意味着立即把全部内容复制到物理内存。

### 7.2 Section 与 Segment

```text
磁盘 ELF 文件                   进程虚拟地址空间（示意）
┌────────────────┐             高地址 ┌────────────────┐
│ ELF Header     │                    │ 用户栈 Stack   │ ↓
│ Program Header │                    │ mmap / 共享库  │
│ .text          │ ── RX 映射 ─────→  │ 代码 / Text    │
│ .rodata        │ ── R  映射 ─────→  │ 只读数据       │
│ .data          │ ── RW 映射 ─────→  │ 可写数据 / BSS │
│ 其他节与节表   │                    │ 堆 Heap        │ ↑
└────────────────┘             低地址 └────────────────┘
```

上图表达映射关系而非真实地址排序。典型布局如下：

```text
高地址  Stack（向低地址增长）
        mmap / shared libraries
        Heap（通常向高地址增长）
        BSS
        Data
        Rodata
低地址  Text
```

实际位置取决于 ELF 布局、ASLR 等因素。Section 主要服务于链接和文件分析；Segment 主要服务于加载，一个 Segment 可以包含多个 Section。Linux 加载器依据 Program Header 中的 `PT_LOAD` 等信息映射，而不是逐一加载 Section。

```bash
aarch64-linux-gnu-readelf -h main  # ELF 头、入口地址
aarch64-linux-gnu-readelf -S main  # Section Header
aarch64-linux-gnu-readelf -l main  # Program Header
```

对于某个可加载段，若 `p_memsz > p_filesz`，超出文件内容的部分在内存中应为零，这也是 BSS 零初始化的关键机制之一。

### 7.3 为什么不是直接执行 main()？

普通 GCC 构建的 Linux C 程序通常由启动目标文件提供 `_start`。它协同 C 运行时处理初始栈中的参数、环境变量及运行时初始化，再调用 `main()`。

```bash
aarch64-linux-gnu-objdump -d --disassemble=_start main
```

动态链接程序可能首先进入动态链接器；`_start` 通常是应用自身的入口。裸机没有 Linux 加载器和默认 C 运行时，需要根据平台自己建立栈、清零 BSS，并按需要准备数据段再调用 C 函数。这将是下一章的内容。

### 7.4 QEMU User 与 QEMU System 的区别

当前实验：

```bash
qemu-aarch64 ./main
```

```text
ARM64 ELF 程序
       ↓
QEMU User：加载目标 ELF、翻译 A64 指令、转换系统调用
       ↓
宿主 Ubuntu x86_64 Linux
       ↓
真实 x86_64 CPU 执行宿主机器指令
```

后续系统实验：

```text
qemu-system-aarch64 -machine virt -cpu cortex-a57 ...
       ↓
虚拟 ARM64 CPU + RAM + UART + GIC + VirtIO 等
       ↓
U-Boot → 客户机 Linux → 用户应用
```

前者没有独立的 ARM64 客户机 Linux 内核；后者模拟完整系统。QEMU 不等于真实 ARM 芯片的性能仿真，因此不要将模拟运行耗时直接作为真实板卡的性能结论。

## 8. GCC 常用命令速查

| 命令选项 | 行为 |
|---|---|
| `-E` | 预处理后停止 |
| `-S` | 生成汇编后停止 |
| `-c` | 生成目标文件后停止 |
| 无上述停止参数 | 通常继续链接 |
| `-o FILE` | 指定输出文件 |
| `-I DIR` | 添加头文件搜索路径 |
| `-DNAME` | 定义预处理宏 |
| `-L DIR` | 添加库搜索路径 |
| `-lfoo` | 链接名为 foo 的库 |
| `-static` | 尝试静态链接 |
| `-save-temps=obj` | 保留中间文件 |
| `-v` | 显示工具执行过程 |
| `-###` | 打印将要执行的命令而不执行 |

```bash
# 一次构建并保留中间文件
aarch64-linux-gnu-gcc -O0 -g -static -save-temps=obj main.c add.c -o main
# 观察工具链调用
aarch64-linux-gnu-gcc -v main.c add.c -static -o main
aarch64-linux-gnu-gcc -### main.c add.c -static -o main
```

## 9. Makefile：把多文件构建自动化

创建 `Makefile`，命令行前使用 Tab（不是空格）。

```makefile
CC = aarch64-linux-gnu-gcc
CFLAGS = -Wall -Wextra -O0 -g -MMD -MP
LDFLAGS = -static
OBJS = main.o add.o
DEPS = $(OBJS:.o=.d)

.PHONY: all run clean
all: main

main: $(OBJS)
	$(CC) $(LDFLAGS) $^ -o $@

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

-include $(DEPS)

run: main
	qemu-aarch64 ./main

clean:
	rm -f main $(OBJS) $(DEPS)
```

```bash
make clean
make
make run
```

`$^` 表示所有普通依赖，`$@` 表示目标，`$<` 表示第一个依赖；`-MMD -MP` 生成头文件依赖，使头文件改变时相关 `.o` 自动重新编译。Makefile 负责调度构建，并不会亲自进行机器指令编码。Linux Kbuild 和 U-Boot 构建系统则是在类似基础上处理更复杂的配置和依赖。

## 10. 与工业网关项目的联系

| 知识 | 后续用途 |
|---|---|
| 头文件与独立编译 | C++ 网关模块、驱动工程组织 |
| 宏、条件编译 | 寄存器位操作、平台配置 |
| ARM64 汇编 | U-Boot start.S、异常入口 |
| ELF、符号表 | 内核、模块和 GDB 调试 |
| 重定位与链接脚本 | 裸机内存布局、U-Boot 重定位 |
| 静态及动态链接 | BusyBox、RootFS、应用部署 |
| 优化参数 | 代码尺寸与运行效率权衡 |
| Makefile | 自动化构建、后续 Kbuild |

例如 Linux 内核构建：

```bash
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
```

Kbuild 会组织大量源文件进行编译、汇编和链接，生成 `vmlinux` 等文件，并进一步形成 ARM64 `Image` 等产物。这里是后续章节的示意，不需要当前执行。内核和 U-Boot 属于独立运行环境，通常不使用普通用户程序的 glibc 启动流程。

## 11. Lab 01-A 验收清单

- [ ] 创建 `main.c`、`add.c`、`add.h`。
- [ ] 生成 `.i` 文件，观察头文件展开、宏替换和行数变化。
- [ ] 生成 `.s` 文件，对比 `-O0` 与 `-O2`。
- [ ] 分别生成 `main.o` 和 `add.o`，用 `file` 检查架构。
- [ ] 用 `nm` 查看 U、T 符号，用 `readelf -r` 查看重定位。
- [ ] 故意不链接 `add.o`，观察链接错误。
- [ ] 正确链接并使用 QEMU 运行，得到 `result = 30`。
- [ ] 比较静态、动态链接的大小和依赖。
- [ ] 查看 ELF Header、Section Header 和 Program Header。
- [ ] 反汇编 `_start` 和 `add`，理解二者的不同角色。
- [ ] 使用 Makefile 自动构建并测试头文件依赖。

## 12. 常见问题与排查

| 现象 | 可能原因与检查方法 |
|---|---|
| `fatal error: add.h: No such file or directory` | 头文件路径错误，检查 `-I` |
| 函数参数不匹配 | 声明与调用不一致，编译阶段检查 |
| `undefined reference to add` | 缺少定义或链接输入，使用 `nm` 检查 |
| `multiple definition` | 多个翻译单元定义同一外部符号 |
| `Exec format error` | 在 x86_64 上直接执行 ARM64 ELF，改用 QEMU User |
| 找不到 `ld-linux-aarch64.so.1` | 动态解释器或目标库路径错误，检查 `readelf -l` 与 QEMU `-L` |
| 汇编与教程不同 | 优化等级、编译器版本、PIE 等设置差异 |
| Makefile missing separator | 检查配方命令前是否为 Tab |

## 13. 参考资料

- [GCC 文档：Overall Options](https://gcc.gnu.org/onlinedocs/gcc/Overall-Options.html)
- [GCC Preprocessor 文档](https://gcc.gnu.org/onlinedocs/cpp/)
- [GNU ld 文档](https://sourceware.org/binutils/docs/ld/)
- [GNU Binutils 文档](https://sourceware.org/binutils/docs/)
- [ELF 手册](https://man7.org/linux/man-pages/man5/elf.5.html)
- [execve 手册](https://man7.org/linux/man-pages/man2/execve.2.html)
- [Arm ABI 规范](https://github.com/ARM-software/abi-aa)
- [QEMU User Mode 文档](https://www.qemu.org/docs/master/user/main.html)

## 14. 思考题与面试题

1. C 源代码到可执行程序需要经过哪些阶段？
2. `#include "add.h"` 会自动展开 `add.c` 吗？
3. 双引号和尖括号包含头文件有何区别？
4. 宏与普通变量有何区别？
5. Include Guard 为什么不能解决跨源文件的全局变量重复定义？
6. `.s` 和 `.o` 有什么区别？
7. 为什么 `.o` 通常不能直接运行？
8. `undefined reference` 通常发生在哪个阶段？
9. BSS 为什么不需要在磁盘保存全部零字节？
10. 静态链接和动态链接有何区别？
11. 重定位解决什么问题？
12. 普通 Linux C 程序为什么不是直接从 `main()` 开始执行？
13. ELF Section 和 Segment 有何区别？
14. 为什么裸机开发需要链接脚本？
15. QEMU User 与 QEMU System 的区别是什么？
16. `-I`、GCC 的 `-L` 和 QEMU 的 `-L` 有何区别？
17. 为什么头文件修改后需要重新编译依赖它的 `.c` 文件？

---

## 15. 参考答案（阅读完并完成实验后再看）

1. 预处理、编译、汇编、链接，之后由加载器加载执行。
2. 不会。只处理指定头文件及其递归包含内容；`add.c` 需要单独编译并链接。
3. 双引号形式通常优先搜索包含指令的源文件目录，尖括号形式搜索配置的包含路径。
4. 宏主要进行预处理记号替换，变量具有类型、作用域、存储期等属性。
5. 每个翻译单元独立预处理，保护宏只在当前翻译单元内生效。应在头文件中使用 `extern` 声明，并在一个源文件中定义共享全局变量。
6. `.s` 是汇编文本，`.o` 是包含机器指令、符号及重定位等信息的目标文件。
7. 通常缺少完整地址布局、外部符号解析和可执行文件加载信息。
8. 通常为链接阶段，表示需要的符号没有找到可用定义。
9. ELF 可以记录所需内存大小，加载器或启动代码负责清零。
10. 静态链接把所需库代码纳入可执行文件；动态链接依赖运行时共享库。
11. 根据最终地址或加载位置修正代码、数据中的地址引用。
12. 普通 C 程序需要 `_start` 和 C 运行时准备环境；动态链接程序还可能先进入动态链接器。
13. Section 主要用于链接和分析；Segment 主要用于加载，一个 Segment 可含多个 Section。
14. 需要依据硬件内存布局确定代码、数据和入口等地址，并为启动代码提供必要符号。
15. User 模拟单个目标架构用户程序并依赖宿主内核；System 模拟完整机器，可运行独立客户机内核。
16. `-I` 是头文件路径；GCC `-L` 是库搜索路径；QEMU User `-L` 是目标 ELF 解释器等的路径前缀。
17. 头文件是预处理输入的一部分，变化可能影响函数声明、类型和宏，必须重新生成受影响的目标文件。可借助 `.d` 依赖文件实现自动判断。

---

本节示例命令按现有工具链设计，示例汇编及输出为典型或预期结果，未在你的本机实际执行验证。下一节回到 ARM64 寄存器、基础指令与栈帧分析。
