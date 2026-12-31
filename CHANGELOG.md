# Changelog
## Unreleased
- Linux x86-64 images can query the executing CPU and enabled register state.
- Browser apps can open private pseudoterminals, edit lines, transfer raw bytes and resize terminals.
- WebGPU windows render batched sprites, texture updates and depth-tested WGSL meshes directly on the GPU.
- Browser games draw batched 2D sprites in WebAssembly and present packed frames.
- GPU2D windows leave an unchanged frame on screen, and `sleep` takes microseconds beside its milliseconds, so waiting for the next frame no longer spins.
- GPU2D games use the hardware GPU in nested X11 sessions with `ZIRAN_X11_GPU=device`.
- Desktop 2D windows can draw and present directly with OpenGL ES 3, keeping sprites and terrain on the GPU.
- Linux processes can change their own process group, lower core dump limits, control dumpability and request a signal on parent exit.
- The native software renderer reuses unchanged frames even during offscreen texture uploads, preserves large background textures behind moving sprites, redraws and sends only the old and new cursor area to the window when possible, balances clustered sprites across drawing threads, picks up delayed work, draws point-filtered sprites at fractional zoom, sloped textures with transparency and black fades faster and uploads only changed texture regions.
- The Linux window service keeps textures and a canvas and draws `ziran/raylib` primitives in native code. It draws and converts pixels for the window on four threads, runs GLSL programs on the GPU and lets a waiting program sleep.
- Publish and read ranked Android launcher shortcuts with labels, resource icons and same-app actions.
- Set Android system bar colors, read launch and later intents with typed extras, report the font scale at launch, keep the program’s saved state through the final pause when closing an activity, set window flags, finish activities, open document, ringtone, date and time pickers, retain folder access and stream backups and ZIP entries.
- Schedule Android jobs and alarms, update home screen widgets, request Play services sleep segments, start and stop private services and deliver notification actions through their original pending intents.
- Read and write Android PCM streams in blocking or nonblocking mode, play alarm tones, handle audio focus changes and read accelerometer samples. Decode QR codes and linear barcodes from luminance frames. Show rear camera scans and front camera smile detection in Android layouts and read NFC tag IDs.
- Check Android permissions, location status and Bluetooth addresses, connect LE monitors and receive GATT notifications. Read a monitor’s pairing state and start pairing. Discover BLE monitors by service UUID and discard late scan results. Request Health Connect access, page through sleep and heart rate records and sync sleep times.
- Use timed wake locks, vibration and toasts. Send Android broadcasts with URIs and typed extras to a package or a specific receiver in the same app.
- Report memory-backed filesystem capacity and the online CPU count in browsers. Use the image error code for unavailable web services. Read Linux and Android system information, process IDs, limits, usage, scheduling data and POSIX timers without signal delivery. Change scheduling policy, CPU affinity and priority. Read and set the calling thread name, query local network interfaces and their MTUs and use private pseudoterminals.
- Keep dated Android reminders at local time even if the alarm arrives before Android reports travel.
- `zx_register_service_window` tells a service that the window goes to the background, before the services finish their writes.
- Open raylib windows in apps with locked packages. Let SIGTERM and SIGINT end an app that uses gamepads on Linux.
- `zx_java_class` finds a class of the Android app from any thread.
- The alarm service brings its Android receivers; apps no longer declare them.
- Tapping an Android reminder opens the app, and `opened` tells it which target
  the reminder named. One-shot reminders are set again after an app update.
- Decode alarm requests and encode status with the JSON module's raw-data codec.
- Seek C streams with 64-bit positions on Windows and every 64-bit target,
  as LuaJIT does, instead of C's `long`.
- Expose the C library's streams, file names, environment, commands, exit,
  locale and local time as explicit `host.*` natives for language adapters.
- Deliver scheduled habit reminders through the Linux desktop notification
  service while the app runs, including when its window is hidden.
- Wait for browser input and clipboard reads and writes through host suspension
  v1. Abort pending transfers on close and stop active gamepad effects.
- Read millimetres and refresh rate from the active XRandR output and mode.
  Leave missing physical measurements unknown on virtual displays.
- Send controller vibration requests through the SDL joystick and browser
  Gamepad APIs. Reject invalid parameters and unavailable devices.
- Allocate the software framebuffer before exposing the X11 window ID so the
  first drawing operation preserves that ID. Read binary PNG selections from
  X11 clipboard owners, including incremental transfers.
- Present software framebuffers and receive window, keyboard and mouse events
  through the optional Linux and browser window service. Request input focus
  explicitly on Linux. Support multiple X11 window icons and browser favicons.
  Report the current SDL or CSS cursor shape through `getCursor`.
  Deliver ordered file drop events from SDL and browser canvases.
  Report minimize, maximize and restore events. Preserve the client position
  after fullscreen on X11 and report browser fullscreen changes asynchronously.
  Open HTTP and HTTPS links through SDL and the browser window service.
  Read display names in browsers with Window Management permission. Write
  clipboard text through SDL and the browser Clipboard API. Expose the X11
  window ID and synchronous SDL clipboard text through the window service.
- Declare BSD-3-Clause in the package manifest and include the license in the package.
- Expose a reusable C controller mapping codec and input sampler. Support
  linked and header-only consumers. Read raw controller snapshots and standard
  bindings from SDL and the browser Gamepad API through the window service.
- Allow a service to register both its string and value ABI while preserving
  duplicate registration errors within each ABI.
