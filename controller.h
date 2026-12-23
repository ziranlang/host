#ifndef ZIRAN_HOST_CONTROLLER_H
#define ZIRAN_HOST_CONTROLLER_H
/* A snapshot is independent of the host API. Software controllers can feed the
 * same mapping, transition and haptics paths as connected hardware. */
#include "gamepad.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef struct {
  float axes[64];
  uint8_t buttons[256], hats[16];
} ZxPadState;

typedef struct {
  int instance, connected, software, rumble;
  unsigned axes, buttons, hats;
  uint16_t vendor, product, version;
  char name[128], guid[33];
  void *device;
  ZxPadState state;
  ZxPadMapping standard;
  double low, high, expires;
} ZxController;

static inline double zx_controller_read(const ZxController *c, const ZxPadMapping *map,
                                        int id) {
  return map ? zx_pad_read(map, id, c->state.axes, c->axes, c->state.buttons,
                           c->buttons, c->state.hats, c->hats)
             : 0;
}

static inline unsigned zx_controller_limit(int n, unsigned maximum) {
  return n < 0 ? 0 : (unsigned)n > maximum ? maximum : (unsigned)n;
}
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/html5.h>
EM_JS(int, zx_web_haptics, (int index, double low, double high, double duration), {
  const pad = navigator.getGamepads()[index];
  const actuator = pad && pad.vibrationActuator;
  if (!actuator || !actuator.playEffect) {
    return 0;
  }
  if (duration >= 0) {
    actuator.playEffect(
        'dual-rumble',
        {duration : duration, strongMagnitude : low, weakMagnitude : high});
  }
  return 1;
});

static inline int zx_controller_count(void) {
  return emscripten_sample_gamepad_data() == EMSCRIPTEN_RESULT_SUCCESS
             ? emscripten_get_num_gamepads()
             : 0;
}

static inline int zx_controller_instance(int i) {
  EmscriptenGamepadEvent p;
  return emscripten_get_gamepad_status(i, &p) == EMSCRIPTEN_RESULT_SUCCESS &&
                 p.connected
             ? i
             : -1;
}

static inline int zx_controller_update(ZxController *c) {
  EmscriptenGamepadEvent p;
  if (emscripten_get_gamepad_status(c->instance, &p) != EMSCRIPTEN_RESULT_SUCCESS ||
      !p.connected || strcmp(p.id, c->name)) {
    return 0;
  }
  for (unsigned i = 0; i < c->axes; i++) {
    c->state.axes[i] = (float)p.axis[i];
  }
  for (unsigned i = 0; i < c->buttons; i++) {
    c->state.buttons[i] = p.digitalButton[i];
  }
  if (c->standard.guid[0] && c->axes >= 6) {
    c->state.axes[4] = p.analogButton[6];
    c->state.axes[5] = p.analogButton[7];
  }
  return 1;
}

static inline int zx_controller_open(ZxController *c, int i) {
  EmscriptenGamepadEvent p;
  if (emscripten_get_gamepad_status(i, &p) != EMSCRIPTEN_RESULT_SUCCESS ||
      !p.connected) {
    return 0;
  }
  c->instance = i;
  c->connected = 1;
  c->rumble = zx_web_haptics(i, 0, 0, -1);
  c->axes = zx_controller_limit(p.numAxes, 64);
  c->buttons = zx_controller_limit(p.numButtons, 64);
  snprintf(c->name, sizeof c->name, "%s", p.id);
  unsigned v = 0, product = 0;
  const char *usb = strstr(p.id, "Vendor: ");
  if (usb) {
    sscanf(usb, "Vendor: %x Product: %x", &v, &product);
  }
  c->vendor = v;
  c->product = product;
  uint32_t hash = 2166136261u;
  for (const char *s = p.id; *s; s++) {
    hash = (hash ^ (unsigned char)*s) * 16777619u;
  }
  snprintf(c->guid, sizeof c->guid, "03000000%02x%02x0000%02x%02x0000%08x",
           c->vendor & 255, c->vendor >> 8, c->product & 255, c->product >> 8, hash);
  if (!strcmp(p.mapping, "standard")) {
    static const int button[] = {0, 1, 2, 3, 8, 16, 9, 10, 11, 4, 5, 12, 13, 14, 15};
    zx_pad_init(&c->standard, c->guid, "Standard Gamepad");
    if (c->axes == 4 && c->buttons >= 8) {
      c->axes = 6;
    }
    for (unsigned j = 0; j < 6 && j < c->axes; j++) {
      zx_pad_bind(&c->standard, j, (ZxPadInput){ZX_PAD_AXIS, j, 0});
    }
    for (int j = 6; j < ZX_PAD_CONTROLS; j++) {
      zx_pad_bind(&c->standard, j, (ZxPadInput){ZX_PAD_BUTTON, button[j - 6], 0});
    }
  }
  return zx_controller_update(c);
}

static inline void zx_controller_close(ZxController *c) {
  c->connected = 0;
}

static inline int zx_controller_vibrate(ZxController *c, double low, double high,
                                        unsigned ms) {
  return zx_web_haptics(c->instance, low, high, ms);
}
#elif defined(__linux__) && !defined(__ANDROID__)
#include <SDL2/SDL.h>

static inline int zx_controller_count(void) {
  if (!SDL_WasInit(SDL_INIT_GAMECONTROLLER)) {
    /* SDL would turn SIGTERM and SIGINT into an event that nobody reads here. */
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) < 0) {
      return 0;
    }
    SDL_JoystickEventState(SDL_IGNORE);
    SDL_GameControllerEventState(SDL_IGNORE);
  }
  SDL_JoystickUpdate();
  return SDL_NumJoysticks();
}

static inline int zx_controller_instance(int i) {
  return SDL_JoystickGetDeviceInstanceID(i);
}

static inline int zx_controller_update(ZxController *c) {
  SDL_Joystick *p = c->device;
  if (!SDL_JoystickGetAttached(p)) {
    return 0;
  }
  for (unsigned i = 0; i < c->axes; i++) {
    int v = SDL_JoystickGetAxis(p, i);
    c->state.axes[i] = v / (v < 0 ? 32768.f : 32767.f);
  }
  for (unsigned i = 0; i < c->buttons; i++) {
    c->state.buttons[i] = SDL_JoystickGetButton(p, i);
  }
  for (unsigned i = 0; i < c->hats; i++) {
    c->state.hats[i] = SDL_JoystickGetHat(p, i);
  }
  return 1;
}

static inline int zx_controller_open(ZxController *c, int i) {
  SDL_Joystick *p = SDL_JoystickOpen(i);
  if (!p) {
    return 0;
  }
  c->device = p;
  c->instance = SDL_JoystickInstanceID(p);
  c->connected = 1;
  c->axes = zx_controller_limit(SDL_JoystickNumAxes(p), 64);
  c->buttons = zx_controller_limit(SDL_JoystickNumButtons(p), 256);
  c->hats = zx_controller_limit(SDL_JoystickNumHats(p), 16);
  c->vendor = SDL_JoystickGetVendor(p);
  c->product = SDL_JoystickGetProduct(p);
  c->version = SDL_JoystickGetProductVersion(p);
  const char *name = SDL_JoystickName(p);
  snprintf(c->name, sizeof c->name, "%s", name ? name : "");
  SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(p), c->guid, sizeof c->guid);
  c->rumble = SDL_JoystickHasRumble(p);
  if (SDL_IsGameController(i)) {
    SDL_GameController *pad = SDL_GameControllerOpen(i);
    if (pad) {
      zx_pad_init(&c->standard, c->guid, "Game Controller");
      for (int id = 0; id < ZX_PAD_CONTROLS; id++) {
        SDL_GameControllerButtonBind b =
            id < 6 ? SDL_GameControllerGetBindForAxis(pad, (SDL_GameControllerAxis)id)
                   : SDL_GameControllerGetBindForButton(
                         pad, (SDL_GameControllerButton)(id - 6));
        if (b.bindType == SDL_CONTROLLER_BINDTYPE_AXIS) {
          zx_pad_bind(&c->standard, id, (ZxPadInput){ZX_PAD_AXIS, b.value.axis, 0});
        }
        if (b.bindType == SDL_CONTROLLER_BINDTYPE_BUTTON) {
          zx_pad_bind(&c->standard, id, (ZxPadInput){ZX_PAD_BUTTON, b.value.button, 0});
        }
        if (b.bindType == SDL_CONTROLLER_BINDTYPE_HAT) {
          zx_pad_bind(&c->standard, id,
                      (ZxPadInput){ZX_PAD_HAT, b.value.hat.hat, b.value.hat.hat_mask});
        }
      }
      SDL_GameControllerClose(pad);
    }
  }
  return zx_controller_update(c);
}

static inline void zx_controller_close(ZxController *c) {
  if (c->device) {
    SDL_JoystickClose(c->device);
  }
  c->device = NULL;
  c->connected = 0;
}

static inline int zx_controller_vibrate(ZxController *c, double low, double high,
                                        unsigned ms) {
  return SDL_JoystickRumble(c->device, lround(low * 65535), lround(high * 65535), ms) ==
         0;
}
#endif
#endif
