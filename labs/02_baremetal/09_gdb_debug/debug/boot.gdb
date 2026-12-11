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
p/x (unsigned long)$sp & 0xf
tbreak *kernel_main
continue
printf "\n===== Enter kernel_main =====\n"
p/x $pc
p processed_count
p alarm_count
p boot_result
p sensors[0]
