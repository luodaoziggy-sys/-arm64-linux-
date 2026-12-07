# Chapter 02-I：QEMU System Mode 与 GDB 综合调试

> ARM64 嵌入式 Linux 工业边缘网关学习路线 · 第二章第九节
>
> 平台：Ubuntu 24.04 x86_64，QEMU virt / Cortex-A57 / 单核 / 128 MiB / GICv2 / EL1h；目标工具链 aarch64-linux-gnu-gcc 13.3、GDB multiarch 15.1、QEMU 8.2.2。
> 本讲义的 Clang/LLD 静态构建已经验证；GNU GCC、QEMU、GDB 实际运行尚待本地验证。所有运行示例均为预期，不是假造的终端记录。

## 1. 学习目标与前置知识

02-A～H 已经建立启动汇编、链接脚本、SP/DATA/BSS 初始化、基础 C 运行库、PL011 UART、kprintf 与日志系统。本节以传感器模拟数据为对象，系统学习 CPU 状态、断点、监视点、栈回溯、硬件状态、异常定位及故障注入。下一节将集成裸机网关 V0.1。

```text
构建阶段： GCC -> 对象文件 -> LD -> ELF/BIN
加载阶段： QEMU loader -> _start -> SP/DATA/BSS
执行阶段： kernel_main -> exception_init -> uart_init
           -> sensor_process_all -> debug_checkpoint
调试阶段： GDB -> 断点/寄存器/内存/监视点/栈/异常
```

## 2. User Mode 与 System Mode

```text
User Mode                         System Mode
ARM64 Linux 用户进程               ARM64 裸机 / Bootloader / Linux
        |                                   |
ARM64 libc / syscall               虚拟 CPU / RAM / UART / GIC
        |                                   |
QEMU 指令与系统调用转换             QEMU 整机模拟
        |                                   |
宿主 Linux 内核                    宿主 Linux 内核
```

| 对比 | User Mode | System Mode |
|---|---|---|
| 命令 | qemu-aarch64 | qemu-system-aarch64 |
| 对象 | 用户态进程 | 完整虚拟计算机 |
| Guest Linux 内核 | 不需要 | 可选 |
| 裸机 MMIO | 无 virt 板级映射 | 支持 |
| 特权指令、页表、异常向量 | 无完整 Guest 内核环境 | 支持 |
| GDB | 支持 | 支持 |

User Mode 例：`aarch64-linux-gnu-gcc -g -O0 -static main.c -o main; qemu-aarch64 ./main`。当前项目必须使用 System Mode 的 virt 平台，才能访问 0x09000000 的 PL011 寄存器。QEMU 并非精确硬件时序模拟器。

## 3. GDB Client、Stub 与加载过程

```text
Ubuntu Host
+------------------+         +----------------------+
| GDB Client       |<--------| boot.elf 符号/DWARF   |
+--------+---------+         +----------------------+
         | TCP 127.0.0.1:1234 / Remote Protocol
+--------v------------------------------------------+
| QEMU GDB Stub                                     |
|      CPU 寄存器   RAM   MMIO   执行/暂停控制         |
+---------------------------------------------------+
```

`-S` 暂停启动时的 Guest CPU；`-gdb tcp:127.0.0.1:1234` 开启本机调试接口；`-s` 是 `-gdb tcp::1234` 的简写，并不等于 `-S`。调试接口没有常规认证，不要暴露到外网。GDB 运行在宿主机，不是 Guest 中的程序。`target remote` 连接不会自动重新加载 ELF；本实验由 QEMU generic loader 加载 ELF 并设置 PC。每个独立实验重启 QEMU，并用同一次构建的 ELF 连接，避免旧断点、旧 RAM 和地址不匹配。

## 4. ELF、符号与调试信息

| 文件 | 用途 |
|---|---|
| boot.elf | Program Header、可加载段、符号、DWARF |
| boot.bin | 原始加载数据，无完整 ELF 符号 |
| boot.map | 链接地址、节及符号分配 |
| boot.dis | 机器指令反汇编 |

`-g` 生成调试信息；`-O0` 禁用大部分优化；`-O2` 开启优化，两者独立。`-fno-omit-frame-pointer` 不保证所有叶子函数都有帧记录。GDB 可使用 `.debug_frame`、其他 DWARF 信息、帧指针及序言分析回溯；本工程关闭普通/异步 unwind tables，链接脚本丢弃 `.eh_frame`，因此不应保证每一层都能回溯。

```bash
aarch64-linux-gnu-readelf -h -SW -lW build/O0/boot.elf
aarch64-linux-gnu-readelf --debug-dump=decodedline build/O0/boot.elf
aarch64-linux-gnu-objdump -S -d build/O0/boot.elf | less
aarch64-linux-gnu-addr2line -f -C -e build/O0/boot.elf 0x40080000
```

## 5. 工程创建与实验数据

```bash
cd ~/Embedded-Edge-Gateway/labs/02_baremetal
cp -r 08_printf 09_gdb_debug  # 目标目录应尚不存在
cd 09_gdb_debug
rm -rf build
mkdir -p debug
```

新增 boot/vectors.S、include/debug.h、debug/boot.gdb、debug/sensor.gdb；替换 kernel/main.c，修改 Makefile 和 linker.ld。附录提供全部源文件，亦可从空目录重建。

```text
struct Sensor（16 字节）
低地址 +0  | id        uint32_t |
       +4  | value      int32_t |
       +8  | threshold uint32_t |
      +12  | status    uint32_t |
高地址 +16 | 下一个 Sensor      |
```

| ID | value | threshold | status |
|---:|---:|---:|---:|
|0|253|350|0x05|
|1|261|350|0x05|
|2|248|350|0x05|
|3|385|350|0x07|
|4|270|350|0x05|
|5|264|350|0x05|
|6|412|350|0x07|
|7|257|350|0x05|

STATUS_READY=bit0，STATUS_ALARM=bit1，STATUS_VALID=bit2。正常状态 101b，报警状态 111b。负数不报警；严格大于阈值才报警。8 个结构体共 128 字节，初值存于 DATA；计数器、boot_result、fault_mode 位于 BSS。正常结果 processed_count=8、alarm_count=2、boot_result=0。

```text
_start -> kernel_main -> sensor_process_all
                           |-> sensor_update -> sensor_check
                           |-> sensor_report -> kprintf
                       -> debug_checkpoint -> 检查 fault_mode
                       -> return errors -> _start 的成功/失败循环
```

`noinline` 保留函数边界，但不会禁止尾调用或其他优化。`debug_checkpoint` 的 volatile NOP 和 memory clobber 保留实验检查点。volatile 计数器用于观察，不代表原子性或线程安全。

## 6. ARM64 最小异常捕获机制

EL1 的 VBAR_EL1 指向 2048 字节对齐的向量表，16 个入口，每个 128 字节。

| 来源 | 同步 | IRQ | FIQ | SError |
|---|---:|---:|---:|---:|
| 当前 EL，SP0 |0x000|0x080|0x100|0x180|
| 当前 EL，SPx |0x200|0x280|0x300|0x380|
| 较低 EL，AArch64 |0x400|0x480|0x500|0x580|
| 较低 EL，AArch32 |0x600|0x680|0x700|0x780|

当前 `_start` 选择 EL1h（SPSel=1），屏蔽 DAIF。SVC 是同步异常，不会因为 DAIF 屏蔽 IRQ 而消失。异常表只在 kernel_main 中调用 exception_init 后生效，无法捕获此前所有启动错误。

```text
SVC #0x42 (EL1h)
  | CPU 保存 ELR_EL1 / SPSR_EL1，设置 ESR_EL1
  v
VBAR_EL1 + 0x200
  | B exception_capture
  v
X19 = ESR_EL1
X20 = ELR_EL1
X21 = FAR_EL1（本次 SVC 无有效故障地址）
X22 = SPSR_EL1
X23 = CurrentEL
  v
exception_halt: B exception_halt
```

本捕获程序不使用栈、不调用 C、不执行 ERET；避免在栈或 UART 损坏时产生二次异常。缺点是覆盖 X19～X23、丢失原始上下文、不区分 16 个入口、不支持恢复执行。X22 在异常捕获阶段表示 SPSR，而不是启动成功标志。下一章才建立完整 trap frame。`msr VBAR_EL1,x0` 后用 `isb` 同步指令上下文。

| ARM64 | RISC-V xv6 的相近机制 | 用途 |
|---|---|---|
| VBAR_EL1 | stvec | 异常入口 |
| ESR_EL1 | scause | 异常类型及附加信息 |
| ELR_EL1 | sepc | 异常返回位置 |
| SPSR_EL1 | sstatus 的相关保存字段 | 保存状态 |
| FAR_EL1 | stval | 部分异常的附加地址 |
| ERET | SRET | 异常返回 |

链接脚本在 `.text.boot` 之后先 ALIGN(2048)，再 KEEP(.text.vectors)，新增基地址与向量表长度 ASSERT。这样不会改变 _start 的固定入口。

## 7. 构建与启动

```bash
make clean
make OPT=-O0
make undefined
make symbols | grep -E '_start|exception_|sensor_|debug_checkpoint'
make debug
```

终端二：

```bash
gdb-multiarch build/O0/boot.elf
```

```gdb
set architecture aarch64
set pagination off
set print pretty on
target remote 127.0.0.1:1234
p/x $pc
info symbol $pc
x/5i $pc
tbreak *stack_initialized
continue
p/x $sp
p/x &__stack_top
p $sp == (unsigned long)&__stack_top
p/x $sp & 0xf
```

预期 PC=0x40080000；栈初始化断点处 SP 等于链接脚本栈顶，且 16 字节对齐。刚连接时的 SP 不一定已经初始化。终端一使用 `-serial stdio -monitor none`，终端二运行 GDB；结束实验后关闭旧 QEMU，再启动新的实例。

## 8. CPU 寄存器与 PSTATE

```gdb
info registers x0 x1 x2 x29 x30 sp pc cpsr
p/x $cpsr & 0xf
p/d ($cpsr >> 2) & 3
p/x ($cpsr >> 28) & 0xf
p/d ($cpsr >> 31) & 1
p/d ($cpsr >> 30) & 1
p/d ($cpsr >> 29) & 1
p/d ($cpsr >> 28) & 1
```

X0～X7 整数/指针参数，X0 通常返回值；X8 间接结果地址等 ABI 用途；X9～X15 临时，X16/X17 调用临时，X18 平台相关；X19～X28 callee-saved；X29 常作 FP，X30 LR。

```text
PSTATE (GDB 通常显示为 cpsr，AArch64)
31 30 29 28           9 8 7 6            3 2 1 0
 N  Z  C  V           D A I F               M
```

DAIF 的 1 表示相应调试异常、SError、IRQ、FIQ 屏蔽。M[3:0]：0=EL0t，4=EL1t，5=EL1h，8=EL2t，9=EL2h，C=EL3t，D=EL3h。t 使用 SP_EL0，h 使用当前 EL 的 SP。教学示例 CPSR=0x600003C5：NZCV=0110，DAIF=1111，EL1h；不是实际运行记录。

## 9. GDB 内存检查与修改

`x/NFU address`：N 数量，F 格式（x 十六进制、d 有符号、u 无符号、t 二进制、c 字符、s 字符串、i 指令、a 地址），U 单位（b=1、h=2、w=4、g=8 字节）。

```gdb
tbreak *kernel_main
continue
p sensors[0]
ptype struct Sensor
p sizeof(struct Sensor)
x/16bx &sensors[0]
x/4wx &sensors[0]
p/x &sensors[3]
p/d (unsigned long)&sensors[3] - (unsigned long)&sensors[0]
```

```text
Sensor[0] 初始内存（小端）
+00  00 00 00 00   id = 0
+04  FD 00 00 00   value = 253
+08  5E 01 00 00   threshold = 350
+0C  00 00 00 00   status = 0
```

两个 x 命令均读取 16 字节；后者将它们解释为四个 32 位值。第三个数组成员相对第零个成员的地址差为 48 字节。`set var sensors[0].value = 500` 直接修改 Guest RAM，不是 CPU 执行了一条 C 赋值语句。独立故障实验再执行该修改，普通实验保持原值。

## 10. 断点与条件断点

`break sensor_update` 通常停在可调试源码入口，可能跳过 prologue；`break *sensor_update` 停在机器指令入口。`tbreak` 一次性断点，`hbreak` 请求硬件辅助断点。`info breakpoints` 查看编号；`disable N`、`enable N`、`delete N` 管理断点；`delete breakpoints` 清除全部。各实验重新启动 QEMU 并开启新的 GDB 会话最可靠。

实验 A（独立运行）：

```gdb
tbreak *sensor_update
continue
info registers x0 sp x29 x30
set $sensor = (struct Sensor *)$x0
p *$sensor
finish
p *$sensor
p processed_count
p alarm_count
```

预期第一个 Sensor 的 status=5，processed_count=1，alarm_count=0。`finish` 运行到当前函数返回，不是立刻跳出函数。

实验 B（重新启动）：

```gdb
break *sensor_update if ((struct Sensor *)$x0)->value >= 0 && (unsigned int)((struct Sensor *)$x0)->value > ((struct Sensor *)$x0)->threshold
continue
p *(struct Sensor *)$x0
continue
p *(struct Sensor *)$x0
```

仅在 S3、S6 暂停。也可以 `break *sensor_update if ((struct Sensor *)$x0)->id == 3`。源码断点形式 `break sensor_update if sensor->id == 3` 依赖参数在该位置可用。机器入口的条件应以 ABI 寄存器为准。

自动打印后继续：

```gdb
break *sensor_update
commands
    silent
    printf "id=%u, value=%d\n", ((struct Sensor *)$x0)->id, ((struct Sensor *)$x0)->value
    continue
end
```

这是 GDB 本身的 printf，不调用 Guest 的 kprintf。

## 11. 源码与机器指令单步

| 命令 | 作用 |
|---|---|
| s/step | 源码级进入函数 |
| n/next | 源码级跨过函数 |
| si/stepi | 执行一条机器指令 |
| ni/nexti | 机器指令级跨过调用 |
| finish | 执行至当前帧返回 |
| c/continue | 运行到下一次暂停 |

其他断点或异常仍可打断 next、finish 等操作。

```gdb
tbreak *sensor_check if (int)$x0 == 385
continue
info registers x0 x1 sp x30 pc
disassemble /r sensor_check
display/i $pc
si
# 观察 CMP / SUBS / TBZ 等实际指令与 NZCV
finish
p/d (int)$x0
```

预期参数 W0=385、W1=350，返回 W0=1。用 `(int)$x0` 只解释低 32 位，不依赖高位是否被清零。若已单步执行到函数返回之外，不要再对错误栈帧执行 finish。

## 12. Watchpoint 实验

Breakpoint 关注指令位置；Watchpoint 关注数据变化或访问。`watch expr` 值变化，`watch -l expr` 固定对应内存位置，`rwatch` 读访问，`awatch` 读或写访问。普通 watch 不保证对每次写入相同数值报告。`info breakpoints`（或 `info watchpoints`）查看。QEMU TCG System Mode 支持模拟硬件辅助监视点，实际行为需本地验证。

实验 A（新实例）：

```gdb
tbreak *kernel_main
continue
watch -l alarm_count
break *debug_checkpoint
continue
bt
info registers pc x0 x29 x30
x/8i $pc-16
continue
continue
p alarm_count
p processed_count
```

预期两次触发：S3 0->1，S6 1->2，随后 checkpoint 处 8/2。注意 alarm_count++ 发生在 processed_count++ 之前，所以触发时不应把正在报警的传感器视为已完成全部处理。暂停 PC 可能在存储指令之后，需查看前后指令。

实验 B（新实例）：

```gdb
tbreak *kernel_main
continue
watch -l sensors[3].status
break *debug_checkpoint
continue
continue
continue
```

O0 预期 0->5->7；O2 可能合并普通非 volatile 内存写入，因此不能强求两次独立状态变化。用于查找越界覆盖、状态机异常、环形缓冲区读写索引和全局变量意外改变。

## 13. 栈帧及调用回溯

```gdb
tbreak *sensor_check if (int)$x0 == 385
continue
bt
bt full
frame 0
info args
info locals
frame 1
info args
info locals
up
down
frame 0
```

预期调用关系：sensor_check <- sensor_update <- sensor_process_all <- kernel_main <- _start；最外层及优化帧不一定全部可恢复。`frame` 只切换 GDB 观察视角，不改变 CPU 执行位置。查看真实硬件寄存器时优先回到 frame 0。

本次实际 Clang O0 的 sensor_update 序言（具体地址见第 22 节）：

```asm
sub sp, sp, #0x20
stp x29, x30, [sp, #0x10]
add x29, sp, #0x10
str x0, [sp, #0x8]
```

```text
高地址   调用 sensor_update 前的 SP = S
S-8      保存 LR               <-- [FP+8]
S-16     保存旧 FP             <-- FP = S-16
S-24     sensor 指针           <-- [SP+8]
S-28     alarm（调用返回后写入） <-- [SP+4]
S-32     对齐/未使用            <-- SP
         sensor_check 再分配 16 字节（若已进入其序言）
S-36     sensor_check 返回值临时槽
S-40     value
S-44     threshold
S-48     未使用                 <-- sensor_check 的 SP
低地址
```

sensor_check 是叶子函数，本次 O0 分配 16 字节但不保存 FP/LR；进入后 X29 仍指向调用者记录。不要误认为所有函数都是 `[sp]` 保存 FP。

```gdb
info registers sp x29 x30
x/16gx $sp
x/2gx $x29
# 仅在确认 X29 指向有效标准帧记录后
set $prev_fp = *(unsigned long *)$x29
set $saved_lr = *(unsigned long *)($x29+8)
p/x $prev_fp
p/x $saved_lr
info symbol $saved_lr
x/i $saved_lr-4
```

AArch64 指令固定 4 字节；普通 BL 的 LR 指向下一条指令，但异常返回地址或非普通调用不能机械套用 LR-4。先检查地址范围和栈对齐，避免跟随已损坏的帧指针。

## 14. 栈使用量与栈水位

```text
__stack_top      +------------------+ 高地址
                 | 已使用栈         |
SP               +------------------+
                 | 未使用栈         | 栈向下增长
__stack_bottom   +------------------+
                 | BSS/其他区域     | 低地址
```

```gdb
frame 0
p/x $sp
p/d (long)((unsigned long)&__stack_top - $sp)
p/d (long)($sp - (unsigned long)&__stack_bottom)
p $sp >= (unsigned long)&__stack_bottom && $sp <= (unsigned long)&__stack_top
p/x $sp & 0xf
```

当前 SP 差值不是历史最大深度。水位实验在新实例的 `stack_initialized` 断点执行，不能覆盖正在使用的 C 栈帧：

```gdb
tbreak *stack_initialized
continue
set $p = (unsigned long)&__stack_bottom
set $end = (unsigned long)&__stack_top
while $p < $end
    set *(unsigned long long *)$p = 0xa5a5a5a5a5a5a5a5
    set $p = $p + 8
end
tbreak *debug_checkpoint
continue
set $p = (unsigned long)&__stack_bottom
while $p < $end
    if *(unsigned char *)$p != 0xa5
        loop_break
    end
    set $p = $p + 1
end
p/d $end - $p
```

64 KiB 共 8192 次 8 字节写入，通过远程协议可能较慢；字节扫描更慢。可先用大块内存转储并在宿主机分析，或按 8 字节扫描后细化。水位仅估计被写过的范围；未写入的分配空间或恰好写入 A5 的值会影响估计。本工程无 guard page，越过栈底可能损坏 BSS。

## 15. QEMU Monitor：尚待完成的硬件调试项

在 GDB 中执行（Guest 暂停时）：

```gdb
monitor info status
monitor info cpus
monitor info registers
monitor info qtree
monitor info mtree
monitor xp /4wx 0x40080000
x/4wx 0x40080000
monitor xp /1wx 0x09000018
monitor xp /1wx 0x09000030
```

`info qtree` 是设备对象树，不是 Linux DTS；`info mtree` 是内存区域树；`xp` 是物理地址，GDB x 默认通常按当前虚拟地址翻译。MMU 关闭时本实验两者通常对应。UARTFR 可检查 RXFE/TXFF；初始化完成后 UARTCR 预期 0x301。禁止随意读取 UARTDR 0x09000000，可能取走 RX FIFO 数据。`-monitor none` 关闭独立 Monitor，GDB 转发 HMP 通常仍可用；若不支持，另建本机 Unix socket：

```bash
# 仅替换现有 -monitor none 参数，确保路径不存在且为自己所有
-monitor unix:/tmp/gateway-monitor.sock,server=on,wait=off
# 另一终端（需要 socat）
socat - UNIX-CONNECT:/tmp/gateway-monitor.sock
```

在 HMP 直接输入 `info mtree`、`xp /1wx 0x09000018`，不加 monitor 前缀。也可使用 `-serial mon:stdio` 替换原串口和 monitor 参数，用 Ctrl+A C 切换串口/Monitor，Ctrl+A X 退出。不要让两个后端同时占用 stdio。

核对：RAM 0x40000000～0x47ffffff；PL011 0x09000000～0x09000fff；GICD 0x08000000；GICC 0x08010000（以实际平台映射为准）。

## 16. 故障注入一：模拟 DATA 内容破坏

从新实例开始，初始化完成后修改数据，而不是改变 DATA 初始化汇编本身。

```gdb
tbreak *kernel_main
continue
set var sensors[0].value = 500
p sensors[0]
watch -l alarm_count
break *debug_checkpoint
continue
# 预期 0->1 (S0)，继续到 S3、S6
continue
continue
continue
p processed_count
p alarm_count
p/x boot_result
p/x sensors[0].status
```

预期 8、3、0x02、0x07。继续后主程序返回错误，启动汇编进入 boot_error。真正验证 DATA 初始化可在 data_init_begin 之前对 VMA 注入值并采用 02-E 分离 LMA/VMA 实验；当前 LMA=VMA，直接修改的是运行数据，不应误称为验证复制失败。

## 17. 故障注入二：修改寄存器参数

新实例：

```gdb
tbreak *sensor_check if (int)$x0 == 385
continue
info registers x0 x1
set $x0 = 100
finish
p/d (int)$x0
p sensors[3].value
tbreak *debug_checkpoint
continue
p/x sensors[3].status
p alarm_count
p/x boot_result
```

```text
RAM: sensors[3].value = 385  ---- LDR ----> W0=385
                                              |
                                           GDB 改为100
                                              v
                                       sensor_check 返回0
RAM 中原值仍为385；status=5，alarm_count=1，boot_result=6
```

错误位 0=处理计数错误，1=报警计数错误，2=S3 或 S6 报警状态错误。修改的是一次调用的参数副本，不一定修改原始变量。实验建议使用 O0；优化版本可能利用调用间寄存器/内存状态推导，不能将调试器强行修改寄存器后的行为视为一般 C 语言语义保证。

## 18. 故障注入三：SVC 与异常定位

新实例：

```gdb
tbreak *debug_checkpoint
continue
p boot_result
p alarm_count
p processed_count
set var fault_mode = 1
tbreak *exception_trigger_instruction
break *exception_halt
continue
set $svc_pc = $pc
x/i $pc
p/x &exception_vectors
# 额外设置向量入口断点，避免依赖单步是否恰好停在入口
set $vec = (unsigned long)&exception_vectors
tbreak *($vec+0x200)
continue
# 此处预期 PC = vector + 0x200
p/x $pc
x/i $pc
continue
info registers x19 x20 x21 x22 x23
```

也可以在 SVC 前使用 si 观察跳转；若已经停在 exception_halt，直接检查寄存器，不要再 continue 到无限循环。预期 X19=0x56000042，X20=svc_pc+4，X23=4（CurrentEL 编码为 EL1<<2），X22 低模式位为5；X21 对 SVC 无有效故障地址，不应假定为零。

```text
ESR_EL1 低32位
[31:26] EC | [25] IL | [24:0] ISS
 0x15          1          0x42
(0x15<<26) | (1<<25) | 0x42 = 0x56000042
```

```gdb
set $esr = $x19
p/x ($esr >> 26) & 0x3f
p/d ($esr >> 25) & 1
p/x $esr & 0x1ffffff
p/x $esr & 0xffff
p/d $x20 - $svc_pc
x/i $x20-4
p/x $x22 & 0xf
p/d ($x23 >> 2) & 3
```

| EC | 含义 |
|---|---|
|0x00|Unknown reason|
|0x15|AArch64 SVC|
|0x20|Instruction Abort from lower EL|
|0x21|Instruction Abort from current EL|
|0x22|PC alignment fault|
|0x24|Data Abort from lower EL|
|0x25|Data Abort from current EL|
|0x26|SP alignment fault|
|0x3c|AArch64 BRK|

Data Abort 的 ISS 低6位 DFSC 描述故障类别，WnR 位6 在适用条件下区分读写，FAR 有效性需看相应字段。示例 0x96000004 是当前 EL Data Abort 的教学编码，不能宣称本实验实际产生该值。ESR 的高位还有依架构扩展而定的字段，本节只分析 Cortex-A57 实验相关低32位。SVC 的 ELR 指向下一条指令；Data Abort 等可能指向故障指令，不能通用减4。当前不执行 ERET。boot_result=0 只是此前传感器自测通过。

## 19. 调试自动化与 QEMU 日志

附录提供 boot.gdb（停在 kernel_main）和 sensor.gdb（自动打印八个传感器，停在 checkpoint 并判断 PASS/FAIL）。每次分别启动 `make debug`，再执行：

```bash
gdb-multiarch -x debug/boot.gdb build/O0/boot.elf
# 新 QEMU 实例
gdb-multiarch -x debug/sensor.gdb build/O0/boot.elf
```

脚本中的 `commands ... end` 是断点命令列表；`silent` 抑制默认断点提示；`continue` 之后的命令不会继续执行，故应放在最后。检查脚本不是完整 CI，不自动判断所有故障模式或退出码。

```bash
qemu-system-aarch64 -d help
# 在 QEMU_FLAGS 或直接启动命令中追加
-d int,guest_errors,unimp -D build/qemu.log
# 另一终端
 tail -f build/qemu.log
```

`int` 记录异常/中断，`guest_errors` 记录部分非法访问，`unimp` 未实现模拟行为，`in_asm` 翻译块指令，`cpu` CPU 状态。in_asm 并非每条指令逐次执行日志；日志可能很大。优先 int,guest_errors。

## 20. O0/O2 调试对照

```bash
make OPT=-O0
make OPT=-O2
aarch64-linux-gnu-objdump -d --disassemble=sensor_check build/O0/boot.elf
aarch64-linux-gnu-objdump -d --disassemble=sensor_check build/O2/boot.elf
make debug OPT=-O2
# 另一个终端必须加载 O2 ELF
 gdb-multiarch build/O2/boot.elf
```

O0 局部变量可能在栈中；O2 可能直接在寄存器中计算、内联、尾调用、重排、合并写入。`optimized out` 表示当前调试位置无法恢复变量，不等于程序错误。建议首先 O0 调试，再 O2 检查优化后机器行为；不要用 O0 ELF 调试 O2 镜像。noinline 不禁止尾调用，必要时单独试验 `-fno-optimize-sibling-calls`，但须清理重建。

## 21. 工程排错流程与命令速查

```text
程序无响应 -> Ctrl+C（GDB 终端）
 -> PC / info symbol / x/i / bt
 -> SP 范围、对齐、FP/LR
 -> MMIO 状态和地址映射
 -> 若捕获异常，检查 ESR/ELR/SPSR/FAR
 -> addr2line / objdump / 源码定位
```

| 情况 | 处理 |
|---|---|
| 未进入 kernel_main | 检查 _start、CurrentEL、SP、DATA/BSS |
| boot_success 无限循环 | 正常设计，检查 X20=0、X22=1 |
| boot_error | 检查是否早期 EL 错误或 kernel_main 非零返回；入口断点处 X22 尚未清零 |
| uart_getc/putc 卡住 | 检查 UARTFR 与串口后端，区分正常等待与故障 |
| exception_halt | 读取 X19～X23，按异常类别解释 |
| PC 跑飞 | 检查 LR、保存的返回地址、栈越界 |
| 无符号/断点地址不对 | 检查 ELF 与运行镜像是否一致 |
| watch 无触发 | 检查起始位置、旧断点、变量是否已改、优化是否合并写入 |
| Monitor 不可用 | 使用独立本机 HMP socket 或复用终端 |

| 命令 | 作用 |
|---|---|
| info registers / p/x $pc | 检查 CPU 状态 |
| p variable / ptype / p sizeof(type) | 查看变量、类型、大小 |
| x/16bx / x/4wx / x/8gx | 字节、32位字、64位字 |
| x/s / x/8i | 字符串、汇编 |
| set var x=100 / set $x0=100 | 修改 RAM 中变量或寄存器 |
| break / tbreak / hbreak | 普通、临时、硬件辅助断点 |
| watch -l / rwatch / awatch | 值变化、读取、访问监视 |
| info breakpoints / delete N | 管理断点 |
| si / ni / s / n / finish / c | 执行控制 |
| bt / bt full / frame N / up / down | 调用栈检查 |
| info args / info locals | 参数与局部变量 |
| info symbol address / info line *address | 地址解析 |
| disassemble /r / display/i $pc | 机器码、当前指令 |
| monitor info mtree / info qtree | 物理映射、设备对象 |
| monitor xp /1wx addr | 物理地址读取 |
| source file.gdb | 执行调试脚本 |
| nm -u / readelf -lW / objdump -dr | 链接及二进制检查 |

## 22. 实际静态构建结果（Clang/LLD）

在当前容器使用 Clang `--target=aarch64-none-elf` 与 LLD 对附录完整工程分别编译 O0/O2；GCC 专用 `-fno-tree-loop-distribute-patterns` 未用于 Clang。没有 QEMU、GNU ARM64 GCC、GDB multiarch，故未执行真实 Guest 或 GDB 脚本。

| 项目 | O0 | O2 |
|---|---:|---:|
| text (size 统计) |11041 B|8601 B|
| data |128 B|128 B|
| bss 含栈 |65552 B|65552 B|
| BIN |12416 B|12416 B|
| 未解析符号 |0|0|
| 入口 |0x40080000|0x40080000|

text 减少约 22.1%，BIN 因 DATA 对齐到相同地址而保持不变。向量表长度与对齐链接断言均通过。

| 符号 | O0 | O2 |
|---|---|---|
| _start |0x40080000|0x40080000|
| exception_vectors |0x40080800|0x40080800|
| exception_vectors_end |0x40081000|0x40081000|
| sensor_check |0x40081000|0x40081000|
| sensor_update |0x40081048|0x40081010|
| debug_checkpoint |0x40081170|0x40081120|
| exception_trigger_instruction |0x40082a10|0x40082088|
| exception_halt |0x40082a2c|0x400820a4|
| sensors |0x40083000|0x40083000|
| __stack_bottom |0x40083090|0x40083090|
| __stack_top |0x40093090|0x40093090|

```text
本次 O0 地址布局（不按比例）
0x40093090  stack top
            64 KiB stack (NOLOAD)
0x40083090  stack bottom / BSS end
            fault_mode、boot_result、processed_count、alarm_count
0x40083080  BSS start / DATA end
            sensors[8] = 128 B
0x40083000  DATA start = LMA
            .rodata / .text 其余部分及对齐间隙
0x40081000  vector end / sensor_check
            16 * 128 B vector entries
0x40080800  vector start (EL1h Sync = 0x40080a00)
            boot code / alignment
0x40080000  _start
```

本次 O0 反汇编 0x40080a00 的 B 指向 exception_capture 0x40082a18；O0 SVC 的理论 ELR=0x40082a14，O2 为0x4008208c。这些是由实际 ELF 静态地址推导的预期，不是运行时采样。O0 alarm_count=0x40083080，processed_count=0x40083084，boot_result=0x40083088，fault_mode=0x4008308c；用户 GNU 构建地址可不同。

实际 O2 sensor_check：

```asm
40081000: cmp  w0, #0
40081004: ccmp w0, w1, #0, ge
40081008: cset w0, hi
4008100c: ret
```

CMP 判断 value 是否非负；CCMP 在 GE 条件成立时比较 value 和 threshold，否则将 NZCV 设置为0（C=0）；CSET HI 在 C=1 且 Z=0 时返回1。因此负数返回0、非负数严格超过阈值返回1。O0 则先用 TBZ 测试 bit31，再 SUBS 和 CSET；具体如下：

```asm
sub sp, sp, #0x10
str w0, [sp,#8]
str w1, [sp,#4]
ldr w8, [sp,#8]
tbz w8, #31, <nonnegative>
# 负数路径写入0
# 非负数路径：
ldr w8, [sp,#8]
ldr w9, [sp,#4]
subs w8, w8, w9
cset w8, hi
# 保存结果、加载 W0、恢复 SP、RET
```

## 23. 正常与故障预期结果

| 实验 | processed_count | alarm_count | boot_result | 最终状态 |
|---|---:|---:|---:|---|
| 正常 |8|2|0x00|boot_success|
| S0 value=500 |8|3|0x02|boot_error|
| S3 W0=100 |8|1|0x06|boot_error|
| SVC |8|2|0x00|exception_halt|

正常 UART 输出预期：

```text
[INFO] ARM64 Debug Lab started
[INFO] Sensor count = 8
Sensor 0: value=253 threshold=350 status=0x05
Sensor 1: value=261 threshold=350 status=0x05
Sensor 2: value=248 threshold=350 status=0x05
Sensor 3: value=385 threshold=350 status=0x07
Sensor 4: value=270 threshold=350 status=0x05
Sensor 5: value=264 threshold=350 status=0x05
Sensor 6: value=412 threshold=350 status=0x07
Sensor 7: value=257 threshold=350 status=0x05

Processed: 8
Alarms: 2
Boot result: 0x00000000
[INFO] Self-test passed
```

## 24. 与 xv6 及工业网关的关系

调试 xv6 的 scheduler、swtch、kalloc、usertrap 等方式可迁移到 ARM64：检查寄存器、帧链、异常原因、锁和队列变量。后续 Linux 可在 start_kernel 等实际符号处设断点，使用 Watchpoint 查找驱动索引覆盖，Monitor 检查 MMIO，ESR/ELR 定位异常。Linux 开启 MMU 后需区分物理/虚拟地址；KASLR、模块动态地址与符号加载也需要额外处理。当前仍为裸机模拟传感器，不代表已完成真实工业采集。

## 25. 完整工程源代码

以下 17 个文件构成完整工程；保留上一节的 UART 与格式化库。新增向量表结束符号、大小断言和 Sensor 大小断言；GDB 脚本 PASS 同时核对计数与错误码。源文件为整理版，功能与课堂一致。

```text
09_gdb_debug/
├── boot/{start.S,vectors.S}
├── drivers/uart.c
├── kernel/main.c
├── lib/{memory.c,string.c,printf.c}
├── include/{runtime.h,mmio.h,uart.h,kprintf.h,log.h,debug.h}
├── debug/{boot.gdb,sensor.gdb}
├── linker.ld
└── Makefile
```

### 25.1 `boot/start.S`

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

### 25.2 `boot/vectors.S`

```asm
.section .text.vectors,"ax"
.balign 2048
.global exception_vectors
exception_vectors:
    .rept 16
        b exception_capture
        .balign 128
    .endr
.global exception_vectors_end
exception_vectors_end:

.section .text,"ax"
.balign 4
.global exception_init
.type exception_init,%function
exception_init:
    ldr x0, =exception_vectors
    msr VBAR_EL1, x0
    isb
    ret
.size exception_init, .-exception_init

.global trigger_sync_exception
.type trigger_sync_exception,%function
trigger_sync_exception:
.global exception_trigger_instruction
exception_trigger_instruction:
    svc #0x42
    ret
.size trigger_sync_exception, .-trigger_sync_exception

.global exception_capture
.type exception_capture,%function
exception_capture:
    mrs x19, ESR_EL1
    mrs x20, ELR_EL1
    mrs x21, FAR_EL1
    mrs x22, SPSR_EL1
    mrs x23, CurrentEL
.global exception_halt
exception_halt:
    b exception_halt
.size exception_capture, .-exception_capture
.ltorg
.section .note.GNU-stack,"",%progbits
```

### 25.3 `linker.ld`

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
        . = ALIGN(2048);
        KEEP(*(.text.vectors))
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
    ASSERT((exception_vectors & 0x7ff) == 0, "Vector alignment error")
    ASSERT(exception_vectors_end - exception_vectors == 2048, "Vector size error")
    ASSERT(__image_end <= __ram_end, "Image exceeds RAM")
    ASSERT((__stack_top & 15) == 0, "Stack top is not aligned")
    ASSERT(__data_load_start == __data_start, "Unexpected split DATA address")
}
```

### 25.4 `include/runtime.h`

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

### 25.5 `lib/memory.c`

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

### 25.6 `lib/string.c`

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

### 25.7 `include/mmio.h`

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

### 25.8 `include/uart.h`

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

### 25.9 `drivers/uart.c`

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

### 25.10 `include/kprintf.h`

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

### 25.11 `lib/printf.c`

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

### 25.12 `include/log.h`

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

### 25.13 `include/debug.h`

```c
#ifndef DEBUG_H
#define DEBUG_H
#include <stdint.h>
#define SENSOR_COUNT 8
#define STATUS_READY (1U << 0)
#define STATUS_ALARM (1U << 1)
#define STATUS_VALID (1U << 2)
struct Sensor {
    uint32_t id;
    int32_t value;
    uint32_t threshold;
    uint32_t status;
};
extern volatile uint32_t processed_count, alarm_count, boot_result, fault_mode;
extern struct Sensor sensors[SENSOR_COUNT];
void exception_init(void);
void trigger_sync_exception(void);
#endif
```

### 25.14 `kernel/main.c`

```c
#include <stddef.h>
#include "debug.h"
#include "uart.h"
#include "kprintf.h"
#include "log.h"

volatile uint32_t processed_count;
volatile uint32_t alarm_count;
volatile uint32_t boot_result;
volatile uint32_t fault_mode;
struct Sensor sensors[SENSOR_COUNT] = {
    {0,253,350,0}, {1,261,350,0}, {2,248,350,0}, {3,385,350,0},
    {4,270,350,0}, {5,264,350,0}, {6,412,350,0}, {7,257,350,0}
};
_Static_assert(sizeof(struct Sensor) == 16, "Unexpected Sensor layout");

__attribute__((noinline))
int sensor_check(int32_t value, uint32_t threshold)
{
    if (value < 0) return 0;
    return (uint32_t)value > threshold;
}

__attribute__((noinline))
void sensor_update(struct Sensor *sensor)
{
    sensor->status = STATUS_READY | STATUS_VALID;
    int alarm = sensor_check(sensor->value, sensor->threshold);
    if (alarm) {
        sensor->status |= STATUS_ALARM;
        alarm_count++;
    }
    processed_count++;
}

__attribute__((noinline))
void sensor_report(const struct Sensor *sensor)
{
    kprintf("Sensor %u: value=%d threshold=%u status=0x%02X\n",
            (unsigned int)sensor->id, (int)sensor->value,
            (unsigned int)sensor->threshold, (unsigned int)sensor->status);
}

__attribute__((noinline))
void sensor_process_all(void)
{
    for (size_t i = 0; i < SENSOR_COUNT; i++) {
        sensor_update(&sensors[i]);
        sensor_report(&sensors[i]);
    }
}

__attribute__((noinline))
void debug_checkpoint(void)
{
    __asm__ volatile("nop" ::: "memory");
}

uint32_t kernel_main(void)
{
    exception_init();
    uart_init();
    LOG_INFO("ARM64 Debug Lab started");
    LOG_INFO("Sensor count = %u", (unsigned int)SENSOR_COUNT);
    sensor_process_all();
    kprintf("\nProcessed: %u\n", (unsigned int)processed_count);
    kprintf("Alarms: %u\n", (unsigned int)alarm_count);
    uint32_t errors = 0;
    if (processed_count != SENSOR_COUNT) errors |= 1U << 0;
    if (alarm_count != 2) errors |= 1U << 1;
    if (sensors[3].status != 0x07 || sensors[6].status != 0x07)
        errors |= 1U << 2;
    boot_result = errors;
    kprintf("Boot result: 0x%08X\n", (unsigned int)boot_result);
    debug_checkpoint();
    if (fault_mode == 1) trigger_sync_exception();
    if (errors != 0) LOG_ERROR("Self-test failed");
    else LOG_INFO("Self-test passed");
    uart_flush();
    return errors;
}
```

### 25.15 `Makefile`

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
ASM_SRCS := boot/start.S boot/vectors.S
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

### 25.16 `debug/boot.gdb`

```gdb
set architecture aarch64
set pagination off
set print pretty on
target remote 127.0.0.1:1234
printf "\n===== ARM64 Boot Debug =====\n"
printf "Initial PC = 0x%lx\n", $pc
x/4i $pc
tbreak *stack_initialized
continue
printf "\n===== Stack Initialized =====\n"
printf "SP = 0x%lx\n", $sp
p/x &__stack_top
p $sp == (unsigned long)&__stack_top
p/x $sp & 0xf
tbreak *kernel_main
continue
printf "\n===== Enter kernel_main =====\n"
p/x $pc
p processed_count
p alarm_count
p boot_result
p sensors[0]
```

### 25.17 `debug/sensor.gdb`

```gdb
set architecture aarch64
set pagination off
set print pretty on
target remote 127.0.0.1:1234
break *sensor_update
commands
    silent
    printf "Sensor ID=%u, Value=%d\n", ((struct Sensor *)$x0)->id, ((struct Sensor *)$x0)->value
    continue
end
break *debug_checkpoint
commands
    silent
    printf "\n===== Sensor Test Result =====\n"
    printf "Processed = %u\n", processed_count
    printf "Alarms = %u\n", alarm_count
    printf "Boot result = 0x%x\n", boot_result
    if boot_result == 0 && processed_count == 8 && alarm_count == 2
        printf "PASS\n"
    else
        printf "FAIL\n"
    end
end
continue
```

## 26. 实验验收清单

课程界面显示用户已勾选 26/27 项，仅 Monitor 硬件调试未勾选；这是自报进度，不代表已取得独立运行证据。以下保留原验收项目，供重新验证。

- [ ] 理解 QEMU User Mode 与 System Mode
- [ ] 理解 GDB Client 与 GDB Stub
- [ ] 理解 ELF、BIN、DWARF
- [ ] 创建 09_gdb_debug 工程
- [ ] 完成 debug.h 与 main.c
- [ ] 完成 vectors.S
- [ ] 修改链接脚本和 Makefile
- [ ] 构建 O0/O2 ELF
- [ ] 验证入口 PC 与 SP
- [ ] 解析 CPSR、NZCV、EL
- [ ] 检查 Sensor 内存布局
- [ ] 验证数组地址间隔
- [ ] 函数入口断点
- [ ] 条件断点
- [ ] alarm_count Watchpoint
- [ ] status Watchpoint
- [ ] bt 调用链
- [ ] 手动观察 FP、LR、SP
- [ ] 栈使用量与水位
- [ ] Monitor 设备及内存映射（当前未勾选）
- [ ] S0 数据故障注入
- [ ] S3 参数故障注入
- [ ] SVC 同步异常
- [ ] ESR/ELR/SPSR 解析
- [ ] O0/O2 反汇编对照
- [ ] 两个 GDB 脚本
- [ ] 正常 boot_result=0

## 27. 参考资料与下一节

- QEMU 8.2 文档：<https://www.qemu.org/docs/8.2/system/gdb.html>、<https://www.qemu.org/docs/8.2/system/monitor.html>
- GNU GDB 手册：<https://sourceware.org/gdb/current/onlinedocs/gdb.html/>
- Arm AAPCS64：<https://github.com/ARM-software/abi-aa/tree/main/aapcs64>
- Arm Architecture Reference Manual：<https://developer.arm.com/documentation/ddi0487/latest/>

第二章理论及讲义进度 9/10（90%）。下一节 02-J 将集成 Edge Gateway Bare-Metal V0.1：启动、异常捕获、UART、日志、模拟传感器、阈值报警、串口命令解析（help/version/status/sensor/threshold/stats）。

## 28. 思考题与面试题

1. QEMU User Mode 和 System Mode 有何区别？
2. 为什么裸机 UART 驱动需要合适的整机平台？
3. GDB Client 与 Stub 分别负责什么？
4. -S 与 -gdb 有何区别？
5. 为什么 GDB 加载 ELF 而不是 BIN？
6. -g 与 -O0 的区别？
7. O2 能否调试？
8. break function 和 break *function 区别？
9. si 与 ni 区别？
10. step 与 next 区别？
11. 什么是条件断点？
12. Watchpoint 与 Breakpoint 区别？
13. watch、rwatch、awatch 区别？
14. 如何定位全局变量被意外修改？
15. 如何检查前两个整数参数？
16. 如何检查结构体内存？
17. x/16bx 与 x/4wx 区别？
18. 为什么修改参数寄存器不一定改变原始变量？
19. GDB 如何回溯调用链？
20. X29 和 X30 的用途？
21. 如何计算当前栈使用量？
22. 栈水位线是什么？有什么局限？
23. GDB x 与 Monitor xp 区别？
24. info mtree 与 info qtree 用途？
25. 为什么不能随意读 MMIO？
26. VBAR_EL1 的作用？
27. 为什么向量表需要 2048 字节对齐？
28. ESR/ELR/FAR/SPSR 各自的用途？
29. SVC 会产生什么异常？
30. 为什么 SVC 的 ELR 指向下一条指令？
31. FAR 对所有异常都有效吗？
32. 为什么最小异常捕获不调用 kprintf？
33. 为什么 O2 变量显示 optimized out？
34. 如何通过 addr2line 定位源码？
35. 裸机没有串口输出如何排查？
36. 如何用 GDB 脚本自动调试？
37. 为什么 O2 的 status 监视点可能只触发一次？
38. CCMP 在本次 O2 反汇编中如何保证负数不报警？
39. 为什么 SVC 后 boot_result=0 不能说明系统正常返回？
40. 本节三种故障实验预期分别是什么？

## 29. 参考答案

1. User Mode 模拟用户指令及系统调用转换；System Mode 模拟完整硬件平台，可运行裸机和独立 Guest 内核。
2. UART 驱动需要对应的 MMIO 映射和设备模型；普通用户模式不提供 virt PL011。
3. Client 提供用户操作和符号解析；Stub 接收调试请求、读写 CPU/内存并控制执行。
4. -S 暂停启动的 Guest；-gdb 开启远程调试接口，二者独立。
5. ELF 包含符号和 DWARF，BIN 通常只有原始加载字节。
6. -g 生成调试信息，-O0 禁用大部分优化。
7. 可以，-g 与优化级别独立，但源码映射和变量位置可能复杂。
8. 前者通常定位可调试源码入口，后者定位函数第一条机器指令。
9. si 执行单条指令，ni 通常跨过调用；其他断点仍能打断。
10. step 通常进入子函数，next 通常跨过子函数。
11. 只有条件表达式满足时暂停的断点。
12. 前者关注指令位置，后者关注数据值变化或访问。
13. watch 值变化，rwatch 读访问，awatch 读或写访问；目标需支持相关能力。
14. watch -l 变量，触发后结合 bt、PC 附近反汇编定位写入者。
15. 在机器入口检查 X0、X1；32 位整数解释低 32 位。
16. p object、ptype、x/16bx &object 等，结合字节序和成员偏移。
17. 都读 16 字节，前者显示 16 个单字节，后者显示 4 个 32 位值。
18. 寄存器参数可能只是从 RAM 加载的副本。
19. DWARF、帧记录、保存的 LR、函数序言分析等；不保证所有帧可恢复。
20. X29 常用 FP，X30 为 LR；叶子函数可能不建立帧记录。
21. 栈顶减当前 SP，同时检查 SP 范围和对齐。
22. 用固定值预填栈并检查覆盖范围估算历史写入深度；不能证明真实最大 SP 深度。
23. x 默认通常使用当前虚拟地址环境；xp 直接访问物理地址。
24. mtree 查看物理内存区域，qtree 查看 QEMU 设备对象树。
25. 寄存器可能有 FIFO 出队、读取清除等副作用。
26. 指向 EL1 异常向量表基地址。
27. 架构规定 16 个固定 128 字节入口，基地址须 2 KiB 对齐。
28. ESR 异常类别与信息，ELR 返回地址，FAR 特定异常地址，SPSR 异常前保存状态。
29. AArch64 SVC 同步异常，EC=0x15。
30. SVC 的架构异常返回语义指定后继指令；不能推广到所有异常。
31. 不是，仅部分异常且地址有效性满足时才有意义。
32. 避免依赖可能损坏的栈、C 环境或 UART，减少二次异常覆盖证据的风险。
33. 优化可能消除变量、合并计算或令其位置无法恢复。
34. aarch64-linux-gnu-addr2line -f -C -e boot.elf 地址。
35. PC、入口、异常级别、SP、DATA/BSS、UART 初始化与 MMIO 依次检查；确认串口后端及异常状态。
36. 保存 .gdb 命令，通过 gdb-multiarch -x script.gdb boot.elf 加载，断点 commands 可自动打印和继续。
37. 普通非 volatile 的连续写入可能被合并，O2 不保证中间状态真实写入 RAM。
38. CMP 判断非负；CCMP 仅在 GE 时比较阈值，否则 NZCV=0，HI 条件不成立。
39. boot_result 仅表示异常前的自测结果，异常捕获停止且不执行 ERET。
40. S0 改500：报警3、错误0x02；S3 参数改100：报警1、错误0x06；SVC：此前自测0，随后 exception_halt，预期 ESR=0x56000042。
