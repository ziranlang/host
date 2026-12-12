#ifndef ZIRAN_POWER_SUPPLY_H
#define ZIRAN_POWER_SUPPLY_H

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
  ZX_POWER_UNKNOWN,
  ZX_POWER_BATTERY,
  ZX_POWER_NONE,
  ZX_POWER_CHARGING,
  ZX_POWER_CHARGED,
} ZxPowerState;

enum {
  ZX_POWER_PRESENT = 1,
  ZX_POWER_ABSENT = 2,
  ZX_POWER_INPUT_CHARGING = 4,
  ZX_POWER_INPUT_CHARGED = 8,
  ZX_POWER_INPUT_DISCHARGING = 16,
  ZX_POWER_ONLINE = 32,
};

typedef struct {
  unsigned flags;
  double percent, seconds;
} ZxPowerReading;

static inline ZxPowerState zx_power_state(unsigned flags) {
  if (!(flags & ZX_POWER_PRESENT)) {
    return flags & ZX_POWER_ABSENT ? ZX_POWER_NONE : ZX_POWER_UNKNOWN;
  }
  if (flags & ZX_POWER_INPUT_CHARGING) {
    return ZX_POWER_CHARGING;
  }
  if (flags & ZX_POWER_INPUT_DISCHARGING) {
    return ZX_POWER_BATTERY;
  }
  return flags & ZX_POWER_INPUT_CHARGED ? ZX_POWER_CHARGED : ZX_POWER_UNKNOWN;
}

static inline double zx_power_number(const char *value) {
  char *end;
  double number = strtod(value, &end);
  return end != value && !*end && isfinite(number) ? number : -1;
}

/* Parse one Linux power-supply uevent or its `udevadm info` export. */
static inline ZxPowerReading zx_power_parse_uevent(const char *text, size_t length) {
  static const char *const prefix = "POWER_SUPPLY_";
  const size_t prefix_length = sizeof "POWER_SUPPLY_" - 1;
  ZxPowerReading reading = {0, -1, -1};
  unsigned status = 0;
  int type = 0, present = 1, peripheral = 0, has_status = 0, online = 0;
  double energy = -1, power = -1, charge = -1, current = -1;
  while (length) {
    const char *end = memchr(text, '\n', length);
    size_t line_length = end ? (size_t)(end - text) : length;
    const char *line = text;
    size_t step = line_length + (end != NULL);
    text += step;
    length -= step;
    if (line_length && line[line_length - 1] == '\r') {
      line_length--;
    }
    if (line_length >= 3 && !memcmp(line, "E: ", 3)) {
      line += 3;
      line_length -= 3;
    }
    if (line_length <= prefix_length || memcmp(line, prefix, prefix_length)) {
      continue;
    }
    line += prefix_length;
    line_length -= prefix_length;
    char field[96];
    if (line_length >= sizeof field || memchr(line, 0, line_length)) {
      continue;
    }
    memcpy(field, line, line_length);
    field[line_length] = 0;
    char *value = strchr(field, '=');
    if (!value) {
      continue;
    }
    *value++ = 0;
    if (!strcmp(field, "TYPE")) {
      type = !strcmp(value, "Battery") ? 1 : -1;
    } else if (!strcmp(field, "SCOPE")) {
      peripheral = !strcmp(value, "Device");
    } else if (!strcmp(field, "PRESENT")) {
      present = strcmp(value, "0") != 0;
    } else if (!strcmp(field, "ONLINE")) {
      online = !strcmp(value, "1");
    } else if (!strcmp(field, "STATUS")) {
      has_status = 1;
      if (!strcmp(value, "Charging")) {
        status = ZX_POWER_INPUT_CHARGING;
      } else if (!strcmp(value, "Discharging")) {
        status = ZX_POWER_INPUT_DISCHARGING;
      } else if (!strcmp(value, "Full")) {
        status = ZX_POWER_INPUT_CHARGED;
      } else {
        status = 0;
      }
    } else if (!strcmp(field, "CAPACITY")) {
      reading.percent = zx_power_number(value);
    } else if (!strcmp(field, "TIME_TO_EMPTY_NOW")) {
      reading.seconds = zx_power_number(value);
    } else if (!strcmp(field, "ENERGY_NOW")) {
      energy = zx_power_number(value);
    } else if (!strcmp(field, "POWER_NOW")) {
      power = zx_power_number(value);
    } else if (!strcmp(field, "CHARGE_NOW")) {
      charge = zx_power_number(value);
    } else if (!strcmp(field, "CURRENT_NOW")) {
      current = zx_power_number(value);
    }
  }
  if (peripheral || type < 0 || (!type && !has_status)) {
    return (ZxPowerReading){!peripheral && online ? ZX_POWER_ONLINE : 0, -1, -1};
  }
  if (!present) {
    return (ZxPowerReading){ZX_POWER_ABSENT, -1, -1};
  }
  reading.flags = ZX_POWER_PRESENT | status;
  reading.percent =
      reading.percent >= 0 && reading.percent <= 100 ? round(reading.percent) : -1;
  if (status != ZX_POWER_INPUT_DISCHARGING) {
    reading.seconds = -1;
  } else if (reading.seconds <= 0) {
    if (energy >= 0 && power > 0) {
      reading.seconds = energy / power * 3600;
    } else if (charge >= 0 && current > 0) {
      reading.seconds = charge / current * 3600;
    }
    if (!isfinite(reading.seconds)) {
      reading.seconds = -1;
    }
  }
  return reading;
}

#endif
