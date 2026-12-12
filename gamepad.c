#include "gamepad.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const char *const controls[] = {"leftx",
                                       "lefty",
                                       "rightx",
                                       "righty",
                                       "lefttrigger",
                                       "righttrigger",
                                       "a",
                                       "b",
                                       "x",
                                       "y",
                                       "back",
                                       "guide",
                                       "start",
                                       "leftstick",
                                       "rightstick",
                                       "leftshoulder",
                                       "rightshoulder",
                                       "dpup",
                                       "dpdown",
                                       "dpleft",
                                       "dpright"};
static const char *const directions[] = {"c",  "u", "r",  "ru", "d",  NULL, "rd",
                                         NULL, "l", "lu", NULL, NULL, "ld"};

int zx_pad_control(const char *name) {
  for (int i = 0; i < ZX_PAD_CONTROLS; i++) {
    if (!strcmp(controls[i], name)) {
      return i;
    }
  }
  return -1;
}

const char *zx_pad_direction(int hat) {
  return hat >= 0 && hat < 13 && directions[hat] ? directions[hat] : "";
}

const char *zx_pad_control_name(int id) {
  return id >= 0 && id < ZX_PAD_CONTROLS ? controls[id] : "";
}

int zx_pad_hat(const char *name) {
  for (int i = 0; i < 13; i++) {
    if (directions[i] && !strcmp(directions[i], name)) {
      return i;
    }
  }
  return -1;
}

int zx_pad_init(ZxPadMapping *map, const char *guid, const char *name) {
  if (strlen(guid) != 32 || strlen(name) >= sizeof map->name ||
      strpbrk(name, ",\n\r")) {
    return 0;
  }
  ZxPadMapping result = {0};
  for (int i = 0; i < 32; i++) {
    unsigned char c = guid[i];
    if (!isxdigit(c)) {
      return 0;
    }
    result.guid[i] = tolower(c);
  }
  strcpy(result.name, name);
  *map = result;
  return 1;
}

int zx_pad_bind(ZxPadMapping *map, int id, ZxPadInput in) {
  if (id < 0 || id >= ZX_PAD_CONTROLS || in.type < ZX_PAD_AXIS ||
      in.type > ZX_PAD_HAT ||
      (in.type == ZX_PAD_HAT && (in.hat >= 13 || !directions[in.hat]))) {
    return 0;
  }
  for (int i = 0; i < ZX_PAD_CONTROLS; i++) {
    ZxPadInput old = map->inputs[i];
    if (old.type == in.type && old.index == in.index && old.hat == in.hat) {
      map->inputs[i].type = 0;
    }
  }
  map->inputs[id] = in;
  return 1;
}

static int number(const char **text) {
  const char *p = *text;
  int x = 0;
  if (!isdigit((unsigned char)*p)) {
    return -1;
  }
  while (isdigit((unsigned char)*p)) {
    x = 10 * x + (*p++ - '0');
    if (x > 255) {
      return -1;
    }
  }
  *text = p;
  return x;
}

int zx_pad_parse(ZxPadMapping *out, const char *line) {
  const char *comma = strchr(line, ',');
  if (!comma || comma - line != 32) {
    return 0;
  }
  char guid[33] = {0}, name[96] = {0};
  memcpy(guid, line, 32);
  line = comma + 1;
  comma = strchr(line, ',');
  if (!comma || comma - line >= 96) {
    return 0;
  }
  memcpy(name, line, comma - line);
  ZxPadMapping result;
  if (!zx_pad_init(&result, guid, name)) {
    return 0;
  }
  line = comma + 1;
  int any = 0;
  while (*line) {
    const char *end = strchr(line, ',');
    if (!end) {
      end = line + strlen(line);
    }
    const char *sep = memchr(line, ':', end - line);
    if (!sep || sep - line >= 32) {
      return 0;
    }
    char control[32] = {0};
    memcpy(control, line, sep - line);
    int id = zx_pad_control(control);
    if (id >= 0) {
      const char *v = sep + 1;
      if (v >= end) {
        return 0;
      }
      int kind = *v == 'a'   ? ZX_PAD_AXIS
                 : *v == 'b' ? ZX_PAD_BUTTON
                 : *v == 'h' ? ZX_PAD_HAT
                             : 0;
      v++;
      int index = number(&v), hat = 0;
      if (kind == ZX_PAD_HAT) {
        if (v >= end || *v++ != '.') {
          return 0;
        }
        hat = number(&v);
      }
      if (v != end || index < 0 || hat < 0 ||
          !zx_pad_bind(&result, id, (ZxPadInput){kind, index, hat})) {
        return 0;
      }
      any = 1;
    } else if (strcmp(control, "platform") && strcmp(control, "crc")) {
      return 0;
    }
    line = *end ? end + 1 : end;
  }
  if (!any) {
    return 0;
  }
  *out = result;
  return 1;
}

size_t zx_pad_format(const ZxPadMapping *map, char *text, size_t size) {
  int used = snprintf(text, size, "%s,%s,", map->guid, map->name);
  if (used < 0 || (size_t)used >= size) {
    return 0;
  }
  for (int i = 0; i < ZX_PAD_CONTROLS; i++) {
    ZxPadInput v = map->inputs[i];
    if (!v.type) {
      continue;
    }
    int written = v.type == ZX_PAD_HAT
                      ? snprintf(text + used, size - used, "%s:h%u.%u,", controls[i],
                                 v.index, v.hat)
                      : snprintf(text + used, size - used, "%s:%c%u,", controls[i],
                                 v.type == ZX_PAD_AXIS ? 'a' : 'b', v.index);
    if (written < 0 || (size_t)written >= size - used) {
      return 0;
    }
    used += written;
  }
  return used;
}

double zx_pad_read(const ZxPadMapping *m, int id, const float *axes, size_t na,
                   const uint8_t *buttons, size_t nb, const uint8_t *hats, size_t nh) {
  if (id < 0 || id >= ZX_PAD_CONTROLS) {
    return 0;
  }
  ZxPadInput v = m->inputs[id];
  if (v.type == ZX_PAD_AXIS && v.index < na) {
    return axes[v.index];
  }
  if (v.type == ZX_PAD_BUTTON && v.index < nb) {
    return buttons[v.index] != 0;
  }
  if (v.type == ZX_PAD_HAT && v.index < nh) {
    return v.hat ? (hats[v.index] & v.hat) == v.hat : hats[v.index] == 0;
  }
  return 0;
}
