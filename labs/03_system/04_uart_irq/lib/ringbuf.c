#include "ringbuf.h"
_Static_assert(RING_CAPACITY >= 2, "Ring capacity too small");
_Static_assert((RING_CAPACITY & RING_MASK) == 0, "Capacity must be power of two");
void ring_init(struct RingBuffer *rb) { rb->head = 0; rb->tail = 0; }
int ring_push(struct RingBuffer *rb, uint8_t value)
{
    uint32_t head = rb->head;
    uint32_t next = (head + 1U) & RING_MASK;
    if (next == rb->tail) return 0;
    rb->data[head] = value;
    rb->head = next;
    return 1;
}
int ring_pop(struct RingBuffer *rb, uint8_t *value)
{
    uint32_t tail = rb->tail;
    if (tail == rb->head) return 0;
    *value = rb->data[tail];
    rb->tail = (tail + 1U) & RING_MASK;
    return 1;
}
uint32_t ring_count(const struct RingBuffer *rb) { return (rb->head - rb->tail) & RING_MASK; }
int ring_empty(const struct RingBuffer *rb) { return rb->head == rb->tail; }
int ring_full(const struct RingBuffer *rb) { return ((rb->head + 1U) & RING_MASK) == rb->tail; }
