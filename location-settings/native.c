#include "../../host/android.h"

static ZxValue query(ZxRuntime *r, void *state, ZxValue request) {
  if (!state || request.type != ZX_STRING || request.heap->length > 16) {
    return zx_void();
  }
  return zx_java_call(r, state, request);
}

void zx_location_settings_prepare(ZxRuntime *r, void *platform) {
  zx_register_service(r, "location-settings", query,
                      zx_java_service(platform, "com/ziran/modules/LocationSettings"),
                      zx_java_dispose);
}
