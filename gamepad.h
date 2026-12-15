#ifndef ZIRAN_GAMEPAD_H
#define ZIRAN_GAMEPAD_H
#include <stddef.h>
#include <stdint.h>

/* SDL controller database bindings. Indices are zero-based in this interface. */
enum { ZX_PAD_AXIS = 1, ZX_PAD_BUTTON, ZX_PAD_HAT, ZX_PAD_CONTROLS = 21 };

typedef struct {
  uint8_t type, index, hat;
} ZxPadInput;

typedef struct {
  char guid[33], name[96];
  ZxPadInput inputs[ZX_PAD_CONTROLS];
} ZxPadMapping;

#ifdef ZX_PAD_HEADER_ONLY
#define ZX_PAD_API static inline
#include "gamepad_impl.h"
#undef ZX_PAD_API
#else
int zx_pad_control(const char *name);
const char *zx_pad_direction(int hat);
const char *zx_pad_control_name(int id);
int zx_pad_hat(const char *direction);
int zx_pad_init(ZxPadMapping *, const char *guid, const char *name);
int zx_pad_bind(ZxPadMapping *, int control, ZxPadInput input);
int zx_pad_parse(ZxPadMapping *, const char *line);
size_t zx_pad_format(const ZxPadMapping *, char *text, size_t capacity);
double zx_pad_read(const ZxPadMapping *, int control, const float *axes,
                   size_t axis_count, const uint8_t *buttons, size_t button_count,
                   const uint8_t *hats, size_t hat_count);
#endif
#endif
