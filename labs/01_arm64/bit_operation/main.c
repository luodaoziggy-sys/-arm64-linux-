#include <stdio.h>
#include <inttypes.h>
#include "bitops.h"

volatile uint32_t ctrl = 0;

static void print_register(const char* name, uint32_t value){

    printf("%-15s = 0x%08" PRIX32 "  ",
           name, value);

    for (int i = 7; i >= 0; i--)
    {
        printf("%u",
               (unsigned)((value >> i) & 1U));
    }

    printf("\n");

}


int main(void)
{
    print_register("Initial", ctrl);

    set_bits(&ctrl, CTRL_EN);
    print_register("Enable", ctrl);

    set_bits(&ctrl, CTRL_TX_EN | CTRL_RX_EN);
    print_register("Enable TX/RX", ctrl);

    set_bits(&ctrl, CTRL_IRQ_EN);
    print_register("Enable IRQ", ctrl);

    clear_bits(&ctrl, CTRL_RX_EN);
    print_register("Disable RX", ctrl);

    toggle_bits(&ctrl, CTRL_TX_EN);
    print_register("Toggle TX", ctrl);

    set_mode(&ctrl, 2U);
    print_register("Set MODE=2", ctrl);

    printf("MODE = %" PRIu32 "\n",
           extract_mode(ctrl));

    printf("IRQ = %d\n",
           test_bits(&ctrl, CTRL_IRQ_EN));

    printf("TX  = %d\n",
           test_bits(&ctrl, CTRL_TX_EN));

    return 0;
}