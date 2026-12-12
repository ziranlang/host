#ifndef ZIRAN_HOST_CHANNEL_H
#define ZIRAN_HOST_CHANNEL_H
#include "zx/runtime.h"
#include <stdlib.h>

/* FIFO for cooperative ZX tasks. A monotonically increasing receipt survives
 * wraparound and queue growth. The caller serializes mutations. */
typedef struct {
  ZxValue *items;
  size_t head, count, capacity;
  uint64_t posted, read;
} ZxChannel;

static inline void zx_channel_mark(void *p, void (*mark)(ZxValue)) {
  ZxChannel *c = p;
  for (size_t i = 0; i < c->count; i++) {
    mark(c->items[(c->head + i) % c->capacity]);
  }
}

static inline void zx_channel_free(void *p) {
  ZxChannel *c = p;
  free(c->items);
  free(c);
}

static inline uint64_t zx_channel_send(ZxChannel *c, ZxValue value) {
  if (c->count == c->capacity) {
    size_t capacity = c->capacity ? c->capacity * 2 : 8;
    if (capacity < c->capacity || capacity > SIZE_MAX / sizeof *c->items) {
      return 0;
    }
    ZxValue *items = malloc(capacity * sizeof *items);
    if (!items) {
      return 0;
    }
    for (size_t i = 0; i < c->count; i++) {
      items[i] = c->items[(c->head + i) % c->capacity];
    }
    free(c->items);
    c->items = items;
    c->head = 0;
    c->capacity = capacity;
  }
  c->items[(c->head + c->count++) % c->capacity] = value;
  return ++c->posted;
}

static inline ZxValue zx_channel_receive(ZxChannel *c, int consume) {
  if (!c->count) {
    return zx_void();
  }
  ZxValue value = c->items[c->head];
  if (consume) {
    c->head = (c->head + 1) % c->capacity;
    c->count--;
    c->read = c->posted - c->count;
  }
  return value;
}
#endif
