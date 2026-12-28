#include "../android.h"

static ZxValue call(ZxRuntime *r, void *state, ZxValue request) {
  if (!state || request.type != ZX_STRING) {
    return zx_void();
  }
  return zx_java_call(r, state, request);
}

void zx_background_jobs_prepare(ZxRuntime *r, void *platform) {
  zx_register_service(r, "background-jobs", call,
                      zx_java_service(platform, "com/ziran/modules/BackgroundJobs"),
                      zx_java_dispose);
}
