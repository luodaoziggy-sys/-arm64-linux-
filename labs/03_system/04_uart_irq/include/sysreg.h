#ifndef SYSREG_H
#define SYSREG_H

#include <stdint.h>

#define DEFINE_SYSREG_READER(name, reg)   \
static inline uint64_t name(void)         \
{                                        \
    uint64_t value;                      \
                                         \
    __asm__ volatile(                    \
        "mrs %0, " #reg                   \
        : "=r"(value)                    \
    );                                   \
                                         \
    return value;                        \
}


DEFINE_SYSREG_READER(read_currentel, CurrentEL)

DEFINE_SYSREG_READER(read_spsel, SPSel)

DEFINE_SYSREG_READER(read_daif, DAIF)

DEFINE_SYSREG_READER(read_sctlr, SCTLR_EL1)

DEFINE_SYSREG_READER(read_vbar, VBAR_EL1)

DEFINE_SYSREG_READER(read_mpidr, MPIDR_EL1)

DEFINE_SYSREG_READER(read_cntfrq, CNTFRQ_EL0)


#endif