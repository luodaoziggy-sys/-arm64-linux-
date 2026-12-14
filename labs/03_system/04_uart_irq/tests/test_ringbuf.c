#include <stdio.h>
#include <assert.h>
#include "ringbuf.h"
int main(void)
{
    struct RingBuffer rb;
    uint8_t value;
    ring_init(&rb);
    assert(ring_empty(&rb) && ring_count(&rb) == 0);
    assert(!ring_pop(&rb, &value));
    for (uint32_t i = 0; i < 255; i++) assert(ring_push(&rb, (uint8_t)i));
    assert(ring_full(&rb) && ring_count(&rb) == 255);
    assert(!ring_push(&rb, 0));
    for (uint32_t i = 0; i < 100; i++) {
        assert(ring_pop(&rb, &value)); assert(value == (uint8_t)i);
    }
    for (uint32_t i = 255; i < 355; i++) assert(ring_push(&rb, (uint8_t)i));
    assert(ring_full(&rb));
    for (uint32_t i = 100; i < 355; i++) {
        assert(ring_pop(&rb, &value)); assert(value == (uint8_t)i);
    }
    assert(ring_empty(&rb) && ring_count(&rb) == 0);
    puts("Ring Buffer test: PASS");
    return 0;
}
