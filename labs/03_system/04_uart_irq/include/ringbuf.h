#ifndef RINGBUF_H
#define RINGBUF_H
#include <stdint.h>
#define RING_CAPACITY 256U
#define RING_MASK (RING_CAPACITY - 1U)
struct RingBuffer {
    uint8_t data[RING_CAPACITY];
    volatile uint32_t head, tail;
};
/* Caller serializes access; not a multicore lock-free queue. */
void ring_init(struct RingBuffer *rb);
int ring_push(struct RingBuffer *rb, uint8_t value);
int ring_pop(struct RingBuffer *rb, uint8_t *value);
uint32_t ring_count(const struct RingBuffer *rb);
int ring_empty(const struct RingBuffer *rb);
int ring_full(const struct RingBuffer *rb);
#endif
