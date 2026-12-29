/* cc -std=c99 -O3 tests/draw.c $(pkg-config --cflags --libs sdl2) -lm -o "$TMPDIR/draw"
 * Run with --bench for median milliseconds per 1920x1080 command list. */
#ifdef NDEBUG
#error Tests require assertions
#endif
#include "../bands.h"
#include <assert.h>
#include <stdio.h>

static unsigned seed = 123;

static unsigned next_random(void) {
  seed = 1664525u * seed + 1013904223u;
  return seed >> 8;
}

static DrawColor white = {255, 255, 255, 255};

static void quad(DrawVertex *v, float x, float y, float w, float h, float u, float t,
                 float du, float dt, DrawColor c) {
  v[0] = (DrawVertex){x, y, u, t, c};
  v[1] = (DrawVertex){x, y + h, u, t + dt, c};
  v[2] = (DrawVertex){x + w, y + h, u + du, t + dt, c};
  v[3] = (DrawVertex){x + w, y, u + du, t, c};
}

static void upload(DrawSurface *s, int id, int mode) {
  DrawColor tex[32 * 32];
  for (int i = 0; i < 1024; i++) {
    tex[i] = (DrawColor){next_random(), next_random(), next_random(),
                         mode == 0   ? 255
                         : mode == 1 ? (i % 7 ? 255 : 0)
                                     : i % 256};
  }
  assert(draw_texture(s, id, 32, (char *)tex, sizeof tex));
}

static int compare(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

static void benchmark(int mode, int ids, int scale) {
  DrawSurface s = {0};
  DrawBands bands = {0};
  for (int i = 1; i <= ids; i++) {
    upload(&s, i, mode);
  }
  static int32_t list[200000];
  int n = 0;
  list[n++] = DRAW_CLEAR;
  list[n++] = 0x70402010;
  list[n++] = 1920;
  list[n++] = 1080;
  for (int y = 0; y < 1080; y += scale) {
    for (int x = 0; x < 1920; x += scale) {
      list[n++] = DRAW_STATE;
      memset(list + n, 0, DRAW_STATE_WORDS * 4);
      list[n] = 1 + next_random() % ids;
      n += DRAW_STATE_WORDS;
      list[n++] = DRAW_SHAPE | (4 << 8);
      DrawVertex v[4];
      quad(v, x, y, scale, scale, 0, 0, 1, 1, white);
      memcpy(list + n, v, sizeof v);
      n += 20;
    }
  }
  size_t size = n * 4;
  assert(draw_run(&s, (char *)list, size));
  size_t bytes = 1920 * 1080 * 4;
  void *expected = malloc(bytes);
  assert(expected);
  memcpy(expected, s.pixels, bytes);
  assert(draw_bands(&bands, &s, (char *)list, size));
  assert(!memcmp(expected, s.pixels, bytes));
  free(expected);
  printf("alpha=%d ids=%d tile=%d", mode, ids, scale);
  for (int multi = 0; multi < 3; multi++) {
    double times[31];
    for (int i = 0; i < 31; i++) {
      /* Keep the original redraw cost visible alongside exact reuse. */
      if (multi != 2) {
        list[1] ^= 1;
      }
      Uint64 start = SDL_GetPerformanceCounter();
      int ok = multi ? draw_bands(&bands, &s, (char *)list, size)
                     : draw_run(&s, (char *)list, size);
      assert(ok);
      times[i] = 1000.0 * (SDL_GetPerformanceCounter() - start) /
                 SDL_GetPerformanceFrequency();
    }
    qsort(times, 31, sizeof(double), compare);
    if (multi == 2) {
      printf(" repeated %.3f (p90 %.3f)", times[15], times[27]);
    } else {
      printf(" %d-thread %.3f (p90 %.3f)", multi ? bands.count + 1 : 1, times[15],
             times[27]);
    }
  }
  puts("");
  draw_bands_free(&bands);
  draw_free(&s);
}

/* Independent RGBA8 model, with each factor repeated to 16 bits. */
static unsigned product(unsigned x, unsigned factor) {
  return (x * factor * 257u + 32768u) >> 16;
}

static DrawColor reference_over(DrawColor s, DrawColor d) {
  unsigned a = s.a, b = 255 - a;
  return (DrawColor){
      product(s.r, a) + product(d.r, b), product(s.g, a) + product(d.g, b),
      product(s.b, a) + product(d.b, b), product(s.a, a) + product(d.a, b)};
}

static void alpha_test(void) {
  for (int a = 0; a < 256; a++) {
    for (int x = 0; x < 256; x++) {
      for (int y = 0; y < 256; y++) {
        DrawColor src = {x, 255 - x, y, a}, dst = {y, y, x, 255 - y};
        DrawColor expected = reference_over(src, dst);
        draw_over(&dst, src);
        assert(!memcmp(&dst, &expected, 4));
      }
    }
  }
}

/* Exercise short spans, linear and scattered samples, and unaligned starts. Include
 * the last texel of the source and compare untouched neighbors as well. */
static void spans(void) {
  DrawColor src[65] = {0}, dst[37], expected[37];
  DrawColumn cols[37] = {0};
  for (int i = 0; i < 8192; i++) {
    int step = i % 3, length = 1 + i / 3 % 33;
    int start = i / 99 % 4;
    DrawColor tint = {next_random(), next_random(), next_random(), next_random()};
    int plain = i / 396 % 2;
    if (plain) {
      tint = white;
    }
    for (int x = 0; x < 37; x++) {
      expected[x] = dst[x] =
          (DrawColor){next_random(), next_random(), next_random(), next_random()};
    }
    for (int k = 0; k < 65; k++) {
      int a = i % 7 == 0 ? 0 : i % 7 == 1 ? 255 : next_random() % 256;
      src[k] = (DrawColor){next_random(), next_random(), next_random(), a};
    }
    for (int j = 0; j < length; j++) {
      int x = start + j, k = 64 - (length - j - 1) * step;
      if (!step && j + 1 < length) {
        k = next_random() % 65;
      }
      cols[x].left = k;
      DrawColor c = src[k];
      DrawColor modulated = {(c.r * tint.r + 127) / 255, (c.g * tint.g + 127) / 255,
                             (c.b * tint.b + 127) / 255, (c.a * tint.a + 127) / 255};
      expected[x] = reference_over(modulated, expected[x]);
    }
    draw_span(dst, src, cols, start, start + length, step, 0, tint, plain);
    assert(!memcmp(dst, expected, sizeof dst));
  }
}

static void index_test(void) {
  DrawSurface s = {0};
  int32_t w[DRAW_STATE_WORDS] = {0};
  for (int i = 1; i <= 513; i++) {
    upload(&s, -i * 65536, i % 3);
  }
  for (int i = 1; i <= 513; i++) {
    w[0] = -i * 65536;
    assert(draw_state(&s, (char *)w));
    assert(s.state.texture->id == w[0]);
    if (i % 2) {
      assert(draw_texture(&s, w[0], 0, NULL, 0));
      assert(!s.state.texture);
      assert(!draw_state(&s, (char *)w));
    } else {
      upload(&s, w[0], 0);
      assert(!s.state.texture);
      assert(draw_state(&s, (char *)w));
      assert(s.state.texture->opaque);
    }
  }
  assert(s.used == 256);
  draw_free(&s);
}

static void differential(void) {
  enum { W = 67, H = 51 };

  DrawSurface s = {0}, ref = {0};
  assert(draw_canvas(&s, W, H, NULL, 0));
  assert(draw_canvas(&ref, W, H, NULL, 0));
  for (int i = 1; i <= 3; i++) {
    upload(&s, i, i - 1);
  }
  DrawBands workers = {0};
  int32_t list[4 + 37 * 64] = {DRAW_CLEAR, 0x14284a10, W, H};
  int n = 4;
  for (int k = 0; k < 12000; k++) {
    int32_t w[DRAW_STATE_WORDS] = {1 + k % 3, k % 13 ? 0 : k % 8, k % 11 == 0,
                                   next_random() % 4, next_random() % 2};
    assert(draw_state(&s, (char *)w));
    if (k % 5 == 0) {
      s.state.clipping = 1;
      float clip[] = {4.2f, 3.5f, 50.4f, 32.6f};
      memcpy(s.state.clip, clip, sizeof clip);
    }
    ref.state = s.state;
    DrawVertex v[4];
    DrawColor tint =
        k % 4 ? white
              : (DrawColor){next_random(), next_random(), next_random(), next_random()};
    float x = (int)(next_random() % 70) - 20, y = (int)(next_random() % 55) - 15;
    float width = 1 + next_random() % 64, height = 1 + next_random() % 58;
    if (k % 2) {
      x += 0.1f;
      y += 0.3f;
      width += 0.45f;
      height += 0.15f;
    }
    if (k % 17 == 0) {
      /* Near a diagonal through pixel centers, rounding can make the two
       * triangle coverage tests agree instead of being complementary. */
      quad(v, 0.1f, 9.1f, 37.2f, 37.2f, 0, 0, 1, 1, tint);
    } else if (k % 7 == 0) {
      quad(v, x, y, 32, 32, 0, 0, 1, 1, tint);
    } else {
      quad(v, x, y, width, height, -0.2f, 1.1f, k % 3 ? 1.7f : -1.1f, -1.25f, tint);
    }
    for (int i = 0; i < k % 4; i++) {
      DrawVertex first = v[0];
      memmove(v, v + 1, 3 * sizeof first);
      v[3] = first;
    }
    if (k < 64) {
      list[n++] = DRAW_STATE;
      w[8] = s.state.clipping;
      memcpy(w + 9, s.state.clip, sizeof s.state.clip);
      memcpy(list + n, w, sizeof w);
      n += DRAW_STATE_WORDS;
      list[n++] = DRAW_SHAPE | (4 << 8);
      memcpy(list + n, v, sizeof v);
      n += 4 * DRAW_VERTEX_WORDS;
    }
    DrawPlane plane;
    assert(draw_plane(&s, v, &plane));
    memset(s.pixels, k, W * H * 4);
    memset(ref.pixels, k, W * H * 4);
    draw_triangle(&ref, v[0], v[1], v[2], &plane);
    draw_triangle(&ref, v[0], v[2], v[3], &plane);
    int bands = 1 + next_random() % 7;
    for (int b = 0; b < bands; b++) {
      s.first_row = H * b / bands;
      s.last_row = H * (b + 1) / bands;
      assert(draw_quad(&s, v, &plane));
    }
    if (memcmp(ref.pixels, s.pixels, W * H * 4)) {
      fprintf(stderr, "quad mismatch at case %d\n", k);
      abort();
    }
  }
  s.first_row = 0;
  s.last_row = H;
  assert(draw_run(&s, (char *)list, n * 4));
  memcpy(ref.pixels, s.pixels, W * H * 4);
  memset(s.pixels, 0, W * H * 4);
  assert(draw_bands(&workers, &s, (char *)list, n * 4));
  assert(!memcmp(s.pixels, ref.pixels, W * H * 4));
  draw_bands_free(&workers);
  draw_free(&s);
  draw_free(&ref);
}

/* A fractional, pale glyph would show an extra or missing diagonal pixel
 * if the two triangles were allowed to round their edges independently. */
static void rectangle_coverage(void) {
  DrawSurface s = {0};
  DrawColor pixel = {195, 135, 91, 113};
  assert(draw_canvas(&s, 40, 50, NULL, 0));
  assert(draw_texture(&s, 73, 1, (const char *)&pixel, 4));
  int32_t words[DRAW_STATE_WORDS] = {73};
  words[13] = 1;
  assert(draw_state(&s, (char *)words));
  DrawVertex v[4];
  quad(v, 0.2f, 9.2f, 37.1f, 37.1f, 0, 0, 1, 1, white);
  DrawPlane plane;
  assert(draw_plane(&s, v, &plane));
  memset(s.pixels, 0, 40 * 50 * 4);
  assert(draw_quad(&s, v, &plane));
  DrawColor clear = {0}, covered = reference_over(pixel, clear);
  int ambiguous = 0;
  for (int y = 0; y < 50; y++) {
    for (int x = 0; x < 40; x++) {
      int inside = x < 37 && y >= 9 && y < 46;
      ambiguous += inside && draw_shared(v, x, y) != 1;
      assert(!memcmp(s.pixels + y * 40 + x, inside ? &covered : &clear, 4));
    }
  }
  assert(ambiguous);
  draw_free(&s);
}

static void texture_regions(void) {
  DrawSurface s = {0};
  int32_t patch[] = {30, 30, 0, 1, 2, 3};
  const char *bytes = (const char *)patch;
  assert(!draw_texture_region(&s, 73, 2, bytes, sizeof patch));
  upload(&s, 73, 0);
  DrawTexture *t = s.textures;
  DrawColor expected[32 * 32];
  memcpy(expected, t->pixels, sizeof expected);
  assert(!draw_texture_region(&s, 72, 2, bytes, sizeof patch));
  assert(!draw_texture_region(&s, 73, 0, bytes, sizeof patch));
  assert(!draw_texture_region(&s, 73, 2, bytes, 8));
  assert(!draw_texture_region(&s, 73, 2, bytes, sizeof patch - 1));
  for (int i = 0; i < 2; i++) {
    patch[i] = -1;
    assert(!draw_texture_region(&s, 73, 2, bytes, sizeof patch));
    patch[i] = 31;
    assert(!draw_texture_region(&s, 73, 2, bytes, sizeof patch));
    patch[i] = 30;
  }
  assert(t->opaque && !memcmp(expected, t->pixels, sizeof expected));
  assert(draw_texture_region(&s, 73, 2, bytes, sizeof patch));
  memcpy(expected + 30 * 32 + 30, patch + 2, 8);
  memcpy(expected + 31 * 32 + 30, patch + 4, 8);
  assert(!t->opaque && !memcmp(expected, t->pixels, sizeof expected));
  draw_free(&s);
}

static void repeated_frames(void) {
  DrawSurface s = {0};
  DrawBands workers = {0};
  int32_t list[1500] = {DRAW_CLEAR, 0, 8, 8, DRAW_STATE, 73};
  int n = 5 + DRAW_STATE_WORDS;
  DrawVertex vertices[4];
  quad(vertices, 0, 0, 4, 4, 0, 0, 1, 1, white);
  for (int i = 0; i < 50; i++) {
    list[n++] = DRAW_SHAPE | (4 << 8);
    memcpy(list + n, vertices, sizeof vertices);
    n += 4 * DRAW_VERTEX_WORDS;
  }
  const char *bytes = (const char *)list;
  size_t size = n * sizeof *list;
  int32_t texture = 0x7fffffff;
  assert(draw_texture(&s, 73, 1, (const char *)&texture, sizeof texture));
  assert(draw_bands(&workers, &s, bytes, size));
  assert(!workers.count || s.frame_size == size);
  assert(draw_bands(&workers, &s, bytes, size));
  assert(s.pixels[0].r && !s.pixels[63].r);
  list[1] = -1;
  assert(draw_bands(&workers, &s, bytes, size));
  assert(s.pixels[63].r == 255);
  int32_t patch[] = {0, 0, (int32_t)0xff000000};
  /* An upload, a patch and a drop outside the list must preserve reuse. */
  size_t saved = s.frame_size;
  assert(draw_texture(&s, 74, 1, (const char *)&texture, sizeof texture));
  assert(s.frame_size == saved);
  assert(draw_texture_region(&s, 74, 1, (const char *)patch, sizeof patch));
  assert(s.frame_size == saved);
  draw_drop(&s, 74);
  assert(s.frame_size == saved);
  assert(draw_texture_region(&s, 73, 1, (const char *)patch, sizeof patch));
  assert(!s.frame_size && draw_bands(&workers, &s, bytes, size));
  assert(!s.pixels[0].r);
  DrawColor blank[64] = {{0}};
  assert(draw_canvas(&s, 8, 8, (const char *)blank, sizeof blank));
  assert(!s.frame_size && draw_bands(&workers, &s, bytes, size));
  assert(s.pixels[63].r == 255);
  assert(draw_texture(&s, 73, 1, (const char *)&texture, sizeof texture));
  assert(!s.frame_size && draw_bands(&workers, &s, bytes, size));
  assert(s.pixels[0].r);
  /* A later state matters even when the last shape uses the first texture. */
  assert(draw_texture(&s, 75, 1, (const char *)&texture, sizeof texture));
  list[n] = DRAW_STATE;
  list[n + 1] = 75;
  size_t extended = size + (1 + DRAW_STATE_WORDS) * 4;
  assert(draw_bands(&workers, &s, bytes, extended));
  assert(!workers.count || s.frame_size == extended);
  draw_drop(&s, 75);
  assert(!s.frame_size && !s.state.texture);
  assert(!draw_bands(&workers, &s, bytes, extended));
  assert(draw_bands(&workers, &s, bytes, size));
  /* Partial lists may depend on prior canvas pixels or inherited state. */
  assert(draw_bands(&workers, &s, bytes + 16, size - 16));
  assert(!s.frame_size);
  memmove(list + 4, list + 5 + DRAW_STATE_WORDS, (n - 5 - DRAW_STATE_WORDS) * 4);
  assert(draw_bands(&workers, &s, bytes, size - 4 * (1 + DRAW_STATE_WORDS)));
  assert(!s.frame_size);
  draw_bands_free(&workers);
  draw_free(&s);
}

/* Leave one start token unclaimed, as when its worker is descheduled.
 * The sentinel completion lets a regressed implementation fail without
 * hanging the test. No worker has access to this band during the check. */
static void pending_band(void) {
  DrawSurface s = {0}, ref = {0};
  DrawBands pool = {0};
  pool.count = pool.started = 1;
  DrawBand *band = &pool.workers[0];
  band->start = SDL_CreateSemaphore(0);
  band->done = SDL_CreateSemaphore(1);
  assert(band->start && band->done);
  int32_t list[1500] = {DRAW_CLEAR, 0, 37, 23, DRAW_STATE};
  int n = 5 + DRAW_STATE_WORDS;
  DrawVertex vertices[4];
  quad(vertices, 1, 0, 32, 23, 0, 0, 1, 1, (DrawColor){153, 76, 37, 31});
  for (int i = 0; i < 50; i++) {
    list[n++] = DRAW_SHAPE | (4 << 8);
    memcpy(list + n, vertices, sizeof vertices);
    n += 4 * DRAW_VERTEX_WORDS;
  }
  for (int i = 0; i < 16; i++) {
    list[1] = i;
    assert(draw_run(&ref, (const char *)list, n * 4));
    assert(draw_bands(&pool, &s, (const char *)list, n * 4));
    assert(!memcmp(s.pixels, ref.pixels, 37 * 23 * sizeof(DrawColor)));
    assert(!SDL_SemValue(band->start) && SDL_SemValue(band->done) == 1);
  }
  SDL_DestroySemaphore(band->start);
  SDL_DestroySemaphore(band->done);
  free(band->surface.columns);
  draw_free(&s);
  draw_free(&ref);
}

/* Reference coverage tests every pixel independently, including centers on
 * shared edges. Compare fractional clips, both windings and partial bands. */
static void triangle_coverage(int fade, int textured, int opaque) {
  enum { W = 83, H = 41 };

  DrawColor expected[W * H], actual[W * H], pixels[37 * 29];
  DrawTexture texture = {.width = 37, .height = 29, .pixels = pixels, .opaque = opaque};
  if (textured) {
    for (int j = 0; j < 37 * 29; j++) {
      pixels[j] = (DrawColor){next_random(), next_random(), next_random(),
                              texture.opaque ? 255 : next_random()};
    }
  }
  DrawSurface s = {.width = W, .height = H, .pixels = actual};
  for (int i = 0; i < 5200; i++) {
    DrawColor tint = {next_random(), next_random(), next_random(),
                      i % 3 == 0 ? 255 : next_random()};
    DrawVertex v[3];
    for (int j = 0; j < 3; j++) {
      v[j] = (DrawVertex){(int)(next_random() % 490) * 0.25f - 20,
                          (int)(next_random() % 260) * 0.25f - 12, 0, 0, tint};
    }
    if (fade) {
      for (int j = 0; j < 3; j++) {
        v[j].tint = (DrawColor){0, 0, 0, i % 3 && j < 2 ? j * 255u : next_random()};
      }
    }
    if (textured) {
      for (int j = 0; j < 3; j++) {
        v[j].tint = white;
        v[j].u = (next_random() % 33) / 32.0f;
        v[j].v = (next_random() % 33) / 32.0f;
      }
      if (i % 3 == 0) {
        v[0].u = -0.25f;
        v[1].v = 1.75f;
      }
    }
    if (i % 4 == 0) {
      v[1].x = v[0].x;
    }
    if (i % 5 == 0) {
      v[2].y = v[1].y;
    }
    if (i % 7 == 0) {
      v[2].y = v[1].y + 0.0001f;
    }
    if (i >= 4000) {
      /* Put each directed edge on a vertical pixel boundary and one ULP
       * either side. Exercise both the inclusive and exclusive cut. */
      int j = i % 3, k = (j + 1) % 3, l = (j + 2) % 3;
      int right = (i / 3) % 2;
      float x = right ? 63.5f : 15.5f;
      int offset = (i / 6) % 3 - 1;
      v[j].x = v[k].x = nextafterf(x, x + offset);
      v[j].y = right ? 39.5f : -2.5f;
      v[k].y = right ? -2.5f : 39.5f;
      v[l].x = right ? 1.25f : 80.75f;
    }
    s.first_row = i % 9;
    s.last_row = H - i % 8;
    s.state = (DrawState){.clipping = i % 2, .clip = {8.25f, 5.5f, 62.5f, 25.75f}};
    if (textured) {
      s.state.texture = &texture;
      s.state.wrap = i % 4;
      s.state.flipped = i % 5 == 0;
    }
    for (int j = 0; j < W * H; j++) {
      unsigned value = next_random() * 7919u;
      memcpy(actual + j, &value, 4);
    }
    memcpy(expected, actual, sizeof actual);
    float area = -draw_cross(v, v + 1, v[2].x, v[2].y);
    if (area >= 0.000001f) {
      for (int y = s.first_row; y < s.last_row; y++) {
        for (int x = 0; x < W; x++) {
          int inside = draw_inside(&s.state, x, y);
          for (int j = 0; j < 3 && inside; j++) {
            DrawVertex *a = v + j, *b = v + (j + 2) % 3;
            float side = draw_cross(a, b, x + 0.5f, y + 0.5f);
            inside = side > 0 || (side == 0 && draw_edge(a, b));
          }
          if (inside) {
            DrawColor color = tint;
            if (fade || textured) {
              float a = draw_cross(v + 2, v + 1, x + 0.5f, y + 0.5f) / area;
              float b = draw_cross(v + 1, v, x + 0.5f, y + 0.5f) / area;
              float c = draw_cross(v, v + 2, x + 0.5f, y + 0.5f) / area;
              if (textured) {
                color = draw_sample(&s.state, a * v[0].u + b * v[2].u + c * v[1].u,
                                    a * v[0].v + b * v[2].v + c * v[1].v);
              } else {
                color = (DrawColor){0, 0, 0,
                                    (uint8_t)round(a * v[0].tint.a + b * v[2].tint.a +
                                                   c * v[1].tint.a)};
              }
            }
            draw_pixel(&s.state, &expected[y * W + x], color, textured);
          }
        }
      }
    }
    draw_triangle(&s, v[0], v[1], v[2], NULL);
    assert(!memcmp(expected, actual, sizeof actual));
  }
  printf("5200 %s triangle comparisons passed\n", texture.opaque
                                                      ? "opaque point texture"
                                                  : textured ? "point texture"
                                                  : fade     ? "alpha gradient"
                                                             : "solid");
}

static void strip_coverage(void) {
  enum { W = 83, H = 187 };

  DrawColor expected[W * H], actual[W * H];
  DrawSurface s = {.width = W, .height = H, .pixels = actual}, ref = s;
  ref.pixels = expected;
  /* The lower triangle excludes the exact tie at (2.5,16.5). Reversing
   * the edge rounds the other cross product negative and leaves a hole. */
  DrawVertex gap[4];
  quad(gap, .25f, 1.15f, 20, 135, 0, 0, 0, 0, white);
  gap[2].y = 137.5944366455078f;
  s.last_row = H;
  assert(draw_shared(gap, 2, 16) == 0);
  assert(!draw_strip(&s, gap));
  int fast = 0;
  for (int i = 0; i < 4000; i++) {
    DrawVertex v[4];
    float x = (int)(next_random() % 80) - 20.5f;
    if (i % 3) {
      x = nextafterf(x, x + (i % 3 == 1 ? 1 : -1));
    }
    float width = 12 + next_random() % 44;
    quad(v, x, (int)(next_random() % 90) - 48.5f, width, 100 + next_random() % 180, 0,
         0, 0, 0, white);
    v[2].y += (int)(next_random() % 60) - 30.25f;
    v[3].y += (int)(next_random() % 60) - 30.5f;
    if (i % 5 == 0) {
      v[2].y = nextafterf(v[2].y, v[2].y + 1);
    }
    if (i % 7 == 0) {
      v[2].x = v[3].x = x + width + .125f;
    }
    if (i % 13 == 0) {
      v[i % 4].tint.a = 154;
    }
    if (i % 17 == 0) {
      v[1].x += 1;
    }
    if (i % 19 == 0) {
      v[2].y = v[0].y - 2;
    }
    s.first_row = ref.first_row = i % 41;
    s.last_row = ref.last_row = H - i % 37;
    s.state = ref.state =
        (DrawState){.clipping = i % 4 == 0, .clip = {5.125f, 12.5f, 67.75f, 147.0f}};
    memset(expected, 83, sizeof expected);
    memset(actual, 83, sizeof actual);
    draw_triangle(&ref, v[0], v[1], v[2], NULL);
    draw_triangle(&ref, v[0], v[2], v[3], NULL);
    fast += draw_strip(&s, v);
    memset(actual, 83, sizeof actual);
    int32_t list[1 + 4 * DRAW_VERTEX_WORDS] = {DRAW_SHAPE | (4 << 8)};
    memcpy(list + 1, v, sizeof v);
    assert(draw_run(&s, (const char *)list, sizeof list));
    assert(s.first_row == ref.first_row && s.last_row == ref.last_row);
    assert(!memcmp(expected, actual, sizeof expected));
  }
  assert(fast > 1000);
  printf("4000 strip comparisons passed, %d fast\n", fast);
}

/* Draw 32-pixel atlas cells at different scales, with or without slopes. */
static void point_benchmark(int width, int opaque, int sloped) {
  enum { W = 800, H = 160 };

  static DrawColor pixels[256 * 256], canvas[W * H];
  DrawTexture texture = {
      .width = 256, .height = 256, .pixels = pixels, .opaque = opaque};
  DrawSurface s = {.width = W, .height = H, .last_row = H, .pixels = canvas};
  s.state.texture = &texture;
  s.state.rgba = 1;
  for (unsigned i = 0; i < 256 * 256; i++) {
    pixels[i] = (DrawColor){i * 7, i >> 5, i >> 8, opaque ? 255 : i * 13u};
  }
  double times[61];
  for (int i = 0; i < 61; i++) {
    memset(canvas, 83, sizeof canvas);
    Uint64 start = SDL_GetPerformanceCounter();
    for (int y = 0; y < H; y += width) {
      for (int x = 0; x < W; x += width) {
        DrawVertex v[4];
        quad(v, x + .25f, y, width, width, (x / width % 8) * .125f,
             (y / width % 8) * .125f, .125f, .125f, white);
        if (!sloped) {
          DrawPlane plane;
          assert(draw_plane(&s, v, &plane) && draw_quad(&s, v, &plane));
          continue;
        }
        v[2].y -= 2.25f;
        v[3].y += 1.5f;
        draw_triangle(&s, v[0], v[1], v[2], NULL);
        draw_triangle(&s, v[0], v[2], v[3], NULL);
      }
    }
    times[i] =
        1000.0 * (SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
  }
  unsigned hash = 0;
  for (size_t i = 0; i < sizeof canvas; i++) {
    hash = 31 * hash + ((unsigned char *)canvas)[i];
  }
  qsort(times, 61, sizeof(double), compare);
  printf("%s width=%d opaque=%d median %.3f ms p90 %.3f ms pixels %08x\n",
         sloped ? "points" : "rectangle", width, opaque, times[30], times[54], hash);
  free(s.columns);
}

static void span_benchmark(int alpha, int width, int strip) {
  DrawSurface s = {0};
  assert(draw_canvas(&s, 1024, 742, NULL, 0));
  memset(s.pixels, 173, 1024 * 742 * 4);
  double times[31];
  for (int i = 0; i < 31; i++) {
    Uint64 start = SDL_GetPerformanceCounter();
    for (int x = 0; x < 1024; x += width) {
      DrawVertex v[4];
      quad(v, x + 0.25f, 0, width, 742, 0, 0, 0, 0, (DrawColor){20, 35, i, alpha});
      if (alpha < 0) {
        v[0].tint = (DrawColor){0, 0, 0, 0};
        v[1].tint = (DrawColor){0, 0, 0, 224};
        v[2].tint = (DrawColor){0, 0, 0, 255};
        v[3].tint = (DrawColor){0, 0, 0, 39};
      }
      v[2].y -= 7.25f;
      v[3].y += 3.5f;
      if (strip && draw_strip(&s, v)) {
        continue;
      }
      draw_triangle(&s, v[0], v[1], v[2], NULL);
      draw_triangle(&s, v[0], v[2], v[3], NULL);
    }
    times[i] =
        1000.0 * (SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
    assert(s.pixels[1024 * 371].a > 0);
  }
  qsort(times, 31, sizeof(double), compare);
  printf("%s alpha=%d width=%d median %.3f ms p90 %.3f ms\n",
         strip       ? "strip"
         : alpha < 0 ? "gradient"
                     : "solid",
         alpha, width, times[15], times[27]);
  draw_free(&s);
}

/* A changing overlay may expose pixels under its old position. Compare to
 * a full redraw after moves, removal, tint changes and clipped edges. */
static void moving_overlay(int bench) {
  DrawSurface s = {0}, ref = {0};
  DrawBands pool = {0};

  enum { W = 1024, H = 742 };

  static int32_t list[24000] = {DRAW_CLEAR, -1, W, H, DRAW_STATE};
  int n = 5 + DRAW_STATE_WORDS;
  DrawVertex v[4];
  for (int y = 0; y < H; y += 32) {
    for (int x = 0; x < W; x += 32) {
      quad(v, x, y, 32, 32, 0, 0, 1, 1, (DrawColor){x, y, x + y, 189});
      list[n++] = DRAW_SHAPE | (4 << 8);
      memcpy(list + n, v, sizeof v);
      n += 4 * DRAW_VERTEX_WORDS;
    }
  }
  list[n++] = DRAW_STATE;
  int state = n;
  n += DRAW_STATE_WORDS;
  double times[101];
  for (int i = 0; i < (bench ? 101 : 34); i++) {
    float y = bench        ? 92
              : i % 6 == 0 ? -12.25f
              : i % 6 == 1 ? H - 2.5f
                           : 112 + (i % 2) * 92.5f;
    quad(v, 317 + i, y, 87, 87, 0, 0, 1, 1, (DrawColor){230, 120, i, 170});
    list[n] = DRAW_SHAPE | (4 << 8);
    memcpy(list + n + 1, v, sizeof v);
    size_t size = (n + (!bench && i % 7 == 2 ? 0 : 1 + 4 * DRAW_VERTEX_WORDS)) * 4;
    if (!bench) {
      list[state + 1] = (i / 2) % 2;
    }
    if (!bench && i == 14) {
      list[1] ^= 0x173;
    }
    if (!bench && i == 4 && pool.count) {
      DrawSurface probe = s;
      assert(!draw_overlay(&probe, (const char *)list, size - 1));
      assert(draw_overlay(&probe, (const char *)list, size));
      assert(probe.first_row == 112 && probe.last_row == 292);
      assert(probe.first_col == 320 && probe.last_col == 408);
    }
    Uint64 start = SDL_GetPerformanceCounter();
    assert(draw_bands(&pool, &s, (const char *)list, size));
    times[i] =
        1000.0 * (SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
    if (!bench || i == 100) {
      assert(draw_run(&ref, (const char *)list, size));
      assert(!memcmp(ref.pixels, s.pixels, W * H * 4));
      assert(!s.first_row && s.last_row == H);
      assert(!s.first_col && !s.last_col);
    }
  }
  if (bench) {
    qsort(times, 101, sizeof(double), compare);
    printf("moving overlay median %.3f ms p90 %.3f ms\n", times[50], times[90]);
  }
  draw_bands_free(&pool);
  draw_free(&ref);
  draw_free(&s);
}

/* Changing one small triangle must leave the rest of every row alone, even
 * when an earlier primitive spans the whole canvas. Replay it over sentinel
 * pixels too, so an accidental full-width clear cannot pass on equal colors. */
static void overlay_columns(void) {
  enum { W = 157, H = 107 };

  DrawSurface s = {0}, ref = {0};
  DrawBands pool = {0};
  DrawColor texture[32 * 32];
  for (int i = 0; i < 1024; i++) {
    texture[i] = (DrawColor){i, i * 5, i * 17, i * 29};
  }
  assert(draw_texture(&s, 1, 32, (const char *)texture, sizeof texture));
  assert(draw_texture(&ref, 1, 32, (const char *)texture, sizeof texture));
  int32_t list[4096] = {DRAW_CLEAR, 0x21324567, W, H, DRAW_STATE};
  int n = 5 + DRAW_STATE_WORDS;
  DrawVertex v[4];
  for (int i = 0; i < 72; i++) {
    int count = i < 70 ? 4 : i == 70 ? 2 : 3;
    quad(v, 2 * i, -5, 14, 131, 0, 0, 1, 1, white);
    if (i >= 70) {
      quad(v, -1, 44, 160, 15, 0, 0, 1, 1, (DrawColor){22, 95, 123, 170});
      if (i == 70) {
        v[1].x = 159;
      } else {
        v[1].tint.a = 0;
      }
    }
    list[n++] = DRAW_SHAPE | (count << 8);
    memcpy(list + n, v, count * sizeof(*v));
    n += count * DRAW_VERTEX_WORDS;
  }
  list[n++] = DRAW_STATE;
  list[n] = 1;
  list[n + 8] = 1;
  float clip[] = {2.2f, 3, 153, 90};
  memcpy(list + n + 9, clip, sizeof clip);
  n += DRAW_STATE_WORDS;
  quad(v, -4.5f, 0, 168, 105, 0, 0, 1, 1, white);
  list[n++] = DRAW_SHAPE | (4 << 8);
  memcpy(list + n, v, sizeof v);
  n += 4 * DRAW_VERTEX_WORDS;
  list[n++] = DRAW_STATE;
  n += DRAW_STATE_WORDS;
  list[n++] = DRAW_SHAPE | (3 << 8);
  size_t size = (n + 3 * DRAW_VERTEX_WORDS) * 4;
  const char *bytes = (const char *)list;
  for (int i = 0; i < 80; i++) {
    float x = i * 2.25f - 8;
    quad(v, x, 42.5f, 9.5f, 17.25f, 0, 0, 1, 1, (DrawColor){63, 16, i, 203});
    memcpy(list + n, v, 3 * sizeof(*v));
    assert(draw_run(&ref, bytes, size));
    if (i && i <= 73 && pool.count) {
      DrawSurface probe = s;
      DrawColor saved[W * H];
      memset(saved, 0x5a, sizeof saved);
      probe.pixels = saved;
      probe.columns = NULL;
      probe.column_count = 0;
      assert(draw_overlay(&probe, bytes, size));
      assert(draw_run(&probe, bytes, size));
      for (int y = 0; y < H; y++) {
        for (int col = 0; col < W; col++) {
          int pos = y * W + col;
          int inside = y >= 42 && y < 60 && col >= (int)floorf(x - 2.25f) &&
                       col < (int)ceilf(x + 9.5f);
          DrawColor expected = inside ? ref.pixels[pos] : (DrawColor){90, 90, 90, 90};
          assert(!memcmp(saved + pos, &expected, 4));
        }
      }
      free(probe.columns);
    }
    assert(draw_bands(&pool, &s, bytes, size));
    assert(!memcmp(ref.pixels, s.pixels, W * H * 4));
  }
  draw_bands_free(&pool);
  draw_free(&ref);
  draw_free(&s);
}

/* Moving foreground over large, partially transparent textures. Compare
 * every frame to serial replay, including camera and texture changes. */
static void background_frames(void) {
  enum { W = 351, H = 269 };

  DrawSurface s = {0}, ref = {0};
  DrawBands pool = {0};
  for (int id = 1; id <= 3; id++) {
    upload(&s, id, 2);
    assert(draw_texture(&ref, id, 32, (const char *)s.textures->pixels, 32 * 32 * 4));
  }
  int32_t list[2500] = {DRAW_CLEAR, 0x76543210, W, H};
  const char *bytes = (const char *)list;
  for (int frame = 0; frame < 18; frame++) {
    if (frame == 3 || frame == 5) {
      int id = frame == 3 ? 3 : 2;
      int32_t patch[] = {3, 4, -1, 0, 0, -1};
      assert(draw_texture_region(&s, id, 2, (const char *)patch, sizeof patch));
      assert(draw_texture_region(&ref, id, 2, (const char *)patch, sizeof patch));
      assert(!pool.count || s.layer->ready == (id == 3));
    }
    if (frame == 8) {
      draw_drop(&s, 1);
      assert(!pool.count || !s.layer->ready);
      upload(&s, 1, 1);
      assert(draw_texture(&ref, 1, 32, (const char *)s.textures->pixels, 32 * 32 * 4));
    }
    if (frame == 11) {
      list[3] += 30;
    }
    if (frame == 14) {
      list[1]++;
    }
    int n = 4;
    for (int i = 0; i < 68; i++) {
      if (i <= 2) {
        list[n++] = DRAW_STATE;
        list[n] = i + 1;
        n += DRAW_STATE_WORDS;
      }
      DrawVertex v[4];
      if (i < 2) {
        quad(v, i * 150 - (frame >= 16 ? 13 : 0), -4, 201, H, 0, 0, 1, 1, white);
      } else {
        quad(v, (i * 33 + frame) % W, (i * 47 + frame) % H, 11, 29, 0, 0, 1, 1, white);
      }
      list[n++] = DRAW_SHAPE | (4 << 8);
      memcpy(list + n, v, sizeof v);
      n += 4 * DRAW_VERTEX_WORDS;
    }
    assert(draw_run(&ref, bytes, n * 4));
    assert(draw_bands(&pool, &s, bytes, n * 4));
    assert(!memcmp(ref.pixels, s.pixels, s.width * s.height * 4));
    assert(s.state.texture && s.state.texture->id == 3);
    if (pool.count) {
      int first = !frame || frame == 5 || frame == 8 || frame == 11 || frame == 14 ||
                  frame == 16;
      assert(s.layer && s.layer->ready == !first && s.layer->active == !first);
      assert(frame || !s.layer->pixels);
    }
  }
  draw_bands_free(&pool);
  draw_free(&ref);
  draw_free(&s);
}

/* Concentrate a layer of sloped tiles first above and then below the
 * midpoint. The partitions must move without changing any output pixels. */
static void uneven_bands(void) {
  enum { W = 317, H = 243 };

  DrawSurface s = {0}, ref = {0};
  DrawBands workers = {0};
  upload(&s, 1, 2);
  assert(draw_texture(&ref, 1, 32, (const char *)s.textures->pixels, 32 * 32 * 4));
  int32_t list[6000] = {DRAW_CLEAR, 0, W, H, DRAW_STATE, 1};
  for (int bottom = 0; bottom < 2; bottom++) {
    int n = 5 + DRAW_STATE_WORDS;
    for (int i = 0; i < 240; i++) {
      DrawVertex v[4];
      int y = (i / 20) * 9 + (bottom ? H - 117 : 0);
      quad(v, (i % 20) * 16 - .25f, y, 16, 16, 0, 0, 1, 1, white);
      v[2].y += 2.5f;
      v[3].y += 1.25f;
      list[n++] = DRAW_SHAPE | (4 << 8);
      memcpy(list + n, v, sizeof v);
      n += 4 * DRAW_VERTEX_WORDS;
    }
    const char *bytes = (const char *)list;
    DrawLoad load = {0};
    assert(draw_splits(&s, bytes, n * 4, &load));
    assert(draw_run(&ref, bytes, n * 4));
    for (int bands = 2; bands <= DRAW_BANDS; bands++) {
      int rows[DRAW_BANDS + 1];
      draw_boundaries(&s, &load, bands, rows);
      assert(rows[0] == 0 && rows[bands] == H);
      assert(bottom ? rows[1] > H / bands : rows[1] < H / bands);
      memset(s.pixels, 0xaa, W * H * 4);
      for (int i = 0; i < bands; i++) {
        assert(rows[i] < rows[i + 1]);
        s.first_row = rows[i];
        s.last_row = rows[i + 1];
        assert(draw_run(&s, bytes, n * 4));
      }
      assert(!memcmp(s.pixels, ref.pixels, W * H * 4));
    }
    assert(draw_bands(&workers, &s, bytes, n * 4));
    assert(!memcmp(s.pixels, ref.pixels, W * H * 4));
    assert(!draw_splits(&s, bytes, n * 4 - 1, &load));
    /* Reject invalid sizes before using the height to index the load bins. */
    list[3] = INT32_MAX;
    DrawLoad invalid = {0};
    assert(!draw_splits(&s, bytes, n * 4, &invalid));
    assert(invalid.cost[0] == 0 && s.height == H);
    list[3] = H;
  }
  draw_bands_free(&workers);
  draw_free(&s);
  draw_free(&ref);
}

int main(int argc, char **argv) {
  if (argc == 2 && !strcmp(argv[1], "--points")) {
    for (int opaque = 0; opaque <= 1; opaque++) {
      point_benchmark(16, opaque, 1);
      point_benchmark(32, opaque, 1);
    }
    return 0;
  }
  if (argc == 2 && !strcmp(argv[1], "--rectangles")) {
    for (int opaque = 0; opaque <= 1; opaque++) {
      point_benchmark(20, opaque, 0);
      point_benchmark(40, opaque, 0);
      point_benchmark(32, opaque, 0);
    }
    return 0;
  }
  if (argc == 2 && !strcmp(argv[1], "--overlay")) {
    moving_overlay(1);
    return 0;
  }
  moving_overlay(0);
  overlay_columns();
  strip_coverage();
  triangle_coverage(0, 0, 0);
  triangle_coverage(1, 0, 0);
  triangle_coverage(0, 1, 0);
  triangle_coverage(0, 1, 1);
  if (argc == 2 && !strcmp(argv[1], "--fade")) {
    span_benchmark(-1, 20, 0);
    span_benchmark(-1, 40, 0);
    return 0;
  }
  if (argc == 2 && !strcmp(argv[1], "--solid")) {
    span_benchmark(255, 20, 0);
    span_benchmark(255, 40, 0);
    span_benchmark(255, 20, 1);
    span_benchmark(255, 40, 1);
    span_benchmark(188, 256, 0);
    return 0;
  }
  spans();
  rectangle_coverage();
  uneven_bands();
  background_frames();
  pending_band();
  texture_regions();
  repeated_frames();
  if (argc == 2 && !strcmp(argv[1], "--bench")) {
    benchmark(0, 1, 32);
    benchmark(0, 2048, 32);
    benchmark(1, 2048, 48);
    benchmark(2, 2048, 32);
  } else {
    alpha_test();
    index_test();
    differential();
    puts("alpha, texture index and 12000 quad comparisons passed");
  }
  return 0;
}
