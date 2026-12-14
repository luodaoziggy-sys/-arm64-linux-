#include <stdint.h>
#include "mmio.h"
#include "gic.h"
#define GICD_BASE 0x08000000UL
#define GICC_BASE 0x08010000UL
#define GICD_CTLR       0x000
#define GICD_TYPER      0x004
#define GICD_ISENABLER  0x100
#define GICD_ICENABLER  0x180
#define GICD_ICPENDR    0x280
#define GICD_ICACTIVER  0x380
#define GICD_IPRIORITYR 0x400
#define GICD_ITARGETSR  0x800
#define GICD_ICFGR      0xC00
#define GICC_CTLR       0x000
#define GICC_PMR        0x004
#define GICC_BPR        0x008
#define GICC_IAR        0x00C
#define GICC_EOIR       0x010
static uint32_t irq_count;
static inline void gic_barrier(void)
{
    __asm__ volatile("dsb sy\nisb" ::: "memory");
}
static int gic_valid_irq(uint32_t intid)
{
    return intid < irq_count && intid < GIC_SPECIAL_IRQ;
}
uint32_t gic_get_irq_count(void) { return irq_count; }
void gic_enable_irq(uint32_t intid)
{
    if (!gic_valid_irq(intid)) return;
    mmio_write32(GICD_BASE + GICD_ISENABLER + (intid / 32U)*4U,
                 1U << (intid % 32U));
}
void gic_disable_irq(uint32_t intid)
{
    if (!gic_valid_irq(intid)) return;
    mmio_write32(GICD_BASE + GICD_ICENABLER + (intid / 32U)*4U,
                 1U << (intid % 32U));
}
void gic_clear_pending(uint32_t intid)
{
    if (!gic_valid_irq(intid)) return;
    mmio_write32(GICD_BASE + GICD_ICPENDR + (intid / 32U)*4U,
                 1U << (intid % 32U));
}
void gic_set_priority(uint32_t intid, uint8_t priority)
{
    if (!gic_valid_irq(intid)) return;
    mmio_write8(GICD_BASE + GICD_IPRIORITYR + intid, priority);
}
void gic_set_target(uint32_t intid, uint8_t cpu_mask)
{
    if (intid < 32U || !gic_valid_irq(intid)) return;
    mmio_write8(GICD_BASE + GICD_ITARGETSR + intid, cpu_mask);
}
/* Call with SPI disabled; single-core configuration only. */
void gic_set_level_trigger(uint32_t intid)
{
    if (intid < 32U || !gic_valid_irq(intid)) return;
    uintptr_t addr = GICD_BASE + GICD_ICFGR + (intid / 16U)*4U;
    uint32_t shift = (intid % 16U)*2U;
    mmio_write32(addr, mmio_read32(addr) & ~(2U << shift));
}
uint32_t gic_acknowledge(void)
{
    return mmio_read32(GICC_BASE + GICC_IAR);
}
void gic_end_interrupt(uint32_t iar)
{
    __asm__ volatile("dsb sy" ::: "memory");
    mmio_write32(GICC_BASE + GICC_EOIR, iar);
    __asm__ volatile("dsb sy" ::: "memory");
}
/* QEMU virt, GICv2 without security extensions, CPU0, cold boot. */
void gic_init(void)
{
    mmio_write32(GICC_BASE + GICC_CTLR, 0);
    mmio_write32(GICD_BASE + GICD_CTLR, 0);
    gic_barrier();
    uint32_t typer = mmio_read32(GICD_BASE + GICD_TYPER);
    irq_count = 32U * ((typer & 0x1FU) + 1U);
    if (irq_count > GIC_SPECIAL_IRQ) irq_count = GIC_SPECIAL_IRQ;
    for (uint32_t i = 0; i < irq_count; i += 32U) {
        uint32_t mask = i == 0 ? 0xFFFF0000U : 0xFFFFFFFFU;
        if (irq_count - i < 32U) mask &= (1U << (irq_count-i))-1U;
        mmio_write32(GICD_BASE + GICD_ICENABLER + (i/32U)*4U, mask);
        mmio_write32(GICD_BASE + GICD_ICPENDR + (i/32U)*4U, mask);
        mmio_write32(GICD_BASE + GICD_ICACTIVER + (i/32U)*4U, mask);
    }
    for (uint32_t id = 16U; id < irq_count; id++) {
        gic_set_priority(id, 0xA0U);
        if (id >= 32U) gic_set_target(id, 0x01U);
    }
    mmio_write32(GICC_BASE + GICC_PMR, 0xFFU);
    mmio_write32(GICC_BASE + GICC_BPR, 0);
    mmio_write32(GICD_BASE + GICD_CTLR, 1);
    mmio_write32(GICC_BASE + GICC_CTLR, 1);
    gic_barrier();
}
