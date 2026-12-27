#ifndef ZIRAN_HOST_SERVICES_H
#define ZIRAN_HOST_SERVICES_H
#include "zx/runtime.h"
typedef ZxValue (*ZxServiceCall)(ZxRuntime *, void *, ZxValue);
/* Check a declared binding without invoking the service. */
int zx_has_service(ZxRuntime *, ZxValue name, int values);
void zx_register_service(ZxRuntime *, const char *, ZxServiceCall, void *,
                         void (*)(void *));
void zx_register_service_flush(ZxRuntime *, const char *, void (*)(void *));
/* On Android the window's state reaches a service while the activity pauses, before
   the services flush: "background", "active", "blur" or "focus". */
typedef void (*ZxServiceWindow)(ZxRuntime *, void *, const char *state);
void zx_register_service_window(ZxRuntime *, const char *, ZxServiceWindow);
/* A value provider can also observe Android start, stop and destruction. */
void zx_register_service_lifecycle(ZxRuntime *, const char *, ZxServiceWindow);
/* Value bindings carry VM values within the calling runtime. A provider must
   explicitly register this contract and own any cross-runtime transfer. */
void zx_register_value_service(ZxRuntime *, const char *, ZxServiceCall, void *,
                               void (*)(void *));
/* Runs a function on the calling thread's own stack, outside any fiber. */
void zx_call_on_thread_stack(void (*)(void *), void *);
#endif
