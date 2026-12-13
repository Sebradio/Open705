/* A byte ring between two tasks (netcon.c, web.c): one puts, the other
 * takes. Every look is made with the scheduler's critical section held,
 * copies too (at most a TCP segment, a few microseconds), so either side
 * may also empty it. The size is a power of 2: the counters run free and
 * wrap. */
#ifndef RING_H
#define RING_H

#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"

struct ring {
    uint8_t *buf;
    uint32_t size, head, tail;          /* head: written to; tail: read from; free-running */
};

static inline uint32_t ring_put(struct ring *r, const void *p, uint32_t n)
{
    const uint8_t *s = p;
    uint32_t room, i;

    taskENTER_CRITICAL();
    room = r->size - (r->head - r->tail);
    if (n > room)
        n = room;
    for (i = 0; i < n; i++)
        r->buf[(r->head + i) % r->size] = s[i];
    r->head += n;
    taskEXIT_CRITICAL();
    return n;
}

/* a copy of at most @n bytes, left in the ring; ring_drop takes them */
static inline uint32_t ring_peek(struct ring *r, void *p, uint32_t n)
{
    uint8_t *d = p;
    uint32_t have, i;

    taskENTER_CRITICAL();
    have = r->head - r->tail;
    if (n > have)
        n = have;
    for (i = 0; i < n; i++)
        d[i] = r->buf[(r->tail + i) % r->size];
    taskEXIT_CRITICAL();
    return n;
}

static inline void ring_drop(struct ring *r, uint32_t n)
{
    taskENTER_CRITICAL();
    r->tail += n;
    taskEXIT_CRITICAL();
}

static inline uint32_t ring_get(struct ring *r, void *p, uint32_t n)
{
    n = ring_peek(r, p, n);
    ring_drop(r, n);
    return n;
}

static inline uint32_t ring_used(struct ring *r)
{
    uint32_t n;

    taskENTER_CRITICAL();
    n = r->head - r->tail;
    taskEXIT_CRITICAL();
    return n;
}

static inline uint32_t ring_room(struct ring *r)
{
    return r->size - ring_used(r);
}

static inline void ring_empty(struct ring *r)
{
    taskENTER_CRITICAL();
    r->tail = r->head;
    taskEXIT_CRITICAL();
}

#endif
