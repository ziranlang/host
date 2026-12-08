#include "c_service.h"
#include "services.h"
#include <stdlib.h>

typedef struct {
  ZxCService call;
  char reply[ZX_C_SERVICE_CAPACITY];
} CService;

static void clear_bytes(char *bytes, size_t size) {
  volatile char *p = bytes;
  while (size--) {
    *p++ = 0;
  }
}

static int valid_utf8(const char *bytes, size_t size) {
  const unsigned char *p = (const unsigned char *)bytes;
  const unsigned char *end = p + size;
  while (p < end) {
    unsigned lead = *p++;
    if (lead < 0x80) {
      continue;
    }
    if (lead < 0xc2 || lead > 0xf4) {
      return 0;
    }
    size_t count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
    if ((size_t)(end - p) < count) {
      return 0;
    }
    unsigned low = lead == 0xe0 ? 0xa0 : lead == 0xf0 ? 0x90 : 0x80;
    unsigned high = lead == 0xed ? 0x9f : lead == 0xf4 ? 0x8f : 0xbf;
    if (*p < low || *p > high) {
      return 0;
    }
    p++;
    while (--count) {
      unsigned next = *p++;
      if (next < 0x80 || next > 0xbf) {
        return 0;
      }
    }
  }
  return 1;
}

static ZxValue call(ZxRuntime *runtime, void *state, ZxValue request) {
  if (request.type != ZX_STRING || request.heap->length > ZX_C_SERVICE_CAPACITY) {
    return zx_void();
  }
  size_t size;
  char *bytes = zx_to_utf8_bytes(runtime, request, &size);
  if (size > ZX_C_SERVICE_CAPACITY) {
    clear_bytes(bytes, size);
    free(bytes);
    return zx_void();
  }
  CService *service = state;
  int32_t length =
      service->call(bytes, (uint32_t)size, service->reply, sizeof service->reply);
  clear_bytes(bytes, size);
  free(bytes);
  if (length < 0 || (uint32_t)length > sizeof service->reply ||
      !valid_utf8(service->reply, (size_t)length)) {
    clear_bytes(service->reply, sizeof service->reply);
    return zx_void();
  }
  ZxValue reply = zx_utf8_bytes(runtime, service->reply, (size_t)length);
  clear_bytes(service->reply, (size_t)length);
  return reply;
}

static void dispose(void *state) {
  CService *service = state;
  clear_bytes(service->reply, sizeof service->reply);
  free(service);
}

void zx_register_c_service(ZxRuntime *runtime, const char *name, ZxCService entry) {
  CService *service = calloc(1, sizeof *service);
  if (!service) {
    zx_error("out of memory");
  }
  service->call = entry;
  zx_register_service(runtime, name, call, service, dispose);
}
