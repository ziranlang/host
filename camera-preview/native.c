#include "../android.h"

static ZxValue call(ZxRuntime *r, void *state, ZxValue request) {
  if (!state || request.type != ZX_STRING || request.heap->length > 512) {
    return zx_void();
  }
  return zx_java_call(r, state, request);
}

void zx_camera_preview_prepare(ZxRuntime *r, void *platform) {
  zx_register_service(r, "camera-preview", call,
                      zx_java_window_service(platform, "com/ziran/app/CameraBridge"),
                      zx_java_dispose);
}
