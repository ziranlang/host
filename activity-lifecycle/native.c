#include "phase.h"
#include "../services.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
  const char *state;
  ZxValue listener;
  ZxRoots root;
} Lifecycle;

static ZxValue subscribe(ZxRuntime *r, void *data, ZxValue listener) {
  Lifecycle *owner = data;
  if (listener.type != ZX_FUNCTION) {
    zx_error("Expected a lifecycle observer");
  }
  owner->listener = listener;
  return zx_utf8(r, owner->state);
}

static void transition(ZxRuntime *r, void *data, const char *event) {
  Lifecycle *owner = data;
  const char *next = activity_phase(owner->state, event);
  if (!strcmp(next, owner->state)) {
    return;
  }
  owner->state = next;
  if (owner->listener.type == ZX_FUNCTION) {
    ZxValue arg = zx_utf8(r, next);
    zx_call(r, owner->listener, &arg, 1);
  }
}

void zx_activity_lifecycle_prepare(ZxRuntime *r, void *platform) {
  (void)platform;
  Lifecycle *owner = calloc(1, sizeof *owner);
  if (!owner) {
    zx_error("Cannot allocate activity lifecycle");
  }
#ifdef __ANDROID__
  owner->state = "CREATED";
#else
  owner->state = "RESUMED";
#endif
  owner->listener = zx_void();
  owner->root = (ZxRoots){r->roots, &owner->listener, 1};
  r->roots = &owner->root;
  zx_register_value_service(r, "activity-lifecycle", subscribe, owner, free);
  zx_register_service_lifecycle(r, "activity-lifecycle", transition);
}
