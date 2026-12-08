#ifndef ZIRAN_C_SERVICE_H
#define ZIRAN_C_SERVICE_H

#include <stdint.h>

enum { ZX_C_SERVICE_CAPACITY = 1024 * 1024 };

/* Compute one UTF-8 reply in the supplied buffer. Return the reply length,
   or -1 if this request has no reply. The buffers belong to the host. */
typedef int32_t (*ZxCService)(const char *request, uint32_t request_size, char *reply,
                              uint32_t reply_capacity);

#endif
