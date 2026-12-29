#ifndef ZIRAN_HOST_X11_DEVICE_H
#define ZIRAN_HOST_X11_DEVICE_H

/* Window services and native modules can each be linked without zx-view, or
 * together with it. Keep the SDK provider private to this translation unit. */
#include <EGL/egl.h>
#include <X11/Xlib.h>
struct X11Gpu;
static inline struct X11Gpu *x11_gpu_open(const char *, Window, char *, unsigned);
static inline int x11_gpu_size(struct X11Gpu *, int, int, char *, unsigned);
static inline int x11_gpu_present(struct X11Gpu *, char *, unsigned);
static inline int x11_gpu_present_region(struct X11Gpu *, const int *, char *,
                                         unsigned);
static inline int x11_gpu_buffer_age(struct X11Gpu *);
static inline void x11_gpu_close(struct X11Gpu *);
static inline EGLContext x11_gpu_context(const struct X11Gpu *);
static inline EGLDisplay x11_gpu_display(const struct X11Gpu *);
#include "platform/x11/gpu.c"

static inline int x11_device_requested(void) {
  const char *mode = getenv("ZIRAN_X11_GPU");
  return mode && *mode;
}
#endif
