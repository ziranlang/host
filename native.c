#ifdef __EMSCRIPTEN__
#include "window-web.h"
#endif
#include "zx/runtime.h"
#include "services.h"
#include "zx/distribution.h"

#ifndef __EMSCRIPTEN__
static ZxValue distribution_state(ZxRuntime *r, void *state, ZxValue request) {
  (void)state;
  return zx_distribution_state(r, request);
}
#endif

static ZxValue bind_service(ZxRuntime *runtime, ZxValue self, const ZxValue *args,
                            size_t count) {
  (void)self;
  if (count != 1 || args[0].type != ZX_STRING) {
    zx_error("host.service requires a name");
  }
  return zx_service(runtime, args[0]);
}

static ZxValue bind_value_service(ZxRuntime *runtime, ZxValue self, const ZxValue *args,
                                  size_t count) {
  (void)self;
  if (count != 1 || args[0].type != ZX_STRING) {
    zx_error("host.valueService requires a name");
  }
  return zx_value_service(runtime, args[0]);
}

void zx_clib_register(ZxRuntime *);

void zx_host_register(ZxRuntime *runtime, void *host) {
  (void)host;
  zx_clib_register(runtime);
#ifdef __EMSCRIPTEN__
  BrowserWindow *surface = calloc(1, sizeof(*surface));
  if (!surface) {
    zx_error("cannot allocate window surface");
  }
  zx_web_register_value_service("host", browser_draw, surface, browser_draw_dispose);
#endif
#ifndef __EMSCRIPTEN__
  zx_register_service(runtime, "distribution", distribution_state, NULL, NULL);
#endif
  zx_register_native(runtime, "host.service", bind_service);
  zx_register_native(runtime, "host.valueService", bind_value_service);
}
