#include "../../host/android.h"

static ZxValue call(ZxRuntime *r, void *state, ZxValue request) {
  return zx_java_call(r, state, request);
}

void zx_broadcasts_prepare(ZxRuntime *r, void *platform) {
  zx_register_service(r, "broadcasts", call,
                      zx_java_service(platform, "com/ziran/modules/Broadcasts"),
                      zx_java_dispose);
}
