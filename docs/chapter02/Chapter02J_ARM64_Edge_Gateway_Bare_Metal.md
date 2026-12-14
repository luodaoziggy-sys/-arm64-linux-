# Chapter 02-J：综合实验——第一个 ARM64 裸机系统

**项目：Edge Gateway Bare-Metal V0.1** | 第二章结课讲义

本节整合 02-A～02-I，重点是模块化 C 软件设计、传感器服务、串口命令解析和系统验收。前面已掌握的 UART、链接脚本与 printf 原理不再重复展开，但附录提供完整可独立构建的工程源码。

> 验证范围：本文源码已通过 Clang/LLD AArch64 O0/O2 静态构建，以及宿主机模拟 UART 的功能测试。实际 GNU 交叉 GCC、QEMU、GDB 环境不可用，目标机运行和调试输出均为预期结果。尚未获取用户的实际运行日志。

## 1. 学习目标与项目范围

- 整合启动、运行库、异常捕获、UART、日志与应用层。
- 使用 static 与 const 维护模块边界，统一更新采样、阈值、统计量和报警位图。
- 使用固定容量缓冲区、原地分割、argc/argv 和函数指针命令表实现 Shell。
- 正确处理整数转换溢出、负数、INT32_MIN、输入过长及非法参数。
- 使用 GDB 定位启动故障、观察参数指针、间接跳转和 Watchpoint。

本版本仅为裸机原型：单核、轮询 UART、模拟采样、公共阈值、静态内存；不包含 Linux、真实设备采集、周期定时任务、网络、并发、持久化或异常恢复。

## 2. 系统架构与启动流程

```text
应用层     app/shell.c → app/command.c
                     ↓
服务层     services/sensor.c（采样、统计、报警）
                     ↓（日志/输出）
运行库     lib/printf.c、memory.c、string.c、log.h
                     ↓
驱动层     drivers/uart.c → mmio.h
                     ↓
硬件层     Cortex-A57 / RAM / PL011 / GICv2

启动层     start.S + linker.ld + vectors.S
           建立运行环境后交给 kernel_main，并非每次调用都经过启动层。
```

```text
QEMU ELF Loader → _start（检查 EL1）→ DAIFSet、SPSel、SP
 → DATA/BSS 初始化 → kernel_main → exception_init → uart_init
 → 运行库自测、sensor_init、自测
             ├─失败：gateway_state=2 → 返回 errors → boot_error
             └─成功：gateway_state=1 → gateway_ready_checkpoint
                      → shell_run → 无限循环
```

正常路径不会到达 boot_success。当前异常捕获只将 ESR/ELR/FAR/SPSR/CurrentEL 存入 X19～X23 后停机，不执行 ERET。向量表在 C 入口后才初始化，无法捕获之前所有启动故障。

## 3. 工程建立与构建

```bash
cd ~/Embedded-Edge-Gateway/labs/02_baremetal
cp -r 09_gdb_debug 10_edge_gateway
cd 10_edge_gateway
rm -rf build
mkdir -p app services debug
rm -f include/debug.h debug/boot.gdb debug/sensor.gdb
```

首次创建时执行；若目录已存在，先检查内容，避免 cp 产生嵌套目录或覆盖已修改源码。完整文件见附录，也可从附带源码包独立解压构建。

```text
10_edge_gateway/
├── boot/{start.S,vectors.S}
├── drivers/uart.c
├── kernel/main.c
├── services/sensor.c
├── app/{shell.c,command.c}
├── lib/{memory.c,string.c,printf.c}
├── include/{runtime.h,mmio.h,uart.h,kprintf.h,log.h,
│            exception.h,sensor.h,shell.h,command.h}
├── debug/gateway.gdb
├── linker.ld
└── Makefile
```

共 22 个目标工程文件（8 个 C、2 个汇编、9 个头文件、1 个 GDB 脚本、链接脚本和 Makefile）。新增模块只需加入 C_SRCS，原通配编译规则会自动建立对象目录。

```bash
make clean
make OPT=-O0
make undefined OPT=-O0
make size OPT=-O0
make symbols OPT=-O0
make run OPT=-O0
```

QEMU 配置沿用 `virt,gic-version=2,secure=off,virtualization=off`，Cortex-A57、单核、128 MiB RAM。RAM 0x40000000～0x48000000（末地址不包含），入口固定 0x40080000，UART 0x09000000，栈 64 KiB。`-device loader,file=build/O0/boot.elf,cpu-num=0` 加载 ELF 并设置 PC。`-serial stdio -monitor none` 下通常 Ctrl+C 可终止 QEMU；若改用 `-serial mon:stdio`，可用 Ctrl+A X 退出复用终端。不要混用不同优化版本的 ELF 和 GDB 符号。

## 4. 传感器结构与状态位

```c
struct Sensor { uint32_t id; int32_t value; uint32_t status; };
```

```text
偏移 +0    +4      +8       +12
     [id  ][value ][status ]  下一对象
       4B    4B      4B
```

8 个对象共 96 B。与 02-I 不同，阈值是模块公共配置而非每个传感器的成员。READY=bit0、ALARM=bit1、VALID=bit2。正常 0x05，报警 0x07。

| ID | 默认采样 | 阈值 | 状态 |
|---:|---:|---:|---|
|0|253|350|0x05|
|1|261|350|0x05|
|2|248|350|0x05|
|3|385|350|0x07|
|4|270|350|0x05|
|5|264|350|0x05|
|6|412|350|0x07|
|7|257|350|0x05|

报警位图按传感器编号设置位：`(1U<<3)|(1U<<6)=0x48=01001000`。位图与每个传感器的 status 是不同对象，不能混淆。

## 5. 模块封装与统计计算

`sensors`、`stats`、`threshold` 都是文件级 static，外部不能直接通过链接名称访问。`sensor_get()` 和 `sensor_get_stats()` 返回 const 视图，不是独立副本。GDB 仍可通过 DWARF 查找 static 对象。

```text
sensor_set_value / sensor_set_threshold
  → 验证范围 → 更新模块内部状态 → sensor_scan
      → 清零 sum、alarm_count、bitmap
      → 遍历数组、更新 min/max/sum
      → 清除旧 ALARM，再按新阈值设置
      → 计算平均值
```

报警条件为 `value >= 0 && (uint32_t)value > threshold`，严格大于；负数是有效采样但不触发上限报警。先判断非负可避免隐式无符号转换引起错误。阈值范围 0～INT32_MAX；采样允许完整 int32_t 范围。ID 仅 0～7。

默认结果：count=8，sum=2350，average=293，min=248，max=412，range=164，alarm_count=2，bitmap=0x48。整数除法向零截断。sum 用 int64_t，极差也必须在减法前转换为 int64_t；最大极差为 4294967295。

AArch64 LP64 下 SensorStats 通常 40 B：count +0，padding +4，sum +8，average +16，min +20，max +24，alarm_count +28，alarm_bitmap +32，尾部 padding +36。通过 `ptype /o struct SensorStats` 检查实际布局。

全量重算 O(N)，对 8 个传感器简单可靠，不需要维护复杂增量状态。本设计要求先 sensor_init，再调用其他服务；并非线程安全，不适用于未经同步的 IRQ/多核并发修改。

## 6. Shell 的分层与行缓冲区

```text
UART RX → shell_readline → shell_split → command_execute
 → cmd_sample / cmd_threshold → sensor 服务 → kprintf → UART TX
```

Shell 负责字节接收和参数分割，Command 负责语义解释，Sensor 负责状态更新。没有 fork/exec，没有进程或文件系统。

行缓冲区容量 128，最多 127 个可打印字符，保留 NUL。退格 0x08/0x7f 删除最后一个字符，输出 `\b \b` 擦除终端显示；Tab 转为空格。CR 或 LF 结束一行；CR 后通过 static skip_lf 忽略下一字节如果是 LF。超长命令整行丢弃，不允许截断后误执行，溢出后退格也不会恢复本行。其他控制字符被忽略，但本版本不解析 ANSI 转义序列，方向键并不保证正确工作。

```text
接收字节 → 是否 CR/LF？──是→结束（溢出则报错）
                 否 ↓
         是否已经溢出？──是→丢弃
                 否 ↓
         退格 / Tab / ASCII 检查
                 ↓
         len >= size-1？──是→标记溢出
                 否 ↓
         line[len++]=c; line[len]='\0'; 回显
```

## 7. 原地分割与指针数组

示例 `sample 3 500`：12 个字符与一个终止符。

```text
偏移    0 1 2 3 4 5 6 7 8 9 10 11 12
原始    s a m p l e _ 3 _ 5  0  0 \0
分割后  s a m p l e 0 3 0 5  0  0 \0
        ↑             ↑   ↑
argv[0]=L+0  argv[1]=L+7  argv[2]=L+9
argc=3，L 为 line 基址
```

每个 argv 元素是 8 字节地址，最多 8 个参数（包含命令名），指针数组占 64 B。这里按 argc 遍历，不保证 argv[argc] 为 NULL，尤其 argc=8 时不能访问 argv[8]。参数有效期仅限本轮命令处理。连续空格/Tab 会被跳过；不支持引号、转义、管道或变量替换。

`shell_run` 的 line[128] 与 argv[8] 是局部数组，概念上占 192 B，真实栈帧还包含保存寄存器及对齐空间，以反汇编为准。阻塞 uart_getc 使系统等待输入时无法进行独立周期性采集。

## 8. 函数指针命令表

```c
typedef void (*command_fn)(int argc, char *argv[]);
struct Command {
    const char *name, *usage, *description;
    int expected_argc;
    command_fn handler;
};
```

AArch64 LP64 典型布局：三个指针偏移 0/8/16，expected_argc +24，4 B padding，handler +32，总 40 B。9 项共 360 B。static const 命令表由字符串、参数数量、函数地址组成。查找复杂度 O(命令数 × 名称长度)。

```text
argv[0]="sample" → 遍历 commands → 名称匹配 → argc==3
 → handler=cmd_sample → BLR 或尾调用 BR
```

BL 为直接分支并设置 LR；BLR 从寄存器获取目标并设置 LR；BR 不设置 LR。增加命令仅需添加 handler 与表项。统一验证 argc 避免读取缺失参数，具体 handler 再校验内容。

## 9. 字符串转整数与溢出检测

`"253"` 的 ASCII 为 0x32 0x35 0x33 0x00；将指针强转整数得到的是地址，而非 253。

| 字符 | digit | value |
|---|---:|---:|
|2|2|0×10+2=2|
|5|5|2×10+5=25|
|3|3|25×10+3=253|

先保证字符在 '0'～'9'，然后执行：

```c
if (digit > limit || value > (limit - digit) / 10U) return -1;
value = value * 10U + digit;
```

推导：value×10+digit≤limit，因此必须在乘加之前判断。`digit > limit` 先检查可以避免 limit-digit 本身无符号回绕。例如 ID 最大 7，输入 8 立即拒绝。parse_i32 支持可选 +/-，负数幅度上限为 INT32_MAX+1U，遇到该幅度直接赋 INT32_MIN；不能将 2147483648 先转 int32_t 再取负。阈值和 ID 解析不接受 +/-。失败不更新输出参数或业务状态。

## 10. 启动自测与错误位图

| 位 | 掩码 | 含义 |
|---:|---|---|
|0|0x01|DATA 探针不正确|
|1|0x02|BSS 探针不为零|
|2|0x04|memory 自测失败|
|3|0x08|printf 自测失败|
|4|0x10|sensor 自测失败|

boot_magic=0x47575431，bss_probe、boot_result、gateway_state 初始为 0。自测以独立字节比较验证 memset、memcpy、重叠 memmove、memcmp、strlen；ksnprintf 验证 `-25/0D/0101`（11 个字符）与截断 `ARM`；sensor 验证默认统计和报警状态。

这些是抽样自测，并非完整内存/驱动/栈安全验证。初始化日志表示执行到相应阶段，不代表读取全部硬件配置或验证所有 DATA/BSS 字节。异常捕获不更新 gateway_state；运行时 READY 不保证之后无故障。错误输出优先走 uart_puts，减少对 printf 的依赖。

## 11. 九条命令与预期输出

| 命令 | 参数 | 功能 |
|---|---|---|
|help|无|帮助|
|version|无|版本|
|status|无|系统状态|
|sensor|无|逐传感器输出|
|stats|无|统计|
|threshold|0～2147483647|更新阈值|
|sample|ID、int32_t 值|更新采样|
|scan|无|重新统计当前值|
|reset|无|恢复默认数据与阈值，不是 CPU 重启|

`make run` 后预期：

```text
========================================
       ARM64 Edge Gateway V0.1
========================================
[INFO] Stack initialized
[INFO] DATA/BSS initialized
[INFO] Exception vectors initialized
[INFO] PL011 UART initialized
[INFO] Runtime self-test passed
[INFO] Sensor module initialized
[INFO] System ready

gateway> stats
Count   : 8
Sum     : 2350
Average : 293
Min     : 248
Max     : 412
Range   : 164
Alarms  : 2
Bitmap  : 01001000 (0x48)
gateway> threshold 400
[INFO] Threshold updated: 400
[INFO] Alarms: 1
gateway> reset
[INFO] Sensor data reset
[INFO] Threshold: 350
gateway> sample 0 500
[INFO] Sensor 0 updated: 500
[WARN] Sensor 0 exceeds threshold
```

`status` 显示 READY、Bare Metal、PL011、Threshold 350、Sensors 8、Alarms 2；`version` 显示 V0.1、AArch64、QEMU virt / Cortex-A57。

| 操作（按顺序） | sum | avg | 报警数 | bitmap |
|---|---:|---:|---:|---|
|reset|2350|293|2|0x48|
|threshold 400|2350|293|1|0x40|
|threshold 500|2350|293|0|0x00|
|reset|2350|293|2|0x48|
|sample 0 500|2597|324|3|0x49|
|scan|2597|324|3|0x49|

## 12. 边界与异常测试

| 命令 | 期望 |
|---|---|
|threshold|Usage|
|threshold abc / threshold -1 / threshold 2147483648|invalid threshold|
|sample 8 300 / sample -1 300|invalid sensor ID|
|sample 0 35abc / sample 0 -|invalid sample value|
|sample 0 2147483648 / sample 0 -2147483649|invalid sample value|
|sample 0 999999999999999999999999|invalid sample value|
|unknown|Unknown command|
|stats 123|Usage|
|sample 0 -2147483648|成功|
|sample 1 2147483647|成功|

执行 reset、两个极值 sample 后 stats，min=-2147483648，max=2147483647，range=4294967295。阈值等于采样值时不报警。非法命令不应改变模块状态。

行输入测试：空行、连续空格、Tab、退格、CRLF、127 字符合法容量、128 字符拒绝、9 个参数拒绝。使用终端实际输入时，宿主终端可能转换 CR/LF 或截获控制字符，需区分终端行为与 Guest Shell。

## 13. GDB：启动验收

终端一 `make debug OPT=-O0`，终端二 `gdb-multiarch build/O0/boot.elf`。

```gdb
set architecture aarch64
target remote 127.0.0.1:1234
break *boot_error
tbreak *gateway_ready_checkpoint
continue
p/x boot_result
p gateway_state
p/x boot_magic
p bss_probe
p 'sensor.c'::sensors
p 'sensor.c'::stats
p 'sensor.c'::threshold
p/x $sp
p/x &__stack_top
p/d (unsigned long)&__stack_top - $sp
```

预期 boot_result=0、gateway_state=1、boot_magic=0x47575431、bss_probe=0、threshold=350。如果 static 符号查找失败，先 `info variables sensors`、`info variables stats` 找到实际文件限定符；`p/x $sp & 0xf` 检查对齐。若命中早期 boot_error，BSS 和 C 全局变量可能尚未初始化，不能仅凭 boot_result 诊断。

## 14. GDB：参数分割与二级指针

在 READY 断点处：

```gdb
tbreak *shell_split
continue
```

串口输入 `sample 3 500` 后 GDB 暂停：

```gdb
info registers x0 x1 x2 sp
set $line = (char *)$x0
set $argv = (char **)$x1
x/s $line
x/13bx $line
finish
p/d (int)$x0
x/13bx $line
x/3gx $argv
x/s $argv[0]
x/s $argv[1]
x/s $argv[2]
p/d $argv[1]-$line
p/d $argv[2]-$line
```

X0=line、X1=argv、X2=capacity=8。返回 W0=3。原始字节 `73 61 6d 70 6c 65 20 33 20 35 30 30 00`，分割后 `73 61 6d 70 6c 65 00 33 00 35 30 30 00`。指针偏移为 7 和 9。必须保存入口寄存器到 GDB 便捷变量，因为函数调用后 X0/X1 可能改变。

## 15. GDB：函数指针调用

```gdb
tbreak *command_execute
continue
p/d (int)$x0
set $args = (char **)$x1
x/s $args[0]
x/s $args[1]
x/s $args[2]
p 'command.c'::commands
disassemble /r command_execute
```

在反汇编中找到 BLR，使用实际地址设置 `tbreak *地址`。本文实测 Clang O0 的地址 0x400835ac、寄存器 X8，仅用于此构建；GNU GCC 地址可能不同。

```gdb
# 仅当自己的反汇编确认地址与目标寄存器后执行：
tbreak *0x400835ac
continue
x/i $pc
p/x $x8
info symbol $x8
x/i $x8
si
info symbol $pc
```

预期目标 cmd_sample。O2 可能将命令查找展开并使用多个尾调用 BR，不能机械套用 O0 的 X8 或断点地址。

## 16. GDB：Watchpoint 与调用链

重新启动，先暂停 READY，再设置：

```gdb
watch -l 'sensor.c'::stats.alarm_bitmap
continue
```

串口输入 `threshold 400`，O0 预期可能依次观察 0x48→0x00→0x40，每次暂停执行 `bt`、`list`、`x/8i $pc-16`、`info registers pc sp`，继续直到命令完成。调用链：sensor_scan ← sensor_set_threshold ← cmd_threshold ← command_execute ← shell_run ← kernel_main。O2 可能合并内存写入或尾调用，最终位图必须一致，中间触发次数不一定相同。非 volatile 的业务数据目前只由单线程操作；不能仅为调试而无条件给所有数据加 volatile。

## 17. GDB：启动故障注入

每个实验重启 QEMU，设置 `break *boot_error`、`tbreak *kernel_main` 后 continue。

| GDB 修改 | 预期 boot_result | gateway_state |
|---|---|---:|
|`set var boot_magic = 0`|0x01|2|
|`set var bss_probe = 123`|0x02|2|
|同时执行两条|0x03|2|

继续执行，检查串口错误输出及 `p/x boot_result`、`p gateway_state`、`info registers x20 x22 pc`。在 boot_error 首条指令暂停时 X22 可能尚未清零，执行 `si` 后再检查。正常路径不进入 boot_error。此实验模拟初始化后数据损坏，不证明原始启动代码错误。可选在 READY 后对 `trigger_sync_exception` 进行独立实验（见 02-I），但不要将 GDB inferior call 当作可靠的裸机通用机制；若要确定触发，修改测试源码显式调用并重新构建。

## 18. 自动化 GDB 脚本

附录提供 `debug/gateway.gdb`，检查启动断点、boot_result、状态及全部默认统计值。

```bash
make debug OPT=-O0
# 另一个终端
gdb-multiarch -x debug/gateway.gdb build/O0/boot.elf
```

预期 Boot test: PASS、Sensor test: PASS。脚本停在 READY，执行 continue 进入 Shell。脚本是交互式检查，不是具有退出码的 CI 测试；未在当前环境实测 GDB 命令解析。

## 19. O0/O2 与实际反汇编

```bash
make OPT=-O0
make OPT=-O2
make size OPT=-O0
make size OPT=-O2
aarch64-linux-gnu-objdump -d --disassemble=sensor_scan build/O2/boot.elf
aarch64-linux-gnu-objdump -d --disassemble=command_execute build/O0/boot.elf
```

关注 LDR/LDRSW、CMP、CSEL、ORR/BIC、LSL、SDIV 及间接分支。对负数，C 的除法向零截断：-9/8=-1，算术右移 3 位却是 -2。常数除法优化需要考虑符号修正。

实际 Clang O0 命令调用片段：

```asm
4008359c: ldr  x8, [sp]
400835a0: ldr  x8, [x8, #0x20]
400835a4: ldur w0, [x29, #-0x4]
400835a8: ldr  x1, [sp, #0x10]
400835ac: blr  x8
```

handler 偏移 0x20=32，W0 为 argc，X1 为 argv，BLR 设置 X30=0x400835b0。O2 实际片段（其中一个表项的尾调用）：

```asm
40083098: ldr x2, [x8, #0x20]
4008309c: ldp x29, x30, [sp], #0x10
400830a0: br  x2
```

恢复调用者 FP/LR 后直接跳转，被调用者返回时回到 command_execute 的调用者。O2 不能保证每个命令都走该具体地址。两个版本重复 reset/stats/threshold/sample/sensor，验证功能一致。

## 20. 实际静态构建与宿主机测试结果

使用 `clang --target=aarch64-none-elf -O0/-O2 -g -ffreestanding -fno-pie -fno-stack-protector -fno-common -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-omit-frame-pointer -mgeneral-regs-only -Iinclude -Wall -Wextra -Werror`，LLD 按 Makefile 的对象顺序链接，LLVM objcopy 输出 BIN。GCC 专用的 `-fno-tree-loop-distribute-patterns` 未传给 Clang。

| 项目 | O0 | O2 |
|---|---:|---:|
|text（含只读数据）|17983 B|16185 B|
|data|8 B|8 B|
|bss（含栈）|65696 B|65696 B|
|BIN|20488 B|16392 B|
|未定义符号|0|0|
|向量表大小/对齐断言|通过|通过|

text 减少约 10.0%；BIN 还受 DATA 页对齐影响。

| 符号 | O0 | O2 |
|---|---|---|
|_start|0x40080000|0x40080000|
|exception_vectors|0x40080800|0x40080800|
|exception_vectors_end|0x40081000|0x40081000|
|gateway_ready_checkpoint|0x40081000|0x40081000|
|sensor_scan|0x40082d9c|0x400823b8|
|shell_split|0x400832b0|0x40082834|
|command_execute|0x400834e0|0x40082dc0|
|__data_start|0x40085000|0x40084000|
|__data_end|0x40085008|0x40084008|
|__bss_start|0x40085010|0x40084010|
|__bss_end / __stack_bottom|0x400850b0|0x400840b0|
|__stack_top|0x400950b0|0x400940b0|

```text
O0 高地址
0x400950b0  ─── 栈顶
             64 KiB stack ↓
0x400850b0  ─── 栈底 / BSS 结束
             BSS 160 B
0x40085010  ─── BSS 起点
             对齐间隙 8 B
0x40085008  ─── DATA 结束
             DATA 8 B
0x40085000  ─── DATA 起点（前有对齐填充）
             .text / .rodata
0x40081000  ─── 向量表结束 / checkpoint 入口
             16×128 B vectors
0x40080800  ─── 向量表起点
             start.S + 对齐填充
0x40080000  ─── _start
```

宿主机 GCC O0/O2 + UBSan，替换 UART 为字符输入/输出模拟，编译真实 sensor.c、shell.c、command.c、printf.c。两个版本均输出：

```text
PASS: nine commands, 13 invalid commands, signed boundaries, CRLF/backspace/tab, argv and line bounds
```

这验证了业务模块及格式化接口在宿主机上的测试用例，不等同于 ARM64 ABI、MMIO、启动汇编、运行库启动自测或真实 QEMU 已验证。测试文件在源码包的 tests/host_test.c 中，运行方法见末尾。

## 21. 项目联系及下一阶段

本节成果是裸机网关 V0.1。第三章将学习异常上下文、GIC/Timer、UART IRQ、环形缓冲区、MMU/Cache，将轮询模式升级为中断驱动。之后进入 U-Boot、Linux 内核与驱动，再进入 C++17 网络网关。不要在裸机阶段重新实现整个 RTOS。

| 当前 | 后续 |
|---|---|
|模拟数组|设备驱动真实采样|
|手动 scan|定时器/周期采集|
|阻塞 UART|IRQ + 环形缓冲区|
|单核超级循环|线程与事件循环|
|C 模块|C++ 类与接口|
|串口 Shell|Modbus/TCP|
|内存状态|SQLite 与断线缓存|

## 22. 实验验收清单

以下清单留给实际运行时勾选，不把理论教学进度或宿主机测试直接等同于目标机验收。

- [ ] 建立 10_edge_gateway 工程
- [ ] 完成 sensor.h/c
- [ ] 完成 shell.h/c
- [ ] 完成 command.h/c
- [ ] 完成异常接口和 main.c
- [ ] GNU GCC 成功构建 ELF
- [ ] 理解 static 封装
- [ ] 默认统计正确
- [ ] 阈值调整正确
- [ ] 单个采样更新正确
- [ ] 负数与边界测试
- [ ] 理解行缓冲区与 CRLF
- [ ] 理解 argc/argv 与原地分割
- [ ] 理解函数指针命令表
- [ ] QEMU 中执行九条命令
- [ ] 非法命令不改变状态
- [ ] 超长行与退格测试
- [ ] READY 断点检查
- [ ] shell_split 指针检查
- [ ] 观察间接分支
- [ ] Watchpoint 报警位图
- [ ] DATA/BSS 故障注入
- [ ] 自动化 GDB 脚本
- [ ] O0/O2 GNU 构建
- [ ] QEMU 中 O0/O2 功能一致
- [ ] 理解当前原型与最终 Linux 网关区别

## 23. 完整工程源码

以下 22 个文件为最终整理版本。沿用 02-I 的运行库及向量表长度、对齐断言，新增模块的逻辑保持课堂版本，合并了部分等价语句和格式；GDB 脚本扩大了统计检查范围。没有引入新的业务特性。

### 23.1 `Makefile`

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
C_SRCS := kernel/main.c drivers/uart.c lib/memory.c lib/string.c lib/printf.c \
    services/sensor.c app/shell.c app/command.c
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

### 23.2 `app/command.c`

```c
#include <stdint.h>
#include <stddef.h>
#include <limits.h>
#include "command.h"
#include "sensor.h"
#include "kprintf.h"
#include "log.h"
typedef void (*command_fn)(int argc, char *argv[]);
struct Command {
    const char *name, *usage, *description;
    int expected_argc;
    command_fn handler;
};
static void cmd_help(int argc, char *argv[]);
static void cmd_version(int argc, char *argv[]);
static void cmd_status(int argc, char *argv[]);
static void cmd_sensor(int argc, char *argv[]);
static void cmd_stats(int argc, char *argv[]);
static void cmd_threshold(int argc, char *argv[]);
static void cmd_sample(int argc, char *argv[]);
static void cmd_scan(int argc, char *argv[]);
static void cmd_reset(int argc, char *argv[]);
static const struct Command commands[] = {
    {"help", "help", "Show commands", 1, cmd_help},
    {"version", "version", "Show version", 1, cmd_version},
    {"status", "status", "Show system status", 1, cmd_status},
    {"sensor", "sensor", "Show sensor data", 1, cmd_sensor},
    {"stats", "stats", "Show statistics", 1, cmd_stats},
    {"threshold", "threshold <n>", "Set alarm threshold", 2, cmd_threshold},
    {"sample", "sample <id> <value>", "Update sensor value", 3, cmd_sample},
    {"scan", "scan", "Scan sensors", 1, cmd_scan},
    {"reset", "reset", "Reset sensor data", 1, cmd_reset}
};
#define COMMAND_COUNT (sizeof(commands) / sizeof(commands[0]))
static int str_equal(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) { a++; b++; }
    return *a == *b;
}
static int parse_magnitude(const char *str, uint32_t limit, uint32_t *result)
{
    uint32_t value = 0;
    if (*str == '\0') return -1;
    while (*str != '\0') {
        if (*str < '0' || *str > '9') return -1;
        uint32_t digit = (uint32_t)(*str - '0');
        if (digit > limit || value > (limit - digit) / 10U) return -1;
        value = value * 10U + digit;
        str++;
    }
    *result = value;
    return 0;
}
static int parse_i32(const char *str, int32_t *result)
{
    int negative = 0;
    if (*str == '-' || *str == '+') { negative = (*str == '-'); str++; }
    uint32_t limit = negative ? (uint32_t)INT32_MAX + 1U : (uint32_t)INT32_MAX;
    uint32_t magnitude;
    if (parse_magnitude(str, limit, &magnitude) != 0) return -1;
    if (negative) {
        if (magnitude == (uint32_t)INT32_MAX + 1U) *result = INT32_MIN;
        else *result = -(int32_t)magnitude;
    } else *result = (int32_t)magnitude;
    return 0;
}
static void cmd_help(int argc, char *argv[])
{
    (void)argc; (void)argv;
    kprintf("\nAvailable commands:\n");
    for (size_t i = 0; i < COMMAND_COUNT; i++)
        kprintf("  %s\n      %s\n", commands[i].usage, commands[i].description);
    kprintf("\n");
}
static void cmd_version(int argc, char *argv[])
{
    (void)argc; (void)argv;
    kprintf("Edge Gateway Bare-Metal V0.1\n");
    kprintf("Architecture: AArch64\n");
    kprintf("Platform: QEMU virt / Cortex-A57\n");
}
static void cmd_status(int argc, char *argv[])
{
    (void)argc; (void)argv;
    const struct SensorStats *s = sensor_get_stats();
    kprintf("System    : READY\nMode      : Bare Metal\nUART      : PL011\n");
    kprintf("Threshold : %u\n", (unsigned int)sensor_get_threshold());
    kprintf("Sensors   : %u\n", (unsigned int)s->count);
    kprintf("Alarms    : %u\n", (unsigned int)s->alarm_count);
}
static void cmd_sensor(int argc, char *argv[])
{
    (void)argc; (void)argv;
    kprintf("ID   Value         Status\n");
    for (uint32_t i = 0; i < SENSOR_COUNT; i++) {
        const struct Sensor *s = sensor_get(i);
        kprintf("%2u   %11d   0x%02X %s\n", (unsigned int)s->id,
                (int)s->value, (unsigned int)s->status,
                (s->status & SENSOR_ALARM) ? "ALARM" : "NORMAL");
    }
}
static void cmd_stats(int argc, char *argv[])
{
    (void)argc; (void)argv;
    const struct SensorStats *s = sensor_get_stats();
    int64_t range = (int64_t)s->max - (int64_t)s->min;
    kprintf("Count   : %u\n", (unsigned int)s->count);
    kprintf("Sum     : %lld\n", (long long)s->sum);
    kprintf("Average : %d\n", (int)s->average);
    kprintf("Min     : %d\n", (int)s->min);
    kprintf("Max     : %d\n", (int)s->max);
    kprintf("Range   : %lld\n", (long long)range);
    kprintf("Alarms  : %u\n", (unsigned int)s->alarm_count);
    kprintf("Bitmap  : %08b (0x%02X)\n", (unsigned int)s->alarm_bitmap,
            (unsigned int)s->alarm_bitmap);
}
static void cmd_threshold(int argc, char *argv[])
{
    (void)argc;
    uint32_t value;
    if (parse_magnitude(argv[1], (uint32_t)INT32_MAX, &value) != 0) {
        kprintf("Error: invalid threshold\n"); return;
    }
    if (sensor_set_threshold(value) != 0) {
        kprintf("Error: threshold rejected\n"); return;
    }
    LOG_INFO("Threshold updated: %u", (unsigned int)value);
    LOG_INFO("Alarms: %u", (unsigned int)sensor_get_stats()->alarm_count);
}
static void cmd_sample(int argc, char *argv[])
{
    (void)argc;
    uint32_t id;
    int32_t value;
    if (parse_magnitude(argv[1], SENSOR_COUNT - 1U, &id) != 0) {
        kprintf("Error: invalid sensor ID\n"); return;
    }
    if (parse_i32(argv[2], &value) != 0) {
        kprintf("Error: invalid sample value\n"); return;
    }
    if (sensor_set_value(id, value) != 0) {
        kprintf("Error: sample rejected\n"); return;
    }
    LOG_INFO("Sensor %u updated: %d", (unsigned int)id, (int)value);
    if (sensor_get(id)->status & SENSOR_ALARM)
        LOG_WARN("Sensor %u exceeds threshold", (unsigned int)id);
}
static void cmd_scan(int argc, char *argv[])
{
    (void)argc; (void)argv;
    sensor_scan();
    LOG_INFO("Sensor scan completed");
    LOG_INFO("Alarms: %u", (unsigned int)sensor_get_stats()->alarm_count);
}
static void cmd_reset(int argc, char *argv[])
{
    (void)argc; (void)argv;
    sensor_init();
    LOG_INFO("Sensor data reset");
    LOG_INFO("Threshold: %u", (unsigned int)sensor_get_threshold());
}
void command_execute(int argc, char *argv[])
{
    if (argc <= 0 || argv == NULL) return;
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        const struct Command *cmd = &commands[i];
        if (!str_equal(argv[0], cmd->name)) continue;
        if (argc != cmd->expected_argc) {
            kprintf("Usage: %s\n", cmd->usage); return;
        }
        cmd->handler(argc, argv);
        return;
    }
    kprintf("Unknown command: %s\n", argv[0]);
    kprintf("Type 'help' for commands.\n");
}
```

### 23.3 `app/shell.c`

```c
#include <stddef.h>
#include <stdint.h>
#include "shell.h"
#include "command.h"
#include "uart.h"
#include "kprintf.h"
static int is_space(char c) { return c == ' ' || c == '\t'; }
int shell_readline(char *line, size_t size)
{
    static int skip_lf;
    size_t len = 0;
    int overflow = 0;
    if (line == NULL || size == 0) return -1;
    line[0] = '\0';
    for (;;) {
        unsigned char c = (unsigned char)uart_getc();
        if (skip_lf) {
            skip_lf = 0;
            if (c == '\n') continue;
        }
        if (c == '\r' || c == '\n') {
            if (c == '\r') skip_lf = 1;
            uart_puts("\n");
            if (overflow) { line[0] = '\0'; return -1; }
            line[len] = '\0';
            return (int)len;
        }
        if (overflow) continue;
        if (c == 0x08 || c == 0x7f) {
            if (len > 0) {
                line[--len] = '\0';
                uart_puts("\b \b");
            }
            continue;
        }
        if (c == '\t') c = ' ';
        if (c < 0x20 || c > 0x7e) continue;
        if (len >= size - 1) {
            overflow = 1;
            uart_putc('\a');
            continue;
        }
        line[len++] = (char)c;
        line[len] = '\0';
        uart_putc((char)c);
    }
}
int shell_split(char *line, char *argv[], size_t capacity)
{
    size_t argc = 0;
    char *p = line;
    while (*p != '\0') {
        while (is_space(*p)) p++;
        if (*p == '\0') break;
        if (argc >= capacity) return -1;
        argv[argc++] = p;
        while (*p != '\0' && !is_space(*p)) p++;
        if (*p != '\0') *p++ = '\0';
    }
    return (int)argc;
}
void shell_run(void)
{
    char line[SHELL_LINE_SIZE];
    char *argv[SHELL_MAX_ARGS];
    for (;;) {
        uart_puts("gateway> ");
        int len = shell_readline(line, sizeof(line));
        if (len < 0) { kprintf("Error: input too long\n"); continue; }
        int argc = shell_split(line, argv, SHELL_MAX_ARGS);
        if (argc < 0) { kprintf("Error: too many arguments\n"); continue; }
        if (argc == 0) continue;
        command_execute(argc, argv);
    }
}
```

### 23.4 `boot/start.S`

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

### 23.5 `boot/vectors.S`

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

### 23.6 `debug/gateway.gdb`

```gdb
set architecture aarch64
set pagination off
set print pretty on
target remote 127.0.0.1:1234
break *boot_error
tbreak *gateway_ready_checkpoint
continue
printf "\n===== Gateway Boot Test =====\n"
p/x boot_result
p gateway_state
p/x boot_magic
p bss_probe
if $pc == (unsigned long)&gateway_ready_checkpoint
    if boot_result == 0 && gateway_state == 1
        printf "Boot test: PASS\n"
    else
        printf "Boot test: FAIL\n"
    end
    p 'sensor.c'::stats
    p 'sensor.c'::threshold
    if 'sensor.c'::stats.count == 8 && 'sensor.c'::stats.sum == 2350 && 'sensor.c'::stats.average == 293 && 'sensor.c'::stats.min == 248 && 'sensor.c'::stats.max == 412 && 'sensor.c'::stats.alarm_bitmap == 0x48 && 'sensor.c'::stats.alarm_count == 2 && 'sensor.c'::threshold == 350
        printf "Sensor test: PASS\n"
    else
        printf "Sensor test: FAIL\n"
    end
else
    printf "Boot test: FAIL - unexpected stop\n"
end
info registers sp pc x29 x30
p/d (unsigned long)&__stack_top - $sp
```

### 23.7 `drivers/uart.c`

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

### 23.8 `include/command.h`

```c
#ifndef COMMAND_H
#define COMMAND_H
void command_execute(int argc, char *argv[]);
#endif
```

### 23.9 `include/exception.h`

```c
#ifndef EXCEPTION_H
#define EXCEPTION_H
void exception_init(void);
void trigger_sync_exception(void);
#endif
```

### 23.10 `include/kprintf.h`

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

### 23.11 `include/log.h`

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

### 23.12 `include/mmio.h`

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

### 23.13 `include/runtime.h`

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

### 23.14 `include/sensor.h`

```c
#ifndef SENSOR_H
#define SENSOR_H
#include <stdint.h>
#define SENSOR_COUNT 8U
#define SENSOR_DEFAULT_THRESHOLD 350U
#define SENSOR_READY (1U << 0)
#define SENSOR_ALARM (1U << 1)
#define SENSOR_VALID (1U << 2)
struct Sensor {
    uint32_t id;
    int32_t value;
    uint32_t status;
};
struct SensorStats {
    uint32_t count;
    int64_t sum;
    int32_t average, min, max;
    uint32_t alarm_count, alarm_bitmap;
};
void sensor_init(void);
void sensor_scan(void);
int sensor_set_value(uint32_t id, int32_t value);
int sensor_set_threshold(uint32_t threshold);
uint32_t sensor_get_threshold(void);
const struct Sensor *sensor_get(uint32_t id);
const struct SensorStats *sensor_get_stats(void);
#endif
```

### 23.15 `include/shell.h`

```c
#ifndef SHELL_H
#define SHELL_H
#include <stddef.h>
#define SHELL_LINE_SIZE 128
#define SHELL_MAX_ARGS 8
int shell_readline(char *line, size_t size);
int shell_split(char *line, char *argv[], size_t capacity);
void shell_run(void) __attribute__((noreturn));
#endif
```

### 23.16 `include/uart.h`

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

### 23.17 `kernel/main.c`

```c
#include <stddef.h>
#include <stdint.h>
#include "runtime.h"
#include "uart.h"
#include "kprintf.h"
#include "log.h"
#include "exception.h"
#include "sensor.h"
#include "shell.h"
#define ERR_DATA (1U << 0)
#define ERR_BSS (1U << 1)
#define ERR_MEMORY (1U << 2)
#define ERR_PRINTF (1U << 3)
#define ERR_SENSOR (1U << 4)
enum GatewayState { GATEWAY_BOOTING = 0, GATEWAY_READY = 1, GATEWAY_ERROR = 2 };
volatile uint32_t boot_magic = 0x47575431U;
volatile uint32_t bss_probe, boot_result, gateway_state;
static int bytes_equal(const unsigned char *a, const unsigned char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}
static int memory_self_test(void)
{
    unsigned char src[4] = {0x11, 0x22, 0x33, 0x44}, dst[4];
    memset(dst, 0xA5, sizeof(dst));
    for (size_t i = 0; i < sizeof(dst); i++) if (dst[i] != 0xA5) return -1;
    memcpy(dst, src, sizeof(src));
    if (!bytes_equal(dst, src, sizeof(src))) return -1;
    unsigned char overlap[] = "ABCDE";
    memmove(overlap + 1, overlap, 4);
    if (!bytes_equal(overlap, (const unsigned char *)"AABCD", 6)) return -1;
    if (memcmp(src, dst, sizeof(src)) != 0 || memcmp("A", "B", 1) >= 0) return -1;
    if (strlen("ARM64") != 5) return -1;
    return 0;
}
static int printf_self_test(void)
{
    char buffer[32];
    int n = ksnprintf(buffer, sizeof(buffer), "%d/%02X/%04b", -25, 13U, 5U);
    static const unsigned char expected[] = "-25/0D/0101";
    if (n != 11 || !bytes_equal((const unsigned char *)buffer, expected, sizeof(expected))) return -1;
    char small[4];
    n = ksnprintf(small, sizeof(small), "%s", "ARM64");
    if (n != 5 || !bytes_equal((const unsigned char *)small, (const unsigned char *)"ARM", 4)) return -1;
    return 0;
}
static int sensor_self_test(void)
{
    const struct SensorStats *s = sensor_get_stats();
    if (s->count != 8 || s->sum != 2350 || s->average != 293 || s->min != 248 || s->max != 412 || s->alarm_count != 2 || s->alarm_bitmap != 0x48) return -1;
    if (sensor_get(3)->status != 0x07 || sensor_get(6)->status != 0x07) return -1;
    return 0;
}
__attribute__((noinline)) void gateway_ready_checkpoint(void)
{
    __asm__ volatile("nop" ::: "memory");
}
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
    gateway_state = GATEWAY_READY;
    LOG_INFO("System ready");
    uart_puts("\n");
    gateway_ready_checkpoint();
    shell_run();
}
```

### 23.18 `lib/memory.c`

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

### 23.19 `lib/printf.c`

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

### 23.20 `lib/string.c`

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

### 23.21 `linker.ld`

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

### 23.22 `services/sensor.c`

```c
#include <stddef.h>
#include <stdint.h>
#include "sensor.h"
_Static_assert(SENSOR_COUNT > 0 && SENSOR_COUNT <= 32, "Invalid sensor count");
_Static_assert(sizeof(struct Sensor) == 12, "Unexpected Sensor layout");
static const int32_t default_samples[SENSOR_COUNT] = {
    253, 261, 248, 385, 270, 264, 412, 257
};
static struct Sensor sensors[SENSOR_COUNT];
static struct SensorStats stats;
static uint32_t threshold = SENSOR_DEFAULT_THRESHOLD;
void sensor_init(void)
{
    threshold = SENSOR_DEFAULT_THRESHOLD;
    for (uint32_t i = 0; i < SENSOR_COUNT; i++) {
        sensors[i].id = i;
        sensors[i].value = default_samples[i];
        sensors[i].status = SENSOR_READY | SENSOR_VALID;
    }
    sensor_scan();
}
void sensor_scan(void)
{
    stats.count = SENSOR_COUNT;
    stats.sum = 0;
    stats.alarm_count = 0;
    stats.alarm_bitmap = 0;
    stats.min = stats.max = sensors[0].value;
    for (uint32_t i = 0; i < SENSOR_COUNT; i++) {
        struct Sensor *sensor = &sensors[i];
        int32_t value = sensor->value;
        stats.sum += value;
        if (value < stats.min) stats.min = value;
        if (value > stats.max) stats.max = value;
        sensor->status &= ~SENSOR_ALARM;
        if (value >= 0 && (uint32_t)value > threshold) {
            sensor->status |= SENSOR_ALARM;
            stats.alarm_count++;
            stats.alarm_bitmap |= 1U << i;
        }
    }
    stats.average = (int32_t)(stats.sum / (int64_t)stats.count);
}
int sensor_set_value(uint32_t id, int32_t value)
{
    if (id >= SENSOR_COUNT) return -1;
    sensors[id].value = value;
    sensor_scan();
    return 0;
}
int sensor_set_threshold(uint32_t value)
{
    if (value > INT32_MAX) return -1;
    threshold = value;
    sensor_scan();
    return 0;
}
uint32_t sensor_get_threshold(void) { return threshold; }
const struct Sensor *sensor_get(uint32_t id)
{
    return id < SENSOR_COUNT ? &sensors[id] : NULL;
}
const struct SensorStats *sensor_get_stats(void) { return &stats; }
```

## 24. 宿主机测试复现（可选）

源码包附带 tests/host_test.c，不加入裸机 Makefile。宿主机通过替代 UART 验证服务与命令逻辑：

```bash
for opt in O0 O2; do
    gcc -$opt -g -Wall -Wextra -Werror -fsanitize=undefined \
        -Iinclude tests/host_test.c services/sensor.c app/shell.c \
        app/command.c lib/printf.c -o /tmp/gateway_host_$opt
    /tmp/gateway_host_$opt
done
```

测试使用宿主 libc 与断言，不包含裸机启动汇编和自定义 memory.c，不能替代目标机启动测试。

## 25. 第二章知识闭环

02-A 硬件平台 → 02-B 启动与内存 → 02-C 链接脚本 → 02-D 栈 → 02-E DATA/BSS → 02-F C Runtime → 02-G UART → 02-H printf → 02-I GDB/异常 → 02-J 完整网关。

## 26. 思考题与面试题
1. 一个裸机系统需要哪些基础模块？
2. 为什么分层？
3. 为何不把所有代码写进 main？
4. 文件级 static 的作用？
5. 为什么通过接口修改传感器？
6. const struct Sensor * 的含义？
7. 为何 sum 使用 int64_t？
8. 位图如何表示报警？
9. 为什么清除旧报警位？
10. 负数与 unsigned 比较有何问题？
11. Shell 与 UART 的区别？
12. 为什么需要行缓冲区？
13. 如何防止行溢出？
14. 为何兼容 CR/LF？
15. argc 和 argv 是什么？
16. 原地分割的利弊？
17. char *argv[] 与 char **argv 的关系？
18. 为什么统一检查 argc？
19. 函数指针命令表的优点？
20. BL、BLR、BR 区别？
21. 字符串转整数如何实现？
22. 如何避免转换溢出？
23. 为什么 INT32_MIN 特殊？
24. 极差为何先转换 int64_t？
25. 启动自测有什么作用？
26. printf 失败为何用 uart_puts？
27. 为什么成功不进入 boot_success？
28. 如何检查参数分割？
29. 如何定位位图修改？
30. 为何 O2 Watchpoint 次数不同？
31. 当前能后台周期采样吗？
32. 与最终 Linux 网关有何区别？
33. argv[argc] 一定为 NULL 吗？
34. reset 是否重启 CPU？
35. 宿主机测试通过是否等于裸机验证通过？

## 27. 参考答案

1. 启动代码、链接脚本、栈与内存初始化、驱动、运行库、应用和调试机制。
2. 降低耦合并提高复用、维护及测试能力。
3. 避免硬件、业务与交互逻辑混杂。
4. 限制符号链接可见性，而不是禁止调试器访问内存。
5. 统一校验并同步更新状态、统计与位图。
6. 通过该指针不能修改对象；它不是副本。
7. 多个 int32_t 累加可能超过 32 位范围。
8. 每个传感器对应一位，以 1U<<id 设置。
9. 避免已恢复正常的传感器仍保持旧报警。
10. 负数可能转换为很大的无符号值，因此先判断非负。
11. UART 收发字节，Shell 组织行并解析命令。
12. 只有完整输入才能可靠识别命令和参数。
13. 写前检查并预留 NUL，超长时丢弃整行。
14. 终端行结束编码不同，CRLF 应只完成一次命令。
15. 参数数量与参数字符串指针数组。
16. 不分配内存，但修改原字符串，指针依赖缓冲区寿命。
17. 作为函数形参，数组声明调整为指针。
18. 防止读取未初始化参数并减少重复判断。
19. 集中维护命令名称、参数数量和处理函数。
20. BL 直接调用，BLR 寄存器间接调用，两者设置 LR；BR 不设置 LR。
21. 逐字符检查并执行 value×10+digit。
22. 先检查 digit>limit 或 value>(limit-digit)/10。
23. 绝对值超出 INT32_MAX，不能直接在 int32_t 中取负。
24. 避免减法先在 32 位类型中溢出。
25. 进入业务前发现基础环境或模块的部分故障。
26. 减少故障输出对复杂格式化功能的依赖。
27. shell_run 永久执行且不返回。
28. 入口保存 X0/X1，检查 X2，finish 后查看字符串和指针数组。
29. 使用 watch -l，结合 bt、PC 和反汇编。
30. 编译器可能合并、消除或重排中间写入。
31. 不能独立进行，阻塞 UART 主循环需改为定时/中断或其他调度。
32. 当前只有裸机软件原型，无真实采集、网络、并发和持久化。
33. 本实现不保证，必须按 argc 遍历。
34. 不是，仅恢复采样及阈值。
35. 不是，还需要实际 QEMU/GNU/GDB 或目标板验证。
