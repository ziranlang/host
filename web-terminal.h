#ifndef ZIRAN_WEB_TERMINAL_H
#define ZIRAN_WEB_TERMINAL_H
#include <termios.h>

/* Linux extended echo flags, hidden by strict feature profiles. */
enum { WEB_ECHOCTL = 512, WEB_ECHOKE = 2048 };

/* A private pair belongs to its handles, never to the browser's stdin or
 * filesystem. Use the image's Linux termios layout and error numbers. */
typedef struct {
  uint32_t input, output, control, local;
  unsigned char line;
  unsigned char cc[19];
} WebTermios;

typedef struct {
  unsigned char bytes[16384];
  size_t head, size;
} TerminalQueue;

typedef struct {
  WebTermios mode;
  unsigned char window[8];
  TerminalQueue input, output;
  /* Record boundaries are independent of current settings and survive short reads. */
  unsigned char end[16384];
  unsigned char line[4096];
  size_t used, slaves;
  unsigned id;
  int master, unlocked, stopped, quoted, opened;
} WebPair;

typedef struct {
  WebPair *pair;
  int master, flags;
} WebPort;

static void web_terminal_close(WebPort *port) {
  WebPair *p = port->pair;
  if (!p) {
    return;
  }
  port->pair = NULL;
  if (port->master) {
    p->master = 0;
  } else {
    p->slaves--;
  }
  if (!p->master && !p->slaves) {
    free(p);
  }
}

static void web_terminal_release(void *value) {
  web_terminal_close(value);
  free(value);
}

static const ZxClass web_terminal_class = {.name = "pseudoterminal",
                                           .finalize = web_terminal_release};

static ZxValue web_terminal_error(ZxRuntime *r, int error) {
  int native;
  switch (error) {
  case 1:
    native = EPERM;
    break;
  case 5:
    native = EIO;
    break;
  case 9:
    native = EBADF;
    break;
  case 11:
    native = EAGAIN;
    break;
  case 12:
    native = ENOMEM;
    break;
  case 25:
    native = ENOTTY;
    break;
  default:
    native = EINVAL;
    break;
  }
  ZxValue values[] = {zx_number(error), text_value(r, strerror(native))};
  return zx_array(r, values, 2);
}

static ZxValue web_terminal_result(ZxRuntime *r, ZxValue value) {
  ZxValue values[] = {zx_number(0), value};
  return zx_array(r, values, 2);
}

static ZxValue web_terminal_open(ZxRuntime *r, WebPort *parent, int flags) {
  static unsigned serial;
  /* Access mode, NOCTTY, APPEND, NONBLOCK, LARGEFILE and CLOEXEC in the image. */
  if (flags & ~(3 | 256 | 1024 | 2048 | 32768 | 524288)) {
    return web_terminal_error(r, 22);
  }
  if (parent && !parent->master) {
    return web_terminal_error(r, 25);
  }
  if (parent && !parent->pair->unlocked) {
    return web_terminal_error(r, 5);
  }
  WebPort *port = calloc(1, sizeof *port);
  if (!port) {
    return web_terminal_error(r, 12);
  }
  port->flags = flags;
  if (parent) {
    port->pair = parent->pair;
    port->pair->slaves++;
    port->pair->opened = 1;
  } else {
    WebPair *p = calloc(1, sizeof *p);
    if (!p) {
      free(port);
      return web_terminal_error(r, 12);
    }
    p->mode = (WebTermios){ICRNL | IXON,
                           OPOST | ONLCR,
                           B38400 | CS8 | CREAD,
                           ISIG | ICANON | ECHO | ECHOE | ECHOK | IEXTEN | WEB_ECHOCTL |
                               WEB_ECHOKE,
                           0,
                           {3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22}};
    p->id = serial++;
    port->pair = p;
    port->master = p->master = 1;
  }
  char name[64];
  snprintf(name, sizeof name, "/dev/pts/%u", port->pair->id);
  ZxValue result[] = {zx_number(0),
                      zx_userdata(r, &web_terminal_class, port, zx_void()),
                      text_value(r, name)};
  return zx_array(r, result, 3);
}

static size_t web_push(TerminalQueue *q, unsigned char c) {
  size_t slot = (q->head + q->size++) % sizeof q->bytes;
  q->bytes[slot] = c;
  return slot;
}

static int web_output(WebPair *p, unsigned char c) {
  int cr = c == '\n' && (p->mode.output & (OPOST | ONLCR)) == (OPOST | ONLCR);
  if (p->output.size + 1 + cr > sizeof p->output.bytes) {
    return 0;
  }
  if (cr) {
    web_push(&p->output, '\r');
  }
  web_push(&p->output, c);
  return 1;
}

static void web_erase(WebPair *p) {
  if (!p->used) {
    return;
  }
  do {
    p->used--;
  } while (p->used && (p->mode.input & IUTF8) && (p->line[p->used] & 0xc0) == 0x80);
  if ((p->mode.local & (ECHO | ECHOE)) == (ECHO | ECHOE)) {
    web_output(p, '\b');
    web_output(p, ' ');
    web_output(p, '\b');
  }
}

static void web_commit_line(WebPair *p, int eof) {
  size_t slot = 0;
  for (size_t i = 0; i < p->used; i++) {
    slot = web_push(&p->input, p->line[i]);
    p->end[slot] = 0;
  }
  if (p->used) {
    p->end[slot] = 1;
  } else if (eof) {
    p->end[web_push(&p->input, 0)] = 2;
  }
  p->used = 0;
}

static int web_input(WebPair *p, unsigned char c) {
  const unsigned char *cc = p->mode.cc;
  unsigned in = p->mode.input, local = p->mode.local;
  int canonical = local & ICANON, quoted = p->quoted;
  if (p->input.size + p->used >= sizeof p->input.bytes) {
    return 0;
  }
  p->quoted = 0;
  if (in & ISTRIP) {
    c &= 127;
  }
  if (!quoted) {
    if (c == '\r' && (in & IGNCR)) {
      return 1;
    }
    if (c == '\r' && (in & ICRNL)) {
      c = '\n';
    } else if (c == '\n' && (in & INLCR)) {
      c = '\r';
    }
    if (c && (in & IXON) && (c == cc[VSTART] || c == cc[VSTOP])) {
      p->stopped = c == cc[VSTOP];
      return 1;
    }
    if (c && (local & ISIG) && (c == cc[VINTR] || c == cc[VQUIT] || c == cc[VSUSP])) {
      if (!(local & NOFLSH)) {
        p->used = p->input.size = p->output.size = 0;
      }
      return 1;
    }
    if (canonical && c) {
      if (c == cc[VERASE]) {
        web_erase(p);
        return 1;
      }
      if (c == cc[VKILL]) {
        while (p->used) {
          web_erase(p);
        }
        return 1;
      }
      if (c == cc[VEOF]) {
        web_commit_line(p, 1);
        return 1;
      }
      if ((local & IEXTEN) && c == cc[VLNEXT]) {
        p->quoted = 1;
        return 1;
      }
      if ((local & IEXTEN) && c == cc[VWERASE]) {
        while (p->used && p->line[p->used - 1] == ' ') {
          web_erase(p);
        }
        while (p->used && p->line[p->used - 1] != ' ') {
          web_erase(p);
        }
        return 1;
      }
    }
  }
  int boundary =
      !quoted &&
      (c == '\n' || (c && (c == cc[VEOL] || ((local & IEXTEN) && c == cc[VEOL2]))));
  if (canonical) {
    if (p->used == sizeof p->line - 1 && !boundary) {
      return 1;
    }
    if (!boundary && p->input.size + p->used + 1 == sizeof p->input.bytes) {
      return 0;
    }
    p->line[p->used++] = c;
    if (boundary) {
      web_commit_line(p, 0);
    }
  } else {
    p->end[web_push(&p->input, c)] = 0;
  }
  if ((local & ECHO) || (canonical && (local & ECHONL) && c == '\n')) {
    if ((local & WEB_ECHOCTL) && (c < 32 || c == 127) && c != '\n' && c != '\t') {
      web_output(p, '^');
      web_output(p, c ^ 64);
    } else {
      web_output(p, c);
    }
  }
  return 1;
}

static ZxValue web_terminal_read(ZxRuntime *r, WebPort *port, int limit) {
  WebPair *p = port->pair;
  TerminalQueue *q = port->master ? &p->output : &p->input;
  if (limit < 0) {
    return web_terminal_error(r, 22);
  }
  if (port->flags & 1) {
    return web_terminal_error(r, 9);
  }
  if (!p->master) {
    return web_terminal_result(r, bytes_value(r, "", 0));
  }
  if (limit && !q->size) {
    if (port->master && p->opened && !p->slaves) {
      return web_terminal_error(r, 5);
    }
    if (port->master || (p->mode.local & ICANON) || p->mode.cc[VMIN]) {
      return web_terminal_error(r, 11);
    }
  }
  char buffer[sizeof q->bytes];
  size_t count = 0;
  while (q->size && count < (size_t)limit) {
    size_t i = q->head;
    q->head = (i + 1) % sizeof q->bytes;
    q->size--;
    if (!port->master && p->end[i] == 2) {
      break;
    }
    buffer[count++] = (char)q->bytes[i];
    if (!port->master && p->end[i] && (p->mode.local & ICANON)) {
      break;
    }
  }
  return web_terminal_result(r, bytes_value(r, buffer, count));
}

static ZxValue web_terminal_write(ZxRuntime *r, WebPort *port, const ZxValue *args,
                                  size_t n) {
  WebPair *p = port->pair;
  if ((port->flags & 3) == 0 || (port->flags & 3) == 3) {
    return web_terminal_error(r, 9);
  }
  size_t length;
  char *data = argument_bytes(r, args, n, 3, &length, "host.terminal");
  size_t i = 0;
  for (; i < length; i++) {
    unsigned char c = (unsigned char)data[i];
    if (port->master ? !web_input(p, c) : (p->stopped || !web_output(p, c))) {
      break;
    }
  }
  free(data);
  if (!i && length) {
    return web_terminal_error(r, 11);
  }
  return web_terminal_result(r, zx_number((double)i));
}

static void web_flush_input(WebPair *p) {
  p->used = p->input.size = 0;
  p->quoted = 0;
}

static ZxValue web_terminal_control(ZxRuntime *r, WebPair *p, int op, int action,
                                    const ZxValue *args, size_t n) {
  void *record = op < 6 ? (void *)&p->mode : (void *)p->window;
  size_t size = op < 6 ? sizeof p->mode : sizeof p->window;
  if (op == 4 || op == 6) {
    return web_terminal_result(r, bytes_value(r, record, size));
  }
  if (op == 5 && (action < 0 || action > 2)) {
    return web_terminal_error(r, 22);
  }
  size_t length;
  char *data = argument_bytes(r, args, n, 3, &length, "host.terminal");
  if (length != size) {
    free(data);
    return web_terminal_error(r, 22);
  }
  if (op == 5) {
    if (action == TCSAFLUSH) {
      web_flush_input(p);
    }
    WebTermios next;
    memcpy(&next, data, size);
    if (!(next.local & ICANON) && p->used) {
      web_commit_line(p, 0);
    }
    if (!(next.input & IXON)) {
      p->stopped = 0;
    }
    /* PTYs use eight data bits and no parity. */
    next.control = (next.control & ~PARENB) | CS8 | CREAD;
    p->mode = next;
  } else {
    memcpy(record, data, size);
  }
  free(data);
  return web_terminal_result(r, zx_number(0));
}

static ZxValue web_terminal(ZxRuntime *r, const ZxValue *args, size_t n) {
  double kind = argument_number(args, n, 0, "host.terminal");
  double value = argument_number(args, n, 2, "host.terminal");
  if (!(kind >= 0 && kind <= 18 && floor(kind) == kind && value >= INT_MIN &&
        value <= INT_MAX && floor(value) == value)) {
    return web_terminal_error(r, 22);
  }
  int op = (int)kind, option = (int)value;
  if (!op) {
    return web_terminal_open(r, NULL, option);
  }
  WebPort *port = zx_userdata_data(args[1], &web_terminal_class);
  if (!port || !port->pair) {
    return web_terminal_error(r, 9);
  }
  WebPair *p = port->pair;
  if (op == 2) {
    web_terminal_close(port);
  } else if (op == 14) {
    return web_terminal_read(r, port, option);
  } else if (op == 18) {
    char name[64];
    snprintf(name, sizeof name, "/dev/pts/%u", p->id);
    return web_terminal_result(r, text_value(r, port->master ? "/dev/ptmx" : name));
  } else if (!p->master) {
    return web_terminal_error(r, 5);
  } else {
    switch (op) {
    case 1:
      return web_terminal_open(r, port, option);
    case 3:
      if (!port->master) {
        return web_terminal_error(r, 22);
      }
      p->unlocked = 1;
      break;
    case 4:
    case 5:
    case 6:
    case 7:
      return web_terminal_control(r, p, op, option, args, n);
    case 8:
    case 11:
      break; /* Bytes are delivered synchronously, without a serial line. */
    case 9:
      if (option < 0 || option > 3) {
        return web_terminal_error(r, 22);
      }
      if (option < 2) {
        p->stopped = !option;
      } else {
        unsigned char c = p->mode.cc[option == TCIOFF ? VSTOP : VSTART];
        if (c && !web_output(p, c)) {
          return web_terminal_error(r, 11);
        }
      }
      break;
    case 10:
      if (option < 0 || option > 2) {
        return web_terminal_error(r, 22);
      }
      if (option != 1) {
        if (port->master) {
          p->output.size = 0;
        } else {
          web_flush_input(p);
        }
      }
      break;
    case 12:
    case 13:
      /* There is no controlling session in the browser. */
      if (op == 13 || !port->master) {
        return web_terminal_error(r, 25);
      }
      break;
    case 15:
      return web_terminal_write(r, port, args, n);
    case 16:
      port->flags = (port->flags & 3) | (option & (1024 | 2048));
      break;
    case 17:
      return web_terminal_error(r, 1);
    }
  }
  return web_terminal_result(r, zx_number(0));
}
#endif
