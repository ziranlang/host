#ifndef ZX_ACTIVITY_PHASE_H
#define ZX_ACTIVITY_PHASE_H
#include <string.h>

static const char *activity_phase(const char *current, const char *event) {
  if (!strcmp(current, "DESTROYED")) {
    return !strcmp(event, "created") ? "CREATED" : current;
  }
  if (!strcmp(event, "destroyed")) {
    return "DESTROYED";
  }
  if (!strcmp(event, "stopped")) {
    return "CREATED";
  }
  if (!strcmp(event, "active")) {
    return "RESUMED";
  }
  if ((!strcmp(event, "started") && !strcmp(current, "CREATED")) ||
      (!strcmp(event, "background") && !strcmp(current, "RESUMED"))) {
    return "STARTED";
  }
  return current;
}
#endif
