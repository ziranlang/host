#include "../../host/android.h"

static ZxValue call(ZxRuntime *r, void *state, ZxValue request) {
  if (!state || request.type != ZX_STRING || request.heap->length > 262656) {
    return zx_void();
  }
  return zx_java_call(r, state, request);
}

void zx_pcm_prepare(ZxRuntime *r, void *platform) {
  zx_register_service(r, "pcm", call,
                      zx_java_service(platform, "com/ziran/modules/Pcm"),
                      zx_java_dispose);
}
