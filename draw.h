/* Native drawing for the software framebuffer of ziran/raylib. A program sends
 * each texture once and then a list of primitives per frame. The arithmetic
 * follows raylib's raster.h and blend.h step by step, so both produce the same
 * pixels. Words are little endian and 32 bits wide. */
#ifndef ZIRAN_HOST_DRAW_H
#define ZIRAN_HOST_DRAW_H

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Contracted multiply-add would round differently from the portable path. */
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

enum { DRAW_CLEAR = 1, DRAW_STATE = 2, DRAW_SHAPE = 3, DRAW_GPU = 4 };

enum { DRAW_STATE_WORDS = 15, DRAW_VERTEX_WORDS = 5 };

typedef struct {
  uint8_t r, g, b, a;
} DrawColor;

/* One clear followed by a bounded run of state/quad pairs. */
enum {
  DRAW_CLEAR_BYTES = 4 * 4,
  DRAW_PAIR_BYTES = (2 + DRAW_STATE_WORDS + 4 * DRAW_VERTEX_WORDS) * 4,
  DRAW_LAYER_LIMIT = DRAW_CLEAR_BYTES + 16 * DRAW_PAIR_BYTES
};

typedef struct {
  char commands[DRAW_LAYER_LIMIT];
  size_t size, capacity;
  DrawColor *pixels;
  int active, ready;
} DrawLayer;

typedef struct DrawTexture {
  int id, width, height;
  DrawColor *pixels;
  struct DrawTexture *next, *previous, *chain;
  int opaque;
  unsigned gpu_name;
} DrawTexture;

typedef struct {
  int src, dst, equation;
} DrawRule;

typedef struct {
  DrawTexture *texture;
  int blend, filter, wrap, flipped, clipping, rgba;
  float clip[4];
  DrawRule rgb, alpha;
} DrawState;

typedef struct DrawSurface {
  int width, height;
  DrawColor *pixels;
  DrawTexture *textures;
  DrawTexture **buckets;
  size_t capacity, used;
  DrawState state;
  /* Commands from DRAW_GPU on go to gpu.h. */
  int (*gpu)(void *state, struct DrawSurface *, int command, const int32_t *words,
             int count);
  void *gpu_state;
  /* Texture columns of the quad being drawn. */
  struct DrawColumn *columns;
  int column_count;
  /* Exact commands that produced the current canvas, when reusable. */
  char *frame;
  size_t frame_size, frame_capacity;
  DrawLayer *layer;
  /* The rows to fill. Threads share a canvas by taking a band of rows each. */
  int first_row, last_row;
  /* Only overlay replay restricts columns. Zero last_col means full width. */
  int first_col, last_col;
} DrawSurface;

typedef struct DrawColumn {
  int left, right;
  float mix;
} DrawColumn;

typedef struct {
  float x, y, u, v;
  DrawColor tint;
} DrawVertex;

/* Bands borrow the same index. Only uploads and drops mutate it. Keep the
 * iteration list for GPU imports, independent of hash collisions. */
static size_t draw_bucket(int id, size_t capacity) {
  uint32_t key = (uint32_t)id * 2654435761u;
  return (key ^ (key >> 16)) & (capacity - 1);
}

static DrawTexture **draw_slot(DrawSurface *s, int id) {
  DrawTexture **slot = &s->buckets[draw_bucket(id, s->capacity)];
  while (*slot && (*slot)->id != id) {
    slot = &(*slot)->chain;
  }
  return slot;
}

static size_t draw_payload_words(uint32_t head) {
  int op = head & 255;
  return op == DRAW_CLEAR   ? 3
         : op == DRAW_STATE ? DRAW_STATE_WORDS
                            : (size_t)(head >> 8) * DRAW_VERTEX_WORDS;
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
 * Only replay a narrow region when both tails have bounded geometry. */
static int draw_overlay_bounds(const DrawSurface *s, const char *bytes, size_t size,
                               int max_height, DrawBounds *out) {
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
  if (last <= first || right <= left || last - first > max_height) {
    return 0;
  }
  *out = (DrawBounds){left, first, right, last};
  return 1;
}

/* Only validated software lists are cached. A texture prepared for a later
 * frame can be uploaded without disturbing the current frame or its overlay. */
static int draw_uses_texture(const char *bytes, size_t size, int id) {
  for (size_t at = 0; at < size;) {
    uint32_t head;
    memcpy(&head, bytes + at, 4);
    if ((head & 255) == DRAW_STATE) {
      int32_t texture;
      memcpy(&texture, bytes + at + 4, 4);
      if (texture == id) {
        return 1;
      }
    }
    at += (1 + draw_payload_words(head)) * 4;
  }
  return 0;
}

static void draw_changed(DrawSurface *s, int id) {
  if (draw_uses_texture(s->frame, s->frame_size, id)) {
    s->frame_size = 0;
  }
  DrawLayer *layer = s->layer;
  if (layer && draw_uses_texture(layer->commands, layer->size, id)) {
    layer->size = 0;
    layer->ready = 0;
  }
}

static void draw_drop(DrawSurface *s, int id) {
  draw_changed(s, id);
  if (!s->capacity) {
    return;
  }
  DrawTexture **slot = draw_slot(s, id), *t = *slot;
  if (!t) {
    return;
  }
  *slot = t->chain;
  s->used--;
  if (s->state.texture == t) {
    s->state.texture = NULL;
  }
  if (t->previous) {
    t->previous->next = t->next;
  } else {
    s->textures = t->next;
  }
  if (t->next) {
    t->next->previous = t->previous;
  }
  free(t->pixels);
  free(t);
}

static void draw_free(DrawSurface *s) {
  s->frame_size = 0;
  if (s->layer) {
    free(s->layer->pixels);
    free(s->layer);
    s->layer = NULL;
  }
  while (s->textures) {
    draw_drop(s, s->textures->id);
  }
  free(s->pixels);
  free(s->columns);
  free(s->frame);
  free(s->buckets);
  *s = (DrawSurface){0};
}

/* Both window renderers own the same texture index. The GPU keeps only a
 * handle here and transfers pixels directly from the request. */
static int draw_store_texture(DrawSurface *s, int id, int width, const char *bytes,
                              size_t size, unsigned gpu_name) {
  draw_drop(s, id);
  if (!width) {
    return 1;
  }
  size_t row = (size_t)width * 4;
  if (width < 0 || !size || size % row || size / row > 65536) {
    return 0;
  }
  if (s->used == s->capacity) {
    size_t capacity = s->capacity ? s->capacity * 2 : 16;
    DrawTexture **buckets = calloc(capacity, sizeof *buckets);
    if (!buckets) {
      return 0;
    }
    for (DrawTexture *item = s->textures; item; item = item->next) {
      size_t i = draw_bucket(item->id, capacity);
      item->chain = buckets[i];
      buckets[i] = item;
    }
    free(s->buckets);
    s->buckets = buckets;
    s->capacity = capacity;
  }
  DrawTexture *t = calloc(1, sizeof *t);
  DrawColor *pixels = gpu_name ? NULL : malloc(size);
  if (!t || (!gpu_name && !pixels)) {
    free(t);
    free(pixels);
    return 0;
  }
  if (pixels) {
    memcpy(pixels, bytes, size);
  }
  *t = (DrawTexture){.id = id,
                     .width = width,
                     .height = (int)(size / row),
                     .pixels = pixels,
                     .next = s->textures,
                     .opaque = !gpu_name,
                     .gpu_name = gpu_name};
  for (size_t i = 0; pixels && i < size / 4; i++) {
    if (pixels[i].a != 255) {
      t->opaque = 0;
      break;
    }
  }
  size_t bucket = draw_bucket(id, s->capacity);
  t->chain = s->buckets[bucket];
  s->buckets[bucket] = t;
  s->used++;
  if (s->textures) {
    s->textures->previous = t;
  }
  s->textures = t;
  return 1;
}

static int draw_texture(DrawSurface *s, int id, int width, const char *bytes,
                        size_t size) {
  return draw_store_texture(s, id, width, bytes, size, 0);
}

/* Two origin words followed by tightly packed RGBA rows. Reject malformed
 * requests before changing any pixels or the texture's opacity hint. */
static DrawTexture *draw_region_target(DrawSurface *s, int id, int width,
                                       const char *bytes, size_t size,
                                       int32_t origin[2]) {
  DrawTexture *t = s->capacity ? *draw_slot(s, id) : NULL;
  if (!t || !bytes || size <= 8 || width < 1 || width > t->width ||
      (size_t)width > SIZE_MAX / sizeof(DrawColor)) {
    return 0;
  }
  memcpy(origin, bytes, 8);
  size -= 8;
  int x = origin[0], y = origin[1];
  size_t row = (size_t)width * sizeof(DrawColor);
  if (x < 0 || x > t->width - width || y < 0 || y >= t->height || size % row ||
      size / row > (size_t)(t->height - y)) {
    return 0;
  }
  draw_changed(s, id);
  return t;
}

static int draw_texture_region(DrawSurface *s, int id, int width, const char *bytes,
                               size_t size) {
  int32_t origin[2];
  DrawTexture *t = draw_region_target(s, id, width, bytes, size, origin);
  if (!t || !t->pixels) {
    return 0;
  }
  int x = origin[0], y = origin[1];
  size_t row = (size_t)width * 4;
  bytes += 8;
  size -= 8;
  for (size_t j = 0; j < size / row; j++) {
    DrawColor *dst = t->pixels + (y + j) * t->width + x;
    memcpy(dst, bytes + j * row, row);
    for (int i = 0; t->opaque && i < width; i++) {
      if (dst[i].a != 255) {
        t->opaque = 0;
      }
    }
  }
  return 1;
}

static int draw_factor(int factor, int s, int d, int sa, int da, int alpha) {
  switch (factor) {
  case 0x0300:
    return s;
  case 0x0301:
    return 255 - s;
  case 0x0306:
    return d;
  case 0x0307:
    return 255 - d;
  case 0x0302:
    return sa;
  case 0x0303:
    return 255 - sa;
  case 0x0304:
    return da;
  case 0x0305:
    return 255 - da;
  case 0x0308:
    return alpha ? 255 : sa < 255 - da ? sa : 255 - da;
  case 1:
  case 0x8002:
  case 0x8004:
    return 255;
  default:
    return 0;
  }
}

static int draw_rule(DrawRule r, int s, int d, int sa, int da, int alpha) {
  if (r.equation == 0x8007) {
    return s < d ? s : d;
  }
  if (r.equation == 0x8008) {
    return s > d ? s : d;
  }
  int left = (s * draw_factor(r.src, s, d, sa, da, alpha) + 127) / 255;
  int right = (d * draw_factor(r.dst, s, d, sa, da, alpha) + 127) / 255;
  return r.equation == 0x800A   ? left - right
         : r.equation == 0x800B ? right - left
                                : left + right;
}

static uint8_t draw_channel(const DrawState *state, int s, int d, int sa, int da,
                            int alpha) {
  int value;
  switch (state->blend) {
  case 1:
    value = (s * sa + 127) / 255 + d;
    break;
  case 2:
    value = (s * d + d * (255 - sa) + 127) / 255;
    break;
  case 3:
    value = s + d;
    break;
  case 4:
    value = s - d;
    break;
  case 5:
    value = s + (d * (255 - sa) + 127) / 255;
    break;
  case 6:
  case 7:
    value = draw_rule(alpha ? state->alpha : state->rgb, s, d, sa, da, alpha);
    break;
  default:
    value = (s * sa + 127) / 255 + (d * (255 - sa) + 127) / 255;
    break;
  }
  return value > 255 ? 255 : value < 0 ? 0 : (uint8_t)value;
}

/* Textured alpha uses the RGBA8 attachment's fixed-point factors. For
 * p = channel * weight, (257*p + 32768) >> 16 equals (p + (p >> 8) + 128)
 * >> 8. None of the four 16-bit lanes can carry into the next. */
static inline uint64_t draw_scaled(DrawColor c, unsigned weight) {
  uint32_t word;
  memcpy(&word, &c, 4);
  const uint64_t mask = UINT64_C(0x00ff00ff00ff00ff);
  uint64_t lanes = (word | ((uint64_t)word << 24)) & mask;
  uint64_t q = lanes * weight;
  return ((q + ((q >> 8) & mask) + UINT64_C(0x0080008000800080)) >> 8) & mask;
}

static inline void draw_over(DrawColor *dst, DrawColor c) {
  if (c.a == 255) {
    *dst = c;
    return;
  }
  if (!c.a) {
    return;
  }
  uint64_t result = draw_scaled(c, c.a) + draw_scaled(*dst, 255 - c.a);
  uint32_t word = (uint32_t)(result | (result >> 24));
  memcpy(dst, &word, 4);
}

static inline void draw_pixel(const DrawState *state, DrawColor *to, DrawColor c,
                              int textured) {
  if (state->blend == 0) {
    if (textured) {
      draw_over(to, c);
      return;
    }
    if (c.a == 255) {
      *to = c;
      return;
    }
    if (!c.a) {
      /* 0 + (d * 255 + 127) / 255 leaves the destination unchanged. */
      return;
    }
  }
  DrawColor d = *to;
  to->r = draw_channel(state, c.r, d.r, c.a, d.a, 0);
  to->g = draw_channel(state, c.g, d.g, c.a, d.a, 0);
  to->b = draw_channel(state, c.b, d.b, c.a, d.a, 0);
  to->a = draw_channel(state, c.a, d.a, c.a, d.a, 1);
}

static int draw_wrap(int i, int n, int wrap) {
  if ((unsigned)i < (unsigned)n) {
    return i;
  }
  if (wrap == 3 && i < 0) {
    i = -i - 1;
  }
  if (wrap == 1 || wrap == 3) {
    return i < 0 ? 0 : i >= n ? n - 1 : i;
  }
  int cycle = wrap == 0 ? n : 2 * n;
  i %= cycle;
  if (i < 0) {
    i += cycle;
  }
  return i < n ? i : cycle - i - 1;
}

static inline DrawColor draw_texel(const DrawState *state, int x, int y) {
  const DrawTexture *t = state->texture;
  x = draw_wrap(x, t->width, state->wrap);
  y = draw_wrap(y, t->height, state->wrap);
  if (state->flipped) {
    y = t->height - 1 - y;
  }
  return t->pixels[(size_t)y * t->width + x];
}

static DrawColor draw_mix(DrawColor a, DrawColor b, float t) {
  return (DrawColor){
      (uint8_t)(a.r + (b.r - a.r) * t + 0.5f), (uint8_t)(a.g + (b.g - a.g) * t + 0.5f),
      (uint8_t)(a.b + (b.b - a.b) * t + 0.5f), (uint8_t)(a.a + (b.a - a.a) * t + 0.5f)};
}

/* Keep huge or undefined coordinates inside the int range. */
static inline int draw_floor(float v) {
  return v >= -1e9f && v <= 1e9f ? (int)floorf(v) : 0;
}

static DrawColor draw_sample(const DrawState *state, float s, float t) {
  float u = s * state->texture->width, v = t * state->texture->height;
  if (!state->filter) {
    return draw_texel(state, draw_floor(u), draw_floor(v));
  }
  u -= 0.5f;
  v -= 0.5f;
  int x = draw_floor(u), y = draw_floor(v);
  DrawColor top = draw_mix(draw_texel(state, x, y), draw_texel(state, x + 1, y), u - x);
  DrawColor bottom =
      draw_mix(draw_texel(state, x, y + 1), draw_texel(state, x + 1, y + 1), u - x);
  return draw_mix(top, bottom, v - y);
}

static inline DrawColor draw_tint(DrawColor a, DrawColor b) {
  return (DrawColor){
      (uint8_t)((a.r * b.r + 127) / 255), (uint8_t)((a.g * b.g + 127) / 255),
      (uint8_t)((a.b * b.b + 127) / 255), (uint8_t)((a.a * b.a + 127) / 255)};
}

static int draw_inside(const DrawState *state, int x, int y) {
  const float *c = state->clip;
  return !state->clipping ||
         (x >= c[0] && x < c[0] + c[2] && y >= c[1] && y < c[1] + c[3]);
}

typedef struct {
  float s, t, ds, dt;
} DrawPlane;

static float draw_coord(float pos, int size, int flip) {
  float scale = (flip ? -2.0f : 2.0f) / size;
  float clip = (float)((double)scale * pos + (flip ? 1.0f : -1.0f));
  return (float)((clip + 1.0) * (0.5 * size));
}

static int draw_plane(const DrawSurface *s, const DrawVertex *v, DrawPlane *uv) {
  int i = v[0].y == v[1].y ? 0 : 1;
  const DrawVertex *a = &v[i], *b = &v[i + 1], *c = &v[i + 2], *d = &v[(i + 3) % 4];
  if (a->y != b->y || b->x != c->x || c->y != d->y || d->x != a->x || a->v != b->v ||
      b->u != c->u || c->v != d->v || d->u != a->u) {
    return 0;
  }
  float x = draw_coord(b->x, s->width, 0);
  float y = draw_coord(b->y, s->height, 1);
  float width = x - draw_coord(a->x, s->width, 0);
  float height = draw_coord(c->y, s->height, 1) - y;
  if (fabsf(width * height) < 0.000001f) {
    return 0;
  }
  float inverse = 1.0f / (width * height);
  uv->ds = (b->u - a->u) * (height * inverse);
  uv->dt = (c->v - b->v) * (width * inverse);
  uv->s = b->u - uv->ds * (x - 0.5f);
  uv->t = b->v - uv->dt * (y - 0.5f);
  return 1;
}

static inline float draw_cross(const DrawVertex *a, const DrawVertex *b, float x,
                               float y) {
  return (b->x - a->x) * (y - a->y) - (b->y - a->y) * (x - a->x);
}

static int draw_edge(const DrawVertex *from, const DrawVertex *to) {
  return from->y > to->y || (from->y == to->y && from->x < to->x);
}

static int draw_low(float a, float b, float c) {
  float low = floorf(fminf(a, fminf(b, c)));
  return low > 0 ? low < 1e9f ? (int)low : 1000000000 : 0;
}

static int draw_high(float a, float b, float c, int size) {
  float high = ceilf(fmaxf(a, fmaxf(b, c)));
  return high < size ? high > 0 ? (int)high : 0 : size;
}

/* The first pixel of a row that can lie inside a triangle. It may be too far
 * left, never too far right. */
static float draw_start(const DrawVertex *a, const DrawVertex *b, float py, float x) {
  float dy = b->y - a->y;
  if (dy < -0.001f) {
    float cross = a->x + (b->x - a->x) * (py - a->y) / dy;
    if (cross - 3 > x && cross < 1e5f) {
      return cross - 3;
    }
  }
  return x;
}

/* At fixed y an edge accepts a prefix or suffix of the row. Division gives
 * a nearby boundary only. Check the pixel centers on both sides with the
 * original cross product so ties and nearly horizontal edges round exactly. */
static inline void draw_cut(const DrawVertex *a, const DrawVertex *b, float py,
                            int *left, int *right) {
  float dy = b->y - a->y;
  if (dy == 0) {
    float side = draw_cross(a, b, 0, py);
    if (side < 0 || (side == 0 && !draw_edge(a, b))) {
      *right = *left;
    }
    return;
  }
  /* The most restrictive pixel is at one end of the span. A passing
   * center there means the whole row survives this edge. */
  if (dy < 0 ? draw_cross(a, b, *left + 0.5f, py) >= 0
             : draw_cross(a, b, *right - 0.5f, py) > 0) {
    return;
  }
  float edge = a->x + (b->x - a->x) * (py - a->y) / dy;
  int x = edge <= *left ? *left : edge >= *right ? *right : (int)edge;
  /* Upward edges include zero, downward edges exclude it. In both cases
   * the boundary is the first center at or to the right of the line. */
  if (dy < 0) {
    while (x > *left && draw_cross(a, b, x - 0.5f, py) >= 0) {
      x--;
    }
    while (x < *right && draw_cross(a, b, x + 0.5f, py) < 0) {
      x++;
    }
    *left = x;
  } else {
    while (x > *left && draw_cross(a, b, x - 0.5f, py) <= 0) {
      x--;
    }
    while (x < *right && draw_cross(a, b, x + 0.5f, py) > 0) {
      x++;
    }
    *right = x;
  }
}

#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
#include <emmintrin.h>

static inline void draw_rgba4(DrawColor *row, __m128i pixels, __m128i tint, int white);

/* Modulation rounds to the nearest byte before blending. */
static inline __m128i draw_modulate(__m128i c, __m128i tint) {
  __m128i q = _mm_add_epi16(_mm_mullo_epi16(c, tint), _mm_set1_epi16(128));
  return _mm_mulhi_epu16(q, _mm_set1_epi16(257));
}

static inline __m128 draw_weights(const DrawVertex *a, const DrawVertex *b, __m128 px,
                                  float py, float area) {
  __m128 left = _mm_set1_ps((b->x - a->x) * (py - a->y));
  __m128 right =
      _mm_mul_ps(_mm_set1_ps(b->y - a->y), _mm_sub_ps(px, _mm_set1_ps(a->x)));
  return _mm_div_ps(_mm_sub_ps(left, right), _mm_set1_ps(area));
}

static inline __m128i draw_fade_pair(__m128i dst, __m128i alpha) {
  __m128i weight = _mm_sub_epi16(_mm_set1_epi16(255), alpha);
  __m128i src = _mm_and_si128(alpha, _mm_set_epi16(-1, 0, 0, 0, -1, 0, 0, 0));
  return _mm_add_epi16(draw_modulate(dst, weight), draw_modulate(src, alpha));
}
#endif

/* A black gradient only needs the alpha interpolation. Keep the three
 * divisions and sum in the same order as the general triangle path. */
static void draw_fade(DrawColor *row, int left, int right, float py, float area,
                      const DrawVertex *a, const DrawVertex *b, const DrawVertex *c) {
  int x = left;
#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
  for (; x + 4 <= right; x += 4) {
    __m128 px = _mm_add_ps(_mm_set1_ps(x), _mm_setr_ps(.5f, 1.5f, 2.5f, 3.5f));
    __m128 u = _mm_mul_ps(draw_weights(b, c, px, py, area), _mm_set1_ps(a->tint.a));
    __m128 v = _mm_mul_ps(draw_weights(c, a, px, py, area), _mm_set1_ps(b->tint.a));
    __m128 w = _mm_mul_ps(draw_weights(a, b, px, py, area), _mm_set1_ps(c->tint.a));
    __m128 value = _mm_add_ps(_mm_add_ps(u, v), w);
    /* For nonnegative values, truncate twice the value to keep the half
     * bit, then round in integers. Adding 0.5f could round up too early. */
    __m128i twice = _mm_cvttps_epi32(_mm_add_ps(value, value));
    __m128i alpha = _mm_srli_epi32(_mm_add_epi32(twice, _mm_set1_epi32(1)), 1);
    alpha = _mm_and_si128(alpha, _mm_set1_epi32(255));
    alpha = _mm_or_si128(alpha, _mm_slli_epi32(alpha, 16));
    __m128i dst = _mm_loadu_si128((const __m128i_u *)(row + x));
    __m128i zero = _mm_setzero_si128();
    __m128i lo =
        draw_fade_pair(_mm_unpacklo_epi8(dst, zero), _mm_unpacklo_epi32(alpha, alpha));
    __m128i hi =
        draw_fade_pair(_mm_unpackhi_epi8(dst, zero), _mm_unpackhi_epi32(alpha, alpha));
    _mm_storeu_si128((__m128i_u *)(row + x), _mm_packus_epi16(lo, hi));
  }
#endif
  for (; x < right; x++) {
    float px = x + 0.5f;
    float u = draw_cross(b, c, px, py) / area;
    float v = draw_cross(c, a, px, py) / area;
    float w = draw_cross(a, b, px, py) / area;
    float value = u * a->tint.a + v * b->tint.a + w * c->tint.a;
    int alpha = (uint8_t)(int)((double)value + 0.5);
    int inv = 255 - alpha;
    DrawColor d = row[x];
    row[x] = (DrawColor){(d.r * inv + 127) / 255, (d.g * inv + 127) / 255,
                         (d.b * inv + 127) / 255,
                         (alpha * alpha + 127) / 255 + (d.a * inv + 127) / 255};
  }
}

/* Compute the same barycentric coordinates as draw_triangle for a plain
 * point-sampled texture. Only truncate coordinates known to be in range.
 * Wrapped and flipped edges still follow draw_sample's addressing rules. */
static void draw_points(const DrawState *state, DrawColor *row, int left, int right,
                        float py, float area, const DrawVertex *a, const DrawVertex *b,
                        const DrawVertex *c) {
  int x = left;
#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
  const DrawTexture *t = state->texture;
  /* Floats represent these bounds exactly. Uploads cap height at 65536. */
  if (!state->flipped && t->width <= 16777216) {
    __m128 width = _mm_set1_ps(t->width), height = _mm_set1_ps(t->height);
    for (; x + 4 <= right; x += 4) {
      __m128 px = _mm_add_ps(_mm_set1_ps(x), _mm_setr_ps(.5f, 1.5f, 2.5f, 3.5f));
      __m128 u = draw_weights(b, c, px, py, area);
      __m128 v = draw_weights(c, a, px, py, area);
      __m128 w = draw_weights(a, b, px, py, area);
      __m128 sx = u * _mm_set1_ps(a->u) + v * _mm_set1_ps(b->u) + w * _mm_set1_ps(c->u);
      __m128 sy = u * _mm_set1_ps(a->v) + v * _mm_set1_ps(b->v) + w * _mm_set1_ps(c->v);
      sx = _mm_mul_ps(sx, width);
      sy = _mm_mul_ps(sy, height);
      __m128 valid = _mm_and_ps(_mm_cmplt_ps(sx, width), _mm_cmplt_ps(sy, height));
      valid = _mm_and_ps(valid, _mm_cmpge_ps(sx, _mm_setzero_ps()));
      valid = _mm_and_ps(valid, _mm_cmpge_ps(sy, _mm_setzero_ps()));
      if (_mm_movemask_ps(valid) != 15) {
        break;
      }
      int ix[4], iy[4];
      _mm_storeu_si128((__m128i_u *)ix, _mm_cvttps_epi32(sx));
      _mm_storeu_si128((__m128i_u *)iy, _mm_cvttps_epi32(sy));
      /* Gather only the addressed texels. A sloping span can sample
       * four different rows or end at the last pixel of the texture. */
      if (t->opaque) {
        for (int k = 0; k < 4; k++) {
          row[x + k] = t->pixels[(size_t)iy[k] * t->width + ix[k]];
        }
        continue;
      }
      DrawColor sample[4];
      for (int k = 0; k < 4; k++) {
        sample[k] = t->pixels[(size_t)iy[k] * t->width + ix[k]];
      }
      __m128i pixels = _mm_loadu_si128((const __m128i_u *)sample);
      draw_rgba4(row + x, pixels, _mm_setzero_si128(), 1);
    }
  }
#endif
  for (; x < right; x++) {
    float px = x + 0.5f;
    float u = draw_cross(b, c, px, py) / area;
    float v = draw_cross(c, a, px, py) / area;
    float w = draw_cross(a, b, px, py) / area;
    draw_over(row + x, draw_sample(state, u * a->u + v * b->u + w * c->u,
                                   u * a->v + v * b->v + w * c->v));
  }
}

static void draw_spans(DrawSurface *s, const DrawVertex *a, const DrawVertex *b,
                       const DrawVertex *c, int x0, int x1, int y0, int y1,
                       float area) {
  DrawColor color = a->tint;
  if (!color.a && !area) {
    return;
  }
  if (s->state.clipping) {
    const float *r = s->state.clip;
    float right = r[0] + r[2], bottom = r[1] + r[3];
    if (!(r[0] < x1 && r[1] < y1 && right > x0 && bottom > y0)) {
      return;
    }
    if (x0 < r[0]) {
      x0 = (int)ceilf(r[0]);
    }
    if (y0 < r[1]) {
      y0 = (int)ceilf(r[1]);
    }
    if (x1 > right) {
      x1 = (int)ceilf(right);
    }
    if (y1 > bottom) {
      y1 = (int)ceilf(bottom);
    }
  }
  if (x0 >= x1) {
    return;
  }
  /* A vertical edge cuts every row at the same pixel. Keep the original
   * vertex order for interpolation, including near half-pixel boundaries. */
  const DrawVertex *p = a, *q = b, *r = c;
  if (a->x == b->x) {
    p = b;
    q = c;
    r = a;
  } else if (b->x == c->x) {
    p = c;
    q = a;
    r = b;
  }
  int vertical = r->x == p->x;
  if (vertical) {
    draw_cut(r, p, y0 + 0.5f, &x0, &x1);
  }
  int inv = 255 - color.a;
  DrawColor src = draw_tint(color, (DrawColor){color.a, color.a, color.a, color.a});
  for (int y = y0; y < y1; y++) {
    int left = x0, right = x1;
    draw_cut(p, q, y + 0.5f, &left, &right);
    draw_cut(q, r, y + 0.5f, &left, &right);
    if (!vertical) {
      draw_cut(r, p, y + 0.5f, &left, &right);
    }
    DrawColor *row = s->pixels + (size_t)y * s->width;
    if (s->state.texture) {
      draw_points(&s->state, row, left, right, y + 0.5f, area, a, b, c);
    } else if (area) {
      draw_fade(row, left, right, y + 0.5f, area, a, b, c);
    } else if (color.a == 255) {
      for (int x = left; x < right; x++) {
        row[x] = color;
      }
    } else {
      /* Untextured blending rounds each contribution separately. */
      for (int x = left; x < right; x++) {
        DrawColor d = row[x];
        row[x] = (DrawColor){
            src.r + (d.r * inv + 127) / 255, src.g + (d.g * inv + 127) / 255,
            src.b + (d.b * inv + 127) / 255, src.a + (d.a * inv + 127) / 255};
      }
    }
  }
}

static void draw_triangle(DrawSurface *s, DrawVertex a, DrawVertex b, DrawVertex c,
                          const DrawPlane *plane) {
  const DrawState *state = &s->state;
  float area = draw_cross(&a, &b, c.x, c.y);
  if (!(fabsf(area) >= 0.000001f) || area > 0) {
    return;
  }
  DrawVertex swap = c;
  c = b;
  b = swap;
  area = -area;
  int x0 = draw_low(a.x, b.x, c.x), x1 = draw_high(a.x, b.x, c.x, s->width);
  int y0 = draw_low(a.y, b.y, c.y), y1 = draw_high(a.y, b.y, c.y, s->last_row);
  y0 = y0 < s->first_row ? s->first_row : y0;
  /* Keep the same rasterizer choice as an unclipped replay. */
  int wide = x1 - x0 >= 12;
  if (s->last_col) {
    x0 = x0 < s->first_col ? s->first_col : x0;
    x1 = x1 > s->last_col ? s->last_col : x1;
    if (x0 >= x1) {
      return;
    }
  }
  int solid = !memcmp(&a.tint, &b.tint, 4) && !memcmp(&a.tint, &c.tint, 4);
  int white =
      solid && a.tint.r == 255 && a.tint.g == 255 && a.tint.b == 255 && a.tint.a == 255;
  int eu = draw_edge(&b, &c), ev = draw_edge(&c, &a), ew = draw_edge(&a, &b);
  int near = fabsf(a.x) < 1e5f && fabsf(a.y) < 1e5f && fabsf(b.x) < 1e5f &&
             fabsf(b.y) < 1e5f && fabsf(c.x) < 1e5f && fabsf(c.y) < 1e5f;
  if (near && !state->texture && !state->blend && wide) {
    if (solid || !(a.tint.r | a.tint.g | a.tint.b | b.tint.r | b.tint.g | b.tint.b |
                   c.tint.r | c.tint.g | c.tint.b)) {
      draw_spans(s, &a, &b, &c, x0, x1, y0, y1, solid ? 0 : area);
      return;
    }
  }
  if (near && white && state->texture && !state->filter && !state->blend && !plane &&
      wide) {
    draw_spans(s, &a, &b, &c, x0, x1, y0, y1, area);
    return;
  }
  int weights = !solid || (state->texture && !plane);
  for (int y = y0; y < y1; y++) {
    DrawColor *row = s->pixels + (size_t)y * s->width;
    float q = plane ? (float)((double)plane->dt * (s->height - 1 - y) + plane->t) : 0;
    int entered = 0;
    int from = x0;
    if (near) {
      float start = draw_start(&a, &b, y + 0.5f, x0);
      start = draw_start(&b, &c, y + 0.5f, start);
      from = (int)draw_start(&c, &a, y + 0.5f, start);
    }
    for (int x = from; x < x1; x++) {
      float px = x + 0.5f, py = y + 0.5f;
      float u = draw_cross(&b, &c, px, py), v = draw_cross(&c, &a, px, py),
            w = draw_cross(&a, &b, px, py);
      if (u < 0 || v < 0 || w < 0 || (u == 0 && !eu) || (v == 0 && !ev) ||
          (w == 0 && !ew)) {
        if (entered) {
          break;
        }
        continue;
      }
      entered = 1;
      if (!draw_inside(state, x, y)) {
        continue;
      }
      DrawColor col = a.tint;
      if (weights) {
        u /= area;
        v /= area;
        w /= area;
      }
      if (!solid) {
        col.r = (uint8_t)round(u * a.tint.r + v * b.tint.r + w * c.tint.r);
        col.g = (uint8_t)round(u * a.tint.g + v * b.tint.g + w * c.tint.g);
        col.b = (uint8_t)round(u * a.tint.b + v * b.tint.b + w * c.tint.b);
        col.a = (uint8_t)round(u * a.tint.a + v * b.tint.a + w * c.tint.a);
      }
      if (state->texture) {
        float r = plane ? (float)((double)plane->ds * x + plane->s)
                        : u * a.u + v * b.u + w * c.u;
        DrawColor texel =
            draw_sample(state, r, plane ? q : u * a.v + v * b.v + w * c.v);
        col = white ? texel : draw_tint(texel, col);
      }
      draw_pixel(state, row + x, col, state->texture != NULL);
    }
  }
}

/* A tall opaque strip has two vertical sides. Fill its middle in whole rows
 * and leave any sloping caps to the original two triangles. The diagonal
 * crosses far fewer columns than rows. Check both directed edge tests at
 * each crossing: floating-point rounding can leave a hole, while duplicate
 * coverage is harmless for an opaque fill. */
static int draw_strip(DrawSurface *s, const DrawVertex *v) {
  const DrawVertex *a = v, *b = v + 1, *c = v + 2, *d = v + 3;
  if (s->state.texture || s->state.blend || a->tint.a != 255 || a->x != b->x ||
      c->x != d->x ||
      !(a->x > -1e5f && c->x < 1e5f && c->x - a->x >= 12 && a->y > -1e5f &&
        d->y > -1e5f && b->y < 1e5f && c->y < 1e5f && a->y < b->y && d->y < c->y) ||
      memcmp(&a->tint, &b->tint, 4) || memcmp(&a->tint, &c->tint, 4) ||
      memcmp(&a->tint, &d->tint, 4)) {
    return 0;
  }
  int top = (int)ceilf(fmaxf(a->y, d->y)), bottom = (int)floorf(fminf(b->y, c->y));
  int first = s->first_row, last = s->last_row;
  top = top < first ? first : top;
  bottom = bottom > last ? last : bottom;
  int left = (int)ceil((double)a->x - .5), right = (int)ceil((double)c->x - .5);
  left = left < 0 ? 0 : left;
  right = right > s->width ? s->width : right;
  if (s->last_col && (left < s->first_col || right > s->last_col)) {
    return 0;
  }
  if (left >= right || bottom - top < 2 * (right - left) ||
      !draw_inside(&s->state, left, top) ||
      !draw_inside(&s->state, right - 1, bottom - 1)) {
    return 0;
  }
  /* The outer edge tests are monotone in x and y. Check the limiting row
   * at both ends, including the neighboring centers just outside the strip. */
  for (int i = 0; i < 2; i++) {
    float x = i ? right - .5f : left + .5f;
    if (draw_cross(a, d, x, top + .5f) <= 0 || draw_cross(c, b, x, bottom - .5f) <= 0) {
      return 0;
    }
  }
  if (draw_cross(c, a, left - .5f, top + .5f) >= 0 ||
      draw_cross(a, c, right + .5f, bottom - .5f) > 0) {
    return 0;
  }
  /* The estimate only chooses where to test. The lower triangle must
   * include split and everything below it, the upper one all rows above. */
  float slope = (c->y - a->y) / (c->x - a->x);
  for (int x = left; x < right; x++) {
    float px = x + .5f;
    int split = (int)floorf(a->y + (px - a->x) * slope + .5f);
    if ((split < bottom && draw_cross(a, c, px, split + .5f) <= 0) ||
        (split > top && draw_cross(c, a, px, split - .5f) < 0)) {
      return 0;
    }
  }
  if (top > first && (a->y < top || d->y < top)) {
    s->last_row = top;
    draw_triangle(s, *a, *b, *c, NULL);
    draw_triangle(s, *a, *c, *d, NULL);
    s->last_row = last;
  }
  if (bottom < last && (b->y > bottom || c->y > bottom)) {
    s->first_row = bottom;
    draw_triangle(s, *a, *b, *c, NULL);
    draw_triangle(s, *a, *c, *d, NULL);
    s->first_row = first;
  }
  for (int y = top; y < bottom; y++) {
    DrawColor *row = s->pixels + (size_t)y * s->width;
    for (int x = left; x < right; x++) {
      row[x] = a->tint;
    }
  }
  return 1;
}

/* How often the two triangles of a quad cover a pixel at their shared edge. */
static int draw_shared(const DrawVertex *v, int x, int y) {
  float px = x + 0.5f, py = y + 0.5f;
  float one = draw_cross(&v[0], &v[2], px, py), two = draw_cross(&v[2], &v[0], px, py);
  return (one > 0 || (one == 0 && draw_edge(&v[0], &v[2]))) +
         (two > 0 || (two == 0 && draw_edge(&v[2], &v[0])));
}

#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
/* Apply the same fixed-point blend as draw_scaled to two RGBA pixels. */
static inline __m128i draw_products(__m128i c, __m128i weight) {
  __m128i q = _mm_mullo_epi16(c, weight);
  q = _mm_add_epi16(q, _mm_srli_epi16(q, 8));
  return _mm_srli_epi16(_mm_add_epi16(q, _mm_set1_epi16(128)), 8);
}

static inline __m128i draw_pair(__m128i src, __m128i dst) {
  __m128i a = _mm_shufflelo_epi16(src, 255);
  a = _mm_shufflehi_epi16(a, 255);
  return _mm_add_epi16(draw_products(src, a),
                       draw_products(dst, _mm_sub_epi16(_mm_set1_epi16(255), a)));
}

/* Share the same fixed-point blend between scattered triangle samples and
 * consecutive rectangle texels. Each lane carries one RGBA8 pixel. */
static inline void draw_rgba4(DrawColor *row, __m128i pixels, __m128i tint, int white) {
  __m128i zero = _mm_setzero_si128();
  if ((_mm_movemask_epi8(_mm_cmpeq_epi8(pixels, zero)) & 0x8888) == 0x8888) {
    return;
  }
  if (white && (_mm_movemask_epi8(_mm_cmpeq_epi8(pixels, _mm_set1_epi8(-1))) &
                0x8888) == 0x8888) {
    _mm_storeu_si128((__m128i_u *)row, pixels);
    return;
  }
  __m128i lo = _mm_unpacklo_epi8(pixels, zero), hi = _mm_unpackhi_epi8(pixels, zero);
  if (!white) {
    lo = draw_modulate(lo, tint);
    hi = draw_modulate(hi, tint);
  }
  __m128i dst = _mm_loadu_si128((const __m128i_u *)row);
  lo = draw_pair(lo, _mm_unpacklo_epi8(dst, zero));
  hi = draw_pair(hi, _mm_unpackhi_epi8(dst, zero));
  _mm_storeu_si128((__m128i_u *)row, _mm_packus_epi16(lo, hi));
}

/* A point-sampled span can read consecutive pixels or every other pixel
 * at half scale. Both loads stay inside the first and last selected texels. */
static inline void draw_block(DrawColor *row, const DrawColor *src, int step,
                              __m128i tint, int white) {
  __m128i pixels = _mm_loadu_si128((const __m128i_u *)src);
  if (step == 2) {
    __m128i tail = _mm_loadu_si128((const __m128i_u *)(src + 3));
    pixels = _mm_castps_si128(_mm_shuffle_ps(
        _mm_castsi128_ps(pixels), _mm_castsi128_ps(tail), _MM_SHUFFLE(3, 1, 2, 0)));
  }
  draw_rgba4(row, pixels, tint, white);
}
#endif

static inline void draw_span(DrawColor *row, const DrawColor *src,
                             const DrawColumn *cols, int begin, int end, int step,
                             int opaque, DrawColor tint, int white) {
  if (white && opaque && step == 1) {
    memcpy(row + begin, src + cols[begin].left, (end - begin) * sizeof *row);
    return;
  }
#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
  if (end - begin >= 4 && (step || !white || !opaque)) {
    int32_t rgba;
    memcpy(&rgba, &tint, 4);
    __m128i color = _mm_unpacklo_epi8(_mm_set1_epi32(rgba), _mm_setzero_si128());
    if (step) {
      for (; begin + 4 <= end; begin += 4) {
        draw_block(row + begin, src + cols[begin].left, step, color, white);
      }
    } else {
      /* Fractional scales and wrapped UVs can repeat or skip texels.
       * Gather only the four selected samples, then blend as usual. */
      for (; begin + 4 <= end; begin += 4) {
        DrawColor sample[4];
        for (int k = 0; k < 4; k++) {
          sample[k] = src[cols[begin + k].left];
        }
        draw_rgba4(row + begin, _mm_loadu_si128((const __m128i_u *)sample), color,
                   white);
      }
    }
  }
#endif
  if (white && opaque) {
    for (int x = begin; x < end; x++) {
      row[x] = src[cols[x].left];
    }
  } else if (white) {
    for (int x = begin; x < end; x++) {
      draw_over(row + x, src[cols[x].left]);
    }
  } else {
    for (int x = begin; x < end; x++) {
      draw_over(row + x, draw_tint(src[cols[x].left], tint));
    }
  }
}

/* An upright textured quad of one tint. Every row uses the same texture columns,
 * so they are found once. Coverage follows zr_rectangle or zr_triangle. */
static int draw_quad(DrawSurface *s, const DrawVertex *v, const DrawPlane *plane) {
  const DrawState *state = &s->state;
  const DrawTexture *t = state->texture;
  float left = fminf(v[0].x, v[2].x), right = fmaxf(v[0].x, v[2].x);
  float top = fminf(v[0].y, v[2].y), bottom = fmaxf(v[0].y, v[2].y);
  if (!plane || memcmp(&v[0].tint, &v[1].tint, 4) ||
      memcmp(&v[0].tint, &v[2].tint, 4) || memcmp(&v[0].tint, &v[3].tint, 4) ||
      !(left > -1e5f && top > -1e5f && right < 1e5f && bottom < 1e5f) ||
      !((right - left) * (bottom - top) > 0.001f)) {
    return 0;
  }
  if (draw_cross(&v[0], &v[1], v[2].x, v[2].y) > 0) {
    return 1;
  }
  int x0 = draw_low(left, left, left), x1 = draw_high(right, right, right, s->width);
  int y0 = draw_low(top, top, top), y1 = draw_high(bottom, bottom, bottom, s->height);
  x0 += x0 < x1 && x0 + 0.5f < left;
  x1 -= x0 < x1 && x1 - 0.5f >= right;
  y0 += y0 < y1 && y0 + 0.5f < top;
  y1 -= y0 < y1 && y1 - 0.5f >= bottom;
  y0 = y0 < s->first_row ? s->first_row : y0;
  y1 = y1 > s->last_row ? s->last_row : y1;
  if (s->last_col) {
    x0 = x0 < s->first_col ? s->first_col : x0;
    x1 = x1 > s->last_col ? s->last_col : x1;
  }
  if (state->clipping) {
    const float *c = state->clip;
    while (x0 < x1 && !(x0 >= c[0])) {
      x0++;
    }
    while (x0 < x1 && !(x1 - 1 < c[0] + c[2])) {
      x1--;
    }
  }
  if (x0 >= x1 || y0 >= y1) {
    return 1;
  }
  if (s->column_count < s->width) {
    DrawColumn *columns = realloc(s->columns, s->width * sizeof *columns);
    if (!columns) {
      return 0;
    }
    s->columns = columns;
    s->column_count = s->width;
  }
  DrawColumn *columns = s->columns;
  int point = !state->filter && !state->blend;
  int step = 1;
  for (int x = x0; x < x1; x++) {
    float u = (float)((double)plane->ds * x + plane->s) * t->width;
    u -= state->filter ? 0.5f : 0;
    int i = draw_floor(u);
    if (point) {
      columns[x].left = draw_wrap(i, t->width, state->wrap);
      if (x == x0 + 1 && columns[x].left - columns[x0].left == 2) {
        step = 2;
      }
      if (columns[x].left - columns[x0].left != (x - x0) * step) {
        step = 0;
      }
      continue;
    }
    columns[x] = (DrawColumn){draw_wrap(i, t->width, state->wrap),
                              draw_wrap(i + 1, t->width, state->wrap), u - i};
  }
  DrawColor tint = v[0].tint;
  int white = tint.r == 255 && tint.g == 255 && tint.b == 255 && tint.a == 255;
  /* For integral corners with area <= 2^23, both half-integer edge
   * products are exact, so the two edge tests are complementary. */
  int exact = (right - left) * (bottom - top) <= 8388608 && left == floorf(left) &&
              right == floorf(right) && top == floorf(top) && bottom == floorf(bottom);
  /* zr_rectangle covers each pixel once. Other vertex orders and formats
   * still use the two independent edge tests of zr_triangle. */
  if (point && state->rgba && v[0].x == v[1].x && v[0].x < v[2].x && v[0].y < v[2].y) {
    exact = 1;
  }
  float slope = (v[2].x - v[0].x) / (v[2].y - v[0].y);
  for (int y = y0; y < y1; y++) {
    if (!draw_inside(state, x0, y)) {
      continue;
    }
    DrawColor *row = s->pixels + (size_t)y * s->width;
    float h = (float)((double)plane->dt * (s->height - 1 - y) + plane->t) * t->height;
    h -= state->filter ? 0.5f : 0;
    int j = draw_floor(h);
    int upper = draw_wrap(j, t->height, state->wrap);
    if (point) {
      if (state->flipped) {
        upper = t->height - 1 - upper;
      }
      const DrawColor *src = t->pixels + (size_t)upper * t->width;
      int begin = x0;
      if (!exact) {
        float shared = v[0].x + slope * (y + 0.5f - v[0].y);
        int middle = draw_floor(shared);
        for (int x = middle - 3; x <= middle + 3; x++) {
          if (x < x0 || x >= x1 || fabsf(x + 0.5f - shared) > 2) {
            continue;
          }
          int times = draw_shared(v, x, y);
          if (times == 1) {
            continue;
          }
          if (begin < x) {
            draw_span(row, src, columns, begin, x, step, t->opaque, tint, white);
          }
          if (times == 2) {
            DrawColor c = src[columns[x].left];
            if (!white) {
              c = draw_tint(c, tint);
            }
            draw_over(row + x, c);
            draw_over(row + x, c);
          }
          begin = x + 1;
        }
      }
      if (begin < x1) {
        draw_span(row, src, columns, begin, x1, step, t->opaque, tint, white);
      }
      continue;
    }
    int lower = draw_wrap(j + 1, t->height, state->wrap);
    if (state->flipped) {
      upper = t->height - 1 - upper;
      lower = t->height - 1 - lower;
    }
    const DrawColor *above = t->pixels + (size_t)upper * t->width;
    const DrawColor *below = t->pixels + (size_t)lower * t->width;
    float shared = v[0].x + slope * (y + 0.5f - v[0].y);
    for (int x = x0; x < x1; x++) {
      const DrawColumn *at = &columns[x];
      DrawColor c = above[at->left];
      if (state->filter) {
        c = draw_mix(draw_mix(c, above[at->right], at->mix),
                     draw_mix(below[at->left], below[at->right], at->mix), h - j);
      }
      c = white ? c : draw_tint(c, tint);
      int times = fabsf(x + 0.5f - shared) > 2 ? 1 : draw_shared(v, x, y);
      while (times--) {
        draw_pixel(state, row + x, c, 1);
      }
    }
  }
  return 1;
}

static uint8_t draw_lerp(int a, int b, float t) {
  return (uint8_t)(float)(a + (b - a) * t);
}

static void draw_line(DrawSurface *s, const DrawVertex *a, const DrawVertex *b) {
  float dx = b->x - a->x, dy = b->y - a->y;
  int horizontal = fabsf(dx) >= fabsf(dy);
  float first = horizontal ? a->x : a->y, last = horizontal ? b->x : b->y;
  if (!(first < last || first > last)) {
    return;
  }
  double from = ceil(fmin(first, last) - 0.5f), to = ceil(fmax(first, last) - 0.5f);
  int size = horizontal ? s->width : s->height;
  int lo = from > 0 ? from < size ? (int)from : size : 0;
  int hi = to < size ? to > 0 ? (int)to : 0 : size;
  for (int i = lo; i < hi; i++) {
    float t = (i + 0.5f - first) / (last - first);
    int x = horizontal ? i : draw_floor(a->x + dx * t - 0.00001f);
    int y = horizontal ? draw_floor(a->y + dy * t + 0.00001f) : i;
    if (x < s->first_col || (s->last_col && x >= s->last_col) || y < s->first_row ||
        x >= s->width || y >= s->last_row || !draw_inside(&s->state, x, y)) {
      continue;
    }
    float k = t < 0 ? 0 : t > 1 ? 1 : t;
    DrawColor col = {
        draw_lerp(a->tint.r, b->tint.r, k), draw_lerp(a->tint.g, b->tint.g, k),
        draw_lerp(a->tint.b, b->tint.b, k), draw_lerp(a->tint.a, b->tint.a, k)};
    draw_pixel(&s->state, s->pixels + (size_t)y * s->width + x, col, 0);
  }
}

static int draw_dimensions(int width, int height) {
  return width >= 1 && height >= 1 && width <= 16384 && height <= 16384;
}

/* Take a whole canvas from the program, or make one of a new size. */
static int draw_canvas(DrawSurface *s, int width, int height, const char *bytes,
                       size_t size) {
  if (!draw_dimensions(width, height) ||
      (bytes && size != (size_t)width * height * 4)) {
    return 0;
  }
  s->frame_size = 0;
  if (width != s->width || height != s->height) {
    DrawColor *pixels = malloc((size_t)width * height * 4);
    if (!pixels) {
      return 0;
    }
    free(s->pixels);
    s->pixels = pixels;
    s->width = width;
    s->height = height;
  }
  s->first_row = 0;
  s->last_row = height;
  if (bytes) {
    memcpy(s->pixels, bytes, size);
  }
  return 1;
}

static int draw_state(DrawSurface *s, const char *at) {
  int32_t w[DRAW_STATE_WORDS];
  memcpy(w, at, sizeof w);
  DrawState n = {.blend = w[1],
                 .filter = w[2],
                 .wrap = w[3],
                 .flipped = w[4],
                 .clipping = w[8],
                 .rgba = w[13],
                 .rgb = {w[5] & 0xffff, w[5] >> 16 & 0xffff, w[6] & 0xffff},
                 .alpha = {w[7] & 0xffff, w[7] >> 16 & 0xffff, w[6] >> 16 & 0xffff}};
  memcpy(n.clip, w + 9, sizeof n.clip);
  if (w[0] && s->capacity) {
    n.texture = *draw_slot(s, w[0]);
  }
  s->state = n;
  return !w[0] || n.texture;
}

/* Estimate where small quads cluster while walking the command headers.
 * Only scheduling depends on this approximation. Tall layers and clears
 * are accounted for by the uniform background cost in draw_boundaries. */
enum { DRAW_BINS = 32 };

typedef struct {
  double cost[DRAW_BINS];
} DrawLoad;

static inline void draw_charge(DrawLoad *load, const char *at, int height,
                               int textured) {
  DrawVertex v[4];
  memcpy(v, at, sizeof v);
  float mid = (v[0].y + v[2].y) * .5f;
  float h = fabsf(v[2].y - v[0].y), w = fabsf(v[2].x - v[0].x);
  if (!(mid >= 0 && mid < height && h * 8 < height && w < 16384)) {
    return;
  }
  int bin = (int)mid * DRAW_BINS / height;
  /* Sloped texture spans interpolate both coordinates per sample.
   * Upright sprites can instead use precomputed columns and row copies. */
  int slope =
      (v[0].y != v[3].y || v[1].y != v[2].y) && (v[0].y != v[1].y || v[2].y != v[3].y);
  /* Include a small allowance for column and scanline setup. */
  load->cost[bin] += (w + 12) * (h + 4) * (textured && slope ? 4 : 1);
}

/* A list can be split into bands when it has one canvas size and no GPU pass.
 * Give the canvas that size and return 1. */
static int draw_splits(DrawSurface *s, const char *bytes, size_t size, DrawLoad *load) {
  int texture = s->state.texture != NULL;
  int width = s->width, height = s->height, first = 1;
  for (size_t at = 0; size - at >= 4;) {
    uint32_t head;
    memcpy(&head, bytes + at, 4);
    int op = head & 255;
    size_t words = draw_payload_words(head);
    if (op < DRAW_CLEAR || op >= DRAW_GPU || (size - at) / 4 < words + 1) {
      return 0;
    }
    if (op == DRAW_CLEAR) {
      int32_t w[3];
      memcpy(w, bytes + at + 4, sizeof w);
      if (!draw_dimensions(w[1], w[2]) ||
          (!first && (w[1] != width || w[2] != height))) {
        return 0;
      }
      width = w[1];
      height = w[2];
    } else if (op == DRAW_STATE) {
      memcpy(&texture, bytes + at + 4, sizeof texture);
    } else if (head == (DRAW_SHAPE | (4 << 8)) && height >= DRAW_BINS) {
      draw_charge(load, bytes + at + 4, height, texture);
    }
    first = 0;
    at += 4 + words * 4;
  }
  return width > 0 && draw_canvas(s, width, height, NULL, 0);
}

/* Run a list of commands. A malformed list stops at the first bad command. */
static int draw_run(DrawSurface *s, const char *bytes, size_t size) {
  s->frame_size = 0;
  size_t at = 0;
  while (size - at >= 4) {
    uint32_t head;
    memcpy(&head, bytes + at, 4);
    at += 4;
    int count = head >> 8;
    if ((head & 255) == DRAW_CLEAR) {
      int32_t w[3];
      if (size - at < sizeof w) {
        return 0;
      }
      memcpy(w, bytes + at, sizeof w);
      at += sizeof w;
      if ((w[1] != s->width || w[2] != s->height) &&
          !draw_canvas(s, w[1], w[2], NULL, 0)) {
        return 0;
      }
      if (s->last_col) {
        for (int y = s->first_row; y < s->last_row; y++) {
          DrawColor *row = s->pixels + (size_t)s->width * y;
          for (int x = s->first_col; x < s->last_col; x++) {
            memcpy(row + x, w, 4);
          }
        }
        continue;
      }
      size_t end = (size_t)s->width * s->last_row;
      for (size_t i = (size_t)s->width * s->first_row; i < end; i++) {
        memcpy(s->pixels + i, w, 4);
      }
    } else if ((head & 255) == DRAW_STATE) {
      if (size - at < DRAW_STATE_WORDS * 4 || !draw_state(s, bytes + at)) {
        return 0;
      }
      at += DRAW_STATE_WORDS * 4;
    } else if ((head & 255) == DRAW_SHAPE && count >= 2 && count <= 4) {
      DrawVertex v[4];
      size_t length = (size_t)count * DRAW_VERTEX_WORDS * 4;
      if (size - at < length || !s->pixels) {
        return 0;
      }
      memcpy(v, bytes + at, length);
      at += length;
      if (count == 2) {
        draw_line(s, &v[0], &v[1]);
        continue;
      }
      /* Reject only when every vertex is strictly outside this band. */
      if (count == 4 && ((v[0].y < s->first_row && v[1].y < s->first_row &&
                          v[2].y < s->first_row && v[3].y < s->first_row) ||
                         (v[0].y >= s->last_row && v[1].y >= s->last_row &&
                          v[2].y >= s->last_row && v[3].y >= s->last_row))) {
        continue;
      }
      DrawPlane uv;
      const DrawPlane *plane =
          count == 4 && s->state.texture && draw_plane(s, v, &uv) ? &uv : NULL;
      if (count == 4 && !plane && draw_strip(s, v)) {
        continue;
      }
      if (count == 4 && draw_quad(s, v, plane)) {
        continue;
      }
      draw_triangle(s, v[0], v[1], v[2], plane);
      if (count == 4) {
        draw_triangle(s, v[0], v[2], v[3], plane);
      }
    } else if ((head & 255) >= DRAW_GPU && s->gpu) {
      /* Commands start at multiples of four bytes, but the string may not. */
      size_t length = (size_t)count * 4;
      int32_t *words = size - at < length ? NULL : malloc(length + 4);
      if (!words) {
        return 0;
      }
      memcpy(words, bytes + at, length);
      at += length;
      int ok = s->gpu(s->gpu_state, s, head & 255, words, count);
      free(words);
      if (!ok) {
        return 0;
      }
    } else {
      return 0;
    }
  }
  return at == size;
}

#endif
