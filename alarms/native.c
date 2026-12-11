/* Reminder scheduling host service.

   The Android provider forwards one-shot and daily calendar requests to
   Alarms, which owns AlarmManager alarms, persisted specifications and
   notification delivery through the package's receivers. Other hosts have
   no provider for this name. */

#include "../../host/android.h"

static ZxValue call(ZxRuntime *r, void *state, ZxValue request) {
  return zx_java_call(r, state, request);
}

void zx_alarms_prepare(ZxRuntime *r, void *platform) {
  zx_register_service(r, "alarms", call,
                      zx_java_window_service(platform, "com/ziran/modules/Alarms"),
                      zx_java_dispose);
}
