/* Draw one list on several threads. Each thread runs the whole list and fills
 * its own band of rows, so the pixels equal those of a single thread. */
#ifndef ZIRAN_HOST_BANDS_H
#define ZIRAN_HOST_BANDS_H

#include "draw.h"
#include "present.h"
#include <SDL.h>

enum { DRAW_BANDS = 4 };

typedef struct {
  DrawSurface surface;
  DrawOutput output;
  const char *bytes;
  size_t size;
  SDL_Thread *thread;
  SDL_sem *start, *done;
  int stop, result;
} DrawBand;

typedef struct {
  DrawBand workers[DRAW_BANDS - 1];
  int count, started;
  /* Only this window has seen the entire cached command list. */
  SDL_Window *presented;
  const DrawSurface *canvas;
} DrawBands;

/* Look for a stable background of large textured rectangles. Both parts must
 * establish their own state, and the clear supplies all starting pixels.
 * Wait for a second use before allocating or copying a canvas during pans. */
static void draw_layer(DrawSurface *s, const char *bytes, size_t size) {
  DrawLayer *layer = s->layer;
  if (layer) {
    layer->active = 0;
  }
  size_t pixels = (size_t)s->width * s->height;
  uint32_t op;
  memcpy(&op, bytes, 4);
  if (op != DRAW_CLEAR || pixels < 65536 || pixels > 4 * 1024 * 1024) {
    return;
  }
  size_t at = DRAW_CLEAR_BYTES;
  float area = 0;
  for (;;) {
    if (size - at < 4) {
      return;
    }
    memcpy(&op, bytes + at, 4);
    if (op != DRAW_STATE) {
      return;
    }
    if (at == DRAW_LAYER_LIMIT || size - at < DRAW_PAIR_BYTES) {
      break;
    }
    int32_t texture;
    memcpy(&texture, bytes + at + 4, 4);
    const char *shape = bytes + at + (1 + DRAW_STATE_WORDS) * 4;
    memcpy(&op, shape, 4);
    if (!texture || op != (DRAW_SHAPE | (4 << 8))) {
      break;
    }
    DrawVertex v[4];
    memcpy(v, shape + 4, sizeof v);
    float w = fabsf(v[2].x - v[0].x), h = fabsf(v[2].y - v[0].y);
    if (!(w >= s->width / 8 && h >= s->height / 8)) {
      break;
    }
    area += w * h;
    at += DRAW_PAIR_BYTES;
  }
  if (area < pixels * .5f) {
    return;
  }
  if (!layer) {
    s->layer = layer = calloc(1, sizeof *layer);
    if (!layer) {
      return;
    }
  }
  if (layer->size != at || memcmp(layer->commands, bytes, at)) {
    memcpy(layer->commands, bytes, at);
    layer->size = at;
    layer->ready = 0;
    return;
  }
  if (pixels > layer->capacity) {
    DrawColor *next = realloc(layer->pixels, pixels * sizeof *next);
    if (!next) {
      return;
    }
    layer->pixels = next;
    layer->capacity = pixels;
  }
  layer->active = 1;
}

/* Each worker saves or restores only its own rows. The saved image becomes
 * reusable once all workers have completed the same successful frame. */
static int draw_rows(DrawSurface *s, const char *bytes, size_t size, DrawOutput out) {
  DrawLayer *layer = s->layer;
  if (layer && layer->active) {
    size_t first = (size_t)s->first_row * s->width;
    size_t length = (size_t)(s->last_row - s->first_row) * s->width * sizeof(DrawColor);
    if (layer->ready) {
      memcpy(s->pixels + first, layer->pixels + first, length);
    } else {
      if (!draw_run(s, bytes, layer->size)) {
        return 0;
      }
      memcpy(layer->pixels + first, s->pixels + first, length);
    }
    bytes += layer->size;
    size -= layer->size;
  }
  if (!draw_run(s, bytes, size)) {
    return 0;
  }
  if (out.pixels) {
    copy_rgb(out, s);
  }
  return 1;
}

static int draw_worker(void *data) {
  DrawBand *band = data;
  for (;;) {
    SDL_SemWait(band->start);
    if (band->stop) {
      return 0;
    }
    band->result = draw_rows(&band->surface, band->bytes, band->size, band->output);
    SDL_SemPost(band->done);
  }
}

static void draw_bands_start(DrawBands *b) {
  int wanted = SDL_GetCPUCount() - 1;
  wanted = wanted > DRAW_BANDS - 1 ? DRAW_BANDS - 1 : wanted;
  for (b->started = 1; b->count < wanted; b->count++) {
    DrawBand *band = &b->workers[b->count];
    band->start = SDL_CreateSemaphore(0);
    band->done = SDL_CreateSemaphore(0);
    band->thread =
        band->start && band->done ? SDL_CreateThread(draw_worker, "draw", band) : NULL;
    if (!band->thread) {
      SDL_DestroySemaphore(band->start);
      SDL_DestroySemaphore(band->done);
      return;
    }
  }
}

static void draw_bands_free(DrawBands *b) {
  for (int i = 0; i < b->count; i++) {
    DrawBand *band = &b->workers[i];
    band->stop = 1;
    SDL_SemPost(band->start);
    SDL_WaitThread(band->thread, NULL);
    SDL_DestroySemaphore(band->start);
    SDL_DestroySemaphore(band->done);
    free(band->surface.columns);
  }
  *b = (DrawBands){0};
}

/* An unchanged prefix can have a different cursor or overlay at the end.
 * Include both tails so moving or removing a shape restores the old pixels.
 * Lines have different endpoint rounding. Leave them and clears to full replay. */
typedef struct {
  int left, top, right, bottom;
} DrawBounds;

static int draw_tail_bounds(const char *bytes, size_t size, DrawBounds *box) {
  while (size >= 4) {
    uint32_t head;
    memcpy(&head, bytes, 4);
    bytes += 4;
    size -= 4;
    if (head == DRAW_STATE && size >= DRAW_STATE_WORDS * 4) {
      bytes += DRAW_STATE_WORDS * 4;
      size -= DRAW_STATE_WORDS * 4;
      continue;
    }
    unsigned count = head >> 8;
    if ((head & 255) != DRAW_SHAPE || (count != 3 && count != 4) ||
        size < count * sizeof(DrawVertex)) {
      return 0;
    }
    for (unsigned i = 0; i < count; i++) {
      float x, y;
      memcpy(&x, bytes, 4);
      memcpy(&y, bytes + 4, 4);
      if (!(x > -1e5f && x < 1e5f && y > -1e5f && y < 1e5f)) {
        return 0;
      }
      if (x < box->left) {
        box->left = (int)floorf(x);
      }
      if (x > box->right) {
        box->right = (int)ceilf(x);
      }
      if (y < box->top) {
        box->top = (int)floorf(y);
      }
      if (y > box->bottom) {
        box->bottom = (int)ceilf(y);
      }
      bytes += sizeof(DrawVertex);
      size -= sizeof(DrawVertex);
    }
  }
  return !size;
}

/* The saved list was validated, starts with a clear and sets its own state.
 * Compare whole commands so a later state change covers all following shapes.
 * For a narrow band the caller alone can redraw it without a worker wakeup. */
static int draw_overlay(DrawSurface *s, const char *bytes, size_t size) {
  size_t common = size < s->frame_size ? size : s->frame_size;
  if (common < 4096 || memcmp(s->frame, bytes, common / 2)) {
    return 0;
  }
  size_t at = 0;
  while (at < common) {
    uint32_t head;
    memcpy(&head, s->frame + at, 4);
    size_t length = (1 + draw_payload_words(head)) * 4;
    if (length > common - at || memcmp(s->frame + at, bytes + at, length)) {
      break;
    }
    at += length;
  }
  DrawBounds box = {s->width, s->height, 0, 0};
  if (!draw_tail_bounds(s->frame + at, s->frame_size - at, &box) ||
      !draw_tail_bounds(bytes + at, size - at, &box)) {
    return 0;
  }
  int left = box.left < 0 ? 0 : box.left;
  int right = box.right > s->width ? s->width : box.right;
  int first = box.top < 0 ? 0 : box.top;
  int last = box.bottom > s->height ? s->height : box.bottom;
  if (last <= first || right <= left || last - first > s->height / DRAW_BANDS) {
    return 0;
  }
  s->first_row = first;
  s->last_row = last;
  s->first_col = left;
  s->last_col = right;
  return 1;
}

/* Split by estimated work, keeping a uniform cost for the canvas itself.
 * Bound the adjustment to half a band on either side of an even split. */
static void draw_boundaries(const DrawSurface *s, const DrawLoad *load, int bands,
                            int *rows) {
  double background = (double)s->width * s->height / DRAW_BINS;
  double total = background * DRAW_BINS;
  for (int i = 0; i < DRAW_BINS; i++) {
    total += load->cost[i];
  }
  rows[0] = 0;
  rows[bands] = s->height;
  int bin = 0;
  double before = 0;
  for (int i = 1; i < bands; i++) {
    double target = total * i / bands;
    while (bin < DRAW_BINS - 1 && before + background + load->cost[bin] < target) {
      before += background + load->cost[bin++];
    }
    double part = (target - before) / (background + load->cost[bin]);
    int row = (int)((bin + part) * s->height / DRAW_BINS);
    int even = s->height * i / bands, shift = s->height / (2 * bands);
    rows[i] = row < even - shift   ? even - shift
              : row > even + shift ? even + shift
                                   : row;
  }
}

static int draw_bands_run(DrawBands *b, DrawSurface *s, const char *bytes, size_t size,
                          SDL_Window *window, int *converted, SDL_Rect *area) {
  /* The canvas is still presented by the window on a hit. No hash collisions
   * or borrowed command buffers: compare the complete list, byte for byte. */
  if (size && size == s->frame_size && !memcmp(s->frame, bytes, size)) {
    return 1;
  }
  if (!b->started) {
    draw_bands_start(b);
  }
  if (size <= s->frame_capacity && draw_overlay(s, bytes, size)) {
    /* These bounds unite old and new tails, including erased shapes. */
    *area = (SDL_Rect){s->first_col, s->first_row, s->last_col - s->first_col,
                       s->last_row - s->first_row};
    int ok = draw_run(s, bytes, size);
    s->first_col = s->last_col = 0;
    s->first_row = 0;
    s->last_row = s->height;
    if (ok) {
      memcpy(s->frame, bytes, size);
      s->frame_size = size;
    }
    return ok;
  }
  DrawLoad load = {0};
  if (!b->count || size < 4096 || !draw_splits(s, bytes, size, &load)) {
    return draw_run(s, bytes, size);
  }
  DrawOutput out = {0};
  if (window) {
    out = draw_output(SDL_GetWindowSurface(window), s);
    *converted = out.pixels != NULL;
  }
  int bands = b->count + 1, rows[DRAW_BANDS + 1];
  draw_layer(s, bytes, size);
  draw_boundaries(s, &load, bands, rows);
  for (int i = 0; i < b->count; i++) {
    DrawBand *band = &b->workers[i];
    DrawColumn *columns = band->surface.columns;
    int column_count = band->surface.column_count;
    band->surface = *s;
    band->surface.columns = columns;
    band->surface.column_count = column_count;
    band->surface.first_row = rows[i + 1];
    band->surface.last_row = rows[i + 2];
    band->output = out;
    band->bytes = bytes;
    band->size = size;
    SDL_SemPost(band->start);
  }
  s->last_row = rows[1];
  int ok = draw_rows(s, bytes, size, out);
  s->last_row = s->height;
  /* A worker can still be asleep when our rows are done. Take its start
   * token if it has not claimed this frame. No other thread can then touch
   * that band. Check all pending bands before blocking on running ones. */
  unsigned local = 0;
  for (int i = 0; i < b->count; i++) {
    DrawBand *band = &b->workers[i];
    if (SDL_SemTryWait(band->start) == 0) {
      local |= 1u << i;
      band->result = draw_rows(&band->surface, bytes, size, out);
    }
  }
  for (int i = 0; i < b->count; i++) {
    DrawBand *band = &b->workers[i];
    if (!(local & (1u << i))) {
      SDL_SemWait(band->done);
    }
    band->output = (DrawOutput){0};
    ok = ok && band->result;
  }
  if (s->layer && s->layer->active) {
    s->layer->ready = ok;
  }
  /* draw_splits excluded GPU commands and resizes. Require an initial clear
   * and an explicit state before any shape, so no incoming pixels or state
   * affect replay. Bound storage to one full raylib command buffer. */
  int32_t prefix[5];
  memcpy(prefix, bytes, sizeof prefix);
  if (ok && size <= 65536 * 4 && prefix[0] == DRAW_CLEAR && prefix[4] == DRAW_STATE) {
    if (size > s->frame_capacity) {
      char *next = realloc(s->frame, size);
      if (!next) {
        return ok;
      }
      s->frame = next;
      s->frame_capacity = size;
    }
    memcpy(s->frame, bytes, size);
    s->frame_size = size;
  }
  return ok;
}

static inline int draw_window(DrawBands *b, DrawSurface *s, const char *bytes,
                              size_t size, SDL_Window *window) {
  int converted = 0, direct = 0;
  SDL_Rect area = {0};
  int continuous = b->presented == window && b->canvas == s;
  /* Offscreen draws and failures break the chain even if the list is cached. */
  b->presented = NULL;
  if (!draw_bands_run(b, s, bytes, size, window, &converted, &area)) {
    return 0;
  }
  if (!window) {
    return 1;
  }
  if (!present_canvas(window, s, converted, continuous ? &area : NULL, &direct)) {
    return 0;
  }
  if (direct && s->frame_size) {
    b->presented = window;
    b->canvas = s;
  }
  return 1;
}

static inline int draw_bands(DrawBands *b, DrawSurface *s, const char *bytes,
                             size_t size) {
  return draw_window(b, s, bytes, size, NULL);
}

#endif
