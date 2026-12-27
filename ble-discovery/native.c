#include "../../host/android.h"

static ZxValue call(ZxRuntime *r, void *state, ZxValue request) {
  if (!state || request.type != ZX_STRING || request.heap->length > 2048) {
    return zx_void();
  }
  return zx_java_call(r, state, request);
}

void zx_ble_discovery_prepare(ZxRuntime *r, void *platform) {
  zx_register_service(r, "ble-discovery", call,
                      zx_java_service(platform, "com/ziran/modules/BleDiscovery"),
                      zx_java_dispose);
}
