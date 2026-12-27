#include "../../activity-lifecycle/phase.h"
#include <assert.h>

int main(void) {
  const char *state = "CREATED";
  const char *events[][2] = {
      {"background", "CREATED"}, {"stopped", "CREATED"},    {"started", "STARTED"},
      {"active", "RESUMED"},     {"started", "RESUMED"},    {"blur", "RESUMED"},
      {"background", "STARTED"}, {"background", "STARTED"}, {"active", "RESUMED"},
      {"background", "STARTED"}, {"stopped", "CREATED"},    {"focus", "CREATED"},
      {"started", "STARTED"},    {"stopped", "CREATED"},    {"destroyed", "DESTROYED"},
      {"active", "DESTROYED"},   {"started", "DESTROYED"},  {"stopped", "DESTROYED"},
      {"created", "CREATED"},    {"started", "STARTED"},    {"active", "RESUMED"},
      {"destroyed", "DESTROYED"}};
  for (unsigned i = 0; i < sizeof events / sizeof *events; i++) {
    state = activity_phase(state, events[i][0]);
    assert(!strcmp(state, events[i][1]));
  }
}
