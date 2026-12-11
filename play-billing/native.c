#include "../android.h"

static ZxValue call(ZxRuntime *runtime, void *state, ZxValue request) {
  return zx_java_call(runtime, state, request);
}

void zx_play_billing_prepare(ZxRuntime *runtime, void *platform) {
  zx_register_service(runtime, "play-billing", call,
                      zx_java_window_service(platform, "com/ziran/modules/PlayBilling"),
                      zx_java_dispose);
}
