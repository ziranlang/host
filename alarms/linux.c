/* The app owns the reminder schedule while running, including when hidden
   in the tray. Keep D-Bus and deadlines independent of UI frame delivery. */
#include "../services.h"
#include "../../json/host.h"
#include <gio/gio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NOTIFICATIONS "org.freedesktop.Notifications"
#define PATH_NOTIFICATIONS "/org/freedesktop/Notifications"

typedef struct {
  char *id, *title, *text;
  gint64 at;
} Reminder;

typedef struct {
  GMutex lock;
  GPtrArray *pending;
  GThread *worker;
  GMainContext *context;
  GDBusConnection *bus;
  gint ready, stopping;
} Alarms;

static void release(gpointer data) {
  Reminder *item = data;
  free(item->id);
  free(item->title);
  free(item->text);
  g_free(item);
}

static void appeared(GDBusConnection *bus, const char *name, const char *owner,
                     gpointer data) {
  (void)name;
  (void)owner;
  Alarms *state = data;
  g_set_object(&state->bus, bus);
  g_atomic_int_set(&state->ready, 1);
}

static void vanished(GDBusConnection *bus, const char *name, gpointer data) {
  (void)bus;
  (void)name;
  Alarms *state = data;
  g_atomic_int_set(&state->ready, 0);
  g_clear_object(&state->bus);
}

static gboolean deliver(gpointer data) {
  Alarms *state = data;
  gint64 now = g_get_real_time() / 1000;
  g_mutex_lock(&state->lock);
  while (state->pending->len && !g_atomic_int_get(&state->stopping)) {
    Reminder *item = g_ptr_array_index(state->pending, state->pending->len - 1);
    if (item->at > now) {
      break;
    }
    g_ptr_array_steal_index(state->pending, state->pending->len - 1);
    g_mutex_unlock(&state->lock);
    if (state->bus) {
      char *body = g_markup_escape_text(item->text, -1);
      GError *error = NULL;
      GVariant *reply = g_dbus_connection_call_sync(
          state->bus, NOTIFICATIONS, PATH_NOTIFICATIONS, NOTIFICATIONS, "Notify",
          g_variant_new("(susssasa{sv}i)", item->title, 0u, "", item->title, body, NULL,
                        NULL, -1),
          G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &error);
      g_free(body);
      if (reply) {
        g_variant_unref(reply);
      } else {
        g_warning("alarms: notification failed: %s", error->message);
        g_error_free(error);
      }
    }
    release(item);
    g_mutex_lock(&state->lock);
  }
  g_mutex_unlock(&state->lock);
  return G_SOURCE_CONTINUE;
}

static gpointer run(gpointer data) {
  Alarms *state = data;
  g_main_context_push_thread_default(state->context);
  guint watch = g_bus_watch_name(G_BUS_TYPE_SESSION, NOTIFICATIONS,
                                 G_BUS_NAME_WATCHER_FLAGS_AUTO_START, appeared,
                                 vanished, state, NULL);
  /* Recheck wall time after suspend or clock changes. */
  GSource *timer = g_timeout_source_new(1000);
  g_source_set_callback(timer, deliver, state, NULL);
  g_source_attach(timer, state->context);
  while (!g_atomic_int_get(&state->stopping)) {
    g_main_context_iteration(state->context, TRUE);
  }
  g_source_destroy(timer);
  g_source_unref(timer);
  g_bus_unwatch_name(watch);
  g_clear_object(&state->bus);
  g_main_context_pop_thread_default(state->context);
  return NULL;
}

static void dispose(void *data) {
  Alarms *state = data;
  g_atomic_int_set(&state->stopping, 1);
  g_main_context_wakeup(state->context);
  g_thread_join(state->worker);
  g_main_context_unref(state->context);
  g_ptr_array_unref(state->pending);
  g_mutex_clear(&state->lock);
  g_free(state);
}

static ZxValue field(ZxRuntime *r, ZxValue object, const char *key) {
  return object.type == ZX_OBJECT ? zx_get(r, object, zx_utf8(r, key)) : zx_void();
}

static char *string(ZxRuntime *r, ZxValue object, const char *key, size_t limit) {
  ZxValue value = field(r, object, key);
  if (value.type != ZX_STRING || value.heap->length > limit) {
    return NULL;
  }
  size_t size;
  char *text = zx_to_utf8_bytes(r, value, &size);
  if (strlen(text) != size || !g_utf8_validate(text, -1, NULL)) {
    free(text);
    return NULL;
  }
  return text;
}

static gint latest_first(gconstpointer a, gconstpointer b) {
  gint64 x = (*(Reminder *const *)a)->at, y = (*(Reminder *const *)b)->at;
  return (x < y) - (x > y);
}

/* Validate a complete prefix replacement before changing the live queue. */
static gboolean replace(ZxRuntime *r, Alarms *state, ZxValue request) {
  ZxValue list = field(r, request, "alarms");
  char *prefix = string(r, request, "prefix", 128);
  gboolean valid = prefix && *prefix && list.type == ZX_ARRAY;
  GPtrArray *next = g_ptr_array_new_with_free_func(release);
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  gint64 now = g_get_real_time() / 1000;
  for (size_t i = 0; valid && i < list.heap->length; ++i) {
    ZxValue spec = list.heap->items[i], at = field(r, spec, "at");
    Reminder *item = g_new0(Reminder, 1);
    item->id = string(r, spec, "id", 128);
    item->title = string(r, spec, "title", 4096);
    item->text = string(r, spec, "text", 4096);
    valid = item->id && g_str_has_prefix(item->id, prefix) && item->title &&
            item->text && at.type == ZX_NUMBER && at.number > 0 &&
            at.number <= 9007199254740991.0 && floor(at.number) == at.number;
    if (valid) {
      item->at = (gint64)at.number;
      valid = g_hash_table_add(
          seen, g_strdup_printf("%s\n%" G_GINT64_FORMAT, item->id, item->at));
    }
    if (valid && item->at > now) {
      g_ptr_array_add(next, item);
    } else {
      release(item);
    }
  }
  g_hash_table_unref(seen);
  if (valid) {
    g_mutex_lock(&state->lock);
    GPtrArray *old = state->pending;
    for (guint i = old->len; i > 0; --i) {
      Reminder *item = g_ptr_array_index(old, i - 1);
      if (!g_str_has_prefix(item->id, prefix)) {
        g_ptr_array_add(next, g_ptr_array_steal_index_fast(old, i - 1));
      }
    }
    g_ptr_array_sort(next, latest_first);
    state->pending = next;
    next = old;
    g_mutex_unlock(&state->lock);
  }
  g_ptr_array_unref(next);
  free(prefix);
  return valid;
}

static ZxValue call(ZxRuntime *r, void *data, ZxValue input) {
  Alarms *state = data;
  const char *invalid = "{\"state\":\"unavailable\",\"error\":\"request\"}";
  const char *unavailable = "{\"state\":\"unavailable\",\"error\":\"notifications\"}";
  if (input.type != ZX_STRING || input.heap->length > 1024 * 1024) {
    return zx_utf8(r, invalid);
  }
  ZiranJsonHostResult parsed = ziran_json_host_read(r, input);
  if (parsed.error) {
    return zx_utf8(r, invalid);
  }
  ZxValue request = parsed.value;
  char *op = string(r, request, "op", 32);
  ZxValue answer;
  if (op && (!strcmp(op, "status") || !strcmp(op, "authorize"))) {
    if (g_atomic_int_get(&state->ready)) {
      GTimeZone *zone = g_time_zone_new_local();
      ZxValue keys[] = {zx_utf8(r, "state"), zx_utf8(r, "zone")};
      ZxValue values[] = {zx_utf8(r, "ready"),
                          zx_utf8(r, g_time_zone_get_identifier(zone))};
      ZiranJsonHostResult encoded =
          ziran_json_host_write(r, zx_object(r, keys, values, 2));
      g_time_zone_unref(zone);
      if (encoded.error) {
        zx_error("Cannot encode alarm status: %s", encoded.error);
      }
      answer = encoded.value;
    } else {
      answer = zx_utf8(r, unavailable);
    }
  } else if (op && !strcmp(op, "replace")) {
    ZxValue list = field(r, request, "alarms");
    if (!g_atomic_int_get(&state->ready) && list.type == ZX_ARRAY &&
        list.heap->length) {
      answer = zx_utf8(r, unavailable);
    } else {
      answer =
          zx_utf8(r, replace(r, state, request) ? "{\"state\":\"replaced\"}" : invalid);
    }
  } else {
    answer = zx_utf8(r, invalid);
  }
  free(op);
  return answer;
}

void zx_alarms_prepare(ZxRuntime *r, void *platform) {
  (void)platform;
  Alarms *state = g_new0(Alarms, 1);
  g_mutex_init(&state->lock);
  state->context = g_main_context_new();
  state->pending = g_ptr_array_new_with_free_func(release);
  state->worker = g_thread_new("alarms", run, state);
  zx_register_service(r, "alarms", call, state, dispose);
}
