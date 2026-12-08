#include "c_service.h"

extern int32_t ZX_C_ENTRY(const char *, uint32_t, char *, uint32_t);

static char request[ZX_C_SERVICE_CAPACITY];
static char reply[ZX_C_SERVICE_CAPACITY];

uint32_t zx_c_capacity(void) {
  return ZX_C_SERVICE_CAPACITY;
}

char *zx_c_request(void) {
  return request;
}

const char *zx_c_reply(void) {
  return reply;
}

int32_t zx_c_call(uint32_t size) {
  if (size > sizeof request) {
    return -1;
  }
  return ZX_C_ENTRY(request, size, reply, sizeof reply);
}
