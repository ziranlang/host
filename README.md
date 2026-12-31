# Host services

`service("distribution")("state")` reads the immutable distribution resource
in the current application image. It returns JSON with `version: 1`, `edition`
(`direct`, `fdroid`, `gplay`, `unknown`) and boolean `waltPay`. Missing metadata
reports `unknown` and false. Runtime environment and issuer replies cannot
change this identity. See the SDK's `docs/distribution.md` for build inputs and
pre-load package omission; this descriptor does not authenticate HTTP clients.

Use `service("name")` from `ziran/host` for string requests.
Names are literal lowercase identifiers with optional digits and hyphens.
Binding returns a normal callable value, including across compiled package imports.
It accepts a string request and returns a string response, or `undefined` when
the host has no provider. Modules own their typed API and wire representation.

`valueService("name")` binds a local provider that accepts a runtime value and may
return a runtime value. It uses a separate dispatch path. Only providers that
register `zx_register_value_service` on native hosts or `callValue(request,
runtime)` on web receive the request. Unavailable providers return `undefined`.
A value provider owns the lifetime of any retained runtime values and any transfer
between runtime instances.

A service name may expose both string and value bindings. Each binding dispatches
only to its matching ABI; registering the same name and ABI twice is an error.

C embeddings can provide `ZxRuntime.call_service` directly. The registry
in `services.c` supports several providers with per-runtime state and disposal;
it is outside the execution core. Providers must return strings or undefined.
Keep asynchronously retained data in provider-owned memory, rather than holding
unrooted runtime values. `zx_dispose` closes registered services before freeing
the program heap.

`modules/<name>/service.json` declares target-specific sources, native pkg-config
packages, Android sources/packages/Java files/permissions, and a browser provider. The compiler
selects providers by scanning service bindings in the linked image. A provider
that calls the native UI host declares `"ui":true`; headless native
and Android builds then reject the dependency with a direct diagnostic. Initializers
take `(ZxRuntime *, void *platform)`; Android passes a borrowed `ZxAndroidContext`
from `android.h` with its JNI environment and owning Activity, while the native
host passes NULL. Java providers share the JNI bridge in `android.c`;
their constructor takes an Activity, `call(String)` returns a String, and
`close()` releases their resources. Activity-based UI providers can use the
host's one-shot `ResultActivity` registry without adding app-specific callbacks
to the drawing host. Browser providers export `prepare()` returning
`call(request)` and `dispose()`.

## Process identifiers

The C host provider reads Linux and Android identifiers with system APIs.
`host.identity` returns zero and the requested values on success, or errno
and its message on failure. Request 0 returns the process, parent and thread
IDs. Requests 1 and 2 return real, effective and saved user and group IDs.
Requests 3 and 4 take a PID and read the process group or session. Request 5
reads the supplementary groups. Request 6 calls `setsid()` for the
calling process and returns its new session ID. Requests 7 and 8 set and
read the calling thread's Linux parent-death signal. Requests 9 and 10 set
and read process dumpability. Request 11 takes a process group ID and calls
`setpgid(0, group)` for the calling process only. Credentials stay unchanged.
The provider uses system calls directly and bundles no upstream implementation.

## System and process data

These `clib.c` natives use the existing C host boundary on Linux and Android.
They use kernel and libc queries directly, with no bundled dependency. They
return an array beginning with zero on success or an errno and its message on
failure. Unsupported host queries report `ENOSYS`. The language adapter owns the
public structures and constants. Guest images have no access to these calls.

- `host.machine(kind, selector, ...)` returns the six 65-byte system name fields
  for kind 0 and uptime, three scaled loads, memory and process counters for
  kind 1. Kind 2 reads the page size, clock ticks, CPU counts, argument size,
  or process and file limits. Kind 3 returns the CPU 0 cache discovery error
  and 15 cache attributes. Kind 7 reads the running GNU libc and thread
  library version strings (selectors 2 and 3) with `confstr`. Hosts without
  a GNU ABI return only the success status. Native errors remain errors.
  Linux cache indices expose associativity even
  when libc does not. On the web, kind 2 with selector 3 reads the number of
  logical processors available to the browser from `navigator.hardwareConcurrency`.
  The single-threaded Emscripten libc reports one thread for this query. The
  browser does not expose the machine's configured CPU count, so selector 2
  remains unavailable. Kind 4 returns the page size, total pages and free
  pages for the image's memory-backed filesystem. Linux uses a single
  `sysinfo` sample. Web uses the Wasm memory limit and the sum of reusable
  allocator space and bytes above the program break. Other allocations also
  consume this space. It does not measure the host disk or browser storage.
  On Linux x86-64, kind 5 takes a CPUID leaf and subleaf and returns EAX,
  EBX, ECX and EDX in that order. Kind 6 takes index zero and returns the
  low and high words of XCR0 when OSXSAVE is enabled. Inputs and outputs
  are unsigned 32-bit words. Both calls check thread CPUID access and
  report errors on unsupported hosts.
- `host.clockTimer(op, value, ...)` creates a kernel timer with `SIGEV_NONE`
  for operation 0 and a clock ID. Operations 1–4 take its opaque handle and
  delete it, read overruns, read the current state or set a deadline and
  return the old state. Durations carry seconds and nanoseconds separately.
  The handle releases any open timer when collected.
- `host.scheduler(kind, pid, size)` reads the policy, priority, round-robin
  interval, running CPU or affinity bytes for kinds 0 through 4. Kind 5 yields
  the calling thread. With PID zero, kind 6 returns the calling thread's
  16-byte name and kind 7 takes an array of up to 15 nonzero bytes in place
  of `size` to set its name. Kind 8 sets the scheduling priority in the third
  argument. Kind 9 also takes the policy in the fourth argument. Kind 10
  takes an affinity mask as a byte string with its exact byte length.
  With PID zero, kind 11 reads the calling thread’s CPU and NUMA node in
  one Linux `getcpu` system call. Both numbers describe the same instant.
  The thread can migrate immediately after the query.
- `host.resources(kind, key, id)` reads the resource limit, priority, usage
  or process times for kinds 0 through 3. Each limit is sent as low and high
  32-bit words to preserve the infinity value exactly. `id` selects the
  process, group or user for priority queries. Kind 4 sets the priority for
  the same selector and ID using a fourth argument. Kind 5 increments the
  calling thread's nice value by `key` and returns its new value. Linux
  checks permissions for scheduling, affinity and priority changes. Kind 6
  takes `RLIMIT_CORE` and four words (soft low, soft high, hard low, hard
  high). It can only lower or retain the calling process's core dump limits
  and returns their previous values in the same format as kind 0.

## Overlapping splice writes

When a pipe span refers to the destination inode and the write overlaps
unread bytes, `host.spliceOverlap` receives the source offset, forward
distance and bytes. On desktop Linux it uses a private anonymous file and
pipe to reproduce the running kernel's copy order for one source page.
The result can vary with alignment and length. No host path or descriptor
is supplied by the caller. Other targets keep the portable file table's
forward copy order. Native errors propagate to the caller. Compare
`tests/splice_overlap.py` with CPython in fresh working directories.

## Local interfaces and pseudoterminals

`host.interfaces` looks up a name or index (0, 1) or returns a snapshot of
names or addresses (2, 3). Operation 4 reads the named interface’s MTU with
`SIOCGIFMTU` on a private socket. The list operations require Android API 24 or
Linux. Names and socket addresses cross as copied byte strings. The C
adapter allocates the public lists. The provider discards its native list
before returning. It sends no network traffic.

`host.terminal` opens a private master (0), opens its own slave (1), closes
an endpoint (2) or unlocks it (3). The host keeps both descriptors private,
uses `O_NOCTTY` and closes them on exec. Operations 4 through 7 read and write
the Linux kernel termios and window size layouts. Operations 8 through 13
drain, control flow, flush, send a break or query the foreground group or
session. Operations 14 through 16 read bytes, write bytes or change the
status flags. Operation 17 requests a controlling terminal on a private
slave with `TIOCSCTTY`. The provider rejects masters and nonzero arguments
to prevent forced takeover. Operation 18 returns the endpoint name from
`ttyname_r` in the current mount namespace. Operation 4 packs libc's
`tcgetattr` flags into the image layout, including encoded input speeds.
Only the last image alias closes a handle.
Disposal releases any endpoints left open. These calls cannot address the
launching terminal.

On the web the same operations use private in-memory terminal pairs. The
provider shares the image’s Linux control layout and Emscripten’s termios
flags. It handles canonical line input, raw bytes, echo, flow control,
window changes and hangup. A pair has 16 KiB of buffering per direction.
A synchronous call that would need to wait for its peer returns `EAGAIN`.
There is no controlling session, signal delivery or physical serial line.
The provider never opens a host device. `tests/terminal.py` exercises the
same endpoints with CPython, Linux ZX and the browser Wasm executor.

## C providers

A provider can declare one C implementation for all three hosts.

```json
{"c":{"abi":1,"entry":"zx_example_request","sources":["example.c"]}}
```

Declare a unique function with the signature in `c_service.h`. The host
passes UTF-8 request bytes and a caller-owned output buffer, each limited to
1 MiB. Return the number of output bytes, including zero for an empty string,
or `-1` when a request has no reply. Embedded NUL bytes and a leading BOM
are preserved. Invalid UTF-8, oversized data and failed calls return
`undefined`. The buffers are borrowed for the call, and the provider must
write every byte included in its returned length. Keep the C implementation
freestanding and supply platform dependencies through separate services.

Linux and Android link the same sources into the native host. The web build
uses Clang with LLD (`ZIRAN_WASM_CC` selects a compiler) to produce an isolated
WebAssembly instance for each provider. Keep the public TypeScript wrapper in
the package entry compiled to an image. `c` is exclusive with target-specific
provider declarations in the same descriptor.

Descriptors and provider sources are maintained files. Initializer headers,
source lists and transpiled JavaScript belong in ignored build output. Type-only
imports do not introduce runtime modules or providers.

Android package lists are resolved per ABI with pkg-config, exclusively under
`build/android-deps/<abi>/` (or `ZIRAN_ANDROID_DEPS/<abi>/`). Module owners supply
their dependency preparation; the app packager does not download or substitute
host libraries. Generated `services.packages` belongs beside the other ignored
service lists.

## C library natives

`clib.c` exposes the C library's process services as explicit `host.*`
natives for language adapters, such as the `io` and `os` families of
`ziran/lua`. Values cross as numbers, booleans and byte strings. A failed
operation returns `[errno, strerror text]`. The adapter owns argument rules,
defaults, result conventions and messages. Guests are never granted these
natives, so an adapter can probe for them and offer its guest subset.

Streams are userdata of class `FILE*` whose collection closes them, except
for the standard streams. `host.stream(0|1|2)` returns standard input, output
or error, and `host.stream_info(value)` returns `[open, standard, address]`
for a stream, or nothing for other values. `host.fopen(name, mode)`,
`host.tmpfile()` and `host.popen(command, mode)` open streams.
`host.fclose`, `host.fflush`, `host.fwrite(stream, bytes)`,
`host.fseek(stream, origin, offset)` (origin 0, 1 or 2 for `SEEK_SET`,
`SEEK_CUR` or `SEEK_END`; the offset is a 64-bit file position on 64-bit
targets and Windows) and
`host.setvbuf(stream, mode, size)` (mode 0, 1 or 2 for unbuffered, full or
line) follow C. The setvbuf size is a whole number from -2^63 below 2^63 and
converts to `size_t` as C converts a `long long`; the buffer is always the C
library's own. Standard output goes to the embedding host's writer when it
has one. `host.fread(stream, count)` reads up to `count` bytes, a whole
number from 0 or infinity for no limit, and returns nothing at end of file;
a count beyond `size_t` reads to the end as infinity does. `host.fgets(stream,
keep)` reads one line, keeping its newline only when `keep` is true.
`host.fscanf(stream)` reads one `%lf` number, and `host.fpeek(stream)` tells
whether a byte follows without consuming it.

`host.remove`, `host.rename`, `host.tmpnam`, `host.getenv`,
`host.system(command or nothing)`, `host.exit(status)` and
`host.setlocale(category, locale or nothing)` take their C meanings.
Categories are named like their `LC_` constants (`all`, `collate`, `ctype`,
`monetary`, `numeric`, `time`). `system` and `exit` flush standard output
first. `host.localtime(seconds)` returns `[year, month, day, hour, minute,
second, isdst, gmtoff, zone]`, where `isdst` is 1, 0 or -1 when the C
library does not know it, `gmtoff` counts seconds east of UTC and `zone` is
`strftime`'s `%Z`. It returns nothing when C cannot represent the time. On
the web, `popen` and `system` use the embedder's `zxHostProcess` callback and
files live in the module's own filesystem.

## Android alarms

The Android `alarms` provider accepts a daily rule with `op: "daily"`, `id`,
`hour`, `minute`, `availableAfter` (epoch milliseconds), `title` and `text`.
It persists one local-time rule per ID. `suppressOnOpen` skips dates marked
with `daily-opened`, and `opened` can mark the date in the same call that
creates the rule. `suppressWhenFocused` suppresses delivery while the app
window has focus. `daily-cancel` removes just the rule with the supplied ID.
`daily-status` and `daily-authorize` report or request notification permission.
Ziran adds `AlarmReceiver` and `BootReceiver` to the app's manifest. The latter
hears boot, time changes, time-zone changes and package replacement. Daily rules are re-armed on all four. Absolute one-shots are re-armed on boot
and package replacement. A `replace` entry can also include `localDate`
(YYYYMMDD) and `localMinute` (0–1439) matching `at` in the current zone.
Android then re-arms it at that local time after travel, choosing the first
instant of a fold and advancing through gaps within the same date. Missing
dates and elapsed reminders are dropped.

Tapping a notification opens the app. An alarm can carry an `open` text; after
the tap `op: "opened"` returns it once as `open`, so the app can lead there.

The `host` entry exports `service(name)` and `valueService(name)` through
thin C native bindings. These bind providers already registered by an embedding
host, including names chosen at runtime. They do not select or link providers:
import a provider's own module to declare that build dependency. The direct
`ziran/host` compiler bindings continue to require literal names for static
provider discovery.

## Controller mappings

`gamepad.h` exposes standalone C functions for parsing and writing SDL-style
controller bindings. Initialize a `ZxPadMapping` with `zx_pad_init` or `zx_pad_parse`.
Use `zx_pad_bind` to change a binding and `zx_pad_read` to sample caller-owned
axis, button and hat arrays. Indices in this API are zero-based. Device polling
and mapping storage belong to the caller. Define `ZX_PAD_HEADER_ONLY` before
including `gamepad.h` to compile the same codec directly into a portable C99
program. Linked consumers can continue to use `gamepad.c`.

## GPU drawing for desktop 2D windows

`openGPU2D` takes the same dimensions and title as `open`. It requests a
private SDL2 OpenGL ES 3 context and returns false if creation fails. The
provider reports the renderer and API version at startup. A software GL
driver such as llvmpipe cannot establish hardware performance.

Use `drawTexture`, `drawTextureRegion` and `drawRun` with the same packed
2D lists as the software window. Each frame starts with a clear and sets
state before drawing. The provider batches up to eight textures, retains
an RGBA8 framebuffer across swaps, and reads pixels only on an explicit
`drawPixels` or `pixel` request. A frame equal to the one on screen is not
drawn or presented again until the window is exposed, resized or restored.
Local canvas submissions are rejected.
GLSL meshes share the window context. The renderer resolves multisampled
geometry to a texture and composites it in draw order on the GPU. `close` releases the context and all GL objects.

The renderer uses the existing BSD-3-Clause host command parser and shader
compiler, SDL2 window API and OpenGL ES 3.0 shaders. The software window still
reads its mesh pass back to compose it on the CPU. Both paths use the existing EGL and GLES dependencies. `tests/gpu2d.c` exercises
the window and `--device` runs the same checks on a physical EGL device.

## Software window service

A C99 application can bind `zxv_value_service("host")` to present a software
framebuffer. The optional service opens one window per runtime on request.
Linux uses SDL2 for device I/O and XRandR for monitor dimensions. Web uses a
canvas in the current document. The application owns its pixels, rendering and
input state. A headless application can omit the binding entirely.

Send `[operation, x, y, data]` with integer coordinates or arguments, using zero
and `null` for unused fields. `open` takes a width, height and title. `present`
and `icon` take dimensions and an array of unsigned 0xRRGGBBAA pixels in row
order. `icons` takes a flat sequence of width, height and RGBA pixels for each
icon (up to 4,194,304 words total). It replaces the window's icon list on X11
or the canvas's own favicon links. `iconSize` takes a zero-based index and
returns the installed dimensions. `pixel` reads a presented RGB sample.
`openURL` takes an HTTP or HTTPS URL as data and requests a new browser
page through SDL or `window.open` with no opener or referrer. Browser popup
policies apply. `close` releases the window.

`x11Window` returns the current X11 window ID as a number. Other display
systems have no XID. `clipboardPNG` requests `image/png` from the X11 selection
or browser clipboard and returns a `Uint8Array` of at most 16 MiB. The caller
decodes the bytes. Direct and incremental X11 transfers have a one-second
deadline. `clipboardRead` returns text. Unavailable or denied reads return
`undefined`. `clipboardWrite` accepts a string and reports success as a boolean.
Browser clipboard operations require a secure context and permission.

The browser window service uses host suspension v1. Only `clipboardPNG`,
`clipboardRead`, `clipboardWrite` and `event` with `x` set to 1 may call
`runtime.suspendHostV1(operation, signal)`. The runtime saves the calling frames
and resumes them once with the operation's result. A rejection or cancellation
unwinds through the same handlers as a thrown value. Closing the window aborts
outstanding calls. Plain promises returned by other services remain values.

`monitorCount`, `monitorIndex` and `monitor` query the current display list.
`monitor` takes a zero-based index and returns the left and top coordinates,
width and height in pixels, physical width and height in millimetres, refresh
rate in Hz and name. X11 reads the active output's millimetres and mode timing,
accounting for rotation, interlacing and double scanning. Unreported size or
rate is zero. Browser screens lack physical dimensions and refresh
rates. Window Management permission must already be granted at startup for
labels and multiple displays. The provider never prompts for it.

`position`, `size`, `minSize`, `maxSize`, `title`, `opacity` (thousandths),
`visible`, `resizable`, `focus`, `cursor` (SDL system cursor index),
`cursorVisible` and `cursorLocked` act on the current window. `getCursor`
returns the active system cursor index when available. Use `getPosition`,
`getTitle` and `scale` for queries. Unsupported operations return `undefined`.

`maximize` expands a resizable window or canvas. `minimize` removes it from
view and `restore` returns it to its prior layout. `mapped` reports whether the
X11 client or canvas is visible. `fullscreen` takes 0 for windowed, 1 for
fullscreen or 2 for borderless desktop mode. In a browser, both requests use
the Fullscreen API and require user activation. `fullscreenPending` stays true
until the browser grants or rejects the request. Yield before polling events.

`gamepadPlatform` identifies the mapping platform (`Linux` or `Web`).
`gamepads` samples up to four connected slots. Each available record contains
`[name, guid, axes, buttons, hats, bindings]`. Bindings are triples of input
type, index and hat mask in `gamepad.h` control order. An empty list indicates
no standard mapping. SDL supplies device GUIDs. Web uses the vendor and product
IDs from the Gamepad API when present, with the USB bus and version zero.
Without these IDs the GUID is empty. On standard browser controllers the last
two axes hold the two analog triggers in the range −1 to 1. Disconnects and
browser permissions can make a slot unavailable.

`gamepadVibrate` takes a connected slot in `x`, zero in `y` and
`[strongMagnitude, weakMagnitude, durationMilliseconds]` as data. Both
magnitudes range from 0 to 1. SDL returns a boolean. In browsers the request
returns `false` for invalid input or an unavailable actuator. A submitted
`dual-rumble` effect completes asynchronously. Closing the window requests a
reset for each pending effect. Rejections appear in the console.

`event` returns the next `[kind, x, y]` or `undefined` when empty. The kinds are
close (1), size (2), pointer inside (3), focus (4), motion (5), button (6),
USB keyboard usage (7), wheel (8), pointer lock lost (9), file drop (10),
window state (11) and browser fullscreen state (12). A window state event
reports `[11, minimized, maximized]`. The browser reports `[12, mode, 0]`
when the fullscreen element changes or a request fails.
File drops arrive as a start `[10, 0, 0]`, one `[10, 1, path]` per file and a
finish `[10, 2, 0]`. Linux supplies paths and browsers expose file names only.
Button numbers start at zero. Key states are up (0), down (1) and repeat (2).
Pass 1 for the first argument to wait for an event. A browser wait yields to
the event loop only if the queue is empty. One caller may wait per window. Pointer lock requires user activation and can be revoked by the
browser. Monitor enumeration and key labels depend on browser permissions.

## Linux habit reminders

The `alarms` descriptor also supplies a native Linux provider for `status`,
`authorize` and `replace`. `status` and `authorize` return `ready` with the
local time zone while a session notification service is present. They report
`unavailable` when the service disappears. A replacement takes `prefix` and
an `alarms` array of `{id, at, title, text}` with Unix milliseconds in `at`.
An empty array cancels that prefix. Other operations report `unavailable`.

The Linux provider keeps the schedule in memory while the app runs, including
when hidden in the notification area. Exiting cancels pending reminders.
The app resubmits its schedule on startup. The existing Android receiver and
persistence model are unchanged. Linux uses GIO's D-Bus connection and name
watcher (GLib 2.84, LGPL-2.1-or-later), shared with the tray implementation,
for the freedesktop Desktop Notifications `Notify` method. Timing and D-Bus
calls run outside the UI thread. The ZX JSON decoder reads the same request
format as the Android provider.

## Android activity-results

The existing window service handles both requests on Android's UI thread.
`{"op":"currentIntent"}` returns `{"ok":true,"intent":...}` from the current
activity's `getIntent()`. The intent contains nullable strings `action`, `data`
and `packageName`, integer `flags`, a nullable `component` with `packageName`
and `className`, and an `extras` object keyed by extra name. Each entry uses the
same `{type,value}` format as `start` and `launch`. Types `int` and `long` use
signed decimal strings to preserve every bit. Types `string` and `uri` use
strings and `boolean` uses a JSON boolean. Null and unsupported extras are omitted.

`{"op":"finish"}` returns `{"ok":true}` after calling `Activity.finish()`.
`{"op":"pickTime","hour":22,"minute":45,"is24":true}` and
`{"op":"pickDate","year":2026,"month":11,"day":27}` open Android's own dialog and
return its `id`. Months start at zero. Poll that `id` as for `launch`. The answer's
`values` holds the chosen numbers in the same order, or null when the user leaves.

These requests return `{"ok":false,"error":"IllegalStateException"}` for a closed
service or a missing, finishing or destroyed activity. Reading a missing intent
returns the same error.
