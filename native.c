#include "zx/runtime.h"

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

void zx_host_register(ZxRuntime *runtime, void *host) {
  (void)host;
  zx_register_native(runtime, "host.service", bind_service);
  zx_register_native(runtime, "host.valueService", bind_value_service);
}
