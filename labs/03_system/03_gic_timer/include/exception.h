#ifndef EXCEPTION_H
#define EXCEPTION_H
#define TF_SIZE 288
#define TF_SP 248
#define TF_ELR 256
#define TF_SPSR 264
#define TF_ESR 272
#define TF_FAR 280
#ifndef __ASSEMBLER__
#include <stdint.h>
#include <stddef.h>
struct TrapFrame {
    uint64_t x[31];
    uint64_t sp, elr, spsr, esr, far;
};
_Static_assert(sizeof(struct TrapFrame) == TF_SIZE, "Invalid TrapFrame size");
_Static_assert(TF_SIZE % 16 == 0, "Invalid stack alignment");
_Static_assert(offsetof(struct TrapFrame, sp) == TF_SP, "Invalid sp offset");
_Static_assert(offsetof(struct TrapFrame, elr) == TF_ELR, "Invalid elr offset");
_Static_assert(offsetof(struct TrapFrame, spsr) == TF_SPSR, "Invalid spsr offset");
_Static_assert(offsetof(struct TrapFrame, esr) == TF_ESR, "Invalid esr offset");
_Static_assert(offsetof(struct TrapFrame, far) == TF_FAR, "Invalid far offset");
void exception_init(void);
void trigger_sync_exception(void);
void sync_handler(struct TrapFrame *tf);
void irq_handler(struct TrapFrame *tf);
uint64_t exception_self_test(void);
extern volatile uint64_t exception_count;
#endif
#endif
