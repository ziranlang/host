#include "../../host/android.h"

static ZxValue call(ZxRuntime *r, void *state, ZxValue request) {
  if (!state || request.type != ZX_STRING ||
      request.heap->length > 4096 * 4096 + 2049) {
    return zx_void();
  }
  return zx_java_call(r, state, request);
}

void zx_barcode_prepare(ZxRuntime *r, void *platform) {
  zx_register_service(r, "barcode", call,
                      zx_java_service(platform, "com/ziran/modules/Barcode"),
                      zx_java_dispose);
}
