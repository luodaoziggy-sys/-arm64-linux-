#include <stdint.h>

const  char boot_manager[] = "Hello ARM64";

uint32_t initialized_value = 100;
uint32_t zero = 0;


uint32_t samplebuf[16];

uint64_t global_sum;

uint32_t add_val(uint32_t a, uint32_t b){
    return a+b;
}