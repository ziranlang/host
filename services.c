#include "services.h"
#include <stdlib.h>
#include <string.h>

typedef struct Service {
  struct Service *next;
  char *name;
  ZxServiceCall call;
  int values;
  void *state;
  void (*dispose)(void *);
  void (*flush)(void *);
  ZxServiceWindow window;
} Service;

static Service *lookup_service(ZxRuntime *r, ZxValue name, int values) {
  for (Service *s = r->service_host; s; s = s->next) {
    size_t n = strlen(s->name);
    if (s->values != values || n != name.heap->length) {
      continue;
    }
    size_t i = 0;
    while (i < n && name.heap->text[i] == (unsigned char)s->name[i]) {
      i++;
    }
    if (i == n) {
      return s;
    }
  }
  return NULL;
}

int zx_has_service(ZxRuntime *r, ZxValue name, int values) {
  return name.type == ZX_STRING && lookup_service(r, name, values) != NULL;
}

static ZxValue dispatch_service(ZxRuntime *r, ZxValue name, ZxValue request,
                                int values) {
  Service *s = lookup_service(r, name, values);
  return s ? s->call(r, s->state, request) : zx_void();
}

static ZxValue dispatch(ZxRuntime *r, ZxValue name, ZxValue request) {
  return dispatch_service(r, name, request, 0);
}

static ZxValue dispatch_values(ZxRuntime *r, ZxValue name, ZxValue request) {
  return dispatch_service(r, name, request, 1);
}

static void close_services(ZxRuntime *r) {
  Service *s = r->service_host;
  while (s) {
    Service *next = s->next;
    if (s->dispose) {
      s->dispose(s->state);
    }
    free(s->name);
    free(s);
    s = next;
  }
  r->service_host = NULL;
  r->call_service = NULL;
  r->call_value_service = NULL;
}

static void flush_services(ZxRuntime *r) {
  for (Service *s = r->service_host; s; s = s->next) {
    if (s->flush) {
      s->flush(s->state);
    }
  }
}

static void window_state(ZxRuntime *r, const char *state) {
  int lifecycle = !strcmp(state, "started") || !strcmp(state, "stopped") ||
                  !strcmp(state, "destroyed") || !strcmp(state, "created");
  for (Service *s = r->service_host; s; s = s->next) {
    if (s->window && (!lifecycle || s->values)) {
      s->window(r, s->state, state);
    }
  }
}

static void register_service(ZxRuntime *r, const char *name, ZxServiceCall call,
                             void *state, void (*dispose)(void *), int values) {
  for (Service *s = r->service_host; s; s = s->next) {
    if (s->values == values && !strcmp(s->name, name)) {
      zx_error("duplicate host service: %s", name);
    }
  }
  if ((values && r->call_value_service && r->call_value_service != dispatch_values) ||
      (!values && r->call_service && r->call_service != dispatch)) {
    zx_error("host service dispatcher already installed");
  }
  Service *s = calloc(1, sizeof *s);
  if (!s || !(s->name = strdup(name))) {
    zx_error("out of memory");
  }
  s->call = call;
  s->state = state;
  s->values = values;
  s->dispose = dispose;
  s->next = r->service_host;
  r->service_host = s;
  if (values) {
    r->call_value_service = dispatch_values;
  } else {
    r->call_service = dispatch;
  }
  r->close_services = close_services;
}

void zx_register_service(ZxRuntime *r, const char *name, ZxServiceCall call,
                         void *state, void (*dispose)(void *)) {
  register_service(r, name, call, state, dispose, 0);
}

void zx_register_value_service(ZxRuntime *r, const char *name, ZxServiceCall call,
                               void *state, void (*dispose)(void *)) {
  register_service(r, name, call, state, dispose, 1);
}

static void register_window(ZxRuntime *r, const char *name, ZxServiceWindow window,
                            int values) {
  for (Service *s = r->service_host; s; s = s->next) {
    if (s->values == values && !strcmp(s->name, name)) {
      s->window = window;
      r->window_state = window_state;
      return;
    }
  }
  zx_error("unknown host service: %s", name);
}

void zx_register_service_window(ZxRuntime *r, const char *name,
                                ZxServiceWindow window) {
  register_window(r, name, window, 0);
}

void zx_register_service_lifecycle(ZxRuntime *r, const char *name,
                                   ZxServiceWindow window) {
  register_window(r, name, window, 1);
}

void zx_register_service_flush(ZxRuntime *r, const char *name, void (*flush)(void *)) {
  for (Service *s = r->service_host; s; s = s->next) {
    if (!s->values && !strcmp(s->name, name)) {
      s->flush = flush;
      r->flush_services = flush_services;
      return;
    }
  }
  zx_error("unknown host service: %s", name);
}
