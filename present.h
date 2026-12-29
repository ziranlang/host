#ifndef ZIRAN_HOST_PRESENT_H
#define ZIRAN_HOST_PRESENT_H

#include "draw.h"
#include <SDL.h>

#if defined(__x86_64__) && defined(__GNUC__)
#include <immintrin.h>

/* Shuffle RGBA into the window’s BGRX bytes, clearing X as SDL does. Compare
 * against the current surface, since SDL may rotate buffers after an update.
 * Avoid writing unchanged groups of 16 pixels but always present the frame. */
__attribute__((target("avx2"))) static void copy_rgb(SDL_Surface *dest,
                                                     const DrawSurface *draw) {
  const __m256i mask = _mm256_broadcastsi128_si256(
      _mm_setr_epi8(2, 1, 0, -1, 6, 5, 4, -1, 10, 9, 8, -1, 14, 13, 12, -1));
  for (int y = 0; y < dest->h; y++) {
    Uint8 *row = (Uint8 *)dest->pixels + y * dest->pitch;
    const DrawColor *src = draw->pixels + y * draw->width;
    int x = 0;
    for (; x + 16 <= dest->w; x += 16) {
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
    for (; x < dest->w; x++) {
      Uint32 pixel = (src[x].r << 16) | (src[x].g << 8) | src[x].b;
      memcpy(row + 4 * x, &pixel, 4);
    }
  }
}
#endif

static int show_canvas(SDL_Window *window, const DrawSurface *draw) {
  if (!draw->pixels) {
    return 0;
  }
  SDL_Surface *dest = SDL_GetWindowSurface(window);
#if defined(__x86_64__) && defined(__GNUC__)
  if (dest && dest->format->format == SDL_PIXELFORMAT_RGB888 &&
      dest->w == draw->width && dest->h == draw->height && !SDL_MUSTLOCK(dest) &&
      !dest->clip_rect.x && !dest->clip_rect.y && dest->clip_rect.w == dest->w &&
      dest->clip_rect.h == dest->h && __builtin_cpu_supports("avx2")) {
    copy_rgb(dest, draw);
    return !SDL_UpdateWindowSurface(window);
  }
#endif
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

#endif
