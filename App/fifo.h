/* Single-producer / single-consumer byte FIFO (lock free, size must be a power of two). */
#ifndef FIFO_H
#define FIFO_H
#include <stdint.h>
#include <string.h>

typedef struct {
    uint8_t *buf;
    uint32_t mask;
    volatile uint32_t head;   /* written by producer */
    volatile uint32_t tail;   /* written by consumer */
} fifo_t;

static inline void fifo_init(fifo_t *f, uint8_t *buf, uint32_t size_pow2)
{ f->buf = buf; f->mask = size_pow2 - 1; f->head = f->tail = 0; }
static inline uint32_t fifo_count(const fifo_t *f) { return f->head - f->tail; }
static inline uint32_t fifo_space(const fifo_t *f) { return f->mask + 1 - (f->head - f->tail); }
/* consumer side only: drop everything buffered so far */
static inline void fifo_flush(fifo_t *f) { f->tail = f->head; }

static inline uint32_t fifo_write(fifo_t *f, const uint8_t *d, uint32_t n)
{
    uint32_t sp = fifo_space(f);
    if (n > sp) n = sp;
    uint32_t h = f->head & f->mask, first = f->mask + 1 - h;
    if (first > n) first = n;
    memcpy(f->buf + h, d, first);
    memcpy(f->buf, d + first, n - first);
    f->head += n;
    return n;
}
static inline uint32_t fifo_read(fifo_t *f, uint8_t *d, uint32_t n)
{
    uint32_t c = fifo_count(f);
    if (n > c) n = c;
    uint32_t t = f->tail & f->mask, first = f->mask + 1 - t;
    if (first > n) first = n;
    memcpy(d, f->buf + t, first);
    memcpy(d + first, f->buf, n - first);
    f->tail += n;
    return n;
}
#endif
