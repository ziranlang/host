/* Optional software framebuffer presentation and input for ZX applications.
 * The provider owns the native window. The caller owns the RGBA pixels. */
#include "bands.h"
#include "draw.h"
#include "gpu.h"
#include "gpu2d.h"
#include "present.h"
#include "services.h"
#include "zx/numeric_views.h"
#include <SDL.h>
#define ZX_PAD_HEADER_ONLY
#include "controller.h"
#undef ZX_PAD_HEADER_ONLY
#include <SDL_syswm.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
  SDL_Window *window;
  int joysticks;
  ZxController pads[4];
  SDL_Cursor *cursor;
  int video, prior_cursor, cursor_index;
  int normal_x, normal_y, left, top;
  DrawSurface draw;
  DrawBands bands;
  Gpu gpu;
  Gl2d gl;
} WindowHost;

static void close_display(WindowHost *h) {
  gl2d_close(&h->gl);
  gpu_free(&h->gpu);
  draw_bands_free(&h->bands);
  draw_free(&h->draw);
  if (h->window) {
    SDL_SetRelativeMouseMode(SDL_FALSE);
    SDL_ShowCursor(h->prior_cursor);
    SDL_SetCursor(SDL_GetDefaultCursor());
    SDL_FreeCursor(h->cursor);
    SDL_DestroyWindow(h->window);
  }
  if (h->joysticks) {
    for (int i = 0; i < 4; i++) {
      zx_controller_close(&h->pads[i]);
    }
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
  }
  if (h->video) {
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
  }
  *h = (WindowHost){0};
}

static void dispose(void *data) {
  close_display(data);
  free(data);
}

static ZxValue pair(ZxRuntime *r, double x, double y) {
  ZxValue values[] = {zx_number(x), zx_number(y)};
  return zx_array(r, values, 2);
}

static int present(SDL_Window *window, int width, int height, ZxValue pixels,
                   int icon) {
  if (width < 1 || height < 1 || width > 16384 || height > 16384 ||
      pixels.type != ZX_ARRAY || pixels.heap->length != (size_t)width * height) {
    return 0;
  }
  SDL_Surface *image =
      SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_RGBA8888);
  if (!image) {
    return 0;
  }
  int ok = 1;
  for (int i = 0; i < width * height; i++) {
    ZxValue sample = pixels.heap->items[i];
    if (sample.type != ZX_NUMBER ||
        !(sample.number >= 0 && sample.number <= UINT32_MAX)) {
      ok = 0;
      break;
    }
    ((Uint32 *)image->pixels)[i] = (Uint32)sample.number;
  }
  if (ok && icon) {
    SDL_SetWindowIcon(window, image);
  } else if (ok) {
    SDL_Surface *dest = SDL_GetWindowSurface(window);
    SDL_SetSurfaceBlendMode(image, SDL_BLENDMODE_NONE);
    ok = dest && !SDL_BlitScaled(image, NULL, dest, NULL) &&
         !SDL_UpdateWindowSurface(window);
  }
  SDL_FreeSurface(image);
  return ok;
}

/* The bytes of a request. Programs send them as text units with two bytes each,
 * because every engine can make those. Programs built earlier send byte strings. */
static const char *request_bytes(ZxRuntime *r, ZxValue data, size_t *size) {
  *size = 0;
  if (data.type != ZX_STRING) {
    return NULL;
  }
  const char *bytes = zx_byte_view(r, data);
  if (bytes) {
    *size = data.heap->length;
    return bytes;
  }
  data = zx_text(r, data);
  *size = data.heap->length * sizeof(uint16_t);
  return (const char *)data.heap->text;
}

/* Programs and meshes for 3D passes. Every call answers void without a GPU. */
static ZxValue gpu_request(ZxRuntime *r, WindowHost *h, const char *op, int x,
                           ZxValue data) {
  Gpu *gpu = h->gl.mesh.shared ? &h->gl.mesh : &h->gpu;
  if (!gpu->shared) {
    SDL_SysWMinfo wm;
    SDL_VERSION(&wm.version);
    if (!SDL_GetWindowWMInfo(h->window, &wm) || wm.subsystem != SDL_SYSWM_X11 ||
        !gpu_start(&h->gpu, (EGLNativeDisplayType)wm.info.x11.display)) {
      return zx_void();
    }
    h->draw.gpu = gpu_command;
    h->draw.gpu_state = &h->gpu;
  }
  size_t size;
  const char *bytes = request_bytes(r, data, &size);
  if (!strcmp(op, "gpuProgram")) {
    if (!bytes) {
      gpu_program_drop(gpu, x);
      return zx_boolean(1);
    }
    char log[1024] = "invalid program";
    return gpu_program(gpu, x, bytes, size, log, sizeof log) ? zx_boolean(1)
                                                             : zx_utf8(r, log);
  }
  if (!strcmp(op, "gpuMesh")) {
    if (!bytes) {
      gpu_mesh_drop(gpu, x);
      return zx_boolean(1);
    }
    return zx_boolean(gpu_mesh(gpu, x, bytes, size));
  }
  GpuItem *program = gpu_find(gpu->programs, x);
  if (!strcmp(op, "gpuName") && program && bytes) {
    return zx_boolean(glGetUniformLocation(program->name, bytes) >= 0);
  }
  return zx_void();
}

/* Commands of the native drawing path. */
static ZxValue draw_request(ZxRuntime *r, WindowHost *h, const char *op, int x, int y,
                            ZxValue data) {
  DrawSurface *draw = &h->draw;
  if (h->gl.mesh.shared) {
    Gl2d *g = &h->gl;
    if (!strcmp(op, "drawPixels")) {
      if (!draw->width) {
        return zx_void();
      }
      size_t length = (size_t)draw->width * draw->height * 4;
      char *pixels = malloc(length);
      if (!pixels) {
        return zx_void();
      }
      glReadPixels(0, 0, draw->width, draw->height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
      ZxValue result =
          glGetError() == GL_NO_ERROR ? zx_byte_string(r, pixels, length) : zx_void();
      free(pixels);
      return result;
    }
    size_t size;
    const char *bytes = request_bytes(r, data, &size);
    if (!strcmp(op, "drawTexture")) {
      return zx_boolean(gl2d_texture(g, draw, x, y, bytes, size));
    }
    if (!strcmp(op, "drawTextureRegion")) {
      return zx_boolean(gl2d_region(draw, x, y, bytes, size));
    }
    if (!strcmp(op, "drawRun")) {
      int ok = (bytes || !size) && data.type == ZX_STRING &&
               gl2d_commands(g, draw, bytes, size) &&
               (!x || gl2d_show(g, draw, h->window));
      if (!ok) {
        fprintf(stderr, "[gpu2d] rejected draw submission (%zu bytes)\n", size);
      }
      return zx_boolean(ok);
    }
    return zx_void();
  }
  if (!strcmp(op, "drawPixels")) {
    return draw->pixels ? zx_byte_string(r, (const char *)draw->pixels,
                                         (size_t)draw->width * draw->height * 4)
                        : zx_void();
  }
  size_t size;
  const char *bytes = request_bytes(r, data, &size);
  if (!strcmp(op, "drawTexture")) {
    if (h->gpu.context) {
      gpu_texture_drop(&h->gpu, x);
    }
    return zx_boolean((bytes || !y) && draw_texture(draw, x, y, bytes, size));
  }
  if (!strcmp(op, "drawTextureRegion")) {
    int updated = draw_texture_region(draw, x, y, bytes, size);
    if (updated && h->gpu.context) {
      gpu_texture_drop(&h->gpu, x);
    }
    return zx_boolean(updated);
  }
  if (!strcmp(op, "drawCanvas")) {
    h->bands.presented = NULL;
    h->gl.shown = 0;
    return zx_boolean(bytes && draw_canvas(draw, x, y, bytes, size) &&
                      show_canvas(h->window, draw));
  }
  if (!strcmp(op, "drawRun")) {
    return zx_boolean(bytes &&
                      draw_window(&h->bands, draw, bytes, size, x ? h->window : NULL));
  }
  return zx_void();
}

/* _NET_WM_ICON is a list of (width, height, ARGB pixels). Xlib represents
 * each 32-bit property item as an unsigned long, including on LP64. */
static ZxValue window_icons(ZxRuntime *r, SDL_Window *window, int index,
                            ZxValue images) {
  SDL_SysWMinfo wm;
  SDL_VERSION(&wm.version);
  if (!SDL_GetWindowWMInfo(window, &wm) || wm.subsystem != SDL_SYSWM_X11) {
    return zx_void();
  }
  Display *display = wm.info.x11.display;
  Window id = wm.info.x11.window;
  Atom icon = XInternAtom(display, "_NET_WM_ICON", False);
  if (index >= 0) {
    Atom type;
    int format;
    unsigned long n, after;
    unsigned char *raw = NULL;
    ZxValue result = zx_void();
    if (XGetWindowProperty(display, id, icon, 0, 4194304, False, XA_CARDINAL, &type,
                           &format, &n, &after, &raw) == Success &&
        type == XA_CARDINAL && format == 32) {
      const unsigned long *items = (const unsigned long *)raw;
      for (unsigned long i = 0; i + 2 <= n;) {
        uint32_t w = items[i], h = items[i + 1];
        if (!w || !h || w > (n - i - 2) / h) {
          break;
        }
        if (index-- == 0) {
          result = pair(r, w, h);
          break;
        }
        i += 2 + w * h;
      }
    }
    if (raw) {
      XFree(raw);
    }
    return result;
  }
  if (images.type != ZX_ARRAY || !images.heap->length ||
      images.heap->length > 4194304) {
    return zx_boolean(0);
  }
  size_t n = images.heap->length;
  const ZxValue *items = images.heap->items;
  unsigned long *words = malloc(n * sizeof(*words));
  if (!words) {
    return zx_boolean(0);
  }
  size_t i = 0;
  while (i < n) {
    if (n - i < 2 || items[i].type != ZX_NUMBER || items[i + 1].type != ZX_NUMBER) {
      goto invalid;
    }
    double w = items[i].number, h = items[i + 1].number;
    if (!(w >= 1 && w <= 16384 && h >= 1 && h <= 16384 && trunc(w) == w &&
          trunc(h) == h && w * h <= n - i - 2)) {
      goto invalid;
    }
    words[i++] = (unsigned long)w;
    words[i++] = (unsigned long)h;
    size_t end = i + (size_t)(w * h);
    for (; i < end; i++) {
      if (items[i].type != ZX_NUMBER ||
          !(items[i].number >= 0 && items[i].number <= UINT32_MAX)) {
        goto invalid;
      }
      uint32_t rgba = (uint32_t)items[i].number;
      words[i] = (rgba >> 8) | (rgba << 24);
    }
  }
  /* A large icon list can exceed one X11 request. Replace, then append. */
  size_t chunk = XMaxRequestSize(display) - 16;
  for (i = 0; i < n; i += chunk) {
    XChangeProperty(display, id, icon, XA_CARDINAL, 32,
                    i ? PropModeAppend : PropModeReplace, (unsigned char *)(words + i),
                    (int)(n - i < chunk ? n - i : chunk));
  }
  XFlush(display);
  free(words);
  return zx_boolean(1);
invalid:
  free(words);
  return zx_boolean(0);
}

/* Request only the encoded bytes. An isolated requestor prevents a clipboard
 * transfer from consuming window input or accepting an old reply on timeout. */
static ZxValue clipboard_png(ZxRuntime *r, SDL_Window *window) {
  SDL_SysWMinfo info;
  SDL_VERSION(&info.version);
  if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_X11) {
    return zx_void();
  }
  Display *d = XOpenDisplay(DisplayString(info.info.x11.display));
  if (!d) {
    return zx_void();
  }
  Atom selection = XInternAtom(d, "CLIPBOARD", False);
  if (XGetSelectionOwner(d, selection) == None) {
    XCloseDisplay(d);
    return zx_void();
  }
  Window requestor = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
  Atom target = XInternAtom(d, "image/png", False);
  Atom property = XInternAtom(d, "ZX_CLIPBOARD_DATA", False);
  Atom incr = XInternAtom(d, "INCR", False);
  XSelectInput(d, requestor, PropertyChangeMask);
  XConvertSelection(d, selection, target, property, requestor, CurrentTime);
  XFlush(d);

  enum { limit = 16 * 1024 * 1024 };

  size_t size = 0, capacity = 0;
  unsigned char *bytes = NULL;
  ZxValue result = zx_void();
  int incremental = 0;
  Uint32 started = SDL_GetTicks();
  while (SDL_GetTicks() - started < 1000) {
    if (!XPending(d)) {
      SDL_Delay(1);
      continue;
    }
    XEvent event;
    XNextEvent(d, &event);
    if (!incremental) {
      if (event.type != SelectionNotify || event.xselection.requestor != requestor ||
          event.xselection.selection != selection ||
          event.xselection.target != target) {
        continue;
      }
      if (event.xselection.property != property) {
        break;
      }
    } else if (event.type != PropertyNotify || event.xproperty.window != requestor ||
               event.xproperty.atom != property ||
               event.xproperty.state != PropertyNewValue) {
      continue;
    }
    Atom type = None;
    int format = 0;
    unsigned long length = 0, after = 0;
    unsigned char *part = NULL;
    int status =
        XGetWindowProperty(d, requestor, property, 0, limit / 4, True, AnyPropertyType,
                           &type, &format, &length, &after, &part);
    if (status != Success || after || !part) {
      XFree(part);
      break;
    }
    if (!incremental && type == incr && format == 32 && length == 1) {
      unsigned long minimum = *(unsigned long *)part;
      XFree(part);
      if (minimum > limit) {
        break;
      }
      incremental = 1;
      continue;
    }
    if (type != target || format != 8 || length > limit - size) {
      XFree(part);
      break;
    }
    if (size + length > capacity) {
      capacity = capacity ? 2 * capacity : 4096;
      if (capacity < size + length) {
        capacity = size + length;
      }
      if (capacity > limit) {
        capacity = limit;
      }
      unsigned char *next = realloc(bytes, capacity);
      if (!next) {
        XFree(part);
        break;
      }
      bytes = next;
    }
    if (length) {
      memcpy(bytes + size, part, length);
      size += length;
    }
    XFree(part);
    if (!incremental || !length) {
      if (size) {
        result = zx_numeric_array(r, ZX_TA_U8, bytes, size);
      }
      break;
    }
  }
  free(bytes);
  XDestroyWindow(d, requestor);
  XCloseDisplay(d);
  return result;
}

// Monitor rectangles may carry synthetic dimensions computed by the X server.
// Only the connected output supplies physical millimetres. Match it to SDL's
// active client rectangle before reporting either size or mode timing.
static void output_metadata(Display *display, const SDL_Rect *rect, const char *name,
                            int *mmw, int *mmh, int *rate) {
  int major, minor;
  if (!XRRQueryVersion(display, &major, &minor) || major < 1 ||
      (major == 1 && minor < 3)) {
    return;
  }
  XRRScreenResources *screen =
      XRRGetScreenResourcesCurrent(display, DefaultRootWindow(display));
  if (!screen) {
    return;
  }
  for (int i = 0; i < screen->noutput; i++) {
    XRROutputInfo *out = XRRGetOutputInfo(display, screen, screen->outputs[i]);
    if (!out) {
      continue;
    }
    XRRCrtcInfo *crtc = NULL;
    if (out->connection == RR_Connected && out->crtc) {
      crtc = XRRGetCrtcInfo(display, screen, out->crtc);
    }
    // A mirrored desktop can have multiple outputs at the same coordinates.
    // Require an unambiguous connector name for cloned scanouts.
    int match = crtc &&
                (crtc->noutput == 1 || (name && (size_t)out->nameLen == strlen(name) &&
                                        !memcmp(name, out->name, out->nameLen))) &&
                crtc->x == rect->x && crtc->y == rect->y &&
                crtc->width == (unsigned)rect->w && crtc->height == (unsigned)rect->h;
    if (match) {
      int rotated = crtc->rotation & (RR_Rotate_90 | RR_Rotate_270);
      if (out->mm_width <= INT_MAX && out->mm_height <= INT_MAX) {
        *mmw = rotated ? out->mm_height : out->mm_width;
        *mmh = rotated ? out->mm_width : out->mm_height;
      }
      for (int j = 0; j < screen->nmode; ++j) {
        XRRModeInfo *mode = &screen->modes[j];
        if (mode->id != crtc->mode || !mode->hTotal || !mode->vTotal) {
          continue;
        }
        double hz = (double)mode->dotClock / mode->hTotal / mode->vTotal;
        if (mode->modeFlags & RR_Interlace) {
          hz *= 2;
        }
        if (mode->modeFlags & RR_DoubleScan) {
          hz /= 2;
        }
        if (hz > 0 && hz < INT_MAX) {
          *rate = (int)round(hz);
        }
        break;
      }
    }
    if (crtc) {
      XRRFreeCrtcInfo(crtc);
    }
    XRRFreeOutputInfo(out);
    if (match) {
      break;
    }
  }
  XRRFreeScreenResources(screen);
}

static ZxValue monitor(ZxRuntime *r, SDL_Window *window, int index) {
  SDL_Rect rect;
  SDL_DisplayMode mode;
  if (index < 0 || index >= SDL_GetNumVideoDisplays() ||
      SDL_GetDisplayBounds(index, &rect) || SDL_GetCurrentDisplayMode(index, &mode)) {
    return zx_void();
  }
  const char *name = SDL_GetDisplayName(index);
  int mmw = 0, mmh = 0, rate = mode.refresh_rate;
  SDL_SysWMinfo info;
  SDL_VERSION(&info.version);
  if (SDL_GetWindowWMInfo(window, &info) && info.subsystem == SDL_SYSWM_X11) {
    rate = 0;
    output_metadata(info.info.x11.display, &rect, name, &mmw, &mmh, &rate);
  }
  ZxValue fields[] = {zx_number(rect.x), zx_number(rect.y),
                      zx_number(rect.w), zx_number(rect.h),
                      zx_number(mmw),    zx_number(mmh),
                      zx_number(rate),   zx_utf8(r, name ? name : "")};
  return zx_array(r, fields, 8);
}

static ZxValue next_event(ZxRuntime *r, WindowHost *h, int wait) {
  SDL_Window *window = h->window;
  SDL_Event e;
  while (wait ? SDL_WaitEvent(&e) : SDL_PollEvent(&e)) {
    if (e.type == SDL_QUIT) {
      return pair(r, 1, 0);
    }
    if (e.type == SDL_DROPFILE || e.type == SDL_DROPTEXT) {
      if (e.type == SDL_DROPFILE && e.drop.windowID == SDL_GetWindowID(window) &&
          e.drop.file) {
        ZxValue path = zx_utf8(r, e.drop.file);
        SDL_free(e.drop.file);
        ZxValue fields[] = {zx_number(10), zx_number(1), path};
        return zx_array(r, fields, 3);
      }
      SDL_free(e.drop.file);
      continue;
    }
    if (e.type == SDL_DROPBEGIN || e.type == SDL_DROPCOMPLETE) {
      if (e.drop.windowID == SDL_GetWindowID(window)) {
        ZxValue fields[] = {zx_number(10), zx_number(e.type == SDL_DROPBEGIN ? 0 : 2),
                            zx_number(0)};
        return zx_array(r, fields, 3);
      }
      continue;
    }
    if (e.window.windowID != SDL_GetWindowID(window)) {
      continue;
    }
    int type = 0, x = 0, y = 0;
    switch (e.type) {
    case SDL_WINDOWEVENT:
      /* Even an exposure with no input requires a full repaint. */
      h->bands.presented = NULL;
      h->gl.shown = 0;
      switch (e.window.event) {
      case SDL_WINDOWEVENT_MINIMIZED:
      case SDL_WINDOWEVENT_MAXIMIZED:
      case SDL_WINDOWEVENT_RESTORED:
        type = 11;
        x = e.window.event == SDL_WINDOWEVENT_MINIMIZED;
        y = e.window.event == SDL_WINDOWEVENT_MAXIMIZED;
        break;
      case SDL_WINDOWEVENT_CLOSE:
        type = 1;
        break;
      case SDL_WINDOWEVENT_SIZE_CHANGED:
        type = 2;
        x = e.window.data1;
        y = e.window.data2;
        break;
      case SDL_WINDOWEVENT_ENTER:
      case SDL_WINDOWEVENT_LEAVE:
        type = 3;
        x = e.window.event == SDL_WINDOWEVENT_ENTER;
        break;
      case SDL_WINDOWEVENT_FOCUS_GAINED:
      case SDL_WINDOWEVENT_FOCUS_LOST:
        type = 4;
        x = e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED;
        break;
      default:
        break;
      }
      break;
    case SDL_MOUSEMOTION:
      type = 5;
      x = e.motion.x;
      y = e.motion.y;
      break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
      type = 6;
      x = e.button.button - 1;
      y = e.type == SDL_MOUSEBUTTONDOWN;
      break;
    case SDL_KEYDOWN:
    case SDL_KEYUP:
      type = 7;
      x = e.key.keysym.scancode;
      y = e.type == SDL_KEYUP ? 0 : e.key.repeat ? 2 : 1;
      break;
    case SDL_MOUSEWHEEL:
      type = 8;
      x = e.wheel.x;
      y = e.wheel.y;
      break;
    default:
      break;
    }
    if (type) {
      ZxValue fields[] = {zx_number(type), zx_number(x), zx_number(y)};
      return zx_array(r, fields, 3);
    }
  }
  return zx_void();
}

/* The caller owns mappings. Only discovery and raw device I/O live here. */
static ZxValue gamepads(ZxRuntime *r, WindowHost *h) {
  if (!h->joysticks) {
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
      return zx_void();
    }
    h->joysticks = 1;
  }
  SDL_JoystickUpdate();
  int count = zx_controller_limit(SDL_NumJoysticks(), 4);
  ZxValue result[4] = {0};
  for (int i = 0; i < 4; i++) {
    ZxController *pad = &h->pads[i];
    if (pad->connected && (i >= count || pad->instance != zx_controller_instance(i) ||
                           !zx_controller_update(pad))) {
      zx_controller_close(pad);
      *pad = (ZxController){0};
    }
    if (i >= count) {
      continue;
    }
    if (!pad->connected && !zx_controller_open(pad, i)) {
      zx_controller_close(pad);
      *pad = (ZxController){0};
      result[i] = zx_void();
      continue;
    }
    ZxValue data[256];
    ZxValue fields[6] = {zx_utf8(r, pad->name), zx_utf8(r, pad->guid)};
    for (unsigned j = 0; j < pad->axes; j++) {
      data[j] = zx_number(pad->state.axes[j]);
    }
    fields[2] = zx_array(r, data, pad->axes);
    for (unsigned j = 0; j < pad->buttons; j++) {
      data[j] = zx_number(pad->state.buttons[j]);
    }
    fields[3] = zx_array(r, data, pad->buttons);
    for (unsigned j = 0; j < pad->hats; j++) {
      data[j] = zx_number(pad->state.hats[j]);
    }
    fields[4] = zx_array(r, data, pad->hats);
    int n = 0;
    if (pad->standard.guid[0]) {
      for (int j = 0; j < ZX_PAD_CONTROLS; j++) {
        ZxPadInput input = pad->standard.inputs[j];
        data[n++] = zx_number(input.type);
        data[n++] = zx_number(input.index);
        data[n++] = zx_number(input.hat);
      }
    }
    fields[5] = zx_array(r, data, n);
    result[i] = zx_array(r, fields, 6);
  }
  return zx_array(r, result, count);
}

static ZxValue dispatch(ZxRuntime *r, WindowHost *h, const char *op, int x, int y,
                        ZxValue data) {
  SDL_Window *window = h->window;
  int accelerated = !strcmp(op, "openGPU2D");
  if (!strcmp(op, "open") || accelerated) {
    if (window || x < 1 || y < 1 || x > 16384 || y > 16384 || data.type != ZX_STRING ||
        SDL_InitSubSystem(SDL_INIT_VIDEO)) {
      return zx_boolean(0);
    }
    h->video = 1;
    h->prior_cursor = SDL_ShowCursor(SDL_QUERY);
    if (accelerated) {
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
      SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
      SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
      SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
      SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
      SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
      char *title = zx_to_utf8(r, data);
      h->window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED,
                                   SDL_WINDOWPOS_CENTERED, x, y, gl2d_flags());
      free(title);
      int ok = h->window && gl2d_open(&h->gl, h->window);
      SDL_GL_ResetAttributes();
      if (!ok) {
        fprintf(stderr, "[gpu2d] unable to open GLES 3 window: %s\n", SDL_GetError());
        close_display(h);
      }
      return zx_boolean(h->window != NULL);
    }
    /* The canvas is already in memory. A GL copy costs more and can wait for
     * the compositor while another window has the focus. */
    SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
    char *title = zx_to_utf8(r, data);
    h->window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                 x, y, SDL_WINDOW_SHOWN);
    free(title);
    // SDL may recreate the X11 window the first time it allocates the
    // framebuffer. Finish that transition before clients can borrow its ID.
    if (!h->window || !SDL_GetWindowSurface(h->window)) {
      close_display(h);
    }
    return zx_boolean(h->window != NULL);
  }
  if (!strcmp(op, "gamepadVibrate")) {
    if (!window || x < 0 || x >= 4 || data.type != ZX_ARRAY || data.heap->length != 3) {
      return zx_boolean(0);
    }
    ZxController *pad = &h->pads[x];
    if (!pad->connected || !pad->rumble || pad->instance != zx_controller_instance(x)) {
      return zx_boolean(0);
    }
    const ZxValue *args = data.heap->items;
    for (int i = 0; i < 3; i++) {
      if (args[i].type != ZX_NUMBER ||
          !(args[i].number >= 0 && args[i].number <= (i == 2 ? UINT32_MAX : 1))) {
        return zx_boolean(0);
      }
    }
    return zx_boolean(zx_controller_vibrate(pad, args[0].number, args[1].number,
                                            (unsigned)args[2].number));
  }
  if (!strcmp(op, "gamepadPlatform")) {
    return zx_utf8(r, SDL_GetPlatform());
  }
  if (!strcmp(op, "gamepads") && window) {
    return gamepads(r, h);
  }
  if (!strcmp(op, "openURL") && data.type == ZX_STRING) {
    char *url = zx_to_utf8(r, data);
    int web = url && (!SDL_strncasecmp(url, "https://", 8) ||
                      !SDL_strncasecmp(url, "http://", 7));
    int ok = web && !SDL_OpenURL(url);
    free(url);
    return zx_boolean(ok);
  }
  if (!window) {
    return zx_void();
  }
  if (!strcmp(op, "close")) {
    close_display(h);
  } else if (!strcmp(op, "sleep") && x >= 0 && x <= 1000 && y >= 0 && y < 1000) {
#ifdef _WIN32
    SDL_Delay(x);
#else
    /* Rounding down to milliseconds made the caller spin through the rest. */
    struct timespec rest = {x / 1000, (x % 1000 * 1000 + y) * 1000L};
    while (nanosleep(&rest, &rest) && errno == EINTR) {
    }
#endif
  } else if (!strcmp(op, "x11Window")) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (SDL_GetWindowWMInfo(window, &info) && info.subsystem == SDL_SYSWM_X11) {
      return zx_number(info.info.x11.window);
    }
    return zx_void();
  } else if (!strcmp(op, "clipboardPNG")) {
    return clipboard_png(r, window);
  } else if (!strcmp(op, "clipboardRead")) {
    SDL_ClearError();
    char *text = SDL_GetClipboardText();
    ZxValue value = text && !*SDL_GetError() ? zx_utf8(r, text) : zx_void();
    SDL_free(text);
    return value;
  } else if (!strcmp(op, "clipboardWrite") && data.type == ZX_STRING) {
    char *text = zx_to_utf8(r, data);
    int ok = text && !SDL_SetClipboardText(text);
    free(text);
    return zx_boolean(ok);
  } else if (!strcmp(op, "present") || !strcmp(op, "icon")) {
    h->bands.presented = NULL;
    h->gl.shown = 0;
    if (h->gl.mesh.shared && !strcmp(op, "present")) {
      return zx_boolean(0);
    }
    return zx_boolean(present(window, x, y, data, !strcmp(op, "icon")));
  } else if (!strncmp(op, "gpu", 3)) {
    return gpu_request(r, h, op, x, data);
  } else if (!strncmp(op, "draw", 4)) {
    return draw_request(r, h, op, x, y, data);
  } else if (!strcmp(op, "icons")) {
    return window_icons(r, window, -1, data);
  } else if (!strcmp(op, "iconSize") && x >= 0) {
    return window_icons(r, window, x, zx_void());
  } else if (!strcmp(op, "pixel")) {
    if (h->gl.mesh.shared) {
      if (x < 0 || y < 0 || x >= h->draw.width || y >= h->draw.height) {
        return zx_void();
      }
      DrawColor pixel;
      glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
      return glGetError() == GL_NO_ERROR
                 ? zx_number(pixel.r * 65536 + pixel.g * 256 + pixel.b)
                 : zx_void();
    }
    SDL_Surface *screen = SDL_GetWindowSurface(window);
    if (!screen || x < 0 || y < 0 || x >= screen->w || y >= screen->h ||
        SDL_LockSurface(screen)) {
      return zx_void();
    }
    Uint32 pixel = 0;
    int bytes = screen->format->BytesPerPixel;
    memcpy(&pixel, (Uint8 *)screen->pixels + y * screen->pitch + x * bytes, bytes);
    Uint8 red, green, blue;
    SDL_GetRGB(pixel, screen->format, &red, &green, &blue);
    SDL_UnlockSurface(screen);
    return zx_number(red * 65536 + green * 256 + blue);
  } else if (!strcmp(op, "event")) {
    return next_event(r, h, x);
  } else if (!strcmp(op, "title") && data.type == ZX_STRING) {
    char *title = zx_to_utf8(r, data);
    SDL_SetWindowTitle(window, title);
    free(title);
  } else if (!strcmp(op, "getTitle")) {
    return zx_utf8(r, SDL_GetWindowTitle(window));
  } else if (!strcmp(op, "position")) {
    SDL_SetWindowPosition(window, x, y);
  } else if (!strcmp(op, "getPosition")) {
    SDL_GetWindowPosition(window, &x, &y);
    return pair(r, x, y);
  } else if (!strcmp(op, "size") && x > 0 && y > 0 && x <= 16384 && y <= 16384) {
    h->bands.presented = NULL;
    h->gl.shown = 0;
    SDL_SetWindowSize(window, x, y);
  } else if (!strcmp(op, "minSize") && x > 0 && y > 0) {
    SDL_SetWindowMinimumSize(window, x, y);
  } else if (!strcmp(op, "maxSize") && x > 0 && y > 0) {
    SDL_SetWindowMaximumSize(window, x, y);
  } else if (!strcmp(op, "getMinSize")) {
    SDL_GetWindowMinimumSize(window, &x, &y);
    return pair(r, x, y);
  } else if (!strcmp(op, "getMaxSize")) {
    SDL_GetWindowMaximumSize(window, &x, &y);
    return pair(r, x, y);
  } else if (!strcmp(op, "getOpacity")) {
    float opacity;
    return SDL_GetWindowOpacity(window, &opacity) ? zx_void()
                                                  : zx_number(round(opacity * 1000));
  } else if (!strcmp(op, "monitorCount")) {
    return zx_number(SDL_GetNumVideoDisplays());
  } else if (!strcmp(op, "monitorIndex")) {
    return zx_number(SDL_GetWindowDisplayIndex(window));
  } else if (!strcmp(op, "monitor")) {
    return monitor(r, window, x);
  } else if (!strcmp(op, "scale")) {
    int width, height;
    SDL_GetWindowSize(window, &width, &height);
    if (h->gl.mesh.shared && width && height) {
      if (h->gl.device) {
        return pair(r, 1, 1);
      }
      int w, hgt;
      SDL_GL_GetDrawableSize(window, &w, &hgt);
      return pair(r, (double)w / width, (double)hgt / height);
    }
    SDL_Surface *screen = SDL_GetWindowSurface(window);
    if (!screen || !width || !height) {
      return zx_void();
    }
    return pair(r, (double)screen->w / width, (double)screen->h / height);
  } else if (!strcmp(op, "focus")) {
    SDL_RaiseWindow(window);
    return zx_boolean(!SDL_SetWindowInputFocus(window));
  } else if (!strcmp(op, "mapped")) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (SDL_GetWindowWMInfo(window, &info) && info.subsystem == SDL_SYSWM_X11) {
      XWindowAttributes attrs;
      if (XGetWindowAttributes(info.info.x11.display, info.info.x11.window, &attrs)) {
        return zx_number(attrs.map_state == IsViewable);
      }
    }
    return zx_void();
  } else if (!strcmp(op, "maximize")) {
    h->bands.presented = NULL;
    h->gl.shown = 0;
    SDL_MaximizeWindow(window);
  } else if (!strcmp(op, "minimize")) {
    h->bands.presented = NULL;
    h->gl.shown = 0;
    SDL_MinimizeWindow(window);
  } else if (!strcmp(op, "restore")) {
    h->bands.presented = NULL;
    h->gl.shown = 0;
    SDL_RestoreWindow(window);
  } else if (!strcmp(op, "visible")) {
    h->bands.presented = NULL;
    h->gl.shown = 0;
    if (x) {
      SDL_ShowWindow(window);
    } else {
      SDL_HideWindow(window);
    }
  } else if (!strcmp(op, "resizable")) {
    SDL_SetWindowResizable(window, x ? SDL_TRUE : SDL_FALSE);
  } else if (!strcmp(op, "decorated")) {
    SDL_SetWindowBordered(window, x ? SDL_TRUE : SDL_FALSE);
  } else if (!strcmp(op, "topmost")) {
    SDL_SetWindowAlwaysOnTop(window, x ? SDL_TRUE : SDL_FALSE);
  } else if (!strcmp(op, "fullscreen")) {
    h->bands.presented = NULL;
    h->gl.shown = 0;
    int active = SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN;
    if (!active && x) {
      SDL_GetWindowPosition(window, &h->normal_x, &h->normal_y);
      SDL_GetWindowBordersSize(window, &h->top, &h->left, NULL, NULL);
    }
    Uint32 mode = x == 2 ? SDL_WINDOW_FULLSCREEN_DESKTOP
                  : x    ? SDL_WINDOW_FULLSCREEN
                         : 0;
    if (SDL_SetWindowFullscreen(window, mode)) {
      return zx_boolean(0);
    }
    if (active && !x) {
      /* A reparenting X11 manager can offset the client by the new frame. */
      int left = 0, top = 0;
      SDL_GetWindowBordersSize(window, &top, &left, NULL, NULL);
      SDL_SetWindowPosition(window, h->normal_x + left - h->left,
                            h->normal_y + top - h->top);
    }
  } else if (!strcmp(op, "opacity")) {
    return zx_boolean(!SDL_SetWindowOpacity(window, x / 1000.0f));
  } else if (!strcmp(op, "cursorVisible")) {
    return zx_boolean(SDL_ShowCursor(x ? SDL_ENABLE : SDL_DISABLE) >= 0);
  } else if (!strcmp(op, "cursorLocked")) {
    return zx_boolean(!SDL_SetRelativeMouseMode(x ? SDL_TRUE : SDL_FALSE));
  } else if (!strcmp(op, "warp")) {
    SDL_WarpMouseInWindow(window, x, y);
  } else if (!strcmp(op, "cursor") && x >= 0 && x < SDL_NUM_SYSTEM_CURSORS) {
    SDL_Cursor *cursor = SDL_CreateSystemCursor((SDL_SystemCursor)x);
    if (!cursor) {
      return zx_boolean(0);
    }
    SDL_SetCursor(cursor);
    SDL_FreeCursor(h->cursor);
    h->cursor = cursor;
    h->cursor_index = x;
  } else if (!strcmp(op, "getCursor")) {
    SDL_Cursor *active = SDL_GetCursor();
    if (active && active == h->cursor) {
      return zx_number(h->cursor_index);
    }
    return active && active == SDL_GetDefaultCursor()
               ? zx_number(SDL_SYSTEM_CURSOR_ARROW)
               : zx_void();
  } else if (!strcmp(op, "keyName") && x > 0 && x < SDL_NUM_SCANCODES) {
    SDL_Keycode key = SDL_GetKeyFromScancode((SDL_Scancode)x);
    if (key < 33 || key > 0x10ffff) {
      return zx_void();
    }
    uint16_t text[2] = {(uint16_t)key, 0};
    if (key <= 65535) {
      return zx_string(r, text, 1);
    }
    text[0] = 0xd800 + ((key - 65536) >> 10);
    text[1] = 0xdc00 + (key & 1023);
    return zx_string(r, text, 2);
  } else {
    return zx_void();
  }
  return zx_boolean(1);
}

static ZxValue request(ZxRuntime *r, void *state, ZxValue value) {
  if (value.type != ZX_ARRAY || value.heap->length != 4) {
    return zx_void();
  }
  const ZxValue *args = value.heap->items;
  if (args[0].type != ZX_STRING || args[0].heap->length > 32) {
    return zx_void();
  }
  for (int i = 1; i <= 2; i++) {
    if (args[i].type != ZX_NUMBER ||
        !(args[i].number >= INT_MIN && args[i].number <= INT_MAX) ||
        trunc(args[i].number) != args[i].number) {
      return zx_void();
    }
  }
  char *op = zx_to_utf8(r, args[0]);
  ZxValue result =
      dispatch(r, state, op, (int)args[1].number, (int)args[2].number, args[3]);
  free(op);
  return result;
}

void zx_window_prepare(ZxRuntime *r, void *platform) {
  (void)platform;
  WindowHost *state = calloc(1, sizeof(*state));
  if (state) {
    zx_register_value_service(r, "host", request, state, dispose);
  }
}
