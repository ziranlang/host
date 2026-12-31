#ifndef ZIRAN_HOST_TERMINALS_H
#define ZIRAN_HOST_TERMINALS_H
#ifdef __EMSCRIPTEN__
#include "web-terminal.h"
#endif
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>

/* Only a private master or its peer may cross this boundary. The C adapter
 * never supplies an OS descriptor or a host path. Opening never acquires a
 * controlling terminal. Only an explicit request on a private slave can. */
typedef struct {
  int fd, master;
  char peer[64];
} HostTerminal;

static void release_terminal(void *payload) {
  HostTerminal *port = payload;
  if (port->fd >= 0) {
    close(port->fd);
  }
  free(port);
}

static const ZxClass terminal_class = {.name = "pseudoterminal",
                                       .finalize = release_terminal};

static ZxValue terminal_open(ZxRuntime *r, HostTerminal *master, int flags) {
  if (master && !master->master) {
    errno = ENOTTY;
    return failure(r);
  }
  if (flags &
      ~(O_ACCMODE | O_NONBLOCK | O_NOCTTY | O_CLOEXEC | O_APPEND | O_LARGEFILE)) {
    errno = EINVAL;
    return failure(r);
  }
  HostTerminal *port = calloc(1, sizeof *port);
  if (!port) {
    return failure(r);
  }
  port->master = !master;
  port->fd = open(master ? master->peer : "/dev/ptmx", flags | O_CLOEXEC | O_NOCTTY);
  if (port->fd < 0) {
    goto fail;
  }
  if (master) {
    memcpy(port->peer, master->peer, sizeof port->peer);
  } else {
    unsigned id = 0;
    if (ioctl(port->fd, TIOCGPTN, &id)) {
      goto fail;
    }
    snprintf(port->peer, sizeof port->peer, "/dev/pts/%u", id);
  }
  ZxValue result[] = {zx_number(0), zx_userdata(r, &terminal_class, port, zx_void()),
                      text_value(r, port->peer)};
  return zx_array(r, result, 3);
fail: {
  int error = errno;
  release_terminal(port);
  errno = error;
  return failure(r);
}
}

static ZxValue terminal_reply(ZxRuntime *r, int result) {
  if (result < 0) {
    return failure(r);
  }
  ZxValue values[] = {zx_number(0), zx_number(result)};
  return zx_array(r, values, 2);
}

/* Linux TCGETS and TCSETS use the kernel layout: four flag words, line
 * discipline and 19 control bytes. The host's libc struct termios can have
 * extra fields. Keep them out of the Android view. */
static ZxValue terminal_control(ZxRuntime *r, int fd, int op, int option,
                                const ZxValue *args, size_t n) {
  union {
    uint32_t words[9];
    struct winsize window;
  } data = {0};

  size_t size = op < 6 ? sizeof data.words : sizeof data.window;
  if (op == 4 || op == 6) {
    if (op == 4) {
      /* libc can report input speed bits absent from raw TCGETS. Pack
       * only the fields present in the image's Linux termios layout. */
      struct termios attr;
      if (tcgetattr(fd, &attr) < 0) {
        return failure(r);
      }
      data.words[0] = attr.c_iflag;
      data.words[1] = attr.c_oflag;
      data.words[2] = attr.c_cflag;
      data.words[3] = attr.c_lflag;
      unsigned char *tail = (unsigned char *)&data + 4 * sizeof(uint32_t);
      tail[0] = attr.c_line;
      memcpy(tail + 1, attr.c_cc, 19);
    } else if (ioctl(fd, TIOCGWINSZ, &data) < 0) {
      return failure(r);
    }
    ZxValue result[] = {zx_number(0), bytes_value(r, (const char *)&data, size)};
    return zx_array(r, result, 2);
  }
  int request = TIOCSWINSZ;
  if (op == 5) {
    if (option < TCSANOW || option > TCSAFLUSH) {
      errno = EINVAL;
      return failure(r);
    }
    request = option == TCSANOW ? TCSETS : option == TCSADRAIN ? TCSETSW : TCSETSF;
  }
  size_t length = 0;
  char *bytes = argument_bytes(r, args, n, 3, &length, "host.terminal");
  if (length != size) {
    free(bytes);
    errno = EINVAL;
    return failure(r);
  }
  memcpy(&data, bytes, size);
  free(bytes);
  return terminal_reply(r, ioctl(fd, request, &data));
}

static ZxValue terminal_io(ZxRuntime *r, int fd, int op, int value, const ZxValue *args,
                           size_t n) {
  if (op == 14) {
    if (value < 0) {
      errno = EINVAL;
      return failure(r);
    }
    char *buffer = malloc(value ? (size_t)value : 1);
    if (!buffer) {
      return failure(r);
    }
    ssize_t count = read(fd, buffer, (size_t)value);
    if (count < 0) {
      int error = errno;
      free(buffer);
      errno = error;
      return failure(r);
    }
    ZxValue result[] = {zx_number(0), bytes_value(r, buffer, (size_t)count)};
    free(buffer);
    return zx_array(r, result, 2);
  }
  size_t length;
  char *bytes = argument_bytes(r, args, n, 3, &length, "host.terminal");
  if (length > INT_MAX) {
    free(bytes);
    errno = EINVAL;
    return failure(r);
  }
  ssize_t count = write(fd, bytes, length);
  int error = errno;
  free(bytes);
  errno = error;
  return terminal_reply(r, (int)count);
}
#endif

static ZxValue host_terminal(ZxRuntime *r, ZxValue self, const ZxValue *args,
                             size_t n) {
  (void)self;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  double kind = argument_number(args, n, 0, "host.terminal");
  double value = argument_number(args, n, 2, "host.terminal");
  if (!(kind >= 0 && kind <= 18 && floor(kind) == kind && value >= INT_MIN &&
        value <= INT_MAX && floor(value) == value)) {
    errno = EINVAL;
    return failure(r);
  }
  int op = (int)kind, option = (int)value;
  if (op == 0) {
    return terminal_open(r, NULL, option);
  }
  HostTerminal *port = zx_userdata_data(args[1], &terminal_class);
  if (!port || port->fd < 0) {
    errno = EBADF;
    return failure(r);
  }
  int fd = port->fd, zero = 0;
  switch (op) {
  case 1:
    return terminal_open(r, port, option);
  case 2:
    port->fd = -1;
    return terminal_reply(r, close(fd));
  case 3:
    return terminal_reply(r, ioctl(fd, TIOCSPTLCK, &zero));
  case 4:
  case 5:
  case 6:
  case 7:
    return terminal_control(r, fd, op, option, args, n);
  case 8:
    return terminal_reply(r, tcdrain(fd));
  case 9:
    return terminal_reply(r, tcflow(fd, option));
  case 10:
    return terminal_reply(r, tcflush(fd, option));
  case 11:
    return terminal_reply(r, tcsendbreak(fd, option));
  case 12:
    return terminal_reply(r, tcgetpgrp(fd));
  case 13: {
    pid_t session = 0;
    return terminal_reply(r, ioctl(fd, TIOCGSID, &session) < 0 ? -1 : session);
  }
  case 14:
  case 15:
    return terminal_io(r, fd, op, option, args, n);
  case 16:
    return terminal_reply(r, fcntl(fd, F_SETFL, option & (O_NONBLOCK | O_APPEND)));
  case 17:
    /* Never let even a privileged runner steal another session's terminal. */
    if (port->master || option != 0) {
      errno = EPERM;
      return failure(r);
    }
    return terminal_reply(r, ioctl(fd, TIOCSCTTY, 0));
  case 18: {
    char name[PATH_MAX];
    int error = ttyname_r(fd, name, sizeof name);
    if (error) {
      errno = error;
      return failure(r);
    }
    ZxValue result[] = {zx_number(0), text_value(r, name)};
    return zx_array(r, result, 2);
  }
  }
  errno = EINVAL;
#elif defined(__EMSCRIPTEN__)
  return web_terminal(r, args, n);
#else
  (void)args;
  (void)n;
  errno = ENOSYS;
#endif
  return failure(r);
}
#endif
