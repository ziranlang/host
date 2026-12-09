/* Reminder scheduling host service.

   One native service named "alarms" carries one-shot reminder envelopes
   ({id,at,title,text} schedules and {id} cancels). The Android provider
   forwards them to the Alarms Java helper, which owns AlarmManager alarms,
   persisted specifications and notification delivery through the package's
   own receivers. POSIX targets have no descriptor for this name, so the
   service reports unavailable there; there is no standalone backend and no
   fake readiness. */

#include "../../host/android.h"

static ZxValue call(ZxRuntime *r, void *state, ZxValue request) {
  return zx_java_call(r, state, request);
}

void zx_alarms_prepare(ZxRuntime *r, void *platform) {
  zx_register_service(r, "alarms", call,
                      zx_java_window_service(platform, "com/ziran/modules/Alarms"),
                      zx_java_dispose);
}
