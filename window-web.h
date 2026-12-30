#include "platform/web/service.h"
#include "draw.h"
#include <limits.h>
#include <emscripten.h>

typedef struct {
  DrawSurface surface;
  int gpu;
} BrowserWindow;

/* Keep binary packets out of the string bridge. The browser service owns
 * one canvas per document. Give it only the submitted bytes, never the heap. */
EM_JS(int, browser_gpu,
      (const char *op, int x, int y, const char *bytes, size_t length), {
        const canvas = document.querySelector('canvas[data-zx-gpu]');
        if (!canvas || !canvas.zxSubmit) {
          return 0;
        }
        return canvas.zxSubmit(UTF8ToString(op), x, y,
                               HEAPU8.slice(bytes, bytes + length))
                   ? 1
                   : 0;
      });

static ZxValue browser_window(ZxRuntime *r, ZxValue value) {
  return zx_web_forward_value_service(zx_utf8(r, "host"), value);
}

static ZxValue browser_present(ZxRuntime *r, DrawSurface *s) {
  if (!s->pixels) {
    return zx_boolean(0);
  }
  ZxValue fields[] = {
      zx_utf8(r, "presentRGBA"), zx_number(s->width), zx_number(s->height),
      zx_string(r, (const uint16_t *)s->pixels, (size_t)s->width * s->height * 2)};
  return browser_window(r, zx_array(r, fields, 4));
}

static ZxValue browser_draw(ZxRuntime *r, void *state, ZxValue value) {
  BrowserWindow *window = state;
  DrawSurface *s = &window->surface;
  if (value.type != ZX_ARRAY || value.heap->length != 4) {
    return browser_window(r, value);
  }
  const ZxValue *a = value.heap->items;
  if (a[0].type != ZX_STRING || a[0].heap->length > 32) {
    return browser_window(r, value);
  }
  char *op = zx_to_utf8(r, a[0]);
  if (!strcmp(op, "openGPU2D")) {
    free(op);
    ZxValue opened = browser_window(r, value);
    if (opened.type == ZX_BOOLEAN && opened.number) {
      window->gpu = 1;
    }
    return opened;
  }
  if (!strcmp(op, "close")) {
    draw_free(s);
    window->gpu = 0;
  }
  if (strncmp(op, "draw", 4) && !(window->gpu && !strncmp(op, "gpu", 3))) {
    free(op);
    return browser_window(r, value);
  }
  for (int i = 1; i <= 2; ++i) {
    if (a[i].type != ZX_NUMBER || !(a[i].number >= INT_MIN && a[i].number <= INT_MAX) ||
        trunc(a[i].number) != a[i].number) {
      free(op);
      return zx_void();
    }
  }
  int x = (int)a[1].number, y = (int)a[2].number;
  ZxValue data = a[3];
  const char *bytes = NULL;
  size_t size = 0;
  if (data.type == ZX_STRING) {
    data = zx_text(r, data);
    bytes = (const char *)data.heap->text;
    size = data.heap->length * 2;
  }
  int ok = 0, show = 0;
  if (window->gpu) {
    ok = browser_gpu(op, x, y, bytes, size);
  } else if (!strcmp(op, "drawTexture")) {
    ok = (bytes || !y) && draw_texture(s, x, y, bytes, size);
  } else if (!strcmp(op, "drawTextureRegion")) {
    ok = bytes && draw_texture_region(s, x, y, bytes, size);
  } else if (!strcmp(op, "drawRun")) {
    ok = bytes && draw_run(s, bytes, size);
    show = x;
  } else if (!strcmp(op, "drawCanvas")) {
    ok = bytes && draw_canvas(s, x, y, bytes, size);
    show = 1;
  } else if (!strcmp(op, "drawPixels") && s->pixels) {
    free(op);
    return zx_byte_string(r, (const char *)s->pixels, (size_t)s->width * s->height * 4);
  }
  free(op);
  return ok && show ? browser_present(r, s) : zx_boolean(ok);
}

static void browser_draw_dispose(void *state) {
  draw_free(&((BrowserWindow *)state)->surface);
  free(state);
}
