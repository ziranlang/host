/* Draw one list on several threads. Each thread runs the whole list and fills
 * its own band of rows, so the pixels equal those of a single thread. */
#ifndef ZIRAN_HOST_BANDS_H
#define ZIRAN_HOST_BANDS_H

#include "draw.h"
#include <SDL.h>

enum { DRAW_BANDS = 4 };

typedef struct {
  DrawSurface surface;
  const char *bytes;
  size_t size;
  SDL_Thread *thread;
  SDL_sem *start, *done;
  int stop, result;
} DrawBand;

typedef struct {
  DrawBand workers[DRAW_BANDS - 1];
  int count, started;
} DrawBands;

static int draw_worker(void *data) {
  DrawBand *band = data;
  for (;;) {
    SDL_SemWait(band->start);
    if (band->stop) {
      return 0;
    }
    band->result = draw_run(&band->surface, band->bytes, band->size);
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

static int draw_bands(DrawBands *b, DrawSurface *s, const char *bytes, size_t size) {
  if (!b->started) {
    draw_bands_start(b);
  }
  if (!b->count || size < 4096 || !draw_splits(s, bytes, size)) {
    return draw_run(s, bytes, size);
  }
  int bands = b->count + 1;
  for (int i = 0; i < b->count; i++) {
    DrawBand *band = &b->workers[i];
    DrawColumn *columns = band->surface.columns;
    int column_count = band->surface.column_count;
    band->surface = *s;
    band->surface.columns = columns;
    band->surface.column_count = column_count;
    band->surface.first_row = s->height * (i + 1) / bands;
    band->surface.last_row = s->height * (i + 2) / bands;
    band->bytes = bytes;
    band->size = size;
    SDL_SemPost(band->start);
  }
  s->last_row = s->height / bands;
  int ok = draw_run(s, bytes, size);
  s->last_row = s->height;
  for (int i = 0; i < b->count; i++) {
    SDL_SemWait(b->workers[i].done);
    ok = ok && b->workers[i].result;
  }
  return ok;
}

#endif
