#include <stdint.h>

#include "sysreg.h"
#include "kprintf.h"
#include "cpu.h"

void cpu_show_state(void)
{
    uint64_t el = read_currentel();
    uint64_t spsel = read_spsel();
    uint64_t daif = read_daif();
    uint64_t sctlr = read_sctlr();
    uint64_t vbar = read_vbar();
    uint64_t mpidr = read_mpidr();
    uint64_t cntfrq = read_cntfrq();

    kprintf("\n===== CPU State =====\n");

    kprintf(
        "CurrentEL : EL%u\n",
        (unsigned int)((el >> 2) & 3)
    );

    kprintf(
        "SPSel     : %u\n",
        (unsigned int)(spsel & 1)
    );

    kprintf(
        "DAIF      : 0x%llX\n",
        (unsigned long long)daif
    );

    kprintf(
        "IRQ mask  : %u\n",
        (unsigned int)((daif >> 7) & 1)
    );

    kprintf(
        "SCTLR_EL1 : 0x%016llX\n",
        (unsigned long long)sctlr
    );

    kprintf(
        "MMU       : %u\n",
        (unsigned int)(sctlr & 1)
    );

    kprintf(
        "DCache    : %u\n",
        (unsigned int)((sctlr >> 2) & 1)
    );

    kprintf(
        "ICache    : %u\n",
        (unsigned int)((sctlr >> 12) & 1)
    );

    kprintf(
        "VBAR_EL1  : %p\n",
        (void *)(uintptr_t)vbar
    );

    kprintf(
        "MPIDR_EL1 : 0x%llX\n",
        (unsigned long long)mpidr
    );

    kprintf(
        "CNTFRQ    : %llu Hz\n",
        (unsigned long long)cntfrq
    );

    kprintf("=====================\n\n");
}