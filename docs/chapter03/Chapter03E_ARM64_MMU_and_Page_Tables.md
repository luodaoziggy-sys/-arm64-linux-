# Chapter 03-E：ARM64 MMU、多级页表与地址转换

> 嵌入式 Linux 工业边缘网关课程 | 第三章第 5 节 | 原理与简化实验

本节承接 V0.2 网关，复用 xv6 Sv39 的知识，重点理解 ARM64 页表及 Linux 设备驱动中的 MMIO。保持 V0.2 工程不变，不实现真实 MMU 启动、页表分配器、Stage 2 或缺页处理。

## 1. 学习目标

掌握 VA/PA、四级索引、Table/Block/Page 描述符、TTBR/TCR/MAIR/SCTLR、设备内存与 ioremap。重点是驱动开发，不要求背诵全部寄存器位域。

## 2. 为什么当前裸机可以直接访问物理地址

当前 QEMU virt：Cortex-A57、单核、EL1h、128 MiB RAM、secure=off、virtualization=off，EL1 MMU 未开启，且没有 Stage 2 转换。

```c
static inline void mmio_write32(uintptr_t addr, uint32_t value)
{
    *(volatile uint32_t *)addr = value;
}
```

```text
STR [0x09000000] → 无 EL1 页表转换 → 系统物理地址 → UART_DR
```

| 区域 | 物理地址 |
|---|---|
| GICD | 0x08000000 |
| GICC | 0x08010000 |
| UART | 0x09000000 |
| RTC | 0x09010000 |
| RAM 起点 | 0x40000000 |
| ELF 入口 | 0x40080000 |
| RAM 结束（不含） | 0x48000000 |

地址是当前平台的定义，不可直接移植到其他开发板。MMU 关闭也不意味着处理器不存在任何内存属性或访问限制。

## 3. MMU 的作用

```text
CPU 发出 VA
    ↓
MMU / TLB ── 未命中时查询 RAM 中的页表
    ↓ 地址转换 + 权限检查 + 内存属性
PA ──────┬── RAM
         └── MMIO
```

同一虚拟地址在不同进程中可以映射不同物理页。MMU 负责地址转换、访问权限、执行权限及内存属性；操作系统通过建立不同页表实现进程隔离。

## 4. 与 xv6 Sv39 对比

| 项目 | xv6 Sv39 | ARM64 本节 |
|---|---|---|
| VA 宽度 | 39 bit | 48 bit |
| 基本页 | 4 KiB | 4 KiB |
| 硬件层数 | 3 | 4 |
| 表项大小 | 8 B | 8 B |
| 根页表 | satp | TTBR0_EL1 / TTBR1_EL1 |
| 配置 | satp.MODE | TCR_EL1 |
| MMU 使能 | satp.MODE | SCTLR_EL1.M |
| 权限 | R/W/X/U | AP/PXN/UXN |
| 内存属性 | 依架构及扩展 | MAIR/AttrIndx/SH |
| TLB 维护 | SFENCE.VMA | TLBI 等 |

ARM64 不是固定四级页表；4 KiB、39 位 VA 时通常从 L1 开始。本文限定传统 48 位 VA、至多 48 位 PA、无 LPA2 等扩展、Stage 1。

## 5. 四级页表索引

4096 / 8 = 512 = 2^9，每级索引 9 位；页内偏移 12 位。4×9+12=48。

```text
63       48 47      39 38      30 29      21 20      12 11       0
+----------+----------+----------+----------+----------+----------+
| 高地址位 |    L0    |    L1    |    L2    |    L3    |  Offset  |
+----------+----------+----------+----------+----------+----------+
```

```c
l0 = (va >> 39) & 0x1FF;
l1 = (va >> 30) & 0x1FF;
l2 = (va >> 21) & 0x1FF;
l3 = (va >> 12) & 0x1FF;
offset = va & 0xFFF;
```

xv6 的 `PXSHIFT(level) = 12 + 9 * level` 从 Level 2 到 Level 0；ARM64 从 L0 到 L3。

| VA | L0 | L1 | L2 | L3 | Offset |
|---|---:|---:|---:|---:|---:|
| `0x40080234` | 0 | 1 | 0 | 128 | `0x234` |
| `0x9000018` | 0 | 0 | 72 | 0 | `0x18` |
| `0xFFFF000040080234` | 0 | 1 | 0 | 128 | `0x234` |

```text
TTBR0 → L0[0] → L1[1] → L2[0] → L3[128]
                                    ↓
                          PA base = 0x50000000
                          offset  = 0x234
                          PA      = 0x50000234
```

## 6. Table、Block、Page

| 层级 | 单个表项覆盖范围 | 有效描述符类型 |
|---|---:|---|
| L0 | 512 GiB | Table |
| L1 | 1 GiB | Table / Block |
| L2 | 2 MiB | Table / Block |
| L3 | 4 KiB | Page |

低两位 `00` 或 `10` 表示无效；`11` 在 L0-L2 表示 Table，在 L3 表示 Page；`01` 在 L1/L2 表示 Block（本配置）。Block 提前结束查询，输出地址加上对应块内偏移。128 MiB 对齐 RAM 若用 4 KiB 页需 32768 个叶子项，用 2 MiB Block 只需 64 个叶子项；这不是总页表占用。大块映射降低页表开销，但权限粒度变粗。

## 7. 页表描述符

```text
63..55  54   53   52..48  47........12  11  10   9:8  7:6  5  4:2  1:0
其他    UXN  PXN  其他    输出地址      nG  AF   SH   AP   NS Attr 类型
```

| 字段 | 作用 |
|---|---|
| Valid / Type | 有效性和描述符类别 |
| AttrIndx[4:2] | 选择 MAIR 属性 |
| AP[7:6] | 读写权限 |
| SH[9:8] | 共享属性 |
| AF[10] | Access Flag；未启用硬件 AF 更新时，AF=0 可触发访问标志异常 |
| nG[11] | 非全局映射，关联地址空间标识 |
| Output Address[47:12] | 4 KiB 页物理基地址 |
| PXN[53] / UXN[54] | 特权/非特权禁止执行 |

AP 基本权限（还受上级表限制、PAN 等影响）：

| AP | EL1 | EL0 |
|---|---|---|
| 00 | RW | 禁止 |
| 01 | RW | RW |
| 10 | RO | 禁止 |
| 11 | RO | RO |

典型内核 `.text` 为只读可执行，`.rodata` 为只读不可执行，`.data`、栈为可读写不可执行；MMIO 应设适当 Device 属性并禁止执行。链接脚本划分段，页表才提供硬件权限控制。

## 8. TTBR0 与 TTBR1

```text
0xFFFFFFFFFFFFFFFF ┐
                   │ 高地址：TTBR1，典型 Linux 内核映射
0xFFFF000000000000 ┘
                   未配置的地址范围
0x0000FFFFFFFFFFFF ┐
                   │ 低地址：TTBR0，典型 Linux 用户映射
0x0000000000000000 ┘
```

48 位 VA、TBI 关闭示例。TTBR0 不等于 EL0，TTBR1 不等于 EL1；选择取决于地址和 TCR。进程切换通常切换用户页表，内核映射通常共享。ASID 可使 TLB 区分不同地址空间；内核安全机制可能改变典型切换细节。

## 9. TCR 与 SCTLR

| TCR 字段 | 功能 |
|---|---|
| T0SZ/T1SZ | 64 减去对应 VA 宽度 |
| TG0/TG1 | 页粒度（编码不同，不能直接照搬） |
| EPD0/EPD1 | 控制对应页表硬件查询 |
| IPS | 输出物理地址大小 |
| SH0/SH1 | 页表查询共享属性 |
| IRGN/ORGN | 页表查询缓存属性 |

T0SZ=16 → 48 位；T0SZ=25 → 39 位。SCTLR_EL1.M/C/I 分别在 bit 0/2/12，控制 MMU、数据缓存相关行为、指令缓存。不要直接在 V0.2 中设置 M：代码、栈及向量未建立映射时可能立即异常。

## 10. MAIR：Normal 与 Device Memory

| 属性 | Normal | Device |
|---|---|---|
| 用途 | RAM、代码、堆栈 | UART、GIC、GPIO |
| 缓存 | 可配置缓存或非缓存 | 不采用普通 RAM 缓存语义 |
| 推测访问 | 可按架构规则发生 | 严格限制设备访问 |
| 副作用 | 通常无 | 如读 UART_DR 消费 FIFO |

`volatile` 仅约束编译器，不建立地址映射、不设 Device 属性、不提供跨核互斥或硬件屏障。

MAIR_EL1 由 8 个 8-bit 属性字段组成。AttrIndx 为 3-bit，选中对应字段。

```text
MAIR = 0x000000000044FF00
Attr7 Attr6 Attr5 Attr4 Attr3 Attr2 Attr1 Attr0
 00    00    00    00    00    44    FF    00
                               ↑     ↑     ↑
                         Normal NC  WB   Device
```

| AttrIndx | 编码 | 含义 |
|---:|---|---|
| 0 | 00 | Device-nGnRnE |
| 1 | FF | Normal inner/outer write-back，read/write allocate |
| 2 | 44 | Normal inner/outer non-cacheable |

Device 编码 00=nGnRnE，04=nGnRE，08=nGRE，0C=GRE。nG 禁止聚合，nR 禁止该属性规则下的重排，nE 禁止提前写应答。Device 类型也不意味着任意访问都无需屏障。

## 11. Linux ioremap 与 MMIO

```text
设备 PA → ioremap → 内核 VA (__iomem) → readl/writel → MMU Device 映射 → 硬件
```

示意（不要操作已经被系统驱动占用的 UART）：

```c
void __iomem *base = ioremap(0x09000000, 0x1000);
if (!base)
    return -ENOMEM;
uint32_t flags = readl(base + 0x18);
/* 这里只演示 API，写寄存器须依据设备规范。 */
iounmap(base);
```

`readl/writel` 提供平台规定的 MMIO 访问语义；不能用普通指针或 volatile 随意替代。实际驱动应获取资源、处理失败及所有权，并按设备要求处理访问顺序。

设备树示例（假设父节点 #address-cells=2、#size-cells=2；不是当前 QEMU 的真实新增设备）：

```dts
my_device@a000000 {
    compatible = "gateway,sensor-device";
    reg = <0x0 0x0a000000 0x0 0x1000>;
};
```

```c
static int my_probe(struct platform_device *pdev)
{
    void __iomem *base = devm_platform_ioremap_resource(pdev, 0);
    if (IS_ERR(base))
        return PTR_ERR(base);
    return 0;
}
```

资源管理接口可在解绑时自动释放相关映射。完整 Platform Driver 留到第八章。

## 12. 开启 MMU 的概念流程

建立页表（代码、栈、数据、向量、MMIO）→ MAIR → TCR → TTBR → 必要的页表可见性同步、TLB 维护 → SCTLR.M → ISB。真实启动还取决于原有缓存和转换状态；这是概念流程，不是可直接执行的初始化序列。

Identity Mapping：VA=PA，但仍然经过地址转换、权限检查及内存属性配置。常用于启动过渡。

## 13. Lab：宿主机四级页表模拟

```bash
cd ~/Embedded-Edge-Gateway/labs/03_system
mkdir -p 05_mmu
cd 05_mmu
```

创建 `page_walk.c`。下方是完整代码，较课堂版补充了断言、空输出指针检查及边界测试。模拟物理地址 0x1000~0x4000 对应四张数组，不是实际 RAM 地址。0x50000000 也是虚构的物理页，不会被解引用。本程序仅支持单条低地址 4 KiB 页映射，不能当成真实 MMU、通用页表分配器或权限检查器。

```c
#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>
#include <assert.h>

#define PAGE_SIZE 4096U
#define PTE_COUNT 512U
#define PTE_VALID (1ULL << 0)
#define PTE_TYPE (1ULL << 1)
#define PTE_AF (1ULL << 10)
#define PTE_ATTR(n) ((uint64_t)(n) << 2)
#define PTE_ADDR_MASK 0x0000FFFFFFFFF000ULL

/* Four arrays model tables at fictional physical addresses 0x1000..0x4000. */
static uint64_t tables[4][PTE_COUNT];
_Static_assert(sizeof(tables[0]) == PAGE_SIZE, "table size");

static uint64_t get_index(uint64_t va, unsigned int level)
{
    return (va >> (39U - level * 9U)) & 0x1FFU;
}

static uint64_t *get_table(uint64_t pa)
{
    switch (pa) {
    case 0x1000: return tables[0];
    case 0x2000: return tables[1];
    case 0x3000: return tables[2];
    case 0x4000: return tables[3];
    default: return NULL;
    }
}

/* Single mapping only; not a general page allocator. */
static void build_mapping(uint64_t va, uint64_t pa)
{
    for (unsigned int level = 0; level < 3; level++) {
        uint64_t index = get_index(va, level);
        uint64_t next_table = 0x1000ULL * (level + 2U);
        tables[level][index] = next_table | PTE_VALID | PTE_TYPE;
    }
    uint64_t index = get_index(va, 3);
    tables[3][index] = (pa & PTE_ADDR_MASK) | PTE_VALID |
                      PTE_TYPE | PTE_AF | PTE_ATTR(1);
}

/* Only TTBR0-style 48-bit low VA and table/page descriptors. */
static int page_walk(uint64_t root_pa, uint64_t va, uint64_t *pa)
{
    if ((va >> 48) != 0 || pa == NULL)
        return -1;
    uint64_t *table = get_table(root_pa);
    for (unsigned int level = 0; level < 4; level++) {
        if (table == NULL)
            return -1;
        uint64_t index = get_index(va, level);
        uint64_t pte = table[index];
        printf("L%u index=%" PRIu64 " PTE=0x%016" PRIx64 "\n",
               level, index, pte);
        if (!(pte & PTE_VALID) || !(pte & PTE_TYPE))
            return -1;
        uint64_t address = pte & PTE_ADDR_MASK;
        if (level == 3) {
            *pa = address | (va & (PAGE_SIZE - 1U));
            return 0;
        }
        table = get_table(address);
    }
    return -1;
}

int main(void)
{
    uint64_t va = 0x40080000ULL, pa = 0x50000000ULL;
    uint64_t result = 0;
    build_mapping(va, pa);
    printf("Virtual address: 0x%" PRIx64 "\n", va + 0x234);
    int rc = page_walk(0x1000, va + 0x234, &result);
    if (rc == 0)
        printf("Physical address: 0x%" PRIx64 "\n", result);
    else
        puts("Translation fault");
    assert(rc == 0 && result == 0x50000234ULL);

    puts("\nUnmapped address test:");
    rc = page_walk(0x1000, va + PAGE_SIZE, &result);
    if (rc != 0)
        puts("Translation fault");
    assert(rc != 0);

    /* Additional checks: invalid root, unsupported VA, page boundaries. */
    assert(page_walk(0x9000, va, &result) != 0);
    assert(page_walk(0x1000, 0xFFFF000040080000ULL, &result) != 0);
    assert(page_walk(0x1000, va, &result) == 0 && result == pa);
    assert(page_walk(0x1000, va + 4095, &result) == 0 && result == pa + 4095);
    puts("Page walk tests: PASS");
    return 0;
}
```

## 14. 编译及实际运行结果

```bash
gcc -std=c11 -Wall -Wextra -Werror -g -O0 -fsanitize=undefined page_walk.c -o page_walk
./page_walk
gcc -std=c11 -Wall -Wextra -Werror -g -O2 -fsanitize=undefined page_walk.c -o page_walk_O2
./page_walk_O2
```

本次实际使用宿主机 GCC 编译运行 O0/O2，两个版本输出一致，断言全部通过，无 UBSan 报告。

```text
Virtual address: 0x40080234
L0 index=0 PTE=0x0000000000002003
L1 index=1 PTE=0x0000000000003003
L2 index=0 PTE=0x0000000000004003
L3 index=128 PTE=0x0000000050000407
Physical address: 0x50000234

Unmapped address test:
L0 index=0 PTE=0x0000000000002003
L1 index=1 PTE=0x0000000000003003
L2 index=0 PTE=0x0000000000004003
L3 index=129 PTE=0x0000000000000000
Translation fault
L0 index=0 PTE=0x0000000000002003
L1 index=1 PTE=0x0000000000003003
L2 index=0 PTE=0x0000000000004003
L3 index=128 PTE=0x0000000050000407
L0 index=0 PTE=0x0000000000002003
L1 index=1 PTE=0x0000000000003003
L2 index=0 PTE=0x0000000000004003
L3 index=128 PTE=0x0000000050000407
Page walk tests: PASS
```

## 15. 最后一级描述符解析

```text
0x50000407 = 0x50000000 (PA base)
           | 0x400      (AF)
           | 0x004      (AttrIndx=1)
           | 0x002      (Type)
           | 0x001      (Valid)
```

`pte & 0x0000FFFFFFFFF000ULL` 得到 0x50000000，加上（或按位或）0x234 得到 0x50000234。因为页基地址已对齐，低 12 位为零，OR 与加法等价。

如果 Valid 清零，模拟程序返回失败；如果 AF 清零，真实硬件可能产生 Access Flag Fault（取决于配置），但本程序没有模拟 AF 或 AP 检查，也没有模拟 TLB、MAIR、Block、TTBR1。

## 16. GDB 实验

使用宿主机普通 GDB，不需要 QEMU 或 ARM64 交叉调试器。

```gdb
# gdb ./page_walk
break page_walk
run
p/x root_pa
p/x va
p/x tables[0][0]
p/x tables[1][1]
p/x tables[2][0]
p/x tables[3][128]
p sizeof(tables[0])
p sizeof(tables[0][0])
p/x tables[3][129]
```

预期依次为 0x1000、0x40080234、0x2003、0x3003、0x4003、0x50000407、4096、8、0。使用 `next` 观察局部变量 level、index、pte；在每轮已完成赋值后检查 `p/x pte`。`finish` 返回 main 后检查 `p/x result`，预期 0x50000234。继续运行进入未映射页检查。当前环境未安装 GDB，此处为预期调试过程，不是实际 GDB 日志。

## 17. Linux 软件页表抽象

| Linux | ARM64 四级配置 |
|---|---|
| PGD | L0 |
| P4D | 折叠 |
| PUD | L1 |
| PMD | L2 |
| PTE | L3 |

| API | 用途 |
|---|---|
| ioremap | 建立 MMIO 映射 |
| readl/writel | 访问设备寄存器 |
| virt_to_phys | 适用的内核直接映射地址转换，并非任意 VA |
| copy_from_user/copy_to_user | 内核与用户空间间的数据复制，需检查返回值 |
| mmap | 建立用户地址空间映射 |

## 18. 验收清单

- [ ] 理解 Sv39 与 ARM64 页表差异
- [ ] 掌握四级索引计算
- [ ] 区分 Table/Block/Page
- [ ] 理解 TTBR、TCR、SCTLR
- [ ] 理解 MAIR 与 AttrIndx
- [ ] 理解 Normal/Device 及 volatile 的边界
- [ ] 在自己的 Ubuntu 主机运行模拟代码
- [ ] 理解 ioremap/readl/writel

## 19. 思考题（答案置于文末）

1. MMU 除了地址转换还负责什么？
2. 为什么 48 位 VA、4 KiB 页需要四级？
3. 为什么每张完整页表有 512 项？
4. ARM64 和 Sv39 的层级方向？
5. Table、Block、Page 的区别？
6. 为何 Linux 通常分 TTBR0 和 TTBR1？
7. T0SZ=16 的意义？
8. MAIR 的作用？
9. AttrIndx 如何选择属性？
10. 为何 UART 不应映射为普通可缓存 RAM？
11. volatile 能代替内存属性吗？
12. Linux 为什么不直接解引用设备 PA？
13. ioremap 和 readl 的区别？
14. 恒等映射等于 MMU 关闭吗？
15. 为何不能无页表直接开启 MMU？
16. virt_to_phys 能转换任意 VA 吗？
17. 模拟程序能验证 AF 或 AP 权限吗？
18. 为什么 PA 基地址与偏移可用 OR？

## 20. 参考答案

1. 权限检查、执行限制与内存属性控制，支持进程隔离。
2. 48-12=36，四个 9 位索引。
3. 4096/8=512。
4. L0→L3 与 Level 2→Level 0。
5. 分别指向下级表、映射大块、映射基本页。
6. 区分用户地址空间和通常共享的内核映射。
7. 低地址范围宽度 48 位。
8. 保存八种内存属性编码。
9. 选取 MAIR 中对应的 8 位字段。
10. 访问可能产生副作用，需要符合设备访问规则。
11. 不能，它只约束编译器相关访问。
12. 内核访问使用 VA，需要合适设备映射。
13. 前者建立映射，后者访问寄存器。
14. 不等于，仍需地址转换和权限检查。
15. 取指、栈、异常向量等可能无法转换。
16. 不能，仅适用于接口规定的地址类型。
17. 不能，只验证有限的表项查找及地址拼接。
18. 页基地址低 12 位为零，偏移不超过 4095。

## 21. 本节完成情况与下一节

宿主机 O0/O2 模拟测试已通过；实际 ARM64 硬件地址转换、GDB 调试未验证。本节未修改 V0.2 工程。第三章理论与讲义进度 5/6，下一节 03-F：Cache、TLB 与内存屏障，重点理解一致性、False Sharing、原子操作和 DMB/DSB/ISB。

延伸阅读（官方文档入口）：
- ARM Architecture Reference Manual for A-profile architecture: https://developer.arm.com/documentation/ddi0487/latest/
- Linux ARM64 memory layout: https://docs.kernel.org/arch/arm64/memory.html
- Linux device I/O: https://docs.kernel.org/driver-api/device-io.html
