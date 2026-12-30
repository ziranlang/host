import { requestGPU, gpuWindow } from "./webgpu.ts";

function connectedGamepads() {
  if (!navigator.getGamepads) {
    return;
  }
  try {
    return navigator.getGamepads();
  } catch (error) {
    if (error instanceof DOMException && error.name === "SecurityError") {
      return;
    }
    throw error;
  }
}

function gamepads() {
  return connectedGamepads()
    ?.slice(0, 4)
    .map((pad) => {
      if (!pad?.connected) {
        return;
      }
      const usb = /Vendor: ([0-9a-f]{4}) Product: ([0-9a-f]{4})/i.exec(pad.id);
      const little = (word: string) => (word.slice(2) + word.slice(0, 2)).toLowerCase();
      // The Gamepad API exposes neither bus nor firmware version. Accept USB
      // database records with an unspecified version when both IDs are public.
      const guid = usb
        ? `03000000${little(usb[1])}0000${little(usb[2])}000000000000`
        : "";
      const axes = pad.axes.slice(0, 64);
      const buttons = pad.buttons.slice(0, 256).map((button) => Number(button.pressed));
      const bindings: number[] = [];
      if (pad.mapping === "standard" && axes.length >= 4 && buttons.length >= 16) {
        for (let i = 0; i < 4; i++) {
          bindings.push(1, i, 0);
        }
        for (const i of [6, 7]) {
          bindings.push(1, axes.length, 0);
          axes.push(pad.buttons[i].value * 2 - 1);
        }
        for (const i of [0, 1, 2, 3, 8, 16, 9, 10, 11, 4, 5, 12, 13, 14, 15]) {
          bindings.push(i < buttons.length ? 2 : 0, i, 0);
        }
      }
      return [pad.id, guid, axes, buttons, [], bindings];
    });
}

const codes = [
  "",
  "",
  "",
  "",
  ...Array.from("ABCDEFGHIJKLMNOPQRSTUVWXYZ", (k) => "Key" + k),
  ...Array.from("1234567890", (k) => "Digit" + k),
  "Enter",
  "Escape",
  "Backspace",
  "Tab",
  "Space",
  "Minus",
  "Equal",
  "BracketLeft",
  "BracketRight",
  "Backslash",
  "IntlHash",
  "Semicolon",
  "Quote",
  "Backquote",
  "Comma",
  "Period",
  "Slash",
  "CapsLock",
  ...Array.from({ length: 12 }, (_, i) => `F${i + 1}`),
  "PrintScreen",
  "ScrollLock",
  "Pause",
  "Insert",
  "Home",
  "PageUp",
  "Delete",
  "End",
  "PageDown",
  "ArrowRight",
  "ArrowLeft",
  "ArrowDown",
  "ArrowUp",
  "NumLock",
  "NumpadDivide",
  "NumpadMultiply",
  "NumpadSubtract",
  "NumpadAdd",
  "NumpadEnter",
  ...Array.from("1234567890", (k) => "Numpad" + k),
  "NumpadDecimal"
];
const modifiers = [
  "ControlLeft",
  "ShiftLeft",
  "AltLeft",
  "MetaLeft",
  "ControlRight",
  "ShiftRight",
  "AltRight",
  "MetaRight"
];
const cursors = [
  "default",
  "text",
  "wait",
  "crosshair",
  "progress",
  "nwse-resize",
  "nesw-resize",
  "ew-resize",
  "ns-resize",
  "move",
  "not-allowed",
  "pointer"
];
type KeyboardNavigation = Navigator & {
  keyboard?: { getLayoutMap(): Promise<Map<string, string>> };
};

type DisplayScreen = Screen & { left: number; top: number; label: string };
type DisplayDetails = {
  screens: readonly DisplayScreen[];
  currentScreen: DisplayScreen;
};

interface WindowRuntime {
  suspendHostV1(operation: Promise<unknown>, signal: AbortSignal): unknown;
}

// Preserve the encoded image. The portable caller owns PNG validation and
// decoding, just as it does for a native selection transfer.
async function clipboardPNG() {
  for (const item of await navigator.clipboard.read()) {
    if (item.types.includes("image/png")) {
      const blob = await item.getType("image/png");
      if (blob.size > 0 && blob.size <= 16 * 1024 * 1024) {
        return new Uint8Array(await blob.arrayBuffer());
      }
      break;
    }
  }
}

export async function prepare() {
  // Window creation is synchronous once the portable program starts.
  const device = await requestGPU().catch((error: unknown) => new Error(String(error)));
  let gpu: ReturnType<typeof gpuWindow> | undefined;
  function gpuError(message: string) {
    console.error(message);
    const notice = document.createElement("p");
    notice.setAttribute("role", "alert");
    notice.style.cssText =
      "position:fixed;inset:0;z-index:2147483647;background:#202020;color:white;padding:1rem";
    notice.textContent = message;
    document.body.appendChild(notice);
  }
  const manager = window as Window & { getScreenDetails?(): Promise<DisplayDetails> };
  let permission: PermissionStatus | undefined;
  let details: DisplayDetails | undefined;
  // Enumeration would prompt on first use. Only read previously granted data.
  if (manager.getScreenDetails) {
    try {
      permission = await navigator.permissions.query({
        name: "window-management" as PermissionName
      });
      if (permission.state === "granted") {
        details = await manager.getScreenDetails();
      }
    } catch {
      // An embedded document can be denied access by Permissions Policy.
    }
  }
  function displays() {
    return permission?.state === "granted" ? details : undefined;
  }
  const effects = new Map<GamepadHapticActuator, Promise<GamepadHapticsResult>>();
  let view: HTMLCanvasElement | undefined;
  let icons: HTMLLinkElement[] = [];
  let layout: Map<string, string> | undefined;
  let observer: ResizeObserver | undefined;
  let title = "";
  let normal:
    | Pick<
        CSSStyleDeclaration,
        "position" | "left" | "top" | "width" | "height" | "resize"
      >
    | undefined;
  let cursor = "default";
  let hidden = false;
  let lockRequested = false;
  let fullscreenPending = false;
  let fullscreenMode = 0;
  let requestedMode = 0;
  let listeners: AbortController | undefined;
  const events: [number, number, number | string[]][] = [];
  let drop: string[] | undefined;
  let dropIndex = 0;
  try {
    layout = await (navigator as KeyboardNavigation).keyboard?.getLayoutMap();
  } catch {
    // An embedded document may not have keyboard-map permission.
  }
  let waiting: ((event: unknown) => void) | undefined;
  function nextEvent() {
    if (drop) {
      if (dropIndex < drop.length) {
        return [10, 1, drop[dropIndex++]];
      }
      drop = undefined;
      return [10, 2, 0];
    }
    const event = events.shift();
    if (event && Array.isArray(event[2])) {
      drop = event[2];
      dropIndex = 0;
      return [10, 0, 0];
    }
    return event;
  }
  function queue(kind: number, x = 0, y: number | string[] = 0) {
    if (kind === 5 && events.at(-1)?.[0] === 5) {
      events.pop();
    }
    if (events.length >= 1024) {
      events.shift();
    }
    events.push([kind, x, y]);
    if (waiting) {
      const resolve = waiting;
      waiting = undefined;
      resolve(nextEvent());
    }
  }
  function clearIcons() {
    for (const icon of icons) {
      icon.remove();
    }
    icons = [];
  }
  function draw(target: HTMLCanvasElement, x: number, y: number, data: number[]) {
    if (target.width !== x) {
      target.width = x;
    }
    if (target.height !== y) {
      target.height = y;
    }
    const context = target.getContext("2d");
    if (!context) {
      return false;
    }
    const image = context.createImageData(x, y);
    for (let i = 0; i < data.length; i++) {
      const rgba = data[i];
      if (!Number.isInteger(rgba) || rgba < 0 || rgba > 0xffffffff) {
        return false;
      }
      image.data[i * 4] = rgba >>> 24;
      image.data[i * 4 + 1] = (rgba >>> 16) & 255;
      image.data[i * 4 + 2] = (rgba >>> 8) & 255;
      image.data[i * 4 + 3] = rgba & 255;
    }
    context.putImageData(image, 0, 0);
    return true;
  }
  function installIcons(data: number[]) {
    if (!data.length || data.length > 4194304) {
      return false;
    }
    const links: HTMLLinkElement[] = [];
    for (let i = 0; i < data.length;) {
      const w = data[i++],
        h = data[i++];
      if (
        !Number.isInteger(w) ||
        !Number.isInteger(h) ||
        w < 1 ||
        h < 1 ||
        w > 16384 ||
        h > 16384 ||
        i + w * h > data.length
      ) {
        return false;
      }
      const target = document.createElement("canvas");
      if (!draw(target, w, h, data.slice(i, i + w * h))) {
        return false;
      }
      i += w * h;
      const icon = document.createElement("link");
      icon.rel = "icon";
      icon.sizes.value = `${w}x${h}`;
      icon.href = target.toDataURL();
      links.push(icon);
    }
    clearIcons();
    for (const link of links) {
      document.head.appendChild(link);
    }
    icons = links;
    return true;
  }
  function dispose() {
    gpu?.dispose();
    gpu = undefined;
    listeners?.abort();
    waiting = undefined;
    for (const actuator of effects.keys()) {
      actuator
        .reset()
        .catch((error) => console.warn("Could not stop gamepad vibration", error));
    }
    effects.clear();
    observer?.disconnect();
    if (view) {
      if (document.pointerLockElement === view) {
        document.exitPointerLock();
      }
      view.remove();
      document.title = title;
    }
    clearIcons();
    lockRequested = false;
    fullscreenPending = false;
    fullscreenMode = requestedMode = 0;
    view = undefined;
    normal = undefined;
    events.length = 0;
    drop = undefined;
    cursor = "default";
    hidden = false;
  }
  function resize(node: HTMLCanvasElement) {
    const { clientWidth, clientHeight } = node;
    if (
      clientWidth &&
      clientHeight &&
      (node.width !== clientWidth || node.height !== clientHeight)
    ) {
      node.width = clientWidth;
      node.height = clientHeight;
      queue(2, clientWidth, clientHeight);
    }
  }
  function open(width: number, height: number, name: string) {
    const node = document.createElement("canvas");
    node.width = width;
    node.height = height;
    node.tabIndex = 0;
    node.setAttribute("aria-label", name);
    Object.assign(node.style, {
      display: "block",
      position: "absolute",
      left: "0px",
      top: "0px",
      outline: "none",
      overflow: "hidden"
    });
    title = document.title;
    document.title = name;
    document.body.appendChild(node);
    listeners = new AbortController();
    const options = { signal: listeners.signal };
    for (const type of ["keydown", "keyup"] as const) {
      node.addEventListener(
        type,
        (event) => {
          const modifier = modifiers.indexOf(event.code);
          const usage = modifier < 0 ? codes.indexOf(event.code) : 224 + modifier;
          if (usage > 0) {
            queue(7, usage, event.type === "keyup" ? 0 : event.repeat ? 2 : 1);
          }
        },
        options
      );
    }
    for (const type of ["mousedown", "mouseup"] as const) {
      node.addEventListener(
        type,
        (event) => queue(6, event.button, Number(type === "mousedown")),
        options
      );
    }
    node.addEventListener("dragover", (event) => event.preventDefault(), options);
    node.addEventListener(
      "drop",
      (event) => {
        event.preventDefault();
        const files = event.dataTransfer?.files;
        if (files?.length) {
          // Queue the complete batch as one event, even for large selections.
          queue(
            10,
            0,
            Array.from(files, (file) => file.name)
          );
        }
      },
      options
    );
    node.addEventListener("mousemove", (e) => queue(5, e.offsetX, e.offsetY), options);
    node.addEventListener("mouseenter", () => queue(3, 1), options);
    node.addEventListener("mouseleave", () => queue(3), options);
    node.addEventListener("focus", () => queue(4, 1), options);
    node.addEventListener("blur", () => queue(4), options);
    node.addEventListener(
      "wheel",
      (e) => queue(8, -Math.sign(e.deltaX), -Math.sign(e.deltaY)),
      options
    );
    document.addEventListener(
      "pointerlockchange",
      () => {
        if (document.pointerLockElement === node) {
          if (!lockRequested) {
            document.exitPointerLock();
          }
        } else if (lockRequested) {
          lockRequested = false;
          queue(9);
        }
      },
      options
    );
    document.addEventListener(
      "fullscreenchange",
      () => {
        const active = document.fullscreenElement === node;
        if (Boolean(fullscreenMode) === active) {
          return;
        }
        fullscreenMode = active ? requestedMode || 1 : 0;
        fullscreenPending = false;
        resize(node);
        queue(12, fullscreenMode);
      },
      options
    );
    observer = new ResizeObserver(() => resize(node));
    observer.observe(node);
    node.focus();
    view = node;
    return node;
  }
  return {
    dispose() {
      dispose();
      if (!(device instanceof Error)) {
        device.destroy();
      }
    },
    callValue(request: unknown, runtime?: WindowRuntime) {
      if (!Array.isArray(request) || request.length !== 4) {
        return;
      }
      const [op, x, y, data] = request;
      if (!Number.isInteger(x) || !Number.isInteger(y)) {
        return;
      }
      const validSize = x > 0 && x <= 16384 && y > 0 && y <= 16384;
      if (op === "openGPU2D" && !view && validSize && typeof data === "string") {
        if (device instanceof Error) {
          gpuError(device.message);
          return false;
        }
        try {
          const canvas = open(x, y, data);
          gpu = gpuWindow(canvas, device, gpuError);
          canvas.dataset.zxGpu = "";
          Object.assign(canvas, { zxSubmit: gpu.submit });
          return true;
        } catch (error) {
          dispose();
          gpuError(String(error));
          return false;
        }
      }
      if (op === "open" && !view && validSize && typeof data === "string") {
        open(x, y, data);
        return true;
      }
      if (op === "gamepadPlatform") {
        return "Web";
      }
      if (op === "openURL") {
        if (typeof data !== "string" || !/^https?:\/\//i.test(data)) {
          return false;
        }
        window.open(data, "_blank", "noopener,noreferrer");
        return;
      }
      if (!view) {
        return;
      }
      const style = view.style;
      switch (op) {
        case "clipboardPNG":
        case "clipboardRead": {
          if (
            !navigator.clipboard ||
            (op === "clipboardPNG"
              ? !navigator.clipboard.read
              : !navigator.clipboard.readText)
          ) {
            return;
          }
          if (!runtime) {
            throw Error("Clipboard requires host suspension v1");
          }
          const read =
            op === "clipboardPNG" ? clipboardPNG() : navigator.clipboard.readText();
          return runtime.suspendHostV1(
            read.catch(() => undefined),
            listeners!.signal
          );
        }
        case "clipboardWrite":
          if (typeof data !== "string" || !navigator.clipboard?.writeText) {
            return false;
          }
          if (!runtime) {
            throw Error("Clipboard requires host suspension v1");
          }
          return runtime.suspendHostV1(
            navigator.clipboard.writeText(data).then(
              () => true,
              () => false
            ),
            listeners!.signal
          );
        case "gamepadVibrate": {
          if (x < 0 || x >= 4 || !Array.isArray(data) || data.length !== 3) {
            return false;
          }
          const [strongMagnitude, weakMagnitude, duration] = data;
          if (
            !Number.isFinite(strongMagnitude) ||
            strongMagnitude < 0 ||
            strongMagnitude > 1 ||
            !Number.isFinite(weakMagnitude) ||
            weakMagnitude < 0 ||
            weakMagnitude > 1 ||
            !Number.isFinite(duration) ||
            duration < 0 ||
            duration > 0xffffffff
          ) {
            return false;
          }
          const pad = connectedGamepads()?.[x];
          if (!pad?.connected || !pad.vibrationActuator?.playEffect) {
            return false;
          }
          const actuator = pad.vibrationActuator;
          const effect = actuator.playEffect("dual-rumble", {
            startDelay: 0,
            duration,
            strongMagnitude,
            weakMagnitude
          });
          effects.set(actuator, effect);
          // A replacement can preempt an earlier effect on the same actuator.
          // Only its current owner may remove the pending stop on close.
          effect
            .catch((error) => console.warn("Could not start gamepad vibration", error))
            .finally(() => {
              if (effects.get(actuator) === effect) {
                effects.delete(actuator);
              }
            });
          return;
        }
        case "gamepads":
          return gamepads();
        case "close":
          dispose();
          break;
        case "title":
          if (typeof data !== "string") {
            return;
          }
          document.title = data;
          view.setAttribute("aria-label", data);
          break;
        case "getTitle":
          return document.title;
        case "presentRGBA": {
          if (!validSize || typeof data !== "string" || data.length !== x * y * 2) {
            return false;
          }
          if (view.width !== x) {
            view.width = x;
          }
          if (view.height !== y) {
            view.height = y;
          }
          const context = view.getContext("2d");
          if (!context) {
            return false;
          }
          const image = context.createImageData(x, y);
          const units = new Uint16Array(image.data.buffer);
          for (let i = 0; i < units.length; ++i) {
            units[i] = data.charCodeAt(i);
          }
          context.putImageData(image, 0, 0);
          return true;
        }
        case "present":
        case "icon": {
          if (!validSize || !Array.isArray(data) || data.length !== x * y) {
            return false;
          }
          return op === "icon" ? installIcons([x, y, ...data]) : draw(view, x, y, data);
        }
        case "icons":
          return Array.isArray(data) && installIcons(data);
        case "iconSize": {
          const link = icons[x];
          return link?.isConnected && link.href
            ? link.sizes.value.split("x").map(Number)
            : undefined;
        }
        case "pixel": {
          if (x < 0 || y < 0 || x >= view.width || y >= view.height) {
            return;
          }
          const rgb = view.getContext("2d")?.getImageData(x, y, 1, 1).data;
          return rgb ? rgb[0] * 65536 + rgb[1] * 256 + rgb[2] : undefined;
        }
        case "position":
          style.left = x + "px";
          style.top = y + "px";
          break;
        case "getPosition":
          return [view.offsetLeft, view.offsetTop];
        case "size":
          if (!validSize) {
            return false;
          }
          view.width = x;
          view.height = y;
          style.width = x + "px";
          style.height = y + "px";
          break;
        case "getMinSize":
          return [parseInt(style.minWidth), parseInt(style.minHeight)];
        case "getMaxSize":
          return [parseInt(style.maxWidth), parseInt(style.maxHeight)];
        case "getOpacity":
          return Math.round(Number(getComputedStyle(view).opacity) * 1000);
        case "minSize":
          style.minWidth = x + "px";
          style.minHeight = y + "px";
          break;
        case "maxSize":
          style.maxWidth = x + "px";
          style.maxHeight = y + "px";
          break;
        case "resizable":
          style.resize = x ? "both" : "none";
          break;
        case "visible":
          style.visibility = x ? "visible" : "hidden";
          break;
        case "fullscreenPending":
          return fullscreenPending;
        case "fullscreen": {
          if (
            fullscreenPending ||
            !document.fullscreenEnabled ||
            (x !== 0 && x !== 1 && x !== 2)
          ) {
            return false;
          }
          const target = view;
          const active = document.fullscreenElement === target;
          if (active && x && x !== fullscreenMode) {
            fullscreenMode = x;
            queue(12, x);
            return;
          }
          if (active === Boolean(x)) {
            return false;
          }
          // Preserve the normal layout while the drawing buffer follows the
          // fullscreen element. The result arrives through fullscreenchange.
          if (x) {
            style.width ||= target.width + "px";
            style.height ||= target.height + "px";
          }
          fullscreenPending = true;
          requestedMode = x;
          const transition = x
            ? target.requestFullscreen({ navigationUI: "hide" })
            : document.exitFullscreen();
          void transition.catch(() => {
            if (target === view) {
              fullscreenPending = false;
              queue(12, fullscreenMode);
            }
          });
          return;
        }
        case "mapped":
          return Number(
            view.getClientRects().length > 0 &&
              getComputedStyle(view).visibility === "visible"
          );
        case "maximize": {
          if (style.resize !== "both" && !normal) {
            return false;
          }
          if (!normal) {
            const { position, left, top, resize } = style;
            normal = {
              position,
              left,
              top,
              resize,
              width: view.width + "px",
              height: view.height + "px"
            };
          }
          Object.assign(style, {
            display: "block",
            position: "fixed",
            left: "0px",
            top: "0px",
            width: "100vw",
            height: "100vh",
            resize: "none"
          });
          resize(view);
          queue(11, 0, 1);
          break;
        }
        case "minimize":
          style.display = "none";
          queue(11, 1, 0);
          break;
        case "restore": {
          const minimized = style.display === "none";
          style.display = "block";
          if (!minimized && normal) {
            Object.assign(style, normal);
            normal = undefined;
          }
          resize(view);
          queue(11, 0, Number(Boolean(normal)));
          break;
        }
        case "focus":
          view.focus();
          break;
        case "topmost":
          style.zIndex = x ? "2147483647" : "auto";
          break;
        case "opacity":
          style.opacity = String(x / 1000);
          break;
        case "monitorCount":
        case "monitorIndex": {
          const info = displays();
          if (info) {
            return op === "monitorCount"
              ? info.screens.length
              : info.screens.indexOf(info.currentScreen);
          }
          if ((screen as Screen & { isExtended?: boolean }).isExtended === false) {
            return op === "monitorCount" ? 1 : 0;
          }
          return;
        }
        case "monitor": {
          const info = displays();
          if (info) {
            const s = info.screens[x];
            if (!s) {
              return;
            }
            return [
              s.left,
              s.top,
              s.width,
              s.height,
              undefined,
              undefined,
              undefined,
              s.label
            ];
          }
          const current = screen as Screen & {
            isExtended?: boolean;
            availLeft?: number;
            availTop?: number;
          };
          if (x !== 0 || current.isExtended !== false) {
            return;
          }
          return [current.availLeft, current.availTop, current.width, current.height];
        }
        case "scale":
          return [devicePixelRatio, devicePixelRatio];
        case "cursor":
          if (!cursors[x]) {
            return false;
          }
          cursor = cursors[x];
          style.cursor = hidden ? "none" : cursor;
          break;
        case "getCursor": {
          const index = cursors.indexOf(getComputedStyle(view).cursor);
          return index < 0 ? undefined : index;
        }
        case "cursorVisible":
          hidden = !x;
          style.cursor = hidden ? "none" : cursor;
          break;
        case "cursorLocked": {
          if (x && !view.requestPointerLock) {
            return false;
          }
          lockRequested = Boolean(x);
          if (x) {
            const target = view;
            void Promise.resolve(target.requestPointerLock())
              .then(() => {
                if (
                  (target !== view || !lockRequested) &&
                  document.pointerLockElement === target
                ) {
                  document.exitPointerLock();
                }
              })
              .catch(() => {
                if (target === view && lockRequested) {
                  lockRequested = false;
                  queue(9);
                }
              });
          } else if (document.pointerLockElement === view) {
            document.exitPointerLock();
          }
          break;
        }
        case "keyName":
          return layout?.get(codes[x]);
        case "event": {
          const event = nextEvent();
          if (event || x !== 1) {
            return event;
          }
          if (!runtime || waiting) {
            throw Error("Window event wait unavailable");
          }
          return runtime.suspendHostV1(
            new Promise((resolve) => {
              waiting = resolve;
            }),
            listeners!.signal
          );
        }
        default:
          return;
      }
      return true;
    }
  };
}
