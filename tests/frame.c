/* Run on a private display. This measures the software host in isolation.
 * cc -O3 -std=c99 tests/frame.c $(pkg-config --cflags --libs sdl2) -lm -o build/frame
 * ../../tools/private-app -s '-screen 0 1100x800x24' build/frame */
#ifdef NDEBUG
#error Tests require assertions
#endif
#include <SDL.h>
#include <assert.h>
#include <stdio.h>

static SDL_threadID main_thread;
static Uint64 waiting, updating;

static int timed_wait(SDL_sem *sem) {
  if (SDL_ThreadID() != main_thread) {
    return SDL_SemWait(sem);
  }
  Uint64 start = SDL_GetPerformanceCounter();
  int result = SDL_SemWait(sem);
  waiting += SDL_GetPerformanceCounter() - start;
  return result;
}

static int timed_update(SDL_Window *window) {
  Uint64 start = SDL_GetPerformanceCounter();
  int result = SDL_UpdateWindowSurface(window);
  updating += SDL_GetPerformanceCounter() - start;
  return result;
}

static int timed_region(SDL_Window *window, const SDL_Rect *rects, int count) {
  Uint64 start = SDL_GetPerformanceCounter();
  int result = SDL_UpdateWindowSurfaceRects(window, rects, count);
  updating += SDL_GetPerformanceCounter() - start;
  return result;
}

#define SDL_UpdateWindowSurfaceRects timed_region
#define SDL_SemWait timed_wait
#define SDL_UpdateWindowSurface timed_update
#include "../bands.h"
#include "../present.h"
#undef SDL_UpdateWindowSurfaceRects
#undef SDL_SemWait
#undef SDL_UpdateWindowSurface

enum { W = 1024, H = 742, TILE = 32, FRAMES = 400, STAGES = 6 };

static int compare(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

static void measure(SDL_Window *window, int moving, int upload, int combined) {
  DrawSurface s = {0}, reference = {0};
  DrawBands bands = {0};
  DrawColor texture[TILE * TILE];
  for (int i = 0; i < TILE * TILE; i++) {
    texture[i] = (DrawColor){i, i * 7, i * 13, 255};
  }
  assert(draw_texture(&s, 1, TILE, (const char *)texture, sizeof texture));
  assert(draw_texture(&reference, 1, TILE, (const char *)texture, sizeof texture));
  static int32_t list[20000] = {DRAW_CLEAR, -1, W, H, DRAW_STATE, 1};
  int n = 5 + DRAW_STATE_WORDS;
  for (int y = 0; y < H; y += TILE) {
    for (int x = 0; x < W; x += TILE) {
      DrawColor white = {255, 255, 255, 255};
      DrawVertex vertices[4] = {{x, y, 0, 0, white},
                                {x, y + TILE, 0, 1, white},
                                {x + TILE, y + TILE, 1, 1, white},
                                {x + TILE, y, 1, 0, white}};
      list[n++] = DRAW_SHAPE | (4 << 8);
      memcpy(list + n, vertices, sizeof vertices);
      n += sizeof vertices / sizeof *list;
    }
  }
  double sample[STAGES][FRAMES];
  int slow[STAGES] = {0};
  double ms = 1000.0 / SDL_GetPerformanceFrequency();
  for (int frame = -20; frame < FRAMES; frame++) {
    if (moving == 2) {
      /* Move a translucent cursor over the same textured background. */
      int x = 400 + (frame & 15);
      DrawColor tint = {255, 160, 16, 220};
      DrawVertex cursor[4] = {{x, 310, 0, 0, tint},
                              {x, 398, 0, 1, tint},
                              {x + 88, 398, 1, 1, tint},
                              {x + 88, 310, 1, 0, tint}};
      if (frame == -20) {
        list[n++] = DRAW_SHAPE | (4 << 8);
        n += 4 * DRAW_VERTEX_WORDS;
      }
      memcpy(list + n - 4 * DRAW_VERTEX_WORDS, cursor, sizeof cursor);
    } else if (moving) {
      float shift = (float)(frame & 15);
      for (int at = 6 + DRAW_STATE_WORDS; at < n; at += 1 + 4 * DRAW_VERTEX_WORDS) {
        for (int k = 0; k < 4; k++) {
          float u = (k >= 2 ? 1.0f : 0.0f) + shift / TILE;
          memcpy(list + at + k * DRAW_VERTEX_WORDS + 2, &u, sizeof u);
        }
      }
    }
    waiting = updating = 0;
    Uint64 start = SDL_GetPerformanceCounter();
    if (upload) {
      texture[0].r++;
      assert(draw_texture(&s, 2, TILE, (const char *)texture, sizeof texture));
    }
    Uint64 drawn, shown;
    if (combined) {
      assert(draw_window(&bands, &s, (const char *)list, n * 4, window));
      shown = SDL_GetPerformanceCounter();
      drawn = shown - updating;
    } else {
      assert(draw_bands(&bands, &s, (const char *)list, n * 4));
      drawn = SDL_GetPerformanceCounter();
      assert(show_canvas(window, &s));
      shown = SDL_GetPerformanceCounter();
    }
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
    }
    Uint64 end = SDL_GetPerformanceCounter();
    if (frame < 0) {
      continue;
    }
    double values[] = {ms * (drawn - start - waiting),
                       ms * waiting,
                       ms * (shown - drawn - updating),
                       ms * updating,
                       ms * (end - shown),
                       ms * (end - start)};
    for (int i = 0; i < STAGES; i++) {
      sample[i][frame] = values[i];
      slow[i] += values[i] > 1000.0 / 300;
    }
  }
  assert(draw_run(&reference, (const char *)list, n * 4));
  assert(!memcmp(s.pixels, reference.pixels, W * H * sizeof(DrawColor)));
  const char *names[] = {"draw", "wait", "convert", "update", "events", "total"};
  printf("%s, %d frames, %d threads. Times in ms\n",
         moving == 2
             ? (combined ? "overlay region (draw includes conversion)" : "overlay full")
         : combined ? "scrolling (draw includes conversion)"
         : moving   ? "scrolling"
         : upload   ? "unused upload"
                    : "unchanged",
         FRAMES, bands.count + 1);
  for (int i = 0; i < STAGES; i++) {
    double *v = sample[i];
    qsort(v, FRAMES, sizeof *v, compare);
    printf("%s p50 %.3f p95 %.3f p99 %.3f max %.3f over budget %d\n", names[i],
           v[FRAMES / 2 - 1], v[FRAMES * 95 / 100 - 1], v[FRAMES * 99 / 100 - 1],
           v[FRAMES - 1], slow[i]);
  }
  draw_bands_free(&bands);
  draw_free(&reference);
  draw_free(&s);
}

int main(void) {
  assert(!SDL_Init(SDL_INIT_VIDEO));
  main_thread = SDL_ThreadID();
  SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
  SDL_Window *window = SDL_CreateWindow("frame", 0, 0, W, H, SDL_WINDOW_SHOWN);
  assert(window);
  measure(window, 0, 0, 0);
  measure(window, 0, 1, 0);
  measure(window, 1, 0, 0);
  measure(window, 1, 0, 1);
  measure(window, 2, 0, 0);
  measure(window, 2, 0, 1);
  SDL_DestroyWindow(window);
  SDL_Quit();
}
