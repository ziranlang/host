/* The C library's process services as explicit host natives: environment,
 * commands, process exit, locale, file names and buffered streams. Values
 * cross as numbers, booleans and byte strings; a failed operation returns
 * [errno, strerror text]. Language adapters own argument rules, defaults,
 * result conventions and messages. Guests are never granted these natives. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1
#endif
#include "zx/runtime.h"
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef _WIN32
#include "platform/windows/host.h"
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>

/* A Wasm embedder must supply process execution explicitly. The browser
   has no shell. Captured bytes stay in the module's own filesystem. */
EM_JS(int, host_process,
      (const char *command, const char *path, const char *input, size_t length), {
        const run = Module.zxHostProcess;
        if (!command) {
          return run ? 1 : 0;
        }
        if (!run) {
          return -1;
        }
        const result = run(UTF8ToString(command), Boolean(path),
                           input ? HEAPU8.slice(input, input + length) : undefined);
        if (result.status >= 0 && path && result.output) {
          FS.writeFile(UTF8ToString(path), result.output);
        }
        return result.status;
      });

static FILE *process_open(const char *command, const char *mode, int *status) {
  if (strcmp(mode, "r") && strcmp(mode, "w")) {
    errno = EINVAL;
    return NULL;
  }
  if (!host_process(NULL, NULL, NULL, 0)) {
    errno = ENOSYS;
    return NULL;
  }
  if (*mode == 'w') {
    return tmpfile();
  }
  char path[] = "/tmp/lua_pipe_XXXXXX";
  int fd = mkstemp(path);
  if (fd < 0) {
    return NULL;
  }
  close(fd);
  *status = host_process(command, path, NULL, 0);
  FILE *stream = *status < 0 ? NULL : fopen(path, "rb");
  int error = *status < 0 ? EIO : errno;
  unlink(path);
  errno = error;
  return stream;
}

static int process_close(FILE *stream, const char *command, const char *mode,
                         int status) {
  if (*mode == 'r') {
    return fclose(stream) == 0 ? status : -1;
  }
  long length = ftell(stream);
  if (length < 0 || fseek(stream, 0, SEEK_SET) != 0) {
    int error = errno;
    fclose(stream);
    errno = error;
    return -1;
  }
  char *input = malloc(length ? (size_t)length : 1);
  if (!input) {
    fclose(stream);
    errno = ENOMEM;
    return -1;
  }
  size_t count = fread(input, 1, (size_t)length, stream);
  int closed = fclose(stream);
  status = count == (size_t)length && closed == 0
               ? host_process(command, NULL, input, count)
               : -1;
  free(input);
  if (status < 0) {
    errno = EIO;
  }
  return status;
}

static int process_system(const char *command) {
  return host_process(command, NULL, NULL, 0);
}
#else
static FILE *process_open(const char *command, const char *mode, int *status) {
  *status = 0;
#ifdef _WIN32
  return _popen(command, mode);
#else
  return popen(command, mode);
#endif
}

static int process_close(FILE *stream, const char *command, const char *mode,
                         int status) {
  (void)command;
  (void)mode;
  (void)status;
#ifdef _WIN32
  return _pclose(stream);
#else
  return pclose(stream);
#endif
}

static int process_system(const char *command) {
  return system(command);
}
#endif

/* Byte strings ------------------------------------------------------------*/

/* The runtime's public byte-string constructor still carries its historical
   name; the value is a plain byte string. */
static ZxValue bytes_value(ZxRuntime *r, const char *bytes, size_t length) {
  return zx_byte_string(r, bytes, length);
}

static ZxValue text_value(ZxRuntime *r, const char *text) {
  return bytes_value(r, text, strlen(text));
}

/* The argument's bytes as a NUL-terminated copy: byte strings keep their
   units, text strings encode as UTF-8. */
static char *argument_bytes(ZxRuntime *r, const ZxValue *args, size_t n, size_t index,
                            size_t *length, const char *function) {
  if (index >= n || args[index].type != ZX_STRING) {
    zx_error("%s requires a string argument %zu", function, index + 1);
  }
  return zx_to_utf8_bytes(r, args[index], length);
}

static double argument_number(const ZxValue *args, size_t n, size_t index,
                              const char *function) {
  if (index >= n || args[index].type != ZX_NUMBER) {
    zx_error("%s requires a number argument %zu", function, index + 1);
  }
  return args[index].number;
}

/* The exclusive upper bound of size_t as an exact double: 2^64 or 2^32.
   (double)SIZE_MAX rounds up to 2^64 itself, so it cannot be the bound. */
static double size_bound(void) {
  return ldexp(1.0, (int)(sizeof(size_t) * CHAR_BIT));
}

/* A whole number in long long's range [-2^63, 2^63), whose conversion is
   defined; anything else, NaN and infinities included, is not. */
static int whole_long_long(double value) {
  return value >= -0x1p63 && value < 0x1p63 && value == floor(value);
}

/* [errno, strerror text] for the error current at the call. */
static ZxValue failure(ZxRuntime *r) {
  int code = errno;
  int image_code = code;
#ifdef __EMSCRIPTEN__
  /* C images use the Linux errno table. Emscripten assigns 52 to ENOSYS,
   * which would describe an invalid exchange to the image. */
  if (code == ENOSYS) {
    image_code = 38;
  }
#endif
  ZxValue values[] = {zx_number(image_code), text_value(r, strerror(code))};
  return zx_array(r, values, 2);
}

/* Streams -----------------------------------------------------------------*/

/* Stream ownership stays separate from reachability: the standard streams
   are never closed, and any other open stream closes when its value is
   collected. */
typedef struct {
  FILE *stream;
  int standard;
  int pipe;
  int status;
  char *command;
  char mode[2];
} HostStream;

static int close_stream(HostStream *file) {
  FILE *stream = file->stream;
  file->stream = NULL;
  if (file->pipe) {
    return process_close(stream, file->command, file->mode, file->status);
  }
  return fclose(stream);
}

static void finalize(void *data) {
  HostStream *file = data;
  if (file->stream && !file->standard) {
    close_stream(file);
  }
  free(file->command);
  free(file);
}

static const ZxClass stream_class = {.name = "FILE*", .finalize = finalize};

static ZxValue new_stream(ZxRuntime *r, FILE *stream, int standard) {
  HostStream *file = calloc(1, sizeof *file);
  if (!file) {
    if (!standard) {
      fclose(stream);
    }
    zx_error("out of memory");
  }
  file->stream = stream;
  file->standard = standard;
  return zx_userdata(r, &stream_class, file, zx_void());
}

/* An open stream argument; closed and foreign values are an error here,
   because adapters check them first and own those messages. */
static HostStream *open_stream(const ZxValue *args, size_t n, const char *function) {
  HostStream *file = n ? zx_userdata_data(args[0], &stream_class) : NULL;
  if (!file || !file->stream) {
    zx_error("%s requires an open host stream", function);
  }
  return file;
}

static ZxValue host_stream(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  double index = argument_number(args, n, 0, "host.stream");
  FILE *stream = index == 0 ? stdin : index == 1 ? stdout : index == 2 ? stderr : NULL;
  if (!stream) {
    zx_error("host.stream takes 0, 1 or 2");
  }
  return new_stream(r, stream, 1);
}

/* [open, standard, address] for a host stream, or nothing for any other
   value. The address identifies the C stream while it is open. */
static ZxValue host_stream_info(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                size_t n) {
  (void)self;
  HostStream *file = n ? zx_userdata_data(args[0], &stream_class) : NULL;
  if (!file) {
    return zx_void();
  }
  ZxValue values[] = {zx_boolean(file->stream != NULL), zx_boolean(file->standard),
                      zx_number((double)(uintptr_t)file->stream)};
  return zx_array(r, values, 3);
}

static ZxValue host_fopen(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  char *name = argument_bytes(r, args, n, 0, NULL, "host.fopen");
  char *mode = argument_bytes(r, args, n, 1, NULL, "host.fopen");
  FILE *stream = fopen(name, mode);
  ZxValue result = stream ? new_stream(r, stream, 0) : failure(r);
  free(mode);
  free(name);
  return result;
}

static ZxValue host_tmpfile(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  (void)args;
  (void)n;
  FILE *stream = tmpfile();
  return stream ? new_stream(r, stream, 0) : failure(r);
}

static ZxValue host_popen(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  char *command = argument_bytes(r, args, n, 0, NULL, "host.popen");
  char *mode = argument_bytes(r, args, n, 1, NULL, "host.popen");
  int status = 0;
  FILE *stream = process_open(command, mode, &status);
  if (!stream) {
    ZxValue result = failure(r);
    free(command);
    free(mode);
    return result;
  }
  ZxValue value = new_stream(r, stream, 0);
  HostStream *file = zx_userdata_data(value, &stream_class);
  file->pipe = 1;
  file->command = command;
  file->mode[0] = mode[0];
  file->status = status;
  free(mode);
  return value;
}

/* Closing a pipe succeeds unless its cleanup failed, whatever the child's
   exit status. Standard streams stay open. */
static ZxValue host_fclose(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  HostStream *file = open_stream(args, n, "host.fclose");
  if (file->standard) {
    zx_error("host.fclose cannot close a standard stream");
  }
  int pipe = file->pipe;
  int status = close_stream(file);
  return (pipe ? status != -1 : status == 0) ? zx_boolean(1) : failure(r);
}

static ZxValue host_fflush(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  HostStream *file = open_stream(args, n, "host.fflush");
  return fflush(file->stream) == 0 ? zx_boolean(1) : failure(r);
}

/* Writes a byte string. Standard output follows the embedding host's
   writer when it has one. */
static ZxValue host_fwrite(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  HostStream *file = open_stream(args, n, "host.fwrite");
  size_t length;
  char *bytes = argument_bytes(r, args, n, 1, &length, "host.fwrite");
  int ok;
  if (file->stream == stdout && r->write) {
    r->write(r->host, bytes, length);
    ok = 1;
  } else {
    ok = fwrite(bytes, 1, length, file->stream) == length;
  }
  free(bytes);
  return ok ? zx_boolean(1) : failure(r);
}

/* File positions are 64-bit where the C library offers it, as LuaJIT's
   seek uses: _fseeki64 on Windows, whose long is 32-bit, and fseeko
   elsewhere, whose off_t is 64-bit on every 64-bit target. */
#ifdef _WIN32
typedef long long HostOffset;
#define host_seek _fseeki64
#define host_tell _ftelli64
#else
typedef off_t HostOffset;
#define host_seek fseeko
#define host_tell ftello
#endif

/* origin 0, 1 or 2 is SEEK_SET, SEEK_CUR or SEEK_END. The offset must fit
   the position type: [-2^63, 2^63) where it is 64-bit. */
static ZxValue host_fseek(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  HostStream *file = open_stream(args, n, "host.fseek");
  double origin = argument_number(args, n, 1, "host.fseek");
  double offset = argument_number(args, n, 2, "host.fseek");
  int whence = origin == 0   ? SEEK_SET
               : origin == 1 ? SEEK_CUR
               : origin == 2 ? SEEK_END
                             : -1;
  double bound = ldexp(1.0, (int)(sizeof(HostOffset) * CHAR_BIT) - 1);
  if (whence < 0 || !isfinite(offset) || offset < -bound || offset >= bound) {
    zx_error("host.fseek takes an origin and an offset in range");
  }
  if (host_seek(file->stream, (HostOffset)offset, whence)) {
    return failure(r);
  }
  HostOffset position = host_tell(file->stream);
  return position < 0 ? failure(r) : zx_number((double)position);
}

/* mode 0, 1 or 2 is _IONBF, _IOFBF or _IOLBF. The size is a whole number
   in long long's range and converts to size_t as C converts a long long,
   so a negative size wraps around. The buffer is always the C library's
   own, which may ignore the size. */
static ZxValue host_setvbuf(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  HostStream *file = open_stream(args, n, "host.setvbuf");
  double mode = argument_number(args, n, 1, "host.setvbuf");
  double size = argument_number(args, n, 2, "host.setvbuf");
  int buffering = mode == 0 ? _IONBF : mode == 1 ? _IOFBF : mode == 2 ? _IOLBF : -1;
  if (buffering < 0) {
    zx_error("host.setvbuf takes mode 0, 1 or 2");
  }
  if (!whole_long_long(size)) {
    zx_error("host.setvbuf takes a whole size from -2^63 below 2^63");
  }
  size_t bytes = (size_t)(long long)size;
#ifdef _WIN32
  /* The Microsoft C library rejects such a size through its invalid
     parameter handler; report it as C's EINVAL instead. */
  if (buffering != _IONBF && (bytes < 2 || bytes > INT_MAX)) {
    errno = EINVAL;
    return failure(r);
  }
#endif
  return setvbuf(file->stream, NULL, buffering, bytes) == 0 ? zx_boolean(1)
                                                            : failure(r);
}

/* Reads up to LIMIT bytes, or to a newline that is consumed and kept only
   when LINE is 2. Grows only as data arrives. Returns the bytes, nothing for
   end of file before any byte, or the error. A zero limit reads nothing. */
static ZxValue read_bytes(ZxRuntime *r, FILE *stream, size_t limit, int line) {
  clearerr(stream);
  if (!limit) {
    return bytes_value(r, "", 0);
  }
  char *bytes = NULL;
  size_t used = 0, capacity = 0;
  int character = EOF;
  while (used < limit) {
    character = fgetc(stream);
    if (character == EOF || (line == 1 && character == '\n')) {
      break;
    }
    if (used == capacity) {
      size_t next = capacity ? capacity * 2 : 256;
      char *grown = next < capacity ? NULL : realloc(bytes, next);
      if (!grown) {
        free(bytes);
        zx_error("out of memory");
      }
      bytes = grown;
      capacity = next;
    }
    bytes[used++] = (char)character;
    if (line == 2 && character == '\n') {
      break;
    }
  }
  ZxValue value;
  if (ferror(stream)) {
    value = failure(r);
  } else if (!used && character == EOF) {
    value = zx_void();
  } else {
    value = bytes_value(r, bytes ? bytes : "", used);
  }
  free(bytes);
  return value;
}

/* host.fread(stream, count): up to count bytes, or nothing at end of file.
   The count is a whole number from 0, or infinity for no limit. A count
   beyond size_t asks for more than any read can return, so it reads to
   the end like infinity does. */
static ZxValue host_fread(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  HostStream *file = open_stream(args, n, "host.fread");
  double count = argument_number(args, n, 1, "host.fread");
  if (!(count >= 0 && (count == INFINITY || count == floor(count)))) {
    zx_error("host.fread takes a whole count from 0, or infinity");
  }
  size_t limit = count < size_bound() ? (size_t)count : SIZE_MAX;
  return read_bytes(r, file->stream, limit, 0);
}

/* One line, or nothing at end of file. The newline is dropped, or kept
   when the second argument is true. */
static ZxValue host_fgets(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  HostStream *file = open_stream(args, n, "host.fgets");
  int keep = n > 1 && args[1].type == ZX_BOOLEAN && args[1].number;
  return read_bytes(r, file->stream, SIZE_MAX, keep ? 2 : 1);
}

/* fscanf("%lf"): the number, or nothing when none could be read. */
static ZxValue host_fscanf(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  HostStream *file = open_stream(args, n, "host.fscanf");
  clearerr(file->stream);
  double number;
  if (fscanf(file->stream, "%lf", &number) == 1) {
    return zx_number(number);
  }
  return ferror(file->stream) ? failure(r) : zx_void();
}

/* Whether another byte follows, leaving it unread. */
static ZxValue host_fpeek(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  HostStream *file = open_stream(args, n, "host.fpeek");
  clearerr(file->stream);
  int c = fgetc(file->stream);
  if (c != EOF) {
    ungetc(c, file->stream);
    return zx_boolean(1);
  }
  return ferror(file->stream) ? failure(r) : zx_boolean(0);
}

/* Files, environment and process -----------------------------------------*/

#include "interfaces.h"
/* Overlapping pipe-to-file writes depend on the kernel's page copy routine,
 * including alignment and transfer length. Use one private source page at
 * a time. No image file name or descriptor crosses the host boundary. */
#if defined(__linux__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
#include <fcntl.h>
#include <sys/mman.h>

static int splice_page(char *data, size_t *length, size_t offset, size_t gap) {
  long page = sysconf(_SC_PAGESIZE);
  if (page <= 0) {
    errno = EINVAL;
    return -1;
  }
  offset %= (size_t)page;
  if (*length > (size_t)page - offset) {
    *length = (size_t)page - offset;
  }
  if (gap >= *length) {
    return 0;
  }
  int fd = memfd_create("splice", MFD_CLOEXEC);
  if (fd < 0) {
    return -1;
  }
  int ends[2];
  if (pipe2(ends, O_CLOEXEC) < 0) {
    int error = errno;
    close(fd);
    errno = error;
    return -1;
  }
  loff_t source = offset, dest = offset + gap;
  ssize_t count = (ssize_t)*length;
  errno = 0;
  int ok = pwrite(fd, data, *length, source) == count &&
           splice(fd, &source, ends[1], NULL, *length, 0) == count &&
           splice(ends[0], NULL, fd, &dest, *length, 0) == count &&
           pread(fd, data, *length, offset + gap) == count;
  int error = errno;
  close(ends[0]);
  close(ends[1]);
  close(fd);
  if (!ok) {
    errno = error ? error : EIO;
    return -1;
  }
  return 0;
}
#endif

static ZxValue host_splice_overlap(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                   size_t n) {
  (void)self;
  double offset = argument_number(args, n, 0, "host.spliceOverlap");
  double gap = argument_number(args, n, 1, "host.spliceOverlap");
  size_t length;
  char *data = argument_bytes(r, args, n, 2, &length, "host.spliceOverlap");
  if (!(offset >= 0 && offset < size_bound() && floor(offset) == offset && gap > 0 &&
        gap < length && floor(gap) == gap && length <= 65536)) {
    free(data);
    errno = EINVAL;
    return failure(r);
  }
#if defined(__linux__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
  if (splice_page(data, &length, (size_t)offset, (size_t)gap) < 0) {
    int error = errno;
    free(data);
    errno = error;
    return failure(r);
  }
#else
  /* The portable file table copies the nonoverlapping prefix, then
   * reads the next portion from the modified inode. */
  length = (size_t)gap;
#endif
  ZxValue values[] = {zx_number(0), bytes_value(r, data, length)};
  free(data);
  return zx_array(r, values, 2);
}

#include "terminals.h"

#include "process_info.h"

/* Snapshot identifiers at the point of use. Group membership and saved
 * IDs belong to the host and must never be inferred from each other. */
static ZxValue host_identity(ZxRuntime *r, ZxValue self, const ZxValue *args,
                             size_t n) {
  (void)self;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  double kind = argument_number(args, n, 0, "host.identity");
  ZxValue values[4] = {zx_number(0)};
  if (kind == 0) {
    long tid = syscall(SYS_gettid);
    if (tid < 0) {
      return failure(r);
    }
    values[1] = zx_number(getpid());
    values[2] = zx_number(getppid());
    values[3] = zx_number(tid);
  } else if (kind == 1) {
    uid_t real, effective, saved;
    if (getresuid(&real, &effective, &saved)) {
      return failure(r);
    }
    values[1] = zx_number(real);
    values[2] = zx_number(effective);
    values[3] = zx_number(saved);
  } else if (kind == 2) {
    gid_t real, effective, saved;
    if (getresgid(&real, &effective, &saved)) {
      return failure(r);
    }
    values[1] = zx_number(real);
    values[2] = zx_number(effective);
    values[3] = zx_number(saved);
  } else if (kind == 3 || kind == 4) {
    double pid = argument_number(args, n, 1, "host.identity");
    if (!(pid >= INT32_MIN && pid <= INT32_MAX && floor(pid) == pid)) {
      errno = EINVAL;
      return failure(r);
    }
    pid_t id = kind == 3 ? getpgid((pid_t)pid) : getsid((pid_t)pid);
    if (id < 0) {
      return failure(r);
    }
    values[1] = zx_number(id);
    return zx_array(r, values, 2);
  } else if (kind == 6) {
    pid_t session = setsid();
    if (session < 0) {
      return failure(r);
    }
    values[1] = zx_number(session);
    return zx_array(r, values, 2);
  } else if (kind == 11) {
    /* The image may move itself, never another process. The kernel checks
     * group membership against the caller's session. */
    double group = argument_number(args, n, 1, "host.identity");
    if (!(group >= 0 && group <= INT32_MAX && floor(group) == group)) {
      errno = EINVAL;
      return failure(r);
    }
    if (setpgid(0, (pid_t)group)) {
      return failure(r);
    }
    values[1] = zx_number(0);
    return zx_array(r, values, 2);
  } else if (kind == 7 || kind == 8 || kind == 9 || kind == 10) {
    /* Only calling-process controls. Never forward a guest opcode or pointer. */
    int result;
    if (kind == 7 || kind == 9) {
      double value = argument_number(args, n, 1, "host.identity");
      if (!(value >= 0 && value <= INT32_MAX && floor(value) == value)) {
        errno = EINVAL;
        return failure(r);
      }
      result = prctl(kind == 7 ? PR_SET_PDEATHSIG : PR_SET_DUMPABLE,
                     (unsigned long)value, 0UL, 0UL, 0UL);
    } else if (kind == 8) {
      int signal_number;
      if (prctl(PR_GET_PDEATHSIG, &signal_number, 0UL, 0UL, 0UL) < 0) {
        return failure(r);
      }
      result = signal_number;
    } else {
      result = prctl(PR_GET_DUMPABLE, 0UL, 0UL, 0UL, 0UL);
    }
    if (result < 0) {
      return failure(r);
    }
    values[1] = zx_number(result);
    return zx_array(r, values, 2);
  } else if (kind == 5) {
    int count = getgroups(0, NULL);
    if (count < 0) {
      return failure(r);
    }
    if (!count) {
      return zx_array(r, values, 1);
    }
    gid_t *groups = calloc((size_t)count, sizeof *groups);
    if (!groups) {
      return failure(r);
    }
    count = getgroups(count, groups);
    if (count < 0) {
      int error = errno;
      free(groups);
      errno = error;
      return failure(r);
    }
    ZxValue result = zx_array(r, values, 1);
    for (int i = 0; i < count; i++) {
      zx_array_push(r, result, zx_number(groups[i]));
    }
    free(groups);
    return result;
  } else {
    errno = EINVAL;
    return failure(r);
  }
  return zx_array(r, values, 4);
#else
  (void)args;
  (void)n;
  errno = ENOSYS;
  return failure(r);
#endif
}

static ZxValue host_remove(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  char *name = argument_bytes(r, args, n, 0, NULL, "host.remove");
  ZxValue result = remove(name) == 0 ? zx_boolean(1) : failure(r);
  free(name);
  return result;
}

static ZxValue host_rename(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  char *from = argument_bytes(r, args, n, 0, NULL, "host.rename");
  char *to = argument_bytes(r, args, n, 1, NULL, "host.rename");
  ZxValue result = rename(from, to) == 0 ? zx_boolean(1) : failure(r);
  free(from);
  free(to);
  return result;
}

/* A new empty temporary file's name, or nothing. */
static ZxValue host_tmpnam(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  (void)args;
  (void)n;
#ifdef _WIN32
  WCHAR directory[MAX_PATH], temporary[MAX_PATH];
  DWORD length = GetTempPathW(MAX_PATH, directory);
  if (!length || length >= MAX_PATH ||
      !GetTempFileNameW(directory, L"zx", 0, temporary)) {
    return zx_void();
  }
  char *name = zx_windows_utf8(temporary);
  if (!name) {
    DeleteFileW(temporary);
    return zx_void();
  }
  ZxValue result = text_value(r, name);
  free(name);
  return result;
#else
  char name[] = "/tmp/lua_XXXXXX";
  int fd = mkstemp(name);
  if (fd < 0) {
    return zx_void();
  }
  close(fd);
  return text_value(r, name);
#endif
}

static ZxValue host_getenv(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  char *name = argument_bytes(r, args, n, 0, NULL, "host.getenv");
  const char *value = getenv(name);
  free(name);
  return value ? text_value(r, value) : zx_void();
}

/* system(command), or whether a command processor exists without one.
   Standard output is flushed first so the command's output follows it. */
static ZxValue host_system(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  char *command = n && args[0].type != ZX_VOID && args[0].type != ZX_NULL
                      ? argument_bytes(r, args, n, 0, NULL, "host.system")
                      : NULL;
  fflush(stdout);
  int status = process_system(command);
  free(command);
  return zx_number(status);
}

static ZxValue host_exit(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)r;
  (void)self;
  double status = argument_number(args, n, 0, "host.exit");
  if (!(status >= INT_MIN && status <= INT_MAX)) {
    zx_error("host.exit takes an int status");
  }
  fflush(stdout);
  zx_exit((int)status);
}

/* localtime: [year, month 1-12, day, hour, minute, second, isdst (1, 0 or
   -1 when the C library does not know), seconds east of UTC, zone
   abbreviation], or nothing when C cannot represent the time. */
static ZxValue host_localtime(ZxRuntime *r, ZxValue self, const ZxValue *args,
                              size_t n) {
  (void)self;
  double seconds = argument_number(args, n, 0, "host.localtime");
  if (!(seconds >= -9.2e18 && seconds <= 9.2e18) ||
      (sizeof(time_t) < 8 && (seconds < -2147483648.0 || seconds >= 2147483648.0))) {
    return zx_void();
  }
  time_t whole = (time_t)seconds;
  struct tm local;
#ifdef _WIN32
  if (localtime_s(&local, &whole)) {
    return zx_void();
  }
#else
  if (!localtime_r(&whole, &local)) {
    return zx_void();
  }
#endif
  double east;
#if defined(_WIN32) || defined(__EMSCRIPTEN__)
  struct tm utc;
#ifdef _WIN32
  if (gmtime_s(&utc, &whole)) {
    return zx_void();
  }
#else
  if (!gmtime_r(&whole, &utc)) {
    return zx_void();
  }
#endif
  int days = local.tm_year == utc.tm_year  ? local.tm_yday - utc.tm_yday
             : local.tm_year > utc.tm_year ? 1
                                           : -1;
  east = days * 86400.0 + (local.tm_hour - utc.tm_hour) * 3600.0 +
         (local.tm_min - utc.tm_min) * 60.0 + local.tm_sec - utc.tm_sec;
#else
  east = (double)local.tm_gmtoff;
#endif
  char zone[64];
  if (!strftime(zone, sizeof zone, "%Z", &local)) {
    zone[0] = 0;
  }
  ZxValue values[] = {zx_number(local.tm_year + 1900.0),
                      zx_number(local.tm_mon + 1),
                      zx_number(local.tm_mday),
                      zx_number(local.tm_hour),
                      zx_number(local.tm_min),
                      zx_number(local.tm_sec),
                      zx_number(local.tm_isdst > 0    ? 1
                                : local.tm_isdst == 0 ? 0
                                                      : -1),
                      zx_number(east),
                      text_value(r, zone)};
  return zx_array(r, values, 9);
}

/* setlocale for a category named like its LC_ constant ("all", "collate",
   "ctype", "monetary", "numeric", "time"); nothing as the locale queries.
   Returns the locale name, or nothing when the request fails. */
static ZxValue host_setlocale(ZxRuntime *r, ZxValue self, const ZxValue *args,
                              size_t n) {
  (void)self;

  static const struct {
    const char *name;
    int category;
  } categories[] = {{"all", LC_ALL},         {"collate", LC_COLLATE},
                    {"ctype", LC_CTYPE},     {"monetary", LC_MONETARY},
                    {"numeric", LC_NUMERIC}, {"time", LC_TIME}};

  char *name = argument_bytes(r, args, n, 0, NULL, "host.setlocale");
  int category = -1;
  for (size_t i = 0; i < sizeof categories / sizeof categories[0]; i++) {
    if (!strcmp(name, categories[i].name)) {
      category = categories[i].category;
      break;
    }
  }
  free(name);
  if (category < 0) {
    zx_error("host.setlocale takes a locale category name");
  }
  char *locale = n > 1 && args[1].type == ZX_STRING
                     ? argument_bytes(r, args, n, 1, NULL, "host.setlocale")
                     : NULL;
  const char *result = setlocale(category, locale);
  free(locale);
  return result ? text_value(r, result) : zx_void();
}

static const struct {
  const char *name;
  ZxNative function;
} clib_natives[] = {{"host.identity", host_identity},
                    {"host.interfaces", host_interfaces},
                    {"host.terminal", host_terminal},
                    {"host.spliceOverlap", host_splice_overlap},
                    {"host.clockTimer", host_clock_timer},
                    {"host.machine", host_machine},
                    {"host.scheduler", host_scheduler},
                    {"host.resources", host_resources},
                    {"host.stream", host_stream},
                    {"host.stream_info", host_stream_info},
                    {"host.fopen", host_fopen},
                    {"host.tmpfile", host_tmpfile},
                    {"host.popen", host_popen},
                    {"host.fclose", host_fclose},
                    {"host.fflush", host_fflush},
                    {"host.fwrite", host_fwrite},
                    {"host.fseek", host_fseek},
                    {"host.setvbuf", host_setvbuf},
                    {"host.fread", host_fread},
                    {"host.fgets", host_fgets},
                    {"host.fscanf", host_fscanf},
                    {"host.fpeek", host_fpeek},
                    {"host.remove", host_remove},
                    {"host.rename", host_rename},
                    {"host.tmpnam", host_tmpnam},
                    {"host.getenv", host_getenv},
                    {"host.system", host_system},
                    {"host.exit", host_exit},
                    {"host.setlocale", host_setlocale},
                    {"host.localtime", host_localtime}};

#ifdef ZX_DIRECT_CLIB
/* Use exactly the provider's registry when deciding whether a direct image
 * needs the external pack. A shared prefix is insufficient. */
int zx_clib_binding(const ZxHeap *name) {
  for (size_t i = 0; i < sizeof clib_natives / sizeof clib_natives[0]; i++) {
    const char *key = clib_natives[i].name;
    size_t j = 0;
    while (j < name->length && key[j] && name->text[j] == (unsigned char)key[j]) {
      j++;
    }
    if (j == name->length && !key[j]) {
      return 1;
    }
  }
  return 0;
}

/* Keep the executable's entry distinct from a package's own registration. */
void zx_clib_direct_register(ZxRuntime *r) {
#else
void zx_clib_register(ZxRuntime *r) {
#endif
  for (size_t i = 0; i < sizeof clib_natives / sizeof clib_natives[0]; i++) {
    zx_register_native(r, clib_natives[i].name, clib_natives[i].function);
  }
}
