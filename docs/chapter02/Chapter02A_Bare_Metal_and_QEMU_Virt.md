# Chapter 02-A：裸机编程原理与 QEMU virt 硬件结构

> ARM64 嵌入式 Linux 工业边缘数据采集与异常监测网关课程讲义
>
> 平台：Ubuntu x86_64 主机，QEMU 8.2.2，Cortex-A57，GICv2，单核，128 MiB RAM。
> 学习状态：用户已勾选本节全部 12 项实验；尚未提供原始终端日志。本文输出均为示例或预期，而非实测记录。

## 1. 学习目标与课程安排

第一章使用 QEMU User Mode 运行 ARM64 Linux 用户程序，已经掌握 C 编译、ELF、AAPCS64、栈帧、GDB、指令、MMIO 概念和混合编程。第二章开始自行建立运行环境。

| 小节 | 内容 | 目标 |
|---|---|---|
| 02-A | 裸机与 QEMU virt | 认识板级硬件、设备树和调试环境 |
| 02-B | 启动流程与内存分布 | 验证程序加载与第一条指令 |
| 02-C | 链接脚本 | 控制 ELF 与地址布局 |
| 02-D | start.S 与 SP | 建立栈 |
| 02-E | .data、.bss | 初始化全局数据 |
| 02-F | 裸机 C 环境 | 进入 kernel_main |
| 02-G | PL011 UART | 实现轮询串口 |
| 02-H | 基础库与 printf | 自主输出调试信息 |
| 02-I | QEMU System 与 GDB | 调试启动全流程 |
| 02-J | 综合实验 | 完成首个裸机系统 |

本节要能解释裸机与用户态区别、物理地址空间、设备树 reg 的编码、QEMU Monitor 与 GDB 的区别，并能独立导出设备树和观察 CPU 初始状态。

## 2. 裸机编程是什么

裸机程序不依赖通用操作系统运行，但仍可能由固件、Boot ROM 或引导程序启动。裸机不等于没有任何软件层，也不等于一定运行在 EL3。

### 2.1 Linux 用户程序

```text
┌─────────────────────────────┐
│ main / sensor_process        │ 用户程序
├─────────────────────────────┤
│ glibc: printf / malloc       │ C 运行库
├─────────────────────────────┤
│ write / read / mmap          │ 系统调用接口
├─────────────────────────────┤
│ Linux: 调度、页表、设备驱动  │ 内核
├─────────────────────────────┤
│ CPU / RAM / UART / 磁盘      │ 硬件
└─────────────────────────────┘
```

例如 printf 将数据格式化到标准输出缓冲区，必要时调用 write；内核根据文件描述符将数据传递给终端、管道或文件。不是每次 printf 都立即触发 write。

### 2.2 裸机程序

```text
┌─────────────────────────────┐
│ kernel_main / 传感器算法     │ 功能代码
├─────────────────────────────┤
│ start.S / UART / 基础库      │ 自主运行环境
├─────────────────────────────┤
│ LDR / STR / MRS / MSR        │ 硬件访问
├─────────────────────────────┤
│ CPU / RAM / UART / GIC       │ 硬件
└─────────────────────────────┘
```

| 项目 | Linux 用户态 | 裸机 |
|---|---|---|
| 入口 | ELF 指定入口，通常为运行库 _start | 自定义入口 |
| 栈 | 加载环境提供 | 通常自行设置 |
| 内存管理 | Linux 虚拟内存 | 自主管理 |
| 外设 | 系统调用及驱动 | MMIO 等硬件接口 |
| 标准库 | 通常已有 | 自行实现或移植 |
| 异常 | 内核管理 | 自行设置或依赖启动固件 |
| 链接脚本 | 工具链默认规则 | 通常自定义 |

注意：编译器仍可能为裸机 C 代码生成 memcpy、memset 等辅助函数调用，后续需要提供相应实现；不能仅凭没有显式调用标准库就断言程序完全独立。

## 3. QEMU User Mode 与 System Mode

### 3.1 User Mode

```bash
aarch64-linux-gnu-gcc -static main.c -o main
qemu-aarch64 ./main
```

```text
ARM64 用户 ELF
     ↓ 指令翻译与系统调用处理
qemu-aarch64（主机进程）
     ↓ 主机系统调用
x86_64 Linux 内核
     ↓
主机硬件
```

ARM64 Linux 的 write 系统调用示例（参数须预先准备）：

```asm
// X0 = fd, X1 = buffer, X2 = length
mov x8, #64
svc #0
```

QEMU User Mode 处理目标用户 ABI，适当利用主机内核。它不提供完整 virt 板级物理地址空间，也不能作为 EL1 裸机实验环境。

### 3.2 System Mode

```mermaid
flowchart TD
 A[Guest 裸机 / U-Boot / Linux] --> B[虚拟 ARM64 CPU]
 B --> C[系统互连与地址译码]
 C --> D[Guest RAM]
 C --> E[PL011 UART]
 C --> F[GIC / RTC / VirtIO]
 B --> G[QEMU System 进程]
 G --> H[主机 Linux 与 x86_64 硬件]
```

System Mode 模拟完整计算机，包括 CPU、物理内存、异常级别、MMU 和设备。Guest Linux 的系统调用由 Guest 内核处理，而不是直接由 QEMU User Mode 转换。裸机程序没有 Linux 系统调用服务。

| 特性 | qemu-aarch64 | qemu-system-aarch64 |
|---|---|---|
| 模拟范围 | 用户程序 | 完整系统 |
| Guest OS | 不需要 | 可选 |
| Guest 物理 RAM | 无板级 RAM | 有 |
| PL011、GIC | 无完整设备模型 | 有 |
| 特权寄存器 | 用户态权限 | Guest EL 决定 |
| 裸机、U-Boot、内核 | 不适合 | 适合 |
| 调试启动 | -g 1234 | -S -gdb tcp:127.0.0.1:1234 |

## 4. 虚拟平台与硬件结构

本章固定配置：`virt,gic-version=2,secure=off,virtualization=off`，`cortex-a57`，`-smp 1`，`-m 128M`。先单核避免共享栈、次级核启动和同步问题。后续再启用多核、EL2 等功能。

```text
┌──────────────────── QEMU virt ────────────────────┐
│ ┌──────── Cortex-A57 ────────┐    ┌─────────────┐ │
│ │ 寄存器 / ALU / 异常处理    │    │ RAM 128 MiB │ │
│ │ MMU / Cache / Generic Timer│    └──────┬──────┘ │
│ └────────────┬───────────────┘           │        │
│ ═════════════╧═══════════════════════════╧═══════ │
│                 系统互连 / 地址译码               │
│       │          │           │           │        │
│    PL011       GICv2       Flash       RTC        │
│    UART       中断控制                 VirtIO/PCIe│
└───────────────────────────────────────────────────┘
```

`-machine virt` 选择虚拟板及其资源布局；`-cpu cortex-a57` 选择 CPU 模型。virt 并非某一实体 SoC 的复制品，QEMU TCG 主要是功能模拟，不宜据此推断实体芯片 Cache 延迟、总线吞吐量等性能。

## 5. 物理地址空间

物理地址用于定位系统资源。虚拟地址通常经过 MMU 转换成物理地址。在当前非安全、无虚拟化、MMU 尚未开启的简化启动环境中，先按物理地址布局理解访问；内存属性和访问权限仍然重要。

### 5.1 RAM 容量与地址计算

```text
128 MiB = 128 × 1024 × 1024 = 134217728 = 0x08000000
base   = 0x40000000
end    = base + size = 0x48000000（不包含）
last   = end - 1     = 0x47FFFFFF
```

| 内存 | 大小十六进制 | 结束边界（不包含） | 最后有效字节 |
|---|---|---|---|
| 128 MiB | 0x08000000 | 0x48000000 | 0x47FFFFFF |
| 256 MiB | 0x10000000 | 0x50000000 | 0x4FFFFFFF |
| 512 MiB | 0x20000000 | 0x60000000 | 0x5FFFFFFF |
| 1 GiB | 0x40000000 | 0x80000000 | 0x7FFFFFFF |

### 5.2 典型地址映射

```text
高地址
0x48000000 ─── RAM 结束边界（不包含）
           ┌──────────────────────────────┐
           │ RAM 128 MiB                  │
0x40000000 └──────────────────────────────┘
           ... 其他区域及空隙 ...
0x0A000000 ─── VirtIO MMIO 区域起点
           ...
0x09010000 ─── RTC
0x09000000 ─── PL011 UART
           ...
0x08010000 ─── GIC CPU Interface (v2)
0x08000000 ─── GIC Distributor
           ...
0x00000000 ─── Flash 地址窗口起点
低地址
```

不按比例绘制，省略空隙；不是所有地址都对应可访问资源。

| 资源 | 典型基地址 | 作用 |
|---|---|---|
| Flash | 0x00000000 | 固件窗口 |
| GICD | 0x08000000 | 中断分发 |
| GICC | 0x08010000 | CPU 中断接口 |
| UART | 0x09000000 | 串口 |
| RTC | 0x09010000 | 实时时钟 |
| VirtIO MMIO | 0x0A000000 | 虚拟设备区域起点 |
| RAM | 0x40000000 | 程序、数据、栈 |

QEMU virt 文档保证 Flash 和 RAM 的起始位置；其他设备位置应以当前配置生成的 DTB 和实际映射为准。

### 5.3 相同指令访问不同资源

```asm
ldr w0, [x1]
```

```text
                CPU: LDR W0,[X1]
                        │
                 地址转换（若启用）
                        │
                  系统互连译码
                 ┌──────┴──────┐
 X1=0x40080000   │             │ X1=0x09000018
                 ▼             ▼
              普通 RAM       UART_FR
              保存的数据     实时设备状态
```

UART_FR 位于 PL011 基地址 + 0x18，bit 5 为 TXFF。读取外设可能存在副作用，不能随意把整个 MMIO 区域当作普通 RAM 扫描。实际驱动还需遵循访问宽度、内存属性、屏障与设备规范。

```c
/* 仅预习：要求设备与映射已经正确初始化 */
#include <stdint.h>
#define UART_BASE 0x09000000UL
#define UART_FR_TXFF (1U << 5)
void uart_putc(char c)
{
    volatile uint32_t *fr = (volatile uint32_t *)(UART_BASE + 0x18);
    volatile uint32_t *dr = (volatile uint32_t *)(UART_BASE + 0x00);
    while (*fr & UART_FR_TXFF) { }
    *dr = (uint32_t)(unsigned char)c;
}
```

此处轮询没有超时，仅用于教学。不要在 QEMU User Mode 中执行这段物理地址访问代码。

## 6. CPU 启动原理

CPU 只根据 PC 取指，不认识 main、_start 等源代码符号。

```mermaid
flowchart TD
 A[上电或复位] --> B[硬件配置的复位地址]
 B --> C[典型 SoC Boot ROM]
 C --> D[早期固件 / DDR 初始化]
 D --> E[Bootloader 如 U-Boot]
 E --> F[Linux 内核]
 F --> G[用户空间应用]
```

不同 SoC 的固件级数、复位位置和 DDR 初始化方式不同。xv6 中的启动入口也是在已有平台启动约定下建立内核环境，并非 C 的 main 自动获得控制权。

本章使用 QEMU Generic Loader 简化启动：

```text
QEMU 创建 virt
      ↓
Loader 加载 ELF 段到 Guest RAM
      ↓ 设置指定 CPU 的 PC 为 ELF entry
_start（手写汇编）
      ↓ 设置 SP、初始化 BSS 等
BL kernel_main
      ↓
UART 与功能代码
```

后续可采用 `-device loader,file=boot.elf,cpu-num=0` 加载 ELF 并设置 CPU0 的入口。与 `-kernel`、`-bios` 的启动协议不同，不应混淆；02-B 再做实际加载验证。本节没有加载程序，仅观察复位状态。

## 7. 链接脚本预习

默认 Linux 链接脚本由工具链提供，而裸机需要自行规划代码、数据、栈、入口。候选入口 0x40080000 位于 RAM 基址之后 512 KiB。

```text
高地址
0x48000000 ─── RAM 上界（不包含）
           │ 剩余 RAM              │
           │ 栈顶（16B 对齐）      │
           │ Stack ↓               │
           │ .bss                  │
           │ .data                 │
           │ .rodata               │
           │ .text / _start        │
0x40080000 ─── 候选程序起始地址
           │ 预留 RAM（如 DTB）    │
0x40000000 ─── RAM 基址
低地址
```

```ld
/* 仅示意，不是完整的链接脚本 */
ENTRY(_start)
SECTIONS
{
    . = 0x40080000;
    .text : { *(.text.boot) *(.text*) }
}
```

`ENTRY` 设置 ELF 入口符号，不等于自动移动代码；位置计数器 `.` 控制链接布局。后续需要定义 MEMORY、VMA、LMA、PT_LOAD、栈区、BSS 边界，并检查实际 DTB 与程序是否重叠。预留 512 KiB 只是候选方案，不能假设 DTB 一定小于该空间。

## 8. Device Tree 设备树

设备树描述硬件，不直接控制硬件。DTS 为文本，DTSI 为包含文件，DTB 为二进制，DTC 为编译工具。

```text
virt.dts ─── dtc -I dts -O dtb ───→ virt.dtb
virt.dts ←── dtc -I dtb -O dts ──── virt.dtb
```

简化示例（非完整设备树）：

```dts
/dts-v1/;
/ {
    compatible = "linux,dummy-virt";
    #address-cells = <2>;
    #size-cells = <2>;
    memory@40000000 {
        device_type = "memory";
        reg = <0x0 0x40000000 0x0 0x08000000>;
    };
    pl011@9000000 {
        compatible = "arm,pl011", "arm,primecell";
        reg = <0x0 0x09000000 0x0 0x1000>;
    };
};
```

`compatible` 参与设备与驱动匹配；`reg` 描述父总线地址与资源大小；`#address-cells`、`#size-cells` 决定子节点 reg 的编码宽度。若存在总线地址转换还需结合 `ranges`，不能一概把所有 reg 都当作 CPU 物理地址。

```text
reg = < 0x00000000  0x09000000  0x00000000  0x00001000 >
        └──── 地址 64 位 ─────┘ └──── 大小 64 位 ─────┘
             高32      低32          高32      低32
地址 = 0x09000000，大小 = 0x1000 = 4096 字节
窗口 = [0x09000000, 0x09001000)
```

设备树 cell 是 32 位，DTB 数值字段按大端编码，与 CPU 当前小端模式并不矛盾。DTS 反编译后数字前导零和属性顺序可能不同。

## 9. Lab 02-A：环境与设备树导出

### 9.1 创建实验目录

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/02_baremetal/01_qemu_virt
cd labs/02_baremetal/01_qemu_virt
```

```text
Embedded-Edge-Gateway/
└── labs/
    ├── 01_arm64/
    │   ├── compile_process/
    │   ├── condition/
    │   ├── memory/
    │   ├── bit_operation/
    │   ├── mixed_assembly/
    │   └── sensor_demo/
    └── 02_baremetal/
        └── 01_qemu_virt/
```

### 9.2 检查工具链

```bash
qemu-system-aarch64 --version
qemu-system-aarch64 -machine help
qemu-system-aarch64 -machine help | grep virt
qemu-system-aarch64 -cpu help | grep cortex-a57
qemu-system-aarch64 -machine virt,help
dtc --version
```

如果缺少 dtc：

```bash
sudo apt install device-tree-compiler
```

| 参数 | 含义 |
|---|---|
| -machine help | 查看支持的虚拟板 |
| -machine virt,help | 查看 virt 板的属性 |
| -cpu help | 查看 CPU 模型 |
| gic-version=2 | 使用 GICv2 |
| secure=off | 不启用安全世界配置 |
| virtualization=off | 不启用虚拟化扩展配置 |
| dumpdtb=文件 | 导出生成的设备树 |
| highmem | 高地址资源配置相关属性 |
| -smp 1 | 一个虚拟 CPU |
| -m 128M | 128 MiB RAM |

### 9.3 导出设备树

```bash
qemu-system-aarch64 \
    -machine virt,gic-version=2,secure=off,virtualization=off,dumpdtb=virt.dtb \
    -cpu cortex-a57 \
    -smp 1 \
    -m 128M \
    -nographic

ls -lh virt.dtb
file virt.dtb
```

预期生成 virt.dtb 后退出。该命令不需要 Guest OS 或裸机 ELF。

### 9.4 反编译为文本

```bash
dtc -I dtb -O dts -o virt.dts virt.dtb
less virt.dts
# 或 code virt.dts
```

| 选项 | 含义 |
|---|---|
| -I dtb | 输入格式为 DTB |
| -O dts | 输出格式为 DTS |
| -o virt.dts | 输出文件 |
| virt.dtb | 输入文件 |

预期目录：

```text
01_qemu_virt/
├── virt.dtb
└── virt.dts
```

## 10. 实验一：RAM 配置验证

```bash
grep -A 8 'memory@40000000' virt.dts
```

预期类似：

```dts
memory@40000000 {
    reg = <0x00 0x40000000 0x00 0x8000000>;
    device_type = "memory";
};
```

改变 RAM 大小，保持其他机器选项一致：

```bash
qemu-system-aarch64 \
    -machine virt,gic-version=2,secure=off,virtualization=off,dumpdtb=virt_256M.dtb \
    -cpu cortex-a57 \
    -smp 1 \
    -m 256M \
    -nographic

dtc -I dtb -O dts -o virt_256M.dts virt_256M.dtb
diff -u virt.dts virt_256M.dts
```

```text
128 MiB: reg = <0x0 0x40000000 0x0 0x08000000>
256 MiB: reg = <0x0 0x40000000 0x0 0x10000000>
                      └─ 基址不变 ─┘      └─ 容量变化
```

```text
128 MiB                    256 MiB
0x48000000 ── 结束         0x50000000 ── 结束
┌───────────────┐           ┌───────────────┐
│ RAM           │           │ 新增 128 MiB  │
│               │           ├───────────────┤ 0x48000000
│ 128 MiB       │           │ 原 128 MiB    │
└───────────────┘           └───────────────┘
0x40000000                  0x40000000
```

diff 还可能显示随机种子等变化，重点比较 memory 节点。也可以使用 `fdtget -tx virt.dtb /memory@40000000 reg` 直接读取属性（节点路径以实际 DTS 为准）。

## 11. 实验二：UART 和 GIC

### 11.1 UART 节点

```bash
grep -A 12 'pl011@9000000' virt.dts
```

预期类似（省略其他属性）：

```dts
pl011@9000000 {
    compatible = "arm,pl011", "arm,primecell";
    reg = <0x0 0x9000000 0x0 0x1000>;
    interrupts = <0x0 0x1 0x4>;
};
```

| 属性 | 解释 |
|---|---|
| compatible | 硬件兼容类型 |
| reg | 地址与窗口大小 |
| interrupts | 中断描述，依赖 interrupt-parent 与绑定 |
| clocks | 时钟资源引用 |
| clock-names | 时钟资源名称 |

GIC 三 cell 中断描述 `<0 1 4>`：0 表示 SPI，1 是 SPI 相对编号，4 表示高电平触发。在该绑定下 SPI 0 从 INTID 32 开始，因此 SPI 1 对应 INTID 33。不要将三个 cell 当作三个中断号，也不要混淆 Linux 虚拟 IRQ 与硬件 INTID。

### 11.2 GICv2 节点

```bash
grep -A 20 'intc@8000000' virt.dts
# 若节点名不同：
grep -B 4 -A 15 'arm,cortex-a15-gic' virt.dts
```

预期类似：

```dts
intc@8000000 {
    compatible = "arm,cortex-a15-gic";
    interrupt-controller;
    #interrupt-cells = <3>;
    reg = <0x0 0x08000000 0x0 0x10000
           0x0 0x08010000 0x0 0x10000>;
};
```

```text
GICD: 0x08000000 ~ 0x0800FFFF
GICC: 0x08010000 ~ 0x0801FFFF
```

GICD 管理中断分发、使能、优先级及目标等，GICC 提供 CPU 接收和确认中断的接口。具体寄存器操作在第三章详细学习。

```mermaid
flowchart TD
 U[UART] --> G[GIC 中断控制器]
 T[Timer] --> G
 V[VirtIO] --> G
 G --> C[CPU IRQ 异常入口]
 C --> H[异常处理程序]
```

轮询是 CPU 主动读设备状态；中断则由设备或其他中断源发出请求，由中断控制机制送达 CPU。是否真正进入处理函数还取决于中断使能、屏蔽、优先级和异常向量配置。

## 12. 实验三：QEMU Monitor

### 12.1 启动暂停的虚拟板

```bash
qemu-system-aarch64 \
    -machine virt,gic-version=2,secure=off,virtualization=off \
    -cpu cortex-a57 \
    -smp 1 \
    -m 128M \
    -display none \
    -serial none \
    -monitor stdio \
    -S
```

| 参数 | 含义 |
|---|---|
| -display none | 不创建图形显示窗口 |
| -serial none | 不连接串口后端，并非保证移除 UART 硬件 |
| -monitor stdio | 将 HMP Monitor 接入当前终端 |
| -S | CPU 在开始执行 Guest 指令之前暂停 |

预期进入 `(qemu)` 提示符，而非 `(gdb)` 或 Linux shell。以下命令均在 Monitor 中输入。

### 12.2 查看内存映射

```text
(qemu) info mtree
```

重点寻找类似以下区域（实际名字、缩进及属性可能不同）：

```text
0000000009000000-0000000009000fff : pl011
0000000040000000-0000000047ffffff : mach-virt.ram
```

mtree 是 QEMU 内部内存区域树，可能包含容器、别名、多个地址空间和重叠区域，不应将所有显示区域的大小简单相加。

### 12.3 查看设备模型

```text
(qemu) info qtree
(qemu) info cpus
(qemu) info status
(qemu) info registers
(qemu) xp /4wx 0x40000000
```

`xp /4wx` 表示按十六进制查看 4 个 32 位物理内存数据。普通 `x` 与 `xp` 的地址解释不同，前者查看虚拟内存，后者查看物理内存。

| 信息来源 | 描述对象 |
|---|---|
| info mtree | QEMU 内部内存映射 |
| info qtree | QEMU 内部设备模型与属性 |
| virt.dts | 向 Guest 提供的硬件描述 |

三者相关，但不能认为 DTS 是 QEMU 内部 qtree 的逐项复制。

### 12.4 常用 Monitor 命令

| 命令 | 作用 |
|---|---|
| help | 查看可用命令 |
| help xp | 查看特定命令说明 |
| info mtree | 查看内存地址空间 |
| info qtree | 查看设备层级 |
| info cpus | 查看虚拟 CPU |
| info registers | 查看当前 CPU 寄存器 |
| info status | 查看运行状态 |
| xp /4wx 地址 | 查看四个 32 位物理内存数据 |
| xp /16bx 地址 | 按字节查看物理内存 |
| stop | 暂停 Guest CPU |
| cont | 恢复 Guest CPU |
| system_reset | 请求系统复位 |
| quit | 退出 QEMU |

本节未加载有效启动代码，不需要 cont 或 system_reset。查看完毕输入 `quit`，避免占用后续实验端口与资源。

## 13. 实验四：GDB 查看初始 CPU 状态

### 13.1 双终端调试环境

终端一：

```bash
qemu-system-aarch64 \
    -machine virt,gic-version=2,secure=off,virtualization=off \
    -cpu cortex-a57 \
    -smp 1 \
    -m 128M \
    -display none \
    -serial none \
    -monitor stdio \
    -S \
    -gdb tcp:127.0.0.1:1234
```

终端二：

```bash
gdb-multiarch
```

```gdb
set architecture aarch64
target remote localhost:1234
```

```text
终端二                         终端一
┌──────────────┐ TCP :1234  ┌──────────────────┐
│ GDB          │◄──────────►│ QEMU GDB Stub    │
│ 寄存器/内存  │            ├──────────────────┤
│ 断点/单步    │            │ Guest CPU / RAM  │
└──────────────┘            │ MMIO / Monitor   │
                            └──────────────────┘
```

`-gdb` 配置调试服务，不会自行暂停 CPU；`-S` 暂停 CPU，不会自行开启 GDB 服务。`-s` 是 `-gdb tcp::1234` 的快捷形式，本文明确使用本地回环地址，避免不必要的网络暴露。

### 13.2 PC、SP 与 LR

```gdb
info registers pc sp x29 x30
info registers
x/5i $pc
```

可能看到 `0x0000000000000000 in ?? ()`，具体地址以实测为准。没有 ELF 符号时 GDB 无法将地址解析为函数名，因此显示 `??`。当前没有加载有效程序，不应继续单步执行任意复位地址。

```text
Linux User Mode                    本节 System Mode
PC → 运行库入口                     PC → 平台初始地址
SP → 已建立的用户栈                 SP → 尚未由我们建立的栈
符号 → main ELF                     符号 → 未加载
```

SP 有一个数值并不代表栈可安全使用。后续 start.S 必须先设置有效、16 字节对齐的栈顶，并确保向低地址增长不会覆盖代码或数据。

### 13.3 PSTATE 与异常级别

```gdb
info registers cpsr
info all-registers
p/x $cpsr
p/d ($cpsr >> 2) & 3
```

GDB 的 AArch64 寄存器接口常使用 `cpsr` 表示处理器状态，并不意味着当前执行的是 AArch32。仅在确认 AArch64 状态时，才按 M[3:2] 解码 EL。

```text
PSTATE 状态表示（只展示相关位）
31 30 29 28             3  2  1  0
 N  Z  C  V    ...      EL EL  -  SP选择
                         └─┘
               ($cpsr >> 2) & 3
```

| 结果 | 异常级别 |
|---|---|
| 0 | EL0 |
| 1 | EL1 |
| 2 | EL2 |
| 3 | EL3 |

例如低四位 `0x5` 表示 EL1h，低四位 `0x4` 表示 EL1t。前者使用 SP_EL1，后者使用 SP_EL0。这里只是解码示例，不是用户实测寄存器值。本节配置预期 EL1，最终以实际寄存器为准。

后续在具有相应权限的裸机代码中可使用 `mrs x0, CurrentEL`，再取 bits[3:2]，验证当前异常级别。不要在第一章普通 EL0 程序中随意执行受限系统寄存器指令。

### 13.4 观察 RAM 与 DTB 魔数

```gdb
x/8wx 0x40000000
x/32bx 0x40000000
```

注意 GDB 的 x 默认按目标当前地址转换语义访问，不等价于无条件物理读取；本节在 MMU 关闭的简化环境下观察 RAM。也可以通过 `monitor xp /8wx 0x40000000` 明确查看物理地址。

DTB 的标准魔数是 0xD00DFEED，文件头前四个字节应为：

```text
低地址                         高地址
+0        +1        +2        +3
 D0        0D        FE        ED
```

主机 shell 中比较文件：

```bash
od -An -tx1 -N16 virt.dtb
```

若按小端 32 位整数读同一组字节，会显示 0xEDFE0DD0；这并不是 DTB 损坏。DTB 头部采用大端编码。是否在 RAM 基址实际存在 DTB 取决于启动方式，不能仅凭当前无程序启动配置断定其存在。

### 13.5 从 GDB 使用 Monitor

```gdb
monitor info mtree
monitor info qtree
monitor info cpus
monitor info registers
monitor xp /4wx 0x40000000
```

`monitor` 将命令转发给 QEMU，不属于普通 GDB 内存表达式。查看完毕：

```gdb
disconnect
quit
```

然后在终端一 `(qemu)` 输入 `quit` 结束虚拟机。

## 14. GDB 常用命令及参数拆解

| 命令 | 作用 |
|---|---|
| set architecture aarch64 | 选择目标体系结构 |
| show architecture | 查看当前体系结构 |
| target remote localhost:1234 | 连接调试服务 |
| file boot.elf | 加载 ELF 符号，后续实验使用 |
| info files | 查看 ELF 及节地址信息 |
| info registers pc sp | 查看指定寄存器 |
| info all-registers | 查看更多寄存器 |
| p/x $pc | 十六进制显示 PC |
| p/d ($cpsr >> 2) & 3 | 解码 AArch64 EL |
| p/t $cpsr | 二进制查看状态 |
| x/i $pc | 反汇编当前指令 |
| x/5i $pc | 查看五条指令 |
| x/8wx 地址 | 查看八个 32 位十六进制值 |
| x/32bx 地址 | 查看 32 个字节 |
| x/2gx $sp | 查看两个 64 位栈数据（需有效栈） |
| monitor info mtree | 转发 Monitor 命令 |
| display/i $pc | 自动显示当前指令 |
| info display | 查看自动显示项 |
| undisplay 1 | 删除编号 1 的自动显示 |
| break *地址 | 指令地址断点 |
| hbreak *地址 | 硬件断点（依赖目标支持） |
| tbreak *地址 | 临时断点 |
| info breakpoints | 查看断点 |
| delete 1 | 删除断点 |
| si / ni | 指令级单步进入/跨过 |
| continue | 继续执行 |
| bt | 栈回溯（需要有效运行环境） |
| disconnect | 断开远程目标 |
| quit | 退出 GDB |

本节只观察初始状态，断点、继续运行和单步将在加载程序后使用。`file` 主要加载调试符号，不等于把程序写入目标 RAM，也不等于修改 PC。

```text
x / n f u  address
    │ │ │     └─ 起始地址
    │ │ └─────── 单位 b=1B h=2B w=4B g=8B
    │ └───────── 格式 x=十六进制 d=有符号十进制
    │                  u=无符号十进制 t=二进制 i=指令 s=字符串
    └─────────── 数量
```

例如 `x/8wx 0x40000000` 读取 8×4=32 字节；`p/x $pc` 打印寄存器数值，`x/i $pc` 将其当地址并尝试反汇编，两者不同。

## 15. 常见问题与错误排查

| 现象 | 排查方式 |
|---|---|
| qemu-system-aarch64: command not found | 检查是否只安装了 qemu-user；Ubuntu 可安装 qemu-system-arm |
| dtc: command not found | 安装 device-tree-compiler |
| DTB 无法直接 cat 阅读 | 使用 dtc -I dtb -O dts |
| grep 查不到节点 | 搜索 compatible 或 reg，节点名称可能变化 |
| dtc 出现 warning | 阅读具体警告并核对属性，不要直接假设文件无效 |
| GDB Connection refused | 检查 QEMU 是否启动、端口是否一致 |
| 1234 端口占用 | 使用 ss -ltnp 检查，关闭旧实验或更换两端端口 |
| GDB 显示 ?? | 没有 ELF 符号，当前实验正常 |
| 无法访问 PC 指向内存 | 没有有效启动代码或地址不可访问，先不要 continue |
| RAM 内容与预期 DTB 不一致 | 核对实际加载方式，不假定一定在 RAM 基址 |
| GDB 无法识别 cpsr | info all-registers 检查目标实际暴露的寄存器 |
| Monitor 与串口输入混淆 | 本节采用 -serial none -monitor stdio 分离用途 |

如后续使用 `-nographic` 且采用默认串口/Monitor 复用方式，通常可用 Ctrl+A 后按 C 切换 Monitor，Ctrl+A 后按 X 退出；本节显式使用 `-monitor stdio`，直接输入 quit 即可。

## 16. 与工业网关项目的联系

| 本节知识 | 后续工程用途 |
|---|---|
| 板级内存映射 | 链接脚本、启动地址、MMIO 资源 |
| CPU 初始状态 | start.S、异常级别切换 |
| PL011 | 裸机启动日志、串口数据收发 |
| GIC | 中断驱动、采集事件通知 |
| DTS/DTB | U-Boot 与 Linux 硬件描述、Platform 驱动 |
| Monitor/GDB | 启动故障、驱动与内核调试 |

从本章到最终网关项目的递进关系：

```mermaid
flowchart TD
 A[02 裸机启动与 UART] --> B[03 异常 中断 MMU Cache]
 B --> C[04 U-Boot]
 C --> D[05-06 Linux 内核与根文件系统]
 D --> E[07-09 字符设备与 Platform 驱动]
 E --> F[10-12 C++ 网络 网关 集成部署]
```

## 17. 实验验收与记录

以下 12 项均已由用户在课程验收清单中勾选。未提供实际命令输出，因此不填写虚构的寄存器值或设备树内容。

- [x] 确认 QEMU System 版本
- [x] 确认 virt 与 Cortex-A57
- [x] 检查或安装 dtc
- [x] 导出 virt.dtb
- [x] 反编译 virt.dts
- [x] 查看 RAM 地址与大小
- [x] 对比 128 MiB 和 256 MiB
- [x] 查看 UART 地址和中断属性
- [x] 查看 GICv2 地址区域
- [x] info mtree 验证物理地址映射
- [x] GDB 连接 System Mode
- [x] 观察初始 PC、SP、PSTATE 和异常级别

建议保留实际记录：

| 项目 | 预期或配置 | 实测记录 |
|---|---|---|
| QEMU | 8.2.2（此前环境） | 待填写 |
| RAM | 0x40000000 + 128 MiB | 待填写 |
| UART | 0x09000000，4 KiB | 待填写 |
| GIC | v2，GICD/GICC | 待填写 |
| PC | 取决于启动配置 | 待填写 |
| SP | 不假定已初始化 | 待填写 |
| CPSR/PSTATE | 预期 EL1，具体值不预设 | 待填写 |
| RAM 基址 DTB 魔数 | 取决于加载方式 | 待填写 |

## 18. 知识总结与下一节

本节关键认识：CPU 不认识 C 函数名，只按 PC 取指；System Mode 提供完整虚拟硬件；RAM 并非从零开始；MMIO 通过地址译码访问外设；设备树描述资源而非配置资源；裸机运行环境需要启动代码和链接脚本共同建立。

下一节 02-B：ARM64 启动流程与内存地址分布。目标是编写极小的汇编程序，通过链接脚本与 Generic Loader 放入 RAM，利用 GDB 观察 ELF 入口、实际 PC 以及第一条自己编写的指令。后续再逐步加入栈、BSS 和串口。

参考资料（课程延伸阅读）：

- QEMU 8.2 virt：https://qemu.readthedocs.io/en/v8.2.0/system/arm/virt.html
- QEMU 8.2 Generic Loader：https://qemu.readthedocs.io/en/v8.2.0/system/generic-loader.html
- QEMU GDB：https://qemu.readthedocs.io/en/v8.2.0/system/gdb.html
- QEMU Monitor：https://qemu.readthedocs.io/en/v8.2.0/system/monitor.html
- QEMU v8.2.2 virt 源码：https://github.com/qemu/qemu/blob/v8.2.2/hw/arm/virt.c
- Devicetree Specification：https://devicetree-specification.readthedocs.io/en/stable/

## 19. 思考题与面试题

1. 什么是裸机编程？是否意味着没有任何固件？
2. QEMU User Mode 和 System Mode 有何区别？
3. 为什么用户态不能直接访问 virt UART 的物理地址？
4. Cortex-A57 和 virt 有何区别？
5. 虚拟地址和物理地址有何区别？
6. 为什么 RAM 不一定从地址 0 开始？
7. 基址 0x40000000、128 MiB RAM 的最后有效字节是多少？
8. 相同 LDR 指令如何访问不同硬件？
9. CPU 上电后是否自动寻找 main？
10. 为什么裸机需要初始化 SP？
11. 为什么需要自定义链接脚本？
12. DTS、DTSI、DTB、DTC 分别是什么？
13. #address-cells = 2 表示什么？
14. compatible 和 reg 的作用？
15. GIC 有什么作用？
16. -S 和 -gdb 有何区别？
17. info mtree 和 info qtree 有何区别？
18. 为什么 GDB 会显示 ?? ()？
19. 如何判断 AArch64 当前异常级别？
20. 为什么本章先采用单核？
21. 为什么 DTB 魔数按小端整数显示可能变成 0xEDFE0DD0？
22. GDB 的 file 命令是否自动将 ELF 加载到 Guest RAM？
23. UART 中断描述 <0 1 4> 中的 1 是否表示 INTID 1？
24. QEMU Monitor 的 xp 与 GDB 的 x 有何区别？
25. -serial none 是否意味着 UART 的 MMIO 硬件一定不存在？

## 20. 参考答案

1. 裸机程序不依赖通用 OS，但仍可由固件、Boot ROM 或引导程序启动。
2. User Mode 模拟用户程序与 ABI，System Mode 模拟完整计算机系统。
3. User Mode 没有建立对应的完整 virt 物理地址空间及设备模型。
4. Cortex-A57 是 CPU 模型，virt 是包含 CPU、RAM、外设的板级模型。
5. 虚拟地址通常由 MMU 转换，物理地址定位系统物理资源。
6. RAM 基址由平台地址映射决定，不必从零开始。
7. 0x47FFFFFF；0x48000000 是不包含的结束边界。
8. 地址转换后通过系统互连译码，将请求路由至 RAM 或设备。
9. 不会，CPU 按 PC 指向的地址执行指令。
10. 启动环境未必提供有效栈；C 函数需要满足 AAPCS64 的栈约束。
11. 自主规划入口、代码、数据、栈及加载区域。
12. DTS 是文本，DTSI 是包含文件，DTB 是二进制，DTC 是编译工具。
13. 子节点 reg 中地址使用两个 32 位 cell 表示。
14. compatible 描述兼容关系，reg 描述地址与资源大小。
15. 管理中断的使能、优先级、路由与 CPU 接收等。
16. -S 暂停 CPU；-gdb 配置远程调试服务。
17. mtree 显示内存映射，qtree 显示设备模型及属性。
18. 当前没有对应的符号信息，无法解析 PC 为函数名称。
19. 确认 AArch64 状态后，读取 CPSR/PSTATE 表示中的 M[3:2]；有权限的程序可读取 CurrentEL。
20. 减少共享栈、次级核启动、同步与并发的复杂性。
21. DTB 字节序是大端，目标按小端解释同一组四字节时整数显示不同。
22. 不会；file 主要加载符号，实际装载需要明确的加载机制。
23. 不是，SPI 相对编号 1 对应 INTID 33，高电平触发由 4 表示。
24. xp 明确读取物理地址；GDB x 默认按目标地址转换语义访问，并支持指令及字符串等格式。
25. 不一定；该选项关闭串口后端，不能简单等同于移除板级 UART 模型。
