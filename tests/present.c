/* Build from modules/host with
 * cc -std=c99 -O3 tests/present.c \
 *   $(pkg-config --cflags --libs sdl2) -lm -o "$TMPDIR/present"
 * Run on a private display. */
#ifdef NDEBUG
#error Tests require assertions
#endif
#include <SDL.h>

static int updates;

static int count_update(SDL_Window *window) {
  updates++;
  return SDL_UpdateWindowSurface(window);
}

#define SDL_UpdateWindowSurface count_update
#include "../bands.h"
#undef SDL_UpdateWindowSurface
#include <assert.h>
#include <stdio.h>

static int compare_time(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

static void check(SDL_Window *window, int w, int h, int bench) {
  DrawSurface draw = {0};
  assert(draw_canvas(&draw, w, h, NULL, 0));
  for (int i = 0; i < w * h; i++) {
    draw.pixels[i] = (DrawColor){i, i >> 8, i * 31, i * 17};
  }
  SDL_Surface *dest = SDL_GetWindowSurface(window);
  assert(dest);
  SDL_Surface *ref =
      SDL_CreateRGBSurfaceWithFormat(0, dest->w, dest->h, 32, dest->format->format);
  SDL_Surface *src = SDL_CreateRGBSurfaceWithFormatFrom(draw.pixels, w, h, 32, w * 4,
                                                        SDL_PIXELFORMAT_RGBA32);
  assert(ref && src && !SDL_SetSurfaceBlendMode(src, SDL_BLENDMODE_NONE));
  updates = 0;
  for (int n = 0; n < 4; n++) {
    if (n != 3) {
      draw.pixels[w * h - 1 - n].r ^= 127;
      draw.pixels[8 + n].g ^= 255;
    }
    assert(!SDL_BlitScaled(src, NULL, ref, NULL));
    assert(show_canvas(window, &draw));
    assert(updates == n + 1);
    dest = SDL_GetWindowSurface(window);
    for (int y = 0; y < dest->h; y++) {
      assert(!memcmp((char *)dest->pixels + y * dest->pitch,
                     (char *)ref->pixels + y * ref->pitch,
                     dest->w * dest->format->BytesPerPixel));
    }
  }
  if (bench) {
    DrawSurface alternate = {0};
    assert(draw_canvas(&alternate, w, h, NULL, 0));
    memset(alternate.pixels, 127, w * h * 4);
    for (int dense = 0; dense < 2; dense++) {
      double times[11];
      for (int n = 0; n < 11; n++) {
        Uint64 start = SDL_GetPerformanceCounter();
        for (int i = 0; i < 40; i++) {
          draw.pixels[i * w + i].b++;
          assert(show_canvas(window, dense && (i & 1) ? &alternate : &draw));
        }
        times[n] = 1000.0 * (SDL_GetPerformanceCounter() - start) /
                   SDL_GetPerformanceFrequency() / 40;
      }
      qsort(times, 11, sizeof *times, compare_time);
      printf("%dx%d %s %s median %.4f ms/present\n", w, h,
             SDL_GetPixelFormatName(dest->format->format), dense ? "full" : "sparse",
             times[5]);
    }
    draw_free(&alternate);
  }
  SDL_FreeSurface(src);
  SDL_FreeSurface(ref);
  draw_free(&draw);
}

/* Exercise a full split, an identical list, a small overlay, a different
 * background and an invalid texture. Never assume the surface kept pixels. */
static void check_bands(SDL_Window *window, int w, int h) {
  DrawBands bands = {0};
  DrawSurface draw = {0}, reference = {0};
  int32_t list[2048] = {DRAW_CLEAR, 0x123456, w, h, DRAW_STATE};
  int n = 5 + DRAW_STATE_WORDS;
  for (int i = 0; i < 64; i++) {
    float top = i * h / 64, bottom = top + 5;
    DrawColor color = {i * 3, 255 - i, i, 255};
    DrawVertex quad[] = {{0, top, 0, 0, color},
                         {0, bottom, 0, 0, color},
                         {w, bottom, 0, 0, color},
                         {w, top, 0, 0, color}};
    list[n++] = DRAW_SHAPE | (4 << 8);
    memcpy(list + n, quad, sizeof quad);
    n += sizeof quad / sizeof *list;
  }
  const char *bytes = (const char *)list;
  updates = 0;
  for (int frame = 0; frame < 4; frame++) {
    if (frame == 2) {
      list[n - 1] ^= 255;
    } else if (frame == 3) {
      list[1] ^= 0xffffff;
    }
    SDL_Surface *dest = SDL_GetWindowSurface(window);
    assert(dest && !SDL_FillRect(dest, NULL, 0));
    assert(draw_run(&reference, bytes, n * 4));
    assert(draw_window(&bands, &draw, bytes, n * 4, window));
    assert(updates == frame + 1);
    assert(!memcmp(draw.pixels, reference.pixels, w * h * 4));
    dest = SDL_GetWindowSurface(window);
    assert(dest);
    SDL_Surface *ref =
        SDL_CreateRGBSurfaceWithFormat(0, dest->w, dest->h, 32, dest->format->format);
    SDL_Surface *src = SDL_CreateRGBSurfaceWithFormatFrom(
        reference.pixels, w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32);
    assert(ref && src && !SDL_SetSurfaceBlendMode(src, SDL_BLENDMODE_NONE));
    assert(!SDL_BlitScaled(src, NULL, ref, NULL));
    for (int y = 0; y < dest->h; y++) {
      assert(!memcmp((char *)dest->pixels + y * dest->pitch,
                     (char *)ref->pixels + y * ref->pitch,
                     dest->w * dest->format->BytesPerPixel));
    }
    SDL_FreeSurface(src);
    SDL_FreeSurface(ref);
  }
  list[1]++;
  assert(draw_window(&bands, &draw, bytes, n * 4, NULL));
  list[5] = 99;
  assert(!draw_window(&bands, &draw, bytes, n * 4, window));
  assert(updates == 4);
  draw_bands_free(&bands);
  draw_free(&reference);
  draw_free(&draw);
}

int main(void) {
  assert(!SDL_Init(SDL_INIT_VIDEO));
  SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
  SDL_Window *window = SDL_CreateWindow("present", 0, 0, 1920, 1080, SDL_WINDOW_SHOWN);
  assert(window);
  check(window, 1920, 1080, 1);
  SDL_SetWindowSize(window, 801, 601);
  check(window, 801, 601, 1);
  check(window, 417, 313, 0);
  check_bands(window, 801, 601);
  check_bands(window, 417, 313);
  SDL_DestroyWindow(window);
  SDL_Quit();
}
