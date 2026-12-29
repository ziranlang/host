#ifndef ZIRAN_HOST_PRESENT_H
#define ZIRAN_HOST_PRESENT_H

#include "draw.h"
#include <SDL.h>

/* Only the window thread accesses SDL. A worker borrows the pixel storage
 * for its own rows until the window thread joins it and updates the surface. */
typedef struct {
  Uint8 *pixels;
  int pitch;
} DrawOutput;

static inline DrawOutput draw_output(SDL_Surface *dest, const DrawSurface *draw) {
#if defined(__x86_64__) && defined(__GNUC__)
  if (dest && dest->format->format == SDL_PIXELFORMAT_RGB888 &&
      dest->w == draw->width && dest->h == draw->height && !SDL_MUSTLOCK(dest) &&
      !dest->clip_rect.x && !dest->clip_rect.y && dest->clip_rect.w == dest->w &&
      dest->clip_rect.h == dest->h && __builtin_cpu_supports("avx2")) {
    return (DrawOutput){dest->pixels, dest->pitch};
  }
#else
  (void)dest;
  (void)draw;
#endif
  return (DrawOutput){0};
}

#if defined(__x86_64__) && defined(__GNUC__)
#include <immintrin.h>

/* Shuffle RGBA into the window’s BGRX bytes, clearing X as SDL does. Compare
 * against the current surface, since SDL may rotate buffers after an update.
 * Avoid writing unchanged groups of 16 pixels but always present the frame. */
__attribute__((target("avx2"))) static void copy_rgb(DrawOutput dest,
                                                     const DrawSurface *draw) {
  const __m256i mask = _mm256_broadcastsi128_si256(
      _mm_setr_epi8(2, 1, 0, -1, 6, 5, 4, -1, 10, 9, 8, -1, 14, 13, 12, -1));
  for (int y = draw->first_row; y < draw->last_row; y++) {
    Uint8 *row = dest.pixels + y * dest.pitch;
    const DrawColor *src = draw->pixels + y * draw->width;
    int x = 0;
    for (; x + 16 <= draw->width; x += 16) {
      __m256i a =
          _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i_u *)(src + x)), mask);
      __m256i b = _mm256_shuffle_epi8(
          _mm256_loadu_si256((const __m256i_u *)(src + x + 8)), mask);
      __m256i_u *out = (__m256i_u *)(row + x * 4);
      __m256i diff = _mm256_or_si256(_mm256_xor_si256(a, _mm256_loadu_si256(out)),
                                     _mm256_xor_si256(b, _mm256_loadu_si256(out + 1)));
      if (!_mm256_testz_si256(diff, diff)) {
        _mm256_storeu_si256(out, a);
        _mm256_storeu_si256(out + 1, b);
      }
    }
    for (; x < draw->width; x++) {
      Uint32 pixel = (src[x].r << 16) | (src[x].g << 8) | src[x].b;
      memcpy(row + 4 * x, &pixel, 4);
    }
  }
}
#else
static inline void copy_rgb(DrawOutput dest, const DrawSurface *draw) {
  (void)dest;
  (void)draw;
}
#endif

/* The area describes changes since the last successful window update.
 * Still populate the entire current surface because SDL may rotate buffers. */
static inline int present_canvas(SDL_Window *window, const DrawSurface *draw,
                                 int converted, const SDL_Rect *area, int *direct) {
  if (!draw->pixels) {
    return 0;
  }
  SDL_Surface *dest = NULL;
  if (!converted) {
    dest = SDL_GetWindowSurface(window);
    DrawOutput out = draw_output(dest, draw);
    if (out.pixels) {
      copy_rgb(out, draw);
      converted = 1;
    }
  }
  if (converted) {
    if (direct) {
      *direct = 1;
    }
    return area && area->w ? !SDL_UpdateWindowSurfaceRects(window, area, 1)
                           : !SDL_UpdateWindowSurface(window);
  }
  SDL_Surface *image =
      SDL_CreateRGBSurfaceWithFormatFrom(draw->pixels, draw->width, draw->height, 32,
                                         draw->width * 4, SDL_PIXELFORMAT_RGBA32);
  if (image) {
    SDL_SetSurfaceBlendMode(image, SDL_BLENDMODE_NONE);
  }
  int ok = image && dest && !SDL_BlitScaled(image, NULL, dest, NULL) &&
           !SDL_UpdateWindowSurface(window);
  SDL_FreeSurface(image);
  return ok;
}

static inline int show_canvas(SDL_Window *window, const DrawSurface *draw) {
  return present_canvas(window, draw, 0, NULL, NULL);
}

#endif
