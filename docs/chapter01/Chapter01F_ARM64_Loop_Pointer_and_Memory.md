# Chapter 01-F：ARM64 循环、数组、指针与内存寻址

> 项目：基于 ARM64 嵌入式 Linux 的工业边缘数据采集与异常监测网关
>
> 环境：Ubuntu 24.04、AArch64 GCC、QEMU user mode、GDB multiarch。
> 前置知识：Chapter 01-C/D 函数调用与栈帧；Chapter 01-E NZCV 与条件跳转。
> 说明：本文汇编为教学实现或典型优化结果，示例地址为假设地址；尚未收到本节本机实测日志。

## 目录

1. 学习目标与 Load/Store 架构
2. 数据类型、字节寻址与字节序
3. LDR/STR 与扩展加载
4. 五种寻址方式
5. 指针的底层实现
6. 循环控制
7. 一维数组与两种遍历方式
8. 二维数组
9. 结构体与内存对齐
10. 内存复制
11. 完整实验工程
12. 反汇编与优化对比
13. GDB 调试与命令速查
14. 工程应用与常见错误
15. 知识总结与验收清单
16. 思考题
17. 参考答案

---

## 1. 学习目标与 Load/Store 架构

本节将条件跳转、函数调用、寄存器与内存访问串联起来。重点理解 CPU 如何计算有效地址（Effective Address，EA），如何从 RAM 加载数据，以及如何通过 PC 回跳实现循环。

普通 A64 整数 ADD/SUB 指令操作寄存器；内存中的数据通常先由加载指令读入寄存器，计算完成后再由存储指令写回。优化编译器也可能一直把数据保存在寄存器中。

### 图 1：从内存到寄存器再到内存

```text
内存（main 的栈帧）
 [SP+20] a=10     [SP+24] b=20       [SP+28] c=?
      │                 │                  ▲
      │ LDR W0          │ LDR W1           │ STR W2
      ▼                 ▼                  │
   W0=10             W1=20              W2=30
      └────────┬────────┘                  ▲
               ▼                           │
             ALU ───── ADD W2,W0,W1 ───────┘
```

```asm
ldr w0, [sp, #20]
ldr w1, [sp, #24]
add w2, w0, w1
str w2, [sp, #28]
```

这里的偏移只是沿用此前栈帧实验的布局作说明，不代表本节新程序的真实偏移。

## 2. 数据类型、字节寻址与字节序

ARM64 Linux 常用 LP64 数据模型。一个地址对应一个字节（8 bit）；64 位架构不意味着所有变量都是 8 字节。

| 类型 | 大小（B） | 常见对齐（B） | 常用寄存器 |
|---|---:|---:|---|
| char | 1 | 1 | W |
| short | 2 | 2 | W |
| int | 4 | 4 | W |
| long | 8 | 8 | X |
| long long | 8 | 8 | X |
| 指针 | 8 | 8 | X |
| float | 4 | 4 | S |
| double | 8 | 8 | D |

### 图 2：两个 int 的连续字节地址

```text
低地址                                             高地址
地址  1000  1001  1002  1003  1004  1005  1006  1007
      ┌─────┬─────┬─────┬─────┬─────┬─────┬─────┬─────┐
      │ 1 B │ 1 B │ 1 B │ 1 B │ 1 B │ 1 B │ 1 B │ 1 B │
      └─────┴─────┴─────┴─────┴─────┴─────┴─────┴─────┘
      └────── int[0]：4 B ─────┘└────── int[1]：4 B ─────┘
```

### 2.1 大端与小端

对于 `uint32_t value = 0x12345678`，寄存器中的数值不变，字节序决定多字节对象在内存中的存放顺序。

### 图 3：字节序对照

```text
寄存器位编号： 31..24   23..16   15..8    7..0
               0x12     0x34     0x56    0x78

内存地址：     0x1000   0x1001   0x1002   0x1003
小端：         [ 78 ]   [ 56 ]   [ 34 ]   [ 12 ]
大端：         [ 12 ]   [ 34 ]   [ 56 ]   [ 78 ]
               低地址 ──────────────────► 高地址
```

当前 aarch64-linux-gnu 工具链与 QEMU 实验使用小端。

```gdb
x/4bx $x0
x/1wx $x0
```

假设 X0 指向该对象，前者显示 `78 56 34 12` 四个独立字节；后者按目标字节序解释为 `0x12345678`。

字节序不是把每个字节内部的二进制位倒过来。网络协议也可能另有多字字段顺序规定，例如 Modbus 的 16 位字段高字节在前，而设备厂商对跨寄存器的 32 位数据可能采用不同字序。

## 3. LDR/STR 与扩展加载

| 指令 | 访存大小 | 含义 |
|---|---:|---|
| `ldr x0,[x1]` | 8 B | 加载 64 位 |
| `ldr w0,[x1]` | 4 B | 加载 32 位，高 32 位清零 |
| `ldrb w0,[x1]` | 1 B | 字节零扩展 |
| `ldrh w0,[x1]` | 2 B | 半字零扩展 |
| `ldrsb w0,[x1]` | 1 B | 符号扩展到 32 位 |
| `ldrsb x0,[x1]` | 1 B | 符号扩展到 64 位 |
| `ldrsh w0,[x1]` | 2 B | 符号扩展到 32 位 |
| `ldrsh x0,[x1]` | 2 B | 符号扩展到 64 位 |
| `ldrsw x0,[x1]` | 4 B | 符号扩展到 64 位 |
| `str x0,[x1]` | 8 B | 存储 64 位 |
| `str w0,[x1]` | 4 B | 存储低 32 位 |
| `strb w0,[x1]` | 1 B | 存储低 8 位 |
| `strh w0,[x1]` | 2 B | 存储低 16 位 |

普通加载存储不更新 NZCV。访问宽度由指令决定，而不是由内存中的某个类型标签决定。

### 图 4：相同地址，不同加载宽度（小端）

```text
X1=0x1000
地址偏移     +0  +1  +2  +3  +4  +5  +6  +7
内存         78  56  34  12  EF  CD  AB  90
             └─┘                              LDRB  = 0x78
             └─────┘                          LDRH  = 0x5678
             └─────────────┘                  LDR W = 0x12345678
             └─────────────────────────────┘  LDR X = 0x90ABCDEF12345678
```

### 图 5：零扩展与符号扩展

```text
内存中的 8 位：11111111 = FF
                │
      ┌─────────┴──────────┐
      ▼                    ▼
 LDRB W0               LDRSB W0
 000000FF              FFFFFFFF
 W0=255                W0 按 int32 解释为 -1
 X0=00000000000000FF   X0=00000000FFFFFFFF

 LDRSB X0 则得到 FFFFFFFFFFFFFFFF（64 位 -1）
```

任何写 W 寄存器的操作都会清零对应 X 寄存器的高 32 位。不能把 `ldrsb w0` 的结果直接当成 64 位有符号 -1。

```c
int read_signed(const int8_t *p) { return *p; }
int read_unsigned(const uint8_t *p) { return *p; }
```

典型优化汇编分别为 `ldrsb w0,[x0]; ret` 与 `ldrb w0,[x0]; ret`。

## 4. 五种寻址方式

设 X1=0x1000，内存中有四个 int：10、20、30、40。

### 4.1 基址寻址

`ldr w0,[x1]`：EA=X1，读出 10，X1 不变。

### 4.2 立即数偏移

`ldr w0,[x1,#8]`：EA=X1+8，读出 30，X1 不变。汇编偏移是字节数，不是数组下标。

### 4.3 寄存器偏移

```asm
ldr w0, [x0, w1, sxtw #2]
ldr w0, [x0, x1, lsl #2]
```

第一种将 W1 符号扩展到 64 位后左移 2 位，再加 X0；第二种直接使用 64 位 X1 左移 2 位。它们是不同的示例，不应不加区分地连续执行，因为第一条会覆盖 X0。

### 图 6：arr[3] 的地址计算

```text
X0=0x1000        W1=3
    │              │ SXTW
    │              ▼
    │           64 位 3
    │              │ LSL #2
    │              ▼
    └───────►  ADD 12 字节
                   │
                   ▼
              EA=0x100C
                   │ LDR 4 B
                   ▼
                 W0=40
```

`SXTW`：32 位符号扩展；`UXTW`：32 位零扩展。对于有符号下标，SXTW 能正确计算负偏移，但 C 指针运算仍必须满足数组边界约束。负下标不是天然合法或非法，取决于基址指向数组中的哪个元素。

### 4.4 前变址（Pre-indexed）

`ldr w0,[x1,#4]!`：使用 X1+4 访存，并写回 X1+4。正常完成时等价于 `++p; value=*p;`（p 为 int 指针）。

### 4.5 后变址（Post-indexed）

`ldr w0,[x1],#4`：使用原 X1 访存，再写回 X1+4。正常完成时等价于 `value=*p; ++p;`。

### 图 7：三种偏移方式执行前后

```text
地址       0x1000    0x1004    0x1008    0x100C
数据       [ 10 ]    [ 20 ]    [ 30 ]    [ 40 ]
初始 X1       ▲

普通偏移：ldr w0,[x1,#4]
读地址                   ▲  W0=20
执行后 X1     ▲             X1=0x1000

前变址：ldr w0,[x1,#4]!
读地址                   ▲  W0=20
执行后 X1                ▲  X1=0x1004

后变址：ldr w0,[x1],#4
读地址        ▲             W0=10
执行后 X1                ▲  X1=0x1004
```

| 形式 | 访问地址 | 新 X1 |
|---|---|---|
| `[x1]` | 0x1000 | 0x1000 |
| `[x1,#4]` | 0x1004 | 0x1000 |
| `[x1,#4]!` | 0x1004 | 0x1004 |
| `[x1],#4` | 0x1000 | 0x1004 |

编码限制：普通 LDR/STR unsigned immediate 形式常用 12 位按访问宽度缩放的非负偏移；前/后变址常用有符号 9 位字节偏移（-256～255）；LDUR/STUR 使用有符号非缩放偏移。寄存器偏移形式的移位通常是 0 或访问宽度对应的 log2。不能假设任意偏移都能由单条指令编码。

### 4.6 与上一节栈帧的联系

```asm
stp x29,x30,[sp,#-32]!
ldp x29,x30,[sp],#32
```

### 图 8：栈指针的实际方向（沿用 01-CD 的地址）

```text
高地址
0x4000007ff5e0 ────────────── 原 SP / 恢复后的 SP
                main 局部变量（16 B）
0x4000007ff5d0 ──────────────
                保存的 X30（8 B）
0x4000007ff5c8 ──────────────
                保存的 X29（8 B）
0x4000007ff5c0 ────────────── STP 后的 SP
低地址

STP：SP 从 e0 向低地址移动到 c0，再保存两寄存器。
LDP：从 c0 读取两寄存器，SP 向高地址恢复到 e0。
```

STP/LDP 的立即数编码和单寄存器 LDR/STR 不同，概念上同样属于前/后变址。

## 5. 指针的底层实现

```c
int a = 10;
int *p = &a;
int b = *p;
```

### 图 9：指针变量与被指向对象

```text
假设 &p=0x2000                  &a=0x1000
┌──────────────────────┐       ┌──────────────┐
│ p = 0x00000000001000 │──────►│ a = 10 (4 B) │
└──────────────────────┘       └──────────────┘
         8 B                         ▲
                                     │ *p 读取
                                     b=10
```

| 表达式 | 含义 |
|---|---|
| `p` | 保存的地址 |
| `&p` | 指针变量自己的地址 |
| `*p` | 指向的对象 |
| `&a` | a 的地址 |

若 X0 保存 p，则 `ldr w1,[x0]` 可以完成一次 int 解引用。若 p 自己在内存里，则可能先 LDR X 寄存器读取指针，再 LDR W 寄存器读取 int。

指针加法按类型大小缩放：`p+i` 对应的字节地址为 `Base+i*sizeof(*p)`。

| 指针类型 | p++ 的地址增量 | 示例汇编 |
|---|---:|---|
| char* | 1 | `add x0,x0,#1` |
| short* | 2 | `add x0,x0,#2` |
| int* | 4 | `add x0,x0,#4` |
| long* | 8 | `add x0,x0,#8` |

以上假设 p 已初始化，且指针运算在同一数组及其尾后位置的合法范围内。尾后指针可用于比较，不可解引用。空指针、野指针和失效指针都不能直接访存。

## 6. 循环控制

### 6.1 for 循环

```c
int sum_to_n(int n) {
    int sum=0;
    for (int i=1; i<=n; ++i) sum+=i;
    return sum;
}
```

教学汇编（假设求和与 i 自增不发生 C 有符号溢出）：

```asm
sum_to_n:
    mov w1,#0
    mov w2,#1
.Lloop:
    cmp w2,w0
    b.gt .Lend
    add w1,w1,w2
    add w2,w2,#1
    b .Lloop
.Lend:
    mov w0,w1
    ret
```

### 图 10：循环控制流

```mermaid
flowchart TD
    A[初始化 sum=0, i=1] --> B[CMP W2,W0]
    B --> C{i 大于 n?}
    C -->|是 B.GT| F[W0=sum, RET]
    C -->|否| D[sum += i]
    D --> E[i++ ]
    E -->|B loop| B
```

n=5 时：

| i（W2） | 比较后的 NZCV | sum 之前 | sum 之后 | B.GT |
|---:|---|---:|---:|---|
| 1 | 1000 | 0 | 1 | 不跳 |
| 2 | 1000 | 1 | 3 | 不跳 |
| 3 | 1000 | 3 | 6 | 不跳 |
| 4 | 1000 | 6 | 10 | 不跳 |
| 5 | 0110 | 10 | 15 | 不跳 |
| 6 | 0010 | 15 | 15 | 跳转退出 |

NZCV 顺序为 N、Z、C、V。循环体 ADD 不更新 NZCV；下一次 CMP 会覆盖前一次比较状态。

### 6.2 while 循环

```c
int countdown(int n) {
    while(n>0) --n;
    return n;
}
```

```asm
countdown:
.Lloop:
    cmp w0,#0
    b.le .Lend
    sub w0,w0,#1
    b .Lloop
.Lend:
    ret
```

对于无符号 n 的 `while(n!=0) --n;`，可以把计数更新和比较合并：

```asm
    cbz w0,.Lend
.Lloop:
    subs w0,w0,#1
    b.ne .Lloop
.Lend:
    ret
```

| 初始 n=3 | SUBS 后 n | Z | B.NE |
|---|---:|---:|---|
| 第一次 | 2 | 0 | 跳回 |
| 第二次 | 1 | 0 | 跳回 |
| 第三次 | 0 | 1 | 不跳 |

入口 CBZ 防止 n=0 时先减到 UINT_MAX。无副作用的 C 倒计时循环在优化后可能完全消失。

### 6.3 do-while

```text
while                         do-while
  │                               │
  ▼                               ▼
判断条件 ◄────┐                  循环体 ◄────┐
  │真        │                    │         │
  ▼          │                    ▼         │
循环体 ──────┘                  判断条件 ─真┘
  条件假 → 退出                  条件假 → 退出
```

while 可能零次执行；do-while 至少执行一次。

## 7. 一维数组与两种遍历方式

```c
int arr[5]={10,20,30,40,50};
```

### 图 11：一维数组布局

```text
低地址                                                        高地址
0x1000       0x1004       0x1008       0x100C       0x1010       0x1014
┌───────────┬───────────┬───────────┬───────────┬───────────┐
│    10     │    20     │    30     │    40     │    50     │
└───────────┴───────────┴───────────┴───────────┴───────────┘
 arr[0]      arr[1]      arr[2]      arr[3]      arr[4]      尾后位置
                          ▲
                          arr+2，偏移 8 字节
```

`arr[i]` 等价于 `*(arr+i)`。数组是实际的对象，指针是保存地址的变量，两者并不完全相同。例如在数组声明所在作用域，sizeof(arr)=20，而 sizeof(int*)=8；函数参数 `int arr[]` 会被调整为指针类型。

### 7.1 下标遍历

```c
int sum_array(const int *arr,int len) {
    int sum=0;
    for(int i=0;i<len;i++) sum+=arr[i];
    return sum;
}
```

```asm
sum_array:
    mov w2,#0              // sum
    mov w3,#0              // i
.Lloop:
    cmp w3,w1              // i vs len
    b.ge .Lend
    ldr w4,[x0,w3,sxtw #2] // arr[i]
    add w2,w2,w4
    add w3,w3,#1
    b .Lloop
.Lend:
    mov w0,w2
    ret
```

| i | X0 基址 | EA | W4 元素 | W2 更新前→更新后 |
|---:|---|---|---:|---|
| 0 | 0x1000 | 0x1000 | 10 | 0→10 |
| 1 | 0x1000 | 0x1004 | 20 | 10→30 |
| 2 | 0x1000 | 0x1008 | 30 | 30→60 |
| 3 | 0x1000 | 0x100C | 40 | 60→100 |
| 4 | 0x1000 | 0x1010 | 50 | 100→150 |
| 5 | 0x1000 | 不访存 | — | 150→150 |

### 图 12：下标遍历中寄存器的变化

```text
X0 始终指向 arr[0]
  ▼
[10] [20] [30] [40] [50]
  ▲    ▲    ▲    ▲    ▲
 i=0  i=1  i=2  i=3  i=4
  │    │    │    │    │
  └────┴────┴────┴────┴──► W4 依次读入元素
                           │
                           ▼
             W2: 0 → 10 → 30 → 60 → 100 → 150
```

### 7.2 指针遍历

```c
int sum_pointer(const int *p,int len) {
    int sum=0;
    for(int i=0;i<len;i++) { sum+=*p; p++; }
    return sum;
}
```

```asm
sum_pointer:
    mov w2,#0
    cmp w1,#0
    b.le .Lend
.Lloop:
    ldr w3,[x0],#4
    add w2,w2,w3
    subs w1,w1,#1
    b.ne .Lloop
.Lend:
    mov w0,w2
    ret
```

### 图 13：后变址遍历的每一步

```text
地址    1000  1004  1008  100C  1010  1014
数组    [10]  [20]  [30]  [40]  [50]  尾后
初始 X0   ▲
第1次          ▲                        W3=10，sum=10
第2次                ▲                  W3=20，sum=30
第3次                      ▲            W3=30，sum=60
第4次                            ▲      W3=40，sum=100
第5次                                  ▲ W3=50，sum=150
```

| 迭代 | 读地址 | LDR 后 X0 | W1 剩余数（SUBS 后） | sum |
|---:|---|---|---:|---:|
| 1 | 0x1000 | 0x1004 | 4 | 10 |
| 2 | 0x1004 | 0x1008 | 3 | 30 |
| 3 | 0x1008 | 0x100C | 2 | 60 |
| 4 | 0x100C | 0x1010 | 1 | 100 |
| 5 | 0x1010 | 0x1014 | 0 | 150 |

最后 MOV W0,W2 会将 X0 改为整数返回值 150（高位清零）；不要误认为函数返回时 X0 仍然保存尾后地址。

两种遍历在合法输入下功能一致。编译器可以把下标循环转换为指针循环，不能单凭 C 写法断定性能。

### 7.3 栈帧中的局部数组

为理解地址变化，假设某函数进入时 SP=0x1040，执行 `sub sp,sp,#32` 后 SP=0x1020，编译器把 20 B 数组放在 SP+8。以下不是本节编译实测布局。

```text
高地址
0x1040 ─────────────── 旧 SP
0x103c │ 4 B 填充    │
0x1038 │ arr[4]=50   │
0x1034 │ arr[3]=40   │
0x1030 │ arr[2]=30   │
0x102c │ arr[1]=20   │
0x1028 │ arr[0]=10   │ ◄── 数组基址
0x1024 │ 其他/填充   │
0x1020 │ 其他/填充   │ ◄── 新 SP
低地址
```

栈向低地址增长，与数组下标沿高地址增长不矛盾。`add x0,sp,#8` 计算数组地址；`ldr w0,[sp,#8]` 则读取数组第一个值。函数释放栈帧后不能继续使用指向该局部数组的指针。

## 8. 二维数组

```c
int matrix[2][3]={{10,20,30},{40,50,60}};
```

### 图 14：二维数组行优先布局

```text
逻辑结构                     连续内存
         j=0 j=1 j=2          地址      元素
 i=0     10  20  30           0x1000    [0][0]=10
 i=1     40  50  60           0x1004    [0][1]=20
                              0x1008    [0][2]=30
 每行 3*4=12 B               0x100C    [1][0]=40
                              0x1010    [1][1]=50
                              0x1014    [1][2]=60
```

EA = Base + (i*COL+j)*sizeof(int)。例如 matrix[1][2] 的偏移为 20 B，地址 0x1014。

```asm
// X0=基址，W1=i，W2=j（本例合法小下标）
add w3,w1,w1,lsl #1   // i*3
add w3,w3,w2          // i*3+j
ldr w0,[x0,w3,sxtw #2]
ret
```

`add w3,w1,w1,lsl #1` 使用带移位的第二操作数。对于本例的有限下标不会溢出；通用大型数组应使用合适的 64 位索引计算。

二维数组衰变得到指向一行的指针 `int (*)[3]`，而非 `int **`。前者的 p+1 跳过整行 12 B；后者指向一个指针对象，内存布局不同。

## 9. 结构体与内存对齐

```c
struct SensorData {
    uint8_t id;
    uint32_t value;
    uint16_t status;
};
```

成员合计 7 B，但通常 sizeof=12 B，alignof=4 B。

### 图 15：每个字节的结构体布局

```text
偏移     00  01  02  03  04  05  06  07  08  09  10  11
        ┌───┬───────────┬───────────────┬───────┬───────┐
成员    │id │ padding   │ value         │status │padding│
        └───┴───────────┴───────────────┴───────┴───────┘
大小     1       3             4             2       2
```

value 要求 4 B 对齐，所以从偏移 4 开始；status 要求 2 B 对齐，从偏移 8 开始。末尾填充使整体大小是最大成员对齐值的倍数，以保证数组中下一对象也正确对齐。

### 图 16：结构体数组与末尾填充

```text
sensor[0] base=0x2000               sensor[1] base=0x200C
[id|pad|value|status|pad]          [id|pad|value|status|pad]
         ▲                                  ▲
       0x2004                             0x2010
       均满足 4 字节对齐
```

| 成员 | 偏移 | 典型加载 |
|---|---:|---|
| id | 0 | `ldrb w0,[x0]` |
| value | 4 | `ldr w0,[x0,#4]` |
| status | 8 | `ldrh w0,[x0,#8]` |

### 图 17：重新排列成员

```text
原始：  [id][pad pad pad][value value value value][status status][pad pad]
         1 +     3      +           4          +      2       +   2 =12 B
调整：  [value value value value][status status][id][pad]
                  4           +      2        + 1 + 1 =8 B
```

重新排列为 value、status、id 可将典型大小降为 8 B。不能随意改变已经约定好的外部 ABI。`__attribute__((packed))` 不是通用优化手段，可能带来未对齐访问问题；也不能解决网络字节序问题。

## 10. 内存复制

```c
void copy_bytes(uint8_t *dst,const uint8_t *src,size_t len) {
    while(len!=0) { *dst++=*src++; len--; }
}
```

```asm
copy_bytes:
    cbz x2,.Lend
.Lloop:
    ldrb w3,[x1],#1
    strb w3,[x0],#1
    subs x2,x2,#1
    b.ne .Lloop
.Lend:
    ret
```

### 图 18：字节复制的数据路径

```text
src:  [11] [22] [33] [44]     X1=0x1000
        │ LDRB
        ▼
       W3=0x11
        │ STRB
        ▼
dst:  [11] [00] [00] [00]     X0=0x2000（访存前）

执行后 X1=0x1001，X0=0x2001，X2 从 4 减为 3。
```

| 复制后 | dst 内容 | X1（src） | X0（dst） | X2 |
|---|---|---|---|---:|
| 初始 | 00 00 00 00 | 0x1000 | 0x2000 | 4 |
| 第1次 | 11 00 00 00 | 0x1001 | 0x2001 | 3 |
| 第2次 | 11 22 00 00 | 0x1002 | 0x2002 | 2 |
| 第3次 | 11 22 33 00 | 0x1003 | 0x2003 | 1 |
| 第4次 | 11 22 33 44 | 0x1004 | 0x2004 | 0 |

该教学函数要求有效且不重叠的源、目标区域；实际 memcpy 也不允许重叠，需要重叠时使用 memmove。库实现可能采用 LDP/STP、SIMD、循环展开等方式，不应假定本例与 libc 性能相当。

---

## 11. 完整实验工程

```bash
cd ~/Embedded-Edge-Gateway
mkdir -p labs/01_arm64/memory
cd labs/01_arm64/memory
```

```text
memory/
├── main.c
├── memory.c
├── memory.h
└── Makefile
```

### 11.1 memory.h

```c
#ifndef MEMORY_H
#define MEMORY_H
#include <stdint.h>
#include <stddef.h>

struct SensorData {
    uint8_t id;
    uint32_t value;
    uint16_t status;
};

int get_element(const int *arr,int index);
int sum_array(const int *arr,int len);
int sum_pointer(const int *p,int len);
int read_signed(const int8_t *p);
int read_unsigned(const uint8_t *p);
uint32_t get_sensor_value(const struct SensorData *sensor);
void copy_bytes(uint8_t *dst,const uint8_t *src,size_t len);
#endif
```

### 11.2 memory.c

```c
#include "memory.h"

int get_element(const int *arr,int index) {
    return arr[index];
}
int sum_array(const int *arr,int len) {
    int sum=0;
    for(int i=0;i<len;i++) sum+=arr[i];
    return sum;
}
int sum_pointer(const int *p,int len) {
    int sum=0;
    for(int i=0;i<len;i++) {
        sum+=*p;
        p++;
    }
    return sum;
}
int read_signed(const int8_t *p) { return *p; }
int read_unsigned(const uint8_t *p) { return *p; }
uint32_t get_sensor_value(const struct SensorData *sensor) {
    return sensor->value;
}
void copy_bytes(uint8_t *dst,const uint8_t *src,size_t len) {
    while(len!=0) {
        *dst++=*src++;
        len--;
    }
}
```

### 11.3 main.c

```c
#include <stdio.h>
#include <inttypes.h>
#include "memory.h"

int main(void) {
    int arr[5]={10,20,30,40,50};
    printf("arr[2] = %d\n",get_element(arr,2));
    printf("sum_array = %d\n",sum_array(arr,5));
    printf("sum_pointer = %d\n",sum_pointer(arr,5));

    int8_t signed_value=-1;
    uint8_t unsigned_value=0xff;
    printf("signed = %d\n",read_signed(&signed_value));
    printf("unsigned = %d\n",read_unsigned(&unsigned_value));

    struct SensorData sensor={.id=1,.value=300,.status=2};
    printf("sizeof(SensorData) = %zu\n",sizeof(struct SensorData));
    printf("offset id = %zu\n",offsetof(struct SensorData,id));
    printf("offset value = %zu\n",offsetof(struct SensorData,value));
    printf("offset status = %zu\n",offsetof(struct SensorData,status));
    printf("sensor value = %" PRIu32 "\n",get_sensor_value(&sensor));

    uint32_t endian_value=0x12345678;
    const unsigned char *bytes=(const unsigned char *)&endian_value;
    printf("Memory bytes: ");
    for(size_t i=0;i<sizeof(endian_value);i++)
        printf("%02x ",(unsigned int)bytes[i]);
    printf("\n");

    uint8_t src[4]={0x11,0x22,0x33,0x44};
    uint8_t dst[4]={0};
    copy_bytes(dst,src,sizeof(src));
    printf("Copied bytes: ");
    for(size_t i=0;i<sizeof(dst);i++)
        printf("%02x ",(unsigned int)dst[i]);
    printf("\n");
    return 0;
}
```

### 11.4 Makefile

```makefile
CC := aarch64-linux-gnu-gcc
CFLAGS := -Wall -Wextra -g -O0
LDFLAGS := -static
TARGET := main
OBJS := main.o memory.o

.PHONY: all clean
all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@

%.o: %.c memory.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJS) main_O2
```

Makefile 命令前使用 Tab。

### 11.5 编译运行

```bash
make
file main
qemu-aarch64 ./main
```

理论预期（尚未取得本机实验日志）：

```text
arr[2] = 30
sum_array = 150
sum_pointer = 150
signed = -1
unsigned = 255
sizeof(SensorData) = 12
offset id = 0
offset value = 4
offset status = 8
sensor value = 300
Memory bytes: 78 56 34 12
Copied bytes: 11 22 33 44
```

## 12. 反汇编与优化对比

```bash
aarch64-linux-gnu-objdump -d --disassemble=get_element main
aarch64-linux-gnu-objdump -d --disassemble=sum_array main
aarch64-linux-gnu-objdump -d --disassemble=sum_pointer main
aarch64-linux-gnu-objdump -d --disassemble=read_signed main
aarch64-linux-gnu-objdump -d --disassemble=read_unsigned main
aarch64-linux-gnu-objdump -d --disassemble=get_sensor_value main
aarch64-linux-gnu-objdump -d --disassemble=copy_bytes main
```

优化版独立编译，不覆盖 -O0 调试程序：

```bash
aarch64-linux-gnu-gcc -Wall -Wextra -g -O2 -static main.c memory.c -o main_O2
aarch64-linux-gnu-objdump -d --disassemble=get_element main_O2
aarch64-linux-gnu-objdump -d --disassemble=sum_array main_O2
aarch64-linux-gnu-objdump -d --disassemble=sum_pointer main_O2
```

典型 get_element 优化结果：

```asm
get_element:
    ldr w0,[x0,w1,sxtw #2]
    ret
```

典型 get_sensor_value 优化结果：

```asm
get_sensor_value:
    ldr w0,[x0,#4]
    ret
```

| 对比 | -O0 | -O2 |
|---|---|---|
| 参数与局部变量 | 常保存在栈中 | 多保存在寄存器中 |
| 地址计算 | 可能拆为多条 | 可能合并为 LDR 寻址 |
| 循环 | 贴近源码 | 可能用尾指针、倒计数、展开等 |
| 调试信息 | 通常较直观 | 变量可能被优化掉 |
| 简单叶子函数 | 可能有栈帧 | 可能无需栈帧 |

分析实际反汇编时：先找函数入口与栈帧，标出参数保存位置，识别循环比较、回跳与退出，计算每次有效地址，最后确认返回寄存器。不要强行把实际编译结果套进教学寄存器分配。

## 13. GDB 调试与命令速查

### 13.1 启动两个终端

终端一：

```bash
qemu-aarch64 -g 1234 ./main
```

终端二：

```bash
gdb-multiarch ./main
```

```gdb
set architecture aarch64
target remote localhost:1234
break *get_element
continue
```

QEMU 执行目标架构程序，GDB 通过远程协议读取状态、设置断点与控制单步。新程序地址可能与前面实验不同，应先反汇编确认。

### 13.2 数组入口参数与地址

```gdb
info registers x0 x1 sp pc
set $base = $x0
x/5wd $base
p/x $base
p/x $base+8
x/wd $base+8
p *(int *)$base
p ((int *)$base)[2]
```

在 get_element 入口，根据 AAPCS64，X0 是数组首地址，W1 是下标 2。预期数组值为 10、20、30、40、50，arr[2] 为 30。保存 `$base` 后，即便 X0 被返回值覆盖，也能查看仍处于生命周期内的数组。

### 图 19：GDB 数值加法与类型指针加法

```text
假设 X0=0x1000
字节偏移  0  1  2  3 |4  5  6  7 |8  9 10 11
          └── int0 ──┘└── int1 ──┘└── int2 ──┘
          ▲     ▲                  ▲
          X0    $x0+2              ((int*)$x0)+2
          1000  1002               1008
```

`p/x $x0+2` 是整数地址加法；`p/x ((int *)$x0)+2` 是按 int 大小缩放的指针加法。

### 13.3 单步观察循环

```gdb
break *sum_array
continue
disassemble sum_array
display/i $pc
display/x $sp
set $base = $x0
x/5wd $base
si
```

根据实际汇编找到 sum、i、arr 指针在栈中的位置。假设某条 `str w3,[sp,#12]` 确实是在保存 i，则可用 `x/wd $sp+12` 检查；不能直接把该偏移当作实测布局。

每轮记录：PC、i、当前 EA、加载的元素、sum、NZCV。到 CMP 前先查看操作数，执行 `si` 后查看标志位，再执行跳转验证 PC。

```gdb
info registers cpsr
p/x ($cpsr >> 28) & 0xf
x/i $pc
```

GDB 暴露的状态寄存器名称可能随目标变化，如 cpsr 不可用则检查 `info all-registers`。

接着调试指针遍历：

```gdb
break *sum_pointer
continue
disassemble sum_pointer
```

-O0 可能将 p 保存在栈中，-O2 可能改用其他寄存器或结束指针，不保证生成 `[x0],#4`。如果要看优化版本，退出本次调试，在两个终端都改用 main_O2 重新启动。

### 13.4 验证结构体成员偏移

```gdb
break *get_sensor_value
continue
x/12bx $x0
x/1bu $x0
x/1wu $x0+4
x/1hu $x0+8
p *(struct SensorData *)$x0
ptype /o struct SensorData
p sizeof(struct SensorData)
```

### 图 20：结构体内存预期（小端）

```text
偏移     00 01 02 03 04 05 06 07 08 09 10 11
内容     01 ?? ?? ?? 2c 01 00 00 02 00 ?? ??
         id          value=300   status=2
```

`??` 是不应作为有效数据解释的填充字节，不代表它们必然非零。`ptype /o` 可显示成员偏移、大小和空洞。

### 13.5 观察内存复制

```gdb
break *copy_bytes
continue
info registers x0 x1 x2
set $dst = $x0
set $src = $x1
x/4bx $src
x/4bx $dst
disassemble copy_bytes
```

单步到存储指令执行之后再次 `x/4bx $dst`，观察目标内存逐步变化。函数返回前后可使用 `finish`（如果当前已在函数内部）和 `x/4bx $dst` 对照结果。

### 13.6 常用 GDB 命令

| 命令 | 功能与使用场景 |
|---|---|
| `break *func` | 函数第一条指令处断点 |
| `break func` | 源码级函数断点，可能跳过序言 |
| `tbreak *地址` | 一次性断点 |
| `info breakpoints` | 查看断点编号及状态 |
| `delete 1` | 删除编号 1 的断点 |
| `c` / `continue` | 运行至下一断点或退出 |
| `si` | 执行一条机器指令，进入 BL |
| `ni` | 指令级单步，通常跨过函数调用 |
| `s` / `n` | 源码级单步进入/跨过 |
| `finish` | 执行至选中栈帧返回 |
| `info registers x0 x1 sp pc` | 观察指定寄存器 |
| `p/x $x0` | 十六进制显示寄存器值 |
| `p/d (int)$x0` | 按有符号 int 解释低 32 位 |
| `p/t $cpsr` | 二进制显示状态 |
| `x/5wd $base` | 五个 32 位有符号十进制值 |
| `x/12bx $x0` | 十二个十六进制字节 |
| `x/1hu $x0+8` | 一个无符号 16 位数 |
| `x/4gx $sp` | 四个 64 位十六进制值 |
| `x/s $x0` | 将寄存器内容作为字符串地址 |
| `x/5i $pc` | 查看五条指令 |
| `p ((int *)$base)[2]` | 类型化数组访问 |
| `set $base=$x0` | 保存到 GDB 便利变量 |
| `set $x0=20` | 修改目标寄存器（影响程序） |
| `display/i $pc` | 每次停止自动显示指令 |
| `info display` | 查看自动显示项目 |
| `undisplay 1` | 删除指定自动显示项目 |
| `disassemble /s sum_array` | 源码和汇编对照 |
| `bt` | 调用栈回溯 |
| `frame 1` | 选择编号 1 的栈帧 |
| `info args` / `info locals` | 查看参数/局部变量 |
| `ptype /o struct SensorData` | 查看结构体布局 |
| `watch 变量` | 写入导致表达式值改变时暂停（依赖目标支持） |
| `quit` | 退出 GDB |

#### x 命令格式

```text
x/nfu address
  n: 数量；f: 格式；u: 每单位大小
  格式 x=十六进制 d=有符号十进制 u=无符号十进制
       t=二进制 c=字符 s=字符串 i=指令
  单位 b=1B h=2B w=4B g=8B
```

GDB 允许格式与单位字母互换，例如 `x/4gx` 与 `x/4xg` 含义相同。`w` 在 GDB x 命令中固定表示 4 字节，不是目标机器指针大小。

`print` 计算表达式，`x` 按地址读取内存；如果 X0 保存整数 10，则 `p/d $x0` 显示 10，而 `x/s $x0` 尝试读地址 0xa，通常失败。此现象与上一节实际日志一致。

## 14. 工程应用与常见错误

| 知识点 | 工业网关中的用途 |
|---|---|
| 基址+偏移 | UART、MMIO 寄存器定位 |
| 字节序 | Modbus、Socket 协议编码 |
| 结构体对齐 | 驱动 ABI 与数据结构 |
| 指针遍历 | 采集缓冲区、ECG 样本处理 |
| 循环与拷贝 | 环形缓冲区、kfifo、数据传输 |
| 符号扩展 | 有符号传感器采样值解析 |

### 14.1 MMIO 地址计算预习

常见 QEMU virt PL011 UART 的基址为 0x09000000，FR 偏移为 0x18，TXFF 是 bit 5。实际平台必须以设备树和硬件文档确认。

```text
UART_BASE = 0x09000000
             +     0x18
             -----------
UART_FR   = 0x09000018
                │ 读取状态
                ▼
          检查 bit 5 (TXFF)
                │
        1: FIFO 满，等待
        0: 可以发送（仍遵循设备访问规范）
```

裸机与内核的 MMIO 访问区别于普通 RAM，需要正确的设备内存属性、访问宽度、屏障与设备规范。Linux 驱动使用 ioremap/readl/writel 等适当接口，不应直接把物理地址强转普通指针来访问。当前 QEMU user mode 程序也不能直接访问 QEMU system virt 的 UART 物理地址。

### 14.2 常见错误

- 指针加法重复乘 sizeof：`p+4` 对 int* 是 16 字节，而不是 4 字节。
- 把数组尾后位置当成有效元素访问。
- 混淆 LDR W 与 LDR X，读错宽度。
- 忘记 W 寄存器写入会清零 X 高位。
- 把负值错误地进行零扩展。
- 把前变址和后变址的访问顺序混淆。
- 未检查 len 就访问第一个数组元素。
- 将结构体 padding 当成协议数据；直接发送结构体可能泄露填充中的旧数据。
- 使用上一份 ELF 的断点地址调试新 ELF。
- 对栈中旧数据、GDB 优化变量显示作过度推断。

## 15. 知识总结与验收清单

四个核心地址公式（均表示字节地址的计算）：

```text
一维数组：EA = Base + index * sizeof(element)
二维数组：EA = Base + (row * COL + col) * sizeof(element)
结构体：  EA = Base + offsetof(member)
指针：    EA = Base + i * sizeof(*p)
```

| 指令 | 记忆重点 |
|---|---|
| LDR/STR | 加载/存储 |
| LDRB/LDRH | 小宽度零扩展 |
| LDRSB/LDRSH/LDRSW | 符号扩展 |
| STRB/STRH | 只写低位字节/半字 |
| LSL | 逻辑左移，常用于地址缩放 |
| SXTW/UXTW | 32 位符号/零扩展 |
| CMP/B.cond | 比较与条件分支 |
| SUBS/B.NE | 更新计数并判断循环退出 |
| CBZ/CBNZ | 零值判断 |

实验验收（完成后自行勾选）：

- [ ] 创建多文件工程并编译运行。
- [ ] 验证小端字节序。
- [ ] 反汇编 get_element、sum_array、sum_pointer。
- [ ] 对比 LDRB 和 LDRSB。
- [ ] 验证 sizeof 与 offsetof。
- [ ] 对比 -O0、-O2 寻址形式。
- [ ] 使用 GDB 查看数组并计算指针偏移。
- [ ] 单步观察循环寄存器、NZCV 和 PC。
- [ ] 用 ptype /o 查看结构体。
- [ ] 单步观察 copy_bytes 的目标缓冲区变化。

下一小节：Chapter 01-G 位运算与硬件寄存器操作（AND、ORR、EOR、BIC、LSL、LSR、ASR、UBFX、BFI 与 Read-Modify-Write）。

---

## 16. 思考题

1. Load/Store 架构是什么？
2. 当前 ARM64 Linux 中 int 和指针分别占几个字节？
3. 大端和小端有什么区别？
4. LDR W0 和 LDR X0 的区别是什么？
5. LDRB W0 和 LDRSB W0 加载 FF 后的 X0 分别是什么？
6. 普通 LDR/STR 更新 NZCV 吗？
7. 普通偏移、前变址、后变址的区别是什么？
8. 为什么 int 数组寻址常使用 LSL #2？
9. SXTW 和 UXTW 有什么区别？
10. int* 的 p++ 地址变化是多少？
11. arr[i] 和 *(arr+i) 有什么关系？数组与指针是否完全相同？
12. CPU 如何实现 for 循环？
13. 为什么 SUBS 可以简化循环？入口 CBZ 有何意义？
14. while 与 do-while 有何区别？
15. matrix[2][3] 的 [1][2] 相对基址偏移是多少？
16. int (*)[3] 和 int** 有什么区别？
17. SensorData 为什么占 12 B 而不是 7 B？
18. 为什么结构体末尾需要填充？
19. 为什么不直接用普通结构体发送网络报文？
20. x/4bx 与 x/1wx 有何区别？
21. GDB 中 $x0+2 与 ((int*)$x0)+2 有何区别？
22. 栈向低地址增长，为什么局部数组下标却向高地址增长？
23. memcpy 与 memmove 在重叠内存方面有什么区别？
24. 数组下标循环一定比指针循环慢吗？
25. 为什么 QEMU user mode 中不能直接读取 0x09000018 来访问 PL011？

## 17. 参考答案

1. 普通整数计算主要在寄存器中完成，内存通过加载存储指令访问。
2. int 为 4 B，指针为 8 B（LP64）。
3. 小端低有效字节在低地址，大端高有效字节在低地址。
4. 前者读取 4 B 并清零 X0 高 32 位，后者读取 8 B。
5. LDRB W0 得到 X0=0x00000000000000FF；LDRSB W0 得到 X0=0x00000000FFFFFFFF。若使用 LDRSB X0 才得到全 64 位的 FF。
6. 不更新。
7. 普通偏移不写回基址；前变址使用新地址并写回；后变址使用旧地址再写回。
8. int 为 4 B，左移 2 位相当于乘以 4。
9. SXTW 保留符号进行扩展，UXTW 高位补零。
10. 增加 4 字节，前提是指针运算合法。
11. 两个元素访问表达式等价，但数组对象与指针变量不同，sizeof 与类型可能不同。
12. 初始化、比较、条件分支、循环体、计数更新及无条件或条件回跳。
13. SUBS 同时减计数与更新 NZCV，B.NE 根据 Z 回跳。入口 CBZ 防止初始零计数被减成最大无符号值。
14. while 先判断，可能零次；do-while 先执行，至少一次。
15. (1*3+2)*4=20 B，即 0x14。
16. 前者指向一个 3 元素的连续 int 行，后者指向一个 int* 对象。
17. 1+3（内部填充）+4+2+2（末尾填充）=12 B。
18. 确保整体大小满足对齐要求，结构体数组的后续对象也正确对齐。
19. padding、字节序和 ABI 都可能不符合协议，应显式编解码各字段。
20. 前者分别显示四个字节，后者按目标字节序显示一个 32 位值。
21. 前者增加 2 B，后者增加 8 B。
22. 栈分配方向由 SP 调整决定，数组元素内部布局由 C 对象规则决定，两者独立。
23. memcpy 不允许重叠；memmove 保证重叠时也能正确复制。
24. 不一定，编译器可将两种形式转换为相似的机器代码。
25. user mode 模拟用户进程而非完整硬件平台；virt UART 属于 system mode 的设备地址空间。
