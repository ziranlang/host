#ifndef ZIRAN_HOST_PROCESS_INFO_H
#define ZIRAN_HOST_PROCESS_INFO_H

/* Read the host at the time of the request. Keep native structures and
 * pointers in the provider. The C frontend supplies the target constants,
 * layouts and return conventions. */
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <dirent.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/sysinfo.h>
#include <sys/times.h>
#include <sys/utsname.h>

static ZxValue process_numbers(ZxRuntime *r, const double *fields, size_t n) {
  ZxValue values[19];
  if (n >= sizeof values / sizeof *values) {
    zx_error("host process reply is too large");
  }
  values[0] = zx_number(0);
  for (size_t i = 0; i < n; i++) {
    values[i + 1] = zx_number(fields[i]);
  }
  return zx_array(r, values, n + 1);
}

/* Query the executing thread, never the machine that built the image. Only
 * XCR0 is readable here. Other indices can fault even with OSXSAVE set. */
#if defined(__x86_64__)
#include <asm/prctl.h>
#include <cpuid.h>
#endif
static ZxValue process_x86(ZxRuntime *r, int kind, double index, double subleaf) {
  if (!(index >= 0 && index <= UINT32_MAX && index == floor(index) && subleaf >= 0 &&
        subleaf <= UINT32_MAX && subleaf == floor(subleaf)) ||
      (kind == 6 && index != 0)) {
    errno = EINVAL;
    return failure(r);
  }
#if defined(__x86_64__) && defined(ARCH_GET_CPUID) && defined(SYS_arch_prctl)
  /* Linux can disable CPUID per thread. Don't execute a faulting instruction. */
  long enabled = syscall(SYS_arch_prctl, ARCH_GET_CPUID, 0UL);
  if (enabled != 1) {
    if (!enabled) {
      errno = EPERM;
    }
    return failure(r);
  }
  unsigned a, b, c, d;
  if (kind == 5) {
    __cpuid_count((unsigned)index, (unsigned)subleaf, a, b, c, d);
    return process_numbers(r, (double[]){a, b, c, d}, 4);
  }
  if (__get_cpuid(1, &a, &b, &c, &d) && (c & bit_OSXSAVE)) {
    __asm__ volatile("xgetbv" : "=a"(a), "=d"(d) : "c"(0));
    return process_numbers(r, (double[]){a, d}, 2);
  }
#endif
  errno = ENOSYS;
  return failure(r);
}

static ZxValue process_bytes(ZxRuntime *r, const void *data, size_t size) {
  ZxValue values[] = {zx_number(0), bytes_value(r, data, size)};
  return zx_array(r, values, 2);
}

/* Linux exposes distinct data and instruction caches in a per-CPU index.
 * The libc constants do not portably report associativity. Read the three
 * attributes from the same cache on CPU 0, as Android does. */
static int cache_attribute(int index, const char *key, char value[32]) {
  char path[128];
  int n = snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu0/cache/index%d/%s",
                   index, key);
  if (n < 0 || (size_t)n >= sizeof path) {
    return 0;
  }
  FILE *file = fopen(path, "re");
  if (!file) {
    return 0;
  }
  int read = fgets(value, 32, file) != NULL;
  fclose(file);
  if (read) {
    value[strcspn(value, "\r\n")] = 0;
  }
  return read;
}

static long cache_value(int selector) {
  static const char *const attributes[] = {"size", "ways_of_associativity",
                                           "coherency_line_size"};
  int group = selector / 3;
  int level = group ? group : 1;
  const char *type = group == 0 ? "Instruction" : group == 1 ? "Data" : "Unified";
  for (int index = 0;; index++) {
    char value[32];
    if (!cache_attribute(index, "level", value)) {
      return 0;
    }
    if (strtol(value, NULL, 10) != level || !cache_attribute(index, "type", value) ||
        strcmp(type, value)) {
      continue;
    }
    if (!cache_attribute(index, attributes[selector % 3], value)) {
      return 0;
    }
    char *end;
    long amount = strtol(value, &end, 10);
    if (amount < 0 || amount == LONG_MAX || end == value) {
      return 0;
    }
    if (!*end) {
      return amount;
    }
    long unit = !strcmp(end, "K") ? 1024 : !strcmp(end, "M") ? 1048576 : 0;
    return unit && amount <= LONG_MAX / unit ? amount * unit : 0;
  }
}

/* Each index names a live libc query, independent of native selector numbers. */
static ZxValue process_configuration(ZxRuntime *r, double selector) {
  static const int keys[] = {
      _SC_PAGESIZE, _SC_CLK_TCK,   _SC_NPROCESSORS_CONF, _SC_NPROCESSORS_ONLN,
      _SC_ARG_MAX,  _SC_CHILD_MAX, _SC_OPEN_MAX,
  };

  if (!(selector >= 0 && selector < sizeof keys / sizeof *keys &&
        floor(selector) == selector)) {
    errno = EINVAL;
    return failure(r);
  }
  errno = 0;
  long value = sysconf(keys[(size_t)selector]);
  if (value == -1 && errno) {
    return failure(r);
  }
  return process_numbers(r, (double[]){value}, 1);
}

static ZxValue process_affinity(ZxRuntime *r, pid_t pid, double size) {
  if (!(size > 0 && size <= INT_MAX && floor(size) == size)) {
    errno = EINVAL;
    return failure(r);
  }
  unsigned char *bytes = malloc((size_t)size);
  if (!bytes) {
    return failure(r);
  }
  long written = syscall(SYS_sched_getaffinity, pid, (size_t)size, bytes);
  if (written < 0) {
    int error = errno;
    free(bytes);
    errno = error;
    return failure(r);
  }
  ZxValue answer = process_bytes(r, bytes, (size_t)written);
  free(bytes);
  return answer;
}
#elif defined(__EMSCRIPTEN__)
#include <emscripten/heap.h>
#include <malloc.h>

/* Single-threaded Emscripten reports one thread through sysconf. Query the
 * logical processors available to this browser context instead. */
EM_JS(int, zx_web_online_processors, (), {
  const count = globalThis.navigator && globalThis.navigator.hardwareConcurrency;
  return Number.isInteger(count) && count > 0 && count <= 2147483647 ? count : 0;
});
#endif

static ZxValue host_machine(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t n) {
  (void)self;
  double kind = argument_number(args, n, 0, "host.machine");
  if (kind == 7) {
    double key = argument_number(args, n, 1, "host.machine");
    if (key != 2 && key != 3) {
      errno = EINVAL;
      return failure(r);
    }
#if defined(__GLIBC__) && !defined(__EMSCRIPTEN__)
    char version[128];
    int selector = key == 2 ? _CS_GNU_LIBC_VERSION : _CS_GNU_LIBPTHREAD_VERSION;
    errno = 0;
    size_t length = confstr(selector, version, sizeof version);
    if (!length || length > sizeof version) {
      errno = length ? ERANGE : (errno ? errno : ENODATA);
      return failure(r);
    }
    ZxValue values[] = {zx_number(0), text_value(r, version)};
#else
    /* No native GNU ABI. The image supplies its target ABI strings. */
    ZxValue values[] = {zx_number(0)};
#endif
    return zx_array(r, values, sizeof values / sizeof *values);
  }
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  if (kind == 5 || kind == 6) {
    double index = argument_number(args, n, 1, "host.machine");
    double subleaf = kind == 5 ? argument_number(args, n, 2, "host.machine") : 0;
    return process_x86(r, (int)kind, index, subleaf);
  }
  if (kind == 0) {
    struct utsname u = {0};
    if (uname(&u)) {
      return failure(r);
    }
    /* Linux and Android use six 65-byte fields. Serialize each explicitly. */
    const char *names[] = {u.sysname, u.nodename, u.release,
                           u.version, u.machine,  u.domainname};
    char data[6][65] = {0};
    for (size_t i = 0; i < 6; i++) {
      memcpy(data[i], names[i], strnlen(names[i], 64));
    }
    return process_bytes(r, data, sizeof data);
  }
  if (kind == 1 || kind == 4) {
    struct sysinfo info;
    if (sysinfo(&info)) {
      return failure(r);
    }
    if (kind == 4) {
      long page = sysconf(_SC_PAGESIZE);
      if (page <= 0) {
        return failure(r);
      }
      uint64_t total = (uint64_t)info.totalram * info.mem_unit;
      uint64_t free_bytes = ((uint64_t)info.freeram + info.bufferram) * info.mem_unit;
      return process_numbers(r, (double[]){page, total / page, free_bytes / page}, 3);
    }
    double fields[] = {info.uptime,    info.loads[0], info.loads[1],  info.loads[2],
                       info.totalram,  info.freeram,  info.sharedram, info.bufferram,
                       info.totalswap, info.freeswap, info.procs,     info.totalhigh,
                       info.freehigh,  info.mem_unit};
    return process_numbers(r, fields, sizeof fields / sizeof *fields);
  }
  if (kind == 2) {
    return process_configuration(r, argument_number(args, n, 1, "host.machine"));
  }
  if (kind == 3) {
    /* Report directory discovery separately from an unavailable cache level. */
    double fields[16] = {0};
    DIR *dir = opendir("/sys/devices/system/cpu/cpu0/cache");
    if (!dir) {
      fields[0] = errno;
    } else {
      closedir(dir);
      for (int i = 0; i < 15; i++) {
        fields[i + 1] = cache_value(i);
      }
    }
    return process_numbers(r, fields, 16);
  }
  errno = EINVAL;
#elif defined(__EMSCRIPTEN__)
  if (kind == 4) {
    /* Image files share the Wasm allocator. Count reusable allocator space
     * and the unallocated range from the program break to the memory limit.
     * This is the volume's budget, independent of the browser's host RAM. */
    size_t limit = emscripten_get_heap_max();
    size_t end = (size_t)sbrk(0);
    size_t reusable = mallinfo().fordblks;
    size_t page = getpagesize();
    if (end <= limit && reusable <= end && page) {
      size_t available = limit - end + reusable;
      ZxValue values[] = {zx_number(0), zx_number(page), zx_number(limit / page),
                          zx_number(available / page)};
      return zx_array(r, values, 4);
    }
  }
  if (kind == 2 && argument_number(args, n, 1, "host.machine") == 3) {
    int count = zx_web_online_processors();
    if (count > 0) {
      ZxValue values[] = {zx_number(0), zx_number(count)};
      return zx_array(r, values, 2);
    }
  }
  errno = ENOSYS;
#else
  (void)args;
  (void)n;
  errno = ENOSYS;
#endif
  return failure(r);
}

static ZxValue host_scheduler(ZxRuntime *r, ZxValue self, const ZxValue *args,
                              size_t n) {
  (void)self;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  double kind = argument_number(args, n, 0, "host.scheduler");
  double id = argument_number(args, n, 1, "host.scheduler");
  if (!(id >= INT32_MIN && id <= INT32_MAX && floor(id) == id)) {
    errno = EINVAL;
    return failure(r);
  }
  pid_t pid = (pid_t)id;
  if (kind == 0) {
    int policy = sched_getscheduler(pid);
    if (policy < 0) {
      return failure(r);
    }
    return process_numbers(r, (double[]){policy}, 1);
  }
  if (kind == 1) {
    struct sched_param p;
    if (sched_getparam(pid, &p)) {
      return failure(r);
    }
    return process_numbers(r, (double[]){p.sched_priority}, 1);
  }
  if (kind == 2) {
    struct timespec t;
    if (sched_rr_get_interval(pid, &t)) {
      return failure(r);
    }
    return process_numbers(r, (double[]){(double)t.tv_sec, (double)t.tv_nsec}, 2);
  }
  if (kind == 3) {
    int cpu = sched_getcpu();
    if (cpu < 0) {
      return failure(r);
    }
    return process_numbers(r, (double[]){cpu}, 1);
  }
  if (kind == 11) {
    if (pid != 0) {
      errno = EINVAL;
      return failure(r);
    }
    unsigned cpu, node;
    if (syscall(SYS_getcpu, &cpu, &node, NULL) < 0) {
      return failure(r);
    }
    return process_numbers(r, (double[]){cpu, node}, 2);
  }
  if (kind == 4) {
    return process_affinity(r, pid, argument_number(args, n, 2, "host.scheduler"));
  }
  if (kind == 8 || kind == 9) {
    double priority = argument_number(args, n, 2, "host.scheduler");
    if (!(priority >= INT32_MIN && priority <= INT32_MAX &&
          floor(priority) == priority)) {
      errno = EINVAL;
      return failure(r);
    }
    struct sched_param param = {.sched_priority = (int)priority};
    if (kind == 8) {
      if (sched_setparam(pid, &param)) {
        return failure(r);
      }
    } else {
      double policy = argument_number(args, n, 3, "host.scheduler");
      if (!(policy >= INT32_MIN && policy <= INT32_MAX && floor(policy) == policy)) {
        errno = EINVAL;
        return failure(r);
      }
      if (sched_setscheduler(pid, (int)policy, &param)) {
        return failure(r);
      }
    }
    return process_numbers(r, NULL, 0);
  }
  if (kind == 10) {
    size_t size;
    char *mask = argument_bytes(r, args, n, 2, &size, "host.scheduler");
    long result = syscall(SYS_sched_setaffinity, pid, size, mask);
    int error = errno;
    free(mask);
    if (result < 0) {
      errno = error;
      return failure(r);
    }
    return process_numbers(r, NULL, 0);
  }
  /* prctl names the calling thread and never accepts a caller-selected PID. */
  if (kind == 6 || kind == 7) {
    char name[16] = {0};
    if (pid != 0) {
      errno = EINVAL;
      return failure(r);
    }
    if (kind == 6) {
      if (prctl(PR_GET_NAME, name, 0L, 0L, 0L)) {
        return failure(r);
      }
      return process_bytes(r, name, sizeof name);
    }
    if (n != 3 || args[2].type != ZX_ARRAY || args[2].heap->length >= sizeof name) {
      errno = ERANGE;
      return failure(r);
    }
    size_t length = args[2].heap->length;
    for (size_t i = 0; i < length; i++) {
      ZxValue value = zx_get(r, args[2], zx_number(i));
      if (value.type != ZX_NUMBER || !(value.number > 0 && value.number <= 255 &&
                                       floor(value.number) == value.number)) {
        errno = EINVAL;
        return failure(r);
      }
      name[i] = (char)(unsigned char)value.number;
    }
    if (prctl(PR_SET_NAME, name, 0L, 0L, 0L)) {
      return failure(r);
    }
    return process_numbers(r, NULL, 0);
  }
  if (kind == 5) {
    if (sched_yield()) {
      return failure(r);
    }
    return process_numbers(r, NULL, 0);
  }
  errno = EINVAL;
#else
  (void)args;
  (void)n;
  errno = ENOSYS;
#endif
  return failure(r);
}

static ZxValue host_resources(ZxRuntime *r, ZxValue self, const ZxValue *args,
                              size_t n) {
  (void)self;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  double kind = argument_number(args, n, 0, "host.resources");
  double selector = argument_number(args, n, 1, "host.resources");
  if (!(selector >= INT32_MIN && selector <= INT32_MAX &&
        floor(selector) == selector)) {
    errno = EINVAL;
    return failure(r);
  }
  int key = (int)selector;
  if (kind == 0 || kind == 6) {
    struct rlimit64 limit;
    if (kind == 6) {
      /* Only tighten the calling process's core dump limits. Validate even
       * direct host calls before converting a word to an unsigned integer. */
      if (key != RLIMIT_CORE || n != 6) {
        errno = EINVAL;
        return failure(r);
      }
      uint32_t words[4];
      for (size_t i = 0; i < 4; ++i) {
        double v = argument_number(args, n, i + 2, "host.resources");
        if (!(v >= 0 && v <= UINT32_MAX && floor(v) == v)) {
          errno = EINVAL;
          return failure(r);
        }
        words[i] = (uint32_t)v;
      }
      struct rlimit64 next = {words[0] | ((uint64_t)words[1] << 32),
                              words[2] | ((uint64_t)words[3] << 32)};
      if (next.rlim_cur > next.rlim_max) {
        errno = EINVAL;
        return failure(r);
      }
      if (getrlimit64(RLIMIT_CORE, &limit)) {
        return failure(r);
      }
      if (next.rlim_cur > limit.rlim_cur || next.rlim_max > limit.rlim_max) {
        errno = EPERM;
        return failure(r);
      }
      if (prlimit64(0, RLIMIT_CORE, &next, &limit)) {
        return failure(r);
      }
    } else if (getrlimit64(key, &limit)) {
      return failure(r);
    }
    /* Preserve all bits of both limits, including the infinity sentinel. */
    return process_numbers(
        r,
        (double[]){(uint32_t)limit.rlim_cur, (uint32_t)(limit.rlim_cur >> 32),
                   (uint32_t)limit.rlim_max, (uint32_t)(limit.rlim_max >> 32)},
        4);
  }
  if (kind == 1 || kind == 4) {
    double who = argument_number(args, n, 2, "host.resources");
    if (!(who >= 0 && who <= UINT32_MAX && floor(who) == who)) {
      errno = EINVAL;
      return failure(r);
    }
    if (kind == 4) {
      double priority = argument_number(args, n, 3, "host.resources");
      if (!(priority >= INT32_MIN && priority <= INT32_MAX &&
            floor(priority) == priority)) {
        errno = EINVAL;
        return failure(r);
      }
      if (setpriority(key, (id_t)who, (int)priority)) {
        return failure(r);
      }
      return process_numbers(r, NULL, 0);
    }
    errno = 0;
    int value = getpriority(key, (id_t)who);
    if (value == -1 && errno) {
      return failure(r);
    }
    return process_numbers(r, (double[]){value}, 1);
  }
  if (kind == 5) {
    /* A new nice value of -1 is a successful result when errno stays zero. */
    errno = 0;
    int value = nice(key);
    if (value == -1 && errno) {
      return failure(r);
    }
    return process_numbers(r, (double[]){value}, 1);
  }
  if (kind == 2) {
    struct rusage u;
    if (getrusage(key, &u)) {
      return failure(r);
    }
    double fields[] = {(double)u.ru_utime.tv_sec,
                       (double)u.ru_utime.tv_usec,
                       (double)u.ru_stime.tv_sec,
                       (double)u.ru_stime.tv_usec,
                       u.ru_maxrss,
                       u.ru_ixrss,
                       u.ru_idrss,
                       u.ru_isrss,
                       u.ru_minflt,
                       u.ru_majflt,
                       u.ru_nswap,
                       u.ru_inblock,
                       u.ru_oublock,
                       u.ru_msgsnd,
                       u.ru_msgrcv,
                       u.ru_nsignals,
                       u.ru_nvcsw,
                       u.ru_nivcsw};
    return process_numbers(r, fields, sizeof fields / sizeof *fields);
  }
  if (kind == 3) {
    struct tms times_used;
    clock_t ticks = times(&times_used);
    if (ticks == (clock_t)-1) {
      return failure(r);
    }
    return process_numbers(r,
                           (double[]){(double)ticks, (double)times_used.tms_utime,
                                      (double)times_used.tms_stime,
                                      (double)times_used.tms_cutime,
                                      (double)times_used.tms_cstime},
                           5);
  }
  errno = EINVAL;
#else
  (void)args;
  (void)n;
  errno = ENOSYS;
#endif
  return failure(r);
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <signal.h>

/* A kernel timer is scoped to its owning runtime. Never expose a native
 * timer ID or arrange delivery to the host process or a host thread. */
typedef struct {
  timer_t id;
  int open;
} ClockTimer;

static void release_clock_timer(void *data) {
  ClockTimer *timer = data;
  if (timer->open) {
    timer_delete(timer->id);
  }
  free(timer);
}

static const ZxClass clock_timer_class = {.name = "clock timer",
                                          .finalize = release_clock_timer};

static ZxValue start_clock_timer(ZxRuntime *r, double clock) {
  if (!(clock >= 0 && clock <= INT_MAX && floor(clock) == clock)) {
    errno = EINVAL;
    return failure(r);
  }
  ClockTimer *timer = calloc(1, sizeof *timer);
  if (!timer) {
    return failure(r);
  }
  struct sigevent event = {0};
  event.sigev_notify = SIGEV_NONE;
  if (timer_create((clockid_t)clock, &event, &timer->id)) {
    int error = errno;
    free(timer);
    errno = error;
    return failure(r);
  }
  timer->open = 1;
  ZxValue result[] = {zx_number(0),
                      zx_userdata(r, &clock_timer_class, timer, zx_void())};
  return zx_array(r, result, 2);
}
#endif

static ZxValue host_clock_timer(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                size_t n) {
  (void)self;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  double op = argument_number(args, n, 0, "host.clockTimer");
  if (op == 0) {
    return start_clock_timer(r, argument_number(args, n, 1, "host.clockTimer"));
  }
  ClockTimer *timer = n > 1 ? zx_userdata_data(args[1], &clock_timer_class) : NULL;
  if (!timer || !timer->open) {
    errno = EINVAL;
    return failure(r);
  }
  if (op == 1) {
    if (timer_delete(timer->id)) {
      return failure(r);
    }
    timer->open = 0;
    return process_numbers(r, NULL, 0);
  }
  if (op == 2) {
    int count = timer_getoverrun(timer->id);
    if (count < 0) {
      return failure(r);
    }
    return process_numbers(r, (double[]){count}, 1);
  }
  struct itimerspec out = {0};
  if (op == 3) {
    if (timer_gettime(timer->id, &out)) {
      return failure(r);
    }
  } else if (op == 4) {
    double flags = argument_number(args, n, 2, "host.clockTimer");
    double seconds = argument_number(args, n, 3, "host.clockTimer");
    double ns = argument_number(args, n, 4, "host.clockTimer");
    double interval = argument_number(args, n, 5, "host.clockTimer");
    double sub = argument_number(args, n, 6, "host.clockTimer");
    if (!(whole_long_long(flags) && flags >= INT_MIN && flags <= INT_MAX &&
          whole_long_long(seconds) && seconds >= 0 && whole_long_long(interval) &&
          interval >= 0 && ns >= 0 && ns < 1e9 && floor(ns) == ns && sub >= 0 &&
          sub < 1e9 && floor(sub) == sub)) {
      errno = EINVAL;
      return failure(r);
    }
    if (sizeof(time_t) == 4 && (seconds > INT32_MAX || interval > INT32_MAX)) {
      errno = EOVERFLOW;
      return failure(r);
    }
    struct itimerspec value = {.it_interval = {(time_t)interval, (long)sub},
                               .it_value = {(time_t)seconds, (long)ns}};
    if (timer_settime(timer->id, (int)flags, &value, &out)) {
      return failure(r);
    }
  } else {
    errno = EINVAL;
    return failure(r);
  }
  double fields[] = {out.it_value.tv_sec, out.it_value.tv_nsec, out.it_interval.tv_sec,
                     out.it_interval.tv_nsec};
  return process_numbers(r, fields, 4);
#else
  (void)args;
  (void)n;
  errno = ENOSYS;
  return failure(r);
#endif
}
#endif
