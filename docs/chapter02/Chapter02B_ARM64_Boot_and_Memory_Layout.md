# Chapter 02-B：ARM64 启动流程与内存地址分布

> ARM64 嵌入式 Linux 工业边缘数据采集与异常监测网关 · 正式课程讲义
>
> 环境：Ubuntu 24.04.4 / GCC AArch64 13.3 / QEMU 8.2.2 / Cortex-A57 / virt / 单核 / 128 MiB
>
> 先修：01-A～01-I、02-A。实验清单由学习者勾选 15/15；未收到原始终端日志，以下运行结果为预期值。

## 1. 学习目标

本节从用户态转向自主启动的裸机汇编。不引入 C 运行时、栈或 UART，先验证最小执行闭环：**生成机器指令 → 链接 → 加载 → 设置 PC → 执行 → 调试**。

- 理解 CPU 复位入口与 ELF 入口的区别。
- 区分链接地址、加载地址、运行地址以及 VMA/LMA。
- 理解 ELF Program Header 与 BIN 原始镜像的加载差别。
- 掌握 QEMU Generic Loader、GDB 及物理 RAM 访问。
- 通过移动镜像验证绝对地址引用和 PC 相对寻址。

```text
start.S → start.o → boot.elf → boot.bin（可选）
                         ↓
                  QEMU Generic Loader
                         ↓
               RAM 中的机器代码 + CPU PC
                         ↓
                 GDB 单步 / RAM 验证
```

## 2. CPU 复位与执行入口

CPU 只识别机器指令，不识别 `_start`、`main` 或 ELF 文件格式。复位机制根据处理器实现和平台配置建立初始状态；固件或模拟器加载器可以进一步改变 PC。

```text
真实 SoC 典型路径                 本节 QEMU 路径
上电 / Reset                     创建虚拟硬件
    ↓                                ↓
复位入口                         加载 ELF 的 PT_LOAD
    ↓                                ↓
Boot ROM                         设置 CPU0 PC = e_entry
    ↓                                ↓
早期固件 / DDR 初始化             _start
    ↓                                ↓
Bootloader                       自主编写汇编
    ↓
OS 或裸机应用
```

真实硬件不一定拥有相同的 Boot ROM、复位地址或启动阶段。QEMU 直接加载实验绕过了许多真实板级启动过程，不等同于完成 DDR 初始化或 Bootloader 移植。

### 2.1 取指、译码、执行

```text
CPU PC = 0x40080000
     │
     ▼
地址          机器码       指令
0x40080000    d2800140     mov x0, #10
0x40080004    d2800281     mov x1, #20
0x40080008    8b010002     add x2, x0, x1
```

A64 指令固定 4 字节。顺序执行通常令 PC 前进 4，分支与异常则可以改变控制流。上述机器码以 32 位数值显示，小端内存中的字节顺序与之不同。

### 2.2 复位后不能假定的资源

| 资源 | 注意事项 |
|---|---|
| PC | 复位入口与加载器设置的入口可能不同 |
| SP | 不保证存在有效且对齐的栈 |
| X0～X30 | 不应依赖未经约定的初始值 |
| .data/.bss | 初始化由加载方式和启动代码决定 |
| MMU/Cache | 应检查实际启动状态 |
| UART | 不保证已按应用要求初始化 |
| 异常向量 | 不保证已安装自己的异常处理程序 |

## 3. 异常级别与 CurrentEL

本章固定 `secure=off,virtualization=off`，预期从 EL1 开始，实际以寄存器观察为准。

```text
EL3  安全监控固件（可选）
EL2  Hypervisor（可选）
EL1  OS 内核 / 本章裸机环境
EL0  普通应用程序
```

```asm
mrs x3, CurrentEL
lsr x3, x3, #2
```

CurrentEL 的 EL 字段位于 bit[3:2]。EL1 的原始值为 0x4，右移后为 1。EL2、EL3 分别对应 0x8、0xC。EL0 的字段编码是 0，但 EL0 不允许直接读取 CurrentEL。

```text
bit:   7 6 5 4 | 3 2 | 1 0
EL1:   0 0 0 0 | 0 1 | 0 0
                     ↓ >> 2
                     1
```

GDB 可用 `p/d ($cpsr >> 2) & 3` 辅助检查 AArch64 PSTATE 的异常级别字段；这与程序自己执行 MRS 是不同的观测方式。若要检查 MMU 状态，可在 `info all-registers` 或 Monitor 输出中寻找 SCTLR_EL1 的 M 位，具体寄存器名称取决于调试接口。不要在尚未建立异常向量时随意执行不具备权限的指令。

## 4. Flash、RAM 与物理地址布局

Flash 通常非易失、需专门擦写机制；RAM 通常用于运行代码、变量、栈。实际平台可能从 Flash 直接取指，也可能先复制到 RAM。QEMU virt 本节采用直接加载到 RAM。

128 MiB = 128 × 1024 × 1024 = 0x08000000 字节。

```text
高地址
0x48000000 ─────────────────── RAM 结束边界（不含）
            剩余 RAM
0x40200008 ───────────────────
            测试数据 8 字节
0x40200000 ───────────────────
            空闲区域（本实验）
            boot.elf 的加载段须经 readelf 确认
0x40080000 ─────────────────── _start / .text 计划起点
            低端 RAM 预留（可能有 DTB 等）
0x40000000 ─────────────────── RAM 起点
            其他地址窗口与空隙
0x09000000 ─────────────────── PL011 UART 基址（本配置典型值）
0x08000000 ─────────────────── GIC 区域起点（本配置典型值）
0x00000000 ─────────────────── Flash 地址窗口
低地址
```

图不按比例绘制；未展示区域不意味着可随意访问。RAM 最后有效字节为 0x47FFFFFF。程序选址 0x40080000 距 RAM 基址 512 KiB，不是 ARM64 强制规定。应检查实际 DTB 和所有 PT_LOAD 段是否重叠。测试地址 0x40200000 必须与镜像、栈和其他数据分离；本次没有栈且镜像很小，后续工程要由链接脚本正式预留。

## 5. 链接地址、加载地址、运行地址

| 概念 | 决定者 | 本节示例 |
|---|---|---|
| 链接地址 | 链接器 | _start = 0x40080000 |
| 加载地址 | 加载器与镜像信息 | 代码置于 RAM 0x40080000 |
| 执行入口 | CPU PC（由加载器设置） | 0x40080000 |
| VMA | 输出节运行地址 | 本节与 LMA 一致 |
| LMA | 输出节加载地址 | 本节与 VMA 一致 |

```text
链接器确定符号          加载器放置字节          CPU 取指
0x40080000       →      0x40080000      →      PC=0x40080000
```

VMA 的术语并不意味着必须启用 MMU。本节在预期 MMU 未启用、无第二阶段转换的配置下，运行地址与物理地址直接对应。

### 5.1 VMA 与 LMA 不同的例子

```text
Flash（LMA）                   RAM（VMA）
0x00100000 ┌──────────┐       0x40100000 ┌──────────┐
           │ value=100│ ──复制────────→ │ value=100│
           │ count=20 │                 │ count=20 │
           └──────────┘                 └──────────┘
```

链接器可以把 `.data` 的运行地址放在 RAM、初始加载地址放在 Flash；启动代码需要复制初始数据。下一节学习 `AT`、`AT>`、`LOADADDR`，02-E 实现复制与 BSS 清零。本节不启用这一布局。

## 6. ELF 与 BIN

```text
ELF 文件（逻辑结构）
┌────────────────────┐
│ ELF Header         │ e_entry、机器类型
│ Program Headers    │ PT_LOAD、地址、大小
│ 可加载代码和数据   │ .text、.rodata、.data
│ 符号、调试信息     │ .symtab、.debug_*
│ Section Headers    │ 节属性
└────────────────────┘
BIN 原始镜像
┌────────────────────┐
│ 机器码与数据字节   │ 无独立入口、符号等元数据
└────────────────────┘
```

ELF 加载主要依据 PT_LOAD，而不是逐个复制所有 Section。BIN 由 objcopy 提取可加载内容，从所选节最低 LMA 开始，可能含地址间隙填充；不能笼统认为任何 ELF 转出的 BIN 都从 e_entry 开始。本实验通过 `-j .text` 明确只提取代码输出节，且验证 `_start` 位于该节开头，保证 BIN 加载地址与入口对应。这是相对于课堂原命令的稳健性改进。

| 字段 | 含义 |
|---|---|
| e_entry | ELF 执行入口 |
| p_offset | 段的文件偏移 |
| p_vaddr | 段运行地址 |
| p_paddr | 段物理地址字段（裸机加载需关注） |
| p_filesz | 文件提供的段字节数 |
| p_memsz | 内存中段大小，可能大于 filesz |
| p_flags | R/W/X 属性 |
| p_align | 段对齐 |

## 7. QEMU 加载方式

| 参数 | 主要用途 | 注意 |
|---|---|---|
| -bios firmware.bin | 平台固件 | 与复位及板级固件加载逻辑有关 |
| -kernel Image | 内核直接启动 | 镜像格式和机器类型影响启动协议及 DTB 传递 |
| -device loader,file=boot.elf,cpu-num=0 | 自定义裸机 ELF | 根据镜像信息加载，并设 CPU0 PC 为入口 |
| -device loader,file=boot.bin,addr=0x40080000,cpu-num=0,force-raw=on | 原始镜像 | 明确加载地址，CPU0 从该地址执行 |

对于 Generic Loader，ELF 等可识别格式的加载地址来自文件信息，`addr` 用于 raw 镜像；指定 `cpu-num` 还会选择相应 CPU 地址空间并设置 PC。省略它时不会按此选项设置 PC。不要把 `-kernel` 理解为简单 raw 内存复制。

## 8. Lab 02-B：完整工程

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/02_baremetal/02_boot_entry
cd labs/02_baremetal/02_boot_entry
```

```text
02_boot_entry/
├── start.S
├── address_test.S
├── Makefile
├── start.o            # 生成
├── boot.elf           # 生成
├── boot.bin           # 生成
├── boot.dis           # 生成
├── address_test.o     # 生成
├── address_test.elf   # 生成
└── address_test.bin   # 生成
```

### 8.1 start.S（完整代码）

```asm
.section .text.boot, "ax"
.balign 4
.global _start
.type _start, %function
_start:
    mov x0, #10
    mov x1, #20
    add x2, x0, x1

    mrs x3, CurrentEL
    lsr x3, x3, #2

    movz x4, #0x4020, lsl #16
    str x2, [x4]
    ldr x5, [x4]

    cmp x2, x5
    b.ne .Lerror

.global boot_success
boot_success:
    mov x6, #1
.Lsuccess_loop:
    b .Lsuccess_loop

.Lerror:
    mov x6, #0
.Lerror_loop:
    b .Lerror_loop
.size _start, . - _start
.section .note.GNU-stack,"",%progbits
```

`.section .text.boot,"ax"` 建立可分配、可执行输入节；`.balign 4` 保证指令对齐；`.global` 导出符号；`.type`、`.size` 提供函数元数据；`.note.GNU-stack` 描述不需要可执行栈，不是建立栈的操作。

没有 BL、栈访存或 C 调用，因此此实验无需建立 SP。入口不是普通 BL 调用，不应执行 RET 返回未知地址。无限循环便于观测状态，不是所有裸机系统唯一的结束方式。

### 8.2 MOVZ 构造地址

```asm
movz x4, #0x4020, lsl #16
```

```text
X4 bits   63:48   47:32   31:16   15:0
         ┌───────┬───────┬───────┬───────┐
         │ 0000  │ 0000  │ 4020  │ 0000  │
         └───────┴───────┴───────┴───────┘
         X4 = 0x0000000040200000
```

MOVZ 将 16 位立即数放入指定位置，其余位清零；MOVK 则保留其他位。本例一个 MOVZ 即足够。

## 9. 汇编、链接、镜像转换

```bash
aarch64-linux-gnu-gcc -g -c start.S -o start.o
aarch64-linux-gnu-ld -Ttext=0x40080000 -e _start start.o -o boot.elf
aarch64-linux-gnu-objcopy -O binary -j .text boot.elf boot.bin
aarch64-linux-gnu-objdump -d boot.elf > boot.dis
file start.o boot.elf boot.bin
ls -lh
```

直接使用 ld，避免 GCC 自动引入普通 Linux C 运行时、启动文件和库。`-Ttext` 只设置 `.text` 输出节地址，不是完整内存规划。GNU ld 默认脚本通常将 `.text.boot` 合入 `.text`，应检查实际输出。默认 PT_LOAD 可能还覆盖代码前的 ELF 头和对齐区域，不能仅凭 `_start` 地址判断全部加载范围。

```bash
aarch64-linux-gnu-readelf -h boot.elf
aarch64-linux-gnu-readelf -SW boot.elf
aarch64-linux-gnu-readelf -lW boot.elf
aarch64-linux-gnu-nm -n boot.elf
aarch64-linux-gnu-objdump -h boot.elf
cat boot.dis
```

预期 e_entry=0x40080000、Machine=AArch64、`.text` 从 0x40080000 开始。检查每个 PT_LOAD 的 `[PhysAddr, PhysAddr+MemSiz)` 均落在预留 RAM，且不覆盖 DTB、测试数据等。若默认链接脚本造成额外加载范围冲突，需要改用下一节的自定义脚本；不要直接运行重叠的镜像。

## 10. QEMU ELF 加载与 GDB 连接

终端一：

```bash
qemu-system-aarch64 \
    -machine virt,gic-version=2,secure=off,virtualization=off \
    -cpu cortex-a57 -smp 1 -m 128M \
    -display none -serial none -monitor stdio \
    -device loader,file=boot.elf,cpu-num=0 \
    -S -gdb tcp:127.0.0.1:1234
```

`-S` 在执行 Guest 指令前暂停 CPU；`-gdb` 建立本地调试端口；`-serial none` 不连接串口后端，本节也没有串口驱动。不要使用 `qemu-aarch64` 代替 System Mode。

终端二：

```bash
gdb-multiarch boot.elf
```

```gdb
set architecture aarch64
target remote localhost:1234
info registers pc sp x0 x1 x2
p/x $pc
p/x &_start
x/10i $pc
disassemble /r _start
display/i $pc
```

```text
                       boot.elf
                      /        \
                     /          \
              GDB 读取符号      QEMU Loader
                  ↓               ↓
           地址、源码、断点      RAM 机器码 + PC
```

GDB 打开文件并不自动把程序写入 Guest 内存；本节无需再执行 `load`。预期连接后 PC 与 `_start` 相同，均为 0x40080000。`-S` 意味着第一条指令尚未执行。

## 11. 指令级单步执行

### 11.1 完整指令表

下表假设链接地址与课堂一致、从 EL1 开始、访存成功。每行地址是执行前 PC；其右侧为执行该条指令后的结果。

| PC | 指令 | 执行效果 |
|---|---|---|
| 0x40080000 | mov x0,#10 | X0=10 |
| 0x40080004 | mov x1,#20 | X1=20 |
| 0x40080008 | add x2,x0,x1 | X2=30 |
| 0x4008000C | mrs x3,CurrentEL | X3=4 |
| 0x40080010 | lsr x3,x3,#2 | X3=1 |
| 0x40080014 | movz x4,#0x4020,lsl #16 | X4=0x40200000 |
| 0x40080018 | str x2,[x4] | RAM 写入 30 |
| 0x4008001C | ldr x5,[x4] | X5=30 |
| 0x40080020 | cmp x2,x5 | NZCV=0110 |
| 0x40080024 | b.ne .Lerror | 不跳转 |
| 0x40080028 | mov x6,#1 | X6=1 |
| 0x4008002C | b .Lsuccess_loop | PC 保持在循环 |
| 0x40080030 | mov x6,#0 | 错误路径才执行 |
| 0x40080034 | b .Lerror_loop | 错误路径循环 |

### 11.2 从入口开始单步

```gdb
display/d $x0
display/d $x1
display/d $x2
si
si
si
info registers x0 x1 x2 pc
```

预期 X0=10、X1=20、X2=30、PC=0x4008000C。

```text
阶段         X0   X1   X2   PC
入口          ?    ?    ?   0x40080000
MOV X0       10    ?    ?   0x40080004
MOV X1       10   20    ?   0x40080008
ADD          10   20   30   0x4008000C
```

再执行三次 `si`，完成 CurrentEL 读取、右移和 MOVZ，此时 PC 指向 STR。

```gdb
si
p/x $x3
si
p/d $x3
si
p/x $x4
x/i $pc
```

## 12. RAM 读写与字节序实验

在 STR 执行之前检查：

```gdb
info registers x2 x4
x/1gx 0x40200000
x/8bx 0x40200000
```

写入前的旧值不保证为零。执行 STR：

```gdb
si
x/1gx 0x40200000
x/8bx 0x40200000
```

```text
CPU X2 = 0x000000000000001E
              │ STR X2,[X4]（64 位）
              ▼
地址     +0 +1 +2 +3 +4 +5 +6 +7
字节     1E 00 00 00 00 00 00 00
基地址   0x40200000
              │ LDR X5,[X4]
              ▼
CPU X5 = 0x000000000000001E
```

```gdb
si
p/d $x5
monitor xp /1gx 0x40200000
```

`STR X2` 写入 8 字节，而 `STR W2` 只写入 4 字节。小端表示将最低有效字节写到最低地址。GDB `x` 通过目标调试地址空间读取，Monitor `xp` 明确读取 Guest 物理内存；在本节简单 MMU-off 环境中二者应相符。不能把它们在 MMU 启用后也视为等价。

## 13. CMP、NZCV 与成功路径

```gdb
x/i $pc
si
p/x ($cpsr >> 28) & 0xf
si
x/i $pc
si
p/d $x6
```

CMP 等价于 SUBS 到零寄存器，30-30=0：N=0、Z=1、C=1（无借位）、V=0。NE 要求 Z=0，因此 B.NE 不跳转。MOV X6,#1 后 PC 停在成功循环。

若从入口直接执行，可使用：

```gdb
break *boot_success
continue
si
info registers x0 x1 x2 x3 x4 x5 x6 pc sp
```

注意必须在尚未经过 `boot_success` 时设置断点，否则无限循环不会再次经过它。预期最终 X0=10、X1=20、X2=30、X3=1、X4=0x40200000、X5=30、X6=1、PC=0x4008002C。SP 不作为本节验收条件。

## 14. BIN 加载实验

先在 GDB `disconnect`、`quit`，再在 QEMU Monitor `quit`，避免端口冲突。

```bash
qemu-system-aarch64 \
    -machine virt,gic-version=2,secure=off,virtualization=off \
    -cpu cortex-a57 -smp 1 -m 128M \
    -display none -serial none -monitor stdio \
    -device loader,file=boot.bin,addr=0x40080000,cpu-num=0,force-raw=on \
    -S -gdb tcp:127.0.0.1:1234
```

仍使用 `gdb-multiarch boot.elf` 调试。ELF 和 BIN 必须来自同一次构建；本例 `.text` 起始地址与入口相同。检查 `x/5i $pc`，在 `boot_success` 断点处单步，预期 X6=1。

| 项目 | ELF 加载 | BIN 加载 |
|---|---|---|
| 加载位置 | 文件的加载段 | addr 参数 |
| 入口 | e_entry | addr（指定 cpu-num） |
| 符号 | GDB 读取 ELF | GDB 仍读取对应 ELF |
| 算术与内存结果 | 30 | 30 |

## 15. 移动加载地址实验

将 raw BIN 移至 0x40100000，链接地址保持不变。

```text
高地址
0x40100000  实际指令 / PC          ← 新地址
            ↑ 0x80000（512 KiB）
0x40080000  ELF 原符号 _start      ← 原地址
低地址
```

```bash
qemu-system-aarch64 \
    -machine virt,gic-version=2,secure=off,virtualization=off \
    -cpu cortex-a57 -smp 1 -m 128M \
    -display none -serial none -monitor stdio \
    -device loader,file=boot.bin,addr=0x40100000,cpu-num=0,force-raw=on \
    -S -gdb tcp:127.0.0.1:1234
```

```gdb
target remote localhost:1234
p/x $pc
p/x &_start
x/5i $pc
x/5i &_start
```

预期 PC 与原 ELF 符号相差 0x80000。本实验代码仅包含内部 PC 相对分支、寄存器运算和独立构造的固定测试 RAM 地址，因此整体平移后仍可执行；并不代表任何镜像都能自由移动。

```gdb
symbol-file -o 0x80000 boot.elf
p/x &_start
hbreak *boot_success
continue
si
p/d $x6
```

也可以直接用实际地址 `hbreak *0x40100028`。符号重定位只是调整调试器解释，不改写 Guest 指令，不修复程序绝对地址。旧断点应删除或重新设置。恢复原始符号时用 `symbol-file boot.elf`。

## 16. 绝对地址与 PC 相对地址对照实验

### 16.1 address_test.S（完整源码）

```asm
.text
.balign 4
.global _start
.type _start, %function
_start:
    ldr x0, =label
    adr x1, label
    cmp x0, x1
    cset x2, eq
.global address_test_done
address_test_done:
    b address_test_done
.size _start, . - _start
.balign 4
label:
    .word 0x12345678
.ltorg
.section .note.GNU-stack,"",%progbits
```

相对于课堂示例增加了 `address_test_done` 符号，方便设置断点，不改变五条指令的结构。`ldr x0,=label` 是伪指令，本例经文字池获取绝对链接地址；`adr` 使用 PC 相对偏移。文字池自身也随镜像移动，但它存储的绝对值不因此改变。

```bash
aarch64-linux-gnu-gcc -g -c address_test.S -o address_test.o
aarch64-linux-gnu-ld -Ttext=0x40080000 -e _start address_test.o -o address_test.elf
aarch64-linux-gnu-objcopy -O binary -j .text address_test.elf address_test.bin
aarch64-linux-gnu-objdump -dr address_test.o
aarch64-linux-gnu-objdump -d address_test.elf
aarch64-linux-gnu-nm -n address_test.elf
```

### 16.2 文字池布局示意

```text
0x40080000  LDR X0, [PC相对文字池]
0x40080004  ADR X1, label
0x40080008  CMP X0, X1
0x4008000C  CSET X2, EQ
0x40080010  B 自身
0x40080014  label: .word 0x12345678
            对齐（如需要）
0x40080018  文字池：0x0000000040080014（预期）
```

具体文字池位置以 objdump 为准。ADR 使用相对当前指令的有符号字节偏移，范围约 ±1 MiB；不是读取 label 内容。ADRP 则按 4 KiB 页计算相对地址，常与 ADD 配合。

### 16.3 正常与平移两组验证

正常加载时 X0=X1=0x40080014，X2=1；移动后 X0 保持 0x40080014，X1=0x40100014，X2=0。

```text
                         正常加载                平移 512 KiB
LDR =label        →      0x40080014              0x40080014
ADR label         →      0x40080014              0x40100014
CMP / CSET        →      相等，X2=1              不等，X2=0
```

分别使用 Makefile 的 `debug-address` 与 `debug-address-moved`，每次启动前退出旧 QEMU。

```bash
gdb-multiarch address_test.elf
```

```gdb
target remote localhost:1234
# 仅移动组执行下一条：
# symbol-file -o 0x80000 address_test.elf
hbreak *address_test_done
continue
info registers x0 x1 x2 pc
x/1wx $x1
```

两组均可从实际 label 地址读取 0x12345678。不要假设移动后旧地址处仍包含 label。本实验只比较地址，不解引用错误绝对地址。

## 17. 完整 Makefile

在原课堂 Makefile 基础上加入 address_test 的构建和调试目标，并为两个 raw 镜像明确提取 `.text`。本节固定地址，若改变 LOAD_ADDR 等变量，先 make clean，避免旧目标文件残留。

```makefile
CROSS_COMPILE := aarch64-linux-gnu-
CC      := $(CROSS_COMPILE)gcc
LD      := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy
OBJDUMP := $(CROSS_COMPILE)objdump
READELF := $(CROSS_COMPILE)readelf
QEMU    := qemu-system-aarch64
LOAD_ADDR := 0x40080000
MOVED_ADDR := 0x40100000
ASFLAGS := -g
QEMU_FLAGS := \
	-machine virt,gic-version=2,secure=off,virtualization=off \
	-cpu cortex-a57 -smp 1 -m 128M \
	-display none -serial none -monitor stdio
GDB_FLAGS := -S -gdb tcp:127.0.0.1:1234

.PHONY: all clean run debug debug-bin debug-moved elf disasm \
        debug-address debug-address-moved
all: boot.elf boot.bin boot.dis address_test.elf address_test.bin

%.o: %.S
	$(CC) $(ASFLAGS) -c $< -o $@

boot.elf: start.o
	$(LD) -Ttext=$(LOAD_ADDR) -e _start $< -o $@

address_test.elf: address_test.o
	$(LD) -Ttext=$(LOAD_ADDR) -e _start $< -o $@

%.bin: %.elf
	$(OBJCOPY) -O binary -j .text $< $@

%.dis: %.elf
	$(OBJDUMP) -d $< > $@

run: boot.elf
	$(QEMU) $(QEMU_FLAGS) -device loader,file=$<,cpu-num=0

debug: boot.elf
	$(QEMU) $(QEMU_FLAGS) -device loader,file=$<,cpu-num=0 $(GDB_FLAGS)

debug-bin: boot.bin
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=$<,addr=$(LOAD_ADDR),cpu-num=0,force-raw=on $(GDB_FLAGS)

debug-moved: boot.bin
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=$<,addr=$(MOVED_ADDR),cpu-num=0,force-raw=on $(GDB_FLAGS)

debug-address: address_test.bin
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=$<,addr=$(LOAD_ADDR),cpu-num=0,force-raw=on $(GDB_FLAGS)

debug-address-moved: address_test.bin
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=$<,addr=$(MOVED_ADDR),cpu-num=0,force-raw=on $(GDB_FLAGS)

elf: boot.elf
	$(READELF) -h -lW -SW $<

disasm: boot.dis
	cat $<

clean:
	rm -f start.o address_test.o boot.elf boot.bin boot.dis address_test.elf address_test.bin
```

Makefile 命令必须使用 Tab 缩进。`$<` 代表第一个依赖，`$@` 代表当前目标，`%.o: %.S` 根据文件名匹配汇编源文件。默认目标 all 同时生成两个实验的镜像。

| 命令 | 功能 |
|---|---|
| make | 构建所有镜像 |
| make elf | 查看 ELF 头、节、加载段 |
| make disasm | 查看反汇编 |
| make run | 无暂停直接运行 ELF |
| make debug | ELF 加载 + GDB |
| make debug-bin | BIN 原地址加载 + GDB |
| make debug-moved | BIN 平移加载 + GDB |
| make debug-address | 地址引用对照实验，正常组 |
| make debug-address-moved | 地址引用对照实验，平移组 |
| make clean | 清理生成文件 |

程序没有 UART 输出，正常运行也不会自行退出。Monitor 中使用 `stop`、`info registers` 查看执行结果，`quit` 退出。

## 18. GDB、Monitor 与 ELF 工具速查

### 18.1 GDB 常用命令

| 命令 | 作用 |
|---|---|
| gdb-multiarch boot.elf | 从主机 ELF 读取符号 |
| set architecture aarch64 | 设置目标体系结构 |
| target remote localhost:1234 | 连接 QEMU GDB stub |
| file boot.elf | 选择可执行文件与符号 |
| symbol-file boot.elf | 读取符号 |
| symbol-file -o 0x80000 boot.elf | 整体偏移调试符号 |
| info address _start | 查看符号地址 |
| p/x &_start | 显示入口地址 |
| p/x $pc | 十六进制显示 PC |
| info registers | 常用 CPU 寄存器 |
| info all-registers | 更多寄存器（取决于 stub） |
| info registers pc sp x0 x1 | 查看指定寄存器 |
| p/d $x2 | 十进制显示寄存器 |
| p/t $x2 | 二进制显示 |
| p/x ($cpsr >> 28) & 0xf | 提取 NZCV |
| p/d ($cpsr >> 2) & 3 | AArch64 状态下解码 EL |
| x/i $pc | 查看当前待执行指令 |
| x/10i $pc | 查看十条指令 |
| x/8bx 0x40200000 | 查看八个字节 |
| x/1gx 0x40200000 | 查看一个 64 位数据 |
| x/1wd 地址 | 查看一个 32 位有符号整数 |
| disassemble /r _start | 反汇编与原始机器码 |
| display/i $pc | 每次暂停自动显示指令 |
| display/d $x0 | 自动显示寄存器 |
| info display | 查看自动显示项目 |
| undisplay 1 | 删除编号 1 的显示项目 |
| break *boot_success | 在符号地址设置断点 |
| hbreak *地址 | 硬件断点 |
| tbreak *地址 | 临时断点 |
| info breakpoints | 查看断点 |
| disable 1 | 禁用指定断点 |
| delete 1 | 删除指定断点 |
| si | 单步一条机器指令 |
| ni | 单步，通常跨过函数调用 |
| continue | 运行到断点等停止事件 |
| Ctrl+C | 尝试中断正在运行的目标 |
| set $old_pc = $pc | 保存 GDB 便利变量 |
| set $x2 = 30 | 修改目标寄存器（谨慎） |
| monitor info mtree | 转发 Monitor 命令 |
| monitor xp /1gx 0x40200000 | 查看 Guest 物理 RAM |
| disconnect | 断开远程调试连接 |
| quit | 退出 GDB |

`x/nfu` 的 n 为重复数量、f 为显示格式、u 为单位大小；b/h/w/g 分别对应 1/2/4/8 字节。`p` 计算表达式，`x` 读取指定地址的内存。符号地址和 PC 是两个不同的观测对象。

### 18.2 Monitor 命令

| 命令 | 功能 |
|---|---|
| info mtree | 内存树、物理地址映射 |
| info qtree | 设备模型树 |
| info registers | CPU 寄存器 |
| info cpus | CPU 列表 |
| info status | 运行状态 |
| xp /1gx 0x40200000 | 物理内存读 |
| stop | 暂停 |
| cont | 继续 |
| system_reset | 复位（加载器也可能重新设置入口） |
| quit | 退出 QEMU |

### 18.3 ELF 工具（命令统一添加 aarch64-linux-gnu- 前缀）

| 命令 | 功能 |
|---|---|
| readelf -h boot.elf | ELF Header / 入口 |
| readelf -SW boot.elf | Section Header |
| readelf -lW boot.elf | Program Header / PT_LOAD |
| readelf -r address_test.o | 查看待重定位项目 |
| nm -n boot.elf | 按地址排列符号 |
| objdump -h boot.elf | 节的 VMA/LMA、大小 |
| objdump -d boot.elf | 反汇编 |
| objdump -dr address_test.o | 反汇编与重定位 |
| objdump -s -j .text address_test.elf | 查看代码节原始字节 |
| objcopy -O binary -j .text boot.elf boot.bin | 提取本实验 raw 镜像 |

## 19. 常见问题与错误排查

| 现象 | 排查 |
|---|---|
| QEMU 无输出 | 本节没有 UART，Monitor/GDB 观测是正常方式 |
| GDB 连接失败 | 检查旧实例、1234 端口、-gdb 配置 |
| PC 与入口不一致 | 检查 cpu-num、ELF e_entry、镜像加载方式 |
| SP 为零或未知 | 当前不调用 C、不使用栈，不作为失败条件 |
| GDB 显示 ?? | 检查符号文件和运行地址 |
| 断点不命中 | 是否已经进入无限循环？是否移动加载地址？ |
| BIN 体积异常大 | 检查节的 LMA 和间隙；本节只提取 .text |
| ELF 加载段不在预期 RAM | 检查默认链接脚本；下一节用自定义脚本控制 |
| CurrentEL 不为 1 | 检查 machine 的 secure/virtualization 配置及真实启动状态 |
| STR 后读值错误 | 检查 PC、X2、X4、访存宽度和内存映射 |
| Makefile missing separator | 命令行使用 Tab，不是空格 |
| 地址平移后仍成功 | 主实验代码不依赖自身固定链接位置；运行 address_test 对照 |
| 修改符号后程序仍错误 | GDB 符号偏移不能修复机器码内部绝对地址 |

## 20. 实验验收与学习进度

学习者在课程交互清单中勾选了全部 15 项（此处为自报完成，不等同于独立验证）：

- [x] 创建 02_boot_entry 实验工程
- [x] 完成 start.S 汇编源码
- [x] 使用 gcc 生成 start.o
- [x] 使用 ld 生成 boot.elf
- [x] 使用 objcopy 生成 boot.bin
- [x] 使用 readelf 验证 ELF 入口和加载段
- [x] 使用 QEMU Generic Loader 加载 ELF
- [x] 使用 GDB 验证 PC 与 _start 地址
- [x] 单步验证 X0、X1、X2 算术运算
- [x] 读取 CurrentEL 并确认异常级别
- [x] 验证 RAM 地址 0x40200000 的读写
- [x] 验证 CMP、NZCV 与成功状态 X6
- [x] 完成 BIN 文件加载实验
- [x] 理解移动加载地址后的符号偏移
- [x] 完成绝对地址与 PC 相对地址对比实验

建议保留本机 `readelf -lW`、`nm -n`、最终寄存器、两组 address_test 的输出，以便后续链接脚本实验对照。

第二章进度：02-A、02-B 讲义完成（2/10）。02-C 链接脚本为下一节；02-D 栈、02-E 数据初始化、02-F 裸机 C、02-G UART、02-H printf、02-I GDB、02-J 综合实验依次展开。

## 21. 知识总结及项目联系

```text
第一章用户态                   第二章裸机
Linux 加载 ELF                 QEMU Loader 加载 ELF
已有用户栈                     自己规划并初始化栈（02-D）
C Runtime                      自己初始化运行环境（02-E/F）
write/printf                   自己实现 UART（02-G/H）
```

本节已经建立最小裸机执行闭环。下一节使用 linker.ld 控制 ENTRY、MEMORY、SECTIONS、ALIGN、KEEP、NOLOAD、VMA/LMA 和链接器符号，确保代码、数据、BSS、栈与其他保留区域互不重叠。这些内容直接关联 U-Boot 重定位、Linux 内核入口、板级内存布局与后续工业网关驱动开发。

### 参考资料

- QEMU Generic Loader（8.0 版本文档，机制参考）：https://www.qemu.eu/doc/8.0/system/generic-loader.html
- QEMU 官方 Generic Loader 文档：https://www.qemu.org/docs/master/system/generic-loader.html
- GNU objcopy 文档：https://sourceware.org/binutils/docs/binutils/objcopy.html
- GNU ld 链接器文档：https://sourceware.org/binutils/docs/ld/
- GDB 官方手册：https://sourceware.org/gdb/current/onlinedocs/gdb.html

## 22. 思考题与面试题

1. CPU 上电后如何确定第一条指令的执行地址？
2. 为什么 CPU 不认识 _start 和 main？
3. ARM64 复位地址是否永远是零？
4. 为什么不能假设裸机启动时 SP 已初始化？
5. 为什么本次 _start 不使用 RET？
6. CurrentEL 有什么作用？
7. 为什么右移 2 位能提取当前 EL？
8. Flash 与 RAM 有何区别？
9. 链接地址、加载地址、运行地址有何区别？
10. VMA、LMA 有何区别？VMA 是否必然意味着 MMU 已开启？
11. 为什么本实验不把代码放在 RAM 基址？
12. 128 MiB RAM 从 0x40000000 开始，最后有效字节地址是多少？
13. ELF 和 BIN 有何区别？
14. e_entry 与 PT_LOAD 起始地址必须相等吗？
15. Program Header 与 Section Header 的区别？
16. 为什么本实验使用 Generic Loader 而非 -kernel？
17. cpu-num=0 有什么作用？
18. GDB 打开 ELF 是否意味着程序已经写入 RAM？
19. 为什么能用 ELF 调试对应的 BIN？
20. 移动主实验镜像后为什么可能仍成功？
21. LDR X0,=label 与 ADR X0,label 有何区别？
22. GDB symbol-file -o 是否能修复程序自身的绝对地址引用？
23. CMP 30,30 后 NZCV 是多少？
24. STR X2 与 STR W2 写入多少字节？
25. GDB x 与 Monitor xp 有什么区别？
26. 为什么本实验最后进入无限循环？
27. 为什么需要自定义链接脚本？
28. 如何验证程序真正从预定地址执行？
29. 为什么普通 objcopy -O binary 不保证输出的第一个字节是入口指令？
30. 为什么本节不要求初始化 SP，却不能直接开始调用 C 函数？

## 23. 参考答案

1. 处理器复位机制和平台配置决定复位入口，后续启动固件或加载器还可设置 PC。
2. 它们是工具链符号，CPU 只按 PC 获取机器指令。
3. 不是，复位地址取决于实现和平台配置。
4. 裸机启动环境可能未提供可用且符合 ABI 对齐要求的栈。
5. 入口不是由普通 BL 调用进入，LR 不保证保存有效返回地址。
6. 表示当前处理器异常级别；EL0 不允许直接读取该寄存器。
7. EL 字段位于 bit[3:2]。
8. Flash 通常非易失并需要专门擦写，RAM 通常用于运行时存储。
9. 分别是链接器确定的位置、镜像实际放置位置、执行时使用的地址。
10. VMA 是节的运行地址，LMA 是节的加载地址。即使 MMU 关闭，仍可使用 VMA 术语。
11. 为可能存在的 DTB 等低端 RAM 数据预留空间；必须验证实际占用范围。
12. 0x47FFFFFF，结束边界为 0x48000000（不含）。
13. ELF 包含结构化加载与入口信息、可选符号调试信息；BIN 通常为原始字节镜像。
14. 不必，入口可以位于一个加载段内部，而段还可能覆盖 ELF 头和其他内容。
15. Program Header 面向运行时加载；Section Header 面向链接和文件组织。
16. 它允许明确控制自定义镜像加载与 CPU 入口，避免依赖特定 Linux 内核启动协议。
17. 选择 CPU0 的地址空间并令加载器设置其初始 PC。
18. 不一定。通常只是读取符号与调试信息，本节实际加载由 QEMU 完成。
19. ELF 与 BIN 来自同一构建、地址对应时，ELF 符号可用于解释实际机器代码。
20. 内部分支采用 PC 相对偏移，测试数据地址独立构造，未依赖自身固定位置。
21. 本例 LDR 伪指令通过文字池获取绝对链接地址；ADR 根据 PC 相对偏移计算运行位置。
22. 不能，只改变调试器的符号地址映射。
23. N=0、Z=1、C=1、V=0，即 0x6。
24. 分别写入 8 字节、4 字节。
25. x 通过 GDB 目标接口读取内存，xp 明确读取 Guest 物理内存。
26. 当前没有操作系统退出服务或有效返回地址，循环用于保留执行状态。
27. 自主控制各节、栈、入口、保留区域及加载段布局，避免地址重叠。
28. 结合 ELF Header、nm、objdump、GDB PC 及实际内存指令验证，并在执行前后单步比较。
29. 原始镜像从所选可加载内容的最低 LMA 开始，入口可能位于其内部，也可能存在其他更低地址的节。
30. 当前纯汇编不使用栈，而普通 C 函数可能需要栈帧、寄存器保护与局部变量空间，必须先建立满足 ABI 的运行环境。
