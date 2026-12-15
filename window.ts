// The application draws into an RGBA framebuffer. The browser provides only
// presentation, window geometry and the queue of device events.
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

export async function prepare() {
  let view: HTMLCanvasElement | undefined;
  let icon: HTMLLinkElement | undefined;
  let layout: Map<string, string> | undefined;
  let observer: ResizeObserver | undefined;
  let title = "";
  let cursor = "default";
  let hidden = false;
  let lockRequested = false;
  let listeners: AbortController | undefined;
  const events: number[][] = [];
  try {
    layout = await (navigator as KeyboardNavigation).keyboard?.getLayoutMap();
  } catch {
    // An embedded document may not have keyboard-map permission.
  }
  function queue(kind: number, x = 0, y = 0) {
    if (kind === 5 && events.at(-1)?.[0] === 5) {
      events.pop();
    }
    if (events.length >= 1024) {
      events.shift();
    }
    events.push([kind, x, y]);
  }
  function dispose() {
    listeners?.abort();
    observer?.disconnect();
    if (view) {
      if (document.pointerLockElement === view) {
        document.exitPointerLock();
      }
      view.remove();
      document.title = title;
    }
    icon?.remove();
    icon = undefined;
    lockRequested = false;
    view = undefined;
    events.length = 0;
    cursor = "default";
    hidden = false;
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
    observer = new ResizeObserver(() => {
      if (
        node.clientWidth &&
        node.clientHeight &&
        (node.width !== node.clientWidth || node.height !== node.clientHeight)
      ) {
        node.width = node.clientWidth;
        node.height = node.clientHeight;
        queue(2, node.width, node.height);
      }
    });
    observer.observe(node);
    node.focus();
    view = node;
  }
  return {
    dispose,
    callValue(request: unknown) {
      if (!Array.isArray(request) || request.length !== 4) {
        return;
      }
      const [op, x, y, data] = request;
      if (!Number.isInteger(x) || !Number.isInteger(y)) {
        return;
      }
      const validSize = x > 0 && x <= 16384 && y > 0 && y <= 16384;
      if (op === "open" && !view && validSize && typeof data === "string") {
        open(x, y, data);
        return true;
      }
      if (!view) {
        return;
      }
      const style = view.style;
      switch (op) {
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
        case "present":
        case "icon": {
          if (!validSize || !Array.isArray(data) || data.length !== x * y) {
            return false;
          }
          const target = op === "icon" ? document.createElement("canvas") : view;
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
            image.data[i * 4] = rgba >>> 24;
            image.data[i * 4 + 1] = (rgba >>> 16) & 255;
            image.data[i * 4 + 2] = (rgba >>> 8) & 255;
            image.data[i * 4 + 3] = rgba & 255;
          }
          context.putImageData(image, 0, 0);
          if (op === "icon") {
            if (!icon) {
              icon = document.createElement("link");
              icon.rel = "icon";
              document.head.appendChild(icon);
            }
            icon.href = target.toDataURL();
          }
          break;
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
          return (screen as Screen & { isExtended?: boolean }).isExtended === false
            ? 1
            : undefined;
        case "monitorIndex":
          return (screen as Screen & { isExtended?: boolean }).isExtended === false
            ? 0
            : undefined;
        case "monitor": {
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
        case "event":
          return events.shift();
        default:
          return;
      }
      return true;
    }
  };
}
