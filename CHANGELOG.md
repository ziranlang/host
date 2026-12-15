# Changelog

## Unreleased

- Present software framebuffers and receive window, keyboard and mouse events
  through the optional Linux and browser window service. Request input focus
  explicitly on Linux. Support multiple X11 window icons and browser favicons.
  Report the current SDL or CSS cursor shape through `getCursor`.
  Deliver ordered file drop events from SDL and browser canvases.
  Report minimize, maximize and restore events. Preserve the client position
  after fullscreen on X11 and report browser fullscreen changes asynchronously.
  Open HTTP and HTTPS links through SDL and the browser window service.

- Declare BSD-3-Clause in the package manifest and include the license in the package.

- Expose a reusable C controller mapping codec and input sampler.

- Allow a service to register both its string and value ABI while preserving
  duplicate registration errors within each ABI.
