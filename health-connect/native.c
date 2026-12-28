#include "../android.h"

static ZxValue call(ZxRuntime *r, void *state, ZxValue request) {
  return zx_java_call(r, state, request);
}

void zx_health_connect_prepare(ZxRuntime *r, void *platform) {
  zx_register_service(
      r, "health-connect", call,
      zx_java_window_service(platform, "com/ziran/modules/HealthConnect"),
      zx_java_dispose);
}
